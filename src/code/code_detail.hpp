#pragma once
// CodeEditor's internals, shared by code_editor.cpp (setup, services, requests, document
// replacement, folding, lifetime) and code_diagnostics.cpp (the diagnostics layer and gutter).

#include <cstddef>
#include <cstdint>
#include <deque>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "widgetbox/code/code_editor.hpp"
#include "widgetbox/code/language_service.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/text_document.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/text_edit_hooks.hpp"

namespace wb::code {

struct CodeEditor::Impl {
    struct Service;

    // A service's sink for one opened document. `closed` from the moment close begins: a publish
    // after it is dropped (the document is going).
    struct Sink final : DiagnosticSink {
        Impl* ed;
        Service* owner;
        bool closed = false;
        Sink(Impl& e, Service& s) : ed(&e), owner(&s) {}
        void publish(std::vector<Diagnostic> diagnostics, std::uint64_t revision) override;
    };

    // A publish for a revision the editor has not seen yet (its change is still being delivered:
    // a changed handler connected before the editor's published), applied at the end of the edit
    // call that brings it.
    struct PendingPublish {
        std::vector<Diagnostic> diagnostics;
        std::uint64_t revision = 0;
    };

    // An added service: its priority and the order it was added (ties), whether its document is
    // open (and the DocumentInfo it was opened with), and its pending reply per kind of request.
    struct Service {
        std::shared_ptr<LanguageService> service;
        int priority = 0;
        std::uint64_t order = 0;
        bool open = false, removed = false;
        std::shared_ptr<const DocumentInfo> openedWith;
        std::shared_ptr<Sink> sink;
        std::optional<PendingPublish> pending;
        std::shared_ptr<detail::ReplySlot<CompletionResult>> completion;
        std::shared_ptr<detail::ReplySlot<std::optional<HoverInfo>>> hover;
        std::shared_ptr<detail::ReplySlot<std::optional<SignatureHelpInfo>>> signature;
        std::shared_ptr<detail::ReplySlot<std::vector<Location>>> definition;
        std::shared_ptr<detail::ReplySlot<std::vector<TextReplace>>> format;
    };

    // A published diagnostic, as mapped through the edits since: its service (for replacing only
    // that service's), the service's priority and order, and its index in the publish (ties).
    struct DiagRecord {
        Diagnostic d;
        const Service* owner = nullptr;
        int priority = 0;
        std::uint64_t order = 0;
        std::size_t seq = 0;
    };

    // The editor's own plug-in (priority 100): F8 and Shift+F8. It forgets the editor when the
    // editor goes (`ed` null), so a copy kept by the host is harmless.
    struct Plugin final : TextEditPlugin {
        Impl* ed;
        explicit Plugin(Impl& e) : ed(&e) {}
        bool keyDown(TextEdit& te, const KeyEvent& k) override;
    };

    // The scope every public mutator and handler runs in: a DispatchGuard while the TextEdit is in
    // a Context.
    struct Guard {
        std::optional<Context::DispatchGuard> guard;
        explicit Guard(const TextEdit* te) {
            if (te)
                if (Context* c = te->context()) guard.emplace(*c);
        }
    };

    static constexpr int kOwnPluginPriority = 100, kPairingPriority = 50, kAutoIndentPriority = 40,
                         kLineCommandsPriority = 30, kDiagnosticsLayerPriority = 10;

    CodeEditor& self;
    TextEdit* te;  // null once inert (the TextEdit destroyed, or the editor tearing down)
    CodeOptions opts;
    // Cleared by the destructor: a loop over host calls stops when the editor went under it.
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);
    std::unique_ptr<Highlighter> highlighter;
    std::vector<std::shared_ptr<TextEditPlugin>> editing;  // the editing plug-ins added
    std::shared_ptr<Plugin> plugin;
    std::shared_ptr<const DocumentInfo> info;  // the DocumentInfo the services are opened on
    // The document the editor follows, by identity, revision and the TextEdit's span generation
    // (the Highlighter's rule: setDocument emits nothing, and A-B-A keeps the id).
    // `announcedRevision` is the newest revision the document's adjusting announced: the changes
    // after knownRevision up to it are in flight (their changed handlers are running, the editor's
    // own still to come), so the document is still the one followed.
    std::uint64_t docId = 0, knownRevision = 0, spanGen = 0, announcedRevision = 0;
    // The changes since the document was opened, the last DiagnosticSink::kMaxRevisionLag of
    // them: entry i took the document to revision knownRevision - changeLog.size() + 1 + i. A
    // publish for an older revision is mapped forward through them.
    struct LoggedChange {
        TextRange before, after;
    };
    std::deque<LoggedChange> changeLog;
    // Bumped by every reopen, so one interrupted by a nested reopen (host code in close or open)
    // stops.
    std::uint64_t epoch = 0;
    std::vector<std::shared_ptr<Service>> services;  // by priority (descending), then order
    std::uint64_t nextOrder = 0;
    // The diagnostics: sorted by start (ties: priority descending, order, seq), and the indices of
    // those spanning lines (the mapping's few to visit for a change below their start).
    std::vector<DiagRecord> diags;
    std::vector<std::size_t> multi;
    DecorationLayerId diagLayer = 0;
    bool registered = false;  // this editor holds its TextEdit's entry in the one-editor registry
    bool installed = false;  // setUp got past the gutter column (the point a second editor fails)
    bool gutterAdded = false;
    bool markersShown = false;  // some marker may be in the column (pushMarkers clears it then)
    float gutterWidth = 0;
    bool fontPending = true;
    Context* timerCtx = nullptr;
    TimerId foldTimer = TimerId::Invalid;
    bool foldsDirty = false;
    Stats stats;
    // The services' on-stale callbacks of replies gone stale, called (flushStale) once the
    // editor's state is consistent.
    std::vector<std::function<void()>> staleQueue;
    ScopedConnection adjustingConn, changedConn, resetConn, visibleConn, viewConn, editedConn, goneConn;

    Impl(CodeEditor& s, TextEdit& edit, CodeOptions o) : self(s), te(&edit), opts(std::move(o)) {}

    // ---- code_editor.cpp ----
    void setUp();
    // Undoes setUp on a live TextEdit and closes the documents (the destructor; a throwing
    // constructor).
    void tearDown();
    void onDestroyed();
    // The one-editor-per-TextEdit registry (UI thread only): TextEdits with a CodeEditor.
    static std::vector<const TextEdit*>& registry();
    void unregister();
    bool usable() const { return te != nullptr; }
    // Whether the editor still follows the TextEdit's document as it is now.
    bool current() const;
    // Opens everything again on the TextEdit's current document when it was replaced, reset or
    // changed unseen.
    void sync();
    void followDocument();
    void reopen();
    void onChanged(const TextChange& c);
    void onReset();
    void onVisible();
    std::shared_ptr<const DocumentInfo> makeInfo() const;
    // Each catches what the service (or an on-stale callback) throws into `error` (the first one
    // kept) and goes on, so every service is told; the caller rethrows it or, while being
    // destroyed, drops it.
    void openService(Service& s, std::exception_ptr& error);
    void closeService(Service& s, std::exception_ptr& error);
    void openAll(std::exception_ptr& error);
    void closeAll(std::exception_ptr& error);
    void staleAll(Service& s);
    // Calls the queued on-stale callbacks (those they queue too); false when the editor went.
    bool flushStale(std::exception_ptr& error);
    std::shared_ptr<Service> find(const LanguageService& s) const;
    void installPlugins();
    void removePlugins();
    void installFont();
    void refreshFolds();
    void scheduleFolds();
    void cancelFoldTimer();
    Request request(TextPosition at) const;

    template <class T>
    void stale(std::shared_ptr<detail::ReplySlot<T>>& slot) {
        if (slot && !slot->done && slot->deliver) {
            slot->deliver = nullptr;
            ++stats.staleReplies;
            if (slot->onStale) staleQueue.push_back(std::move(slot->onStale));
            slot->onStale = nullptr;
        }
        slot.reset();
    }
    // A new pending reply of one kind for a service, making its previous one stale.
    template <class T>
    Reply<T> makeReply(std::shared_ptr<detail::ReplySlot<T>>& slot, std::function<void(T&&)> deliver) {
        stale(slot);
        slot = std::make_shared<detail::ReplySlot<T>>();
        slot->deliver = std::move(deliver);
        ++stats.requests;
        return Reply<T>(slot);
    }

    // ---- code_diagnostics.cpp ----
    void publish(const std::shared_ptr<Sink>& sink, std::vector<Diagnostic> in, std::uint64_t revision);
    // Replaces a service's diagnostics with `in`, computed for `revision` (<= knownRevision):
    // mapped forward through the change log, or dropped when the log does not reach it.
    void applyPublish(Service& s, std::vector<Diagnostic> in, std::uint64_t revision);
    // Applies the pending publishes the editor has now seen the revision of.
    void applyPending();
    // Drops a service's diagnostics; returns whether there were any (the layer and the gutter
    // are pushed again when the TextEdit is alive).
    bool dropDiagnostics(const Service& s);
    // Drops every diagnostic; returns whether there were any.
    bool clearDiagnostics();
    // The records' order: by start, then priority (descending), order and seq.
    static bool before(const DiagRecord& a, const DiagRecord& b);
    static bool spansLines(const DiagRecord& r);
    void sortDiagnostics();
    void pushDiagnostics();
    void pushMarkers();
    void refreshGutterWidth();
    void mapDiagnostics(const TextChange& c);
    // TextEdit's decoration mapping of one range through one change.
    static void mapRange(TextRange& r, const TextRange& before, const TextRange& after);
    bool nextDiagnostic(bool forward);
    // Emits diagnosticsChanged; false when the editor went (or went inert) under a handler.
    bool emitDiagnosticsChanged();
};

}  // namespace wb::code
