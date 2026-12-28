// Moving a caret on screen over a row of caret stops (caret_moves.hpp).
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "bidi_support.hpp"
#include "caret_moves.hpp"
#include "widgetbox/font.hpp"

using wb::CaretStop;
using wb::TextDirection;
using wb::detail::CaretPlace;
using wb::detail::clusterAt;
using wb::detail::isMixed;
using wb::detail::moveVisually;
using wb::detail::moveWordVisually;
using wb::detail::placeAt;
using wb::detail::placeX;
using wb::detail::rowWidth;
using wb::detail::selectionBoxes;
using wb::detail::selectionEdge;
using wb::test::bidiText;
using Boxes = std::vector<std::pair<float, float>>;

namespace {

constexpr float kCell = 6;  // MonoTestFont at size 10

std::vector<CaretStop> stopsOf(std::string_view text, TextDirection d = TextDirection::Auto) {
    wb::MonoTestFont font;
    wb::TextOptions o;
    o.direction = d;
    return font.caretStopsFor(text, {"F"}, 10, 1, o);
}

// The clusters of a row that show, each by its edges.
struct Cell {
    std::size_t index;
    float left, right;
};
std::vector<Cell> cellsOf(const std::vector<CaretStop>& row) {
    std::vector<Cell> out;
    for (std::size_t i = 0; i + 1 < row.size(); ++i) {
        const auto [lo, hi] = std::minmax({row[i].x, row[i + 1].before});
        if (hi - lo > 0.01f) out.push_back({i, lo, hi});
    }
    std::ranges::sort(out, {}, &Cell::left);
    return out;
}

// The x where the caret stands after each press, from the row's edge on the other side to its end.
std::vector<float> walk(const std::vector<CaretStop>& row, bool right) {
    CaretPlace p = placeAt(row, right ? -100.f : 1e6f);
    std::vector<float> out{placeX(row, p)};
    while (const std::optional<CaretPlace> to = moveVisually(row, p, right)) {
        p = *to;
        out.push_back(placeX(row, p));
        REQUIRE(out.size() <= row.size());
    }
    return out;
}

// Hebrew, Arabic, Latin, digits, brackets, a mark on the letter before, direction marks, blanks.
std::string randomText(std::mt19937& rng) {
    static constexpr std::array<std::string_view, 22> kPieces{
        "\u05D0", "\u05D1", "\u05D2", "\u0627", "a", "b", "C", "1", "2", "\u0661", "(", ")",
        "[",      "-",      ".",      " ",      " ", "\t", "\u05B0", "\u200F", "\u200E", "\u200D"};
    std::string s;
    const std::size_t n = rng() % 14;
    for (std::size_t i = 0; i < n; ++i) s += kPieces[rng() % kPieces.size()];
    return s;
}

constexpr std::array<TextDirection, 3> kDirections{TextDirection::Auto, TextDirection::LeftToRight,
                                                   TextDirection::RightToLeft};

template <class Fn>
void forRandomRows(Fn&& fn) {
    std::mt19937 rng(20261228);
    for (int round = 0; round < 6000; ++round) {
        const std::string text = randomText(rng);
        for (const TextDirection d : kDirections) {
            CAPTURE(text);
            CAPTURE(static_cast<int>(d));
            fn(text, stopsOf(text, d), rng);
        }
    }
}

}  // namespace

TEST_CASE("caret moves: Right crosses every cluster once and Left goes back the same way") {
    forRandomRows([](const std::string&, const std::vector<CaretStop>& row, std::mt19937&) {
        const std::vector<Cell> cells = cellsOf(row);
        std::vector<float> edges{0};
        for (const Cell& c : cells) edges.push_back(c.right);
        const std::vector<float> right = walk(row, true);
        std::vector<float> left = walk(row, false);
        std::ranges::reverse(left);
        REQUIRE(right.size() == edges.size());
        REQUIRE(left.size() == edges.size());
        for (std::size_t i = 0; i < edges.size(); ++i) {
            CHECK(std::fabs(right[i] - edges[i]) < 1e-3f);
            CHECK(std::fabs(left[i] - edges[i]) < 1e-3f);
        }
        CHECK(std::fabs(right.back() - rowWidth(row)) < 1e-3f);
        // Every place the row has, wherever it was reached from: a press and its opposite.
        for (const CaretStop& s : row)
            for (const bool after : {false, true}) {
                const CaretPlace p{s.byte, after};
                const float x = placeX(row, p);
                for (const bool side : {false, true}) {
                    const std::optional<CaretPlace> to = moveVisually(row, p, side);
                    CHECK(to.has_value() == (side ? x < rowWidth(row) - 1e-3f : x > 1e-3f));
                    if (!to) continue;
                    CHECK((side ? placeX(row, *to) > x : placeX(row, *to) < x));
                    const std::optional<CaretPlace> back = moveVisually(row, *to, !side);
                    REQUIRE(back.has_value());
                    CHECK(std::fabs(placeX(row, *back) - x) < 1e-3f);
                }
            }
    });
}

TEST_CASE("caret moves: the caret belongs to the cluster it crossed") {
    forRandomRows([](const std::string&, const std::vector<CaretStop>& row, std::mt19937&) {
        if (!isMixed(row)) return;
        for (const Cell& c : cellsOf(row)) {
            const std::size_t i = c.index;
            for (const bool right : {false, true}) {
                const std::optional<CaretPlace> to = moveVisually(row, placeAt(row, right ? c.left : c.right), right);
                REQUIRE(to.has_value());
                CHECK(to->after == (row[i].rtl != right));
                CHECK(to->byte == (to->after ? row[i + 1].byte : row[i].byte));
            }
        }
    });
}

TEST_CASE("caret moves: a click goes to the nearer edge of the cluster under it") {
    forRandomRows([](const std::string&, const std::vector<CaretStop>& row, std::mt19937&) {
        const std::vector<Cell> cells = cellsOf(row);
        for (const Cell& c : cells) {
            const float w = c.right - c.left;
            const CaretPlace l = placeAt(row, c.left + 0.25f * w), r = placeAt(row, c.left + 0.75f * w);
            CHECK(std::fabs(placeX(row, l) - c.left) < 1e-3f);
            CHECK(std::fabs(placeX(row, r) - c.right) < 1e-3f);
            if (isMixed(row)) {  // on that cluster, not on its neighbour
                CHECK(l.byte == row[c.index + (row[c.index].rtl ? 1 : 0)].byte);
                CHECK(r.byte == row[c.index + (row[c.index].rtl ? 0 : 1)].byte);
            }
        }
        // At a place's x: that place, or the one that shares its x.
        for (const CaretStop& s : row)
            for (const bool after : {false, true}) {
                const float x = placeX(row, {s.byte, after});
                CHECK(std::fabs(placeX(row, placeAt(row, x)) - x) < 1e-3f);
            }
        CHECK(placeX(row, placeAt(row, -50)) == 0);
        CHECK(std::fabs(placeX(row, placeAt(row, 1e6f)) - rowWidth(row)) < 1e-3f);
    });
}

TEST_CASE("caret moves: selection boxes cover the selected clusters and nothing else") {
    Boxes boxes;
    forRandomRows([&](const std::string&, const std::vector<CaretStop>& row, std::mt19937& rng) {
        const std::size_t a = rng() % row.size(), b = rng() % row.size();
        const std::size_t lo = std::min(a, b), hi = std::max(a, b);
        selectionBoxes(row, row[lo].byte, row[hi].byte, boxes);
        for (const Cell& c : cellsOf(row)) {
            const float mid = (c.left + c.right) / 2;
            const auto over = std::ranges::count_if(boxes, [&](const auto& box) { return box.first < mid && mid < box.second; });
            CHECK(over == (c.index >= lo && c.index < hi ? 1 : 0));
            // Whole clusters: no edge of a box inside one.
            for (const auto& box : boxes)
                for (const float e : {box.first, box.second})
                    CHECK((e < c.left + 1e-3f || e > c.right - 1e-3f));
        }
        for (std::size_t i = 0; i < boxes.size(); ++i) {
            CHECK(boxes[i].first < boxes[i].second);
            if (i > 0) CHECK(boxes[i].first > boxes[i - 1].second + 1e-3f);  // merged, left to right
        }
        if (boxes.empty()) return;
        const auto edge = [&](bool right) { return placeX(row, selectionEdge(row, row[lo].byte, row[hi].byte, right)); };
        CHECK(std::fabs(edge(false) - boxes.front().first) < 1e-3f);
        CHECK(std::fabs(edge(true) - boxes.back().second) < 1e-3f);
    });
}

TEST_CASE("caret moves: a word step never goes back and ends at an edge of a word") {
    forRandomRows([](const std::string& text, const std::vector<CaretStop>& row, std::mt19937&) {
        for (const CaretStop& s : row)
            for (const bool right : {false, true}) {
                const CaretPlace p{s.byte, false};
                const std::optional<CaretPlace> word = moveWordVisually(row, text, p, right);
                const std::optional<CaretPlace> one = moveVisually(row, p, right);
                if (!one) {
                    if (word) CHECK(std::fabs(placeX(row, *word) - placeX(row, p)) < 1e-3f);
                    continue;
                }
                REQUIRE(word.has_value());
                const float x = placeX(row, *word), step = placeX(row, *one);
                CHECK((right ? x >= step - 1e-3f : x <= step + 1e-3f));
            }
    });
}

TEST_CASE("caret moves: words on screen") {
    // "ab CD" + "12 ef" in capitals for Hebrew. The xs the caret stops at, in cells.
    const auto words = [](std::string_view s, bool right, TextDirection d = TextDirection::Auto) {
        const std::string text = bidiText(s);
        const std::vector<CaretStop> row = stopsOf(text, d);
        std::vector<int> out;
        CaretPlace p = placeAt(row, right ? -100.f : 1e6f);
        while (const std::optional<CaretPlace> to = moveWordVisually(row, text, p, right)) {
            p = *to;
            out.push_back(static_cast<int>(std::lround(placeX(row, p) / kCell)));
            REQUIRE(out.size() < 20);
        }
        return out;
    };
    using V = std::vector<int>;
    // Left to right, as ever: a word's end going right, its start going left.
    CHECK(words("ab  cd ef", true) == V{2, 6, 9});
    CHECK(words("ab  cd ef", false) == V{7, 4, 0});
    // Shown as "FE  DC BA".
    CHECK(words("AB CD  EF", true) == V{2, 6, 9});
    CHECK(words("AB CD  EF", false) == V{7, 4, 0});
    // Shown as "ab DC ef".
    CHECK(words("ab CD ef", true) == V{2, 5, 8});
    CHECK(words("ab CD ef", false) == V{6, 3, 0});
    // Shown as "x 12 BAcd": the word 12cd is in two parts, with another word between them.
    CHECK(words("x AB 12cd", true) == V{1, 4, 7, 9});
    CHECK(words("x AB 12cd", false) == V{7, 5, 2, 0});
    // A mark that does not show ends no word and takes no press.
    CHECK(words("ab\xE2\x80\x8E" "cd\xE2\x80\x8E ef", true) == V{4, 7});
    CHECK(words("ab\xE2\x80\x8E" "cd\xE2\x80\x8E ef", false) == V{5, 0});
}

TEST_CASE("caret moves: a mark without width is crossed with its neighbour") {
    const std::string text = "a\u200Fb";
    const std::vector<CaretStop> row = stopsOf(text);
    std::optional<CaretPlace> p = moveVisually(row, {0, false}, true);
    REQUIRE(p.has_value());
    CHECK(placeX(row, *p) == kCell);
    p = moveVisually(row, *p, true);
    REQUIRE(p.has_value());
    CHECK(placeX(row, *p) == 2 * kCell);
    CHECK(p->byte == text.size());
    CHECK_FALSE(moveVisually(row, *p, true).has_value());
    // The same between letters that read left to right alone, where no box is turned.
    const std::string plain = "a\u200Eb";
    const std::vector<CaretStop> ltr = stopsOf(plain, TextDirection::LeftToRight);
    p = moveVisually(ltr, {1, false}, true);
    REQUIRE(p.has_value());
    CHECK(p->byte == plain.size());
    p = moveVisually(ltr, {4, false}, false);
    REQUIRE(p.has_value());
    CHECK(p->byte == 0);
}

TEST_CASE("caret moves: a provider that does not know directions keeps the text's order") {
    // Right-to-left cells from a provider of x alone; the last cluster has no width.
    const std::vector<CaretStop> row{{0, 18}, {1, 12}, {2, 6}, {3, 6}};
    CHECK_FALSE(isMixed(row));
    std::optional<CaretPlace> p = moveVisually(row, {1, false}, true);
    REQUIRE(p.has_value());
    CHECK(p->byte == 2);
    p = moveVisually(row, *p, true);
    REQUIRE(p.has_value());
    CHECK(p->byte == 3);
    CHECK_FALSE(moveVisually(row, *p, true).has_value());
    p = moveVisually(row, {1, false}, false);
    REQUIRE(p.has_value());
    CHECK(p->byte == 0);
    CHECK(placeX(row, {1, true}) == 12);
    CHECK(placeAt(row, 13).byte == 1);
    Boxes boxes;
    selectionBoxes(row, 0, 2, boxes);
    CHECK(boxes == Boxes{{6.f, 18.f}});
}

TEST_CASE("caret moves: a row cut out of a line does not read the edges outside it") {
    // The clusters of [2, 6) alone: [10, 30) leftwards, and [10, 20).
    const std::vector<CaretStop> a{{2, 30, 10, true}, {4, 20, 20, true}, {6, 90, 10, false}};
    CHECK(placeX(a, {2, false}) == 30);
    CHECK(placeX(a, {2, true}) == 30);
    CHECK(placeX(a, {6, false}) == 10);
    CHECK(placeX(a, {6, true}) == 10);
    CHECK(rowWidth(a) == 30);
    const std::vector<CaretStop> b{{0, 0, 70, false}, {1, 10, 10, false}, {2, 50, 20, true}};
    CHECK_FALSE(isMixed(b));
    CHECK(placeX(b, {2, false}) == 20);
    CHECK(rowWidth(b) == 20);
    CHECK(placeAt(b, 18).byte == 2);
    CHECK(placeAt(b, 45).byte == 2);
    // Two parts with other text between them.
    const std::vector<CaretStop> c{{0, 0, 0, false}, {1, 40, 10, false}, {2, 50, 50, false}};
    CHECK(isMixed(c));
    CHECK(placeX(c, placeAt(c, 9)) == 10);
    CHECK(placeX(c, placeAt(c, 38)) == 40);
    Boxes boxes;
    selectionBoxes(c, 0, 2, boxes);
    CHECK(boxes == Boxes{{0.f, 10.f}, {40.f, 50.f}});
    // A selection that goes on outside the row ends at its edges.
    CHECK(selectionEdge(b, 0, 9, true).byte == 2);
    CHECK(selectionEdge(a, 0, 9, false).byte == 6);
}

TEST_CASE("caret moves: rows cut anywhere out of random lines") {
    Boxes boxes;
    std::mt19937 cuts(5);
    forRandomRows([&](const std::string& text, const std::vector<CaretStop>& line, std::mt19937&) {
        const std::size_t p = cuts() % line.size(), q = cuts() % line.size();
        std::vector<CaretStop> row(line.begin() + static_cast<std::ptrdiff_t>(std::min(p, q)),
                                   line.begin() + static_cast<std::ptrdiff_t>(std::max(p, q)) + 1);
        const std::vector<Cell> cells = cellsOf(row);
        row.front().before = -1000;  // whatever stands outside
        row.back().x = 1000;
        if (cells.empty()) return;
        float widest = 0;  // a mark's own place counts: the caret can stand there
        for (std::size_t i = 0; i + 1 < row.size(); ++i) widest = std::max({widest, row[i].x, row[i + 1].before});
        CHECK(rowWidth(row) == widest);
        for (const bool right : {true, false}) {
            // One press for each cluster, in their order on screen, to its far edge.
            CaretPlace at = placeAt(row, right ? -500.f : 500.f);
            CHECK(std::fabs(placeX(row, at) - (right ? cells.front().left : cells.back().right)) < 1e-3f);
            for (std::size_t k = 0; k < cells.size(); ++k) {
                const Cell& c = cells[right ? k : cells.size() - 1 - k];
                const std::optional<CaretPlace> to = moveVisually(row, at, right);
                REQUIRE(to.has_value());
                CHECK(std::fabs(placeX(row, *to) - (right ? c.right : c.left)) < 1e-3f);
                const std::optional<CaretPlace> word = moveWordVisually(row, text, at, right);
                REQUIRE(word.has_value());
                CHECK((right ? placeX(row, *word) >= placeX(row, *to) - 1e-3f
                             : placeX(row, *word) <= placeX(row, *to) + 1e-3f));
                at = *to;
            }
            CHECK_FALSE(moveVisually(row, at, right).has_value());
        }
        for (const Cell& c : cells) {
            const float w = c.right - c.left;
            CHECK(std::fabs(placeX(row, placeAt(row, c.left + 0.25f * w)) - c.left) < 1e-3f);
            CHECK(std::fabs(placeX(row, placeAt(row, c.left + 0.75f * w)) - c.right) < 1e-3f);
            CHECK(clusterAt(row, c.left + 0.5f * w) == std::optional<std::size_t>{c.index});
        }
        const std::size_t a = cuts() % row.size(), b = cuts() % row.size();
        const std::size_t lo = std::min(a, b), hi = std::max(a, b);
        selectionBoxes(row, row[lo].byte, row[hi].byte, boxes);
        float sum = 0, want = 0;
        for (const auto& [l, r] : boxes) sum += r - l;
        for (const Cell& c : cells)
            if (c.index >= lo && c.index < hi) {
                want += c.right - c.left;
                const float mid = (c.left + c.right) / 2;
                CHECK(std::ranges::any_of(boxes, [&](const auto& x) { return x.first < mid && mid < x.second; }));
            }
        CHECK(std::fabs(sum - want) < 1e-2f);
        if (boxes.empty()) return;
        const auto edge = [&](bool right) { return placeX(row, selectionEdge(row, row[lo].byte, row[hi].byte, right)); };
        CHECK(std::fabs(edge(false) - boxes.front().first) < 1e-3f);
        CHECK(std::fabs(edge(true) - boxes.back().second) < 1e-3f);
    });
}

TEST_CASE("caret moves: the side after a removal") {
    using wb::detail::ByteSpan;
    using wb::detail::retypedAt;
    using wb::detail::sideAfterRemoval;
    const std::string text = bidiText("abCD");  // shown as "abDC"
    const std::vector<CaretStop> row = stopsOf(text, TextDirection::LeftToRight);
    CHECK(retypedAt(row, text, {0, 2}) == std::optional<float>{0.f});
    CHECK(retypedAt(row, text, {1, 2}) == std::optional<float>{row[1].x});
    CHECK(retypedAt(row, text, {2, 6}) == std::optional<float>{row[2].before});  // C, with D gone too
    CHECK_FALSE(retypedAt(row, text, {1, 4}).has_value());
    CHECK_FALSE(retypedAt(row, text, {1, 1}).has_value());
    // What is removed elsewhere on the row counts too.
    std::vector<std::optional<float>> all;
    const std::vector<ByteSpan> two{{0, 1}, {2, 4}};
    retypedAt(row, text, two, all);
    REQUIRE(all.size() == 2);
    CHECK(all[0] == std::optional<float>{0.f});
    REQUIRE(all[1]);
    CHECK(*all[1] == doctest::Approx(row[2].x - 2 * (row[1].x - row[0].x)));
    for (const bool side : {false, true}) {
        CHECK(sideAfterRemoval(row, 2, row[2].before, side));
        CHECK_FALSE(sideAfterRemoval(row, 2, row[2].x, side));
        CHECK(sideAfterRemoval(row, 2, std::nullopt, side) == side);
        CHECK(sideAfterRemoval(row, 2, (row[2].x + row[2].before) / 2, side) == side);  // neither
        CHECK(sideAfterRemoval(row, 1, row[1].x, side) == side);                       // one place
        CHECK(sideAfterRemoval(row, 6, 0.f, side));
        CHECK_FALSE(sideAfterRemoval(row, 0, 0.f, side));
    }
}

TEST_CASE("caret moves: rows with nothing in them") {
    Boxes boxes{{1.f, 2.f}};
    for (const std::vector<CaretStop>& row : {std::vector<CaretStop>{}, stopsOf("")}) {
        CHECK_FALSE(moveVisually(row, {}, true).has_value());
        CHECK_FALSE(moveVisually(row, {}, false).has_value());
        CHECK_FALSE(moveWordVisually(row, "", {}, true).has_value());
        CHECK(placeX(row, {5, true}) == 0);
        CHECK(placeAt(row, 10).byte == 0);
        selectionBoxes(row, 0, 5, boxes);
        CHECK(boxes.empty());
    }
}
