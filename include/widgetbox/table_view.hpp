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

class TableView;

// A table column's sort order.
enum class SortOrder { Unsorted, Ascending, Descending };

// One column of a TableView, in display order. Widths are layout units; a width below minWidth
// (or not finite) counts as minWidth, and minWidth below 0 (or not finite) as 0. modelColumn is
// the ListModel column the cells read (npos: the column's index when it is first added). `less`
// orders two model rows for sorting (empty: the cells' texts). A `delegate` makes each row's
// cell a widget: its `create` adds the widget to the row (item.add<T>(...)) and returns it, its
// `bind` reads item.index() and item.key() and fills it (user code, run as ItemDelegate's).
struct TableColumn {
    std::string title;
    float width = 120, minWidth = 32;
    bool resizable = true, sortable = true, visible = true;
    Align align = Align::Start;
    std::size_t modelColumn = static_cast<std::size_t>(-1);
    std::function<bool(std::size_t, std::size_t)> less;
    ItemDelegate delegate;
};

// The sticky header of a TableView: one section per visible column, drawn by the header itself
// (no widget per column) and offset by the body's horizontal scroll. Only a TableView creates
// it. typeName "TableHeader", Role::TableHeader, parts "section" and "sortArrow".
//
// Looks: the header's own style fills its bounds and draws a bottom line (border, borderWidth
// thick). Each section is styled theme().resolve("TableHeader", tag(), state, "section"), where
// state is the header's Disabled bit plus Hovered (the pointer over that section), Pressed (the
// section pressed) and Checked (the sorted column); it fills the section, draws a right
// separator (border, borderWidth wide) and the title, elided and aligned like the column, inside
// its padding, in the section style's font (which also sets the header's height and the
// title's width for fitColumn). The resolved section styles are cached per theme generation.
//
// Input (mouse, pen and touch, button 0): a press within kEdgeZone (kTouchEdgeZone for touch)
// of a resizable section's right edge captures the pointer and resizes that column by the
// pointer's travel from its displayed width, clamped at its min width, while it moves (a
// stretched last column: widening sets its width and the edge follows; narrowing stores the
// smaller width while the edge stays at the viewport); columnResized follows the release (or
// the Cancel) when the stored width changed, or afterLayout() when the capture was dropped.
// Each side of an edge's zone reaches at most a third into its section. A
// double click on an edge fits the column (TableView::fitColumn). A press elsewhere on a section
// presses it until the release. The cursor is ResizeH over an edge and while resizing, Arrow
// elsewhere.
class TableHeader : public Widget {
public:
    static constexpr float kEdgeZone = 4, kTouchEdgeZone = 12;

    class Passkey {
        Passkey() = default;
        friend class TableView;
    };
    TableHeader(Passkey, TableView& table);

    // Column `displayIndex`'s section (an index into the columns, which are in display order)
    // in window units, after the body's horizontal scroll, as of the last layout. Empty for a
    // hidden or missing column.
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

private:
    friend class TableView;
    // A section's style for a state (cached per theme and generation).
    const Style& sectionStyle(std::uint8_t state) const;
    // The column whose resize edge holds p for that pointer type, or npos.
    std::size_t edgeAt(Vec2 p, PointerType type) const;
    // The column whose section holds p, or npos.
    std::size_t sectionAt(Vec2 p) const;
    void setHover(std::size_t section, std::size_t edge);
    // Ends a resize; emits columnResized when the width changed (user code).
    void endResize();

    TableView* table_;
    struct Resize {
        std::uint64_t column = 0;  // the column's id (TableView::ids_)
        PointerType type = PointerType::Mouse;
        std::uint64_t id = 0;
        float start = 0;    // the pointer's x at the press
        float width0 = 0;   // the column's displayed width then (the drag starts from it)
        float stored0 = 0;  // its stored width then (columnResized when it changed)
    };
    std::optional<Resize> resize_;
    struct Press {
        std::uint64_t column = 0;  // the column's id
        PointerType type = PointerType::Mouse;
        std::uint64_t id = 0;
    };
    std::optional<Press> press_;
    std::optional<std::uint64_t> emitPending_;  // columnResized in afterLayout (a dropped capture), by id
    std::size_t hoverSection_ = npos, hoverEdge_ = npos;
    struct SectionCache {
        const Theme* theme = nullptr;
        std::uint64_t generation = 0;
        std::string tag;
        std::array<std::optional<Style>, 32> styles;
    };
    mutable SectionCache cache_;
};

// The rows of a TableView: an ItemView scrolling both ways, with one ViewItem::Cell per visible
// column on every row. Only a TableView creates it. typeName "TableBody", Role::TableView, rows
// "TableRow". Keys are model rows. Its content is as wide as the visible columns (at least the
// viewport) and count() rows tall; a horizontal scroll repaints the header in step.
class TableBody : public ItemView {
public:
    class Passkey {
        Passkey() = default;
        friend class TableView;
    };
    TableBody(Passkey, TableView& table);

    ListModel* model() const { return model_.get(); }

    std::string_view typeName() const override { return "TableBody"; }
    Role role() const override { return Role::TableView; }

    // Widget::setTooltip, returning this type for fluent chains.
    TableBody& setTooltip(std::string text) { Widget::setTooltip(std::move(text)); return *this; }
    // Connects fn to scrolled.
    TableBody& onScrolled(std::function<void(Vec2)> fn) {
        scrolled.connect(std::move(fn));
        return *this;
    }
    // ItemView's setters and helpers, returning this type for fluent chains. A row delegate
    // (setDelegate with a create) takes precedence over the cells: its content is drawn and
    // placed instead, and the columns' delegates make no widgets while it is set.
    TableBody& setSelectionMode(SelectionMode mode) { ItemView::setSelectionMode(mode); return *this; }
    TableBody& setSelection(ItemSelection s) { ItemView::setSelection(std::move(s)); return *this; }
    TableBody& clearSelection() { ItemView::clearSelection(); return *this; }
    TableBody& setRowHeight(float h) { ItemView::setRowHeight(h); return *this; }
    TableBody& setDelegate(ItemDelegate d) { ItemView::setDelegate(std::move(d)); return *this; }
    TableBody& scrollToIndex(std::size_t index) { ItemView::scrollToIndex(index); return *this; }
    // ScrollArea's setters, returning this type (setKeyboardScroll has no effect on item views).
    TableBody& setKeyboardScroll(KeyboardScroll mode) {
        ScrollArea::setKeyboardScroll(mode);
        return *this;
    }
    TableBody& setDirections(bool horizontal, bool vertical) {
        ScrollArea::setDirections(horizontal, vertical);
        return *this;
    }
    // Connects fn to selectionChanged.
    TableBody& onSelectionChanged(std::function<void()> fn) {
        selectionChanged.connect(std::move(fn));
        return *this;
    }
    // Connects fn to currentChanged.
    TableBody& onCurrentChanged(std::function<void(std::optional<ItemKey>)> fn) {
        currentChanged.connect(std::move(fn));
        return *this;
    }
    // Connects fn to activated.
    TableBody& onActivated(std::function<void(ItemKey)> fn) {
        activated.connect(std::move(fn));
        return *this;
    }

protected:
    // Model rows in view order: the sort permutation (identity while unsorted).
    ItemKey keyAt(std::size_t index) const override;
    std::optional<std::size_t> indexOfKey(ItemKey key) const override;
    void bindItem(ViewItem& item, std::size_t index) override;
    bool keysShiftWithRows() const override { return order_.empty(); }
    bool contiguousKeys() const override { return order_.empty(); }
    // The first visible column's text.
    std::string itemText(std::size_t index) override;
    Size contentExtent(Size viewport) const override;
    void placeContent(Rect contentBox) override;
    // True with a row delegate or a column delegate: Tab walks the cell widgets row by row.
    bool itemsHoldWidgets() const override;

private:
    friend class TableView;
    // The row's widget for a column id (null when it has none).
    Widget* cellWidget(const ViewItem& item, std::uint64_t column) const;
    void setModel(std::shared_ptr<ListModel> model);
    // The columns changed which cells a row has (shown, hidden, moved, replaced): every bound
    // row binds again.
    void columnsRestructured();
    // Removes every cell widget (the columns were replaced).
    void dropCellWidgets();

    TableView* table_;
    std::shared_ptr<ListModel> model_;
    ScopedConnection inserted_, removed_, changed_, reset_;
    // The sort permutation: view index -> model row, and its inverse (both empty: identity).
    std::vector<std::size_t> order_, inverse_;
    float lastScrollX_ = 0;
    // The delegate widgets of each row, by column id; kept while their column is hidden.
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
};

// A table: a sticky TableHeader above a virtualized TableBody (siblings, placed with
// arrangeCached), showing a ListModel's rows with one cell per visible column. typeName
// "TableView", Role::Generic. The view keeps its model alive.
//
// Columns (TableColumn) are in display order. The visible ones are laid side by side from the
// content's left edge, each at its width (never below its min width). With
// setStretchLastColumn(true) (the default) the last visible column widens to fill the viewport
// when the columns are narrower; the content is then at least the viewport, and wider columns
// scroll horizontally with the header in step. A cell shows the model's text and icon of its
// column's modelColumn for the row, or the column delegate's widget.
//
// Signals, emitted from handlers and setters (never from layout): columnResized(column) when a
// column's width changed by setColumnWidth, fitColumn, or a header resize (once, at its
// release); columnMoved(from, to) by moveColumn. The selection API is the body's (body() gives
// the rest of ItemView).
class TableView : public Widget {
public:
    TableView();

    // Shows `model` (null clears), reading its rowCount() once; its signals keep the view in
    // step from then on.
    TableView& setModel(std::shared_ptr<ListModel> model);
    ListModel* model() const;

    // Replaces the columns (their delegate widgets go). A modelColumn left npos becomes the
    // column's index.
    TableView& setColumns(std::vector<TableColumn> columns);
    // Appends a column (modelColumn npos: its index).
    TableView& addColumn(TableColumn column);
    std::size_t columnCount() const { return columns_.size(); }
    // Throws std::out_of_range past columnCount().
    const TableColumn& column(std::size_t index) const { return columns_.at(index); }
    // Clamped to the column's min width. Out of range: ignored.
    TableView& setColumnWidth(std::size_t index, float width);
    TableView& setColumnVisible(std::size_t index, bool visible);
    // Moves column `from` to display index `to` (clamped to the last); out of range: ignored.
    TableView& moveColumn(std::size_t from, std::size_t to);
    // Sets the column's width to fit its title and the column's cells in the rows materialised
    // now (the model's text and icon for the row, or the row's widget's measure), plus the
    // section padding. Reads the model (user code) for those rows.
    TableView& fitColumn(std::size_t index);
    TableView& setStretchLastColumn(bool on);
    bool stretchLastColumn() const { return stretch_; }

    TableHeader& header() { return *header_; }
    const TableHeader& header() const { return *header_; }
    TableBody& body() { return *body_; }
    const TableBody& body() const { return *body_; }

    // The body's selection API, returning this type for fluent chains.
    TableView& setSelectionMode(SelectionMode mode) { body_->setSelectionMode(mode); return *this; }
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

    Signal<std::size_t> columnResized;
    Signal<std::size_t, std::size_t> columnMoved;
    // Connects fn to columnResized.
    TableView& onColumnResized(std::function<void(std::size_t)> fn) {
        columnResized.connect(std::move(fn));
        return *this;
    }
    // Connects fn to columnMoved.
    TableView& onColumnMoved(std::function<void(std::size_t, std::size_t)> fn) {
        columnMoved.connect(std::move(fn));
        return *this;
    }
    // Widget::setTooltip, returning this type for fluent chains.
    TableView& setTooltip(std::string text) { Widget::setTooltip(std::move(text)); return *this; }

    std::string_view typeName() const override { return "TableView"; }
    Size measure(Size available) override;
    void arrange(Rect r) override;

private:
    friend class TableHeader;
    friend class TableBody;
    // Lays the visible columns out for a viewport width (no user code).
    void layoutColumns(float viewportW);
    // Sets a column's width without a signal; returns whether it changed.
    bool storeWidth(std::size_t index, float width);
    // After a width change: lay out again, place the rows' cells.
    void widthsChanged();
    // After a change of the visible set or order.
    void structureChanged();
    // The sum of the visible columns' widths (no stretch).
    float naturalWidth() const;
    // Emits columnResized under a dispatch scope.
    void emitResized(std::size_t index);
    // The index of the column with that id (npos when it went).
    std::size_t indexOfId(std::uint64_t id) const;
    // Fills a new column's defaults (modelColumn, clamped widths) for display index `index`.
    void normalize(TableColumn& c, std::size_t index) const;

    std::vector<TableColumn> columns_;
    std::vector<std::uint64_t> ids_;  // a column's identity, for its delegate widgets
    std::uint64_t nextId_ = 1;
    bool stretch_ = true;
    float viewportW_ = 0;
    // The visible columns (indices into columns_) and their laid-out x and widths.
    std::vector<std::size_t> visible_;
    std::vector<float> xs_, ws_;
    TableHeader* header_;
    TableBody* body_;
};

}  // namespace wb
