// TableView: a sticky header and a virtualized body of cells (TableBody) over a ListModel.
#include "widgetbox/table_view.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

#include "widget_text.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"

namespace wb {

namespace {

constexpr float kInf = std::numeric_limits<float>::infinity();
constexpr float kIconGap = 6;  // ViewItem's, between a cell's icon and its text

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
    changed_.disconnect();
    reset_.disconnect();
    model_ = std::move(model);
    if (model_) {
        inserted_ = model_->rowsInserted.connect([this](std::size_t f, std::size_t n) { modelInserted(f, n); });
        removed_ = model_->rowsRemoved.connect([this](std::size_t f, std::size_t n) { modelRemoved(f, n); });
        changed_ = model_->rowsChanged.connect([this](std::size_t f, std::size_t n) { modelChanged(f, n); });
        reset_ = model_->reset.connect([this] { modelReset(); });
    }
    modelReset();
}

void TableBody::modelInserted(std::size_t first, std::size_t n) {
    ++modelGen_;
    if (n == 0) return;
    first = std::min(first, rows_);
    rows_ += n;
    if (!sorted_) {
        itemsInserted(first, n);
        return;
    }
    shiftKeys(static_cast<ItemKey>(first), static_cast<std::int64_t>(n));
    sortRows();
}

void TableBody::modelRemoved(std::size_t first, std::size_t n) {
    ++modelGen_;
    if (n == 0 || first >= rows_) return;
    n = std::min(n, rows_ - first);
    rows_ -= n;
    if (!sorted_) {
        itemsRemoved(first, n);
        return;
    }
    shiftKeys(static_cast<ItemKey>(first), -static_cast<std::int64_t>(n));
    sortRows();
}

void TableBody::modelChanged(std::size_t first, std::size_t n) {
    ++modelGen_;
    if (!sorted_) {
        itemsChanged(first, n);
        return;
    }
    sortRows();
}

void TableBody::modelReset() {
    ++modelGen_;
    rows_ = model_ ? model_->rowCount() : 0;
    // Every row may be another: reset as unsorted, then sort the new rows by the same column.
    const bool wasSorted = sorted_;
    sorted_ = false;
    order_.clear();
    inverse_.clear();
    itemsReset(rows_);
    if (wasSorted) {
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
    // Copies: user code below may change the columns or the model.
    const std::function<bool(std::size_t, std::size_t)> less = t.columns_[column].less;
    const std::size_t modelColumn = t.columns_[column].modelColumn;
    const bool descending = t.sortOrder_ == SortOrder::Descending;
    const std::shared_ptr<ListModel> m = model_;
    std::vector<std::size_t> order(n);
    for (std::size_t i = 0; i < n; ++i) order[i] = i;
    {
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
    }
    std::vector<std::size_t> inverse(n);
    for (std::size_t v = 0; v < n; ++v) inverse[order[v]] = v;
    order_ = std::move(order);
    inverse_ = std::move(inverse);
    itemsReordered(n);
}

void TableBody::unsortRows() {
    ++modelGen_;
    sorted_ = false;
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
    const std::size_t column = t.columns_[t.visible_[cell]].modelColumn;
    const ItemKey key = keyAt(index);
    if (key < m->rowCount()) m->textInto(static_cast<std::size_t>(key), column, out.name);
}

Rect TableBody::accessibilityCellRect(std::size_t index, std::size_t cell) const {
    const TableView& t = *table_;
    if (cell >= t.xs_.size() || cell >= t.ws_.size()) return {};
    const Rect r = itemRect(index);
    return {r.x + t.xs_[cell], r.y, t.ws_[cell], r.h};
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

void TableBody::placeContent(Rect contentBox) {
    // The columns follow the content viewport (narrowed by a scrollbar gutter), which the header
    // shares. TableView::arrange lays them out for it first; this catches a body arranged on its
    // own, and the header, which reads the columns as it paints, repaints with them.
    if (const float w = contentViewportSize().w; w != table_->viewportW_) {
        table_->layoutColumns(w);
        table_->header_->invalidatePaint();
    }
    // Column widths changed (a resize, the stretch following the viewport): the rows' cells
    // move with them, keeping their content. A row whose cells are for other columns is stale
    // and binds again in afterLayout().
    const TableView& t = *table_;
    for (const auto& c : children())
        if (auto* it = dynamic_cast<ViewItem*>(c.get()); it && it->cells().size() == t.ws_.size())
            setItemCellGeometry(*it, t.xs_, t.ws_);
    ItemView::placeContent(contentBox);
    const float x = scrollOffset().x;
    if (x != lastScrollX_) {
        lastScrollX_ = x;
        t.header_->invalidatePaint();
    }
}

void TableBody::bindItem(ViewItem& item, std::size_t /*index*/) {
    // A snapshot of the visible columns: user code below (the model, delegates) may change them.
    struct Col {
        std::uint64_t id;
        std::size_t modelColumn;
        Align align;
        float x, w;
        bool delegated;
    };
    std::vector<Col> cols;
    {
        const TableView& t = *table_;
        cols.reserve(t.visible_.size());
        // A row delegate takes precedence: its content replaces the cells, so no cell widget
        // is made (those columns read as text cells).
        for (std::size_t v = 0; v < t.visible_.size() && v < t.xs_.size(); ++v) {
            const TableColumn& c = t.columns_[t.visible_[v]];
            cols.push_back({t.ids_[t.visible_[v]], c.modelColumn, c.align, t.xs_[v], t.ws_[v],
                            static_cast<bool>(c.delegate.create) && !hasItemDelegate()});
        }
    }
    // A column's current delegate, by id (empty when the column went).
    auto delegateOf = [this](std::uint64_t id) -> ItemDelegate {
        const std::size_t i = table_->indexOfId(id);
        return i == npos ? ItemDelegate{} : table_->columns_[i].delegate;
    };
    // This row's widget for a column, if it has one.
    auto widgetOf = [this, &item](std::uint64_t id) { return cellWidget(item, id); };
    const std::shared_ptr<ListModel> m = model_;
    const ItemKey key = item.key();
    const bool hasRow = m && key < m->rowCount();
    std::vector<ViewItem::Cell> cells;
    cells.reserve(cols.size());
    for (const Col& c : cols) {
        ViewItem::Cell cell;
        cell.x = c.x;
        cell.w = c.w;
        cell.align = c.align;
        if (c.delegated) {
            Widget* w = widgetOf(c.id);
            if (!w) {
                const ItemDelegate d = delegateOf(c.id);
                if (d.create) {
                    Widget& made = d.create(item);  // user code
                    if (made.parent() != &item)
                        throw std::logic_error("wb::TableColumn::delegate.create must return a child it added to the row");
                    auto [entry, fresh] = cellWidgets_.try_emplace(&item);
                    if (fresh) {
                        const ViewItem* key2 = &item;
                        entry->second.gone = item.destroyed.connect([this, key2] { cellWidgets_.erase(key2); });
                    }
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
            cell.text = m->text(static_cast<std::size_t>(key), c.modelColumn);  // user code
            cell.icon = m->icon(static_cast<std::size_t>(key), c.modelColumn);
        }
        cells.push_back(std::move(cell));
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
    item.setText(!cells.empty() ? cells.front().text : std::string());
    item.setIcon(!cells.empty() ? cells.front().icon : std::nullopt);
    item.setCells(std::move(cells));
    // The delegates' binds, last.
    for (const Col& c : cols) {
        if (!c.delegated) continue;
        Widget* w = widgetOf(c.id);
        if (!w) continue;
        const ItemDelegate d = delegateOf(c.id);
        if (d.bind) d.bind(item, *w);  // user code
    }
}

Widget* TableBody::cellWidget(const ViewItem& item, std::uint64_t column) const {
    const auto found = cellWidgets_.find(&item);
    if (found == cellWidgets_.end()) return nullptr;
    for (const auto& cw : found->second.cells)
        if (cw->column == column) return cw->widget;
    return nullptr;
}

bool TableBody::itemsHoldWidgets() const {
    if (hasItemDelegate()) return true;
    return std::any_of(table_->columns_.begin(), table_->columns_.end(),
                       [](const TableColumn& c) { return static_cast<bool>(c.delegate.create); });
}

void TableBody::columnsRestructured() {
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
    body_->dropCellWidgets();
    // The sorted column goes with the others: model order, announced last.
    const std::size_t wasSorted = sortOrder_ != SortOrder::Unsorted ? indexOfId(sortId_) : npos;
    if (sortOrder_ != SortOrder::Unsorted) {
        sortId_ = 0;
        sortOrder_ = SortOrder::Unsorted;
        body_->unsortRows();
    }
    columns_ = std::move(columns);
    ids_.clear();
    for (std::size_t i = 0; i < columns_.size(); ++i) {
        normalize(columns_[i], i);
        ids_.push_back(nextId_++);
    }
    structureChanged();
    if (wasSorted != npos) {
        std::optional<Context::DispatchGuard> guard;
        if (Context* c = context()) guard.emplace(*c);
        sortChanged.emit(wasSorted, SortOrder::Unsorted);
    }
    return *this;
}

TableView& TableView::addColumn(TableColumn column) {
    normalize(column, columns_.size());
    columns_.push_back(std::move(column));
    ids_.push_back(nextId_++);
    structureChanged();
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
    if (index >= columns_.size() || !storeWidth(index, width)) return *this;
    widthsChanged();
    emitResized(index);
    return *this;
}

TableView& TableView::setColumnVisible(std::size_t index, bool visible) {
    if (index >= columns_.size() || columns_[index].visible == visible) return *this;
    columns_[index].visible = visible;
    structureChanged();
    return *this;
}

TableView& TableView::moveColumn(std::size_t from, std::size_t to) {
    if (from >= columns_.size()) return *this;
    to = std::min(to, columns_.size() - 1);
    if (from == to) return *this;
    auto rotate = [&](auto& v) {
        if (from < to) std::rotate(v.begin() + static_cast<std::ptrdiff_t>(from),
                                   v.begin() + static_cast<std::ptrdiff_t>(from) + 1,
                                   v.begin() + static_cast<std::ptrdiff_t>(to) + 1);
        else std::rotate(v.begin() + static_cast<std::ptrdiff_t>(to), v.begin() + static_cast<std::ptrdiff_t>(from),
                         v.begin() + static_cast<std::ptrdiff_t>(from) + 1);
    };
    rotate(columns_);
    rotate(ids_);
    structureChanged();
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    columnMoved.emit(from, to);
    return *this;
}

TableView& TableView::fitColumn(std::size_t index) {
    if (index >= columns_.size()) return *this;
    const std::uint64_t id = ids_[index];
    const std::size_t modelColumn = columns_[index].modelColumn;
    const bool delegated = static_cast<bool>(columns_[index].delegate.create);
    const Style& sec = header_->sectionStyle({});
    float w = detail::measureText(*header_, sec, columns_[index].title, {}).w;
    // The materialised rows, read by the column (not by cell position, which may be stale right
    // after a move or a hide): the model's text and icon, or the row's widget for the column.
    std::vector<std::pair<const ViewItem*, ItemKey>> rows;
    for (const auto& child : body_->children()) {
        const auto* row = dynamic_cast<const ViewItem*>(child.get());
        if (row && row->index() < body_->count() && row->visible()) rows.emplace_back(row, row->key());
    }
    const std::shared_ptr<ListModel> m = body_->model_;
    for (const auto& [row, key] : rows) {
        float cw = 0;
        if (delegated) {
            if (Widget* cell = body_->cellWidget(*row, id); cell && cell->visible())
                cw = cell->measureCached({kInf, kInf}).w;
        } else if (m && key < m->rowCount()) {
            const auto r = static_cast<std::size_t>(key);
            cw = detail::measureText(*row, m->text(r, modelColumn), {}).w;  // user code
            if (m->icon(r, modelColumn)) cw += ItemView::kIconSize + kIconGap;
        }
        w = std::max(w, positiveOr0(cw));
    }
    w += positiveOr0(sec.padding.left) + positiveOr0(sec.padding.right);
    // The model may have changed the columns meanwhile: the column is found again by id.
    const std::size_t now = indexOfId(id);
    return now == npos ? *this : setColumnWidth(now, w);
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

float TableView::naturalWidth() const {
    float w = 0;
    for (const TableColumn& c : columns_)
        if (c.visible) w += c.width;
    return w;
}

void TableView::layoutColumns(float viewportW) {
    viewportW_ = positiveOr0(viewportW);
    visible_.clear();
    xs_.clear();
    ws_.clear();
    for (std::size_t i = 0; i < columns_.size(); ++i)
        if (columns_[i].visible) {
            visible_.push_back(i);
            ws_.push_back(columns_[i].width);
        }
    if (stretch_ && !ws_.empty()) {
        float others = 0;
        for (std::size_t v = 0; v + 1 < ws_.size(); ++v) others += ws_[v];
        ws_.back() = std::max(ws_.back(), viewportW_ - others);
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

Size TableView::measure(Size available) {
    const Size h = header_->visible() ? header_->measureCached({available.w, kInf}) : Size{0, 0};
    const float rest = std::isfinite(available.h) ? std::max(0.f, available.h - h.h) : available.h;
    const Size b = body_->visible() ? body_->measureCached({available.w, rest}) : Size{0, 0};
    return {std::max(h.w, b.w), h.h + b.h};
}

void TableView::arrange(Rect r) {
    Widget::arrange(r);
    // No user code: the columns are laid out for the body's content viewport (its width less a
    // scrollbar gutter's room), then both are placed.
    const float hh = header_->visible() ? std::min(positiveOr0(r.h), header_->measureCached({r.w, kInf}).h) : 0.f;
    const Rect bodyBox{r.x, r.y + hh, r.w, std::max(0.f, r.h - hh)};
    layoutColumns(body_->visible() ? body_->contentViewportFor({bodyBox.w, bodyBox.h}).w : r.w);
    header_->arrangeCached({r.x, r.y, r.w, hh});
    body_->arrangeCached(bodyBox);
}

}  // namespace wb
