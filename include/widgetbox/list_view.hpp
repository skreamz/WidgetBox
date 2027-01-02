#pragma once

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "widgetbox/item_model.hpp"
#include "widgetbox/item_view.hpp"
#include "widgetbox/signal.hpp"

namespace wb {

/// @addtogroup editor
/// @{

/// A virtualized list of a ListModel's column 0 (text and icon), one row per model row. Keys
/// are the row indices (they shift on insert, remove and move). typeName "ListView", Role::ListView,
/// rows "ListRow". The view keeps its model alive; a model may be shared by several views.
class ListView : public ItemView {
public:
    ListView();

    /// Shows `model` (null clears), reading its rowCount() once; its signals keep the view in
    /// step from then on.
    ListView& setModel(std::shared_ptr<ListModel> model);
    ListModel* model() const { return model_.get(); }

    std::string_view typeName() const override { return "ListView"; }
    Role role() const override { return Role::ListView; }

    /// Widget::setTooltip, returning this type for fluent chains.
    ListView& setTooltip(std::string text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    ListView& setTooltip(RichText text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    ListView& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }
    /// Connects fn to scrolled.
    ListView& onScrolled(std::function<void(Vec2)> fn) {
        scrolled.connect(std::move(fn));
        return *this;
    }
    /// ItemView's setters and helpers, returning this type for fluent chains.
    ///@{
    ListView& setSelectionMode(SelectionMode mode) { ItemView::setSelectionMode(mode); return *this; }
    ListView& setSelection(ItemSelection s) { ItemView::setSelection(std::move(s)); return *this; }
    ListView& clearSelection() { ItemView::clearSelection(); return *this; }
    ListView& setRowHeight(float h) { ItemView::setRowHeight(h); return *this; }
    ListView& setDelegate(ItemDelegate d) { ItemView::setDelegate(std::move(d)); return *this; }
    ListView& setVisibleRows(float rows) { ItemView::setVisibleRows(rows); return *this; }
    ListView& setEditable(bool on) { ItemView::setEditable(on); return *this; }
    ListView& setEditOnDoubleClick(bool on) { ItemView::setEditOnDoubleClick(on); return *this; }
    ListView& scrollToIndex(std::size_t index, RevealAlign align = RevealAlign::Nearest) {
        ItemView::scrollToIndex(index, align);
        return *this;
    }
    ///@}
    /// Gives each row a height of its own, in layout units, by its key (the row index).
    /// An empty function: uniform rows again (rowHeight()). The function is asked once per row,
    /// from afterLayout, and again for rows that changed; ItemView's class comment has the rules,
    /// under "Rows of different heights".
    ListView& setRowHeights(std::function<float(ItemKey)> height) {
        ItemView::setRowHeights(std::move(height));
        return *this;
    }
    /// Asks the setRowHeights function for every row again, after something but the rows' data
    /// changed their heights (a font size, a density setting).
    ListView& refreshRowHeights() {
        ItemView::refreshRowHeights();
        return *this;
    }
    /// Measured makes each row as high as its delegate's content needs at the view's width.
    /// A row without such content has rowHeight(). ItemView's class comment has the rules, under
    /// "Measured rows". It and setRowHeights exclude each other: the last one set wins. Uniform (the
    /// default) ends Measured, not setRowHeights.
    ///@{
    ListView& setRowSizing(RowSizing sizing) {
        ItemView::setRowSizing(sizing);
        return *this;
    }
    RowSizing rowSizing() const { return ItemView::rowSizing(); }
    ///@}
    /// ScrollArea's setters, returning this type (setKeyboardScroll has no effect on item views).
    ///@{
    ListView& setKeyboardScroll(KeyboardScroll mode) {
        ScrollArea::setKeyboardScroll(mode);
        return *this;
    }
    ListView& setDirections(bool horizontal, bool vertical) {
        ScrollArea::setDirections(horizontal, vertical);
        return *this;
    }
    ListView& setScrollbarGutter(ScrollbarGutter gutter) {
        ScrollArea::setScrollbarGutter(gutter);
        return *this;
    }
    ///@}
    /// Connects fn to selectionChanged.
    ListView& onSelectionChanged(std::function<void()> fn) {
        selectionChanged.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to currentChanged.
    ListView& onCurrentChanged(std::function<void(std::optional<ItemKey>)> fn) {
        currentChanged.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to activated.
    ListView& onActivated(std::function<void(ItemKey)> fn) {
        activated.connect(std::move(fn));
        return *this;
    }
    /// ItemView's drag and drop setters and helpers, returning this type for fluent chains.
    ///@{
    ListView& setDragEnabled(bool on) { ItemView::setDragEnabled(on); return *this; }
    ListView& setDropEnabled(bool on) { ItemView::setDropEnabled(on); return *this; }
    ListView& setDropOnItems(bool on) { ItemView::setDropOnItems(on); return *this; }
    ListView& setDropFilter(std::function<DropAction(const DragEvent&, const DropPosition&)> filter) {
        ItemView::setDropFilter(std::move(filter));
        return *this;
    }
    ///@}
    /// Connects fn to dragStarting.
    ListView& onDragStarting(std::function<void(const std::vector<ItemKey>&, DragData&, DragOptions&)> fn) {
        dragStarting.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to dropped.
    ListView& onDropped(std::function<void(const DragEvent&, const DropPosition&, DropAction)> fn) {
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
    /// Editing in place: the model's canEdit, commitEdit and text for column 0; no other column.
    ///@{
    bool canEditItem(ItemKey key, std::size_t column) const override;
    std::optional<std::string> commitItemEdit(ItemKey key, std::size_t column, std::string text) override;
    std::string editText(ItemKey key, std::size_t column) const override;
    std::optional<std::string> modelEditText(ItemKey key, std::size_t column) const override;
    ///@}

private:
    std::shared_ptr<ListModel> model_;
    ScopedConnection inserted_, removed_, moved_, changed_, reset_;
};

/// @}

}  // namespace wb
