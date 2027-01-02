// TableView: a sticky header and a virtualized body of cells (TableBody) over a ListModel.
#include "widgetbox/table_view.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <stdexcept>

#include "block_move.hpp"
#include "list_edit.hpp"
#include "mirror.hpp"
#include "widget_text.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/text_field.hpp"

namespace wb {

namespace {

constexpr float kInf = std::numeric_limits<float>::infinity();
constexpr float kIconGap = 6;  // ViewItem's, between a cell's icon and its text
// The most row keys a fitRows-0 FitContent column remembers as measured (refitColumns).
constexpr std::size_t kMaxMeasuredRows = 4096;

float positiveOr0(float v) { return std::isfinite(v) && v > 0 ? v : 0.f; }

bool isDigit(char c) { return c >= '0' && c <= '9'; }
char foldAscii(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

}  // namespace

bool naturalLess(std::string_view a, std::string_view b) {
    std::size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (isDigit(a[i]) && isDigit(b[j])) {
            // Two digit runs, by value: leading zeros stripped, the longer run larger, then bytes.
            std::size_t ie = i, je = j;
            while (ie < a.size() && isDigit(a[ie])) ++ie;
            while (je < b.size() && isDigit(b[je])) ++je;
            std::size_t iz = i, jz = j;
            while (iz + 1 < ie && a[iz] == '0') ++iz;
            while (jz + 1 < je && b[jz] == '0') ++jz;
            const std::string_view ra = a.substr(iz, ie - iz), rb = b.substr(jz, je - jz);
            if (ra.size() != rb.size()) return ra.size() < rb.size();
            if (const int c = ra.compare(rb); c != 0) return c < 0;
            i = ie;
            j = je;
            continue;
        }
        // A digit against a non-digit compares as characters: every digit orders the same way
        // against a given non-digit, so a run reads as one token.
        const char ca = foldAscii(a[i]), cb = foldAscii(b[j]);
        if (ca != cb) return static_cast<unsigned char>(ca) < static_cast<unsigned char>(cb);
        ++i;
        ++j;
    }
    if (i < a.size() || j < b.size()) return j < b.size();
    return a < b;  // equal naturally: by bytes
}

// ---- TableBody ----

TableBody::TableBody(Passkey, TableView& table) : ItemView("TableRow"), table_(&table) {
    ScrollArea::setDirections(true, true);
}

void TableBody::setModel(std::shared_ptr<ListModel> model) {
    // Disconnected before the old model may go with the last reference.
    inserted_.disconnect();
    removed_.disconnect();
    moved_.disconnect();
    changed_.disconnect();
    reset_.disconnect();
    model_ = std::move(model);
    if (model_) {
        watchModel(*model_);
        inserted_ = model_->rowsInserted.connect(
            [this](std::size_t f, std::size_t n) { rowsSignalled(ModelSignal::Inserted, f, n); });
        removed_ = model_->rowsRemoved.connect(
            [this](std::size_t f, std::size_t n) { rowsSignalled(ModelSignal::Removed, f, n); });
        moved_ = model_->rowsMoved.connect(
            [this](std::size_t f, std::size_t n, std::size_t to) { rowsSignalled(ModelSignal::Moved, f, n, to); });
        changed_ = model_->rowsChanged.connect(
            [this](std::size_t f, std::size_t n) { rowsSignalled(ModelSignal::Changed, f, n); });
        reset_ = model_->reset.connect([this] { rowsSignalled(ModelSignal::Reset); });
    } else {
        unwatchModel();
    }
    modelReset();
}

std::optional<std::size_t> TableBody::modelRowCount() const { return model_ ? model_->rowCount() : 0; }

void TableBody::applyRowChange(const RowChange& c, bool more) {
    if (c.kind == ModelSignal::Reset) {
        modelReset();
        return;
    }
    // Whether they do move the sort tells.
    if (sorted_ && (c.kind == ModelSignal::Changed || c.kind == ModelSignal::Moved))
        keysWillMove(c.first, c.n, c.kind == ModelSignal::Changed);
    const bool changed = bookRowChange(c);
    if (!sorted_) {
        ItemView::applyRowChange(c, more);
        return;
    }
    sortOwed_ = sortOwed_ || changed;
    // With more to come the rows read now would not be those the keys name: one sort at the end,
    // even when the last change itself changes nothing.
    if (sortOwed_ && !more) sortRows();
}

bool TableBody::bookRowChange(const RowChange& c) {
    const std::size_t first = std::min(c.first, rows_);
    std::size_t n = c.n;
    if (sorted_) completeOrder();
    // The permutation keeps naming the rows it named, for user code that runs before the sort
    // has replaced it.
    switch (c.kind) {
    case ModelSignal::Inserted:
        if (n == 0) return false;
        table_->rowsShifted();
        if (sorted_) {
            shiftKeys(static_cast<ItemKey>(first), static_cast<std::int64_t>(n));
            for (std::size_t& row : order_)
                if (row >= first) row += n;
            for (std::size_t i = 0; i < n; ++i) order_.push_back(first + i);
        }
        rows_ += n;
        break;
    case ModelSignal::Removed:
        n = std::min(n, rows_ - first);
        if (n == 0) return false;
        table_->rowsShifted();
        if (sorted_) {
            shiftKeys(static_cast<ItemKey>(first), -static_cast<std::int64_t>(n));
            std::erase_if(order_, [&](std::size_t row) { return row >= first && row - first < n; });
            for (std::size_t& row : order_)
                if (row >= first) row -= n;
        }
        rows_ -= n;
        break;
    case ModelSignal::Moved: {
        n = std::min(n, rows_ - first);
        const std::size_t to = std::min(c.to, rows_ - n);
        if (n == 0 || to == first) return false;
        table_->rowsShifted();
        if (sorted_) {
            moveKeys(first, n, to);
            const detail::BlockMove move(first, n, to);
            for (std::size_t& row : order_) row = static_cast<std::size_t>(move(row));
        }
        break;
    }
    case ModelSignal::Changed:
    case ModelSignal::Reset: table_->dropFits(); break;
    }
    if (sorted_) invertOrder();
    ++modelGen_;
    return true;
}

void TableBody::completeOrder() {
    if (order_.size() == rows_) return;
    order_.resize(rows_);
    std::iota(order_.begin(), order_.end(), std::size_t{0});
    invertOrder();
}

void TableBody::invertOrder() {
    inverse_.resize(order_.size());
    for (std::size_t v = 0; v < order_.size(); ++v) inverse_[order_[v]] = v;
}

void TableBody::modelReset() {
    // A handler of the signals below may remove the table: it stays until the sort is done.
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    ++modelGen_;
    table_->dropFits();
    rows_ = model_ ? model_->rowCount() : 0;
    // Every row may be another: reset as unsorted, then sort the new rows by the same column.
    const bool wasSorted = sorted_;
    sorted_ = sortOwed_ = false;
    order_.clear();
    inverse_.clear();
    try {
        itemsReset(rows_);  // user code
    } catch (...) {
        // The sort stays the table's, and later changes keep to it.
        if (wasSorted && !sorted_ && table_->sortOrder_ != SortOrder::Unsorted && !removalPendingFor(*this)) {
            sorted_ = true;
            sortRows();  // user code
        }
        throw;
    }
    if (wasSorted && !removalPendingFor(*this)) {
        sorted_ = true;
        sortRows();
    }
}

void TableBody::sortRows() {
    // Removals user code below asks for wait until the permutation is applied (function scope:
    // a top-level call flushes them only after the last use of this).
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    const std::uint64_t gen = ++modelGen_;
    const std::size_t n = rows_;
    const TableView& t = *table_;
    const std::size_t column = t.indexOfId(t.sortId_);
    if (column == npos || t.sortOrder_ == SortOrder::Unsorted) {
        unsortRows();
        return;
    }
    completeOrder();
    if (behindModel()) {
        // The model's rows are not the ones the keys name. The change the table has not applied
        // yet, or the reset that replaces it, sorts.
        sortOwed_ = true;
        sortStaysOwed();
        itemsReordered(n);
        return;
    }
    // Copies: user code below may change the columns or the model.
    const std::function<bool(std::size_t, std::size_t)> less = t.columns_[column].less;
    const std::size_t modelColumn = t.columns_[column].modelColumn;
    const bool descending = t.sortOrder_ == SortOrder::Descending;
    const std::shared_ptr<ListModel> m = model_;
    std::vector<std::size_t> order(n);
    for (std::size_t i = 0; i < n; ++i) order[i] = i;
    try {
        if (less) {
            if (descending)
                std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return less(b, a); });
            else
                std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return less(a, b); });
        } else {
            // One text read per row.
            std::vector<std::string> texts(n);
            if (m)
                for (std::size_t i = 0; i < n && modelGen_ == gen; ++i) texts[i] = m->text(i, modelColumn);
            if (descending)
                std::stable_sort(order.begin(), order.end(),
                                 [&](std::size_t a, std::size_t b) { return naturalLess(texts[b], texts[a]); });
            else
                std::stable_sort(order.begin(), order.end(),
                                 [&](std::size_t a, std::size_t b) { return naturalLess(texts[a], texts[b]); });
        }
        // A model change (or another sort) inside the user code above sorted again already.
        if (modelGen_ != gen || !sorted_) return;
    } catch (...) {
        // The changes are booked: the view shows (and describes) the rows in the order they have now,
        // so a row on screen is the one its key names. The next change sorts them.
        if (modelGen_ == gen && sorted_) {
            sortOwed_ = true;
            sortStaysOwed();
            itemsReordered(n);  // user code
        }
        throw;
    }
    std::vector<std::size_t> inverse(n);
    for (std::size_t v = 0; v < n; ++v) inverse[order[v]] = v;
    order_ = std::move(order);
    inverse_ = std::move(inverse);
    sortOwed_ = false;
    itemsReordered(n);
}

void TableBody::unsortRows() {
    ++modelGen_;
    sorted_ = sortOwed_ = false;
    order_.clear();
    inverse_.clear();
    itemsReordered(rows_);
}

ItemKey TableBody::keyAt(std::size_t index) const {
    if (!sorted_) return static_cast<ItemKey>(index);
    return index < order_.size() ? static_cast<ItemKey>(order_[index]) : static_cast<ItemKey>(index);
}

std::optional<std::size_t> TableBody::indexOfKey(ItemKey key) const {
    if (key >= count()) return std::nullopt;
    if (!sorted_) return static_cast<std::size_t>(key);
    if (key >= inverse_.size()) return std::nullopt;
    return inverse_[static_cast<std::size_t>(key)];
}

bool TableBody::refusesDrop(const DragEvent& e, const DropPosition& position) const {
    return sorted_ && !hasDropFilter() && position.kind == DropPosition::Kind::Between && e.source == this;
}

std::string TableBody::itemText(std::size_t index) {
    const std::shared_ptr<ListModel> m = model_;
    if (!m || table_->visible_.empty() || index >= count()) return {};
    const std::size_t column = table_->columns_[table_->visible_.front()].modelColumn;
    const ItemKey key = keyAt(index);
    return key < m->rowCount() ? m->text(static_cast<std::size_t>(key), column) : std::string();
}

void TableBody::itemTextInto(std::size_t index, std::string& out) {
    const std::shared_ptr<ListModel> m = model_;
    if (!m || table_->visible_.empty() || index >= count()) {
        out.clear();
        return;
    }
    const std::size_t column = table_->columns_[table_->visible_.front()].modelColumn;
    const ItemKey key = keyAt(index);
    if (key < m->rowCount()) m->textInto(static_cast<std::size_t>(key), column, out);
    else out.clear();
}

// ---- Editing in place ----

std::optional<std::size_t> TableBody::shownAt(std::size_t column) const {
    const TableView& t = *table_;
    for (std::size_t v = 0; v < t.visible_.size() && v < t.xs_.size(); ++v)
        if (t.ids_[t.visible_[v]] == column) return v;
    return std::nullopt;
}

std::vector<std::size_t> TableBody::shownColumns() const {
    std::vector<std::size_t> ids;
    ids.reserve(table_->visible_.size());
    for (const std::size_t c : table_->visible_) ids.push_back(static_cast<std::size_t>(table_->ids_[c]));
    return ids;
}

std::optional<std::size_t> TableBody::editColumnId(std::size_t number) const {
    const TableView& t = *table_;
    if (number >= t.columns_.size() || !t.columns_[number].visible) return std::nullopt;
    return static_cast<std::size_t>(t.ids_[number]);
}

std::optional<std::size_t> TableBody::editColumnNumber(std::size_t column) const {
    const std::size_t i = table_->indexOfId(column);
    return i == npos ? std::nullopt : std::optional<std::size_t>{i};
}

bool TableBody::keyEnabled(ItemKey key) const { return detail::rowEnabled(model_, key); }

bool TableBody::canEditItem(ItemKey key, std::size_t column) const {
    const std::size_t i = table_->indexOfId(column);
    if (i == npos || behindModel()) return false;
    const TableColumn& c = table_->columns_[i];
    return c.visible && !c.delegate.create && detail::canEditCell(model_, key, c.modelColumn);
}

std::optional<std::string> TableBody::commitItemEdit(ItemKey key, std::size_t column, std::string text) {
    const std::size_t i = table_->indexOfId(column);
    if (i == npos) return detail::kNotEditable;
    return detail::commitCell(model_, key, table_->columns_[i].modelColumn, std::move(text));
}

std::optional<std::string> TableBody::modelEditText(ItemKey key, std::size_t column) const {
    const std::size_t i = table_->indexOfId(column);
    return i == npos ? std::nullopt : detail::cellEditText(model_, key, table_->columns_[i].modelColumn);
}

std::string TableBody::editText(ItemKey key, std::size_t column) const {
    const std::size_t i = table_->indexOfId(column);
    if (i == npos) return {};
    const std::size_t modelColumn = table_->columns_[i].modelColumn;  // user code may change the columns
    if (std::optional<std::string> text = detail::cellEditText(model_, key, modelColumn)) return *std::move(text);
    return detail::cellText(model_, key, modelColumn);
}

std::string TableBody::editorName(ItemKey key, std::size_t column, const std::string&) {
    const std::size_t i = table_->indexOfId(column);
    if (i != npos && table_->columns_[i].title.find_first_not_of(" \t\r\n") != std::string::npos)
        return table_->columns_[i].title;
    const std::optional<std::size_t> row = indexOfKey(key);
    return row ? itemText(*row) : std::string();
}

std::optional<std::pair<float, float>> TableBody::editorSpan(std::size_t column) const {
    const std::optional<std::size_t> v = shownAt(column);
    if (!v) return std::nullopt;
    return std::pair{table_->xs_[*v], table_->ws_[*v]};
}

Rect TableBody::columnBox(std::size_t shown, Rect box, float shift) const {
    const TableView& t = *table_;
    if (shown >= t.xs_.size() || shown >= t.ws_.size()) return {};
    return placed(box, {box.x + t.xs_[shown] - shift, box.y, t.ws_[shown], box.h});
}

Rect TableBody::editorBox(std::size_t index, std::size_t column) const {
    const std::optional<std::size_t> v = shownAt(column);
    if (!v) return itemRect(index);
    const Rect cell = accessibilityCellRect(index, *v);
    const ViewItem* item = itemAt(index);
    if (!item) return cell;  // out of view: where exactly the text would be does not matter
    // As ViewItem paints the cell: inside the row's padding, after the icon. Left to right first.
    Rect box = cell.inset(item->style().padding);
    if (*v < item->cells().size() && item->cells()[*v].icon) {
        box.x += kIconSize + kIconGap;
        box.w -= kIconSize + kIconGap;
    }
    return placed(cell, {box.x, box.y, std::max(0.f, box.w), std::max(0.f, box.h)});
}

std::optional<std::pair<ItemKey, std::size_t>> TableBody::nextEditable(ItemKey key, std::size_t column,
                                                                       bool backwards) const {
    const std::optional<std::size_t> from = indexOfKey(key);
    const std::vector<std::size_t> columns = shownColumns();
    const auto at = std::find(columns.begin(), columns.end(), column);
    if (!from || at == columns.end()) return std::nullopt;
    const std::uint64_t gen = rowsGeneration();
    std::size_t row = *from, c = static_cast<std::size_t>(at - columns.begin());
    // canEditItem is user code: a change of the rows ends the search.
    while (rowsGeneration() == gen) {
        if (backwards) {
            if (c == 0) {
                if (row == 0) break;
                --row;
                c = columns.size();
            }
            --c;
        } else if (++c == columns.size()) {
            if (++row >= count()) break;
            c = 0;
        }
        const ItemKey k = keyAt(row);
        if (canEditItem(k, columns[c]) && rowsGeneration() == gen) return std::pair{k, columns[c]};
    }
    return std::nullopt;
}

std::optional<std::size_t> TableBody::editColumn(std::size_t index, std::optional<Vec2> point) const {
    if (point) {
        const bool right = fromRight();
        const Rect row = itemRect(index);
        const float x = right ? row.x + row.w - point->x : point->x - row.x;  // from the row's start
        for (const std::size_t id : shownColumns()) {
            const auto span = editorSpan(id);
            if (!span) continue;
            // A cell holds its left edge, not its right one.
            const float end = span->first + span->second;
            if (right ? x > span->first && x <= end : x >= span->first && x < end) return id;
        }
        return std::nullopt;
    }
    if (hasItemDelegate() || behindModel() || index >= count()) return std::nullopt;
    const ItemKey key = keyAt(index);
    const std::uint64_t gen = rowsGeneration();
    for (const std::size_t id : shownColumns()) {
        const bool can = canEditItem(key, id);  // user code
        if (rowsGeneration() != gen) return std::nullopt;
        if (can) return id;
    }
    return std::nullopt;
}

void TableBody::endHiddenEdit() {
    if (!editing()) cancelEditor();
}

// ---- Accessibility ----

void TableBody::describeAccessibility(AccessInfo& out) const {
    ItemView::describeAccessibility(out);
    out.columnCount = static_cast<int>(std::min<std::size_t>(table_->visible_.size(), 1u << 30));
}

std::size_t TableBody::accessibilityCells() const { return table_->visible_.size(); }

void TableBody::describeAccessibilityRow(std::size_t index, AccessInfo& out) const {
    ItemView::describeAccessibilityRow(index, out);
    out.role = AccessRole::Row;
}

void TableBody::describeAccessibilityCell(std::size_t index, std::size_t cell, AccessInfo& out) const {
    const TableView& t = *table_;
    out.role = AccessRole::Cell;
    out.rowIndex = static_cast<int>(std::min<std::size_t>(index, 1u << 30));
    out.columnIndex = static_cast<int>(std::min<std::size_t>(cell, 1u << 30));
    const std::shared_ptr<ListModel> m = model_;
    if (!m || cell >= t.visible_.size() || index >= count()) return;
    if (behindModel()) {
        // As shown: the model may have another row there.
        const ViewItem* item = itemAt(index);
        const bool shown = item && item->cells().size() == t.visible_.size();
        out.name = shown ? std::string_view(item->cells()[cell].text) : std::string_view{};
        if (!shownEnabled(index)) out.states.disabled = true;
        return;
    }
    const std::size_t column = t.columns_[t.visible_[cell]].modelColumn;
    const ItemKey key = keyAt(index);
    if (key < m->rowCount()) m->textInto(static_cast<std::size_t>(key), column, out.name);
    const bool on = shownEnabled(index);  // user code: the model, unless the row is shown
    if (!on) out.states.disabled = true;
    if (cell >= t.visible_.size()) return;  // the model's text is user code
    if (enabled() && on) describeEditable(key, static_cast<std::size_t>(t.ids_[t.visible_[cell]]), out);
}

bool TableBody::performAccessibilityCellAction(std::size_t index, std::size_t cell, AccessAction action,
                                               const AccessArgs& args) {
    const std::vector<std::size_t> columns = shownColumns();
    if (!enabled() || index >= count() || cell >= columns.size()) return false;
    switch (action) {
    case AccessAction::SetText: return setItemText(keyAt(index), columns[cell], args.text);
    // beginEdit takes the column's display index, not its id.
    case AccessAction::Edit: return !keysBehind() && beginEdit(keyAt(index), table_->visible_[cell]);
    default: return false;
    }
}

std::optional<std::size_t> TableBody::accessibilityCellColumn(std::size_t cell) const {
    const TableView& t = *table_;
    if (cell >= t.visible_.size()) return std::nullopt;
    return static_cast<std::size_t>(t.ids_[t.visible_[cell]]);
}

int TableBody::accessibilityPartOfChild(const Widget& descendant) const {
    const int part = ItemView::accessibilityPartOfChild(descendant);
    if (part < 0 || &descendant != editorField()) return part;
    // The row's part: the cell's follow it.
    const auto edited = editedCell();
    const std::optional<std::size_t> v = edited ? shownAt(edited->second) : std::nullopt;
    return v && *v < static_cast<std::size_t>(std::numeric_limits<int>::max() - part)
               ? part + 1 + static_cast<int>(*v)
               : part;
}

Rect TableBody::accessibilityCellRect(std::size_t index, std::size_t cell) const {
    return columnBox(cell, itemRect(index), 0);
}

Size TableBody::contentExtent(Size viewport) const {
    Size s = ItemView::contentExtent(viewport);
    s.w = std::max(s.w, table_->naturalWidth());
    return s;
}

void TableBody::headerPan(float x) {
    if (!std::isfinite(x)) return;
    userScroll({x, scrollOffset().y});
}

void TableBody::placeColumns(float viewportWidth) {
    // The columns follow the content viewport (narrowed by a scrollbar gutter), which the header
    // shares. TableView::arrange lays them out for it first; this catches a body arranged on its
    // own, and the header, which reads the columns as it paints, repaints with them.
    if (viewportWidth != table_->viewportW_) {
        table_->layoutColumns(viewportWidth);
        table_->header_->invalidatePaint();
    }
    // Column widths changed (a resize, the stretch following the viewport): the rows' cells
    // move with them, keeping their content. A row whose cells are for other columns is stale
    // and binds again in afterLayout().
    const TableView& t = *table_;
    for (const auto& c : children())
        if (auto* it = dynamic_cast<ViewItem*>(c.get()); it && it->cells().size() == t.ws_.size())
            setItemCellGeometry(*it, t.xs_, t.ws_);
}

void TableBody::rowWidths(std::vector<std::pair<std::uint64_t, float>>& out) const {
    if (hasItemDelegate()) {
        ItemView::rowWidths(out);
        return;
    }
    const TableView& t = *table_;
    for (std::size_t v = 0; v < t.visible_.size() && v < t.ws_.size(); ++v)
        if (t.columns_[t.visible_[v]].delegate.create) out.emplace_back(t.ids_[t.visible_[v]], t.ws_[v]);
}

void TableBody::placeContent(Rect contentBox) {
    placeColumns(contentViewportSize().w);
    const TableView& t = *table_;
    t.header_->followStart();
    ItemView::placeContent(contentBox);
    const float x = scrollOffset().x;
    if (x != lastScrollX_) {
        lastScrollX_ = x;
        t.header_->invalidatePaint();
    }
    // FitContent columns are measured once the rows are bound (afterLayout).
    if (t.fitsPending()) requestAfterLayout();
}

void TableBody::afterLayout() {
    ItemView::afterLayout();  // binds the rows: user code
    if (!window() || removalPendingFor(*this) || removalPendingFor(*table_)) return;
    table_->refitColumns();  // user code
}

void TableBody::bindItem(ViewItem& item, std::size_t /*index*/) {
    // A snapshot of the visible columns: user code below (the model, delegates) may change them, or
    // bind a row itself. The lists are taken for this row and given back after it.
    BindCells use = std::exchange(bindCells_, {});
    std::vector<BoundColumn>& cols = use.columns;
    std::vector<ViewItem::Cell>& cells = use.cells;
    using Col = BoundColumn;
    cols.clear();
    {
        const TableView& t = *table_;
        // A row delegate takes precedence: its content replaces the cells, so no cell widget
        // is made (those columns read as text cells).
        for (std::size_t v = 0; v < t.visible_.size() && v < t.xs_.size(); ++v) {
            const TableColumn& c = t.columns_[t.visible_[v]];
            cols.push_back({t.ids_[t.visible_[v]], c.modelColumn, c.align, t.xs_[v], t.ws_[v],
                            static_cast<bool>(c.delegate.create) && !hasItemDelegate()});
        }
    }
    // A column's current delegate, by id (empty when the column went).
    auto delegateOf = [this](std::uint64_t id) -> std::shared_ptr<const ItemDelegate> {
        const std::size_t i = table_->indexOfId(id);
        return i == npos ? nullptr : table_->delegates_[i];
    };
    // This row's widget for a column, if it has one.
    auto widgetOf = [this, &item](std::uint64_t id) { return cellWidget(item, id); };
    const std::shared_ptr<ListModel> m = model_;
    const ItemKey key = item.key();
    const bool hasRow = m && key < m->rowCount();
    cells.resize(cols.size());
    for (std::size_t i = 0; i < cols.size(); ++i) {
        const Col& c = cols[i];
        ViewItem::Cell& cell = cells[i];  // of another row before: its string keeps its capacity
        cell.text.clear();
        cell.icon.reset();
        cell.widget = nullptr;
        cell.x = c.x;
        cell.w = c.w;
        cell.align = c.align;
        if (c.delegated) {
            Widget* w = widgetOf(c.id);
            if (!w) {
                const std::shared_ptr<const ItemDelegate> d = delegateOf(c.id);
                if (d && d->create) {
                    Widget& made = d->create(item);  // user code
                    if (made.parent() != &item)
                        throw std::logic_error("wb::TableColumn::delegate.create must return a child it added to the row");
                    auto [entry, fresh] = cellWidgets_.try_emplace(&item);
                    if (fresh) {
                        const ViewItem* key2 = &item;
                        entry->second.gone = item.destroyed.connect([this, key2] { cellWidgets_.erase(key2); });
                    }
                    // The place of one that user code destroyed.
                    std::erase_if(entry->second.cells, [](const auto& old) { return !old->widget; });
                    auto cw = std::make_unique<CellWidget>();
                    cw->column = c.id;
                    cw->widget = &made;
                    CellWidget* raw = cw.get();
                    cw->gone = made.destroyed.connect([raw] { raw->widget = nullptr; });
                    entry->second.cells.push_back(std::move(cw));
                    w = &made;
                }
            }
            if (w && !w->visible()) w->setVisible(true, Transition::Immediate);  // recycled: no appear
            cell.widget = w;
        } else if (hasRow) {
            m->textInto(static_cast<std::size_t>(key), c.modelColumn, cell.text);  // user code
            cell.icon = m->icon(static_cast<std::size_t>(key), c.modelColumn);
        }
    }
    // The widgets of columns not shown wait hidden.
    if (auto found = cellWidgets_.find(&item); found != cellWidgets_.end()) {
        std::vector<Widget*> hide;
        for (const auto& cw : found->second.cells) {
            const bool shown = std::any_of(cols.begin(), cols.end(), [&](const Col& c) { return c.id == cw->column; });
            if (!shown && cw->widget && cw->widget->visible()) hide.push_back(cw->widget);
        }
        for (Widget* w : hide) w->setVisible(false, Transition::Immediate);  // may run user code (blurred)
    }
    showText(item, !cells.empty() ? std::string_view(cells.front().text) : std::string_view{});
    item.setIcon(!cells.empty() ? cells.front().icon : std::nullopt);
    showCells(item, cells);
    // The delegates' binds, last.
    for (const Col& c : cols) {
        if (!c.delegated) continue;
        Widget* w = widgetOf(c.id);
        if (!w) continue;
        const std::shared_ptr<const ItemDelegate> d = delegateOf(c.id);
        if (d && d->bind) d->bind(item, *w);  // user code
    }
    bindCells_ = std::move(use);
}

Widget* TableBody::cellWidget(const ViewItem& item, std::uint64_t column) const {
    const auto found = cellWidgets_.find(&item);
    if (found == cellWidgets_.end()) return nullptr;
    for (const auto& cw : found->second.cells)
        if (cw->column == column && cw->widget) return cw->widget;
    return nullptr;
}

bool TableBody::itemsHoldWidgets() const {
    if (hasItemDelegate()) return true;
    return std::any_of(table_->columns_.begin(), table_->columns_.end(),
                       [](const TableColumn& c) { return static_cast<bool>(c.delegate.create); });
}

void TableBody::columnsRestructured() {
    accessibilityColumnsChanged();
    checkEditColumn();
    itemsChanged(0, count());
    invalidateLayout();
}

void TableBody::dropCellWidgets() {
    std::vector<Widget*> drop;
    for (const auto& [item, row] : cellWidgets_)
        for (const auto& cw : row.cells)
            if (cw->widget) drop.push_back(cw->widget);
    cellWidgets_.clear();
    for (Widget* w : drop) w->remove(Transition::Immediate);  // deferred while dispatching
}

// ---- TableView ----

TableView::TableView() {
    header_ = &add<TableHeader>(TableHeader::Passkey{}, *this);
    body_ = &add<TableBody>(TableBody::Passkey{}, *this);
    body_->editStarted.connect(
        [this](ItemKey key, std::size_t column, TextField& field) { editStarted.emit(key, column, field); });
    body_->editEnded.connect(
        [this](ItemKey key, std::size_t column, bool committed) { editEnded.emit(key, column, committed); });
}

TableView& TableView::setModel(std::shared_ptr<ListModel> model) {
    body_->setModel(std::move(model));
    return *this;
}

ListModel* TableView::model() const { return body_->model(); }

void TableView::normalize(TableColumn& c, std::size_t index) const {
    if (c.modelColumn == static_cast<std::size_t>(-1)) c.modelColumn = index;
    c.minWidth = positiveOr0(c.minWidth);
    c.width = std::isfinite(c.width) ? std::max(c.width, c.minWidth) : c.minWidth;
}

TableView& TableView::setColumns(std::vector<TableColumn> columns) {
    {
        std::vector<std::string_view> names;
        for (const TableColumn& c : columns)
            if (!c.id.empty()) names.push_back(c.id);
        std::sort(names.begin(), names.end());
        if (std::adjacent_find(names.begin(), names.end()) != names.end())
            throw std::invalid_argument("wb::TableView::setColumns: two columns have the same id");
    }
    body_->dropCellWidgets();
    const std::size_t wasSorted = sortOrder_ != SortOrder::Unsorted ? indexOfId(sortId_) : npos;
    // The sort stays with the sorted column's id, when the new columns have it.
    std::size_t keep = npos;
    if (wasSorted != npos && !columns_[wasSorted].id.empty()) {
        const auto it = std::find_if(columns.begin(), columns.end(),
                                     [&](const TableColumn& c) { return c.id == columns_[wasSorted].id; });
        if (it != columns.end()) keep = static_cast<std::size_t>(it - columns.begin());
    }
    // Otherwise the sorted column goes with the others: model order, announced last.
    if (sortOrder_ != SortOrder::Unsorted && keep == npos) {
        sortId_ = 0;
        sortOrder_ = SortOrder::Unsorted;
        body_->keepScrollOffset();
        body_->unsortRows();
    }
    body_->noteEditColumn();
    columns_ = std::move(columns);
    ids_.clear();
    delegates_.clear();
    fits_.assign(columns_.size(), Fit{});
    for (std::size_t i = 0; i < columns_.size(); ++i) {
        normalize(columns_[i], i);
        ids_.push_back(nextId_++);
        delegates_.push_back(std::make_shared<const ItemDelegate>(columns_[i].delegate));
    }
    if (keep != npos) sortId_ = ids_[keep];
    structureChanged();
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    if (keep != npos) {
        body_->keepScrollOffset();
        body_->sortRows();  // the new column may order the rows differently (user code)
    } else if (wasSorted != npos) {
        sortChanged.emit(wasSorted, SortOrder::Unsorted);
    }
    // An edit needs a Context; without one a handler may have deleted the table.
    if (guard) body_->endHiddenEdit();  // user code
    return *this;
}

TableView& TableView::addColumn(TableColumn column) {
    if (columnIndex(column.id))
        throw std::invalid_argument("wb::TableView::addColumn: a column already has this id");
    normalize(column, columns_.size());
    columns_.push_back(std::move(column));
    ids_.push_back(nextId_++);
    delegates_.push_back(std::make_shared<const ItemDelegate>(columns_.back().delegate));
    fits_.emplace_back();
    structureChanged();
    return *this;
}

std::optional<std::size_t> TableView::columnIndex(std::string_view id) const {
    if (id.empty()) return std::nullopt;
    for (std::size_t i = 0; i < columns_.size(); ++i)
        if (columns_[i].id == id) return i;
    return std::nullopt;
}

TableLayoutState TableView::layoutState() const {
    TableLayoutState s;
    for (const TableColumn& c : columns_)
        if (!c.id.empty()) s.columns.push_back({c.id, c.width, c.visible, c.sizing});
    if (const std::optional<std::size_t> sorted = sortColumn(); sorted && !columns_[*sorted].id.empty()) {
        s.sortColumn = columns_[*sorted].id;
        s.sortOrder = sortOrder_;
    }
    return s;
}

TableView& TableView::restoreLayoutState(const TableLayoutState& state) {
    // Removals user code asks for (the sort's reads, the handlers) wait until the end.
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);

    // The state's first entry for each column, and the new order: the named columns, then the rest.
    std::vector<const TableColumnState*> entries(columns_.size(), nullptr);
    std::vector<std::uint64_t> order;
    order.reserve(columns_.size());
    for (const TableColumnState& e : state.columns) {
        const std::optional<std::size_t> i = columnIndex(e.id);
        if (!i || entries[*i]) continue;
        entries[*i] = &e;
        order.push_back(ids_[*i]);
    }
    for (std::size_t i = 0; i < columns_.size(); ++i)
        if (!entries[i]) order.push_back(ids_[i]);

    bool anyVisible = false;
    for (std::size_t i = 0; i < columns_.size(); ++i)
        anyVisible = anyVisible || (entries[i] ? entries[i]->visible : columns_[i].visible);

    bool restructured = false;
    std::vector<std::uint64_t> newWidths;
    for (std::size_t i = 0; i < columns_.size(); ++i) {
        if (!entries[i]) continue;
        const TableColumnState& e = *entries[i];
        TableColumn& c = columns_[i];
        bool refit = false;
        bool changed = std::isfinite(e.width) && storeWidth(i, e.width);
        if (e.sizing && *e.sizing <= ColumnSizing::Stretch && *e.sizing != c.sizing) {
            c.sizing = *e.sizing;
            changed = refit = true;
        }
        if (changed) newWidths.push_back(ids_[i]);
        if (anyVisible && c.visible != e.visible) {
            c.visible = e.visible;
            restructured = true;
            refit = refit || c.visible;
        }
        // As setColumnSizing and setColumnVisible: a FitContent column is measured afresh.
        if (refit) {
            fits_[i].dirty = true;
            fits_[i].measured.clear();
        }
    }

    // The moves, each putting the right column at `to`: the one there goes straight to its own
    // place when that is enough (one move for one dragged column), else the right one comes.
    std::vector<std::pair<std::size_t, std::size_t>> moves;
    for (std::size_t to = 0; to < order.size(); ++to) {
        if (ids_[to] == order[to]) continue;
        std::pair<std::size_t, std::size_t> m{indexOfId(order[to]), to};
        if (ids_[to + 1] == order[to])  // in range: the right column is somewhere after `to`
            m = {to, static_cast<std::size_t>(std::find(order.begin(), order.end(), ids_[to]) - order.begin())};
        rotateColumns(m.first, m.second);
        moves.push_back(m);
    }
    restructured = restructured || !moves.empty();
    if (restructured) structureChanged();
    else if (!newWidths.empty()) widthsChanged();

    // The sort, last of the changes: it runs user code (`state` is not read after it).
    const std::uint64_t oldSort = sortOrder_ != SortOrder::Unsorted ? sortId_ : 0;
    const SortOrder oldOrder = sortOrder_;
    std::uint64_t newSort = 0;
    SortOrder newOrder = SortOrder::Unsorted;
    if (state.sortOrder == SortOrder::Ascending || state.sortOrder == SortOrder::Descending) {
        if (const std::optional<std::size_t> i = columnIndex(state.sortColumn); i && columns_[*i].sortable) {
            newSort = ids_[*i];
            newOrder = state.sortOrder;
        }
    }
    const bool sortChanges = newSort != oldSort || newOrder != oldOrder;
    if (sortChanges) {
        sortId_ = newSort;
        sortOrder_ = newOrder;
        body_->sorted_ = newSort != 0;
        body_->keepScrollOffset();
        body_->sortRows();  // back to model order when unsorted
        header_->invalidatePaint();
    }
    if (guard) body_->endHiddenEdit();  // user code; there is no edit without a Context

    // The signals. Outside a window a handler may delete the table at once: `destroyed` isn't
    // emitted there, but its connections go with it.
    const ScopedConnection alive = destroyed.connect([] {});
    for (const auto& [from, to] : moves) {
        if (ids_ != order) break;  // user code changed the columns: the steps no longer apply
        columnMoved.emit(from, to);
        if (!alive.connected()) return *this;
    }
    for (const std::uint64_t id : newWidths) {
        const std::size_t i = indexOfId(id);
        if (i == npos) continue;
        columnResized.emit(i);
        if (!alive.connected()) return *this;
    }
    // User code that changed the sort itself announced its own change.
    if (!sortChanges || sortId_ != newSort || sortOrder_ != newOrder) return *this;
    const std::size_t i = indexOfId(newSort != 0 ? newSort : oldSort);
    if (i != npos) sortChanged.emit(i, newOrder);
    return *this;
}

bool TableView::storeWidth(std::size_t index, float width) {
    TableColumn& c = columns_[index];
    const float w = std::isfinite(width) ? std::max(width, c.minWidth) : c.minWidth;
    if (w == c.width) return false;
    c.width = w;
    return true;
}

TableView& TableView::setColumnWidth(std::size_t index, float width) {
    if (index >= columns_.size()) return *this;
    bool changed = storeWidth(index, width);
    // A width set by code is shown: the column becomes Fixed, as after a drag or fitColumn.
    if (columns_[index].sizing != ColumnSizing::Fixed) {
        columns_[index].sizing = ColumnSizing::Fixed;
        changed = true;
    }
    if (!changed) return *this;
    widthsChanged();
    emitResized(index);
    return *this;
}

void TableView::setOwnTitle(std::uint64_t id, const std::string& title) {
    const std::size_t i = indexOfId(id);
    if (i == npos || columns_[i].title == title) return;
    columns_[i].title = title;
    fits_[i].dirty = true;  // a FitContent column is as wide as its title at least
    fits_[i].measured.clear();
    widthsChanged();
}

TableView& TableView::setColumnSizing(std::size_t index, ColumnSizing sizing) {
    if (index >= columns_.size() || columns_[index].sizing == sizing) return *this;
    columns_[index].sizing = sizing;
    // A FitContent column is measured afresh (the body's after-layout step).
    fits_[index].dirty = true;
    fits_[index].measured.clear();
    widthsChanged();
    emitResized(index);
    return *this;
}

TableView& TableView::setColumnVisible(std::size_t index, bool visible) {
    if (index >= columns_.size() || columns_[index].visible == visible) return *this;
    columns_[index].visible = visible;
    // Rows were bound without it meanwhile: shown again, it is measured afresh.
    if (visible) {
        fits_[index].dirty = true;
        fits_[index].measured.clear();
    }
    structureChanged();
    body_->endHiddenEdit();  // user code
    return *this;
}

TableView& TableView::moveColumn(std::size_t from, std::size_t to) {
    if (from >= columns_.size()) return *this;
    to = std::min(to, columns_.size() - 1);
    if (from == to) return *this;
    rotateColumns(from, to);
    structureChanged();
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    columnMoved.emit(from, to);
    return *this;
}

void TableView::rotateColumns(std::size_t from, std::size_t to) {
    auto rotate = [&](auto& v) {
        if (from < to) std::rotate(v.begin() + static_cast<std::ptrdiff_t>(from),
                                   v.begin() + static_cast<std::ptrdiff_t>(from) + 1,
                                   v.begin() + static_cast<std::ptrdiff_t>(to) + 1);
        else std::rotate(v.begin() + static_cast<std::ptrdiff_t>(to), v.begin() + static_cast<std::ptrdiff_t>(from),
                         v.begin() + static_cast<std::ptrdiff_t>(from) + 1);
    };
    rotate(columns_);
    rotate(ids_);
    rotate(delegates_);
    rotate(fits_);
}

float TableView::titleWidth(std::size_t index) const {
    return positiveOr0(detail::measureText(*header_, header_->sectionStyle({}), columns_[index].title, {}).w);
}

float TableView::fitPadding() const {
    const Style& sec = header_->sectionStyle({});
    return positiveOr0(sec.padding.left) + positiveOr0(sec.padding.right);
}

TableView::CellSource TableView::cellSource(std::size_t index) const {
    return {ids_[index], columns_[index].modelColumn, static_cast<bool>(columns_[index].delegate.create)};
}

std::vector<std::pair<const ViewItem*, ItemKey>> TableView::materialisedRows(
    std::vector<std::pair<const ViewItem*, ItemKey>> rows) const {
    rows.clear();
    for (const auto& child : body_->children()) {
        const auto* row = dynamic_cast<const ViewItem*>(child.get());
        if (row && row->index() < body_->count() && row->visible()) rows.emplace_back(row, row->key());
    }
    return rows;
}

float TableView::cellWidth(const CellSource& src, const ViewItem* row, const ViewItem& font, ItemKey key) const {
    float cw = 0;
    if (src.delegated) {
        if (!row) return 0;
        if (Widget* cell = body_->cellWidget(*row, src.id); cell && cell->visible())
            cw = cell->measureCached({kInf, kInf}).w;  // user code
    } else if (const std::shared_ptr<ListModel> m = body_->model_; m && key < m->rowCount()) {
        const auto r = static_cast<std::size_t>(key);
        cw = detail::measureText(font, m->text(r, src.modelColumn), {}).w;  // user code
        if (m->icon(r, src.modelColumn)) cw += ItemView::kIconSize + kIconGap;
    }
    return positiveOr0(cw);
}

TableView& TableView::fitColumn(std::size_t index) {
    if (index >= columns_.size() || body_->behindModel()) return *this;
    const CellSource src = cellSource(index);
    float w = titleWidth(index);
    // The materialised rows, read by the column (not by cell position, which may be stale right
    // after a move or a hide): the model's text and icon, or the row's widget for the column.
    for (const auto& [row, key] : materialisedRows()) w = std::max(w, cellWidth(src, row, *row, key));
    w += fitPadding();
    // The model may have changed the columns meanwhile: the column is found again by id.
    const std::size_t now = indexOfId(src.id);
    if (now == npos) return *this;
    bool changed = storeWidth(now, w);
    if (columns_[now].sizing != ColumnSizing::Fixed) {  // fitted once, then Fixed
        columns_[now].sizing = ColumnSizing::Fixed;
        changed = true;
    }
    if (!changed) return *this;
    widthsChanged();
    emitResized(now);
    return *this;
}

float TableView::displayedColumnWidth(std::size_t column) const {
    for (std::size_t v = 0; v < visible_.size() && v < ws_.size(); ++v)
        if (visible_[v] == column) return ws_[v];
    return 0;
}

void TableView::dropFits() {
    bool any = false;
    for (std::size_t i = 0; i < columns_.size(); ++i) {
        fits_[i].dirty = true;
        fits_[i].measured.clear();
        any = any || columns_[i].sizing == ColumnSizing::FitContent;
    }
    if (any) body_->invalidateLayout();  // its placeContent asks for the after-layout step
}

void TableView::rowsShifted() {
    // The rows' keys moved: the rows on screen are measured again (growing only), and the first
    // fitRows rows may be others.
    bool any = false;
    for (std::size_t i = 0; i < columns_.size(); ++i) {
        fits_[i].measured.clear();
        if (columns_[i].fitRows > 0) fits_[i].dirty = true;
        any = any || columns_[i].sizing == ColumnSizing::FitContent;
    }
    if (any) body_->invalidateLayout();
}

bool TableView::fitsPending() const {
    for (std::size_t i = 0; i < columns_.size(); ++i)
        if (columns_[i].visible && columns_[i].sizing == ColumnSizing::FitContent && fits_[i].dirty) return true;
    return false;
}

void TableView::refitColumns() {
    if (body_->behindModel()) return;  // the rows bound once it has caught up are measured
    // What to measure, taken before any user code: a full fit (the title, then the first fitRows
    // model rows or the rows on screen) or, with fitRows 0, the rows on screen not measured yet.
    using RowKey = std::pair<const ViewItem*, ItemKey>;
    // Most tables have no FitContent column: no rows are gathered for them.
    bool anyFit = false;
    for (const TableColumn& c : columns_) anyFit = anyFit || (c.visible && c.sizing == ColumnSizing::FitContent);
    if (!anyFit) return;
    struct Job {
        CellSource src;
        std::size_t fitRows = 0;
        bool full = false;
        float width = 0;
        std::vector<RowKey> rows;  ///< the rows on screen to measure
        bool complete = true;   ///< false: the model's rows could not be measured yet
    };
    std::vector<RowKey> rows = materialisedRows(std::exchange(fitRowsKept_, {}));
    std::vector<Job> jobs;
    for (std::size_t i = 0; i < columns_.size(); ++i) {
        const TableColumn& c = columns_[i];
        if (!c.visible || c.sizing != ColumnSizing::FitContent) continue;
        const Fit& fit = fits_[i];
        if (!fit.dirty && c.fitRows > 0) continue;  // stable until the next refit
        Job job;
        job.src = cellSource(i);
        job.fitRows = c.fitRows;
        job.full = fit.dirty;
        if (job.full) job.width = titleWidth(i);
        // A full fit of the model's first rows reads the model instead (a delegate's widgets
        // exist only on the rows on screen).
        const bool modelRows = job.full && job.fitRows > 0 && !job.src.delegated;
        if (!modelRows)
            for (const RowKey& r : rows)
                if (job.full || !std::binary_search(fit.measured.begin(), fit.measured.end(), r.second))
                    job.rows.push_back(r);
        if (!job.full && job.rows.empty()) continue;
        jobs.push_back(std::move(job));
    }
    if (jobs.empty()) {
        fitRowsKept_ = std::move(rows);
        return;
    }
    const std::uint64_t gen = body_->modelGen_;
    const std::shared_ptr<ListModel> m = body_->model_;  // kept alive while it is read
    const std::size_t count = m ? body_->rows_ : 0;
    for (Job& job : jobs) {
        if (job.full && job.fitRows > 0 && !job.src.delegated) {
            // The model's first rows, in a row's font.
            const std::size_t n = std::min(job.fitRows, count);
            if (n > 0 && rows.empty()) job.complete = false;  // no row's font yet: the next pass
            for (std::size_t r = 0; r < n && !rows.empty() && body_->modelGen_ == gen; ++r)
                job.width = std::max(job.width, cellWidth(job.src, nullptr, *rows.front().first, r));
            continue;
        }
        for (const RowKey& r : job.rows) {
            if (body_->modelGen_ != gen) break;
            job.width = std::max(job.width, cellWidth(job.src, r.first, *r.first, r.second));
        }
    }
    // A model change inside the user code above dropped the fits again: the next pass measures.
    if (body_->modelGen_ != gen) {
        body_->requestAfterLayout();
        return;
    }
    bool changed = false;
    const float pad = fitPadding();
    for (const Job& job : jobs) {
        const std::size_t i = indexOfId(job.src.id);  // the columns may have changed meanwhile
        if (i == npos || columns_[i].sizing != ColumnSizing::FitContent) continue;
        Fit& fit = fits_[i];
        const float w = job.width + pad;
        const float next = job.full ? w : std::max(fit.width, w);
        if (job.full) {
            fit.dirty = !job.complete;
            fit.measured.clear();
        }
        if (job.fitRows == 0) {
            // Sorted, with the new keys merged in. Past kMaxMeasuredRows the list starts again
            // from the rows on screen: they are measured again later, which only ever widens.
            auto& ms = fit.measured;
            if (ms.size() + job.rows.size() > kMaxMeasuredRows) ms.clear();
            const auto mid = static_cast<std::ptrdiff_t>(ms.size());
            for (const RowKey& r : job.rows) ms.push_back(r.second);
            std::sort(ms.begin() + mid, ms.end());
            std::inplace_merge(ms.begin(), ms.begin() + mid, ms.end());
            ms.erase(std::unique(ms.begin(), ms.end()), ms.end());
        }
        if (next != fit.width) {
            fit.width = next;
            changed = true;
        }
    }
    // Laid out by the next TableView::arrange, header and cells together: laying the columns out
    // now would paint the header at the new widths over cells placed at the old ones.
    if (changed) {
        body_->invalidateLayout();
        header_->invalidateLayout();
        header_->invalidatePaint();
    }
}

TableView& TableView::setSort(std::size_t column, SortOrder order) {
    if (order == SortOrder::Unsorted) {
        dropSort();
        return *this;
    }
    if (column >= columns_.size()) return *this;
    if (sortOrder_ == order && sortId_ == ids_[column]) return *this;
    // Removals user code asks for (the model, the comparator, the handlers) wait until the end.
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    const std::uint64_t id = ids_[column];
    sortId_ = id;
    sortOrder_ = order;
    body_->sorted_ = true;
    body_->keepScrollOffset();
    body_->sortRows();  // user code: the model or the comparator
    header_->invalidatePaint();
    // User code inside the sort that changed the sort itself announced its own change.
    if (sortId_ != id || sortOrder_ != order) return *this;
    const std::size_t now = indexOfId(id);  // the column may have moved meanwhile
    if (now != npos) sortChanged.emit(now, order);
    return *this;
}

void TableView::dropSort() {
    if (sortOrder_ == SortOrder::Unsorted) return;
    const std::size_t was = indexOfId(sortId_);
    sortId_ = 0;
    sortOrder_ = SortOrder::Unsorted;
    body_->keepScrollOffset();
    body_->unsortRows();
    header_->invalidatePaint();
    if (was == npos) return;
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    sortChanged.emit(was, SortOrder::Unsorted);
}

std::optional<std::size_t> TableView::sortColumn() const {
    if (sortOrder_ == SortOrder::Unsorted) return std::nullopt;
    const std::size_t i = indexOfId(sortId_);
    return i == npos ? std::nullopt : std::optional<std::size_t>{i};
}

TableView& TableView::setSortingEnabled(bool on) {
    sortingEnabled_ = on;
    return *this;
}

void TableView::clickSort(std::size_t index) {
    if (!sortingEnabled_ || index >= columns_.size() || !columns_[index].sortable) return;
    const bool again = sortOrder_ != SortOrder::Unsorted && sortId_ == ids_[index];
    setSort(index, again && sortOrder_ == SortOrder::Ascending ? SortOrder::Descending : SortOrder::Ascending);
}

TableView& TableView::setStretchLastColumn(bool on) {
    if (stretch_ == on) return *this;
    stretch_ = on;
    widthsChanged();
    return *this;
}

float TableView::baseWidth(std::size_t index) const {
    const TableColumn& c = columns_[index];
    switch (c.sizing) {
    case ColumnSizing::Stretch:
        return c.minWidth;
    case ColumnSizing::FitContent:
        // Until it is first measured: its width.
        return fits_[index].width < 0 ? c.width : std::max(fits_[index].width, c.minWidth);
    case ColumnSizing::Fixed:
        break;
    }
    return c.width;
}

float TableView::naturalWidth() const {
    float w = 0;
    for (std::size_t i = 0; i < columns_.size(); ++i)
        if (columns_[i].visible) w += baseWidth(i);
    return w;
}

void TableView::layoutColumns(float viewportW) {
    viewportW_ = positiveOr0(viewportW);
    visible_.clear();
    xs_.clear();
    ws_.clear();
    // Each visible column at its base width (FitContent measured, Fixed, Stretch at its min).
    std::vector<Share>& shares = shares_;
    shares.clear();
    float taken = 0;
    for (std::size_t i = 0; i < columns_.size(); ++i) {
        const TableColumn& c = columns_[i];
        if (!c.visible) continue;
        visible_.push_back(i);
        ws_.push_back(baseWidth(i));
        if (c.sizing == ColumnSizing::Stretch)
            shares.push_back({ws_.size() - 1, std::isfinite(c.stretch) && c.stretch > 0 ? c.stretch : 0.f, c.minWidth});
        else
            taken += ws_.back();
    }
    // No Stretch column: setStretchLastColumn's last column, at least its own width.
    if (shares.empty() && stretch_ && !ws_.empty()) {
        taken -= ws_.back();
        shares.push_back({ws_.size() - 1, 1.f, ws_.back()});
    }
    // The room left, shared by weight; a share below its column's floor pins the column there and
    // the rest is shared again among the others.
    float room = viewportW_ - taken;
    for (bool again = true; again;) {
        again = false;
        float weights = 0;
        for (const Share& sh : shares)
            if (!sh.pinned) weights += sh.weight;
        for (Share& sh : shares) {
            if (sh.pinned) continue;
            const float w = weights > 0 ? room * sh.weight / weights : 0.f;
            if (!(w >= sh.floor)) {
                sh.pinned = true;
                room -= sh.floor;
                ws_[sh.v] = sh.floor;
                again = true;
                break;
            }
            ws_[sh.v] = w;
        }
    }
    float x = 0;
    for (float w : ws_) {
        xs_.push_back(x);
        x += w;
    }
}

void TableView::widthsChanged() {
    layoutColumns(viewportW_);
    header_->invalidateLayout();
    header_->invalidatePaint();
    body_->invalidateLayout();
}

void TableView::structureChanged() {
    layoutColumns(viewportW_);
    ++header_->columnsChange_;
    body_->columnsRestructured();
    header_->invalidateLayout();
    header_->invalidatePaint();
}

std::size_t TableView::indexOfId(std::uint64_t id) const {
    const auto it = std::find(ids_.begin(), ids_.end(), id);
    return it == ids_.end() ? npos : static_cast<std::size_t>(it - ids_.begin());
}

void TableView::emitResized(std::size_t index) {
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    columnResized.emit(index);
}

TableView& TableView::setVisibleRows(float rows) {
    body_->setVisibleRows(rows);
    return *this;
}

float TableView::visibleRows() const { return body_->visibleRows(); }

TableView& TableView::setScrollbarGutter(ScrollbarGutter gutter) {
    body_->setScrollbarGutter(gutter);
    return *this;
}

ScrollbarGutter TableView::scrollbarGutter() const { return body_->scrollbarGutter(); }

Size TableView::measure(Size available) {
    const Size h = header_->visible() ? header_->measureCached({available.w, kInf}) : Size{0, 0};
    const float rest = std::isfinite(available.h) ? std::max(0.f, available.h - h.h) : available.h;
    const Size b = body_->visible() ? body_->measureCached({available.w, rest}) : Size{0, 0};
    return {std::max(h.w, b.w), h.h + b.h};
}

void TableView::themeChanged() {
    Widget::themeChanged();
    dropFits();
}

void TableView::arrange(Rect r) {
    Widget::arrange(r);
    // No user code: the columns are laid out for the body's content viewport (its width less a
    // scrollbar gutter's room), then both are placed.
    const float hh = header_->visible() ? std::min(positiveOr0(r.h), header_->measureCached({r.w, kInf}).h) : 0.f;
    const Rect bodyBox{r.x, r.y + hh, r.w, std::max(0.f, r.h - hh)};
    // A theme, scale or font change measures text differently: the FitContent columns refit
    // (the body's after-layout step).
    if (const std::uint64_t epoch = window() ? window()->layoutEpoch() : 0; epoch != fitEpoch_) {
        fitEpoch_ = epoch;
        for (Fit& fit : fits_) {
            fit.dirty = true;
            fit.measured.clear();
        }
    }
    layoutColumns(body_->visible() ? body_->contentViewportFor({bodyBox.w, bodyBox.h}).w : r.w);
    header_->arrangeCached({r.x, r.y, r.w, hh});
    body_->arrangeCached(bodyBox);
}

}  // namespace wb
