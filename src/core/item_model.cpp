#include "widgetbox/item_model.hpp"

#include <algorithm>
#include <stdexcept>
#include <typeinfo>
#include <unordered_set>
#include <utility>

#include "list_edit.hpp"

namespace wb {

using detail::kNotEditable;

std::string ListModel::text(std::size_t, std::size_t) const { return {}; }
void ListModel::textInto(std::size_t row, std::size_t column, std::string& out) const { out = text(row, column); }
std::optional<Icon> ListModel::icon(std::size_t, std::size_t) const { return std::nullopt; }
bool ListModel::canEdit(std::size_t, std::size_t) const { return false; }
std::optional<std::string> ListModel::editText(std::size_t, std::size_t) const { return std::nullopt; }
std::optional<std::string> ListModel::commitEdit(std::size_t, std::size_t, std::string) { return kNotEditable; }
bool ListModel::enabled(std::size_t) const { return true; }

StringListModel::StringListModel(std::vector<std::string> rows) : rows_(std::move(rows)) {}

std::string StringListModel::text(std::size_t row, std::size_t column) const {
    return column == 0 && row < rows_.size() ? rows_[row] : std::string{};
}

void StringListModel::textInto(std::size_t row, std::size_t column, std::string& out) const {
    // A subclass may answer another text, and not know of this.
    if (typeid(*this) != typeid(StringListModel)) out = text(row, column);
    else if (column == 0 && row < rows_.size()) out.assign(rows_[row]);
    else out.clear();
}

bool StringListModel::canEdit(std::size_t row, std::size_t column) const { return column == 0 && row < rows_.size(); }

std::optional<std::string> StringListModel::commitEdit(std::size_t row, std::size_t column, std::string text) {
    if (!StringListModel::canEdit(row, column)) return kNotEditable;
    set(row, std::move(text));
    return std::nullopt;
}

void StringListModel::setRows(std::vector<std::string> rows) {
    rows_ = std::move(rows);
    disabled_.clear();
    ++*renumbered_;
    reset.emit();
}

void StringListModel::insert(std::size_t row, std::string text) {
    row = std::min(row, rows_.size());
    const auto at = static_cast<std::ptrdiff_t>(row);
    rows_.insert(rows_.begin() + at, std::move(text));
    if (!disabled_.empty()) {
        try {
            disabled_.insert(disabled_.begin() + at, false);
        } catch (...) {
            rows_.erase(rows_.begin() + at);
            throw;
        }
    }
    ++*renumbered_;
    rowsInserted.emit(row, 1);
}

void StringListModel::remove(std::size_t row, std::size_t count) {
    if (row >= rows_.size() || count == 0) return;
    count = std::min(count, rows_.size() - row);
    const auto b = rows_.begin() + static_cast<std::ptrdiff_t>(row);
    rows_.erase(b, b + static_cast<std::ptrdiff_t>(count));
    if (!disabled_.empty()) {
        const auto d = disabled_.begin() + static_cast<std::ptrdiff_t>(row);
        disabled_.erase(d, d + static_cast<std::ptrdiff_t>(count));
    }
    ++*renumbered_;
    rowsRemoved.emit(row, count);
}

void StringListModel::move(std::size_t first, std::size_t count, std::size_t to) {
    if (first >= rows_.size() || count == 0) return;
    count = std::min(count, rows_.size() - first);
    to = std::min(to, rows_.size() - count);
    if (to == first) return;
    const auto rotate = [&](auto& v) {
        const auto at = [&v](std::size_t i) { return v.begin() + static_cast<std::ptrdiff_t>(i); };
        if (to > first) std::rotate(at(first), at(first + count), at(to + count));
        else std::rotate(at(to), at(first), at(first + count));
    };
    rotate(rows_);
    if (!disabled_.empty()) rotate(disabled_);
    ++*renumbered_;
    rowsMoved.emit(first, count, to);
}

void StringListModel::moveRows(std::span<const ItemKey> rows, std::size_t gap) {
    gap = std::min(gap, rows_.size());
    // A copy: `rows` may be a view's own list, which follows the moves.
    std::vector<std::size_t> sorted;
    sorted.reserve(rows.size());
    for (ItemKey k : rows)
        if (k < rows_.size()) sorted.push_back(static_cast<std::size_t>(k));
    std::ranges::sort(sorted);
    const auto repeats = std::ranges::unique(sorted);
    sorted.erase(repeats.begin(), repeats.end());

    struct Step {
        std::size_t first, count, to;
    };
    // The rows above the gap go down to it, the nearest block first, and those below come up, so no
    // step gives a row that is still to move another number.
    std::vector<Step> steps;
    const auto split = std::ranges::lower_bound(sorted, gap);
    std::size_t end = gap;
    for (auto last = split; last != sorted.begin();) {
        auto first = last - 1;
        while (first != sorted.begin() && *(first - 1) + 1 == *first) --first;
        const auto count = static_cast<std::size_t>(last - first);
        end -= count;
        steps.push_back({*first, count, end});
        last = first;
    }
    std::size_t start = gap;
    for (auto first = split; first != sorted.end();) {
        auto last = first + 1;
        while (last != sorted.end() && *(last - 1) + 1 == *last) ++last;
        const auto count = static_cast<std::size_t>(last - first);
        steps.push_back({*first, count, start});
        start += count;
        first = last;
    }

    const std::weak_ptr<const std::uint64_t> watch = renumbered_;
    std::uint64_t expected = *renumbered_;
    for (const Step& s : steps) {
        if (s.first == s.to) continue;
        move(s.first, s.count, s.to);  // user code
        const auto now = watch.lock();
        if (!now || *now != ++expected) return;  // the model is gone, or its rows were renumbered
    }
}

void StringListModel::set(std::size_t row, std::string text) {
    if (row >= rows_.size()) throw std::out_of_range("StringListModel::set: no such row");
    rows_[row] = std::move(text);
    rowsChanged.emit(row, 1);
}

bool StringListModel::enabled(std::size_t row) const { return row >= disabled_.size() || !disabled_[row]; }

StringListModel& StringListModel::setEnabled(std::size_t row, bool on) {
    if (row >= rows_.size()) throw std::out_of_range("StringListModel::setEnabled: no such row");
    if (StringListModel::enabled(row) == on) return *this;
    if (disabled_.empty()) disabled_.resize(rows_.size());
    disabled_[row] = !on;
    rowsChanged.emit(row, 1);
    return *this;
}

const std::string& StringListModel::at(std::size_t row) const {
    if (row >= rows_.size()) throw std::out_of_range("StringListModel::at: no such row");
    return rows_[row];
}

std::string TreeModel::text(ItemKey, std::size_t) const { return {}; }
void TreeModel::textInto(ItemKey item, std::size_t column, std::string& out) const { out = text(item, column); }
std::optional<Icon> TreeModel::icon(ItemKey, std::size_t) const { return std::nullopt; }
bool TreeModel::canEdit(ItemKey, std::size_t) const { return false; }
std::optional<std::string> TreeModel::editText(ItemKey, std::size_t) const { return std::nullopt; }
std::optional<std::string> TreeModel::commitEdit(ItemKey, std::size_t, std::string) { return kNotEditable; }
bool TreeModel::enabled(ItemKey) const { return true; }

void TreeStore::attach(ItemKey item, ItemKey parent, std::size_t index) {
    Node& p = nodes_.at(parent);
    index = std::min(index, p.children.size());
    const bool append = index == p.children.size();
    p.children.insert(p.children.begin() + static_cast<std::ptrdiff_t>(index), item);
    Node& n = nodes_.at(item);
    n.parent = parent;
    n.index = index;
    if (append && p.validPrefix == index) {
        p.validPrefix = index + 1;
    } else {
        p.validPrefix = std::min(p.validPrefix, index);
        // The new node is valid only if it falls inside the valid prefix, which it cannot now.
    }
}

void TreeStore::detach(ItemKey item) {
    Node& n = nodes_.at(item);
    const std::size_t idx = indexIn(item);
    Node& p = nodes_.at(n.parent);
    p.children.erase(p.children.begin() + static_cast<std::ptrdiff_t>(idx));
    p.validPrefix = std::min(p.validPrefix, idx);
    n.parent = kRootItem;
    n.index = 0;
}

void TreeStore::eraseSubtree(ItemKey item) {
    detach(item);
    std::vector<ItemKey> stack{item};
    while (!stack.empty()) {
        const ItemKey k = stack.back();
        stack.pop_back();
        auto it = nodes_.find(k);
        stack.insert(stack.end(), it->second.children.begin(), it->second.children.end());
        nodes_.erase(it);
    }
}

ItemKey TreeStore::add(ItemKey parent, std::string text, std::optional<Icon> icon,
                       std::size_t index) {
    if (!nodes_.contains(parent)) throw std::invalid_argument("TreeStore::add: unknown parent");
    const ItemKey id = next_++;
    Node n;
    n.text = std::move(text);
    n.icon = icon;
    nodes_.emplace(id, std::move(n));
    try {
        attach(id, parent, index);
    } catch (...) {
        nodes_.erase(id);
        throw;
    }
    childrenInserted.emit(parent, indexIn(id), 1);
    return id;
}

void TreeStore::remove(ItemKey item) {
    if (!contains(item)) return;
    const ItemKey parent = nodes_.at(item).parent;
    const std::size_t idx = indexIn(item);
    eraseSubtree(item);
    childrenRemoved.emit(parent, idx, 1);
}

bool TreeStore::move(ItemKey item, ItemKey newParent, std::size_t index) {
    if (!contains(item) || !nodes_.contains(newParent)) return false;
    for (ItemKey a = newParent; a != kRootItem; a = nodes_.at(a).parent) {
        if (a == item) return false;
    }
    const ItemKey oldParent = nodes_.at(item).parent;
    const std::size_t oldIndex = indexIn(item);
    // The only allocation, before anything changes: the insertion below cannot throw.
    std::vector<ItemKey>& to = nodes_.at(newParent).children;
    // Grown geometrically, so appending moves into one parent stay amortised O(1).
    if (to.size() == to.capacity()) to.reserve(std::max<std::size_t>(4, to.size() * 2));
    detach(item);
    attach(item, newParent, index);
    const std::size_t newIndex = indexIn(item);
    if (newParent == oldParent && newIndex == oldIndex) return true;  // already there
    childMoved.emit(oldParent, oldIndex, newParent, newIndex);
    return true;
}

bool TreeStore::moveItems(std::span<const ItemKey> items, ItemKey newParent, std::size_t index) {
    if (!nodes_.contains(newParent)) return false;
    std::unordered_set<ItemKey> listed;
    for (ItemKey k : items)
        if (contains(k)) listed.insert(k);
    // Whether `item` or something above it is listed.
    const auto inListed = [&](ItemKey item) {
        for (ItemKey a = item; a != kRootItem; a = nodes_.at(a).parent)
            if (listed.contains(a)) return true;
        return false;
    };
    if (inListed(newParent)) return false;

    // The items that move, sorted into tree order by their places from the root down.
    struct Item {
        std::vector<std::size_t> path;
        ItemKey key;
    };
    std::vector<Item> moving;
    for (ItemKey k : listed) {
        if (inListed(nodes_.at(k).parent)) continue;  // goes with that one
        Item item{{}, k};
        for (ItemKey a = k; a != kRootItem; a = nodes_.at(a).parent) item.path.push_back(indexIn(a));
        std::ranges::reverse(item.path);
        moving.push_back(std::move(item));
    }
    if (moving.empty()) return true;
    std::ranges::sort(moving, {}, &Item::path);

    // What the next item goes before: the last of these still under newParent, else the end.
    std::vector<ItemKey> anchors;
    anchors.reserve(moving.size() + 1);
    std::vector<ItemKey>& children = nodes_.at(newParent).children;
    for (std::size_t i = index; i < children.size(); ++i) {
        if (listed.contains(children[i])) continue;
        anchors.push_back(children[i]);
        break;
    }
    // Room for all of them now, so running out of memory here moves nothing.
    const std::size_t room = children.size() + moving.size();
    if (room > children.capacity()) children.reserve(std::max(room, children.size() * 2));

    const std::weak_ptr<const bool> alive = alive_;
    for (std::size_t i = moving.size(); i-- > 0;) {
        const ItemKey item = moving[i].key;
        while (!anchors.empty() && parentOf(anchors.back()) != newParent) anchors.pop_back();
        std::size_t at = anchors.empty() ? childCount(newParent) : indexIn(anchors.back());
        // move() counts the index after the item left its old place.
        if (parentOf(item) == newParent && indexIn(item) < at) --at;
        const bool moved = move(item, newParent, at);  // user code
        if (alive.expired()) return true;
        if (moved) anchors.push_back(item);
    }
    return true;
}

void TreeStore::setText(ItemKey item, std::string text) {
    if (!contains(item)) return;
    nodes_.at(item).text = std::move(text);
    itemChanged.emit(item);
}

void TreeStore::setIcon(ItemKey item, std::optional<Icon> icon) {
    if (!contains(item)) return;
    nodes_.at(item).icon = icon;
    itemChanged.emit(item);
}

void TreeStore::setEnabled(ItemKey item, bool on) {
    if (!contains(item) || TreeStore::enabled(item) == on) return;
    nodes_.at(item).enabled = on;
    itemChanged.emit(item);
}

bool TreeStore::enabled(ItemKey item) const {
    const auto it = nodes_.find(item);
    return it == nodes_.end() || it->second.enabled;
}

std::optional<bool> TreeStore::hasItem(ItemKey key) const { return key == kRootItem || contains(key); }

bool TreeStore::contains(ItemKey item) const { return item != kRootItem && nodes_.contains(item); }

std::optional<ItemKey> TreeStore::parentOf(ItemKey item) const {
    if (!contains(item)) return std::nullopt;
    return nodes_.at(item).parent;
}

std::optional<std::size_t> TreeStore::indexOf(ItemKey item) const {
    if (!contains(item)) return std::nullopt;
    return indexIn(item);
}

std::size_t TreeStore::indexIn(ItemKey item) const {
    const Node& n = nodes_.at(item);
    const Node& p = nodes_.at(n.parent);
    if (n.index >= p.validPrefix) {
        for (std::size_t i = p.validPrefix; i < p.children.size(); ++i) {
            nodes_.at(p.children[i]).index = i;
            ++renumbered_;
        }
        p.validPrefix = p.children.size();
    }
    return n.index;
}

std::size_t TreeStore::childCount(ItemKey parent) const {
    auto it = nodes_.find(parent);
    return it == nodes_.end() ? 0 : it->second.children.size();
}

ItemKey TreeStore::child(ItemKey parent, std::size_t index) const {
    auto it = nodes_.find(parent);
    if (it == nodes_.end() || index >= it->second.children.size()) return kRootItem;
    return it->second.children[index];
}

std::string TreeStore::text(ItemKey item, std::size_t column) const {
    return column == 0 && contains(item) ? nodes_.at(item).text : std::string{};
}

void TreeStore::textInto(ItemKey item, std::size_t column, std::string& out) const {
    if (typeid(*this) != typeid(TreeStore)) {  // as StringListModel's
        out = text(item, column);
        return;
    }
    const auto it = column == 0 && item != kRootItem ? nodes_.find(item) : nodes_.end();
    if (it != nodes_.end()) out.assign(it->second.text);
    else out.clear();
}

std::optional<Icon> TreeStore::icon(ItemKey item, std::size_t column) const {
    return column == 0 && contains(item) ? nodes_.at(item).icon : std::nullopt;
}

bool TreeStore::canEdit(ItemKey item, std::size_t column) const { return column == 0 && contains(item); }

std::optional<std::string> TreeStore::commitEdit(ItemKey item, std::size_t column, std::string text) {
    if (!TreeStore::canEdit(item, column)) return kNotEditable;
    setText(item, std::move(text));
    return std::nullopt;
}

}  // namespace wb
