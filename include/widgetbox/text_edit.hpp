#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "widgetbox/backend.hpp"
#include "widgetbox/event.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/input_filter.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/text_document.hpp"
#include "widgetbox/text_edit_hooks.hpp"
#include "widgetbox/text_search.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

/// @addtogroup text
/// @{

class Button;
class Label;
class Menu;
class Row;
class TextEdit;
class TextField;

namespace detail {
struct CodeKeyboard;  // a CodeEditor's keyboard options (src/code/code_detail.hpp)
}

/// How a TextEdit breaks long lines: Off scrolls horizontally, Viewport wraps rows to the text
/// box's width (vertical scrolling only).
enum class WrapMode { Off, Viewport };

/// Counters for counted tests and profiling (TextEdit::stats). linesLaidOut counts each line
/// (re)laid out, wrapLinesMeasured each line split into wrapped rows (laid out, re-wrapped at a new
/// width, or measured by stops only to refine an estimate), chunksMeasured each
/// FontProvider::caretStops call for a chunk, segmentsBuilt each segment (a chunk's part on one
/// row) made by wrapping instead of kept from the line's previous layout, segmentsShaped
/// each TextCache::shape call for a segment (re-shapes after an atlas eviction included), and
/// textBytesRead the bytes the view copied out of the document (laying out, shaping, moving by
/// words and Home, searching for Primary+D), and selectionsMapped each selection moved through a
/// document change one by one (only those on the change's lines; the later ones just shift lines),
/// or, for this view's own edits (typing, deleting, pasting, undo, redo, Replace All), once per edit
/// for all its changes together (each selection at or after its first change).
/// Find: linesSearched counts each line searched to its end, searchSteps the search steps the
/// match highlights took (see findAll), findItemsMapped each match and pending piece moved through
/// a batch of document changes, and matchesPainted each match whose rectangles were painted.
/// lineLengthsRead counts each line length the view asked the document for (to estimate wrapped
/// rows), and lineEntriesMoved each entry of the view's per-line tables (row counts, estimate
/// flags, line lengths, layout slots) moved or copied as lines are added or removed, plus each
/// line of the row map's prefix sums rebuilt (once after a batch of such changes); the span
/// layers' per-line tables count here too. spansMapped counts each span moved through a document
/// change one by one (those on the change's first and last lines; the later lines' spans move with
/// their lines). decorationsMapped counts each decoration moved through a document change (see
/// "Decorations": those that may meet the change's lines, plus every later one when the change
/// adds or removes lines), and decorationsPainted each decoration whose rects were made for a
/// row in view (decorations wholly outside the row's columns in view are skipped uncounted).
/// markersMapped counts each gutter marker a document change visits (see "Gutters": those on the
/// change's lines, plus every later one when the change adds or removes lines), and foldsMapped
/// each folding region (see "Folding": the regions holding the change's first line and those
/// starting on its lines, plus every later one when the change adds or removes lines).
/// spanCompactions counts each pass that rebuilds a span layer's pool (see "Styled ranges"; one
/// costs O(lines + spans), and only after more than half the pool, and at least a span per 8 lines,
/// went unused).
struct TextEditStats {
    std::uint64_t linesLaidOut = 0, segmentsShaped = 0, wrapLinesMeasured = 0, linesSearched = 0,
                  chunksMeasured = 0, textBytesRead = 0, segmentsBuilt = 0, selectionsMapped = 0,
                  searchSteps = 0, findItemsMapped = 0, matchesPainted = 0, lineLengthsRead = 0,
                  lineEntriesMoved = 0, spansMapped = 0, decorationsMapped = 0,
                  decorationsPainted = 0, markersMapped = 0, foldsMapped = 0, spanCompactions = 0;
};

/// A TextEdit's find and replace bar (typeName "TextFindBar"), built only by its TextEdit on the
/// first openFind() as its child, and placed over the viewport's top corner where the
/// layout ends (the right one, in a right-to-left layout the left one),
/// TextEdit::kFindBarMargin inside it (not scrolled). Its width is
/// min(viewport width - 2 * kFindBarMargin, max(TextEdit::kFindBarWidth, its measured width)).
///
/// Rows: the find field (placeholder "Find", TextInputKind::Search), the toggles "Aa" (match
/// case), "W" (whole word) and ".*" (regular expression) (typeName "FindToggle", Checked while
/// on), and the close button; the status Label ("3 of 120", "120 results", "No results", "120+
/// results" while the search is not complete or stopped at SearchPattern::kMaxMatches, "? of
/// 20000+" for a match Next found past that limit, or the pattern's error, then tagged
/// "find-error") with the Previous and Next buttons, at the end of the first row when they fit
/// and on a row of their own (the last) otherwise; and the replace row (the replace field,
/// placeholder "Replace", a Text keyboard; the "Replace" and "Replace All" buttons),
/// shown after Primary+H and never in read-only mode.
///
/// Keys while the bar holds the focus: Enter in the find field finds the next match, Shift+Enter
/// the previous one; Enter in the replace field replaces the current match; Primary+Alt+Enter
/// replaces all; F3 and Shift+F3 find the next and previous; Alt+C, Alt+W and Alt+R flip the
/// toggles; Primary+F focuses the find field (selecting its text), Primary+H shows the replace row
/// and focuses it; Escape closes the bar (focus returns to the TextEdit). A press on the bar's
/// background is consumed (it never reaches the text), and a drag or the wheel over a disabled part
/// of the bar does not scroll the text. Editing the find text searches after
/// TextEdit::kFindDebounceSeconds; a toggle searches at once.
///
/// The texts are the library's (Context::strings) and follow a change of them. One that the app
/// sets itself (the placeholder of findField(), a button's tooltip) stays as the app set it; the
/// status is written again whenever the search or the selection changes.
class TextFindBar : public Widget {
public:
    /// Only TextEdit can make one, so only TextEdit can build its find bar.
    class Passkey {
        Passkey() = default;
        friend class TextEdit;
    };
    TextFindBar(Passkey, TextEdit& owner);
    ~TextFindBar() override;

    /// The fields and the status. An app that removes one of these children, or the row that holds it,
    /// must not ask for it again; the bar works on without it.
    ///@{
    TextField& findField() const { return *find_; }
    TextField& replaceField() const { return *replace_; }
    Label& status() const { return *status_; }
    ///@}
    /// Whether the replace row shows; false once an app removed it.
    bool replaceShown() const { return replaceShown_ && replaceRow_; }

    /// The rows; the status and Previous/Next end the find row when the available width allows.
    Size measure(Size available) override;
    void arrange(Rect r) override;
    bool handleEvent(const Event& e) override;
    /// Widget::setTooltip, returning this type for fluent chains.
    TextFindBar& setTooltip(std::string text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    TextFindBar& setTooltip(RichText text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    TextFindBar& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }
    std::string_view typeName() const override { return "TextFindBar"; }

protected:
    /// Accessibility: a Toolbar named "Find" (unless it has a label).
    void describeAccessibility(AccessInfo& out) const override;
    void stringsChanged() override;
    void afterLayout() override;

private:
    friend class TextEdit;
    /// Shows or hides the replace row (never shown in read-only mode).
    void showReplace(bool on);
    /// The toggles' Checked states from the options.
    void showOptions(SearchOptions o);
    SearchOptions options() const;
    /// Whether the status row fits at the end of the find row at this content width.
    bool navInline(float contentWidth);
    /// Words the fields and buttons from Context::strings, but not what the app worded itself.
    void refreshTexts();
    /// Whether they were worded from other strings, or for other modifiers.
    bool textsOutdated() const;

    TextEdit& owner_;
    Row* findRow_ = nullptr;
    Row* navRow_ = nullptr;
    Row* replaceRow_ = nullptr;
    TextField* find_ = nullptr;
    TextField* replace_ = nullptr;
    Label* status_ = nullptr;
    Button* toggles_[3] = {nullptr, nullptr, nullptr};  ///< case, whole word, regex
    bool replaceShown_ = false;
    enum ButtonIndex : std::size_t { Close, Previous, Next, Replace, ReplaceAll, ButtonCount };
    std::array<Button*, ButtonCount> buttons_{};
    /// Makes the rows, find_, replace_, status_, toggles_ and buttons_ null when the app removes
    /// their widget.
    std::array<ScopedConnection, ButtonCount + 9> partGone_;
    std::shared_ptr<const Strings> textsFrom_;  ///< the strings the texts were made from
    bool textsApple_ = false;                   ///< and the modifiers
};

/// A multi-line text editor over a TextDocument (typeName "TextEdit", Role::TextEdit). It is a
/// ScrollArea with no child per line: only the rows in the viewport are laid out and painted.
///
/// Layout: the text box is bounds() inset by the style's padding, and by the gutter's width (see
/// "Gutters") after the left padding (in a right-to-left layout the padding is turned round, and the
/// gutter is at the right); the padding is part of the
/// scrolled content, so at the largest offset the last row sits entirely above the bottom
/// padding. measure() is {kMinContentWidth, rows * lineHeight()} plus the padding and the
/// gutter's width, where rows is
/// the row count clamped to setHeightInLines(minLines, maxLines) (default 3, 3; maxLines 0 is
/// unbounded), and the height clamped to the available height. While wrapping is off the content
/// is as wide as the widest line laid out so far plus kCaretWidth (it grows as lines are seen;
/// setText and setDocument reset it).
///
/// A line is laid out as chunks of at most kChunkBytes bytes (cut after the last space within the
/// final 256 bytes of a full chunk, else at a cluster boundary there chosen by the bytes around it,
/// so the cuts after an edit move with the text even in a line without spaces, else at the last
/// code-point boundary before the limit), at every tab, and where a span's font family starts or
/// ends (see "Styled ranges"; the chunk is measured and shaped in that family). Each chunk has its own
/// FontProvider::caretStops, and is shaped (TextCache::shape) only when it is first painted, so
/// painted glyphs and caret stops always agree. A tab is a chunk
/// of its own, never shaped: it advances to the next multiple of tabWidth() space advances
/// strictly after the pen, measured from the row's start. Shaping and kerning restart at every
/// chunk. An edit lays its line out again, measuring only the chunks whose bytes changed. At most
/// kLayoutCacheLines laid-out lines are kept (the least recently painted are dropped); a font,
/// scale, theme or tab-width change drops them all.
///
/// Wrapping (setWrapMode): Off (the default) scrolls horizontally; Viewport breaks each line into
/// rows as wide as the text box and scrolls vertically only. Rows break, from each chunk's caret
/// stops, where a label's lines do: by Unicode's rules (UAX #14, see TextOptions::wrap) and
/// Context::setWordBreaker. Spaces and tabs at a break hang past the edge rather than start a row. A
/// piece wider than the row breaks before the first character that does not fit; every row holds at
/// least one character and every line at least one row. A segment (a
/// chunk's part on one row) is shaped on its own, and continuation rows start at x 0 (tabs then
/// align to the row's start). After a width, font or wrap-mode change every line's row count is
/// an estimate (ceil(bytes * 0.6 * fontSize / width), so the scrollbar is right on average at
/// once; the view keeps every line's length while wrapping, so a width change asks the document
/// for none of them); the visible lines are measured exactly at each layout and the rest
/// kWrapBatchLines per update() on a 0-delay Context timer (by caret stops only, never shaped)
/// until none is estimated; the timer stops when wrapping is turned off and with the widget.
///
/// Direction: a line with right-to-left letters or direction marks in it, or one that reads right
/// to left (setTextDirection), is a mixed line: its text is ordered on each row by Unicode's rules
/// (UAX #9), also cut into chunks where the direction changes, and every row still starts at the
/// text box's left edge. In a right-to-left layout (Widget::layoutDirection) every row ends at the text box's
/// right edge instead, whatever it reads like, and scrollOffset().x counts from there; tab stops are still
/// counted from the row's left end. Where a row that wraps ends at the edge the rows start at (a right-to-left
/// row, or a left-to-right one in a right-to-left layout), the blanks at its end hang outside the box, so that
/// its text is at the edge; a caret after them is drawn at the edge, inside. On the line's last row only those
/// that do not fit hang. A line that does not fit is scrolled from its paragraph's start: that
/// stays in view, or as far out of it, when the line or the box changes and the caret allows it.
/// Positions, selections() and edits always count in the text's order. Where the
/// direction changes, one position has two places on screen, and the caret keeps to the text it
/// came from: after typing it stands with what was typed, after a removal where the removed text
/// was. What is drawn on a range (the selection, matches, decorations, span backgrounds) is one box
/// for each part of it that is shown together. Letters that join do not join across a chunk's edge.
/// A FontProvider that tells no directions (CaretStop::before is NaN) keeps every line in the
/// text's order. A line that is not mixed costs nothing of this. Direction marks can be shown and
/// not obeyed instead (setDirectionMarksShown): each is then a box in the "direction-mark" part's background,
/// border and radius with its code in the part's foreground, drawn over the row's backgrounds, so that a
/// selected one shows the selection behind and around it. Its size comes from the font, not from the
/// part's padding, and it never makes a row higher.
///
/// Scroll anchoring: whenever row counts change above the first visible row (refined estimates, a
/// width change, an edit or an appendText trimming the oldest lines, with wrapping on or off), the
/// next layout keeps the first visible row's text at the same y. setScrollOffset, a reveal and
/// following the tail on appendText take precedence; a scroll by input in between is kept.
///
/// Selections: selections() is sorted, never overlapping and never empty (at least one
/// selection); primary() is the one scrolling and caret() follow. Programmatic changes emit
/// nothing; input emits selectionChanged once per event. Every change to the document, from any
/// source, maps the selections through it (a position after it moves with it, one inside a
/// removed range goes to its start, a caret at the exact insertion point of a change made by code
/// or by another view stays before the inserted text). The document's reset (setText) collapses
/// the selections to {0, 0} and ends a drag.
///
/// Keys (while focused; Primary is Modifiers::primary, Ctrl or Cmd by Context::appleModifiers(),
/// without Alt, as in TextField):
/// Left/Right move by caret stop (Primary: by word, TextField's word classes), crossing line ends;
/// in a mixed line (see "Direction") they go the way they point over what is shown, and past the
/// row's edge into the next row where the paragraph ends on that side, else into the one before (an empty
/// line reads the way the layout runs, unless setTextDirection says);
/// Up/Down by visual row, keeping a sticky x; Home on a line's first row goes to the line's first
/// non-blank, then to column 0, and on a continuation row to the row's start; End goes to the row's
/// end (before the spaces hanging at a break at spaces; at the line's end on its last row);
/// PageUp/PageDown by the text box's whole rows minus one; Primary+Home/End to the document's ends.
/// A caret at a row break that End, Up/Down or a click past a row's end put there is drawn (and
/// moves on) at the end of the earlier row; typing there inserts before the break. Shift extends
/// the selection; without it Left/Right collapse a selection to its start or end (in a mixed line
/// to its edge on that side; over several lines the direction of the caret's line says which end
/// each key goes to). Every move by key reveals the primary caret. With several selections
/// every move applies to each (each keeps its own sticky x and row affinity), and selections that
/// meet merge.
/// Editing (every edit applies at every selection as one TextDocument::applyEdits, an undo step
/// that restores the selections it began with, and reveals the primary caret):
/// - Typed text (TextInputEvent, its control characters dropped except tab and line breaks)
///   replaces the selections; a run of it is one undo step
///   (EditMerge::Typing), ended by any caret move, click, focus change or other edit.
/// - Backspace/Delete remove the selection, else one caret stop (a whole cluster) before or after
///   the caret, joining lines at a line's ends (Primary: to the word's edge); with nothing to
///   remove they still reveal the caret. A run of plain
///   Backspaces, or of plain Deletes, is one undo step (EditMerge::Deleting).
/// - Enter (plain or with Shift) inserts `"\n"`; with Ctrl, Cmd or Alt it is left to the host.
///   After setEnterSubmits(true) plain Enter emits `submitted` and inserts nothing; a repeat (Enter
///   held) does not submit again.
/// - Tab inserts the indent unit (`'\t'`, or indentWidth() spaces after setIndentUsingSpaces);
///   when a selection spans lines it indents every line the selections touch (a selection ending
///   at a line's start does not touch that line) and the selections stay over them. Shift+Tab
///   removes a tab, or up to indentWidth() leading spaces, from each line the selections touch.
///   Tab and Shift+Tab with Ctrl, Cmd or Alt are never consumed (Ctrl+Tab is the way out of a
///   Tab-inserting editor), and setTabMovesFocus(true) leaves them all to the window.
/// - Primary+A selects all, +C copies, +X cuts, +V pastes (the clipboard of the context's
///   PlatformBackend; without one, none of them does anything), +Z undoes, +Shift+Z and +Y redo.
///   Enter, Tab, Shift+Tab, cut, paste and the word deletions are one undo step each.
///   Copy and cut join the selections with '\n' (no separator after a whole line); an empty
///   selection contributes its caret's whole line with its line break, each caret line once, a
///   selection inside or across it taken with it, and cut removes the same text (the last line
///   with the line break before it). Paste of this view's own copy puts one piece at each
///   selection when there are as many, else one run of touching pieces at each when there are as
///   many runs (so a cut then a paste restores the text); a piece of whole lines at a caret goes
///   above the caret's line, the caret keeping its column (also at a single caret). Other text
///   with as many lines as there are selections (split at line breaks; a final break ends the
///   last line) goes one line each; otherwise the whole text goes to every selection.
/// After every edit the selections that meet merge (two carets that Backspace brings together
/// become one).
///
/// Multiple cursors: Alt+click adds a caret (Alt+double click a word, Alt+triple click a line)
/// and Alt+drag adds a selection; the added one is the primary. Alt+click on one of several
/// carets removes it. Alt+Shift+drag, or a drag with
/// the middle button, is a column selection replacing the others: one selection per visual row
/// between the press and the pointer, from the press's x to the pointer's x on each row (by x,
/// so proportional fonts work; a row ending before the press's x gets a caret at its end), the
/// primary on the pointer's row. Shift+Alt+Up/Down add a caret on the row above the topmost
/// caret or below the bottommost one, at its sticky x (the new caret is the primary).
/// Primary+D is addNextOccurrence(). Escape first closes an open find bar (focus stays here),
/// else, with several selections, keeps only the primary (consumed); otherwise it bubbles.
/// A, C, V, X, Z and Y with Alt alone are not consumed; Space is consumed only plain or with Shift
/// (Ctrl, Cmd or Alt with Space reach the host's bindings); gamepad input is not consumed.
/// edited is emitted after each such edit by input and by the public edit commands (cut, paste,
/// undo, redo, replaceCurrent, replaceAll, typeText), once per event or call, after
/// selectionChanged; never for setText, appendText, applyEdits and insertText called by code or
/// edits made through the document by code.
///
/// IME composition (TextEditingEvent, while focused), as in TextField: the preedit is drawn
/// inline in place of the primary selection (at its start when the selection spans lines, which
/// then shows nothing), underlined, with the primary caret at the composition's cursor; the other
/// selections show nothing until the commit. The commit (a TextInputEvent) is typed at every
/// selection as an undo step of its own (also when it arrives in the event right after an empty
/// composition). While composing, every key-down is consumed without effect except Tab, Escape,
/// Back, PageUp and PageDown, which bubble. textInputArea() is the primary caret's row across the
/// text box with the caret's x (inside the preedit). Blur, a press, setSelections, setDocument,
/// setText and a document change touching the lines of the primary selection abandon the
/// composition (the platform is told: PlatformBackend::clearComposition); a change elsewhere (an
/// appended log line) only moves it. An empty composition ends it.
///
/// Read-only (setReadOnly(true)): moving, selecting, copying and scrolling work; typing, cut,
/// paste, undo, redo, Backspace, Delete, Enter and Tab are refused and their keys bubble (so does
/// every letter key without Primary); edits by code still apply. acceptsTextInput() is false, so
/// phones show no keyboard. An Enter that submits (setEnterSubmits) still does (it edits nothing).
///
/// Public calls that edit (setText, appendText, cut, paste, undo, redo, applyEdits, insertText,
/// typeText) hold a Context::DispatchGuard, so a document handler may remove the editor during them.
///
/// Logs and consoles: appendText adds text at the document's end without recording it, so the
/// undo history is kept (TextDocument's end-append rule); a caret at the end stays before the new
/// text. When the view was scrolled to the bottom before the append, it stays at the bottom.
/// appendLine does the same with each text on a line of its own.
/// setLineLimit(n) (0, the default: none) removes the oldest lines past n in the same edit as an
/// append (an unrecorded edit that is not only an end-append, so the history is cleared).
///
/// Pointer (Alt and the middle button: see "Multiple cursors"): a mouse or pen press puts the
/// caret at the nearest stop of the row under it (Shift extends), a drag selects (by words after
/// a double click, by lines after a triple click), auto-scrolling (ScrollArea::autoScroll, on a
/// kAutoScrollFrame Context timer) while the pointer is near or past the viewport's edge; a
/// double click selects the word, a triple click the line with its line break. The cursor is
/// IBeam except over the scrollbars.
/// - Drag and drop (drag_drop.hpp), as TextField's: a mouse or pen press inside the primary
///   selection (primary button, a single click, no Shift or Alt) that travels past
///   kDragThreshold drags its text (kTextFormat; the other selections are not dragged); released
///   without travelling, it puts one caret at the press. Touch never starts a text drag. A
///   read-only editor allows Copy only, else Copy and Move. The editor takes plain-text drops
///   (an OS drag with text, or an in-app drag whose data holds kTextFormat and no other format;
///   other drags are left to the ancestors) while enabled, editable and dropEnabled(), unless a
///   DropHandler is set on it, which then alone answers: over
///   it a caret shows at the stop under the pointer (dropCaret(); the selections stay until the
///   drop, and ScrollArea's drag auto-scroll applies), and the drop inserts the text through the
///   edit gate as one undo step (an input edit: edited follows), leaving one caret after it
///   (several selections collapse to it) and focusing the editor. A drop the gate refuses
///   changes nothing and fires `rejected`, as typing does (a trimmed one fires it too). Its own
///   drag drops as a Move (Copy with Ctrl, or Option with Apple keys); a drop on the dragged
///   selection or at its edges does nothing, and a move is one undo step that the gate must pass
///   untrimmed. Another widget's drag drops as a Copy, or a Move when its source allows only
///   that. When this editor's drag ends in a Move to another widget, it deletes the dragged range
///   as one undo step (unless the document changed during the drag).
/// - Touch: a Down is not consumed, a pan scrolls, and a tap that did not pan puts the caret where
///   it lifts. In a focused, enabled, editable editor that tap shows a caret handle below the
///   caret (Teardrop handles only, GestureSettings::selectionHandles): dragging it moves the
///   caret, tapping it toggles the edit bar, and it hides a few seconds later.
/// - Touch hold (a finger held still for GestureSettings::longPressSeconds on the text box, not
///   on the gutter or the find bar, nor while flinging): the editor takes focus and selects the
///   word under the finger (the double-click word; several selections collapse to it), then
///   shows two selection handles and the edit bar (Cut, Copy, Paste, Select All and More, those
///   that apply; More opens the context menu, see "Context menu"). On whitespace, past a line's end,
///   below the last row or in empty text the caret goes to the nearest stop and the bar alone
///   shows (Paste; Select All when there is text; read-only empty text shows nothing). The same
///   finger's drag then extends the selection by words as a double-click drag does,
///   auto-scrolling near the viewport's edge; the handles drag the ends (auto-scrolling too). In
///   Lollipop mode a hold on the caret drags it instead. The bar's items run as input
///   (selectionChanged and edited follow). The bar hides while the editor or an enclosing
///   ScrollArea pans or flings, and shows again when it comes to rest. Escape and Back while the
///   bar shows are consumed and hide it. A tap, typing, any key, a mouse or pen press, blur,
///   hiding, disabling, removal, setText, setDocument, setSelection(s), selectAll and setReadOnly
///   hide the handles, the caret handle and the bar at once, with no signal.
///
/// Find and replace (TextFindBar above): Primary+F opens the bar (openFind), Primary+H opens it with
/// the replace row (find only in read-only mode), F3 and Shift+F3 find the next and previous match.
/// The matches are searched in slices of at most kFindFrameSteps search steps (see findAll; a long
/// line continues inside it in the next slice), one slice per update on a 0-delay Context timer, the
/// visible lines first, until every line is searched or SearchPattern::kMaxMatches are found; a
/// pattern edited in the bar is applied kFindDebounceSeconds after the last keystroke. After an edit
/// only the changed lines are searched again (the matches after them shift with the line delta; the
/// changes of one edit are applied to the matches together, in one pass).
///
/// Painting, clipped to the text box: first every visible row's backgrounds (the "current-line"
/// part's background across the row of each caret with an empty selection while focused, then
/// the find matches in view in the "find-match" part's background and the current match in the
/// "find-current" part's, then
/// the "selection" part's background per row from its segments' stops, a selected line break
/// shown as one space advance past the end of the line's last row), then every row's glyphs in
/// the foreground colour and the preedit's underline (the preedit wraps with its line while
/// composing, and the view reveals the caret inside it),
/// then the carets (kCaretWidth, blinking every kCaretBlinkSeconds on a Context timer while
/// focused, cancelled on blur and in the destructor; idle, the blink is an exception to the rest
/// rule: a focused TextEdit wakes the host every kCaretBlinkSeconds). While the document is
/// empty the placeholder is drawn in the "placeholder" part's foreground. Span backgrounds (see
/// "Styled ranges") are filled after the current line and before the find matches, and span
/// foregrounds colour the glyphs (per glyph, by its cluster's first byte).
///
/// Styled ranges: hosts push spans per line into layers (setLineSpans); the TextEdit stores them,
/// moves them through every document change and paints them. A span class's look is the theme's
/// rule for the virtual type "TextSpan" with the class as its tag (TextSpan.keyword), resolved as
/// theme().resolve("TextSpan", class, {}); a field equal to that of the class-less
/// resolve("TextSpan", "", {}) counts as unset (the TextEdit's own applies). Fields used:
/// foreground, background, fontFamily, fontWeight and fontItalic (bold keywords, italic
/// comments; a face the family lacks is synthesised); setSpanStyle overrides them in code. While
/// the TextEdit is disabled, span foregrounds are ignored. Where spans overlap, each field comes
/// from the highest layer priority (ties: the later-created layer), and within a layer from the
/// later span (in lineSpans order) that sets it; the family, weight and italic are fields of their
/// own too, so an italic span over a bold one is bold italic, and a family span over bold keeps the
/// bold. (A field equal to the class-less rule's counts as unset, so a span cannot set weight 400
/// back over a bold one.) A span's face splits its line's chunks (shaping restarts there; an edge inside a
/// grapheme cluster moves to the cluster's end, so the cluster keeps the face it starts in); spans that change only colours are painted without laying the
/// line out again. Mapping (before the document's changed is emitted, so every changed handler
/// sees them moved): inserted lines get none, removed lines lose theirs; on a change's lines a span
/// after the change moves with its text, one overlapping a removed range shrinks, one containing an
/// insertion grows with it, an insertion at a span's start moves it and one at its end leaves it
/// as it is; a change that leaves a span across a line break (Enter inside it) cuts it in two (the
/// inserted text belongs to neither part), and a joined line's tail keeps its spans, moved. The
/// document's reset (setText) and setDocument drop every span (spanGeneration() changes);
/// classes, layers, priorities and setSpanStyle overrides are kept. The composing line (IME) is painted without spans.
///
/// Decorations: hosts push decorated ranges per layer (setDecorations replaces a layer's); the
/// TextEdit stores them, moves them through every document change and paints them. A decoration's
/// look is theme().resolve("TextDecoration", cls, {}) (a class without a rule gets the theme's
/// defaults: the text colour, the border colour, no background): Highlight fills `background`;
/// Underline (1 unit, at least 1 px, along the row's bottom), Squiggle (a zigzag of period 4 and
/// amplitude 1.5 units along the row's bottom, stroked 1 unit wide) and Strike (1 unit at
/// mid-height) use `foreground`; Box strokes `border`, `borderWidth` wide (at least 1 unit), with
/// `radius`, around each row's part. A decoration across lines draws on every row of the range
/// that is shown (wrapped rows included; hidden lines have none); Highlight, Box and Underline also
/// cover each line break the range continues past (one space advance past the line's last row, as
/// the selection shows it, so blank lines inside the range show it too). An empty range draws over
/// the cluster at its position, or 4 units wide at a line's end (LSP diagnostics are often empty).
/// Decorations paint whether the TextEdit is enabled or not (diagnostics are information; the
/// state does not restyle them). Only the decorations meeting a row's columns in view are painted.
/// Order per row: the current line, Highlight decorations (layer priority, low first), span
/// backgrounds, find matches, selection, glyphs, then Box, Underline, Squiggle and Strike
/// decorations (each kind by layer priority, low first), carets. Ranges are normalised when
/// pushed: reversed ends swapped, each end clamped to the document (a line past the last one to
/// its end), the start moved back and the end forward to code-point boundaries; a layer is kept
/// sorted by start (stably). Mapping (before the document's changed is emitted): both ends move
/// with the text; an insertion exactly at either end stays outside (a decoration never grows from
/// its edges; an empty one stays before the inserted text); one inside grows it; a deletion of the
/// whole range leaves an empty decoration at the cut, kept until the host replaces it (undo brings
/// the text back after it: the host re-pushes). A change visits each layer's decorations that
/// span lines and start before its first line (kept apart, so they are few) and those from its
/// first line on: up to the first one starting after its last line when it keeps the line count
/// (a keystroke: that line's), every later one when it adds or removes lines (O(decorations after
/// it)). The document's reset (setText) and setDocument drop
/// every decoration; layers and priorities are kept. Tooltips: tooltipAt over a decorated cluster
/// answers the non-empty tooltips of decorationsAt that cluster's position joined by "\n",
/// anchored at the cluster's rect (a line's end: its 4-unit box); elsewhere it does not answer, so
/// the TextEdit's own tooltip applies. The composing line (IME) has no decoration tooltips. A
/// decoration tooltip pending or shown hides when setDecorations, a document change or reset may
/// have changed it (Widget::tooltipSpotsChanged); the next pointer move asks again.
///
/// Gutters: a strip between the padding and the text box, at the side where the layout starts,
/// gutterWidth() wide, scrolled
/// vertically with the text and never horizontally (the text scrolls under the text box's clip,
/// never over the gutter). Its columns, from the start by order (ties: in the order added, the
/// built-in columns counted as added first): the host's marker columns (addGutter, default order
/// -100), the line numbers (order 0, while setLineNumbers(true)), then the folding column (order
/// 100). Its background is the "gutter" part's. The line numbers' column is as wide as the digits
/// of the line count (at least 2) times the advance of "0" in the TextEdit's font, plus the
/// "gutter" part's left and right padding; each line's number (1-based) is drawn on its first row
/// only (a wrapped line's continuation rows have none), at the text's side of the column less the padding, in
/// the "line-number" part's foreground, or the "line-number-current" part's for a line holding a
/// selection's caret. A marker (setGutterMarker; one per line and column) is drawn centred in its
/// line's first row's cell (the column's width by the line height): its icon at the icon's size
/// (scaled down to fit the cell; tinted with theme().resolve("GutterMarker", cls, {}).foreground
/// when monochrome), else its text in that foreground, else a filled circle 0.6 of the smaller of
/// the column's width and the line height across, in that foreground. A marker's non-empty tooltip
/// answers tooltipAt over its cell. Mapping (before the document's changed is emitted): markers on
/// a change's removed lines are dropped, except that the change's first line keeps its own, or,
/// when it has none in that column, takes the change's last line's (whose text joins it: a join
/// keeps the first line's marker, else the second's); inserted lines have none; later markers move with their lines. Line
/// breaks inserted at a line's start (Enter at column 0, nothing removed) move that line's marker
/// down with its text, as an IDE's breakpoint; a split elsewhere leaves it on the first line. A change keeping the line count
/// visits only its own lines' markers; one adding or removing lines also every later marker
/// (O(markers after it)). The document's reset (setText) and setDocument drop every marker; the
/// columns and setLineNumbers are kept. Pointer: a mouse or pen press (any button) in a column on
/// a row, or a touch tap there (on lift, without moving the caret), emits gutterPressed with the
/// column's id ("line-numbers" for the line numbers, "folding" for the folding column) and the
/// row's line, after selectionChanged and foldsChanged (also when a selectionChanged or edited
/// handler throws: then before the exception); a
/// primary-button press on the line numbers first selects that line with its line break (Shift
/// extends from the primary selection's anchor by whole lines, and a drag extends by lines, as
/// after a triple click). Presses in the other columns leave the selections alone; a press below
/// the last row does nothing. A touch hold (still past the
/// long-press time) on the line numbers selects that line with its line break and shows the
/// selection handles and the edit bar (a drag after it extends by lines); a touch hold on any other
/// column emits gutterPressed with the finger's event as a secondary press (button == 2), so a host
/// menu that opens on a secondary press opens on touch, and does nothing else (no selection change,
/// no handles; the lift reports no second press). The cursor over the gutter is Arrow.
///
/// Folding: setFoldRegions sets the regions (FoldRegion: the start line stays shown, lines
/// startLine + 1 through endLine hide while folded), sorted by start line; a region with
/// endLine <= startLine or endLine past the last line, a second region on a start line (the
/// outermost is kept) and a region crossing an earlier kept one (starting inside it and ending
/// after it) are dropped; regions nest or are disjoint. A new region starting on the line of a
/// folded one stays folded. Hidden lines have no rows: painting, Up/Down, PageUp/PageDown, clicks
/// and every row geometry skip them, and Left/Right (by characters or words) step over them from
/// the start line's end to the next shown line. Down on the last shown row goes to that row's end
/// when the document's last lines are hidden. A selection placed or extended with an end in a
/// hidden line (by code, the find bar, undo, Primary+D, a drag) unfolds every region hiding it;
/// folding moves selection ends it hides to the end of the outermost folded region's start line.
/// A folded start line's last row is followed, one space advance after its text, by a box (the
/// "fold" part's background, radius and horizontal padding) showing U+2026 in the part's
/// foreground; a press on it unfolds that region. The box counts in the content's width (wrapping
/// off), and a folded start line wraps that much short of the edge (wrapping on, at most half the
/// row), so it is not clipped. The folding column (one line height wide) shows,
/// while there are regions and setFoldMarkers(true) (the default), an arrow on each region's start
/// line in the "fold-marker" part's foreground, pointing down while unfolded and to the
/// layout's end (right, in a right-to-left layout left) while folded;
/// a primary-button press (or a touch tap) toggles that region (gutterPressed reports
/// "folding"). Primary+Shift+[ folds the innermost region holding the primary caret's line and
/// Primary+Shift+] unfolds it. Copying a selection across a folded region copies the hidden text.
/// Mapping (before the document's changed is emitted): regions move with inserted and removed
/// lines (lines inserted at a start line's column 0 move the region down); a region whose start
/// line is removed (joined to the line before it, or removed whole with its line break, as by a
/// line limit's trim) is dropped; one whose hidden lines or whose start
/// line's line break a change touches (a line break inserted in the start line included) unfolds;
/// one left with endLine <= startLine is dropped. A change keeping the line count visits only the
/// regions holding its first line and those starting on its lines; one adding or removing lines
/// also every later region (O(regions after it)). The document's reset (setText) and setDocument
/// drop every region. foldsChanged is emitted after input that folded or unfolded a region (the
/// arrows, the box, the keys), and from afterLayout() when a selection or an edit unfolded one;
/// never for fold calls by code; an owed one is still emitted when a visibleLinesChanged handler
/// in the same afterLayout() throws.
///
/// Lazy producers: visibleLines() is the half-open range of lines with a laid-out row in view, and
/// visibleLinesChanged reports it from afterLayout() whenever it changes (and once after the
/// document's reset or setDocument, even when equal), so a highlighter lexes what is shown first.
///
/// Anchored pop-ups (completion lists, hover cards, signature hints): openPopupAt(popup, at)
/// opens a Popup of this window's overlay through Popup::openNear(*this, rectAt(at), placement)
/// (its refusals and throws apply; the popup's gap, align and flip-and-clamp rules place it). The
/// TextEdit tracks every popup it opened this way until the popup closes or is destroyed: it maps
/// the position through every document change (a change touching its line drops the affinity),
/// and from afterLayout() it re-places the popup (Popup::moveNear: no raise, the popup stack
/// stays as it is) whenever the position's rect moved (a scroll, an edit, wrapping, folding, a
/// resize, a font change), or closes it when the position is no longer on a visible row (scrolled
/// or folded away, the window shrunk) and when the document is reset or replaced (setText,
/// setDocument). A tracked popup found closed is dropped, never re-opened. The TextEdit never
/// focuses these popups, so typing goes on editing: a host keeps their contents unfocusable on
/// press and drives them by keys from a plug-in. Escape and Back go first to the topmost
/// dismissible popup (the window's rule), so a dismissible completion list closes before Escape
/// collapses carets or closes the find bar.
///
/// Hover: a mouse or pen resting without a button held (no drag) over a cluster of the text for
/// kHoverSeconds emits hoverRested(position, the cluster's rect) from afterLayout() (the rest timer,
/// cancelled with the TextEdit, only requests it). Past a line's end, over the gutter, the
/// scrollbars or the padding there is no cluster, and nothing rests while an IME composition is
/// shown. After a hoverRested, hoverEnded is emitted once,
/// from the handler or the layout that ends the hover: the pointer moves to another cluster or
/// leaves the text box, a key, typed text or a button press reaches the TextEdit, the view
/// scrolls, the text changes, the view moves another cluster under the still pointer (a fold,
/// wrapping, a resize, a font change), or the document is reset or replaced. Touch never hovers.
/// pointerMoved reports, from the same handler and after hoverEnded, each change of the cluster
/// under a mouse or pen moving without a drag (nullopt off the clusters), so a host can follow the
/// pointer between rests (a hover card closing as the pointer leaves its range).
///
/// viewChanged is emitted from afterLayout() after a layout in which the text's positions on
/// screen may have moved: a scroll, an edit, a fold, wrapping, a resize or a font change (and
/// after the first layout).
///
/// Context menu: in a window, the TextEdit keeps its own Menu in the window's overlay (built after
/// its first layout there, or by the first secondary press or context-menu key; moved along with
/// the TextEdit to another window; removed with it) and installs it with Widget::setContextMenu
/// unless the host has set another menu (after setContextMenu(nullptr) it is installed again by
/// the next context click or key, or the TextEdit's next layout). While it is on, a menu set on an
/// ancestor does not open over the text; setEditMenu(false) turns the own menu off, and then the
/// host's or the ancestors' menus open there as over any widget. It opens only
/// for the text itself: a context click in the gutter opens no menu at all (gutterPressed reports
/// it, so a host can open its own there), and one on the find bar is the bar's: its fields have
/// their own edit menus (TextField), and the rest of it passes the click to the ancestors (see
/// contextMenuFor). A context click whose secondary press a plug-in's pointerDown consumed opens
/// no menu (that click only; the context-menu key still opens it). A mouse or pen secondary press
/// on the text outside every non-empty selection first puts one caret there (as input:
/// selectionChanged). Each time it opens,
/// the menu is refilled: Undo, Redo, a separator, Cut, Copy, Paste, a separator, Select All and
/// Find... (each enabled per state; read-only leaves out Undo, Redo, Cut, Paste and the first
/// separator), then contextMenuOpening(menu, primary caret) lets the host add items ("Go to
/// Definition", say). The items run as input: selectionChanged and edited follow their changes. A
/// host that sets its own menu with setContextMenu gets neither the refill nor the signal. A touch
/// hold on the text opens the edit bar instead of the menu (see "Pointer"); its More opens this
/// menu, refilled and with contextMenuOpening as a context click opens it (with setEditMenu(false),
/// the host's or an ancestor's menu, and no More when there is none).
///
/// Input plug-ins (TextEditPlugin, added with addPlugin): their keyDown, textInput and pointerDown
/// hooks see keys, typed text and presses before the TextEdit does and may consume them; edited
/// and selectionChanged follow the edits and selection changes of input (see TextEditPlugin). The
/// end of an input event (and of a public edit command, a find-bar or context-menu action) runs, in
/// order: the plug-ins' edited hooks (when it edited; they may edit), the plug-ins'
/// selectionChanged hooks and the selectionChanged signal (when the selections changed), then the
/// edited signal, and submitted last (after an Enter that submits). Edit API (for plug-ins and
/// hosts): applyEdits, insertText and typeText. Called inside an input event (from a hook, or from
/// a handler the event runs), their edits are part of
/// that event: one edited at its end, and one undo step, since every recorded edit after the
/// event's first is recorded with EditMerge::Join (so a pairer's ")" after a typed "(" and an
/// edited hook's edit after Enter join the event's step, while a run of typed letters still merges
/// into one step; events are not wrapped in undo groups, which would end typing runs). After an
/// edit of the current event, setSelection and setSelections do not end the typing run and replace
/// the event's undo step's selections-after (when nothing came after its edit), so a plug-in places
/// carets after its edit (auto-indent, a completion's accept) and redo restores them; one that
/// then jumps elsewhere and wants the next typing in a new step calls document().breakUndoMerge().
/// In an event that recorded no edit they end the run as any caret move does, so a pairer types
/// over its closer by retyping it (applyEdits replacing ")" with ")", EditMerge::Typing) and then
/// moving the caret past it: "f(x)y" stays one step. The auto-scroll of a drag is an event too.
/// Called by
/// code outside an event, applyEdits and insertText emit nothing (edits by code), and typeText,
/// the public typing command (an on-screen keyboard's), emits edited once after its hooks, as paste
/// does. Each of them, addPlugin and removePlugin hold a Context::DispatchGuard, and every hook
/// call checks that the TextEdit is still alive afterwards.
class TextEdit : public ScrollArea {
public:
    static constexpr float kMinContentWidth = 240, kCaretWidth = 1;
    static constexpr double kCaretBlinkSeconds = 0.53;
    static constexpr std::size_t kChunkBytes = 2048, kLayoutCacheLines = 1024,
                                 kWrapBatchLines = 512;
    static constexpr float kFindBarWidth = 360, kFindBarMargin = 8;
    static constexpr double kFindDebounceSeconds = 0.15;
    static constexpr std::uint64_t kFindFrameSteps = 1000000;
    static constexpr double kHoverSeconds = 0.5;

    /// Edits a new TextDocument holding `text` (empty without one).
    ///@{
    TextEdit();
    explicit TextEdit(std::string_view text);
    ///@}
    ~TextEdit() override;

    /// Forward to the document (setText emits the document's reset, not changed).
    TextEdit& setText(std::string_view text);
    std::string text() const;
    TextDocument& document() const;
    const std::shared_ptr<TextDocument>& sharedDocument() const;
    /// Shows another document (null: a new empty one): the selections collapse to {0, 0}, a drag
    /// ends and the layouts are dropped. Emits nothing.
    TextEdit& setDocument(std::shared_ptr<TextDocument> doc);

    /// Ends a composition when turned on. A focused editor starts or stops the platform's text
    /// input at once (acceptsTextInput). Sets WidgetState::ReadOnly while on (themes may style it).
    TextEdit& setReadOnly(bool on);
    bool readOnly() const;
    /// The most user-perceived characters (grapheme clusters, from the font provider's caret
    /// stops, as the caret uses; a line break counts as one) user edits may leave in the whole
    /// document (0, the default: no limit). As TextField::setMaxLength: typing at the limit does
    /// nothing, a paste or IME commit at one selection is cut at the last cluster that fits, and
    /// `rejected` fires; an edit at several selections that would pass it is refused as a whole.
    /// Input edits are checked (typing, IME commits, paste, Enter, Tab, the find bar's Replace and
    /// Replace All, the accessibility SetText, typeText, and applyEdits and insertText called
    /// inside an input event, so a plug-in's completion is too); setText, setDocument,
    /// appendText, undo, redo, edits by code outside an event and edits made through the document
    /// are not. With a limit set, the document's clusters are counted again after each change
    /// (meant for chat boxes and notes, not large files). Structured edits, those that come
    /// through applyEdits inside an input event (plug-ins: line moves, duplicates, comment
    /// toggles, auto-indent, auto-close; formatters; completion inserts and snippets), are atomic:
    /// never trimmed and never character-filtered, they are refused as a whole (rejected fires,
    /// nothing changes, their selectionsAfter is not applied) when the result passes the limit
    /// and has more clusters than before (one that does not grow the text always passes), or when
    /// the validator refuses the result. Screen readers are told the limit, as a TextField's.
    TextEdit& setMaxLength(std::size_t clusters);
    /// The max length (0: none).
    std::size_t maxLength() const;
    /// A per-character filter for the same input edits (InputFilter; null, the default: none), as
    /// TextField::setInputFilter: every inserted code point must pass, line breaks and tabs
    /// included; the rest are dropped and `rejected` fires. Structured edits (applyEdits, see
    /// setMaxLength) bypass it: they re-insert or rearrange text, which is never filtered.
    TextEdit& setInputFilter(std::function<bool(char32_t)> filter);
    /// A whole-text check for the same input edits that insert (null, the default: none), as
    /// TextField::setValidator. It sees the whole document's text the edit would make (built for
    /// each edit: costly on big documents). Deletions are never refused.
    TextEdit& setValidator(std::function<bool(std::string_view)> validator);
    /// Whether the editor takes text drops (default true; see "Drag and drop" under "Pointer").
    /// Off, it is no drop target of its own (a DropHandler set on it still answers). Dragging text out
    /// is not affected. Emits nothing.
    TextEdit& setDropEnabled(bool on);
    /// Whether the editor takes text drops.
    bool dropEnabled() const;
    /// The stop a text drag over the editor would drop at, drawn as a caret while the drag is over
    /// it; nullopt otherwise.
    std::optional<TextPosition> dropCaret() const;
    /// The unit Tab inserts and indents by: `'\t'` (default), or `width` spaces (clamped to
    /// [1, 16], default 4; Shift+Tab removes up to that many leading spaces in both modes).
    TextEdit& setIndentUsingSpaces(bool on, int width = 4);
    bool indentUsingSpaces() const;
    int indentWidth() const;
    /// Leaves Tab and Shift+Tab to the window's focus navigation (default false).
    TextEdit& setTabMovesFocus(bool on);
    bool tabMovesFocus() const;
    /// Inserts text at the document's end without recording an undo step (see "Logs and
    /// consoles" above). Emits nothing.
    TextEdit& appendText(std::string_view text);
    /// Adds text as a new last line: appendText of a line break and text, or of text alone while the
    /// document is empty, in one edit. So no empty line is left at the top or the bottom of a log. An
    /// empty first line leaves the document empty: the next line then takes its place. Text may hold
    /// line breaks of its own. Emits nothing.
    TextEdit& appendLine(std::string_view text);
    /// The most lines appendText and appendLine keep (0: unlimited, the default). Applies at the next append.
    TextEdit& setLineLimit(std::size_t lines);
    std::size_t lineLimit() const;
    /// The kind of text, which picks the phone keyboard (default TextInputKind::Text). A TextEdit
    /// has no password mode: TextInputKind::Password is ignored. A focused editor sends the
    /// platform its new textInputOptions() at once. Emits nothing.
    TextEdit& setInputKind(TextInputKind kind);
    /// The kind set.
    TextInputKind inputKind() const;
    /// How the keyboard capitalises (default Capitalization::Default: as the kind does). A
    /// code::CodeEditor turns it Off, unless this was called before it was made. A focused editor
    /// sends the new options at once. Emits nothing.
    TextEdit& setCapitalization(Capitalization c);
    /// The capitalisation set.
    Capitalization capitalization() const;
    /// Whether the keyboard may autocorrect and suggest words (default true). A code::CodeEditor
    /// turns it off, unless this was called before it was made. A focused editor sends the new
    /// options at once. Emits nothing.
    TextEdit& setAutocorrect(bool on);
    /// The autocorrect setting.
    bool autocorrect() const;
    /// The Return key's label hint (default ReturnKey::Default). It changes only the label, not
    /// what Enter does (setEnterSubmits). The SDL3 backend ignores it. A focused editor sends the
    /// new options at once. Emits nothing.
    TextEdit& setReturnKey(ReturnKey key);
    /// The return key hint set.
    ReturnKey returnKey() const;
    /// Whether Enter sends, as in a chat box (default false: it starts a new line). On, Enter
    /// without modifiers emits `submitted` and inserts nothing, also in read-only mode; a repeat
    /// (Enter held) emits nothing. Shift+Enter starts a new line, and Enter with Ctrl, Cmd or Alt is
    /// left to the host as before. A plug-in's keyDown still comes first (a CodeEditor's open completion
    /// list keeps Enter), and while composing Enter belongs to the input method. A phone keyboard's
    /// Return key arrives as Enter. Emits nothing.
    TextEdit& setEnterSubmits(bool on);
    /// Whether Enter sends.
    bool enterSubmits() const;
    /// Shown while the document is empty (default empty).
    TextEdit& setPlaceholder(std::string text);
    const std::string& placeholder() const;
    /// The rows measure() asks for: the row count clamped to [minLines, maxLines] (maxLines 0:
    /// unbounded). Default 3, 3.
    TextEdit& setHeightInLines(std::size_t minLines, std::size_t maxLines);
    /// Off (default) or Viewport (see "Wrapping" above). Keeps the selections and the first
    /// visible row. Emits nothing.
    TextEdit& setWrapMode(WrapMode mode);
    WrapMode wrapMode() const;
    /// Tab stops every `columns` space advances, clamped to [1, 16] (default 4). Emits nothing.
    TextEdit& setTabWidth(int columns);
    int tabWidth() const;
    /// The direction each line reads in. Auto, the default, takes it from the line's first letter that has
    /// one (LeftToRight without any); LeftToRight suits code and logs, whatever letters they hold. It orders
    /// the words of a line, but moves no line in the text box: where the rows stand is the layout's
    /// direction. The placeholder
    /// always follows its own letters. See "Direction" above. Emits nothing.
    TextEdit& setTextDirection(TextDirection d);
    /// The direction set by setTextDirection.
    TextDirection textDirection() const;
    /// Shows Unicode's twelve invisible direction marks (U+061C, 200E, 200F, 202A to 202E and 2066 to 2069), each as
    /// a small box with its code ("202E"), and does not obey them: the text around a mark stands as if a symbol
    /// were there, so a line reads as its bytes do, but for right-to-left letters, which still read right to
    /// left among themselves. Off by default: prose needs the marks to do their work. The code editor
    /// (code::CodeEditor) turns it on, because marks hidden in code have been used to make it read
    /// differently from what it does ("Trojan Source"). A shown mark is one character to the caret,
    /// the selection and every edit; text(), the clipboard and assistive technology have it as it is.
    /// Other invisible characters, such as joiners, are not shown. The box is the "direction-mark" part. The
    /// caret, the selections and the first visible row stay when it changes. Emits nothing.
    TextEdit& setDirectionMarksShown(bool on);
    bool directionMarksShown() const;  ///< what setDirectionMarksShown() set

    const std::vector<TextSelection>& selections() const;
    std::size_t primary() const;
    TextPosition caret() const;
    /// Clamped to the document. Emits nothing.
    TextEdit& setSelection(TextSelection s);
    /// Clamped, sorted, and merged where they overlap (or touch, when both are non-empty, or are
    /// the same caret); the primary follows its selection. An empty list is one caret at {0, 0}.
    /// Ends the typing run, except after an edit of the current input event, where it keeps it and
    /// updates that undo step's selections-after (see "Input plug-ins"). Emits nothing.
    TextEdit& setSelections(std::vector<TextSelection> s, std::size_t primary);
    /// The selections' text joined by '\n'.
    std::string selectedText() const;
    TextEdit& selectAll();
    /// Primary+D's action (public for menus): with an empty primary selection, selects the word
    /// at its caret (or the one just before it); otherwise adds the next occurrence of the
    /// primary selection's text after the last selection, wrapping to the document's start,
    /// skipping occurrences already selected, and makes it the primary (revealed at the next
    /// layout). The search is case-sensitive and matches whole words only while the selections
    /// are the ones a word selection by this action started. Emits nothing.
    TextEdit& addNextOccurrence();
    /// Puts the selections' text joined by '\n' on the platform clipboard; an empty selection
    /// gives its caret's whole line with its line break (see "Editing" above).
    void copy();
    /// Copies like copy() and removes what it copied (an empty selection's whole line included).
    /// Nothing without a platform or in read-only mode.
    void cut();
    /// Replaces every selection with the clipboard's text, or with one piece each (see "Editing"
    /// above). Nothing without a platform, with an empty clipboard or in
    /// read-only mode.
    void paste();
    /// Undo or redo the document's newest step and restore its selections. Nothing in read-only
    /// mode.
    void undo();
    void redo();
    /// Whether an IME composition is in progress (the keys then belong to the input method).
    bool composing() const;

    /// Opens the find bar (created on first use) and focuses its find field, its text selected. A
    /// non-empty primary selection on one line, of at most 1000 bytes, becomes the find text
    /// (escaped when the regex toggle is on). withReplace shows the replace row (never in read-only
    /// mode); otherwise it is hidden. The matches are searched again. Emits nothing (focus signals
    /// aside).
    TextEdit& openFind(bool withReplace = false);
    /// Hides the bar and the match highlights (the pattern is kept for F3 and the next openFind);
    /// focus returns to this editor when it was in the bar.
    TextEdit& closeFind();
    bool findOpen() const;
    /// Null until the first openFind.
    TextFindBar* findBar() const;
    /// Searches for `pattern` (shown in the bar when it exists) and highlights the matches, with
    /// or without the bar. An invalid pattern finds nothing (the bar shows its error). Emits
    /// nothing.
    TextEdit& setSearch(std::string pattern, SearchOptions options);
    const std::string& searchPattern() const;
    SearchOptions searchOptions() const;
    /// The matches found so far, in document order (all of them once the search is complete).
    const std::vector<TextRange>& searchMatches() const;
    /// Whether every line has been searched (false also when stopped at SearchPattern::kMaxMatches).
    bool searchComplete() const;
    /// The index in searchMatches() of the match the primary selection covers exactly.
    std::optional<std::size_t> currentMatch() const;
    /// Select and reveal the next (previous) match after (before) the primary selection, wrapping,
    /// taken from searchMatches() so they cycle through it (a caret inside a match moves to the
    /// match after it). Return whether one was found. Emit nothing.
    bool findNext();
    bool findPrevious();
    /// Replaces the current match (when the primary selection is exactly it; a regex replacement
    /// expands $0-$9, $& and $$) as an undo step, then finds the next. Without a current match it
    /// only finds the next. Returns whether it replaced. A replacement the edit gate refuses
    /// (setMaxLength, setValidator) changes nothing and leaves the selection on the match.
    /// Emits edited; nothing in read-only mode.
    bool replaceCurrent(std::string_view replacement);
    /// Replaces every match in one undo step (one TextDocument::applyEdits; edited once) and returns
    /// the count. The search has no match limit, but stops at SearchPattern::kStepBudget: then what
    /// was found is replaced and the bar says "Replaced N (search stopped early)". Nothing in
    /// read-only mode.
    std::size_t replaceAll(std::string_view replacement);

    // ---- styled ranges (see "Styled ranges" above) ----
    /// The most spans a line keeps in one layer: setLineSpans keeps the first ones after sorting,
    /// and a line join the first ones in line order.
    static constexpr std::size_t kMaxSpansPerLine = 65535;
    /// Interns a span class name: the same id for the same name, 0 for the empty name. At most
    /// 65535 classes per TextEdit; past that it throws std::length_error.
    std::uint16_t spanClass(std::string_view name);
    /// The class's name (empty for 0 or an unknown id).
    std::string_view spanClassName(std::uint16_t cls) const;
    /// Creates the layer `name`, or finds it and sets its priority. Higher priorities win where
    /// layers overlap (ties: the later-created layer). Ids are never reused and never Invalid. At
    /// most 65535 layers; past that it throws std::length_error.
    SpanLayerId spanLayer(std::string_view name, int priority = 0);
    /// Replaces a line's spans in a layer: clamped to the line, snapped outward to code-point
    /// boundaries, empty ones and those of class 0 or an unknown class dropped, then sorted by
    /// start (stably). An unknown layer or a line past the document does nothing. Emits nothing.
    TextEdit& setLineSpans(SpanLayerId layer, std::size_t line, std::span<const TextSpan> spans);
    /// Drops a layer's spans on the lines [firstLine, lastLine) (half-open, as visibleLines()).
    TextEdit& clearSpans(SpanLayerId layer, std::size_t firstLine = 0, std::size_t lastLine = SIZE_MAX);
    /// A line's spans in a layer, as stored and mapped (empty for an unknown layer or line). The
    /// span points into the layer's pool: it is valid until the next change to that layer's spans
    /// (setLineSpans or clearSpans on any line) or to the document; copy what must outlive that.
    std::span<const TextSpan> lineSpans(SpanLayerId layer, std::size_t line) const;
    /// Overrides the theme's look of a class (interning it); nullopt removes the override.
    TextEdit& setSpanStyle(std::string_view cls, std::optional<TextSpanStyle> style);
    /// The lines [first, last) with a laid-out row in view; {0, 0} before the first layout.
    std::pair<std::size_t, std::size_t> visibleLines() const;
    /// The bytes the span layers hold: pools' capacity plus per-line slots; a diagnostic, like
    /// TextDocument::lineIndexBytes.
    std::size_t spanMemoryBytes() const;
    /// Changes (by one) whenever the TextEdit drops every span of every layer at once: on
    /// setDocument with another document (even one shown before: A, B, then A again) and on the
    /// document's reset (setText). Edits, setLineSpans and clearSpans never change it. A producer
    /// that pushes spans records it and starts over when it differs (setDocument emits nothing).
    std::uint64_t spanGeneration() const;

    // ---- gutters (see "Gutters" above) ----
    /// Shows or hides the line numbers' column (default false). Emits nothing.
    TextEdit& setLineNumbers(bool on);
    bool lineNumbers() const;
    /// Adds a marker column `width` layout units wide (a width that is not a finite positive number
    /// is 0) at `order`. Throws std::invalid_argument for an id already added, "line-numbers" or
    /// "folding". Emits nothing.
    TextEdit& addGutter(std::string id, float width, int order = -100);
    /// Removes a marker column and its markers; returns whether there was one.
    bool removeGutter(std::string_view id);
    /// Sets (or, with nullopt, removes) a line's marker in a column, replacing the one there. An
    /// unknown column or a line past the document does nothing. Emits nothing.
    TextEdit& setGutterMarker(std::string_view gutter, std::size_t line, std::optional<GutterMarker> marker);
    /// Removes every marker of a column (an unknown one: nothing).
    TextEdit& clearGutterMarkers(std::string_view gutter);
    /// A line's marker in a column as stored and mapped (null for none or an unknown column). Valid
    /// until the column's markers or the document change.
    const GutterMarker* gutterMarker(std::string_view gutter, std::size_t line) const;
    /// The gutter's width in layout units (0 without columns).
    float gutterWidth() const;

    // ---- folding (see "Folding" above) ----
    /// Replaces the regions (normalised, see "Folding"); regions starting on a folded region's
    /// start line stay folded, selection ends the new folds hide move out. Emits nothing.
    TextEdit& setFoldRegions(std::vector<FoldRegion> regions);
    /// The regions as stored and mapped, sorted by start line. Valid until the regions or the
    /// document change.
    std::span<const FoldRegion> foldRegions() const;
    /// Fold or unfold the region starting on startLine; return whether its state changed (false
    /// when no region starts there). Emit nothing.
    bool fold(std::size_t startLine);
    bool unfold(std::size_t startLine);
    /// Flips the region starting on startLine; returns whether one starts there. Emits nothing.
    bool toggleFold(std::size_t startLine);
    TextEdit& foldAll();
    TextEdit& unfoldAll();
    /// Whether a region starting on startLine is folded.
    bool isFolded(std::size_t startLine) const;
    /// Whether a folded region hides the line.
    bool isLineHidden(std::size_t line) const;
    /// Shows or hides the folding column's arrows (default true). Emits nothing.
    TextEdit& setFoldMarkers(bool on);
    bool foldMarkers() const;

    // ---- decorations (see "Decorations" above) ----
    /// Creates the layer `name`, or finds it and sets its priority. Higher priorities paint later
    /// (over lower ones) and come first in decorationsAt (ties: the later-created layer). Ids are
    /// never reused and never Invalid. At most 65535 layers; past that it throws std::length_error.
    DecorationLayerId decorationLayer(std::string_view name, int priority = 0);
    /// Replaces a layer's decorations (normalised and sorted, see "Decorations"). An unknown layer
    /// does nothing. Emits nothing.
    TextEdit& setDecorations(DecorationLayerId layer, std::vector<TextDecoration> decorations);
    /// A layer's decorations as stored and mapped, sorted by start (empty for an unknown layer).
    /// Valid until the layer or the document changes.
    std::span<const TextDecoration> decorations(DecorationLayerId layer) const;
    /// The decorations at p in every layer, highest priority first (each layer's in document
    /// order): those with start <= p < end, and the empty ones at p. Valid until a layer or the
    /// document changes.
    std::vector<const TextDecoration*> decorationsAt(TextPosition p) const;
    /// Over a gutter marker's cell: its tooltip (see "Gutters"); over a decorated cluster: its
    /// decorations' tooltips (see "Decorations").
    std::optional<TooltipSpot> tooltipAt(Vec2 point) const override;

    /// The nearest caret stop of the nearest row to a window point (clamped into the text box); in a mixed line
    /// the nearer edge of the cluster under the point.
    TextPosition positionAt(Vec2 point) const;
    /// Window layout units: the box of the cluster that starts at p on its row (a kCaretWidth box at a line's
    /// end); nullopt when p's row is not in the viewport (or a fold hides its line). `trailing` asks for
    /// the place of a caret that keeps to the text before p: at a wrapped row's break a kCaretWidth box at
    /// the end of the earlier row (where End draws the caret), and in a mixed line, where the direction
    /// changes at p, one at the edge of the cluster that ends there; elsewhere it changes nothing.
    /// A caret at p stands at the box's left edge, but where the cluster reads right to left at its right
    /// edge; at the left edge of a kCaretWidth box always. (In a right-to-left layout a caret where the rows
    /// start is just inside the text box's right edge.)
    std::optional<Rect> rectAt(TextPosition p, bool trailing = false) const;
    /// rectAt of the primary caret with its affinity: the box that the drawn caret stands at (see rectAt for
    /// which edge; textInputArea() gives the caret's own x).
    std::optional<Rect> caretRect() const;

    // ---- anchored pop-ups, hover and the context menu (see above) ----
    /// Opens `popup` next to the rect of `at` (clamped to the document; with the primary caret's
    /// affinity when `at` is that caret) through Popup::openNear, whose refusals and throws apply,
    /// and tracks it. Returns &popup, or null, opening nothing, when `at` is not on a laid-out
    /// visible row (or the popup refused to open). Opening a tracked popup again moves it to `at`.
    /// Emits nothing (the popup's own signals aside).
    Popup* openPopupAt(Popup& popup, TextPosition at, Placement placement = Placement::Below);
    /// Closes every tracked popup (their closed handlers run; they may remove this TextEdit).
    void closePopups();
    /// Whether the TextEdit keeps its own editing context menu (see "Context menu"; default on).
    /// Off: it removes the Menu it built (uninstalling it when installed), builds none, and context
    /// clicks and keys go to the menu the host sets with setContextMenu or to the ancestors' menus,
    /// as for any widget. A secondary press on the text still places the caret. Returns TextEdit&.
    TextEdit& setEditMenu(bool on);
    bool editMenu() const;

    // ---- input plug-ins and the edit API (see "Input plug-ins" above) ----
    /// Adds a plug-in at `priority` (higher first; ties in the order added) and runs its attached
    /// hook. Throws std::logic_error when it is already added and std::invalid_argument for null.
    /// If attached throws, the plug-in is not added and the exception propagates.
    TextEdit& addPlugin(std::shared_ptr<TextEditPlugin> plugin, int priority = 0);
    /// Removes a plug-in and runs its detached hook; returns whether it was added.
    bool removePlugin(const TextEditPlugin& plugin);
    /// The plug-ins in the order their hooks are called.
    std::vector<std::shared_ptr<TextEditPlugin>> plugins() const;
    /// One TextDocument::applyEdits of `edits` (passed through as given: overlapping ranges throw
    /// std::invalid_argument and change nothing), with this view's selections as the step's
    /// selections before, then the selections set to `selectionsAfter` (normalised; the primary
    /// keeps its index, clamped) or, when it is empty, the current selections mapped through the
    /// edits (a caret at an insertion point stays before the text). Does not end a typing run (a
    /// pairer keeps the closer in the typing step with EditMerge::Typing). Inside an input event
    /// the edit is part of the event (see above; the primary caret is revealed); outside one Join
    /// records as Never and nothing is emitted. To choose the primary, or to place carets from the
    /// returned ranges, call setSelections after it in the same event (it updates the undo step;
    /// see above); by code outside an event, pass selectionsAfter. Returns each inserted text's
    /// final range in the order given (as TextDocument::applyEdits); refused (returns empty) in
    /// read-only mode, and inside an input event when the edit gate refuses it as a structured
    /// edit (see setMaxLength: never trimmed or filtered).
    std::vector<TextRange> applyEdits(std::vector<TextReplace> edits,
                                      std::vector<TextSelection> selectionsAfter = {},
                                      EditMerge merge = EditMerge::Never);
    /// Typing's insertion of `text` (as given) at every selection, each becoming a caret after it,
    /// without the textInput hooks; as applyEdits otherwise (nothing in read-only mode).
    void insertText(std::string_view text, EditMerge merge = EditMerge::Typing);
    /// The whole typing path, as typed text: control characters other than tab and line breaks
    /// dropped, the textInput hooks, then insertText (EditMerge::Typing). Ends a composition first.
    /// Outside an input event it emits edited once after its hooks (see above). Nothing in
    /// read-only mode. Throws std::logic_error from inside a textInput hook (recursion).
    void typeText(std::string_view text);
    /// Runs `fn` as an input event of this TextEdit, for host and plug-in code reacting to input
    /// the TextEdit does not see (a completion list's double click): edits made inside by
    /// applyEdits and insertText follow the in-event rules (after the event's first recorded edit
    /// later ones join it; setSelections after an edit keeps the typing run and updates the step's
    /// selections-after; the primary caret is revealed), and at the end, when something changed,
    /// the plug-ins' edited and selectionChanged hooks run, then selectionChanged and edited are
    /// emitted once each. No textInput or keyDown hook is called. A call nested in an event (a
    /// hook, a handler the event runs, another runAsInputEvent) joins that event. Holds a
    /// Context::DispatchGuard, so fn may remove the TextEdit (nothing more is done then). An
    /// exception from fn propagates after the TextEdit's state is consistent (an edited it owes
    /// is emitted at the end of the next event). An empty fn does nothing.
    void runAsInputEvent(const std::function<void()>& fn);
    /// Scrolls to show p's row and x (inside the padding), placed by `align` (RevealAlign;
    /// Nearest is the least scroll), at the next layout whose view has a height: a reveal asked
    /// for before the editor has a size is kept until it has one. A user scroll,
    /// setScrollOffset and another reveal (a caret move reveals the caret) drop it. Under
    /// ScrollArea::setSmoothScrolling it animates; a caret move's reveal stays instant.
    TextEdit& revealPosition(TextPosition p, RevealAlign align = RevealAlign::Nearest);
    float lineHeight() const;

    const TextEditStats& stats() const;
    void resetStats();

    /// ScrollArea::setScrollOffset, returning this type for fluent chains.
    TextEdit& setScrollOffset(Vec2 offset);
    /// Widget::setTooltip, returning this type for fluent chains.
    TextEdit& setTooltip(std::string text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    TextEdit& setTooltip(RichText text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    TextEdit& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }
    /// Connects fn to edited.
    TextEdit& onEdited(std::function<void()> fn) {
        edited.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to submitted.
    TextEdit& onSubmit(std::function<void()> fn) {
        submitted.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to selectionChanged.
    TextEdit& onSelectionChanged(std::function<void()> fn) {
        selectionChanged.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to visibleLinesChanged.
    TextEdit& onVisibleLinesChanged(std::function<void(std::size_t, std::size_t)> fn) {
        visibleLinesChanged.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to foldsChanged.
    TextEdit& onFoldsChanged(std::function<void()> fn) {
        foldsChanged.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to gutterPressed.
    TextEdit& onGutterPressed(std::function<void(std::string_view, std::size_t, const PointerEvent&)> fn) {
        gutterPressed.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to hoverRested.
    TextEdit& onHoverRested(std::function<void(TextPosition, Rect)> fn) {
        hoverRested.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to hoverEnded.
    TextEdit& onHoverEnded(std::function<void()> fn) {
        hoverEnded.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to pointerMoved.
    TextEdit& onPointerMoved(std::function<void(std::optional<TextPosition>)> fn) {
        pointerMoved.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to viewChanged.
    TextEdit& onViewChanged(std::function<void()> fn) {
        viewChanged.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to contextMenuOpening.
    TextEdit& onContextMenuOpening(std::function<void(Menu&, TextPosition)> fn) {
        contextMenuOpening.connect(std::move(fn));
        return *this;
    }

    Size measure(Size available) override;
    void arrange(Rect r) override;
    bool handleEvent(const Event& e) override;
    bool focusable() const override { return true; }
    /// While enabled and not read-only.
    bool acceptsTextInput() const override;
    /// The primary caret's row across the text box, with the caret's x (inside the preedit while
    /// composing).
    std::optional<TextInputArea> textInputArea() const override;
    /// Built from the keyboard hints: inputKind(), autocorrect(), capitalization() and returnKey().
    TextInputOptions textInputOptions() const override;
    PlatformBackend::Cursor cursor() const override;
    std::string_view typeName() const override { return "TextEdit"; }
    Role role() const override { return Role::TextEdit; }

    /// After input changed the selections (once per event).
    Signal<> selectionChanged;
    /// After each edit by a user gesture (typing, the editing keys, an IME commit, the find bar's
    /// Replace and Replace All) and by the public edit commands (cut, paste, undo, redo,
    /// replaceCurrent, replaceAll, typeText), once per event or call, after the plug-ins' edited
    /// hooks; never for setText, appendText, appendLine or
    /// edits made through the document by code (see Keys).
    Signal<> edited;
    /// Once for each input edit the max length, the input filter or the validator refused or cut
    /// down, at the end of its event (after edited when part of it was applied).
    Signal<> rejected;
    /// When Enter is pressed while enterSubmits(), at the end of the event; text() is the content. A
    /// handler may clear it (setText) or remove the editor.
    Signal<> submitted;
    /// From afterLayout() when visibleLines() changed (see "Lazy producers"): first, last.
    Signal<std::size_t, std::size_t> visibleLinesChanged;
    /// From the pointer handler, after a press in a gutter column (see "Gutters"): the column's id
    /// ("line-numbers" for the line numbers, "folding" for the folding column), the line and the
    /// press (or, for a touch tap, the lift).
    Signal<std::string_view, std::size_t, const PointerEvent&> gutterPressed;
    /// After input folded or unfolded a region, or from afterLayout() when a selection or an edit
    /// unfolded one (see "Folding").
    Signal<> foldsChanged;
    /// From afterLayout() when the pointer rested on a cluster for kHoverSeconds: the cluster's
    /// position and its rect (see "Hover").
    Signal<TextPosition, Rect> hoverRested;
    /// Once after each hoverRested, from the handler or afterLayout() that ended the hover.
    Signal<> hoverEnded;
    /// From the pointer handler (after hoverEnded) when a mouse or pen moving without a drag over
    /// the TextEdit comes over another cluster of the text (see "Hover"): its position, or nullopt
    /// when it is over none (past a line's end, the gutter, the scrollbars, the padding, or while
    /// an IME composition is shown). Reported once per change; after the pointer leaves the
    /// TextEdit (nothing is emitted then: hoverEnded follows a rest), the first move back reports
    /// again. Touch never reports.
    Signal<std::optional<TextPosition>> pointerMoved;
    /// From afterLayout() after a layout that may have moved the text on screen.
    Signal<> viewChanged;
    /// From the TextEdit's own context menu's aboutToOpen, after it refilled the menu: the menu
    /// (add items to it) and the primary caret (after a secondary press moved it).
    Signal<Menu&, TextPosition> contextMenuOpening;

protected:
    /// {"thumb", "selection", "placeholder", "current-line", "find-match", "find-current", "gutter",
    /// "line-number", "line-number-current", "fold-marker", "fold", "track", "refresh", "direction-mark"}.
    std::span<const std::string_view> styleParts() const override;
    void paintContent(Painter& p) override;
    void focusChanged(bool gained) override;
    void afterLayout() override;
    /// Moves the TextEdit's own context menu into the new window's overlay.
    void windowChanged(Window* old) override;
    /// The pointer left: a hover ends (hoverEnded from the next afterLayout).
    void hoverWithinChanged(bool inside) override;
    /// The TextEdit's own menu for the text itself; nothing for a click in the gutter (that press
    /// is gutterPressed's, whatever the menu); a target inside it (the find bar, whose fields answer
    /// with their own edit menus first) is passed on to the ancestors, and so is a touch hold's
    /// question while this editor is not focusable() (it cannot select by touch, and its finger stays
    /// a pan). A host menu set with setContextMenu is opened as Widget's default does.
    std::optional<Menu*> contextMenuFor(Widget& target, std::optional<Vec2> point) override;
    /// A touch hold opening the context menu: the caret goes where a secondary press puts it.
    /// Nothing while this editor is not focusable() and has no host menu (setContextMenu other
    /// than its own edit menu): the menu is then an ancestor's.
    void touchContextPress(Vec2 point) override;
    /// The touch hold (Widget): accepted while enabled and focusable() over the text box or the
    /// gutter, not over the find bar, nor while flinging (an editor that cannot take focus does
    /// not select by touch: its finger stays a pan). touchHeld selects (see "Pointer" and "Gutters").
    bool acceptsTouchHold(Vec2 point) const override;
    void touchHeld(const PointerEvent& e) override;
    Size measureContent(Size available) override;
    void placeContent(Rect contentBox) override;
    bool translatesOnScroll() const override { return false; }
    void userScrolled() override;
    void offsetRequested() override;
    /// setScrollOffset drops a pending revealPosition (or caret reveal).
    void dropPendingReveals() override;
    /// Accessibility: role TextArea, states multiline and readOnly, the name label() (Widget's
    /// default), the value the whole document, and the primary selection's anchor
    /// (selectionStart) and caret (selectionEnd) as UTF-8 byte offsets into it. Actions while
    /// enabled: SetText (not in read-only mode) replaces the document as one undo step, the way
    /// Primary+A then a paste does (edited once); SetSelection sets one selection from the offsets
    /// (clamped, rounded down to a code point) and reveals its caret (selectionChanged once, as
    /// input); ScrollForward and ScrollBackward are ScrollArea's: offered while a page that way
    /// would move the view, they page the view only (scrolled follows; the carets, the selections
    /// and the typing run are untouched, nothing else is emitted). Focus is Widget's.
    /// Cost: the value is the document's text, copied out of the piece table (O(bytes)) only when
    /// the document (its id) or its revision changed since the last description, and stamped
    /// (AccessInfo::valueRevision, accessibilityValueStamp). A re-describe of an unchanged
    /// document compares integers only: the tree's reused AccessInfo already holds the stamped
    /// copy, so nothing is copied into it, and the tree compares the stamps, not the bytes. A
    /// changed document costs one copy out of the piece table, one into the tree's AccessInfo and
    /// one byte compare with the previous value. The kept copy costs the document's size in memory
    /// once a screen reader has described the editor. Nothing of this runs without an active reader.
    void describeAccessibility(AccessInfo& out) const override;
    std::uint64_t accessibilityValueStamp() const override;
    bool performAccessibilityAction(AccessAction action, const AccessArgs& args) override;
    /// The app's Edit menu (Window::performEdit): what the TextEdit's own menu has enabled, and what its
    /// items do. With nothing selected Copy and Cut take the caret's line, as their keys do.
    ///@{
    bool performEditAction(EditAction action) override;
    bool canPerformEditAction(EditAction action) const override;
    ///@}
    /// Text drops (see "Drag and drop" under "Pointer"). With a DropHandler set on the editor,
    /// they are Widget's: the handler alone answers.
    ///@{
    DropAction dragOver(const DragEvent& e) override;
    void dragLeave() override;
    bool drop(const DragEvent& e, DropAction action) override;
    ///@}

private:
    friend class TextFindBar;
    friend struct TestAccess;
    /// @cond WB_INTERNAL
    friend struct detail::CodeKeyboard;
    /// @endcond
    /// That pointer's press is over, or another's now: no tap, no drag of text or of a selection, no
    /// drag after a touch hold comes of it. No user code.
    void forgetPress(PointerType type, std::uint64_t id) override;
    /// The find bar lies over the text: no finger inside it, on a disabled part or not, scrolls it.
    bool keepsFingerFrom(const Widget& inside) const override;
    /// How many times describeAccessibility copied the document's text (tests only, through
    /// TestAccess::accessValueCopies).
    std::size_t accessValueCopies() const;
    /// For a CodeEditor: autocorrect and capitals off, but not what the app set itself
    /// (setAutocorrect, setCapitalization).
    void useCodeKeyboard();
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// @}

}  // namespace wb
