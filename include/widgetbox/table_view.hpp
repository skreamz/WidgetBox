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
#include <unordered_map>
#include <utility>
#include <vector>

#include "widgetbox/item_model.hpp"
#include "widgetbox/item_view.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

/// @addtogroup editor
/// @{

class TableView;

/// A table column's sort order.
enum class SortOrder { Unsorted, Ascending, Descending };

/// Natural order, a strict weak order: ASCII letters compare case-insensitively, and runs of
/// digits compare by their numeric value (as strings: leading zeros stripped, the longer run
/// larger, then by bytes, so any length works without overflow); a string that runs out first
/// is smaller. Strings equal under these rules are ordered by their bytes, so only identical
/// strings are equivalent. "file2" < "file10", "File3" < "file4", "a01" < "a1".
bool naturalLess(std::string_view a, std::string_view b);

/// How a TableView column takes its width (TableColumn::sizing).
enum class ColumnSizing : std::uint8_t {
    /// Its `width` (the default).
    Fixed,
    /// The widest of its title and its cells (TableColumn::fitRows says which rows), plus the
    /// section padding: worked out again after a model reset or data change and after a theme,
    /// scale or font change.
    FitContent,
    /// A share of the room the other columns leave in the view, by TableColumn::stretch, never
    /// narrower than `minWidth`.
    Stretch,
};

/// One column of a TableView, in display order. Widths are layout units; a width below minWidth
/// (or not finite) counts as minWidth, and minWidth below 0 (or not finite) as 0. `sizing` says
/// which width the column shows (ColumnSizing; the default Fixed shows `width`). `stretch` is a
/// Stretch column's weight (not finite or below 0: 0, a column held at its minWidth). `fitRows`
/// is the rows a FitContent column measures: 0, the rows on screen (it then only widens while
/// scrolling, until the next refit); N, the model's first N rows, for a width that doesn't
/// depend on scrolling. A column delegate's widgets exist only on the rows on screen, so a
/// delegated column measures those: with fitRows 0 rows that come on screen later widen it as
/// usual; with fitRows > 0 it measures the rows on screen at each refit only and does not widen
/// while scrolling. modelColumn is the ListModel column the cells read (npos: the column's
/// index when it is first added). `less` orders two model rows for sorting (empty: the cells'
/// texts). A `delegate` makes each row's cell a widget: its `create` adds the widget to the row
/// (item.add<T>(...)) and returns it, its `bind` reads item.index() and item.key() and fills it
/// (user code, run as ItemDelegate's).
/// Every field has a default, so designated initializers may name only some
/// (`{.title = "Name", .width = 200}`).
struct TableColumn {
    std::string title;
    float width = 120, minWidth = 32;
    bool resizable = true, sortable = true, visible = true;
    Align align = Align::Start;
    std::size_t modelColumn = static_cast<std::size_t>(-1);
    std::function<bool(std::size_t, std::size_t)> less{};
    ItemDelegate delegate{};
    /// Which width the column shows (Fixed: `width`).
    ColumnSizing sizing = ColumnSizing::Fixed;
    /// A Stretch column's weight in the room left over.
    float stretch = 1.f;
    /// The rows a FitContent column measures: 0, the rows on screen; N, the model's first N.
    std::size_t fitRows = 0;
    /// The column's stable name, for TableView::columnIndex and saved layouts (TableLayoutState):
    /// unique within the table, or empty (the default) for a column that needs none.
    std::string id{};
};

/// One column in a TableLayoutState.
struct TableColumnState {
    /// The column's TableColumn::id.
    std::string id;
    /// Its stored TableColumn::width (what a Fixed column shows).
    float width = 0;
    /// Whether it is shown.
    bool visible = true;
    /// Its sizing: a column the user resized is Fixed, whatever the app gave it. Restoring with
    /// none (a layout stored without it), or with a value that is no ColumnSizing, leaves the
    /// column's sizing as it is.
    std::optional<ColumnSizing> sizing{};
    /// Equal when every field is.
    bool operator==(const TableColumnState&) const = default;
};

/// What a user changes about a TableView's columns: their order, widths and visibility, and the
/// sort. A plain value (TableView::layoutState and restoreLayoutState) for the app to store as
/// it likes.
struct TableLayoutState {
    /// The columns that have an id, in display order.
    std::vector<TableColumnState> columns;
    /// The sorted column's id; empty while unsorted, and when that column has no id.
    std::string sortColumn;
    /// The sort's order; Unsorted whenever sortColumn is empty.
    SortOrder sortOrder = SortOrder::Unsorted;
    /// Equal when every field is.
    bool operator==(const TableLayoutState&) const = default;
};

/// The sticky header of a TableView: one section per visible column, drawn by the header itself
/// (no widget per column) and offset by the body's horizontal scroll. In a right-to-left layout
/// the first section is at the right, and a section's end, below, is its left side. Only a
/// TableView creates it. typeName "TableHeader", Role::TableHeader, parts "section" and
/// "sortArrow".
///
/// Looks: the header's own style fills its bounds and draws a bottom line (border, borderWidth
/// thick). Each section is styled theme().resolve("TableHeader", tag(), state, "section"), where
/// state is the header's Disabled bit plus Hovered (the pointer over that section), Pressed (the
/// section pressed) and Checked (the sorted column); it fills the section, draws a separator at
/// its end (border, borderWidth wide) and the title, elided and aligned like the column, inside
/// its padding, in the section style's font (which also sets the header's height and the
/// title's width for fitColumn). The resolved section styles are cached per theme generation.
///
/// Input (mouse, pen and touch, button 0): a press within kEdgeZone (kTouchEdgeZone for touch)
/// of a resizable section's end edge captures the pointer and resizes that column by the
/// pointer's travel (away from the section widens) from its displayed width, clamped at its min
/// width, while it moves (a stretched last column: widening sets its width and the edge follows; narrowing stores the
/// smaller width while the edge stays at the viewport); the first move makes a FitContent or
/// Stretch column Fixed at the dragged width. columnResized follows the release (or the Cancel)
/// when the stored width or the sizing changed, or afterLayout() when the capture was dropped.
/// Each side of an edge's zone reaches at most a third into its section. A
/// double click on an edge fits the column (TableView::fitColumn). A press elsewhere on a section
/// presses it until the release. The cursor is ResizeH over an edge and while resizing, Arrow
/// elsewhere.
///
/// Sorting and moving columns: a press on a section (outside an edge) that is released over the
/// same section without having dragged is a click: it sorts by that column (TableView's
/// Sorting). A mouse or pen press that then moves more than kDragThreshold (drag_drop.hpp)
/// horizontally drags the section: it follows the pointer (drawn last, Pressed) and the release
/// moves the column to where the section's centre is among the other visible sections' centres
/// (moveColumn, columnMoved); a Cancel drops it. Held within ScrollArea::kAutoScrollMargin of
/// the body's left or right edge (or past it), the drag scrolls the body horizontally (a 1/60 s
/// timer, ScrollArea::autoScroll) and the section stays under the pointer. Escape ends a press
/// or a column drag with no sort or move, and a resize back at the width it started from (no
/// columnResized), whatever has focus (the window asks the header's cancelPointerGesture while
/// it holds the pointer); the rest of the gesture is then ignored. Touch drags only after a long press: at the
/// first Move past kLongPressSlop from the Down, a finger held kLongPressSeconds
/// (Context::time() since the Down) drags, a quicker one is a swipe that neither drags nor sorts
/// but pans the body horizontally, following the finger from the Down as a touch pan in the body
/// does (no fling). The sorted column's section has
/// the Checked state and a chevron (part "sortArrow", its foreground) at its end, pointing up
/// for Ascending and down for Descending.
class TableHeader : public Widget {
public:
    static constexpr float kEdgeZone = 4, kTouchEdgeZone = 12;

    /// Only TableView can make one, so only TableView can build its header.
    class Passkey {
        Passkey() = default;
        friend class TableView;
    };
    TableHeader(Passkey, TableView& table);
    ~TableHeader() override;

    /// Column `displayIndex`'s section (an index into the columns, which are in display order)
    /// in window units, after the body's horizontal scroll, as of the last layout. Empty for a
    /// hidden or missing column.
    Rect sectionRect(std::size_t displayIndex) const;

    std::string_view typeName() const override { return "TableHeader"; }
    Role role() const override { return Role::TableHeader; }
    Size measure(Size available) override;
    void paint(Painter& p) override;
    bool handleEvent(const Event& e) override;
    PlatformBackend::Cursor cursor() const override;

protected:
    std::span<const std::string_view> styleParts() const override;
    void afterLayout() override;
    void captureDropped(PointerType type, std::uint64_t pointerId) override;
    void hoverWithinChanged(bool inside) override;
    /// Accessibility: one ColumnHeader part per visible column (in display order): named by its
    /// title, columnIndex its place among the visible columns, value "ascending" or "descending"
    /// on the sorted column, rect its section; while enabled(), Activate on a sortable column
    /// while sorting is enabled sorts by it, as a click on its section does.
    int accessibilityPartCount() const override;
    void describeAccessibilityPart(int index, AccessInfo& out) const override;
    Rect accessibilityPartRect(int index) const override;
    /// Not where a press resizes a column.
    bool accessibilityPartTakesPress(int index, Vec2 p, PointerType type) const override;
    bool performAccessibilityPartAction(int index, AccessAction action, const AccessArgs& args) override;
    /// @cond WB_INTERNAL
    std::uint64_t accessibilityPartsChange() const override { return columnsChange_; }
    std::shared_ptr<detail::AccessPartTarget> accessibilityPartTarget(int index) override;
    int accessibilityPartOfTarget(const detail::AccessPartTarget& target) const override;
    /// @endcond

private:
    friend class TableView;
    friend class TableBody;  // followStart
    /// @cond WB_INTERNAL
    friend class detail::GestureArena;  // touchDragPending (the window's touch hold, Layer 4b D2)
    /// @endcond
    /// Whether a touch press of this pointer on a section may still become a long-press column
    /// drag: not yet past the slop. No side effect.
    bool touchDragPending(PointerType type, std::uint64_t id) const;
    /// Forgets that pending press (a handler hold took the finger). No user code.
    void dropTouchDrag(PointerType type, std::uint64_t id);
    /// A section's style for a state, the code skins included (cached per theme, generation and
    /// codeSkinVersion).
    const Style& sectionStyle(WidgetStates state) const;
    /// The column whose resize edge holds p for that pointer type, or npos.
    std::size_t edgeAt(Vec2 p, PointerType type) const;
    /// The column whose section holds p, or npos.
    std::size_t sectionAt(Vec2 p) const;
    void setHover(std::size_t section, std::size_t edge);
    /// Ends a resize; emits columnResized when the width changed (user code).
    void endResize();
    /// Where a section dragged by dx lands: the display index for moveColumn (`from` when it
    /// stays).
    std::size_t dropIndex(std::size_t from, float dx) const;
    /// How far to the right of its place a dragged section is drawn: the pointer's travel from the
    /// press and the body's horizontal scroll since then (the sections move with it).
    float dragTravel(float pointerX) const;
    /// Whether the columns are laid out from right to left, as the body's last arrange did.
    bool fromRight() const;
    /// A distance to the right as one towards the last column: negated when fromRight().
    float towardsEnd(float dx) const;
    /// From the body's placing: when fromRight() changed, a press, a drag, a swipe or a resize under
    /// way goes on from what shows now (a press on a column hidden meanwhile ends); when only the side
    /// moved that the first column stands at, what the pointer holds stays under it. No user code.
    void followStart();
    /// The columns moved by `moved` with the right edge: the press or the resize under way follows.
    void moveHeld(float moved);
    /// Escape during a press, a column drag or a resize: the press ends with no sort or move, a
    /// resize restores the width it started from (no columnResized). Runs no user code.
    void cancelGesture();
    bool cancelPointerGesture() override;
    /// A column drag held within ScrollArea::kAutoScrollMargin of the body's left or right edge
    /// (or past it) scrolls the body horizontally from a 1/60 s Context timer.
    void armAutoScroll();
    void stopAutoScroll();
    void autoScrollStep();

    TableView* table_;
    std::uint64_t columnsChange_ = 1;  ///< bumped when a section's number may name another column
    struct Resize {
        std::uint64_t column = 0;  ///< the column's id (TableView::ids_)
        PointerType type = PointerType::Mouse;
        std::uint64_t id = 0;
        float start = 0;    ///< the pointer's x at the press
        float width0 = 0;   ///< the column's displayed width then (the drag starts from it)
        float stored0 = 0;  ///< its stored width then (columnResized when it changed)
        ColumnSizing sizing0 = ColumnSizing::Fixed;  ///< its sizing then (a move makes it Fixed)
        float lastX = 0;    ///< the pointer's last x
    };
    std::optional<Resize> resize_;
    /// Whether the column's stored width or sizing differs from the resize's start.
    bool resizedSince(std::size_t index, const Resize& r) const;
    struct Press {
        std::uint64_t column = 0;  ///< the column's id
        PointerType type = PointerType::Mouse;
        std::uint64_t id = 0;
        Vec2 start;         ///< the Down's position
        double time = 0;    ///< the Down's Context::time()
        float dx = 0;       ///< the drag's horizontal travel (dragTravel)
        bool dragging = false;
        bool swiped = false;  ///< a quick touch swipe: neither a drag nor a click; it pans the body
        float panX0 = 0;      ///< the body's horizontal offset when the swipe started
        float scrollX0 = 0;   ///< the body's horizontal offset at the press (a drag's travel)
        float lastX = 0;      ///< the pointer's last x (the auto-scroll's point)
        float grabX = 0;      ///< where the pointer took the section, at its own place and scrollX0
        float fromStart = 0;  ///< grabX as a distance from the section's starting side
    };
    std::optional<Press> press_;
    std::optional<std::uint64_t> emitPending_;  ///< columnResized in afterLayout (a dropped capture), by id
    Context* timerCtx_ = nullptr;
    TimerId timer_{};
    double lastStep_ = 0;
    std::size_t hoverSection_ = npos, hoverEdge_ = npos;
    bool fromRight_ = false;  ///< fromRight() at the last followStart()
    Rect viewport_;           ///< the body's content viewport then
    struct SectionCache {
        const Theme* theme = nullptr;
        std::uint64_t generation = 0;
        std::uint64_t skins = 0;  ///< codeSkinVersion()
        std::string tag;
        std::array<std::optional<Style>, 32> styles;
    };
    mutable SectionCache cache_;
};

/// The rows of a TableView: an ItemView scrolling both ways, with one ViewItem::Cell per visible
/// column on every row. Only a TableView creates it. typeName "TableBody", Role::TableView, rows
/// "TableRow". Keys are model rows. Its content is as wide as the visible columns (at least the
/// viewport) and count() rows tall; a horizontal scroll repaints the header in step.
class TableBody : public ItemView {
public:
    /// Only TableView can make one, so only TableView can build its body.
    class Passkey {
        Passkey() = default;
        friend class TableView;
    };
    TableBody(Passkey, TableView& table);

    ListModel* model() const { return model_.get(); }

    std::string_view typeName() const override { return "TableBody"; }
    Role role() const override { return Role::TableView; }

    /// Widget::setTooltip, returning this type for fluent chains.
    TableBody& setTooltip(std::string text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    TableBody& setTooltip(RichText text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    TableBody& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }
    /// Connects fn to scrolled.
    TableBody& onScrolled(std::function<void(Vec2)> fn) {
        scrolled.connect(std::move(fn));
        return *this;
    }
    /// ItemView's setters and helpers, returning this type for fluent chains. A row delegate
    /// (setDelegate with a create) takes precedence over the cells: its content is drawn and
    /// placed instead, and the columns' delegates make no widgets while it is set.
    ///@{
    TableBody& setSelectionMode(SelectionMode mode) { ItemView::setSelectionMode(mode); return *this; }
    TableBody& setSelection(ItemSelection s) { ItemView::setSelection(std::move(s)); return *this; }
    TableBody& clearSelection() { ItemView::clearSelection(); return *this; }
    TableBody& setRowHeight(float h) { ItemView::setRowHeight(h); return *this; }
    TableBody& setDelegate(ItemDelegate d) { ItemView::setDelegate(std::move(d)); return *this; }
    TableBody& setVisibleRows(float rows) { ItemView::setVisibleRows(rows); return *this; }
    TableBody& setEditable(bool on) { ItemView::setEditable(on); return *this; }
    TableBody& setEditOnDoubleClick(bool on) { ItemView::setEditOnDoubleClick(on); return *this; }
    TableBody& scrollToIndex(std::size_t index, RevealAlign align = RevealAlign::Nearest) {
        ItemView::scrollToIndex(index, align);
        return *this;
    }
    ///@}
    /// Gives each row a height of its own, in layout units, by its key (the model row).
    /// An empty function: uniform rows again (rowHeight()). The function is asked once per row,
    /// from afterLayout, and again for rows that changed; ItemView's class comment has the rules,
    /// under "Rows of different heights".
    TableBody& setRowHeights(std::function<float(ItemKey)> height) {
        ItemView::setRowHeights(std::move(height));
        return *this;
    }
    /// Asks the setRowHeights function for every row again, after something but the rows' data
    /// changed their heights (a font size, a density setting).
    TableBody& refreshRowHeights() {
        ItemView::refreshRowHeights();
        return *this;
    }
    /// Measured makes each row as high as its delegate's content needs at the view's width. A table
    /// row takes its tallest delegate cell, each at its column's width; its text cells do not count.
    /// A row without such content has rowHeight(). ItemView's class comment has the rules, under
    /// "Measured rows". It and setRowHeights exclude each other: the last one set wins. Uniform (the
    /// default) ends Measured, not setRowHeights.
    ///@{
    TableBody& setRowSizing(RowSizing sizing) {
        ItemView::setRowSizing(sizing);
        return *this;
    }
    RowSizing rowSizing() const { return ItemView::rowSizing(); }
    ///@}
    /// ScrollArea's setters, returning this type (setKeyboardScroll has no effect on item views).
    ///@{
    TableBody& setKeyboardScroll(KeyboardScroll mode) {
        ScrollArea::setKeyboardScroll(mode);
        return *this;
    }
    TableBody& setDirections(bool horizontal, bool vertical) {
        ScrollArea::setDirections(horizontal, vertical);
        return *this;
    }
    TableBody& setScrollbarGutter(ScrollbarGutter gutter) {
        ScrollArea::setScrollbarGutter(gutter);
        return *this;
    }
    ///@}
    /// Connects fn to selectionChanged.
    TableBody& onSelectionChanged(std::function<void()> fn) {
        selectionChanged.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to currentChanged.
    TableBody& onCurrentChanged(std::function<void(std::optional<ItemKey>)> fn) {
        currentChanged.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to activated.
    TableBody& onActivated(std::function<void(ItemKey)> fn) {
        activated.connect(std::move(fn));
        return *this;
    }
    /// ItemView's drag and drop setters and helpers, returning this type for fluent chains.
    ///@{
    TableBody& setDragEnabled(bool on) { ItemView::setDragEnabled(on); return *this; }
    TableBody& setDropEnabled(bool on) { ItemView::setDropEnabled(on); return *this; }
    TableBody& setDropOnItems(bool on) { ItemView::setDropOnItems(on); return *this; }
    TableBody& setDropFilter(std::function<DropAction(const DragEvent&, const DropPosition&)> filter) {
        ItemView::setDropFilter(std::move(filter));
        return *this;
    }
    ///@}
    /// Connects fn to dragStarting.
    TableBody& onDragStarting(std::function<void(const std::vector<ItemKey>&, DragData&, DragOptions&)> fn) {
        dragStarting.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to dropped.
    TableBody& onDropped(std::function<void(const DragEvent&, const DropPosition&, DropAction)> fn) {
        dropped.connect(std::move(fn));
        return *this;
    }

protected:
    /// Model rows in view order: the sort permutation (identity while unsorted).
    ItemKey keyAt(std::size_t index) const override;
    std::optional<std::size_t> indexOfKey(ItemKey key) const override;
    void bindItem(ViewItem& item, std::size_t index) override;
    bool keysShiftWithRows() const override { return !sorted_; }
    bool contiguousKeys() const override { return !sorted_; }
    std::optional<std::size_t> modelRowCount() const override;
    bool keyEnabled(ItemKey key) const override;  ///< ListModel::enabled
    /// Plain item bookkeeping while unsorted; while sorted the keys shift, and the rows sort again
    /// at the last change (more == false).
    void applyRowChange(const RowChange& c, bool more) override;
    /// The first visible column's text.
    std::string itemText(std::size_t index) override;
    void itemTextInto(std::size_t index, std::string& out) override;
    /// Editing in place: an edit names its column by the column's id in the table (TableView::ids_),
    /// and beginEdit and the signals by its display index.
    ///@{
    std::optional<std::size_t> editColumnId(std::size_t number) const override;
    std::optional<std::size_t> editColumnNumber(std::size_t column) const override;
    bool canEditItem(ItemKey key, std::size_t column) const override;
    std::optional<std::string> commitItemEdit(ItemKey key, std::size_t column, std::string text) override;
    std::string editText(ItemKey key, std::size_t column) const override;
    std::optional<std::string> modelEditText(ItemKey key, std::size_t column) const override;
    /// The column's title, else the row's text.
    std::string editorName(ItemKey key, std::size_t column, const std::string& text) override;
    Rect editorBox(std::size_t index, std::size_t column) const override;
    std::optional<std::pair<float, float>> editorSpan(std::size_t column) const override;
    std::optional<std::pair<ItemKey, std::size_t>> nextEditable(ItemKey key, std::size_t column,
                                                                bool backwards) const override;
    std::optional<std::size_t> editColumn(std::size_t index, std::optional<Vec2> point) const override;
    ///@}
    /// Accessibility: a Table (rowCount, columnCount = the visible columns) whose rows are Rows
    /// (named by the first visible column's text) holding one Cell part per visible column: named
    /// by the cell's model text, columnIndex its place among the visible columns, rowIndex the row,
    /// with SetText and Edit while enabled() when the cell can be edited in place. An open edit's
    /// field is under its cell.
    void describeAccessibility(AccessInfo& out) const override;
    std::size_t accessibilityCells() const override;
    void describeAccessibilityRow(std::size_t index, AccessInfo& out) const override;
    void describeAccessibilityCell(std::size_t index, std::size_t cell, AccessInfo& out) const override;
    Rect accessibilityCellRect(std::size_t index, std::size_t cell) const override;
    bool performAccessibilityCellAction(std::size_t index, std::size_t cell, AccessAction action,
                                        const AccessArgs& args) override;
    int accessibilityPartOfChild(const Widget& descendant) const override;
    /// @cond WB_INTERNAL
    std::optional<std::size_t> accessibilityCellColumn(std::size_t cell) const override;
    std::optional<std::size_t> accessibilityColumnCell(std::size_t column) const override { return shownAt(column); }
    /// @endcond
    Size contentExtent(Size viewport) const override;
    void placeContent(Rect contentBox) override;
    /// ItemView's (binding the rows), then the FitContent columns are measured (user code).
    void afterLayout() override;
    /// True with a row delegate or a column delegate: Tab walks the cell widgets row by row.
    bool itemsHoldWidgets() const override;
    /// While sorted and with no drop filter set, the default filter's own-row reorders (Between
    /// positions of this table's own items) are refused: the sort would put the rows back.
    /// OnItem positions, and every position a filter answers, are not refused.
    bool refusesDrop(const DragEvent& e, const DropPosition& position) const override;

private:
    friend class TableView;
    friend class TableHeader;
    /// The box of the `shown`-th visible column in `box`, the room of all columns, moved
    /// `shift` towards the start: the one place where the columns' places, which count from
    /// the starting side, become window places, for the header and the rows. Empty when there is
    /// no such column.
    Rect columnBox(std::size_t shown, Rect box, float shift) const;
    /// A touch swipe on the header pans the body to the horizontal offset x (a user scroll).
    void headerPan(float x);
    /// The row's widget for a column id (null when it has none).
    Widget* cellWidget(const ViewItem& item, std::uint64_t column) const;
    /// The place among the visible columns of the column with that id.
    std::optional<std::size_t> shownAt(std::size_t column) const;
    /// The visible columns' ids, in display order.
    std::vector<std::size_t> shownColumns() const;
    /// Ends the edit of a column that is no longer shown (checkEditColumn; user code).
    void endHiddenEdit();
    void setModel(std::shared_ptr<ListModel> model);
    /// Books a change of the rows: rows_, the fits and, while sorted, the keys (shiftKeys,
    /// moveKeys) and the permutation. False when it changes nothing. No user code.
    bool bookRowChange(const RowChange& c);
    void modelReset();
    /// Gives a permutation that is not one of rows_ rows (a sort that starts) the model's order.
    void completeOrder();
    /// inverse_ from order_.
    void invertOrder();
    /// Sorts the rows by the table's sort (reading the model or the comparator: user code, under
    /// a dispatch scope) and applies the permutation with itemsReordered. Does nothing more when
    /// a model change inside that user code sorted again already. While the view is behind its
    /// model it reads nothing and leaves the sort to the change to come (sortOwed_).
    void sortRows();
    /// Back to model order (itemsReordered); no user code.
    void unsortRows();
    /// The columns changed which cells a row has (shown, hidden, moved, replaced): every bound
    /// row binds again.
    void columnsRestructured();
    /// Removes every cell widget (the columns were replaced).
    void dropCellWidgets();
    void placeColumns(float viewportWidth) override;
    /// The delegate columns shown and their widths (a row delegate's: the row's width).
    void rowWidths(std::vector<std::pair<std::uint64_t, float>>& out) const override;

    TableView* table_;
    std::shared_ptr<ListModel> model_;
    ScopedConnection inserted_, removed_, moved_, changed_, reset_;
    /// The sort permutation: view index -> model row, and its inverse (both empty: identity).
    std::vector<std::size_t> order_, inverse_;
    bool sorted_ = false;
    bool sortOwed_ = false;  ///< the rows are to be sorted at the last change of a batch
    std::size_t rows_ = 0;         ///< the model's rows, as of its last signal
    std::uint64_t modelGen_ = 0;   ///< bumped by every change of the rows, sort and setModel
    float lastScrollX_ = 0;
    /// The delegate widgets of each row, by column id; kept while their column is hidden.
    struct CellWidget {
        std::uint64_t column = 0;
        Widget* widget = nullptr;
        ScopedConnection gone;
    };
    struct RowWidgets {
        std::vector<std::unique_ptr<CellWidget>> cells;
        ScopedConnection gone;
    };
    std::unordered_map<const ViewItem*, RowWidgets> cellWidgets_;
    /// What bindItem works with, kept from one row to the next.
    struct BoundColumn {
        std::uint64_t id;
        std::size_t modelColumn;
        Align align;
        float x, w;
        bool delegated;
    };
    struct BindCells {
        std::vector<BoundColumn> columns;
        std::vector<ViewItem::Cell> cells;
    };
    BindCells bindCells_;
};

/// A table: a sticky TableHeader above a virtualized TableBody (siblings, placed with
/// arrangeCached), showing a ListModel's rows with one cell per visible column. typeName
/// "TableView", Role::Generic. The view keeps its model alive.
///
/// Columns (TableColumn) are in display order. The visible ones are laid side by side from the side
/// where the layout starts (the right one in a right-to-left layout, where TableColumn::align turns
/// too; indices, widths, saved layouts and the sort do not), each at the width its ColumnSizing
/// gives (never below its min width): FitContent columns first, then Fixed ones, then the room left
/// in the body's content viewport (ScrollArea::contentViewportSize: the viewport less a scrollbar
/// gutter's room, setScrollbarGutter) is shared among the Stretch columns by weight, each at least
/// its min width, in the header and the rows alike. With no visible Stretch column and
/// setStretchLastColumn(true) (the default) the last visible column widens to fill that viewport
/// when the columns are narrower (a Stretch column whose floor is its own width). The content is at
/// least the viewport's width, and wider columns scroll horizontally with the header in step.
///
/// FitContent columns are measured after the rows are bound (the layout's after-layout step,
/// reading the model: user code), with the last measured width shown until then (`width` before
/// the first): again in full after a model reset, a data change (rowsChanged), a theme change
/// (themeChanged), a scale preset, user scale, dpi, font or system text scale change (the
/// window's layoutEpoch()), when the column is shown again, and after rows are inserted or
/// removed for a column with fitRows; a refit may shrink the column. With fitRows 0 the rows
/// that come on screen later widen it and never narrow it. A changed fit is laid out by the
/// next layout pass, header and cells together. A cell shows the model's text and icon of its
/// column's modelColumn for the row, or the column delegate's widget.
///
/// Sorting: a click on a sortable column's section (while setSortingEnabled(true), the default)
/// sorts by it: a new column starts Ascending, then it alternates Descending and Ascending;
/// setSort sorts programmatically (any column), and SortOrder::Unsorted restores model order.
/// Without a comparator the column's model texts are read once per row and ordered with
/// naturalLess; a column's `less` orders model rows instead (no text read; it must not change
/// the model or the view). Ties keep model order (a stable sort). Keys stay model rows, so the
/// selection, the current row and a pending scrollToIndex follow their data; a sort emits
/// neither selectionChanged nor currentChanged and keeps the scroll offset. While sorted, every
/// model change sorts again in full (O(n log n)): inserted rows land in sorted position, and a
/// reset keeps the sort column (the new rows are sorted). The sort follows its column through
/// moves and hides. setColumns keeps it when the new columns have one with the sorted column's id
/// (TableColumn::id), and otherwise drops it (model order; sortChanged(the old index, Unsorted)).
/// Sorting runs in handlers and setSort, never in layout. While the view is behind its model
/// (ItemView: a handler of the model's signal that runs before the table's), setSort takes the
/// sort and the rows are sorted once the table has heard the change.
///
/// Editing cells in place (setEditable, off by default): ItemView's class comment says how an edit
/// starts and ends. The model's canEdit and commitEdit get the cell's model row and the column's
/// modelColumn; beginEdit and the signals here name the column by its display index.
///
/// Signals, emitted from handlers and setters (never from layout): columnResized(column) when a
/// column's width or sizing changed by setColumnWidth, setColumnSizing, fitColumn, or a header
/// resize (once, at its release); columnMoved(from, to) by moveColumn or a header section drag
/// (at its release); sortChanged(column, order) by setSort, setColumns or a header click, after
/// the rows were sorted, with the sorted column's display index as it is then (Unsorted: the
/// column that was sorted). restoreLayoutState emits all three, once everything is restored.
/// The selection API is the body's (body() gives the rest of ItemView).
class TableView : public Widget {
public:
    TableView();

    /// Shows `model` (null clears), reading its rowCount() once; its signals keep the view in
    /// step from then on.
    TableView& setModel(std::shared_ptr<ListModel> model);
    ListModel* model() const;

    /// Replaces the columns (their delegate widgets go). A modelColumn left npos becomes the
    /// column's index. When the sorted column has an id and the new columns have one with that
    /// id, the table stays sorted by it: the rows are sorted again with the new column's
    /// comparator or texts (user code) and no sortChanged is emitted, though the sorted column's
    /// index may have changed (sortColumn()). Otherwise a sort is dropped. Throws
    /// std::invalid_argument, changing nothing, when two columns have the same id (empty ids
    /// aside).
    TableView& setColumns(std::vector<TableColumn> columns);
    /// Appends a column (modelColumn npos: its index). Throws std::invalid_argument, changing
    /// nothing, when a column already has its id (an empty id aside).
    TableView& addColumn(TableColumn column);
    std::size_t columnCount() const { return columns_.size(); }
    /// Throws std::out_of_range past columnCount().
    const TableColumn& column(std::size_t index) const { return columns_.at(index); }
    /// The display index of the column with that TableColumn::id; none when there is no such
    /// column, or for an empty id.
    std::optional<std::size_t> columnIndex(std::string_view id) const;
    /// The columns' order, widths, sizing and visibility and the sort, to store and give to
    /// restoreLayoutState later. Columns without an id are left out.
    TableLayoutState layoutState() const;
    /// Applies a stored layout, which may come from another version of the app; never throws for
    /// what it holds:
    /// - The columns it names come first, in its order, then the table's others (new ones, and
    ///   those without an id) in the order they had. Ids the table doesn't have are ignored, and
    ///   the first entry of a repeated id counts.
    /// - Each named column gets its width (raised to its min width; one that is not finite is
    ///   ignored), its sizing (TableColumnState::sizing) and its visibility. When that would
    ///   leave no column visible, no column's visibility changes.
    /// - The table is sorted by sortColumn in sortOrder; a column it doesn't have or that is not
    ///   sortable, or Unsorted, leaves it unsorted.
    ///
    /// The signals follow for what changed only, after everything was applied: columnMoved(from,
    /// to) once per step, columnResized once per column whose width or sizing changed, then
    /// sortChanged. The table already has its final order when the first columnMoved arrives;
    /// making the same moves in turn on a copy of the old order gives the new one. A handler
    /// that changes the order itself, or adds a column, ends the steps.
    TableView& restoreLayoutState(const TableLayoutState& state);
    /// Sets the column's width (clamped to its min width) and makes it Fixed, so the width is
    /// shown, as a header drag or fitColumn does. Emits columnResized when the width or the
    /// sizing changed. Out of range: ignored.
    TableView& setColumnWidth(std::size_t index, float width);
    /// Sets one column's sizing (TableColumn::sizing), keeping its id, place, width and the
    /// other columns, so an app can put a column a user dragged (now Fixed) back to FitContent
    /// or Stretch without setColumns. A FitContent column is measured afresh. Emits
    /// columnResized when the sizing changed. Out of range: ignored.
    TableView& setColumnSizing(std::size_t index, ColumnSizing sizing);
    /// Shows or hides a column (TableColumn::visible); out of range: ignored.
    TableView& setColumnVisible(std::size_t index, bool visible);
    /// Moves column `from` to display index `to` (clamped to the last); out of range: ignored.
    TableView& moveColumn(std::size_t from, std::size_t to);
    /// Sets the column's width to fit its title and the column's cells in the rows materialised
    /// now (the model's text and icon for the row, or the row's widget's measure), plus the
    /// section padding, and makes it Fixed at that width (it fits once). Reads the model (user
    /// code) for those rows. Emits columnResized when the width or the sizing changed. Ignored
    /// while the view is behind its model (ItemView).
    TableView& fitColumn(std::size_t index);
    /// Column `column`'s width as laid out (display index): its sizing's width, a Stretch
    /// column's share, the stretched last column's width. 0 for a hidden or missing column.
    float displayedColumnWidth(std::size_t column) const;
    /// Whether the last visible column widens to fill the viewport (never narrower than its own
    /// width; default true): shorthand for a Stretch last column, used while no visible column
    /// is Stretch.
    ///@{
    TableView& setStretchLastColumn(bool on);
    bool stretchLastColumn() const { return stretch_; }
    ///@}
    /// The body's ItemView::setVisibleRows: the table's natural height is then the header's plus
    /// that many rows (0, the default: every row).
    ///@{
    TableView& setVisibleRows(float rows);
    float visibleRows() const;
    ///@}
    /// The body's ScrollArea::setScrollbarGutter: the room kept for the body's scrollbars. The
    /// columns are laid out in the body's content viewport, so the header lines up with the rows.
    ///@{
    TableView& setScrollbarGutter(ScrollbarGutter gutter);
    ScrollbarGutter scrollbarGutter() const;
    ///@}

    /// Sorts by column `column` (a display index) in `order`; Unsorted restores model order.
    /// Out of range, or no change: ignored. Emits sortChanged(column, order) after sorting (the
    /// column's index then); when user code run by the sort (the model's text, the comparator)
    /// changed the sort itself, that change is the one announced and this call emits nothing.
    /// Unsorted (any column, even out of range) drops a sort and emits sortChanged(the column
    /// that was sorted, Unsorted); nothing when there was no sort.
    TableView& setSort(std::size_t column, SortOrder order);
    /// The sorted column's display index (none while unsorted).
    std::optional<std::size_t> sortColumn() const;
    SortOrder sortOrder() const { return sortOrder_; }
    /// Whether header clicks sort (setSort works either way). Default true.
    TableView& setSortingEnabled(bool on);
    bool sortingEnabled() const { return sortingEnabled_; }

    TableHeader& header() { return *header_; }
    const TableHeader& header() const { return *header_; }
    TableBody& body() { return *body_; }
    const TableBody& body() const { return *body_; }

    /// The body's selection API, returning this type for fluent chains.
    ///@{
    TableView& setSelectionMode(SelectionMode mode) { body_->setSelectionMode(mode); return *this; }
    TableView& setSelection(ItemSelection s) { body_->setSelection(std::move(s)); return *this; }
    TableView& clearSelection() { body_->clearSelection(); return *this; }
    ///@}
    /// A view index (a sorted table's row order).
    TableView& scrollToIndex(std::size_t index, RevealAlign align = RevealAlign::Nearest) {
        body_->scrollToIndex(index, align);
        return *this;
    }
    const ItemSelection& selection() const { return body_->selection(); }
    std::optional<ItemKey> current() const { return body_->current(); }
    TableView& onSelectionChanged(std::function<void()> fn) {
        body_->selectionChanged.connect(std::move(fn));
        return *this;
    }
    TableView& onCurrentChanged(std::function<void(std::optional<ItemKey>)> fn) {
        body_->currentChanged.connect(std::move(fn));
        return *this;
    }
    TableView& onActivated(std::function<void(ItemKey)> fn) {
        body_->activated.connect(std::move(fn));
        return *this;
    }
    /// The body's drag and drop setters and helpers (ItemView), returning this type. The body
    /// is the drag's source and the drop's target: DraggedItems::view and DragEvent::source are
    /// &body(), never the TableView (compare a filter's source with &table.body()).
    ///@{
    TableView& setDragEnabled(bool on) { body_->setDragEnabled(on); return *this; }
    TableView& setDropEnabled(bool on) { body_->setDropEnabled(on); return *this; }
    TableView& setDropOnItems(bool on) { body_->setDropOnItems(on); return *this; }
    TableView& setDropFilter(std::function<DropAction(const DragEvent&, const DropPosition&)> filter) {
        body_->setDropFilter(std::move(filter));
        return *this;
    }
    TableView& onDragStarting(std::function<void(const std::vector<ItemKey>&, DragData&, DragOptions&)> fn) {
        body_->dragStarting.connect(std::move(fn));
        return *this;
    }
    TableView& onDropped(std::function<void(const DragEvent&, const DropPosition&, DropAction)> fn) {
        body_->dropped.connect(std::move(fn));
        return *this;
    }
    ///@}

    /// Gives each row a height of its own, in layout units, by its key (the
    /// model row, sorted or not).
    /// An empty function: uniform rows again (rowHeight()). The function is asked once per row,
    /// from afterLayout, and again for rows that changed; ItemView's class comment has the rules,
    /// under "Rows of different heights".
    TableView& setRowHeights(std::function<float(ItemKey)> height) {
        body_->setRowHeights(std::move(height));
        return *this;
    }
    /// Asks the setRowHeights function for every row again, after something but the rows' data
    /// changed their heights (a font size, a density setting).
    TableView& refreshRowHeights() {
        body_->refreshRowHeights();
        return *this;
    }
    /// Measured makes each row as high as its delegate's content needs at the view's width. A table
    /// row takes its tallest delegate cell, each at its column's width; its text cells do not count.
    /// A row without such content has rowHeight(). ItemView's class comment has the rules, under
    /// "Measured rows". It and setRowHeights exclude each other: the last one set wins. Uniform (the
    /// default) ends Measured, not setRowHeights.
    ///@{
    TableView& setRowSizing(RowSizing sizing) {
        body_->setRowSizing(sizing);
        return *this;
    }
    RowSizing rowSizing() const { return body_->rowSizing(); }
    ///@}

    /// Editing cells in place (see above): whether the user and beginEdit may edit cells (default
    /// false); turning it off cancels an open edit.
    ///@{
    TableView& setEditable(bool on) { body_->setEditable(on); return *this; }
    bool editable() const { return body_->editable(); }
    ///@}
    /// Whether a double click on an editable cell edits it instead of activating its row (default
    /// false). It needs setEditable(true) too.
    ///@{
    TableView& setEditOnDoubleClick(bool on) { body_->setEditOnDoubleClick(on); return *this; }
    bool editOnDoubleClick() const { return body_->editOnDoubleClick(); }
    ///@}
    /// Opens the editor on the cell of model row `key` in column `column` (a display index) and
    /// scrolls the cell into view, both ways. An edit already open is committed first. False when
    /// no edit was started: ItemView::beginEdit's reasons, a column that is hidden or missing, or
    /// one with a delegate.
    bool beginEdit(ItemKey key, std::size_t column) { return body_->beginEdit(key, column); }
    /// ItemView::commitEditor: ends the open edit as Enter does.
    bool commitEditor() { return body_->commitEditor(); }
    /// ItemView::cancelEditor: ends the open edit as Escape does.
    void cancelEditor() { body_->cancelEditor(); }
    /// Whether an edit is open.
    bool editing() const { return body_->editing(); }

    /// ItemView::editStarted, with the cell's model row and its column's display index.
    Signal<ItemKey, std::size_t, TextField&> editStarted;
    /// ItemView::editEnded, with the cell's model row and its column's display index as it is now
    /// (the last one it had when the column is gone).
    Signal<ItemKey, std::size_t, bool> editEnded;

    Signal<std::size_t> columnResized;
    Signal<std::size_t, std::size_t> columnMoved;
    Signal<std::size_t, SortOrder> sortChanged;
    /// Connects fn to sortChanged.
    TableView& onSortChanged(std::function<void(std::size_t, SortOrder)> fn) {
        sortChanged.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to columnResized.
    TableView& onColumnResized(std::function<void(std::size_t)> fn) {
        columnResized.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to columnMoved.
    TableView& onColumnMoved(std::function<void(std::size_t, std::size_t)> fn) {
        columnMoved.connect(std::move(fn));
        return *this;
    }
    /// Widget::setTooltip, returning this type for fluent chains.
    TableView& setTooltip(std::string text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    TableView& setTooltip(RichText text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    TableView& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }

    std::string_view typeName() const override { return "TableView"; }
    Size measure(Size available) override;
    void arrange(Rect r) override;

protected:
    /// The FitContent columns are measured again.
    void themeChanged() override;

private:
    friend class TableHeader;
    friend class TableBody;
    friend class FileDialog;  // its columns' titles follow the language (setOwnTitle)
    /// Sets the title of the column with that id in ids_, as long as no setColumns replaced it: the
    /// app's titles come through setColumns and addColumn, which give new ids. Emits nothing.
    void setOwnTitle(std::uint64_t id, const std::string& title);
    /// Lays the visible columns out for a viewport width (no user code).
    void layoutColumns(float viewportW);
    /// Sets a column's width without a signal; returns whether it changed.
    bool storeWidth(std::size_t index, float width);
    /// Moves a column and what is kept per column; nothing else (both in range).
    void rotateColumns(std::size_t from, std::size_t to);
    /// After a width change: lay out again, place the rows' cells.
    void widthsChanged();
    /// After a change of the visible set or order.
    void structureChanged();
    /// The sum of the visible columns' widths before any stretch (a Stretch column at its min
    /// width, a FitContent column at its measured width).
    float naturalWidth() const;
    /// Column `index`'s width before any stretch, as naturalWidth counts it.
    float baseWidth(std::size_t index) const;
    /// The materialised rows (visible, in range) and their keys, in child order, in the storage of
    /// `into`.
    std::vector<std::pair<const ViewItem*, ItemKey>> materialisedRows(
        std::vector<std::pair<const ViewItem*, ItemKey>> into = {}) const;
    /// A column's snapshot for measuring its cells (user code may change the columns meanwhile).
    struct CellSource {
        std::uint64_t id = 0;
        std::size_t modelColumn = 0;
        bool delegated = false;
    };
    CellSource cellSource(std::size_t index) const;
    /// A column's title width in the section font (no padding; no user code).
    float titleWidth(std::size_t index) const;
    /// The section padding a fitted column adds (left plus right).
    float fitPadding() const;
    /// One cell's content width: the row's widget for a delegated column (none without a row),
    /// else the model's text (measured in `font`'s style) and icon for model row `key`. User
    /// code (the model, a widget's measure).
    float cellWidth(const CellSource& src, const ViewItem* row, const ViewItem& font, ItemKey key) const;
    /// Marks every FitContent column for a full refit and asks the body for an after-layout step.
    void dropFits();
    /// The model's rows shifted (inserted, removed, moved): fitRows columns refit, the others measure the
    /// rows on screen again (growing only).
    void rowsShifted();
    /// Whether a visible FitContent column waits for a full refit.
    bool fitsPending() const;
    /// Measures the visible FitContent columns that need it (after the body bound its rows; user
    /// code) and lays out again when a width changed.
    void refitColumns();
    /// Emits columnResized under a dispatch scope.
    void emitResized(std::size_t index);
    /// The index of the column with that id (npos when it went).
    std::size_t indexOfId(std::uint64_t id) const;
    /// Fills a new column's defaults (modelColumn, clamped widths) for display index `index`.
    void normalize(TableColumn& c, std::size_t index) const;
    /// A header click on a section: sorts by it when it is sortable and sorting is enabled.
    void clickSort(std::size_t index);
    /// Back to model order; emits sortChanged(the column that was sorted, Unsorted).
    void dropSort();

    std::vector<TableColumn> columns_;
    std::vector<std::uint64_t> ids_;  ///< a column's identity within the view (TableColumn::id is the app's)
    /// The columns' delegates, parallel to columns_: held while one runs, since it may change the
    /// columns, without a copy of its functions for each row.
    std::vector<std::shared_ptr<const ItemDelegate>> delegates_;
    std::uint64_t nextId_ = 1;
    bool stretch_ = true;
    bool sortingEnabled_ = true;
    std::uint64_t sortId_ = 0;  ///< the sorted column's id (0: none)
    SortOrder sortOrder_ = SortOrder::Unsorted;
    float viewportW_ = 0;
    /// A FitContent column's measured width, parallel to columns_ (kept for every column).
    struct Fit {
        float width = -1;    ///< with the padding; below 0: never measured (`width` is shown)
        bool dirty = true;   ///< waits for a full refit
        std::vector<ItemKey> measured;  ///< fitRows 0: the rows measured since, sorted
    };
    std::vector<Fit> fits_;
    std::uint64_t fitEpoch_ = 0;  ///< the window's layoutEpoch() the fits were taken in
    /// The visible columns (indices into columns_), their laid-out x from the starting side
    /// (TableBody::columnBox reflects them) and their widths.
    std::vector<std::size_t> visible_;
    std::vector<float> xs_, ws_;
    /// What layoutColumns and refitColumns work with, kept from one layout to the next.
    struct Share {
        std::size_t v;  ///< into ws_
        float weight, floor;
        bool pinned = false;
    };
    std::vector<Share> shares_;
    std::vector<std::pair<const ViewItem*, ItemKey>> fitRowsKept_;
    TableHeader* header_;
    TableBody* body_;
};

/// @}

}  // namespace wb
