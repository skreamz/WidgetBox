#include "widgetbox/item_model.hpp"

#include <algorithm>
#include <exception>
#include <stdexcept>
#include <utility>

namespace wb {

std::string ListModel::text(std::size_t, std::size_t) const { return {}; }
std::optional<Icon> ListModel::icon(std::size_t, std::size_t) const { return std::nullopt; }

StringListModel::StringListModel(std::vector<std::string> rows) : rows_(std::move(rows)) {}

std::string StringListModel::text(std::size_t row, std::size_t column) const {
    return column == 0 && row < rows_.size() ? rows_[row] : std::string{};
}

void StringListModel::setRows(std::vector<std::string> rows) {
    rows_ = std::move(rows);
    reset.emit();
}

void StringListModel::insert(std::size_t row, std::string text) {
    row = std::min(row, rows_.size());
    rows_.insert(rows_.begin() + static_cast<std::ptrdiff_t>(row), std::move(text));
    rowsInserted.emit(row, 1);
}

void StringListModel::remove(std::size_t row, std::size_t count) {
    if (row >= rows_.size() || count == 0) return;
    count = std::min(count, rows_.size() - row);
    const auto b = rows_.begin() + static_cast<std::ptrdiff_t>(row);
    rows_.erase(b, b + static_cast<std::ptrdiff_t>(count));
    rowsRemoved.emit(row, count);
}

void StringListModel::set(std::size_t row, std::string text) {
    if (row >= rows_.size()) throw std::out_of_range("StringListModel::set: no such row");
    rows_[row] = std::move(text);
    rowsChanged.emit(row, 1);
}

const std::string& StringListModel::at(std::size_t row) const {
    if (row >= rows_.size()) throw std::out_of_range("StringListModel::at: no such row");
    return rows_[row];
}

std::string TreeModel::text(ItemKey, std::size_t) const { return {}; }
std::optional<Icon> TreeModel::icon(ItemKey, std::size_t) const { return std::nullopt; }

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
    if (n.detached) return;
    const std::size_t idx = indexOf(item);
    Node& p = nodes_.at(n.parent);
    p.children.erase(p.children.begin() + static_cast<std::ptrdiff_t>(idx));
    p.validPrefix = std::min(p.validPrefix, idx);
    n.parent = kRootItem;
    n.index = 0;
    n.detached = true;
}

bool TreeStore::isLive(ItemKey item) const {
    for (ItemKey k = item;;) {
        const Node& n = nodes_.at(k);
        if (n.detached) return false;
        if (n.parent == kRootItem) return true;
        k = n.parent;
    }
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
    // A node added under a detached item is not in the visible tree: nothing to signal.
    if (isLive(id)) childrenInserted.emit(parent, indexOf(id), 1);
    return id;
}

void TreeStore::remove(ItemKey item) {
    if (!contains(item)) return;
    const bool live = isLive(item);
    const ItemKey parent = nodes_.at(item).parent;
    const std::size_t idx = live ? indexOf(item) : 0;
    eraseSubtree(item);
    if (live) childrenRemoved.emit(parent, idx, 1);
}

bool TreeStore::move(ItemKey item, ItemKey newParent, std::size_t index) {
    if (!contains(item) || !nodes_.contains(newParent) || nodes_.at(item).detached) return false;
    for (ItemKey a = newParent; a != kRootItem; a = nodes_.at(a).parent) {
        if (a == item) return false;
    }
    if (newParent != kRootItem && !isLive(newParent)) return false;
    const ItemKey oldParent = nodes_.at(item).parent;
    const std::size_t oldIndex = indexOf(item);
    detach(item);
    std::exception_ptr err;
    try {
        childrenRemoved.emit(oldParent, oldIndex, 1);
    } catch (...) {
        err = std::current_exception();
    }
    // Handlers may have removed the item or the target, or moved the target into the item.
    bool ok = nodes_.contains(item) && nodes_.at(item).detached && nodes_.contains(newParent);
    for (ItemKey a = ok ? newParent : kRootItem; a != kRootItem; a = nodes_.at(a).parent) {
        if (a == item) ok = false;
    }
    if (ok && newParent != kRootItem && !isLive(newParent)) ok = false;
    if (!ok) {
        if (nodes_.contains(item) && nodes_.at(item).detached) eraseSubtree(item);
        if (err) std::rethrow_exception(err);
        return false;
    }
    nodes_.at(item).detached = false;
    attach(item, newParent, index);
    if (err) std::rethrow_exception(err);
    childrenInserted.emit(newParent, indexOf(item), 1);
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

bool TreeStore::contains(ItemKey item) const { return item != kRootItem && nodes_.contains(item); }

ItemKey TreeStore::parentOf(ItemKey item) const {
    return contains(item) ? nodes_.at(item).parent : kRootItem;
}

std::size_t TreeStore::indexOf(ItemKey item) const {
    if (!contains(item)) return 0;
    const Node& n = nodes_.at(item);
    if (n.detached) return 0;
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

std::optional<Icon> TreeStore::icon(ItemKey item, std::size_t column) const {
    return column == 0 && contains(item) ? nodes_.at(item).icon : std::nullopt;
}

}  // namespace wb
