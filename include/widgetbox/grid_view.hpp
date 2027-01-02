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

#include "widgetbox/geometry.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/item_selection.hpp"
#include "widgetbox/item_view.hpp"
#include "widgetbox/signal.hpp"

namespace wb {

/// @addtogroup editor
/// @{

class Context;

/// A virtualized thumbnail grid of a ListModel's column 0 (text and icon): cells of cellSize()
/// (default 96 x 112), cellSpacing() apart (default 8), flowed row-major inside the view's padding
/// into max(1, floor((width - padding.left - padding.right + spacing) / (cell.w + spacing)))
/// columns. With a minimum cell width (setMinCellWidth) the cells widen instead to fill the row
/// exactly, and a height function (setCellHeightForWidth) can size them from their width;
/// cellBox() is the cell size in use. Keys are the cell indices (they shift on insert,
/// remove and move, as a ListView's).
/// typeName "GridView", Role::GridView, cells "GridCell" (ViewItem::Layout::Tile: the icon
/// fitted in the top square, the text centred and elided below). In a right-to-left layout the first
/// cell is at the right, with the room left over by the last column at the left. Parts "thumb"
/// (ScrollArea's), "marquee", "dropIndicator" (ItemView's) and "track" (ScrollArea's). The view
/// keeps its model alive. Drops on cells are on by default (setDropOnItems).
///
/// Only the grid rows meeting the viewport are materialised, plus ItemView::kOverscan cells on
/// each side. A change of the column count (a resize, setCellSize, setCellSpacing, the padding)
/// keeps the first visible cell's grid row at the top (applied inside arrange, running no user
/// code other than the minimum-width function and the height function).
///
/// Keys (while the view has focus; ItemView's modifiers: Shift extends from the anchor, Primary
/// moves the current cell only, Multi): Left/Right move by one cell the way they point (right to
/// left Left goes to the next cell), Up/Down by a grid row,
/// PageUp/PageDown by the grid rows that fit whole in the viewport (at least one), all keeping
/// the column (a move into a partial last row that has no cell in that column goes to the last
/// cell; at the first or last row they stay); Home/End go to the first and last cell; the
/// gamepad D-pad moves as the arrows. Every other key as ItemView. Past a disabled cell (ItemView,
/// "Disabled rows") the row keys go on in its column, and to the nearest cell when that has none, or
/// when the last row has no cell in the column.
///
/// Marquee (rubber-band) selection, only in SelectionMode::Multi (in the other modes a press on
/// empty space does what it does in any item view: nothing): a mouse or pen primary-button press
/// on empty space (no cell, not a scrollbar) and a drag draw a rectangle (part "marquee",
/// painted over the cells and after the scrollbars) from the press to the pointer. Its start
/// stays on the content, so it grows as the view scrolls. It selects the cells it touches: in
/// place of the selection at the press, or added to it when Primary was held at the press.
/// Disabled cells are left out.
/// The press focuses the view and does not move the current cell; a plain press on empty space
/// without a drag clears the selection. While the pointer is within
/// ScrollArea::kAutoScrollMargin of the viewport's top or bottom edge (or past it), a 1/60 s
/// Context timer scrolls toward it (ScrollArea::autoScroll, integrating over the real elapsed
/// Context::time(), at most 0.1 s per step, so a stalled frame does not jump), extending the
/// marquee, and keeps scrolling while the pointer is held still there, until the content's end.
/// The release, a Cancel or the loss of the pointer capture (hiding, disabling, removal) end it,
/// keeping the selection as it is, and cancel the timer; Escape (key-down, not a repeat, while
/// the view holds the marquee's pointer, Widget::cancelPointerGesture) cancels it, restoring
/// the selection the press found. One marquee at a
/// time: while one runs, other pointers' presses on empty space do not start one (they act as
/// in any item view). Touch never draws a marquee: it pans, as in any item view.
class GridView : public ItemView {
public:
    GridView();
    ~GridView() override;

    /// Shows `model` (null clears), reading its rowCount() once; its signals keep the view in
    /// step from then on.
    GridView& setModel(std::shared_ptr<ListModel> model);
    ListModel* model() const { return model_.get(); }

    /// The cell size (default {96, 112}); non-finite or smaller sizes count as 1. Keeps the
    /// current cell shown (scrollToIndex) and the first visible row at the top.
    GridView& setCellSize(Size s);
    Size cellSize() const { return cell_; }
    /// The space between cells, both ways (default 8); non-finite or negative values count as 0.
    /// Keeps the current cell shown, as setCellSize. (ScrollArea::setSpacing, the Column spacing,
    /// has no effect on a grid.)
    GridView& setCellSpacing(float s);
    float cellSpacing() const { return gap_; }
    /// The minimum cell width (default 0). Above 0, the column count is how many cells of at
    /// least this width fit, max(1, floor((width + spacing) / (minimum + spacing))) of the width
    /// inside the padding, and the cells widen to fill the row exactly: each is
    /// (width - spacing * (columns - 1)) / columns wide (the whole width when the minimum is wider
    /// than it, and at least 1). 0 keeps cellSize().w. Non-finite or negative values count as 0,
    /// values between 0 and 1 as 1. Keeps the current cell shown and the first visible row at the
    /// top, as setCellSize. Replaces a function setMinCellWidthFor set.
    GridView& setMinCellWidth(float w);
    /// The minimum cell width as a function, for a minimum that depends on other state (the
    /// widest caption in the theme's fonts): asked during layout, afresh in each measure and
    /// arrange of the view, as the height function is (setCellHeightForWidth); a theme, font,
    /// scale preset or text scale change relays the view out, so it gives its new minimum with no
    /// app code. Its result is cleaned as setMinCellWidth's. Replaces the number
    /// setMinCellWidth set; an empty function goes back to that number (0 when there is none).
    /// The function must only compute a width, not change this view or the widget tree. Keeps
    /// the current cell shown, as setCellSize.
    GridView& setMinCellWidthFor(std::function<float()> f);
    /// The minimum cell width in use: setMinCellWidth's, or with a function
    /// (setMinCellWidthFor) its result as of the last layout (0 before it). 0 when the cells keep
    /// cellSize().w.
    float minCellWidth() const { return minWFor_ ? minWAsked_ : minW_; }
    /// The cell height for a cell width (a cover and a caption: `w + captionHeight`), in place of
    /// cellSize().h; an empty function restores cellSize().h. A result that is not finite or under
    /// 1 counts as 1. It applies to the fixed cellSize().w as well as to a minimum cell width.
    /// Called during layout: afresh in each layout pass of the view (once per cell width in use),
    /// so a function that reads other state (the theme's fonts, a scale) gives its new height at
    /// the next layout; a theme or font change (themeChanged), a scale preset or a system text
    /// scale change relays the view out. A change of state that relays nothing out shows at the
    /// next layout (invalidateLayout() asks for one). The function must only compute a height,
    /// not change this view or the widget tree. Keeps the current cell shown and the first
    /// visible row at the top, as setCellSize.
    GridView& setCellHeightForWidth(std::function<float(float)> f);
    /// The cell size in use as of the last layout (cellSize() before it): cellSize(), or the width
    /// filling the row (setMinCellWidth) and the height function's height (setCellHeightForWidth).
    Size cellBox() const { return laidOut_ ? box_ : cell_; }
    /// The column count as of the last layout (1 before it): from the content viewport's width
    /// (ScrollArea::contentViewportSize: the viewport less a scrollbar gutter's room, if any), the
    /// same width the cells are placed in (with horizontal scrolling the content stays that wide).
    std::size_t columns() const { return cols_; }
    /// The marquee being dragged, in window layout units at the current offset (normalised: a
    /// non-negative size), or none.
    std::optional<Rect> marquee() const;

    std::string_view typeName() const override { return "GridView"; }
    Role role() const override { return Role::GridView; }
    void arrange(Rect r) override;
    bool handleEvent(const Event& e) override;

    /// Widget::setTooltip, returning this type for fluent chains.
    GridView& setTooltip(std::string text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    GridView& setTooltip(RichText text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    GridView& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }
    /// Connects fn to scrolled.
    GridView& onScrolled(std::function<void(Vec2)> fn) {
        scrolled.connect(std::move(fn));
        return *this;
    }
    /// ItemView's setters and helpers, returning this type for fluent chains. setRowHeight only
    /// sizes where parked cells wait; the grid's geometry is cellSize().
    ///@{
    GridView& setSelectionMode(SelectionMode mode) { ItemView::setSelectionMode(mode); return *this; }
    GridView& setSelection(ItemSelection s) { ItemView::setSelection(std::move(s)); return *this; }
    GridView& clearSelection() { ItemView::clearSelection(); return *this; }
    GridView& setRowHeight(float h) { ItemView::setRowHeight(h); return *this; }
    GridView& setDelegate(ItemDelegate d) { ItemView::setDelegate(std::move(d)); return *this; }
    GridView& setVisibleRows(float rows) { ItemView::setVisibleRows(rows); return *this; }
    GridView& setEditable(bool on) { ItemView::setEditable(on); return *this; }
    GridView& setEditOnDoubleClick(bool on) { ItemView::setEditOnDoubleClick(on); return *this; }
    GridView& scrollToIndex(std::size_t index, RevealAlign align = RevealAlign::Nearest) {
        ItemView::scrollToIndex(index, align);
        return *this;
    }
    ///@}
    /// ScrollArea's setters, returning this type (setKeyboardScroll has no effect on item views).
    ///@{
    GridView& setKeyboardScroll(KeyboardScroll mode) {
        ScrollArea::setKeyboardScroll(mode);
        return *this;
    }
    GridView& setDirections(bool horizontal, bool vertical) {
        ScrollArea::setDirections(horizontal, vertical);
        return *this;
    }
    GridView& setScrollbarGutter(ScrollbarGutter gutter) {
        ScrollArea::setScrollbarGutter(gutter);
        return *this;
    }
    ///@}
    /// Connects fn to selectionChanged.
    GridView& onSelectionChanged(std::function<void()> fn) {
        selectionChanged.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to currentChanged.
    GridView& onCurrentChanged(std::function<void(std::optional<ItemKey>)> fn) {
        currentChanged.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to activated.
    GridView& onActivated(std::function<void(ItemKey)> fn) {
        activated.connect(std::move(fn));
        return *this;
    }
    /// ItemView's drag and drop setters and helpers, returning this type for fluent chains.
    ///@{
    GridView& setDragEnabled(bool on) { ItemView::setDragEnabled(on); return *this; }
    GridView& setDropEnabled(bool on) { ItemView::setDropEnabled(on); return *this; }
    GridView& setDropOnItems(bool on) { ItemView::setDropOnItems(on); return *this; }
    GridView& setDropFilter(std::function<DropAction(const DragEvent&, const DropPosition&)> filter) {
        ItemView::setDropFilter(std::move(filter));
        return *this;
    }
    ///@}
    /// Connects fn to dragStarting.
    GridView& onDragStarting(std::function<void(const std::vector<ItemKey>&, DragData&, DragOptions&)> fn) {
        dragStarting.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to dropped.
    GridView& onDropped(std::function<void(const DragEvent&, const DropPosition&, DropAction)> fn) {
        dropped.connect(std::move(fn));
        return *this;
    }

protected:
    ItemKey keyAt(std::size_t index) const override { return index; }
    std::optional<std::size_t> indexOfKey(ItemKey key) const override;
    void bindItem(ViewItem& item, std::size_t index) override;
    bool keysShiftWithRows() const override { return true; }
    bool contiguousKeys() const override { return true; }
    std::string itemText(std::size_t index) override;
    void itemTextInto(std::size_t index, std::string& out) override;
    std::optional<std::size_t> modelRowCount() const override;
    bool keyEnabled(ItemKey key) const override;  ///< ListModel::enabled
    void applyRowChange(const RowChange& c, bool more) override;
    /// Editing in place: the model's canEdit, commitEdit and text for column 0; no other column.
    ///@{
    bool canEditItem(ItemKey key, std::size_t column) const override;
    std::optional<std::string> commitItemEdit(ItemKey key, std::size_t column, std::string text) override;
    std::string editText(ItemKey key, std::size_t column) const override;
    std::optional<std::string> modelEditText(ItemKey key, std::size_t column) const override;
    ///@}
    bool handleItemKey(const KeyEvent& k) override;
    /// Accessibility: ItemView's, as a Grid of columns() columns: rowCount the grid rows
    /// (ceil(count() / columns())), columnCount columns(); item i is a ListItem at rowIndex
    /// i / columns(), columnIndex i % columns().
    void describeAccessibility(AccessInfo& out) const override;
    void describeAccessibilityRow(std::size_t index, AccessInfo& out) const override;

    Size contentExtent(Size viewport) const override;
    /// `rows` rows of cells at `width`, the spacing between them (a fraction of a row after a
    /// whole gap), and the vertical padding.
    float visibleRowsExtent(float rows, float width) const override;
    Rect itemBox(std::size_t index, Rect contentBox) const override;
    /// Whole grid rows: the cells of every grid row meeting the viewport.
    std::pair<std::size_t, std::size_t> visibleRange(Rect contentBox, Rect viewport) const override;
    Size measureContent(Size available) override;
    std::span<const std::string_view> styleParts() const override;
    /// ScrollArea's scrollbars and ItemView's drop indicator first, then the marquee.
    void paintOverChildren(Painter& p) override;
    void captureDropped(PointerType type, std::uint64_t pointerId) override;
    /// ItemView's, and after a change of the layout's direction selects again what a held marquee touches.
    void afterLayout() override;
    /// Cells: the left and right quarters (halves without drops on items) before and after a
    /// cell, or right to left after and before it, a line in the spacing between them; a place after
    /// the last cell is the end.
    std::optional<DropPlace> dropPlaceAt(Vec2 point) const override;
    /// Ends a marquee of the dragging pointer.
    void itemDragStarted(const PointerEvent& p) override;
    /// ItemView's, then drops the height function's cached height and relayouts, so a function
    /// that reads the theme or the fonts gives its new height.
    void themeChanged() override;

private:
    struct Marquee {
        PointerType type;
        std::uint64_t pointerId;
        Vec2 start;  ///< content units (toContent)
        Vec2 pos;    ///< the pointer, window layout units
        ItemSelection base;  ///< kept under the marquee (Primary at the press), else empty
        ItemSelection before;  ///< the selection at the press, restored by Escape
        bool fromRight;  ///< the layout's direction when the cells were last selected
        /// The cells asked whether they are enabled, and those that are not: once each until the model
        /// changes, as every move of the pointer selects afresh.
        ItemSelection asked, off;
    };
    /// The column count for a content width.
    std::size_t columnsFor(float width) const;
    /// The cell size for a content width (calls the height function; its result is cached for the
    /// current layout).
    Size cellFor(float width) const;
    /// The grid-row stride of the cell size in use as of the last layout.
    float stride() const { return cellBox().h + gap_; }
    /// A window point in content units at the current offset: down from the content box's top, and
    /// across from the side where the cells start. toWindow is its way back.
    Vec2 toContent(Vec2 p) const;
    /// How far a window x is from the side where the cells start: toContent()'s x, not rounded.
    double fromStart(float x) const;
    Vec2 toWindow(Vec2 p) const;
    bool handleMarquee(const PointerEvent& p);
    /// Escape while the marquee's pointer is held: cancels it (user code: selectionChanged).
    bool cancelPointerGesture() override;
    /// Selects base plus the cells the marquee touches (user code: selectionChanged).
    void applyMarquee();
    /// Adds the enabled cells in [a, b] to `out`. False when user code (the model) changed the cells or
    /// ended the marquee.
    bool addEnabledCells(ItemSelection& out, std::size_t a, std::size_t b);
    /// Asks the minimum width function, if any, into minWAsked_ (user code).
    void askMinWidth();
    void endMarquee();
    void armAutoScroll();
    void stopAutoScroll();
    void autoScrollStep();

    std::shared_ptr<ListModel> model_;
    ScopedConnection inserted_, removed_, moved_, changed_, reset_;
    Size cell_{96, 112};
    float gap_ = 8;
    float minW_ = 0;
    std::function<float()> minWFor_;
    /// The minimum width function's last result (cleaned), asked in each measure and arrange.
    mutable float minWAsked_ = 0;
    std::function<float(float)> heightFor_;
    /// The height function's last call in this layout: its cell width and the height it gave
    /// (cleaned). Dropped at the start of each measure and arrange and on themeChanged.
    mutable float heightForW_ = -1, heightForH_ = 1;
    bool arranging_ = false;  ///< inside arrange: its own measures keep the height it asked for
    Size box_{96, 112};  ///< the cell size of the last arrange
    Insets pad_{};  ///< the style's padding, as of the last measure or arrange
    std::size_t cols_ = 1;
    float width_ = 0;  ///< the viewport width of the last arrange, for a measure along an infinite width
    /// The geometry of the last arrange, to keep the first visible row across a reflow.
    bool laidOut_ = false;
    std::size_t lastCols_ = 1;
    float lastStride_ = 0, lastGap_ = 0, lastPadTop_ = 0;
    std::optional<Marquee> marquee_;
    Context* timerCtx_ = nullptr;
    TimerId timer_{};
    double lastStep_ = 0;
};

/// @}

}  // namespace wb
