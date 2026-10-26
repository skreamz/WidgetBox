#pragma once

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
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/text_document.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

// How a TextEdit breaks long lines: Off scrolls horizontally, Viewport wraps rows to the text
// box's width (vertical scrolling only).
enum class WrapMode { Off, Viewport };

// Counters for counted tests and profiling (TextEdit::stats). linesLaidOut counts each line
// (re)laid out, chunksMeasured each FontProvider::caretStops call for a chunk, segmentsShaped
// each TextCache::shape call for a segment (re-shapes after an atlas eviction included), and
// textBytesRead the bytes the view copied out of the document (laying out, shaping, moving by
// words and Home).
struct TextEditStats {
    std::uint64_t linesLaidOut = 0, segmentsShaped = 0, wrapLinesMeasured = 0, linesSearched = 0,
                  chunksMeasured = 0, textBytesRead = 0;
};

// A multi-line text editor over a TextDocument (typeName "TextEdit", Role::TextEdit). It is a
// ScrollArea with no child per line: only the rows in the viewport are laid out and painted.
//
// Layout: the text box is bounds() inset by the style's padding; the padding is part of the
// scrolled content, so at the largest offset the last row sits entirely above the bottom
// padding. measure() is {kMinContentWidth, rows * lineHeight()} plus the padding, where rows is
// the row count clamped to setHeightInLines(minLines, maxLines) (default 3, 3; maxLines 0 is
// unbounded), and the height clamped to the available height. While wrapping is off the content
// is as wide as the widest line laid out so far plus kCaretWidth (it grows as lines are seen;
// setText and setDocument reset it).
//
// A line is laid out as chunks of at most kChunkBytes bytes (cut after the last space within the
// final 256 bytes of a full chunk, else at the last code-point boundary before the limit) and at
// every tab. Each chunk has its own FontProvider::caretStops, and is shaped (TextCache::shape)
// only when it is first painted, so painted glyphs and caret stops always agree. A tab is a chunk
// of its own, never shaped: it advances to the next multiple of tabWidth() space advances
// strictly after the pen, measured from the row's start. Shaping and kerning restart at every
// chunk. An edit lays its line out again, measuring only the chunks whose bytes changed. At most
// kLayoutCacheLines laid-out lines are kept (the least recently painted are dropped); a font,
// scale, theme or tab-width change drops them all.
//
// Selections: selections() is sorted, never overlapping and never empty (at least one
// selection); primary() is the one scrolling and caret() follow. Programmatic changes emit
// nothing; input emits selectionChanged once per event. Every change to the document, from any
// source, maps the selections through it (a position after it moves with it, one inside a
// removed range goes to its start, a caret at the exact insertion point of a change made by code
// or by another view stays before the inserted text). The document's reset (setText) collapses
// the selections to {0, 0} and ends a drag.
//
// Keys (while focused; Primary is Ctrl or Super/Cmd, without Alt, as in TextField):
// Left/Right move by caret stop (Primary: by word, TextField's word classes), crossing line
// ends; Up/Down by row, keeping a sticky x; Home goes to the line's first non-blank, then to
// column 0; End to the line's end; PageUp/PageDown by the text box's whole rows minus one;
// Primary+Home/End to the document's ends. Shift extends the selection; without it Left/Right
// collapse a selection to its start or end. Primary+A selects all, Primary+C copies. Every move
// by key reveals the primary caret. A, C, V, X, Z and Y with Alt alone are not consumed; Space is
// consumed only plain or with Shift (Ctrl, Cmd or Alt with Space reach the host's bindings);
// gamepad input is not consumed.
//
// Pointer: a mouse or pen press puts the caret at the nearest stop of the row under it (Shift
// extends), a drag selects (by words after a double click, by lines after a triple click),
// auto-scrolling (ScrollArea::autoScroll, on a kAutoScrollFrame
// Context timer) while the pointer is near or past the viewport's edge; a double click selects
// the word, a triple click the line with its line break. Touch never selects: a Down is not
// consumed, a pan scrolls, and a tap that did not pan puts the caret where it lifts. The cursor
// is IBeam except over the scrollbars.
//
// Painting, clipped to the text box: first every visible row's backgrounds (the "current-line"
// part's background across the row of each caret with an empty selection while focused, then
// the "selection" part's background, a selected line break shown as one space advance past the
// line's end), then every row's glyphs in the foreground colour, then the carets (kCaretWidth, blinking every kCaretBlinkSeconds on a
// Context timer while focused, cancelled on blur and in the destructor). While the document is
// empty the placeholder is drawn in the "placeholder" part's foreground.
class TextEdit : public ScrollArea {
public:
    static constexpr float kMinContentWidth = 240, kCaretWidth = 1;
    static constexpr double kCaretBlinkSeconds = 0.53;
    static constexpr std::size_t kChunkBytes = 2048, kLayoutCacheLines = 1024, kWrapBatchLines = 512;

    TextEdit();
    explicit TextEdit(std::string_view text);
    ~TextEdit() override;

    // Forward to the document (setText emits the document's reset, not changed).
    TextEdit& setText(std::string_view text);
    std::string text() const;
    TextDocument& document() const;
    const std::shared_ptr<TextDocument>& sharedDocument() const;
    // Shows another document (null: a new empty one): the selections collapse to {0, 0}, a drag
    // ends and the layouts are dropped. Emits nothing.
    TextEdit& setDocument(std::shared_ptr<TextDocument> doc);

    TextEdit& setReadOnly(bool on);
    bool readOnly() const;
    // Shown while the document is empty (default empty).
    TextEdit& setPlaceholder(std::string text);
    const std::string& placeholder() const;
    // The rows measure() asks for: the row count clamped to [minLines, maxLines] (maxLines 0:
    // unbounded). Default 3, 3.
    TextEdit& setHeightInLines(std::size_t minLines, std::size_t maxLines);
    // Stored; wrapping itself follows in a later layer step.
    TextEdit& setWrapMode(WrapMode mode);
    WrapMode wrapMode() const;
    // Tab stops every `columns` space advances, clamped to [1, 16] (default 4). Emits nothing.
    TextEdit& setTabWidth(int columns);
    int tabWidth() const;

    const std::vector<TextSelection>& selections() const;
    std::size_t primary() const;
    TextPosition caret() const;
    // Clamped to the document. Emits nothing.
    TextEdit& setSelection(TextSelection s);
    // Clamped, sorted, and merged where they overlap (or touch, when both are non-empty, or are
    // the same caret); the primary follows its selection. An empty list is one caret at {0, 0}.
    // Emits nothing.
    TextEdit& setSelections(std::vector<TextSelection> s, std::size_t primary);
    // The selections' text joined by '\n'.
    std::string selectedText() const;
    TextEdit& selectAll();
    // Puts the selected text on the platform clipboard; when every selection is empty, the
    // whole lines of the carets with their line breaks.
    void copy();

    // The nearest caret stop of the nearest row to a window point (clamped into the text box).
    TextPosition positionAt(Vec2 windowPoint) const;
    // Window layout units: the cluster's box after p on its row (a kCaretWidth box at a line's
    // end); nullopt when p's row is not in the viewport.
    std::optional<Rect> rectAt(TextPosition p) const;
    // The least scroll that shows p's row and x (inside the padding), applied at the next layout.
    TextEdit& revealPosition(TextPosition p);
    float lineHeight() const;

    const TextEditStats& stats() const;
    void resetStats();

    // ScrollArea::setScrollOffset, returning this type for fluent chains.
    TextEdit& setScrollOffset(Vec2 offset) { ScrollArea::setScrollOffset(offset); return *this; }
    // Widget::setTooltip, returning this type for fluent chains.
    TextEdit& setTooltip(std::string text) { Widget::setTooltip(std::move(text)); return *this; }
    // Connects fn to selectionChanged.
    TextEdit& onSelectionChanged(std::function<void()> fn) {
        selectionChanged.connect(std::move(fn));
        return *this;
    }

    Size measure(Size available) override;
    void arrange(Rect r) override;
    bool handleEvent(const Event& e) override;
    bool focusable() const override { return true; }
    PlatformBackend::Cursor cursor() const override;
    std::string_view typeName() const override { return "TextEdit"; }
    Role role() const override { return Role::TextEdit; }

    // After input changed the selections (once per event).
    Signal<> selectionChanged;

protected:
    // {"thumb", "selection", "placeholder", "current-line", "find-match", "find-current"}.
    std::span<const std::string_view> styleParts() const override;
    void paintContent(Painter& p) override;
    void focusChanged(bool gained) override;
    void afterLayout() override;
    Size measureContent(Size available) override;
    void placeContent(Rect contentBox) override;
    bool translatesOnScroll() const override { return false; }
    void userScrolled() override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace wb
