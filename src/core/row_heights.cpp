// RowHeights and ItemHeights: see row_heights.hpp.
#include "row_heights.hpp"

#include <algorithm>
#include <bit>
#include <utility>

namespace wb::detail {

namespace {
std::ptrdiff_t at(std::size_t i) { return static_cast<std::ptrdiff_t>(i); }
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

void ItemHeights::setDue(std::size_t i) {
    if (rows[i].due) return;
    rows[i].due = true;
    ++due;
}

double ItemHeights::anchorOffset() const {
    if (!anchor) return 0;
    if (anchor->row == kNone) return anchor->into;
    const double h = anchor->row < index.size() ? static_cast<double>(index.height(anchor->row)) : 0.0;
    return index.offset(anchor->row) + std::min(anchor->into, h);
}

}  // namespace wb::detail
