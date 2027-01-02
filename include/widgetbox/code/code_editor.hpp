#pragma once
/// @file
/// widgetbox::code's composition helper: CodeEditor turns a TextEdit into a code editor
/// (highlighting, the editing plug-ins, line numbers, indentation folding, the code font) and
/// connects it to language services (diagnostics, completion, hover, signature help,
/// go-to-definition, formatting).

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "widgetbox/code/highlighter.hpp"
#include "widgetbox/code/language_service.hpp"
#include "widgetbox/code/lexer.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/text_edit.hpp"

namespace wb::code {

/// @addtogroup editor
/// @{

/// What a CodeEditor sets up. `languageId` empty means the lexer's name(); `tag` is set on the
/// TextEdit only when its tag is empty (the built-in themes give TextEdit.code the code font).
struct CodeOptions {
    std::string uri{}, languageId{};
    std::shared_ptr<const Lexer> lexer{};
    std::string tag = "code";
    bool autoIndent = true, pairing = true, lineCommands = true, lineNumbers = true, indentFolding = true,
         diagnosticsGutter = true;
};

/// A helper the host owns (not a widget), attached to one TextEdit for its life. It works
/// through the TextEdit's public hooks. One per TextEdit: a second one throws std::invalid_argument and
/// changes nothing (whatever its options, and even when a host removed the first one's plug-in);
/// the TextEdit is free again once its editor is destroyed.
///
/// - Setup: a Highlighter on the "syntax" layer (while there is a lexer), the editing plug-ins the
///   options enable (pairing 50, auto-indent 40, line commands 30; while there is a lexer), a
///   plug-in of its own (priority 100: completion, the cards' keys and Primary+click, F8/Shift+F8;
///   it comes before the snippet session's Escape, so the signature hint, priority 80 in the
///   design, closes first) and the snippet session's
///   (priority 90), a "snippet" decoration layer (priority 20), the line numbers, the tag, the
///   code font (installCodeFont, at construction when the TextEdit is in a Context, else at its
///   first visibleLinesChanged), a "diagnostics" decoration layer (priority 10) and, with
///   diagnosticsGutter, a "diagnostics" gutter column one line height wide (added again at the new
///   height when the line height changes). With indentFolding, the fold regions are
///   indentFoldRegions(document, tabWidth()), set at construction and kFoldRefreshSeconds after
///   the last change to the document (a Context timer). A refresh recomputes only the top-level
///   blocks the changes since the last one touched (from the last line before them with no
///   indentation to the first one after them) and keeps the other regions as TextEdit mapped
///   them; after a reset, a replacement or a tabWidth() change it scans the whole document.
/// - Direction: the TextEdit reads from the left (setTextDirection LeftToRight), stands as it does left to
///   right in an app laid out from the right too (setLayoutDirection LeftToRight), and shows Unicode's
///   invisible direction marks as boxes without obeying them (setDirectionMarksShown), so that code reads
///   as the compiler reads it ("Trojan Source"). An app that wants otherwise sets any of them on the TextEdit
///   after the editor is made. In the hover card, the signature hint, the completion list and the
///   diagnostics' messages a mark is written out ("[U+202E]"), and signatures, completion items and
///   the code in hovers and in signatures' documentation (HoverInfo::codeParts) read from the left, while prose
///   reads as its own letters do; an accepted item inserts its text as the service sent it.
/// - Phone keyboard: autocorrect and capitals are turned off on the TextEdit, each unless the app
///   called TextEdit::setAutocorrect or setCapitalization before. They stay off when the editor is
///   destroyed.
/// - Services (addService): each is opened on the document (LanguageService::open with a new
///   DocumentInfo and a sink of its own) when it handles() it. When the TextEdit's document is
///   reset (setText) or replaced (setDocument, seen by the document's identity and revision and
///   TextEdit::spanGeneration(), in every handler and call), every service is closed and opened
///   again with a new DocumentInfo (same uri), the diagnostics are dropped and every pending reply
///   goes stale. setUri and setLexer (when it changes the language id) do the same. Changes still
///   being delivered (announced by the document's adjusting, the editor's own changed handler
///   still to come, as when a host changed handler connected first reaches the editor) are not a
///   replacement. When the editor sees the reset or the replacement inside the document's reset
///   or changed signal (setText; a change to a document no longer shown; a missed change), it
///   only follows the new document there (documentInfo() is the new one, the diagnostics, the
///   completion list, the snippet session and the cards are gone, every pending reply is stale and
///   every sink closed) and runs no host code: the services' close and open, the on-stale
///   callbacks and diagnosticsChanged run after the edit call, from a job posted to the Context,
///   or first thing in the editor's next call or handler, whichever comes first. So a throw there
///   hides the reset from no other listener (a second view, the Highlighter, the plug-ins, the
///   host) and those callbacks may edit. Every service is told even when one throws from close or
///   open (it counts as closed, or as open: it still gets its close); the first exception
///   propagates (from the call, the posted job's Context::update, or the next call) after the
///   editor follows the new document, so no request pairs the old DocumentInfo with the new
///   document's revision.
/// - Requests: each request to a service makes that service's previous reply of the same kind
///   stale; a service removed, the document replaced or the editor or its TextEdit gone make
///   every pending reply stale; its Reply::onStale callback is then called once (before the new
///   request, for a superseded one). The callbacks of replies a document change or reset made
///   stale run after the edit call returns (a job posted to the Context, or the editor's next call
///   or handler), never inside TextDocument::changed or reset, so they may edit and a throw hides
///   the change from no other listener.
///   A service's features() and trigger strings are read at each decision, never cached.
/// - Diagnostics: each service's sink replaces that service's diagnostics; the union, clamped to
///   the document as TextEdit::setDecorations normalises ranges, is shown as Squiggle decorations
///   of class "error", "warning", "info" or "hint" with the tooltip "message (source code)" (or
///   "(source)", "(code)", or the message alone), and, per line, a gutter marker of the line's most
///   severe diagnostic by start line ("error", "warning" or "info"; hints get none) whose tooltip
///   is the line's messages joined by "\n". The diagnostics follow edits as decorations do
///   (TextEdit "Decorations": an insertion at either end stays outside, a deletion of the whole
///   range leaves it empty at the cut), and at the end of each edit call the markers of the lines
///   its changes left are set again from them (TextEdit's own marker mapping follows lines, not
///   ranges, and agrees with them on every other line; Stats::markersSet). A publish for an
///   older revision is mapped forward through the last DiagnosticSink::kMaxRevisionLag changes
///   (older, or from before the document was opened: dropped); a publish made while an edit is
///   still being delivered (for any revision) is applied at the end of that edit call, mapped to
///   the document as it is then, and its diagnosticsChanged is emitted after the edit call returns
///   (posted). diagnosticsChanged is emitted after each publish that changed the union (so also
///   from addService, setUri, setLexer and removeService when a service publishes or is removed:
///   these are commands, not setters).
/// - Completion (its plug-in at priority 100, above pairing and auto-indent; never in read-only):
///   typing an identifier character outside a session (or in another word) asks every service
///   offering completion (TriggerKind::Invoked); typing a character in a service's
///   completionTriggers asks those services (Character, the character) on an empty prefix after
///   it, and the first identifier character typed there asks the others (Invoked); typing inside
///   a string or comment (the highlighter's spans) asks nothing. Primary+Space (and
///   triggerCompletion) asks every one (Invoked) and shows on an empty prefix, in strings and
///   comments too. Typing in the same word filters locally; only a service whose last answer was
///   incomplete is asked again (Incomplete). Each answer keeps its first kMaxCompletionItems
///   items (the rest counted in Stats::completionItemsDropped); answers are merged by priority (a
///   later item with the same label and insert text is dropped; at most kMaxCompletionItems in
///   all) and filtered by the prefix before the primary caret: the prefix's first character must
///   match (ignoring case) at a word start of the item's filterText (else label: its start, after
///   a non-alphanumeric such as '_' or '.', or a camelCase hump) and the rest in order after it.
///   They are ordered by score (exact-case prefix, prefix, contiguous from a word start or every
///   character at a word start, other), then sortText (else label), then label. The list is a
///   dismissible Popup tagged "code-completion" in the TextEdit's window overlay (created at the
///   first answer to show, at least 240 wide, at most kCompletionRows rows, flipped to the side of
///   the word with more room and clamped to it, so it never covers the word's line; its press
///   passes through to the TextEdit), opened at the word's start with TextEdit::openPopupAt, with
///   a "code-completion-detail" Label showing the highlighted item's detail (hidden when empty).
///   Typing highlights the best match; an answer or a caret move keeps the highlighted item. No
///   match hides the list (the session goes on). While it is open: Up/Down, PageUp/PageDown
///   (kCompletionRows - 1) move the highlight, Enter and Tab accept, Escape closes it; a press on
///   a row highlights it and a double click accepts, as typing (TextEdit::typeText: an input event,
///   so edited is emitted and the caret revealed as for Enter). Before a key or a double click acts
///   on the list, the session is checked against the primary caret, so a caret moved by code
///   closes it (the key then goes to the TextEdit) and never accepts at another word. The accept
///   replaces the typed prefix at the primary caret with the item's text, or the item's range
///   (clamped to the document) when it holds the prefix on the caret's line, together with its
///   additionalEdits (those clashing with a replaced range dropped). At each other caret its
///   selection is replaced, or the bytes before it when they are the primary's typed prefix;
///   otherwise the text after that prefix is inserted. It is one applyEdits(EditMerge::Typing)
///   with the carets after the insertions, so it is one undo step with the typing it completes.
///   An answer asked at an older revision keeps no range and no additional edits (P11).
///   Completion reads at most a 256-byte window before the caret per keystroke
///   (Stats::completionBytesRead), never the caret's whole line; the one exception is a
///   multi-line snippet's accept, which also reads each caret line's leading blanks (all of them,
///   in 256-byte pieces). The session ends (the list
///   closes and its pending replies go stale, their on-stale callbacks called) on Escape, a press
///   outside, the caret leaving the word or a non-empty primary selection, a non-identifier
///   character, Backspace past an empty typed prefix, undo and redo, the TextEdit's blur, the
///   word scrolled out of view, setText and setDocument, a new session (a newer request) and a
///   request that throws. No hook reports a caret moved by code: it is seen at the next key,
///   layout that moves the view, input or answer (an answer then counts as stale); a pending
///   reply of a service that never answers goes stale (and its on-stale callback runs) at the
///   session's next end.
/// - Snippets: an accepted item marked `snippet` inserts its parseSnippet expansion at every
///   caret (each line after the first starting with the blanks that start the caret's line, the
///   snippet's own leading tabs on those lines turned into the indent unit: indentWidth() spaces
///   after setIndentUsingSpaces, else a tab), in the accept's one undo step, and starts a session
///   when it has a stop numbered above 0: every copy's lowest-numbered stop is selected (a
///   mirror's every occurrence too, so typing edits them together; a mirror of a placeholder holds
///   copies of its nested stops), and the stops other than $0 are shown as Box decorations of
///   class "snippet". Tab selects the next stop number at every copy, Shift+Tab the previous one
///   (the first stays); Tab past the last selects the $0 stops (each copy's end when it has none)
///   and ends the session. With the completion list open, Tab is the list's. Entering a choice
///   stop opens the completion list with its options (no request, no filtering); accepting one
///   replaces the stop's text at every copy as an undo step of its own, and the session goes on;
///   any selection or text change closes that list. The session keeps its own stop ranges
///   through edits, mapped once per edit call (O(stops + changes), at most kMaxSnippetStops stops
///   per snippet): typing at an edge of the active stop (or a placeholder it is nested in) grows
///   it, the other stops move as decorations do, and a stop inside text an edit removed is dropped
///   (Tab skips it). Edits elsewhere (other views, host or service edits, an accept's additional
///   edits) only move the stops. It ends on Escape (consumed), Tab past the last stop, a
///   selection outside every stop (its edges included; also seen at the next Tab when code moved
///   it), undo and redo, read-only (at the next Tab), a document replacement, a new snippet
///   accepted, and the editor's or the TextEdit's end. A snippet without stops above 0 puts the
///   carets at its $0 (or its end).
/// - Hover: when the pointer rests on the text (TextEdit::hoverRested), every service offering
///   hover is asked at that position, and the hover card (a Popup tagged "code-hover" in the
///   window overlay, not dismissible, at most kCardMaxWidth by kCardMaxHeight, taller content
///   scrolling inside it) shows at once the messages of the diagnostics there
///   ("code-hover-diagnostic" Labels, as their tooltips), then each answer's text as it comes, in
///   service priority order (a code-only answer, with a language, in a "code-hover-code" Label;
///   the others plain; all wrapped). It opens below the hovered word, or above it when the
///   primary caret is on a later line (and as Popup flips when there is no room), so it never
///   covers the hovered line; an empty card does not open. Its range is the first answer's
///   HoverInfo::range, else the identifier hovered. When the hover ends (TextEdit::hoverEnded)
///   with the card shown and the pointer still over the text, the round goes on, following the
///   pointer (TextEdit::pointerMoved): while it moves inside the range the card stays, a new rest
///   there keeps it and asks nothing, and with no rest it closes kHoverSeconds +
///   kHoverCloseSeconds after the last move (or after the hover ended, when the view moved under
///   a still pointer); as soon as it moves off the range (or off the text) the pending answers go
///   stale and the card closes kHoverCloseSeconds later unless the pointer reaches it first (a
///   rest elsewhere is a new hover). Otherwise (the pointer left the TextEdit) the pending answers
///   go stale and the card closes kHoverCloseSeconds later unless the pointer is over it (then
///   kHoverCloseSeconds after it leaves). It closes at once on a key (Escape included), typing, a scroll, blur, a
///   document replacement and the editor's end. No hover is asked while the completion list is
///   open. nextDiagnostic shows the messages at the diagnostic it moved to in the same card, which
///   closes at the next key, edit or selection change.
/// - Signature help: typing a character of a service's signatureTriggers (default "(,"; outside
///   strings and comments) asks those services, and Primary+Shift+Space (and triggerSignatureHelp)
///   asks every service offering it; that starts a session on the caret's line. The hint (a Popup
///   tagged "code-signature": the label before the active parameter, the active parameter tagged
///   "active-parameter" and the rest, as running text that wraps; then the signature's and the
///   parameter's documentation in "code-signature-doc" Labels, hidden when empty) sizes to its
///   text up to the window's width and opens above the primary caret (Placement::Above). It
///   shows the highest-priority non-empty answer (a lower one only when every higher one answered
///   empty). While the session runs, every edit asks every service again (the newer request makes
///   the older replies stale; an edit that moves the caret to another line, Enter in a multi-line
///   call, moves the session there), and so does a caret move on the line across ',', '(' or ')';
///   ')' typed hides the hint at once until an answer shows it again. The session ends (its
///   replies stale, the hint closed) on an answer where every service answered empty, Escape, a
///   caret move to another line, blur, a document replacement and the editor's end.
/// - Go-to-definition: F12, Primary+click with an identifier under the pointer (consumed only
///   while a service offers definitions; otherwise the click is TextEdit's) and a "Go to
///   Definition" item added to the TextEdit's context menu (contextMenuOpening, while a service
///   offers definitions) ask every service offering it. The highest-priority non-empty answer is
///   used: every location is emitted through definitionsFound (this document's first); then the
///   first location in this document's uri is selected (start to end) and revealed, as input,
///   or, with none, the first location is emitted through definitionRequested (the host opens
///   it). The replies go stale when the selections or the document change before they come.
/// - Formatting: Shift+Alt+F (and formatDocument) asks the highest-priority service offering it.
///   Its edits, cut down to the lines they change (more than 1000 edits first joined into one
///   replacement of the range they span), apply as input in one applyEdits (EditMerge::Never: one
///   undo step) with the selections mapped through them, so a caret on a line the formatter left
///   alone keeps its place, when the document is still at the request's revision; the reply goes
///   stale at the document's next change (counted in Stats::formatDropped), and a reply with
///   overlapping edits is dropped whole (counted too).
/// - Escape order: the completion list (a dismissible popup takes Escape first), then the hover
///   card, then the signature hint, then the snippet session, then the TextEdit's own Escape; each
///   press closes one.
/// - Keys (its plug-in, while the TextEdit is focused): Primary+Space completion (left to the host
///   when no service offers it), Primary+Shift+Space signature help, F12 go-to-definition,
///   Shift+Alt+F formatting (each left to the host when no service offers it), F8 and Shift+F8
///   nextDiagnostic.
/// - Host code: services, signal handlers and lexers may throw, re-enter or destroy the editor or
///   the TextEdit; every call holds a Context::DispatchGuard (when the TextEdit is in a Context)
///   and checks it is still alive after host code. An exception propagates with the editor
///   consistent.
/// - Accessibility: the TextEdit describes itself (a TextArea, see TextEdit). The
///   completion list, while open, is a List whose rows in view are its parts (ListItem, named by
///   the item's label, selected while it is the highlighted, current, item). The hover card and
///   the signature hint are Tooltip nodes, read through their Labels. The gutter columns
///   (line numbers, folding, diagnostics) are drawn by the TextEdit and are no nodes
///   (decorative; a diagnostic's text is reachable through the hover card and nextDiagnostic).
/// - Lifetime: after TextEdit::destroyed it closes every service's document and is inert (every
///   command returns false, every query is empty). Its destructor, while the TextEdit is alive,
///   removes its plug-ins, its decorations, fold regions, gutter column and popups (the
///   completion list, the hover card and the signature hint) and closes the documents.
class CodeEditor {
public:
    /// The most completion items kept per answer (after merging).
    static constexpr std::size_t kMaxCompletionItems = 2000;
    /// The most rows the completion list shows at once (PageUp/PageDown move by one less).
    static constexpr std::size_t kCompletionRows = 10;
    /// Seconds after the last change before indentation folding is recomputed.
    static constexpr double kFoldRefreshSeconds = 0.3;
    /// Seconds after the hover ends before the hover card closes.
    static constexpr double kHoverCloseSeconds = 0.3;
    /// The widest and tallest a hover card grows (layout units; longer text wraps, taller content
    /// scrolls inside it).
    static constexpr float kCardMaxWidth = 480, kCardMaxHeight = 320;

    explicit CodeEditor(TextEdit& edit, CodeOptions options = {});
    ~CodeEditor();
    CodeEditor(const CodeEditor&) = delete;
    CodeEditor& operator=(const CodeEditor&) = delete;

    /// The TextEdit (null once it is destroyed).
    TextEdit* textEdit() const;
    /// The highlighter (null without a lexer or once inert).
    Highlighter* highlighter() const;
    /// Switches the lexer: the highlighter and the editing plug-ins follow; when the language id
    /// comes from the lexer, the services are closed and opened again. The same lexer does nothing.
    CodeEditor& setLexer(std::shared_ptr<const Lexer> lexer);
    /// Adds a service at `priority` (higher first; ties in the order added) and opens the document
    /// in it when it handles it. Adding one already added (or null) does nothing.
    CodeEditor& addService(std::shared_ptr<LanguageService> service, int priority = 0);
    /// Closes the document in the service, drops its diagnostics and stales its replies; false
    /// when it was not added.
    bool removeService(const LanguageService& service);
    /// The document the services are opened on now (null once inert).
    const std::shared_ptr<const DocumentInfo>& documentInfo() const;
    /// Changes the uri: the services are closed and opened again. The same uri does nothing.
    CodeEditor& setUri(std::string uri);

    /// Starts a completion session at the primary caret's word and asks every service offering
    /// completion (TriggerKind::Invoked at the caret); the list shows on an empty prefix. Returns
    /// whether one was asked.
    bool triggerCompletion();
    /// Starts a signature-help session on the primary caret's line and asks every service
    /// offering signature help; false when none does.
    bool triggerSignatureHelp();
    /// Asks every service offering definitions at the primary caret (at `at`); false when none
    /// does. The answer selects and reveals a definition in this document or emits
    /// definitionRequested for another one.
    bool goToDefinition();
    bool goToDefinition(TextPosition at);
    /// Asks the highest-priority service offering formatting for the whole document; false when
    /// none does or the TextEdit is read-only.
    bool formatDocument();
    /// Puts the caret at the start of the next (previous) diagnostic after (before) the primary
    /// caret, wrapping, and reveals it; false without diagnostics.
    bool nextDiagnostic(bool forward = true);
    /// Every service's diagnostics, as mapped through the edits since they were published, by
    /// start (ties: higher service priority first, then as published).
    std::vector<Diagnostic> diagnostics() const;
    /// Those at p: start <= p < end, or empty at p.
    std::vector<Diagnostic> diagnosticsAt(TextPosition p) const;
    /// Whether the completion list is open, and its labels in the order shown (empty when closed).
    bool completionOpen() const;
    std::vector<std::string> completionLabels() const;
    /// Whether the hover card (hover or nextDiagnostic) and the signature hint are open.
    bool hoverOpen() const;
    bool signatureOpen() const;

    /// A definition in another document (the host opens it).
    Signal<const Location&> definitionRequested;
    /// Every location of a go-to-definition answer, this document's first (then as answered),
    /// before the editor jumps or emits definitionRequested (a host may show them all).
    Signal<const std::vector<Location>&> definitionsFound;
    /// After a publish (or a service's removal) changed diagnostics().
    Signal<> diagnosticsChanged;
    CodeEditor& onDefinitionRequested(std::function<void(const Location&)> fn) {
        definitionRequested.connect(std::move(fn));
        return *this;
    }
    CodeEditor& onDefinitionsFound(std::function<void(const std::vector<Location>&)> fn) {
        definitionsFound.connect(std::move(fn));
        return *this;
    }
    CodeEditor& onDiagnosticsChanged(std::function<void()> fn) {
        diagnosticsChanged.connect(std::move(fn));
        return *this;
    }

    /// Counted work: requests made, replies that went stale before they were answered (once each:
    /// superseded, the service removed, the document replaced, the editor going; a call on a stale
    /// reply never reaches the editor), completion items scored and dropped, format answers
    /// dropped (stale after a document change, or with overlapping edits), the document bytes
    /// completion read (a bounded window before the caret per keystroke, never the caret's whole
    /// line; a multi-line snippet's accept also reads each caret line's leading blanks), and the
    /// snippet stops a session visited (mapping, selection checks, Tab, the layer: O(stops +
    /// carets) per edit call or key), the diagnostics pushed to the decoration layer (each one
    /// once per publish that changed them) and the gutter markers set or cleared one by one (per
    /// publish at most one per line holding a diagnostic; per edit call those on the lines it
    /// changed), and the lines the fold refreshes read (every line at attach, after a reset or a
    /// replacement and when tabWidth() changed; else the top-level blocks the changes since the
    /// last refresh touched, with the top-level lines bounding them).
    struct Stats {
        std::uint64_t requests = 0, staleReplies = 0, completionItemsScored = 0, completionItemsDropped = 0,
                      formatDropped = 0, completionBytesRead = 0, snippetStopsVisited = 0, diagnosticsPushed = 0,
                      markersSet = 0, foldLinesScanned = 0;
    };
    const Stats& stats() const;
    void resetStats();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// @}

}  // namespace wb::code
