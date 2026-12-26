// RowHeights and ItemHeights: see row_heights.hpp.
#include "row_heights.hpp"

#include <algorithm>
#include <bit>
#include <cstdint>
#include <utility>

namespace wb::detail {

namespace {
std::ptrdiff_t at(std::size_t i) { return static_cast<std::ptrdiff_t>(i); }

// Which rows kept their order: those in one of the heaviest chains of rows that are in the same
// order before and after. A row the change named weighs less than one it did not, however many it
// named, so what moved is told from what it moved past. `same`: all of them did.
std::vector<bool> keptOrder(const std::vector<ItemHeights::Row>& rows, const std::vector<std::size_t>& now, bool& same) {
    constexpr std::size_t kNone = ItemHeights::kNone;
    std::vector<bool> kept(rows.size());
    std::size_t last = 0, count = 0;
    same = true;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        kept[i] = now[i] != kNone;
        if (!kept[i]) continue;
        same = same && now[i] >= last;
        last = now[i];
        count = std::max(count, now[i] + 1);
    }
    if (same) return kept;
    const auto weight = [&](std::size_t i) { return rows[i].named ? std::uint64_t{1} : std::uint64_t{rows.size()} + 1; };
    // The heaviest chain that ends at each row, and that starts at it: a tree of prefix maxima
    // over the new places.
    std::vector<std::uint64_t> best(count + 1), ends(rows.size());
    const auto chain = [&](std::size_t place, std::uint64_t own) {
        std::uint64_t w = 0;
        for (std::size_t k = place; k > 0; k &= k - 1) w = std::max(w, best[k]);
        w += own;
        for (std::size_t k = place + 1; k < best.size(); k += k & (~k + 1)) best[k] = std::max(best[k], w);
        return w;
    };
    std::uint64_t heaviest = 0;
    for (std::size_t i = 0; i < rows.size(); ++i)
        if (kept[i]) heaviest = std::max(heaviest, ends[i] = chain(now[i], weight(i)));
    std::fill(best.begin(), best.end(), std::uint64_t{0});
    for (std::size_t i = rows.size(); i-- > 0;)
        if (kept[i]) kept[i] = ends[i] + chain(count - 1 - now[i], weight(i)) - weight(i) == heaviest;
    return kept;
}

}  // namespace

void RowHeights::reset(std::size_t n, float height) {
    heights_.assign(n, height);
    built_ = false;
}

void RowHeights::assign(std::vector<float> heights) {
    heights_ = std::move(heights);
    built_ = false;
}

void RowHeights::insert(std::size_t first, std::size_t n, float height) {
    heights_.insert(heights_.begin() + at(first), n, height);
    built_ = false;
}

void RowHeights::remove(std::size_t first, std::size_t n) {
    heights_.erase(heights_.begin() + at(first), heights_.begin() + at(first + n));
    built_ = false;
}

void RowHeights::move(std::size_t first, std::size_t n, std::size_t to) {
    const auto b = heights_.begin();
    if (to < first) std::rotate(b + at(to), b + at(first), b + at(first + n));
    else std::rotate(b + at(first), b + at(first + n), b + at(to + n));
    built_ = false;
}

void RowHeights::set(std::size_t i, float height) {
    const double d = static_cast<double>(height) - static_cast<double>(heights_[i]);
    heights_[i] = height;
    if (!built_) return;
    for (std::size_t k = i + 1; k < sums_.size(); k += k & (~k + 1)) sums_[k] += d;
}

void RowHeights::build() const {
    if (built_) return;
    sums_.assign(heights_.size() + 1, 0.0);
    for (std::size_t k = 1; k < sums_.size(); ++k) {
        sums_[k] += static_cast<double>(heights_[k - 1]);
        if (const std::size_t up = k + (k & (~k + 1)); up < sums_.size()) sums_[up] += sums_[k];
    }
    built_ = true;
}

double RowHeights::offset(std::size_t i) const {
    build();
    double sum = 0;
    for (std::size_t k = std::min(i, size()); k > 0; k &= k - 1) sum += sums_[k];
    return sum;
}

std::size_t RowHeights::indexAt(double y) const {
    if (!(y > 0)) return 0;
    build();
    // The most rows whose sum is at most y.
    std::size_t row = 0;
    for (std::size_t step = std::bit_floor(size()); step > 0; step /= 2)
        if (row + step <= size() && sums_[row + step] <= y) {
            row += step;
            y -= sums_[row];
        }
    return row;
}

std::size_t ItemHeights::nextDue(std::size_t i) const {
    if (due == 0) return kNone;
    for (; i < rows.size(); ++i)
        if (rows[i].due) return i;
    return kNone;
}

void ItemHeights::anchorTo(double y) {
    anchor->open = false;
    anchor->before = 0;
    anchor->row = kNone;
    anchor->into = std::max(y, 0.0);
    if (!(y > 0)) return;
    const std::size_t row = index.indexAt(y + kEdge);
    if (row >= index.size()) return;
    anchor->row = row;
    anchor->into = y - index.offset(row);
}

void ItemHeights::setDue(std::size_t i) {
    if (measure) {
        rows[i].measuredIn = 0;
        ++measure->changes;
        return;
    }
    if (rows[i].due) return;
    rows[i].due = true;
    ++due;
}

double ItemHeights::anchorOffset() const {
    if (!anchor) return 0;
    if (anchor->row == kNone) return anchor->into;
    if (anchor->open) return index.offset(anchor->row);
    const double h = anchor->row < index.size() ? static_cast<double>(index.height(anchor->row)) : 0.0;
    return index.offset(anchor->row) + std::min(anchor->into, h);
}

void ItemHeights::holdOffset(double offset) {
    if (!anchor || anchor->row == kNone) return;
    anchor->at += offset - anchor->seen;
    anchor->row = kNone;
    anchor->into = anchor->seen = offset;
    anchor->open = false;
    anchor->before = 0;
}

void ItemHeights::reorderAnchor(const std::vector<Row>& old, const RowHeights& was, const std::vector<std::size_t>& now,
                                double offset, double view) {
    if (!anchor || anchor->row == kNone) return;
    Anchor& a = *anchor;
    bool same = true;
    const std::vector<bool> stayed = keptOrder(old, now, same);
    if (a.open && !same) {
        a.into = 0;  // the row after the place started the view
        a.open = false;
        a.before = 0;
    }
    std::size_t row = a.row;
    if (a.open || now[row] == kNone) {
        // The place of the removed rows is before the next row that kept its order.
        for (std::size_t i = row; i > 0 && now[i - 1] == kNone; --i) ++a.before;
        while (row < old.size() && !stayed[row]) ++row;
        if (row >= old.size()) {
            holdOffset(offset);
            return;
        }
        a.open = true;
        a.row = now[row];
        // The new rows there.
        std::vector<bool> known(a.row);
        for (const std::size_t i : now)
            if (i < a.row) known[i] = true;
        std::size_t added = 0;
        while (added < a.row && !known[a.row - 1 - added]) ++added;
        if (added > a.before) {
            a.row -= added - a.before;
            a.open = false;
            a.before = 0;
        } else {
            a.before -= added;
        }
        return;
    }
    if (!stayed[row]) {
        const double top = was.offset(row) + std::min(a.into, static_cast<double>(was.height(row)));
        do ++row;
        while (row < old.size() && !stayed[row]);
        // Only a row that shows takes over.
        if (row >= old.size() || was.offset(row) >= top + view) {
            holdOffset(offset);
            return;
        }
        a.into = top - was.offset(row);
    }
    a.row = now[row];
}

}  // namespace wb::detail
