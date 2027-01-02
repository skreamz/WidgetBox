// CodeEditor: setup, options, services (open/close, document replacement, reply staleness),
// requests, indentation folding and lifetime. The diagnostics are in code_diagnostics.cpp.
#include "widgetbox/code/code_editor.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "code_detail.hpp"
#include "widgetbox/code/code_font.hpp"
#include "widgetbox/code/editing.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/detail/text_layout.hpp"
#include "widgetbox/detail/unicode_text.hpp"
#include "widgetbox/font.hpp"
#include "widgetbox/text_document.hpp"

namespace wb::code {

std::string detail::writeMarks(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size();) {
        const std::size_t at = i;
        const char32_t cp = wb::detail::decodeUtf8(text, i);
        if (!wb::detail::isBidiControl(cp)) {
            out.append(text, at, i - at);
            continue;
        }
        out += "[U+";
        for (int shift = 12; shift >= 0; shift -= 4) out += "0123456789ABCDEF"[(cp >> shift) & 0xF];
        out += ']';
    }
    return out;
}

// ---- the editor's own plug-in ---------------------------------------------------------------------

bool CodeEditor::Impl::Plugin::keyDown(TextEdit&, const KeyEvent& k) {
    if (!ed || !ed->te) return false;
    Impl* d = ed;
    const auto a = d->alive;
    if (d->hov.mode == CardMode::Diagnostic) {  // nextDiagnostic's card closes at the next key
        Guard g(d->te);
        d->closeHoverCard();
        d->flushOrThrow();
        if (!*a || !d->te) return false;
    }
    if (d->completionKey(k)) return true;
    if (!*a || !d->te) return false;
    if (d->cardsKey(k)) return true;
    if (!*a || !d->te) return false;
    if (k.key != Key::F8 || k.mods.ctrl || k.mods.alt || k.mods.super) return false;
    return d->self.nextDiagnostic(!k.mods.shift);
}

// Primary+click on an identifier under the pointer asks for its definition while a service
// offers definitions (read now: P10); otherwise the press is the TextEdit's.
bool CodeEditor::Impl::Plugin::pointerDown(TextEdit&, const PointerEvent& e, TextPosition at) {
    if (!ed || !ed->te) return false;
    if (e.button != 0 || !e.mods.primary || e.mods.alt || e.mods.shift) return false;
    Impl* d = ed;
    Guard g(d->te);
    const auto a = d->alive;
    d->sync();
    if (!*a || !d->te || !d->identifierUnder(at, e.pos)) return false;
    if (!d->anyService(FeatureDefinition) || !*a || !d->te) return false;
    d->askDefinition(at);
    return true;
}

// ---- setup and lifetime ---------------------------------------------------------------------------

void CodeEditor::Impl::setUp() {
    TextEdit& t = *te;
    // One editor per TextEdit, checked before any change. The entry is the editor's own (not its
    // plug-in, which a host may remove), released by its end or the TextEdit's.
    std::vector<const TextEdit*>& taken = registry();
    if (std::find(taken.begin(), taken.end(), &t) != taken.end())
        throw std::invalid_argument("CodeEditor: the TextEdit has a CodeEditor already");
    taken.push_back(&t);
    registered = true;
    diagLayer = t.decorationLayer("diagnostics", kDiagnosticsLayerPriority);
    snippetLayer = t.decorationLayer("snippet", kSnippetLayerPriority);
    refreshGutterWidth();  // throws, changing nothing, when the column is taken (a second editor)
    installed = true;
    goneConn = t.destroyed.connect([this] { onDestroyed(); });
    visibleConn = t.visibleLinesChanged.connect([this](std::size_t, std::size_t) { onVisible(); });
    viewConn = t.viewChanged.connect([this] {
        if (!te) return;
        Guard g(te);
        const auto a = alive;
        sync();
        if (*a && te) refreshGutterWidth();
        if (*a && te && comp.active) {
            // A caret moved by code (a reveal scrolled): the list closes or follows; one whose
            // word was not laid out when it had items to show opens now.
            filterCompletion(false);
            if (*a && te && comp.active && comp.wantOpen) showCompletionList();
        }
        if (*a && te) cardsViewChanged();
    });
    editedConn = t.edited.connect([this] {
        Guard g(te);
        sync();
    });
    blurConn = t.blurred.connect([this] {
        // Focus left (another widget, a removal): the list, the hover card and the signature hint
        // close. A blur runs inside focus changes and removals, which cannot propagate, so an
        // on-stale exception is dropped.
        if (!te) return;
        Guard g(te);
        if (comp.active) endCompletion();
        closeHoverCard();
        endSignature();
        std::exception_ptr dropped;
        flushStale(dropped);
    });
    connectCards();
    if (t.tag().empty()) t.setTag(opts.tag);
    if (opts.lineNumbers) t.setLineNumbers(true);
    // Code reads as its bytes do: from the left, and no hidden mark turns a part of it around.
    t.setTextDirection(TextDirection::LeftToRight);
    // Its rows, gutter, bars and popups stay too, in an app laid out from the right.
    t.setLayoutDirection(LayoutDirection::LeftToRight);
    t.setDirectionMarksShown(true);
    // A phone's keyboard neither corrects code nor starts its lines with capitals.
    wb::detail::CodeKeyboard::use(t);
    followDocument();
    if (opts.lexer) highlighter = std::make_unique<Highlighter>(t, opts.lexer);
    plugin = std::make_shared<Plugin>(*this);
    t.addPlugin(plugin, kOwnPluginPriority);
    snippetPlugin = std::make_shared<SnippetPlugin>(*this);
    t.addPlugin(snippetPlugin, kSnippetPriority);
    installPlugins();
    if (opts.indentFolding) refreshFolds();
    installFont();
    info = makeInfo();
}

std::vector<const TextEdit*>& CodeEditor::Impl::registry() {
    static std::vector<const TextEdit*> taken;
    return taken;
}

void CodeEditor::Impl::unregister() {
    if (!registered) return;
    registered = false;
    std::erase(registry(), te);
}

void CodeEditor::Impl::tearDown() {
    Guard g(te);
    unregister();
    if (te) {
        cancelFoldTimer();
        adjustingConn.disconnect();
        changedConn.disconnect();
        resetConn.disconnect();
        visibleConn.disconnect();
        viewConn.disconnect();
        editedConn.disconnect();
        goneConn.disconnect();
        completionTearDown();
        cardsTearDown();
        endSnippet();
        if (plugin) te->removePlugin(*plugin);
        if (snippetPlugin) te->removePlugin(*snippetPlugin);
        removePlugins();  // before the Highlighter they use
        highlighter.reset();
        if (installed && opts.indentFolding) te->setFoldRegions({});
        if (installed) te->setDecorations(diagLayer, {});
        if (gutterAdded) te->removeGutter("diagnostics");
        gutterAdded = false;
        te = nullptr;  // inert from here: host code below meets an inert editor
    }
    if (plugin) plugin->ed = nullptr;
    if (snippetPlugin) snippetPlugin->ed = nullptr;
    diags.clear();
    multi.clear();
    const auto a = alive;
    std::exception_ptr dropped;  // a destructor cannot propagate it
    closeAll(dropped);
    if (!*a) return;
    flushStale(dropped);
    if (!*a) return;
    services.clear();
    info.reset();
    *alive = false;
}

void CodeEditor::Impl::onDestroyed() {
    unregister();  // before te goes: a new TextEdit may take its address
    cancelFoldTimer();
    adjustingConn.disconnect();
    changedConn.disconnect();
    resetConn.disconnect();
    visibleConn.disconnect();
    viewConn.disconnect();
    editedConn.disconnect();
    goneConn.disconnect();
    completionTearDown();  // the popup (anchored here) goes with the TextEdit
    cardsTearDown();
    te = nullptr;
    snip = {};
    if (plugin) plugin->ed = nullptr;
    if (snippetPlugin) snippetPlugin->ed = nullptr;
    editing.clear();  // the TextEdit's to destroy; the Highlighter is inert on its own
    diags.clear();
    multi.clear();
    gutterAdded = false;
    changeLog.clear();
    // From inside ~TextEdit: an exception from a service's close cannot propagate.
    const auto a = alive;
    std::exception_ptr dropped;
    closeAll(dropped);
    if (!*a) return;
    services.clear();
    info.reset();
}

// ---- following the document -----------------------------------------------------------------------

bool CodeEditor::Impl::current() const {
    const TextDocument& d = te->document();
    if (d.id() != docId || te->spanGeneration() != spanGen) return false;
    const std::uint64_t r = d.revision();
    return r == knownRevision || (r > knownRevision && r <= announcedRevision);  // changes in flight
}

// An owed reopen (a reset or a replacement seen inside the document's signals) runs first, so no
// request reaches a service before it was closed and opened again on the new DocumentInfo.
void CodeEditor::Impl::sync() {
    const auto a = alive;
    while (*a && te && reopenOwed) finishReopen();
    if (*a && te && !current()) reopen();
}

void CodeEditor::Impl::followDocument() {
    TextDocument& d = te->document();
    if (d.id() != docId) {
        docId = d.id();
        adjustingConn = d.adjusting.connect([this](const TextChange& c) {
            if (c.revision > announcedRevision) announcedRevision = c.revision;
        });
        changedConn = d.changed.connect([this](const TextChange& c) { onChanged(c); });
        resetConn = d.reset.connect([this] { onReset(); });
    }
    knownRevision = announcedRevision = d.revision();
    spanGen = te->spanGeneration();
    changeLog.clear();
}

// The document was replaced, reset or changed unseen (from a call or a handler outside the
// document's signals): both halves at once. The first exception (a service's close or open, an
// on-stale callback, a diagnosticsChanged handler) is rethrown at the end, with the editor on the
// new document.
void CodeEditor::Impl::reopen() {
    beginReopen();
    finishReopen();
}

// The half of a reopen that runs no host code, safe inside TextDocument::reset and changed: the
// editor follows the new document on a new DocumentInfo (each service keeps the one it was
// opened with, for its close), the diagnostics are dropped (diagnosticsChanged owed when there
// were some), the sessions and cards end, every pending reply goes stale (its on-stale callback
// queued), and every sink is closed (a publish for the old document is dropped). The rest is owed
// (finishReopen).
void CodeEditor::Impl::beginReopen() {
    followDocument();
    ++epoch;
    if (clearDiagnostics()) diagOwed = true;
    endCompletion();
    endSnippet();
    endCards();
    for (const auto& e : services) {
        staleAll(*e);
        e->pending.reset();
        if (e->sink) e->sink->closed = true;
    }
    info = makeInfo();
    reopenOwed = true;
    foldsFull = true;
}

// The host-visible half: every service is closed (with the DocumentInfo it was opened on; the
// queued on-stale callbacks first), diagnosticsChanged when owed, every service opened again on
// the new DocumentInfo, the folds recomputed. Every service is told even when one throws; the
// first exception is rethrown at the end. A nested reopen (host code here resetting the document)
// takes over: this one stops, and the owed one runs next.
void CodeEditor::Impl::finishReopen() {
    reopenOwed = false;
    const std::uint64_t mine = epoch;
    const auto a = alive;
    std::exception_ptr error;
    closeAll(error);
    if (*a && te && epoch == mine && std::exchange(diagOwed, false)) {
        try {
            emitDiagnosticsChanged();
        } catch (...) {
            if (!error) error = std::current_exception();
        }
    }
    if (*a && te && epoch == mine) openAll(error);
    if (*a && te && epoch == mine && opts.indentFolding) refreshFolds();
    if (*a && te && epoch == mine) flushStale(error);
    if (error) std::rethrow_exception(error);
}

// Inside the document's reset or changed: the host-visible half runs after the edit call, from a
// job posted to the Context (or at the next call or handler, sync), so a throw from it hides the
// change from no later listener and an on-stale callback may edit.
void CodeEditor::Impl::owedReopen() {
    beginReopen();
    postFlush();
}

void CodeEditor::Impl::onChanged(const TextChange& c) {
    if (!te) return;
    Guard g(te);
    if (te->document().id() != docId) return owedReopen();  // a change to a document no longer shown
    if (c.revision <= knownRevision) return;  // a reopen while it was in flight took it in already
    // A change missed (an earlier handler threw), or every span dropped meanwhile (A-B-A).
    if (c.revision != knownRevision + 1 || te->spanGeneration() != spanGen) return owedReopen();
    knownRevision = c.revision;
    cardsDocumentChanged();
    mapDiagnostics(c);
    noteMarkerLines(c);
    if (comp.active) mapCompletionStart(c);
    if (snip.active) snippetChange(c);
    if (opts.indentFolding) noteFoldLines(c);
    changeLog.push_back({c.before, c.after});
    if (changeLog.size() > DiagnosticSink::kMaxRevisionLag) changeLog.pop_front();
    if (c.remaining != 0) return;
    // The end of the edit call: the snippet stops, the publishes made while it was in flight,
    // then the markers of the changed lines from the records (TextEdit maps markers by its own,
    // line-based rules, which agree with the records' elsewhere), then the folds.
    if (snip.active) {
        mapSnippet();
        pushSnippet();
    }
    const auto a = alive;
    applyPending();
    if (!*a || !te) return;
    pushChangedMarkers();
    if (opts.indentFolding) scheduleFolds();
    // The on-stale callbacks of the replies the change made stale and an owed diagnosticsChanged
    // run after the edit call returns: host code here could not edit, and a throw would hide the
    // change from the later changed handlers.
    if (!staleQueue.empty() || diagOwed) postFlush();
}

// setText: the services' close and open, the on-stale callbacks and diagnosticsChanged are owed
// (owedReopen). TextEdit's own reset handler, which drops the decorations and markers and changes
// spanGeneration(), normally runs first (it connected first); when it runs after this one (a
// document shown again by setDocument before this editor saw the swap), the next sync opens
// everything once more, which is harmless.
void CodeEditor::Impl::onReset() {
    if (!te) return;
    Guard g(te);
    owedReopen();
}

void CodeEditor::Impl::onVisible() {
    if (!te) return;
    Guard g(te);
    const auto a = alive;
    sync();
    if (!*a || !te) return;
    installFont();
    if (foldsDirty) scheduleFolds();
}

std::shared_ptr<const DocumentInfo> CodeEditor::Impl::makeInfo() const {
    auto i = std::make_shared<DocumentInfo>();
    i->uri = opts.uri;
    i->languageId = !opts.languageId.empty() ? opts.languageId
                    : opts.lexer         ? std::string(opts.lexer->name())
                                         : std::string();
    i->document = te->sharedDocument();
    i->insertSpaces = te->indentUsingSpaces();
    i->tabSize = i->insertSpaces ? te->indentWidth() : te->tabWidth();
    return i;
}

Request CodeEditor::Impl::request(TextPosition at) const {
    Request r;
    r.doc = info;
    r.revision = te->document().revision();
    r.position = te->document().clamp(at);
    return r;
}

// ---- services ---------------------------------------------------------------------------------------

std::shared_ptr<CodeEditor::Impl::Service> CodeEditor::Impl::find(const LanguageService& s) const {
    for (const auto& e : services)
        if (e->service.get() == &s) return e;
    return nullptr;
}

// A service that handles the document is marked open before its open() runs, so one that throws
// from open() still gets its close().
void CodeEditor::Impl::openService(Service& s, std::exception_ptr& error) {
    if (s.open || s.removed || !info) return;
    const std::shared_ptr<LanguageService> svc = s.service;  // kept for the call
    const std::shared_ptr<const DocumentInfo> doc = info;
    try {
        if (!svc->handles(*doc)) return;
        if (s.open || s.removed || info != doc) return;  // handles() re-entered the editor
        s.sink = std::make_shared<Sink>(*this, s);
        s.openedWith = doc;
        s.open = true;
        svc->open(doc, *s.sink);
    } catch (...) {
        if (!error) error = std::current_exception();
    }
}

void CodeEditor::Impl::closeService(Service& s, std::exception_ptr& error) {
    staleAll(s);
    s.pending.reset();
    if (!flushStale(error)) return;
    if (!s.open) return;
    s.open = false;
    const std::shared_ptr<Sink> sink = std::move(s.sink);
    sink->closed = true;
    const std::shared_ptr<const DocumentInfo> doc = std::move(s.openedWith);
    const std::shared_ptr<LanguageService> svc = s.service;
    try {
        svc->close(*doc);
    } catch (...) {
        if (!error) error = std::current_exception();
    }
}

void CodeEditor::Impl::openAll(std::exception_ptr& error) {
    const auto a = alive;
    const std::uint64_t mine = epoch;
    const std::vector<std::shared_ptr<Service>> snapshot = services;
    for (const auto& e : snapshot) {
        openService(*e, error);
        if (!*a || !te || epoch != mine) return;
    }
}

void CodeEditor::Impl::closeAll(std::exception_ptr& error) {
    const auto a = alive;
    const std::vector<std::shared_ptr<Service>> snapshot = services;
    for (const auto& e : snapshot) {
        closeService(*e, error);
        if (!*a) return;
    }
}

void CodeEditor::Impl::postFlush() {
    Context* c = te ? te->context() : nullptr;
    if (!c || flushPosted) return;
    flushPosted = true;
    c->post([this, a = alive] {
        if (!*a) return;  // the editor went
        flushPosted = false;
        if (!te) return;
        Guard g(te);
        if (reopenOwed) return finishReopen();  // it says diagnosticsChanged and flushes the queue too
        if (std::exchange(diagOwed, false) && !emitDiagnosticsChanged()) return;
        flushOrThrow();
    });
}

void CodeEditor::Impl::flushOrThrow() {
    std::exception_ptr error;
    flushStale(error);
    if (error) std::rethrow_exception(error);
}

bool CodeEditor::Impl::flushStale(std::exception_ptr& error) {
    const auto a = alive;
    while (*a && !staleQueue.empty()) {
        const std::vector<std::function<void()>> calls = std::move(staleQueue);
        staleQueue.clear();
        for (const auto& fn : calls) {
            try {
                fn();
            } catch (...) {
                if (!error) error = std::current_exception();
            }
            if (!*a) return false;
        }
    }
    return *a;
}

void CodeEditor::Impl::staleAll(Service& s) {
    stale(s.completion);
    stale(s.hover);
    stale(s.signature);
    stale(s.definition);
    stale(s.format);
}

// ---- plug-ins, font, folding --------------------------------------------------------------------------

void CodeEditor::Impl::installPlugins() {
    if (!opts.lexer) return;
    Highlighter* h = highlighter.get();
    auto add = [this](std::shared_ptr<TextEditPlugin> p, int priority) {
        editing.push_back(p);
        te->addPlugin(std::move(p), priority);
    };
    if (opts.pairing) add(std::make_shared<PairingPlugin>(opts.lexer, h), kPairingPriority);
    if (opts.autoIndent) add(std::make_shared<AutoIndentPlugin>(opts.lexer, h), kAutoIndentPriority);
    if (opts.lineCommands) add(std::make_shared<LineCommandsPlugin>(opts.lexer, h), kLineCommandsPriority);
}

void CodeEditor::Impl::removePlugins() {
    const std::vector<std::shared_ptr<TextEditPlugin>> old = std::move(editing);
    editing.clear();
    for (const auto& p : old) te->removePlugin(*p);
}

void CodeEditor::Impl::installFont() {
    if (!fontPending) return;
    if (Context* c = te->context()) {
        fontPending = false;
        installCodeFont(*c);
    }
}

namespace {

// indentFoldRegions over lines [from, to) only, `from` being 0 or a non-blank line without
// indentation and `to` the line count or such a line (so no region crosses either edge), with
// the same window per line; counts the lines read in `scanned`.
struct FoldScan {
    const TextDocument& doc;
    std::size_t tab;
    std::uint64_t& scanned;
    std::string buf;

    std::optional<std::size_t> indentOf(std::size_t line) {
        ++scanned;
        const std::size_t len = doc.lineLength(line);
        std::size_t col = 0;
        for (std::size_t at = 0; at < len;) {
            const std::size_t end = std::min(len, at + 64);
            buf = doc.text({{line, at}, {line, end}});
            for (const char ch : buf) {
                if (ch == ' ') ++col;
                else if (ch == '\t') col += tab;
                else return col;
            }
            if (buf.empty()) break;
            at += buf.size();
        }
        return std::nullopt;
    }

    void regions(std::size_t from, std::size_t to, std::vector<FoldRegion>& out) {
        struct Open {
            std::size_t line, indent;
        };
        std::vector<Open> open;
        std::vector<FoldRegion> found;  // in closing order
        std::size_t lastNonBlank = 0;
        auto close = [&](std::size_t indent) {
            while (!open.empty() && open.back().indent >= indent) {
                if (lastNonBlank > open.back().line) found.push_back({open.back().line, lastNonBlank});
                open.pop_back();
            }
        };
        for (std::size_t line = from; line < to; ++line) {
            const std::optional<std::size_t> indent = indentOf(line);
            if (!indent) continue;
            close(*indent);
            open.push_back({line, *indent});
            lastNonBlank = line;
        }
        close(0);
        std::sort(found.begin(), found.end(),
                  [](const FoldRegion& a, const FoldRegion& b) { return a.startLine < b.startLine; });
        out.insert(out.end(), found.begin(), found.end());
    }
};

}  // namespace

// The whole document at attach, after a reset or a replacement, and when the tab width changed;
// else the top-level blocks the changes since the last refresh touched: from the last line
// without indentation before them (whose region, and every earlier one, ends before it) to the
// first one after them (where every region the blocks hold has ended), the other regions as
// TextEdit mapped them.
void CodeEditor::Impl::refreshFolds() {
    foldsDirty = false;
    cancelFoldTimer();
    const TextDocument& doc = te->document();
    const std::size_t lines = doc.lineCount();
    const int tabWidth = te->tabWidth();
    FoldScan scan{doc, static_cast<std::size_t>(std::max(1, tabWidth)), stats.foldLinesScanned, {}};
    const bool full = foldsFull || tabWidth != foldTab;
    const bool touched = foldFirst <= foldLast;
    const std::size_t first = std::min(foldFirst, lines - 1), last = std::min(foldLast, lines - 1);
    foldsFull = false;
    foldTab = tabWidth;
    foldFirst = 1;
    foldLast = 0;
    std::vector<FoldRegion> out;
    if (full) {
        scan.regions(0, lines, out);
        te->setFoldRegions(std::move(out));
        return;
    }
    if (!touched) return;
    std::size_t from = 0;
    for (std::size_t line = first; line-- > 0;)
        if (scan.indentOf(line) == std::optional<std::size_t>(0)) {
            from = line;
            break;
        }
    std::size_t to = lines;
    for (std::size_t line = last + 1; line < lines; ++line)
        if (scan.indentOf(line) == std::optional<std::size_t>(0)) {
            to = line;
            break;
        }
    const std::span<const FoldRegion> now = te->foldRegions();
    for (const FoldRegion& r : now)
        if (r.startLine < from && r.endLine < from) out.push_back(r);
    scan.regions(from, to, out);
    for (const FoldRegion& r : now)
        if (r.startLine >= to) out.push_back(r);
    if (std::equal(out.begin(), out.end(), now.begin(), now.end())) return;
    te->setFoldRegions(std::move(out));
}

void CodeEditor::Impl::noteFoldLines(const TextChange& c) {
    const std::size_t start = c.before.start.line, beforeEnd = c.before.end.line, afterEnd = c.after.end.line;
    if (foldFirst > foldLast) {
        foldFirst = start;
        foldLast = afterEnd;
        return;
    }
    // The lines noted so far, moved by the change (a line inside the replaced range goes to its
    // edge in the new text).
    auto map = [&](std::size_t line, bool end) {
        if (line < start) return line;
        if (line > beforeEnd) return line - beforeEnd + afterEnd;
        return end ? afterEnd : start;
    };
    foldFirst = std::min(map(foldFirst, false), start);
    foldLast = std::max(map(foldLast, true), afterEnd);
}

void CodeEditor::Impl::scheduleFolds() {
    Context* c = te->context();
    if (!c) {
        foldsDirty = true;  // the first visibleLinesChanged schedules
        return;
    }
    foldsDirty = false;
    cancelFoldTimer();
    timerCtx = c;
    foldTimer = c->addTimer(kFoldRefreshSeconds, [this] {
        foldTimer = TimerId::Invalid;
        if (!te) return;
        Guard g(te);
        const auto a = alive;
        sync();  // a replacement recomputes the folds itself
        if (*a && te && foldTimer == TimerId::Invalid) refreshFolds();
    });
}

void CodeEditor::Impl::cancelFoldTimer() {
    if (foldTimer != TimerId::Invalid && timerCtx) timerCtx->cancelTimer(foldTimer);
    foldTimer = TimerId::Invalid;
}

// ---- CodeEditor -------------------------------------------------------------------------------------

CodeEditor::CodeEditor(TextEdit& edit, CodeOptions options)
    : impl_(std::make_unique<Impl>(*this, edit, std::move(options))) {
    Impl::Guard g(&edit);
    try {
        impl_->setUp();
    } catch (...) {
        impl_->tearDown();
        throw;
    }
}

CodeEditor::~CodeEditor() { impl_->tearDown(); }

TextEdit* CodeEditor::textEdit() const { return impl_->te; }

Highlighter* CodeEditor::highlighter() const { return impl_->te ? impl_->highlighter.get() : nullptr; }

CodeEditor& CodeEditor::setLexer(std::shared_ptr<const Lexer> lexer) {
    Impl& d = *impl_;
    if (!d.te || lexer == d.opts.lexer) return *this;
    Impl::Guard g(d.te);
    const auto a = d.alive;
    d.sync();
    if (!*a || !d.te) return *this;
    const std::string oldLanguage = d.info ? d.info->languageId : std::string();
    d.removePlugins();
    d.opts.lexer = std::move(lexer);
    try {
        if (!d.opts.lexer) d.highlighter.reset();
        else if (d.highlighter) d.highlighter->setLexer(d.opts.lexer);
        else d.highlighter = std::make_unique<Highlighter>(*d.te, d.opts.lexer);
    } catch (...) {  // a throwing lexer: the plug-ins come back before it propagates
        if (*a && d.te) d.installPlugins();
        throw;
    }
    if (!*a || !d.te) return *this;
    d.installPlugins();
    if (d.makeInfo()->languageId != oldLanguage) d.reopen();
    return *this;
}

CodeEditor& CodeEditor::addService(std::shared_ptr<LanguageService> service, int priority) {
    Impl& d = *impl_;
    if (!service || !d.te || d.find(*service)) return *this;
    Impl::Guard g(d.te);
    const auto a = d.alive;
    d.sync();
    if (!*a || !d.te || d.find(*service)) return *this;
    auto e = std::make_shared<Impl::Service>();
    e->service = std::move(service);
    e->priority = priority;
    e->order = d.nextOrder++;
    const auto at = std::find_if(d.services.begin(), d.services.end(),
                                 [priority](const auto& s) { return s->priority < priority; });
    d.services.insert(at, e);
    std::exception_ptr error;
    d.openService(*e, error);
    if (error) std::rethrow_exception(error);
    return *this;
}

bool CodeEditor::removeService(const LanguageService& service) {
    Impl& d = *impl_;
    const std::shared_ptr<Impl::Service> e = d.find(service);
    if (!e) return false;
    Impl::Guard g(d.te);
    const auto a = d.alive;
    e->removed = true;
    std::erase(d.services, e);
    const bool had = d.dropDiagnostics(*e);
    std::exception_ptr error;
    d.closeService(*e, error);
    if (*a) d.completionServiceGone(*e);
    if (*a) d.cardsServiceGone(*e);
    if (*a && d.te && had) {  // also when close threw: the diagnostics are gone either way
        try {
            d.emitDiagnosticsChanged();
        } catch (...) {
            if (!error) error = std::current_exception();
        }
    }
    if (error) std::rethrow_exception(error);
    return true;
}

const std::shared_ptr<const DocumentInfo>& CodeEditor::documentInfo() const { return impl_->info; }

CodeEditor& CodeEditor::setUri(std::string uri) {
    Impl& d = *impl_;
    if (!d.te || uri == d.opts.uri) return *this;
    Impl::Guard g(d.te);
    d.opts.uri = std::move(uri);
    d.reopen();
    return *this;
}

bool CodeEditor::triggerCompletion() {
    Impl& d = *impl_;
    if (!d.te) return false;
    Impl::Guard g(d.te);
    const auto a = d.alive;
    d.sync();
    if (!*a || !d.te) return false;
    return d.invokeCompletion();
}

bool CodeEditor::nextDiagnostic(bool forward) { return impl_->nextDiagnostic(forward); }

bool CodeEditor::completionOpen() const {
    const Impl& d = *impl_;
    return d.te && d.comp.popup && d.comp.popup->isOpen();
}

std::vector<std::string> CodeEditor::completionLabels() const {
    const Impl& d = *impl_;
    std::vector<std::string> labels;
    if (!completionOpen()) return labels;
    labels.reserve(d.comp.shown.size());
    for (const auto& s : d.comp.shown) labels.push_back(d.comp.entries[s.entry].item->label);
    return labels;
}

const CodeEditor::Stats& CodeEditor::stats() const { return impl_->stats; }

void CodeEditor::resetStats() { impl_->stats = {}; }

}  // namespace wb::code
