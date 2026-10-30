// CodeEditor: setup, options, services (open/close, document replacement, reply staleness),
// requests, indentation folding and lifetime. The diagnostics are in code_diagnostics.cpp.
#include "widgetbox/code/code_editor.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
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
    if (k.key != Key::F8 || k.mods.ctrl || k.mods.alt || k.mods.super) return false;
    return ed->self.nextDiagnostic(!k.mods.shift);
}

// ---- setup and lifetime ---------------------------------------------------------------------------

void CodeEditor::Impl::setUp() {
    TextEdit& t = *te;
    diagLayer = t.decorationLayer("diagnostics", kDiagnosticsLayerPriority);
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
    });
    editedConn = t.edited.connect([this] {
        Guard g(te);
        sync();
    });
    if (t.tag().empty()) t.setTag(opts.tag);
    if (opts.lineNumbers) t.setLineNumbers(true);
    followDocument();
    if (opts.lexer) highlighter = std::make_unique<Highlighter>(t, opts.lexer);
    plugin = std::make_shared<Plugin>(*this);
    t.addPlugin(plugin, kOwnPluginPriority);
    installPlugins();
    if (opts.indentFolding) refreshFolds();
    installFont();
    info = makeInfo();
}

void CodeEditor::Impl::tearDown() {
    Guard g(te);
    if (te) {
        cancelFoldTimer();
        changedConn.disconnect();
        resetConn.disconnect();
        visibleConn.disconnect();
        viewConn.disconnect();
        editedConn.disconnect();
        goneConn.disconnect();
        if (plugin) te->removePlugin(*plugin);
        removePlugins();  // before the Highlighter they use
        highlighter.reset();
        if (installed && opts.indentFolding) te->setFoldRegions({});
        if (installed) te->setDecorations(diagLayer, {});
        if (gutterAdded) te->removeGutter("diagnostics");
        gutterAdded = false;
        te = nullptr;  // inert from here: host code below meets an inert editor
    }
    if (plugin) plugin->ed = nullptr;
    diags.clear();
    multi.clear();
    closeAll(true);
    services.clear();
    info.reset();
    *alive = false;
}

void CodeEditor::Impl::onDestroyed() {
    cancelFoldTimer();
    changedConn.disconnect();
    resetConn.disconnect();
    visibleConn.disconnect();
    viewConn.disconnect();
    editedConn.disconnect();
    goneConn.disconnect();
    te = nullptr;
    if (plugin) plugin->ed = nullptr;
    editing.clear();  // the TextEdit's to destroy; the Highlighter is inert on its own
    diags.clear();
    multi.clear();
    gutterAdded = false;
    // From inside ~TextEdit: an exception from a service's close cannot propagate.
    closeAll(true);
    services.clear();
    info.reset();
}

// ---- following the document -----------------------------------------------------------------------

bool CodeEditor::Impl::current() const {
    const TextDocument& d = te->document();
    return d.id() == docId && d.revision() == knownRevision && te->spanGeneration() == spanGen;
}

void CodeEditor::Impl::sync() {
    if (te && !current()) reopen();
}

void CodeEditor::Impl::followDocument() {
    TextDocument& d = te->document();
    if (d.id() != docId) {
        docId = d.id();
        changedConn = d.changed.connect([this](const TextChange& c) { onChanged(c); });
        resetConn = d.reset.connect([this] { onReset(); });
    }
    knownRevision = d.revision();
    spanGen = te->spanGeneration();
}

// The document was replaced, reset or changed unseen: every service is closed (its replies
// stale), the diagnostics dropped, and the services opened again on a new DocumentInfo.
void CodeEditor::Impl::reopen() {
    followDocument();
    const std::uint64_t mine = ++epoch;
    const auto a = alive;
    const bool had = clearDiagnostics();
    closeAll(false);
    if (!*a || !te || epoch != mine) return;  // gone, or a nested reopen took over
    info = makeInfo();
    if (had && !emitDiagnosticsChanged()) return;
    if (epoch != mine) return;
    openAll();
    if (!*a || !te || epoch != mine) return;
    if (opts.indentFolding) refreshFolds();
}

void CodeEditor::Impl::onChanged(const TextChange& c) {
    if (!te) return;
    Guard g(te);
    if (te->document().id() != docId) return reopen();  // a change to a document no longer shown
    // A change missed (an earlier handler threw), or every span dropped meanwhile (A-B-A).
    if (c.revision != knownRevision + 1 || te->spanGeneration() != spanGen) return reopen();
    knownRevision = c.revision;
    mapDiagnostics(c);
    if (c.remaining == 0 && opts.indentFolding) scheduleFolds();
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

void CodeEditor::Impl::openService(Service& s) {
    if (s.open || s.removed || !info) return;
    const std::shared_ptr<LanguageService> svc = s.service;  // kept for the call
    const std::shared_ptr<const DocumentInfo> doc = info;
    if (!svc->handles(*doc)) return;
    if (s.open || s.removed || info != doc) return;  // handles() re-entered the editor
    s.sink = std::make_shared<Sink>(*this, s);
    s.openedWith = doc;
    s.open = true;
    svc->open(doc, *s.sink);
}

void CodeEditor::Impl::closeService(Service& s, bool dropErrors) {
    staleAll(s);
    if (!s.open) return;
    s.open = false;
    const std::shared_ptr<Sink> sink = std::move(s.sink);
    sink->closed = true;
    const std::shared_ptr<const DocumentInfo> doc = std::move(s.openedWith);
    const std::shared_ptr<LanguageService> svc = s.service;
    if (!dropErrors) return svc->close(*doc);
    try {
        svc->close(*doc);
    } catch (...) {
        // Dropped: the editor or its TextEdit is being destroyed.
    }
}

void CodeEditor::Impl::openAll() {
    const auto a = alive;
    const std::uint64_t mine = epoch;
    const std::vector<std::shared_ptr<Service>> snapshot = services;
    for (const auto& e : snapshot) {
        openService(*e);
        if (!*a || !te || epoch != mine) return;
    }
}

void CodeEditor::Impl::closeAll(bool dropErrors) {
    const auto a = alive;
    const std::vector<std::shared_ptr<Service>> snapshot = services;
    for (const auto& e : snapshot) {
        closeService(*e, dropErrors);
        if (!*a) return;
    }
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
    d.openService(*e);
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
    d.closeService(*e, false);
    if (*a && d.te && had) d.emitDiagnosticsChanged();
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
    CompletionRequest req;
    static_cast<Request&>(req) = d.request(d.te->caret());
    req.trigger = TriggerKind::Invoked;
    const std::vector<std::shared_ptr<Impl::Service>> snapshot = d.services;
    bool asked = false;
    for (const auto& e : snapshot) {
        if (e->removed || !e->open) continue;
        const std::shared_ptr<LanguageService> svc = e->service;
        const bool offers = (svc->features() & FeatureCompletion) != 0;
        if (!*a || !d.te || d.info != req.doc) return asked;
        if (!offers || e->removed || !e->open) continue;
        // No list yet: the answer is taken and dropped.
        Reply<CompletionResult> reply = d.makeReply<CompletionResult>(e->completion, [](CompletionResult&&) {});
        asked = true;
        svc->complete(req, std::move(reply));
        if (!*a || !d.te || d.info != req.doc) return asked;
    }
    return asked;
}

bool CodeEditor::triggerSignatureHelp() { return false; }

bool CodeEditor::goToDefinition() { return false; }

bool CodeEditor::goToDefinition(TextPosition) { return false; }

bool CodeEditor::formatDocument() { return false; }

bool CodeEditor::nextDiagnostic(bool forward) { return impl_->nextDiagnostic(forward); }

bool CodeEditor::completionOpen() const { return false; }

std::vector<std::string> CodeEditor::completionLabels() const { return {}; }

bool CodeEditor::hoverOpen() const { return false; }

bool CodeEditor::signatureOpen() const { return false; }

const CodeEditor::Stats& CodeEditor::stats() const { return impl_->stats; }

void CodeEditor::resetStats() { impl_->stats = {}; }

}  // namespace wb::code
