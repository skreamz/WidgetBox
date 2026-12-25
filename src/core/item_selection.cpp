#include "widgetbox/item_selection.hpp"

#include <algorithm>
#include <limits>
#include <utility>

#include "block_move.hpp"

namespace wb {

namespace {

constexpr ItemKey kMax = std::numeric_limits<ItemKey>::max();

// Appends r to a sorted list, merging with the last range when overlapping or adjacent.
void pushMerged(std::vector<ItemSelection::Range>& out, ItemSelection::Range r) {
    if (!out.empty() && (r.first == 0 || out.back().last >= r.first - 1)) {
        out.back().last = std::max(out.back().last, r.last);
    } else {
        out.push_back(r);
    }
}

}  // namespace

bool ItemSelection::contains(ItemKey key) const {
    // First range whose last >= key.
    auto it = std::lower_bound(ranges_.begin(), ranges_.end(), key,
                               [](const Range& r, ItemKey k) { return r.last < k; });
    return it != ranges_.end() && it->first <= key;
}

std::uint64_t ItemSelection::count() const {
    std::uint64_t n = 0;
    for (const Range& r : ranges_) {
        const std::uint64_t len = r.last - r.first;  // count - 1
        if (len == kMax || n > kMax - 1 - len) return kMax;
        n += len + 1;
    }
    return n;
}

void ItemSelection::add(ItemKey first, ItemKey last) {
    if (first > last) std::swap(first, last);
    // Ranges that overlap or touch [first, last]: last range key >= first - 1, first <= last + 1.
    const ItemKey lo = first == 0 ? 0 : first - 1;
    auto b = std::lower_bound(ranges_.begin(), ranges_.end(), lo,
                              [](const Range& r, ItemKey k) { return r.last < k; });
    auto e = b;
    while (e != ranges_.end() && (last == kMax || e->first <= last + 1)) {
        first = std::min(first, e->first);
        last = std::max(last, e->last);
        ++e;
    }
    if (b == e) {
        ranges_.insert(b, Range{first, last});
    } else {
        *b = Range{first, last};
        ranges_.erase(b + 1, e);
    }
}

void ItemSelection::add(std::span<const ItemKey> keys) {
    if (keys.empty()) return;
    std::vector<ItemKey> sorted(keys.begin(), keys.end());
    std::sort(sorted.begin(), sorted.end());
    std::vector<Range> runs;
    for (ItemKey k : sorted) pushMerged(runs, Range{k, k});
    std::vector<Range> out;
    out.reserve(ranges_.size() + runs.size());
    std::size_t i = 0, j = 0;
    while (i < ranges_.size() || j < runs.size()) {
        if (j == runs.size() || (i < ranges_.size() && ranges_[i].first <= runs[j].first)) {
            pushMerged(out, ranges_[i++]);
        } else {
            pushMerged(out, runs[j++]);
        }
    }
    ranges_ = std::move(out);
}

void ItemSelection::remove(ItemKey first, ItemKey last) {
    if (first > last) std::swap(first, last);
    auto b = std::lower_bound(ranges_.begin(), ranges_.end(), first,
                              [](const Range& r, ItemKey k) { return r.last < k; });
    auto e = b;
    while (e != ranges_.end() && e->first <= last) ++e;
    if (b == e) return;
    Range left{0, 0}, right{0, 0};
    const bool hasLeft = b->first < first;
    const bool hasRight = (e - 1)->last > last;
    if (hasLeft) left = Range{b->first, first - 1};
    if (hasRight) right = Range{last + 1, (e - 1)->last};
    auto pos = ranges_.erase(b, e);
    if (hasRight) pos = ranges_.insert(pos, right);
    if (hasLeft) ranges_.insert(pos, left);
}

void ItemSelection::toggle(ItemKey key) {
    if (contains(key)) {
        remove(key, key);
    } else {
        add(key, key);
    }
}

void ItemSelection::shiftInserted(ItemKey first, std::uint64_t count) {
    if (count == 0 || ranges_.empty()) return;
    std::vector<Range> out;
    out.reserve(ranges_.size() + 1);
    for (const Range& r : ranges_) {
        if (r.last < first) {
            out.push_back(r);
            continue;
        }
        if (r.first < first) out.push_back(Range{r.first, first - 1});
        const ItemKey lo = std::max(r.first, first);
        if (lo > kMax - count) continue;  // pushed past the key space
        const ItemKey hi = r.last > kMax - count ? kMax : r.last + count;
        out.push_back(Range{lo + count, hi});
    }
    ranges_ = std::move(out);
}

void ItemSelection::shiftRemoved(ItemKey first, std::uint64_t count) {
    if (count == 0 || ranges_.empty()) return;
    const ItemKey end = count - 1 > kMax - first ? kMax : first + (count - 1);  // inclusive
    std::vector<Range> out;
    out.reserve(ranges_.size());
    for (const Range& r : ranges_) {
        if (r.last < first) {
            pushMerged(out, r);
            continue;
        }
        if (r.first < first) pushMerged(out, Range{r.first, first - 1});
        if (r.last > end) {
            const ItemKey lo = std::max(r.first, end + 1);  // end < r.last <= kMax
            pushMerged(out, Range{lo - count, r.last - count});
        }
    }
    ranges_ = std::move(out);
}

void ItemSelection::moveKeys(ItemKey first, std::uint64_t count, ItemKey to) {
    const detail::BlockMove move(first, count, to);
    if (move.changesNothing() || ranges_.empty()) return;
    // The move swaps two neighbouring runs of keys, [lo, mid) and [mid, hi]; each run keeps its
    // order, so its ranges stay ranges.
    const ItemKey lo = std::min(move.first, move.to);
    const ItemKey hi = std::max(move.first, move.to) + (move.count - 1);
    const ItemKey mid = move.to > move.first ? move.first + move.count : move.first;
    std::vector<Range> out;
    out.reserve(ranges_.size() + 3);
    auto take = [&](ItemKey a, ItemKey b) {  // the keys of [a, b], at their new places
        for (const Range& r : ranges_) {
            const ItemKey x = std::max(r.first, a), y = std::min(r.last, b);
            if (x <= y) pushMerged(out, Range{move(x), move(y)});
        }
    };
    if (lo > 0) take(0, lo - 1);
    take(mid, hi);
    take(lo, mid - 1);
    if (hi < kMax) take(hi + 1, kMax);
    ranges_ = std::move(out);
}

}  // namespace wb
