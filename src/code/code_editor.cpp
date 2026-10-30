// CodeEditor: setup, options, services (open/close, document replacement, reply staleness),
// requests, indentation folding and lifetime. The diagnostics are in code_diagnostics.cpp.
#include "widgetbox/code/code_editor.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "code_detail.hpp"
#include "widgetbox/code/code_font.hpp"
#include "widgetbox/code/editing.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/text_document.hpp"

namespace wb::code {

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
    if (e.button != 0 || !(e.mods.ctrl || e.mods.super) || e.mods.alt || e.mods.shift) return false;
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

void CodeEditor::Impl::sync() {
    if (te && !current()) reopen();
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

// The document was replaced, reset or changed unseen: every service is closed (its replies
// stale), the diagnostics dropped, and the services opened again on a new DocumentInfo. Every
// service is told even when one (or a diagnosticsChanged handler) throws; the first exception is
// rethrown at the end, with the editor on the new document.
void CodeEditor::Impl::reopen() {
    followDocument();
    const std::uint64_t mine = ++epoch;
    const auto a = alive;
    std::exception_ptr error;
    const bool had = clearDiagnostics();
    endCompletion();  // its replies go stale with the others (flushed by closeAll)
    endSnippet();
    endCards();
    // The new DocumentInfo first: a request from host code below never pairs the old one with
    // the new document's revision.
    const std::shared_ptr<const DocumentInfo> next = makeInfo();
    info = next;
    closeAll(error);
    if (*a && te && epoch == mine && had) {
        try {
            emitDiagnosticsChanged();
        } catch (...) {
            if (!error) error = std::current_exception();
        }
    }
    if (*a && te && epoch == mine) openAll(error);  // else gone, or a nested reopen took over
    if (*a && te && epoch == mine && opts.indentFolding) refreshFolds();
    if (error) std::rethrow_exception(error);
}

void CodeEditor::Impl::onChanged(const TextChange& c) {
    if (!te) return;
    Guard g(te);
    if (te->document().id() != docId) return reopen();  // a change to a document no longer shown
    if (c.revision <= knownRevision) return;  // a reopen while it was in flight took it in already
    // A change missed (an earlier handler threw), or every span dropped meanwhile (A-B-A).
    if (c.revision != knownRevision + 1 || te->spanGeneration() != spanGen) return reopen();
    knownRevision = c.revision;
    cardsDocumentChanged();
    mapDiagnostics(c);
    noteMarkerLines(c);
    if (comp.active) mapCompletionStart(c);
    if (snip.active) snippetChange(c);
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

// setText. TextEdit's own reset handler, which drops the decorations and markers and changes
// spanGeneration(), normally runs first (it connected first); when it runs after this one (a
// document shown again by setDocument before this editor saw the swap), the next sync opens
// everything once more, which is harmless.
void CodeEditor::Impl::onReset() {
    if (!te) return;
    Guard g(te);
    reopen();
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

void CodeEditor::Impl::refreshFolds() {
    foldsDirty = false;
    cancelFoldTimer();
    te->setFoldRegions(indentFoldRegions(te->document(), te->tabWidth()));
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
