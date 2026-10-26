#pragma once
// TextEdit's internals: the row map, line layouts and the widget's private state (not
// installed; tests/core includes it for white-box tests).
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "widgetbox/context.hpp"
#include "widgetbox/font.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/text_document.hpp"
#include "widgetbox/text_edit.hpp"

namespace wb::detail {

// Each line's visual row count (0 for a hidden line), with prefix sums in a Fenwick tree.
// setRows is O(log n); insertLines and eraseLines rebuild the tree in one linear pass.
class RowMap {
public:
    void reset(std::size_t lines, std::uint32_t rowsEach);
    void setRows(std::size_t line, std::uint32_t rows);
    void insertLines(std::size_t at, std::size_t n, std::uint32_t rows);
    void eraseLines(std::size_t at, std::size_t n);
    std::uint32_t rows(std::size_t line) const { return line < rows_.size() ? rows_[line] : 0; }
    // The rows of every line before `line`.
    std::size_t firstRow(std::size_t line) const;
    std::size_t totalRows() const { return total_; }
    std::size_t lineCount() const { return rows_.size(); }
    // The line holding visual row `row` and the row's index within it (hidden lines skipped).
    // A row past the end gives the last row of the last line with rows ({0, 0} when none has).
    std::pair<std::size_t, std::size_t> lineAtRow(std::size_t row) const;

private:
    void rebuild();
    std::vector<std::uint32_t> rows_;
    std::vector<std::size_t> tree_;  // 1-based Fenwick tree over rows_
    std::size_t total_ = 0;
};

// One shaped piece of a line on one row: a chunk (or a tab) of at most TextEdit::kChunkBytes
// bytes. `begin`/`end` are byte offsets in the line; `x` is where it starts on its row. Its
// `stops` are its own caretStops, relative to the segment (bytes from `begin`, x from `x`).
// `run` is shaped when the segment is first painted (null before, and always for a tab), under
// the provider's `atlasGeneration`; `hash` (of its bytes) lets an edited line keep the chunks
// whose bytes did not change.
struct Segment {
    std::size_t begin = 0, end = 0;
    float x = 0;
    std::uint32_t row = 0;
    std::shared_ptr<const GlyphRun> run;
    std::vector<CaretStop> stops;
    float width = 0;  // the widest stop's x
    std::uint64_t hash = 0;
    std::uint64_t atlasGeneration = 0;
    bool tab = false;
};

// A laid-out line: its segments in byte order, its row count and width.
struct LineLayout {
    static constexpr std::size_t kClean = std::numeric_limits<std::size_t>::max();
    std::vector<Segment> segments;
    std::uint32_t rows = 1;
    float width = 0;
    std::uint64_t lastUsed = 0;  // the paint or placement stamp that last touched it
    // The first column an edit changed since the layout was made (kClean: unchanged). The line
    // is laid out again at its next use, keeping the chunks whose bytes are unchanged.
    std::size_t dirtyFrom = kClean;
};

}  // namespace wb::detail

namespace wb {

struct TextEdit::Impl {
    static constexpr float kUnset = std::numeric_limits<float>::quiet_NaN();

    explicit Impl(TextEdit& self) : self(self) {}

    TextEdit& self;
    std::shared_ptr<TextDocument> doc;
    ScopedConnection adjustConn, resetConn;

    // Selections (sorted, never overlapping, at least one) with each one's sticky x (NaN: none).
    std::vector<TextSelection> sels{TextSelection{}};
    std::vector<float> sticky{kUnset};
    std::size_t primary = 0;
    // True while this view applies its own edit (a caret at the insertion point moves past it).
    bool editing = false;

    bool readOnly = false;
    bool indentSpaces = false;
    int indentWidth = 4;
    bool tabMovesFocus = false;
    std::size_t lineLimit = 0;
    // An edit by input or a public edit call happened; edited is emitted at the end of it.
    bool editedPending = false;
    // The direction of the last plain stop deletion (-1 Backspace, 1 Delete, 0 none): a change
    // of direction starts a new undo step.
    int lastDeleteDir = 0;
    std::string placeholder;
    std::size_t minLines = 3, maxLines = 3;
    WrapMode wrap = WrapMode::Off;
    int tabWidth = 4;

    // ---- layout (text_edit_layout.cpp) ----
    detail::RowMap rows;
    std::vector<std::unique_ptr<detail::LineLayout>> layouts;  // one slot per line
    std::size_t laidOut = 0;                                   // non-null slots
    std::uint64_t stamp = 0;
    float maxWidth = 0;      // the widest line laid out since setText (wrapping off)
    bool widthGrew = false;  // placeContent found a line wider than the content
    std::optional<TextPosition> reveal;
    TextEditStats stats;
    // What the layouts were made with; a difference drops them all.
    const FontProvider* keyProvider = nullptr;
    std::uint64_t keyFonts = 0;
    std::string keyFamily;
    float keySize = 0, keyScale = 0;
    int keyTab = 0;
    float spaceAdvance = -1;  // lazily measured; < 0: not yet
    std::string lineBuf;      // scratch
    // A window of one line's bytes for word movement, Home and double clicks, so they never copy a
    // whole (possibly megabyte) line. Dropped by every document change.
    struct LineWindow {
        static constexpr std::size_t kHalf = 2048;
        std::size_t line = static_cast<std::size_t>(-1), base = 0;
        std::string text;
        bool toEnd = false;  // the window reaches the line's end
    };
    LineWindow window;

    // ---- input state (text_edit.cpp) ----
    TimerId blinkTimer = TimerId::Invalid;
    bool caretOn = true;
    bool dragging = false;
    PointerType dragType = PointerType::Mouse;
    std::uint64_t dragId = 0;
    Vec2 dragPos{};
    // What the press selected: 0 a caret (the drag extends by stops), 1 a word, 2 a line (the
    // drag extends by that unit from dragOrigin).
    int dragUnit = 0;
    TextSelection dragOrigin;
    TimerId autoTimer = TimerId::Invalid;
    double autoLast = 0;
    bool tapPending = false, tapPanned = false;
    PointerType tapType = PointerType::Touch;
    std::uint64_t tapId = 0;
    bool overBar = false;  // the mouse hovers a scrollbar (Arrow cursor)

    // ---- IME composition (text_edit.cpp; drawn by text_edit_layout.cpp) ----
    std::string preedit;            // empty: not composing
    std::size_t preeditCursor = 0;  // the caret in it, a byte offset
    // An empty TextEditingEvent ended a composition (imeEnded, set by that event), so a
    // TextInputEvent in the next event is its commit (imeJustEnded, set for that event).
    bool imeEnded = false, imeJustEnded = false;
    // The primary selection's start line as shown while composing, and its layout (built on use).
    std::string composeText;
    std::unique_ptr<detail::LineLayout> composeLine;

    // ---- document (text_edit.cpp) ----
    void attach(std::shared_ptr<TextDocument> d);
    void onAdjusting(const TextChange& c);
    void onReset();
    // Collapses to {0, 0}, ends a drag, drops every layout.
    void resetView();

    // ---- selections (text_edit.cpp) ----
    // Clamps, sorts and merges sels (with sticky), keeping `primary` on its selection.
    void normalize();
    void setAll(std::vector<TextSelection> s, std::size_t prim);
    // Applies a caret move to every selection (keeping the anchors when extending), then
    // normalizes, ends the undo run, restarts the blink and (revealCaret) reveals the primary caret.
    template <class F>
    void moveCarets(F&& to, bool extend, bool keepSticky = false, bool revealCaret = true);
    void vertical(long long rowsBy, bool extend);
    // The code point starting at byte b (a code-point boundary) of `line`, through `window`.
    char32_t codePointAt(std::size_t line, std::size_t b);
    // One caret stop left or right of p, crossing line ends.
    TextPosition stepLeft(TextPosition p);
    TextPosition stepRight(TextPosition p);
    TextPosition wordLeft(TextPosition p);
    TextPosition wordRight(TextPosition p);
    TextPosition home(TextPosition p);
    TextSelection wordAt(TextPosition p);
    TextSelection lineAt(std::size_t line) const;
    std::string clipboardText() const;
    void endDrag();
    // Extends the drag's selection to `at` by the drag's unit.
    void dragTo(TextPosition at);
    void armAutoScroll();
    void autoScrollStep();
    void restartBlink();
    void stopBlink();
    bool handleKey(const KeyEvent& k);
    bool handlePointer(const Event& e, const PointerEvent& p);
    bool handleText(const TextInputEvent& t);
    bool handleEditing(const TextEditingEvent& t);

    // ---- editing (text_edit.cpp) ----
    // Applies one replacement per selection (in selection order; overlapping ranges are joined)
    // as one recorded applyEdits. `collapse`: every selection becomes a caret after its inserted
    // text; otherwise the selections are mapped, an insertion at a selection's edge leaving it
    // before the text. Returns whether the document changed (then edited is pending).
    bool edit(std::vector<TextReplace> perSelection, EditMerge merge, bool collapse);
    void typeText(std::string_view text, EditMerge merge);
    void deleteKey(bool back, bool word);
    void indent();
    void outdent();
    // The lines the selections touch, ascending (a selection ending at column 0 of a later line
    // does not touch that line).
    std::vector<std::size_t> touchedLines() const;
    bool cut();
    bool paste();
    bool undoRedo(bool redo);
    // Emits edited when an edit is pending.
    void flushEdited();
    // Ends the composition, telling the platform (a throw swallowed).
    void abandonComposition();
    // Ends the composition without telling the platform.
    void clearPreedit();

    // ---- layout (text_edit_layout.cpp) ----
    // Drops every layout when the font, scale or tab width changed. Returns whether it did.
    bool syncKey();
    void dropLayouts();
    float scale() const;
    float lineHeight() const;
    Insets padding() const;
    // bounds() inset by the padding.
    Rect textBox() const;
    // Window units of row 0's top-left (the text box's top-left minus the scroll offset).
    Vec2 origin() const;
    // The rows [first, last) the text box shows at vertical offset offY.
    std::pair<std::size_t, std::size_t> visibleRows(float offY, float boxH) const;
    std::pair<std::size_t, std::size_t> visibleRows() const;
    // The line's layout, laid out first when missing or dirty.
    detail::LineLayout& layout(std::size_t line);
    void layoutLine(std::size_t line);
    // Lays out the lines of rows [first, last).
    void layoutRows(std::pair<std::size_t, std::size_t> r);
    void trimCache();
    void adjustLayouts(const TextChange& c);
    std::vector<CaretStop> measureStops(std::string_view text);
    float spaceWidth();
    void shape(detail::Segment& g, std::size_t line);
    void shapeBytes(detail::Segment& g, std::string_view bytes);
    // Lays s out into L's segments, keeping old's chunks whose bytes are unchanged.
    void fillLayout(detail::LineLayout& L, std::string_view s, detail::LineLayout* old);

    // ---- the composition as shown (text_edit_layout.cpp) ----
    // The primary selection's start line, and the columns [a, b) of it the preedit replaces.
    std::size_t composeLineIndex() const;
    std::pair<std::size_t, std::size_t> composeSpan() const;
    bool composeOn(std::size_t line) const { return !preedit.empty() && line == composeLineIndex(); }
    // The composing line's layout (built on first use).
    detail::LineLayout& composeLayout();
    // The layout a line is shown with, and a column of it as shown (the composing line moves
    // columns after the preedit).
    detail::LineLayout& shown(std::size_t line);
    std::size_t shownColumn(std::size_t line, std::size_t col) const;
    // Selection i's caret as shown: its line and x (inside the preedit for the primary while
    // composing).
    std::size_t caretLine(std::size_t i) const;
    float caretX(std::size_t i);

    // Caret stops of a laid-out line (columns are line byte offsets).
    static std::size_t lineLength(const detail::LineLayout& L);
    static std::size_t snapColumn(const detail::LineLayout& L, std::size_t col);
    static std::optional<std::size_t> nextStop(const detail::LineLayout& L, std::size_t col);
    static std::optional<std::size_t> prevStop(const detail::LineLayout& L, std::size_t col);
    static float xOf(const detail::LineLayout& L, std::size_t col);
    static std::size_t stopAtX(const detail::LineLayout& L, std::uint32_t row, float x);
    // The position's row (first row of its line plus its row in the line).
    std::size_t rowOf(TextPosition p);
    TextPosition snap(TextPosition p);
    TextPosition positionAt(Vec2 windowPoint);
    std::optional<Rect> rectAt(TextPosition p);
    // Before ScrollArea::arrange: lays out the rows the viewport will show and applies a reveal.
    void prepareArrange(Rect r);
    void paint(Painter& p);
};

}  // namespace wb
