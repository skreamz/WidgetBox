#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "widgetbox/item_model.hpp"

namespace wb {

/// @addtogroup editor
/// @{

/// `NoSelection` (not `None`): X11 defines a `None` macro.
enum class SelectionMode { NoSelection, Single, Multi };

/// A set of ItemKeys stored as sorted, disjoint, non-adjacent, inclusive ranges, so selecting
/// 100000 contiguous rows is one range and contains() is O(log ranges).
///
/// Range arguments are normalised: add(first, last) and remove(first, last) with first > last
/// treat the two keys as swapped. Keys are the full uint64_t range; arithmetic never wraps (see
/// shiftInserted and count()).
class ItemSelection {
public:
    /// A run of selected keys, first to last inclusive (first <= last).
    struct Range {
        ItemKey first, last;  ///< inclusive
        friend bool operator==(const Range&, const Range&) = default;
    };

    bool contains(ItemKey key) const;  ///< O(log ranges)
    bool empty() const { return ranges_.empty(); }
    /// The number of selected keys; saturates at UINT64_MAX (the full key space holds 2^64).
    std::uint64_t count() const;
    std::span<const Range> ranges() const { return ranges_; }

    void add(ItemKey first, ItemKey last);
    /// Sorts and merges: O(n log n) for n keys. Duplicates are fine.
    void add(std::span<const ItemKey> keys);
    void remove(ItemKey first, ItemKey last);
    void toggle(ItemKey key);
    void clear() { ranges_.clear(); }

    /// Keys >= first move up by count (a range holding first is split). Keys that would pass
    /// UINT64_MAX are dropped.
    void shiftInserted(ItemKey first, std::uint64_t count);
    /// Drops the keys [first, first + count) and moves later keys down by count; ranges that
    /// become adjacent merge. The removed span is clamped at UINT64_MAX.
    void shiftRemoved(ItemKey first, std::uint64_t count);
    /// The keys [first, first + count) move as a block so that `first` becomes `to`, counted
    /// after the block left its old place; the keys between the two places close the gap. No key
    /// is dropped: the block and `to` are clamped to the key space. O(ranges).
    void moveKeys(ItemKey first, std::uint64_t count, ItemKey to);

    friend bool operator==(const ItemSelection&, const ItemSelection&) = default;

private:
    std::vector<Range> ranges_;
};

/// @}

}  // namespace wb
