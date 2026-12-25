#pragma once
// Where a key goes when a block of rows moves (not installed).
#include <algorithm>
#include <cstdint>
#include <limits>

#include "widgetbox/item_model.hpp"

namespace wb::detail {

// The keys [first, first + count) become [to, to + count); the others close the gap the block
// left, then make room at `to`. The one mapping behind the selection, the views' remembered
// keys and a table's permutation. The block and `to` are clamped to the key space, so no key
// wraps or is lost.
struct BlockMove {
    ItemKey first;
    std::uint64_t count;
    ItemKey to;

    BlockMove(ItemKey f, std::uint64_t n, ItemKey t) : first(f), count(n), to(t) {
        constexpr ItemKey kMax = std::numeric_limits<ItemKey>::max();
        if (count == 0) return;
        if (count - 1 > kMax - first) count = kMax - first + 1;
        to = std::min(to, kMax - (count - 1));
    }
    bool changesNothing() const { return count == 0 || to == first; }
    ItemKey operator()(ItemKey k) const {
        if (k >= first && k - first < count) return to + (k - first);
        if (k >= first) k -= count;
        return k >= to ? k + count : k;
    }
};

}  // namespace wb::detail
