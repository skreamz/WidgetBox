// Moving a caret on screen over one row of caret stops (caret_moves.hpp).
#include "caret_moves.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <limits>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include "text_segment.hpp"
#include "unicode_tables.hpp"
#include "widgetbox/detail/text_layout.hpp"

namespace wb::detail {
namespace {

// Layout units: below this a cluster shows no width, and two edges are one.
constexpr float kNoWidth = 1e-3f;
constexpr std::size_t kNone = static_cast<std::size_t>(-1);

bool knowsDirection(std::span<const CaretStop> row) { return !row.empty() && !std::isnan(row.back().before); }

float beforeOf(const CaretStop& s) { return std::isnan(s.before) ? s.x : s.before; }

// The last stop at or before `byte` (the first one when there is none).
std::size_t indexAt(std::span<const CaretStop> row, std::size_t byte) {
    const auto it = std::ranges::upper_bound(row, byte, {}, [](const CaretStop& s) { return std::size_t{s.byte}; });
    return it == row.begin() ? 0 : static_cast<std::size_t>(it - row.begin()) - 1;
}

// Cluster i's box. One that a negative letter spacing turned inside out has no width.
struct Box {
    float left, right;
    bool shows() const { return right - left > kNoWidth; }
    // Clusters are told apart by their middles, which no rounding of a shared edge moves past another.
    float middle() const { return (left + right) * 0.5f; }
};
Box boxOf(std::span<const CaretStop> row, std::size_t i) {
    const float start = row[i].x, end = beforeOf(row[i + 1]);
    return row[i].rtl ? Box{end, start} : Box{start, end};
}

// Whether cluster i takes room. In a row that reads left to right alone one of a negative width still
// counts: a press goes over it as over any other.
bool shows(std::span<const CaretStop> row, std::size_t i) {
    return std::abs(beforeOf(row[i + 1]) - row[i].x) > kNoWidth;
}

// The place at cluster i's right or left edge.
CaretPlace edgeOf(std::span<const CaretStop> row, std::size_t i, bool right) {
    if (row[i].rtl == right) return {row[i].byte, false};
    return {row[i + 1].byte, true};
}

// The cluster that shows, passes `take` and has its middle beyond x on that side: the nearest to x, or the
// furthest.
template <class Take>
std::size_t beyond(std::span<const CaretStop> row, float x, bool right, bool nearest, Take&& take) {
    std::size_t best = kNone;
    float bestAt = 0;
    for (std::size_t i = 0; i + 1 < row.size(); ++i) {
        const Box b = boxOf(row, i);
        const float at = b.middle();
        if (!b.shows() || !(right ? at > x : at < x)) continue;
        if (best != kNone && !((at < bestAt) == (right == nearest) && at != bestAt)) continue;
        if (!take(i)) continue;
        best = i;
        bestAt = at;
    }
    return best;
}

bool orderOf(std::span<const CaretStop> row, Mixed mixed) { return mixed ? *mixed : isMixed(row); }

constexpr auto kAny = [](std::size_t) { return true; };

// Whether the letter at `byte` reads right to left. nullopt: it is no letter with a direction of its own.
std::optional<bool> letterDirection(std::string_view text, std::size_t byte) {
    using unicode::BidiClass;
    const char32_t cp = decodeUtf8(text, byte);
    if (isBidiControl(cp)) return std::nullopt;  // one that shows (TextEdit::setDirectionMarksShown) is a symbol
    const BidiClass c = unicode::bidiClass(unicode::bidiEntry(cp));
    if (c == BidiClass::L) return false;
    if (c == BidiClass::R || c == BidiClass::AL) return true;
    return std::nullopt;
}

int classAt(std::string_view text, std::size_t byte) { return charClass(decodeUtf8(text, byte)); }

}  // namespace

bool isMixed(std::span<const CaretStop> row) {
    if (!knowsDirection(row)) return false;
    for (std::size_t i = 0; i + 1 < row.size(); ++i)
        if (row[i].rtl || (i > 0 && std::abs(row[i].before - row[i].x) > kNoWidth)) return true;
    return false;
}

float placeX(std::span<const CaretStop> row, CaretPlace p) {
    if (row.empty()) return 0;
    const std::size_t i = indexAt(row, p.byte);
    const CaretStop& s = row[i];
    if (i == 0) return s.x;
    return i + 1 == row.size() || (p.after && s.byte == p.byte) ? beforeOf(s) : s.x;
}

float rowWidth(std::span<const CaretStop> row) {
    float w = row.size() == 1 ? row.front().x : 0;
    for (std::size_t i = 0; i + 1 < row.size(); ++i) w = std::max({w, row[i].x, beforeOf(row[i + 1])});
    return w;
}

std::optional<CaretPlace> moveVisually(std::span<const CaretStop> row, CaretPlace from, bool right, Mixed mixed) {
    if (row.size() < 2) return std::nullopt;
    if (!orderOf(row, mixed)) {
        const bool known = knowsDirection(row);
        // Without the provider's word a cluster of no width may be one whose place it does not know.
        const auto crossed = [&](std::size_t i) { return !known || shows(row, i); };
        std::size_t i = indexAt(row, from.byte);
        if (right) {
            for (; i + 1 < row.size(); ++i)
                if (crossed(i)) return CaretPlace{row[i + 1].byte, true};
        } else {
            for (; i > 0; --i)
                if (crossed(i - 1)) return CaretPlace{row[i - 1].byte, false};
        }
        return std::nullopt;
    }
    const std::size_t i = beyond(row, placeX(row, from), right, true, kAny);
    if (i == kNone) return std::nullopt;
    return edgeOf(row, i, right);
}

std::optional<CaretPlace> moveWordVisually(std::span<const CaretStop> row, std::string_view text, CaretPlace from,
                                           bool right, Mixed mixed) {
    if (row.size() < 2) return std::nullopt;
    const std::size_t last = row.size() - 1;
    const auto cls = [&](std::size_t i) { return classAt(text, row[i].byte); };
    const bool known = knowsDirection(row);
    // A mark that does not show belongs to no word and ends none.
    const auto passed = [&](std::size_t i, int c) { return (known && !shows(row, i)) || cls(i) == c; };
    if (!orderOf(row, mixed)) {
        const std::size_t start = indexAt(row, from.byte);
        // Cluster k on that side of the start, and the last one crossed.
        const std::size_t n = right ? last - start : start;
        const auto at = [&](std::size_t k) { return right ? start + k : start - 1 - k; };
        std::size_t k = 0, end = 0;
        const auto cross = [&](int c) {
            for (; k < n && passed(at(k), c); ++k)
                if (!known || shows(row, at(k))) end = k + 1;
        };
        cross(0);
        if (k < n) cross(cls(at(k)));
        if (end == 0) return std::nullopt;
        return CaretPlace{row[right ? start + end : start - end].byte, right};
    }
    const float x = placeX(row, from);
    const std::size_t first = beyond(row, x, right, true, [&](std::size_t i) { return cls(i) != 0; });
    if (first == kNone) {  // blanks alone, or nothing
        const std::size_t end = beyond(row, x, right, false, kAny);
        if (end == kNone) return std::nullopt;
        return edgeOf(row, end, right);
    }
    std::size_t lo = first, hi = first + 1;
    const int c = cls(first);
    while (lo > 0 && passed(lo - 1, c)) --lo;
    while (hi < last && passed(hi, c)) ++hi;
    // The word's part on screen ends where a cluster that is not the word's stands.
    const float at = boxOf(row, first).middle();
    const std::size_t stop = beyond(row, at, right, true, [&](std::size_t i) { return i < lo || i >= hi; });
    const float limit = stop != kNone ? boxOf(row, stop).middle()
                                      : std::copysign(std::numeric_limits<float>::infinity(), right ? 1.f : -1.f);
    const std::size_t end = beyond(row, at, right, false, [&](std::size_t i) {
        const float m = boxOf(row, i).middle();
        return i >= lo && i < hi && (right ? m < limit : m > limit);
    });
    return edgeOf(row, end == kNone ? first : end, right);
}

CaretPlace placeAt(std::span<const CaretStop> row, float x, Mixed mixed) {
    if (row.empty()) return {};
    if (!orderOf(row, mixed)) {
        std::size_t best = 0;
        const auto edge = [&](std::size_t i) { return i > 0 && i + 1 == row.size() ? beforeOf(row[i]) : row[i].x; };
        for (std::size_t i = 1; i < row.size(); ++i)
            if (std::abs(edge(i) - x) < std::abs(edge(best) - x)) best = i;
        return {row[best].byte, false};
    }
    std::size_t best = kNone;
    float bestOff = 0;
    for (std::size_t i = 0; i + 1 < row.size(); ++i) {
        const Box b = boxOf(row, i);
        if (!b.shows()) continue;
        const float off = std::max({b.left - x, x - b.right, 0.f});
        if (best != kNone && !(off < bestOff)) continue;
        best = i;
        bestOff = off;
    }
    if (best == kNone) return {row.front().byte, false};
    return edgeOf(row, best, x > boxOf(row, best).middle());
}

std::optional<std::size_t> clusterAt(std::span<const CaretStop> row, float x) {
    for (std::size_t i = 0; i + 1 < row.size(); ++i) {
        // An x alone may run leftwards: the edges in either order.
        const auto [lo, hi] = std::minmax({row[i].x, beforeOf(row[i + 1])});
        if (x >= lo && x < hi) return i;
    }
    return std::nullopt;
}

void selectionBoxes(std::span<const CaretStop> row, std::size_t from, std::size_t to,
                    std::vector<std::pair<float, float>>& out, Mixed mixed) {
    out.clear();
    if (row.empty()) return;
    const std::size_t first = indexAt(row, from), end = indexAt(row, to);
    if (first >= end) return;
    if (!orderOf(row, mixed)) {
        const auto [lo, hi] = std::minmax({row[first].x, beforeOf(row[end])});
        if (hi > lo) out.emplace_back(lo, hi);
        return;
    }
    const auto joins = [](const std::pair<float, float>& a, float lo, float hi) {
        return lo <= a.second + kNoWidth && hi >= a.first - kNoWidth;
    };
    const auto add = [](std::pair<float, float>& a, float lo, float hi) {
        a = {std::min(a.first, lo), std::max(a.second, hi)};
    };
    for (std::size_t i = first; i < end; ++i) {
        const Box b = boxOf(row, i);
        if (!b.shows()) continue;
        if (!out.empty() && joins(out.back(), b.left, b.right)) add(out.back(), b.left, b.right);
        else out.emplace_back(b.left, b.right);
    }
    if (!std::ranges::is_sorted(out)) std::ranges::sort(out);
    std::size_t n = 0;
    for (std::size_t i = 1; i < out.size(); ++i) {
        if (joins(out[n], out[i].first, out[i].second)) add(out[n], out[i].first, out[i].second);
        else out[++n] = out[i];
    }
    if (!out.empty()) out.resize(n + 1);
}

CaretPlace selectionEdge(std::span<const CaretStop> row, std::size_t from, std::size_t to, bool right,
                         Mixed mixed) {
    if (row.empty()) return {};
    const std::size_t first = indexAt(row, from), end = indexAt(row, to);
    const CaretPlace byText = right ? CaretPlace{row[end].byte, true} : CaretPlace{row[first].byte, false};
    if (!orderOf(row, mixed)) return byText;
    const float outside = std::copysign(std::numeric_limits<float>::infinity(), right ? -1.f : 1.f);
    const std::size_t i =
        beyond(row, outside, right, false, [&](std::size_t k) { return k >= first && k < end; });
    return i == kNone ? byText : edgeOf(row, i, right);
}

void retypedAt(std::span<const CaretStop> row, std::string_view text, std::span<const ByteSpan> removed,
               std::vector<std::optional<float>>& out) {
    out.assign(removed.size(), std::nullopt);
    if (row.size() < 2 || !knowsDirection(row)) return;
    std::vector<std::pair<float, float>> gone;  // each removed cluster's left edge and width
    for (std::size_t r = 0; r < removed.size(); ++r) {
        const std::size_t end = indexAt(row, removed[r].second);
        std::size_t letter = kNone, other = kNone;
        bool both = false;
        for (std::size_t i = indexAt(row, removed[r].first); i < end; ++i) {
            const Box b = boxOf(row, i);
            if (!b.shows()) continue;
            gone.emplace_back(b.left, b.right - b.left);
            const std::optional<bool> rtl = letterDirection(text, row[i].byte);
            if (!rtl) {
                if (other == kNone) other = i;
            } else if (letter == kNone) {
                letter = i;
            } else {
                both = both || *rtl != *letterDirection(text, row[letter].byte);
            }
        }
        const std::size_t shown = letter != kNone ? letter : other;
        if (!both && shown != kNone) out[r] = boxOf(row, shown).left;
    }
    std::ranges::sort(gone);
    float before = 0;
    for (auto& [left, width] : gone) before += std::exchange(width, before);
    for (std::optional<float>& x : out) {
        if (!x) continue;
        const auto it = std::ranges::lower_bound(gone, *x, {}, &std::pair<float, float>::first);
        if (it != gone.end()) *x -= it->second;  // always: its own cluster is one of them
    }
}

std::optional<float> retypedAt(std::span<const CaretStop> row, std::string_view text, ByteSpan removed) {
    std::vector<std::optional<float>> out;
    retypedAt(row, text, {&removed, 1}, out);
    return out.front();
}

bool sideAfterRemoval(std::span<const CaretStop> row, std::size_t byte, std::optional<float> retyped, bool side) {
    if (!retyped || row.size() < 2 || !knowsDirection(row)) return side;
    const std::size_t i = indexAt(row, byte);
    if (i == 0 || i + 1 == row.size()) return i > 0;  // one edge there: the neighbour's
    // Kerning can move the text a little. Where neither side is near, the rest of the line was ordered anew.
    const float after = std::abs(beforeOf(row[i]) - *retyped), start = std::abs(row[i].x - *retyped);
    if (after == start || std::min(after, start) > 0.25f * std::abs(row[i].x - beforeOf(row[i]))) return side;
    return after < start;
}

}  // namespace wb::detail
