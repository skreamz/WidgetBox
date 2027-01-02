#pragma once
// CodeEditor's internals, shared by code_editor.cpp (setup, services, requests, document
// replacement, folding, lifetime), code_diagnostics.cpp (the diagnostics layer and gutter),
// code_completion.cpp (the completion session, its list and the accept), snippet.cpp (the
// snippet parser and the tab-stop session) and code_cards.cpp (the hover card, signature help,
// go-to-definition and formatting).

#include <cstddef>
#include <cstdint>
#include <deque>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "widgetbox/accessibility.hpp"
#include "widgetbox/code/code_editor.hpp"
#include "widgetbox/code/language_service.hpp"
#include "widgetbox/code/snippet.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/strings.hpp"
#include "widgetbox/text_document.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/text_edit_hooks.hpp"
#include "widgetbox/widgets.hpp"

namespace wb::detail {

// The keyboard options of a TextEdit that holds code, which only TextEdit can set without taking
// them for the app's.
struct CodeKeyboard {
    static void use(TextEdit& te) { te.useCodeKeyboard(); }
};

}  // namespace wb::detail

namespace wb::code {

namespace detail {

// How well `typed` matches a completion candidate (its filterText, else its label): -1 when
// `typed` is not a case-insensitive subsequence of it; else 3 for an exact-case prefix, 2 for a
// case-insensitive prefix, 1 when every typed character matches at a word start of the candidate
// (its first character, one after a non-alphanumeric such as '_', or an upper-case letter after
// a lower-case one), 0 otherwise. An empty `typed` scores 3. O(candidate length).
int scoreCompletion(std::string_view candidate, std::string_view typed);

// parseSnippet, also giving each stop's parent (the index, in the result's stops, of the
// placeholder or mirror it is nested in, or npos) and the options of each number whose first
// placeholder is a choice.
Snippet parseSnippet(std::string_view source, std::vector<std::size_t>* parents,
                     std::vector<std::pair<std::size_t, std::vector<std::string>>>* choices);

// The snippet with `indent` after each '\n' of its text and each tab in the blanks starting a
// later line replaced by `unit` (its stops moved with their text).
Snippet indentSnippet(const Snippet& s, std::string_view indent, std::string_view unit);

// The snippet without its first `n` bytes (a stop inside them starts, or ends, at 0).
Snippet dropSnippetPrefix(const Snippet& s, std::size_t n);

// `text` with each of Unicode's invisible direction marks written out, as "[U+202E]": for the Labels and rows that
// show code or a service's text. (The TextEdit shows its marks itself: setDirectionMarksShown.)
std::string writeMarks(std::string_view text);

// A Label of a service's text in which some lines are code (CodePart): they read from the left, the others as their own
// letters do. One Label, so that the text wraps and is read out as any other. Each group of lines of one kind is laid out
// by itself, as wide as its direction makes it.
class MixedLabel final : public Label {
public:
    MixedLabel() : Label(std::string()) {}
    // Shows `text`, its marks written out; `allCode`: every line is code.
    void show(std::string_view text, std::span<const CodePart> code, bool allCode = false);
    Size measure(Size available) override;

protected:
    void paintContent(Painter& p) override;

private:
    // Lines that follow each other and are of one kind. `end` is a byte of text(), without the last line's break.
    struct Lines {
        std::size_t end;
        bool code;
        friend bool operator==(const Lines&, const Lines&) = default;
    };
    std::pair<std::string_view, TextSpec> partOf(std::size_t at, const Lines& l, float width) const;
    std::vector<Lines> lines_;  // empty while there is one kind only: the Label paints it
};

// A diagnostic's tooltip and hover-card text: "message (source code)", "(source)", "(code)" or
// the message alone, its marks written out (code_diagnostics.cpp).
std::string diagnosticText(const Diagnostic& d);

// A popup of the editor. Unnamed by the app it speaks the library's text `name`, and not its anchor's
// name as other popups do: that would describe the whole document on each re-describe.
class NamedPopup : public Popup {
public:
    explicit NamedPopup(StringId name) : name_(name) {}

protected:
    void describeAccessibility(AccessInfo& out) const override;

private:
    StringId name_;
};

// The hover card: a Popup that reports when the pointer enters or leaves it (onPointer), so the
// editor keeps it open while the pointer is over it. onPointer runs no host code.
class HoverCard final : public NamedPopup {
public:
    HoverCard() : NamedPopup(StringId::CodeHoverName) {}
    std::function<void(bool)> onPointer;
    bool pointerOver() const { return over_; }

protected:
    void hoverWithinChanged(bool inside) override {
        over_ = inside;
        if (onPointer) onPointer(inside);
    }

private:
    bool over_ = false;
};

}  // namespace detail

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
        // Its last completion answer in the current session (at most kMaxCompletionItems items),
        // the revision it was asked at, and whether it was incomplete.
        std::vector<CompletionItem> items;
        std::uint64_t itemsRevision = 0;
        std::uint64_t itemsGen = 0;  // unique per answer (Completion::gens): identifies its items
        bool answered = false, incomplete = false;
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

    // The editor's own plug-in (priority 100): completion (typing, its keys, Primary+Space) and
    // F8/Shift+F8. It forgets the editor when the editor goes (`ed` null), so a copy kept by the
    // host is harmless.
    struct Plugin final : TextEditPlugin {
        Impl* ed;
        explicit Plugin(Impl& e) : ed(&e) {}
        bool keyDown(TextEdit& te, const KeyEvent& k) override;
        bool textInput(TextEdit& te, std::string_view text) override;
        bool pointerDown(TextEdit& te, const PointerEvent& e, TextPosition at) override;
        void edited(TextEdit& te) override;
        void selectionChanged(TextEdit& te) override;
    };

    // The snippet session's plug-in (priority 90, under the completion list's keys): Tab,
    // Shift+Tab and Escape while a session runs, and its end on undo, redo or a selection
    // outside every stop. Forgets the editor as Plugin does.
    struct SnippetPlugin final : TextEditPlugin {
        Impl* ed;
        explicit SnippetPlugin(Impl& e) : ed(&e) {}
        bool keyDown(TextEdit& te, const KeyEvent& k) override;
        void edited(TextEdit& te) override;
        void selectionChanged(TextEdit& te) override;
    };

    // A tab stop of the session, as mapped through the edits since the accept: its number, its
    // range, the insertion (caret) it belongs to, the stop it is nested in (an index in
    // SnippetSession::stops, or npos), and whether an edit removed it.
    struct SnippetRange {
        std::size_t number = 0;
        TextRange range;
        std::size_t copy = 0;
        std::size_t parent = static_cast<std::size_t>(-1);
        bool dropped = false;
        bool grows = false;  // the active stop or one it is nested in: an edit at its edge grows it
    };
    // The session after a snippet accept: every insertion's stops (in document order per
    // insertion, insertions in order: `parent` indices point into it, so it is never reordered),
    // the active number and the primary caret's insertion, and the choices' options by number.
    // `byStart` lists the live stops sorted by start (stably, so ties keep the snippet's order),
    // `rank` each stop's place in it, `maxEnd` the largest end up to each place (a selection is
    // inside a stop when the last stop starting at or before it reaches its end), and `active`
    // the live stops of the current number by start. `pending` holds the changes of the edit call
    // being delivered, mapped together at its end (TextChange::remaining 0).
    struct SnippetSession {
        bool active = false;
        std::size_t current = 0;
        std::size_t primaryCopy = 0;
        std::vector<SnippetRange> stops;
        std::vector<std::pair<std::size_t, std::vector<std::string>>> choices;
        std::vector<std::uint32_t> byStart, rank, actives;
        std::vector<TextPosition> maxEnd;
        std::vector<std::pair<TextRange, TextRange>> pending;  // before, after
    };

    // The bytes completion reads before a caret (its word and the character typed).
    static constexpr std::size_t kWordWindow = 256;

    // The completion list's model: the shown items' labels, read live (code_completion.cpp).
    struct CompletionModel;

    // A merged completion item: in its service's answer, with the revision it was asked at.
    struct CompletionEntry {
        const CompletionItem* item = nullptr;
        std::uint64_t revision = 0;
        // Its identity across merges: the answer's itemsGen and its index in that answer.
        std::uint64_t gen = 0;
        std::size_t index = 0;
    };
    // A shown item: its score and its index in `entries`.
    struct CompletionShown {
        int score = 0;
        std::uint32_t entry = 0;
    };
    // The completion session: the word being completed (its start, where the list opens), whether
    // it was invoked (Primary+Space, triggerCompletion, a trigger character: it shows on an empty
    // prefix), the answers merged and the items shown, and the list's popup (created lazily in
    // the TextEdit's window overlay, forgotten when destroyed). `serial` changes with every
    // session, so a reply of an earlier one is never taken for this one.
    struct Completion {
        bool active = false, invoked = false;
        TextPosition start{};
        std::uint64_t serial = 0;
        std::vector<CompletionEntry> entries;
        std::vector<CompletionShown> shown;
        std::shared_ptr<CompletionModel> model;
        Popup* popup = nullptr;
        ListView* list = nullptr;
        Label* detail = nullptr;
        std::size_t rows = 0;  // the rows the list is sized for
        ScopedConnection popupGone, popupClosed, activated, current;
        bool selfClosing = false;  // the editor is closing the popup (its closed is not a dismissal)
        bool wantOpen = false;     // openPopupAt refused (the word's row not laid out): retried on viewChanged
        // What the shown items were filtered for (the primary caret and the document revision).
        bool filtered = false;
        TextPosition filteredCaret{};
        std::uint64_t filteredRevision = 0;
        bool typed = false;  // text was typed in the current input event (textInput)
        // A trigger-character session: the services it asked; the first identifier character of
        // its word asks the others (askedAll then).
        bool askedAll = true;
        std::vector<const Service*> triggered;
        // The highlighted item, by identity (kept across answers; typing resets it).
        bool highlighted = false;
        std::uint64_t highlightGen = 0;
        std::size_t highlightIndex = 0;
        std::uint64_t gens = 0;  // the last itemsGen handed out
        // A snippet choice's list (opened on entering a choice stop): its items, and the primary
        // selection and revision it is for (any change closes it).
        bool choice = false;
        std::vector<CompletionItem> choiceItems;
        TextSelection choiceSel{};
        std::uint64_t choiceRevision = 0;
        // Scratch: at most kWordWindow bytes before a caret (readBeforeCaret), from column textFrom.
        std::string text;
        std::size_t textFrom = 0;
    };

    // One service's part of a request round (hover, signature help, definition): asked in
    // priority order, answered or not, and its answer.
    template <class T>
    struct Answer {
        const Service* service = nullptr;
        bool answered = false;
        T value{};
    };

    // The hover card: what it shows (Hover: the diagnostics at `at` and the answers of the round
    // `serial`; Diagnostic: nextDiagnostic's messages, until the selection `diagSel` or the
    // revision `diagRevision` changes), the popup (created lazily in the window overlay,
    // forgotten when destroyed; its Labels in a ScrollArea), whether the hover is still resting,
    // the identifier at `at` (the card's range when no answer gives one), the close timer, and
    // `wantOpen` when openPopupAt was refused (the row not laid out yet: retried on viewChanged).
    enum class CardMode : std::uint8_t { Off, Hover, Diagnostic };
    struct HoverState {
        CardMode mode = CardMode::Off;
        bool resting = false;
        TextPosition at{};
        Placement placement = Placement::Below;
        std::uint64_t serial = 0;
        std::vector<std::string> diagnostics;
        std::vector<Answer<std::optional<HoverInfo>>> answers;
        std::optional<TextRange> word;
        detail::HoverCard* card = nullptr;
        ScrollArea* area = nullptr;
        Column* column = nullptr;
        std::vector<detail::MixedLabel*> labels;  // reused: those past what is shown are hidden
        bool reposition = false;     // `at` or the placement changed: openPopupAt again
        ScopedConnection cardGone;
        Context* timerCtx = nullptr;
        TimerId timer = TimerId::Invalid;
        bool wantOpen = false;
        bool left = false;  // the pointer left the range after the hover ended: closing
        TextSelection diagSel{};
        std::uint64_t diagRevision = 0;
    };

    // The signature-help session: the line it runs on and the caret it last saw, its round, and
    // the hint's popup and Labels. `typed` is the last byte typed in the current input event (0:
    // none).
    struct SignatureState {
        bool active = false;
        std::size_t line = 0;
        TextPosition caret{};
        std::uint64_t serial = 0;
        std::vector<Answer<std::optional<SignatureHelpInfo>>> answers;
        Popup* popup = nullptr;
        Label *before = nullptr, *param = nullptr, *after = nullptr;
        detail::MixedLabel *doc = nullptr, *paramDoc = nullptr;
        ScopedConnection popupGone;
        bool shown = false;     // an answer is shown (the hint may be hidden by ')')
        bool wantOpen = false;  // openPopupAt refused: retried on viewChanged
        char typed = 0;
    };

    // A go-to-definition round: the selections and revision it was asked at (a change of either
    // makes it stale) and the answers.
    struct DefinitionState {
        bool pending = false;
        std::uint64_t serial = 0;
        std::vector<TextSelection> sels;
        std::uint64_t revision = 0;
        std::vector<Answer<std::vector<Location>>> answers;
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

    static constexpr int kOwnPluginPriority = 100, kSnippetPriority = 90, kPairingPriority = 50,
                         kAutoIndentPriority = 40, kLineCommandsPriority = 30, kSnippetLayerPriority = 20,
                         kDiagnosticsLayerPriority = 10;

    CodeEditor& self;
    TextEdit* te;  // null once inert (the TextEdit destroyed, or the editor tearing down)
    CodeOptions opts;
    // Cleared by the destructor: a loop over host calls stops when the editor went under it.
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);
    std::unique_ptr<Highlighter> highlighter;
    std::vector<std::shared_ptr<TextEditPlugin>> editing;  // the editing plug-ins added
    std::shared_ptr<Plugin> plugin;
    std::shared_ptr<SnippetPlugin> snippetPlugin;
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
    DecorationLayerId diagLayer = DecorationLayerId::Invalid;
    bool registered = false;  // this editor holds its TextEdit's entry in the one-editor registry
    bool installed = false;  // setUp got past the gutter column (the point a second editor fails)
    bool gutterAdded = false;
    bool markersShown = false;  // some marker may be in the column (pushMarkers clears it then)
    // The lines whose markers the edit call being delivered may have changed (TextEdit maps the
    // others as the records move): line ranges in the document's current lines, or, past
    // kMaxMarkerRanges of them, every line (markersAll).
    static constexpr std::size_t kMaxMarkerRanges = 64;
    std::vector<std::pair<std::size_t, std::size_t>> markerRanges;
    bool markersAll = false;
    float gutterWidth = 0;
    bool fontPending = true;
    Context* timerCtx = nullptr;
    TimerId foldTimer = TimerId::Invalid;
    bool foldsDirty = false;
    bool foldsFull = true;  // the next refreshFolds scans the whole document
    // The lines (first, last, in the current document) the changes since the last fold refresh
    // touched (none: first > last), and the tab width the regions were computed with.
    std::size_t foldFirst = 1, foldLast = 0;
    int foldTab = 0;
    Stats stats;
    // The services' on-stale callbacks of replies gone stale, called (flushStale) once the
    // editor's state is consistent.
    std::vector<std::function<void()>> staleQueue;
    Completion comp;
    SnippetSession snip;
    HoverState hov;
    SignatureState sig;
    DefinitionState def;
    bool formatPending = false;  // a format reply is pending (it goes stale at the next change)
    // Typed text is the current input event's only: a job posted at each textInput forgets it.
    std::uint64_t typedSerial = 0;
    // Work a document change owes, run after the edit call returns (a posted job): the on-stale
    // callbacks it queued and diagnosticsChanged for the publishes applied at its end.
    // reopenOwed: a reset or a replacement seen inside the document's signals owes finishReopen
    // (run by the posted job or the next sync).
    bool flushPosted = false, diagOwed = false, reopenOwed = false;
    DecorationLayerId snippetLayer = DecorationLayerId::Invalid;
    ScopedConnection adjustingConn, changedConn, resetConn, visibleConn, viewConn, editedConn, goneConn, blurConn,
        restedConn, hoverEndedConn, pointerConn, menuConn, scrollConn;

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
    // reopen = beginReopen (no host code) + finishReopen (the services' close and open, the
    // on-stale callbacks, diagnosticsChanged); owedReopen = beginReopen + the rest posted.
    void reopen();
    void beginReopen();
    void finishReopen();
    void owedReopen();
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
    // Widens the lines the next fold refresh recomputes by a change (mapping them through it).
    void noteFoldLines(const TextChange& c);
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

    // Flushes the on-stale queue and rethrows the first exception from it.
    void flushOrThrow();
    // Posts (once) a job flushing the on-stale queue and emitting an owed diagnosticsChanged, for
    // work queued inside TextDocument::changed (whose handlers may not edit, and whose later
    // handlers a throw would skip). Without a Context the queue waits for the next flush.
    void postFlush();

    // ---- code_completion.cpp ----
    // Hooks: Primary+Space and the list's keys (true: consumed); the end of an input event that
    // edited (typing asks, filters or closes; other edits filter or close); input that moved the
    // carets (filters, or closes off the word).
    bool completionKey(const KeyEvent& k);
    void completionEdited();
    void completionSelectionChanged();
    // triggerCompletion: a session invoked at the primary caret's word.
    bool invokeCompletion();
    // A new session at `start`: the previous one ends (its replies stale, queued for flushStale).
    void startCompletion(TextPosition start, bool invoked);
    // Asks the services offering completion (only those in `only` when given) for the current
    // session; flushes the on-stale queue first. Returns whether one was asked.
    bool askCompletion(TriggerKind kind, const std::string& character, const std::vector<const Service*>* only);
    void onCompletionAnswer(Service& s, std::uint64_t serial, std::uint64_t revision, CompletionResult&& r);
    void mergeCompletion();
    // Filters the merged items by the prefix before the primary caret and shows them; ends the
    // session when the caret left the word (or, after a deletion, the prefix of a typed session
    // is empty). Skips the work when nothing changed since the last filter.
    void filterCompletion(bool deletion, bool resetHighlight = false);
    // Ends the session: its replies stale (queued for flushStale), the answers dropped, the list
    // closed. Runs no host code.
    void endCompletion();
    void showCompletionList();
    void hideCompletionList();
    bool ensureCompletionPopup();
    // Drops the popup's connections and pointers (the popup is destroyed or being removed).
    void forgetCompletionPopup();
    // Removes the popup from its window (the editor's end, or a TextEdit moved to another window).
    void removeCompletionPopup();
    void selectCompletionRow(std::size_t row);
    void moveCompletionHighlight(long by);
    void updateCompletionDetail();
    void acceptCompletion(std::size_t row);
    // A removed service's answer leaves the list.
    void completionServiceGone(Service& s);
    // The blanks (spaces and tabs) starting the line of `at`, up to `at` (counted as read).
    std::string indentBefore(TextPosition at);
    // Reads at most kWordWindow bytes before `caret` on its line into comp.text (counted).
    void readBeforeCaret(TextPosition caret);
    // After readBeforeCaret: the column where the identifier ending at the caret starts (the
    // window's start when it fills the window).
    std::size_t wordStartRead() const;
    // Whether `caret` is in the session's word (after readBeforeCaret(caret)).
    bool inCompletionWord(TextPosition caret) const;
    // Whether the byte at `p` is inside a string or comment span of the highlighter.
    bool inStringOrComment(TextPosition p) const;
    // The shown row of an item identity (npos when not shown).
    std::size_t shownRowOf(std::uint64_t gen, std::size_t index) const;
    // The session's start through a document change.
    void mapCompletionStart(const TextChange& c);
    // The editor's end or its TextEdit's: the popup removed, the session ended.
    void completionTearDown();

    // ---- snippet.cpp ----
    // Starts a session over `stops` (ended when it has no stop numbered above 0) and selects its
    // lowest non-zero stop at every insertion; else puts the carets at the $0 stops. Called in
    // the accept's input event, after its edit.
    void startSnippet(std::vector<SnippetRange> stops, std::size_t primaryCopy,
                      std::vector<std::pair<std::size_t, std::vector<std::string>>> choices);
    // Ends the session and clears its layer. Runs no host code.
    void endSnippet();
    bool snippetKey(const KeyEvent& k);
    void snippetEdited();
    void snippetSelectionChanged();
    // A document change for the session: kept with the call's others while they share the
    // document they were made in (each before the previous one), else the kept ones are mapped
    // first.
    void snippetChange(const TextChange& c);
    // Maps the stops through the pending changes in one pass (O(stops log changes + changes)).
    void mapSnippet();
    // Rebuilds byStart, rank, maxEnd and actives (O(stops log stops)).
    void indexSnippet();
    // Opens the completion list with a choice stop's options at the primary selection
    // (code_completion.cpp).
    void openChoiceList(const std::vector<std::string>& options);
    // Pushes the stops (all but $0) as Box decorations of class "snippet".
    void pushSnippet();
    // Selects every live range of stop `number` (true when there was one) and makes it the
    // active one.
    bool selectSnippetStop(std::size_t number);
    // Whether every selection lies inside (or at an edge of) a live stop.
    bool selectionsInSnippet() const;

    // ---- code_cards.cpp ----
    // Connects hoverRested, hoverEnded and contextMenuOpening (setUp).
    void connectCards();
    void disconnectCards();
    // The keys of the cards, definition and formatting (true: consumed): Escape (the hover card,
    // then the signature hint), Primary+Shift+Space, F12, Shift+Alt+F; any key closes the
    // nextDiagnostic card first.
    bool cardsKey(const KeyEvent& k);
    // The end of an input event that edited (`typed`: text was typed, its last byte `ch`).
    void cardsEdited(bool typed, char ch);
    void cardsSelectionChanged();
    // viewChanged: a refused open retried, a caret moved by code seen.
    void cardsViewChanged();
    // Blur, a document replacement: every card closes, the sessions end (their replies stale,
    // queued for flushStale). Runs no host code.
    void endCards();
    // The editor's end or its TextEdit's: endCards, the popups removed (te alive) or forgotten,
    // the timer cancelled.
    void cardsTearDown();
    // A removed service leaves the rounds (a lower answer may show now).
    void cardsServiceGone(const Service& s);
    // A document change: the definition and format replies go stale (queued).
    void cardsDocumentChanged();
    bool anyService(unsigned feature) const;

    // The services offering `feature` now (read now: host code) and accepted by `accept` (when
    // given), in priority order. False when the editor went or `still` turned false meanwhile.
    bool offering(unsigned feature, const std::function<bool(LanguageService&, const DocumentInfo&)>& accept,
                  const std::function<bool()>& still, std::vector<std::shared_ptr<Service>>& out);
    // Asks each of `asked` (a round): a new reply in its `slot` (the previous one stale, its
    // on-stale callback flushed before the request) delivering to `deliver`, then `call`. Stops
    // when the editor went or `still` turns false; a throwing request ends the round (`abort`)
    // and propagates. When the document's revision moved past the request's before a service is
    // asked (an on-stale callback edited), `rebuild` makes the request again (signature help, at
    // the primary caret), or, when empty, the round ends (`abort`): no service ever gets a
    // request older than the document. Returns whether one was asked.
    template <class T>
    bool askEach(const std::vector<std::shared_ptr<Service>>& asked,
                 std::shared_ptr<detail::ReplySlot<T>> Service::*slot,
                 void (LanguageService::*call)(const Request&, Reply<T>), const Request& req,
                 const std::function<void(const Service&, T&&)>& deliver, const std::function<bool()>& still,
                 const std::function<void()>& abort, const std::function<void(Request&)>& rebuild = {});

    void onHoverRested(TextPosition at);
    void onHoverEnded();
    void onPointerMoved(std::optional<TextPosition> at);
    void onHoverAnswer(const Service& s, std::uint64_t serial, std::optional<HoverInfo>&& info);
    // Whether `p` is in the shown card's range: the first answer's range, else the identifier at
    // the hovered position.
    bool inHoverRange(TextPosition p) const;
    // Builds the card's Labels for the current mode and opens (or closes, when empty) it.
    void showHoverCard();
    bool ensureHoverCard();
    void closeHoverCard();
    void scheduleHoverClose(double seconds);
    void cancelHoverTimer();
    void forgetHoverCard();
    void showDiagnosticCard(TextPosition at);

    bool startSignature(char trigger);
    // Asks for the session: the services offering signature help (those whose triggers hold
    // `trigger`, when not 0). Returns whether one was asked.
    bool askSignature(char trigger);
    void onSignatureAnswer(const Service& s, std::uint64_t serial, std::optional<SignatureHelpInfo>&& info);
    void evaluateSignature();
    void showSignature(const SignatureHelpInfo& help);
    void hideSignature();
    void endSignature();
    bool ensureSignaturePopup();
    void forgetSignaturePopup();
    void openSignaturePopup();

    bool askDefinition(TextPosition at);
    void onDefinitionAnswer(const Service& s, std::uint64_t serial, std::vector<Location>&& locations);
    void evaluateDefinition();
    void endDefinition();
    void goTo(std::vector<Location> locations);
    // Whether the cluster under the window point `pos` (at `at`, the nearest caret stop, or the one
    // before it) starts with an identifier byte.
    bool identifierUnder(TextPosition at, Vec2 pos) const;
    // The identifier around `at` (at most kWordWindow bytes each way), or nullopt.
    std::optional<TextRange> identifierAround(TextPosition at) const;

    // A reply of more than kMaxFormatEdits edits is applied as one replacement.
    static constexpr std::size_t kMaxFormatEdits = 1000;
    bool askFormat();
    void onFormatAnswer(std::uint64_t revision, std::vector<TextReplace>&& edits);

    // ---- code_diagnostics.cpp ----
    void publish(const std::shared_ptr<Sink>& sink, std::vector<Diagnostic> in, std::uint64_t revision);
    // Replaces a service's diagnostics with `in`, computed for `revision` (<= knownRevision):
    // mapped forward through the change log, or dropped when the log does not reach it. A change
    // emits diagnosticsChanged, or (emitNow false: inside the document's change signal) owes it
    // to postFlush.
    void applyPublish(Service& s, std::vector<Diagnostic> in, std::uint64_t revision, bool emitNow = true);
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
    // Notes the lines a change may have changed the markers of (markerRanges), and sets the
    // markers of those lines again from the records at the end of the edit call.
    void noteMarkerLines(const TextChange& c);
    void pushChangedMarkers();
    // Sets line's marker from the records starting on it (none: cleared), unless it is so already.
    void setMarkerOf(std::size_t line);
    void refreshGutterWidth();
    void mapDiagnostics(const TextChange& c);
    // TextEdit's decoration mapping of one range through one change.
    static void mapRange(TextRange& r, const TextRange& before, const TextRange& after);
    bool nextDiagnostic(bool forward);
    // Emits diagnosticsChanged; false when the editor went (or went inert) under a handler.
    bool emitDiagnosticsChanged();
};

}  // namespace wb::code
