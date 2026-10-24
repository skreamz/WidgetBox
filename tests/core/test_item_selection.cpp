#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <numeric>
#include <random>
#include <set>
#include <vector>

#include "widgetbox/item_selection.hpp"

namespace {
using wb::ItemSelection;
using R = ItemSelection::Range;

std::vector<R> rangesOf(const ItemSelection& s) {
    return {s.ranges().begin(), s.ranges().end()};
}
constexpr std::uint64_t kMax = std::numeric_limits<std::uint64_t>::max();
}  // namespace

TEST_CASE("adding adjacent and overlapping ranges merges them") {
    ItemSelection s;
    s.add(1, 3);
    s.add(5, 7);
    CHECK(rangesOf(s) == std::vector<R>{{1, 3}, {5, 7}});
    s.add(4, 4);
    CHECK(rangesOf(s) == std::vector<R>{{1, 7}});
    s.add(0, 0);
    CHECK(rangesOf(s) == std::vector<R>{{0, 7}});
    s.add(3, 20);
    CHECK(rangesOf(s) == std::vector<R>{{0, 20}});
}

TEST_CASE("add with first greater than last is normalised") {
    ItemSelection s;
    s.add(9, 4);
    CHECK(rangesOf(s) == std::vector<R>{{4, 9}});
    s.remove(6, 5);
    CHECK(rangesOf(s) == std::vector<R>{{4, 4}, {7, 9}});
}

TEST_CASE("selection ranges at the top of the key space do not wrap") {
    ItemSelection s;
    s.add(kMax - 2, kMax);
    s.add(kMax - 5, kMax - 4);
    CHECK(rangesOf(s) == std::vector<R>{{kMax - 5, kMax - 4}, {kMax - 2, kMax}});
    s.add(kMax - 3, kMax - 3);
    CHECK(rangesOf(s) == std::vector<R>{{kMax - 5, kMax}});
    s.add(0, kMax);
    CHECK(rangesOf(s) == std::vector<R>{{0, kMax}});
    CHECK(s.count() == kMax);  // saturates
    s.remove(0, 0);
    CHECK(rangesOf(s) == std::vector<R>{{1, kMax}});
    s.remove(kMax, kMax);
    CHECK(rangesOf(s) == std::vector<R>{{1, kMax - 1}});
}

TEST_CASE("removing from the middle splits a range") {
    ItemSelection s;
    s.add(0, 10);
    s.remove(4, 6);
    CHECK(rangesOf(s) == std::vector<R>{{0, 3}, {7, 10}});
    s.remove(0, 0);
    CHECK(rangesOf(s) == std::vector<R>{{1, 3}, {7, 10}});
    s.remove(2, 8);
    CHECK(rangesOf(s) == std::vector<R>{{1, 1}, {9, 10}});
    s.remove(0, 100);
    CHECK(s.empty());
    s.remove(3, 4);  // nothing there
    CHECK(s.empty());
}

TEST_CASE("contains is exact at range edges") {
    ItemSelection s;
    s.add(10, 20);
    s.add(30, 30);
    CHECK_FALSE(s.contains(9));
    CHECK(s.contains(10));
    CHECK(s.contains(20));
    CHECK_FALSE(s.contains(21));
    CHECK(s.contains(30));
    CHECK_FALSE(s.contains(31));
    CHECK_FALSE(s.contains(0));
}

TEST_CASE("toggle adds and removes one key") {
    ItemSelection s;
    s.toggle(5);
    CHECK(s.contains(5));
    s.toggle(6);
    CHECK(rangesOf(s) == std::vector<R>{{5, 6}});
    s.toggle(5);
    CHECK(rangesOf(s) == std::vector<R>{{6, 6}});
    s.toggle(6);
    CHECK(s.empty());
}

TEST_CASE("count sums the ranges") {
    ItemSelection s;
    CHECK(s.count() == 0);
    s.add(1, 3);
    s.add(10, 10);
    s.add(20, 29);
    CHECK(s.count() == 14);
}

TEST_CASE("a bulk add of 100000 shuffled contiguous keys gives one range") {
    std::vector<std::uint64_t> keys(100000);
    std::iota(keys.begin(), keys.end(), 500);
    std::mt19937 rng(42);
    std::shuffle(keys.begin(), keys.end(), rng);
    keys.push_back(keys.front());  // a duplicate
    ItemSelection s;
    s.add(std::span<const std::uint64_t>(keys));
    CHECK(rangesOf(s) == std::vector<R>{{500, 100499}});
    CHECK(s.count() == 100000);
}

TEST_CASE("a bulk add merges with existing ranges") {
    ItemSelection s;
    s.add(0, 4);
    s.add(10, 12);
    const std::vector<std::uint64_t> keys{5, 20, 9, 13, 30, 31};
    s.add(keys);
    CHECK(rangesOf(s) == std::vector<R>{{0, 5}, {9, 13}, {20, 20}, {30, 31}});
    s.add(std::span<const std::uint64_t>{});
    CHECK(s.count() == 6 + 5 + 1 + 2);
}

TEST_CASE("shiftInserted moves later keys and splits a range at the insertion point") {
    ItemSelection s;
    s.add(2, 5);
    s.shiftInserted(4, 2);
    CHECK(rangesOf(s) == std::vector<R>{{2, 3}, {6, 7}});

    ItemSelection t;
    t.add(2, 5);
    t.shiftInserted(2, 3);  // at the first key: the whole range moves
    CHECK(rangesOf(t) == std::vector<R>{{5, 8}});
    t.shiftInserted(9, 3);  // after the end: unchanged
    CHECK(rangesOf(t) == std::vector<R>{{5, 8}});
    t.shiftInserted(0, 0);
    CHECK(rangesOf(t) == std::vector<R>{{5, 8}});
}

TEST_CASE("shiftInserted drops keys pushed past the key space") {
    ItemSelection s;
    s.add(kMax - 3, kMax);
    s.add(1, 1);
    s.shiftInserted(2, 2);
    CHECK(rangesOf(s) == std::vector<R>{{1, 1}, {kMax - 1, kMax}});
    s.shiftInserted(0, kMax);  // everything leaves
    CHECK(s.empty());
}

TEST_CASE("shiftRemoved drops removed keys and closes the gap") {
    ItemSelection s;
    s.add(2, 9);
    s.shiftRemoved(3, 4);
    CHECK(rangesOf(s) == std::vector<R>{{2, 5}});

    ItemSelection t;
    t.add(0, 1);
    t.add(5, 6);
    t.shiftRemoved(2, 3);  // the gap closes and the ranges merge
    CHECK(rangesOf(t) == std::vector<R>{{0, 3}});

    ItemSelection u;
    u.add(3, 5);
    u.shiftRemoved(0, 4);  // removes 0-3: key 4,5 move to 0,1
    CHECK(rangesOf(u) == std::vector<R>{{0, 1}});
    u.shiftRemoved(0, 2);
    CHECK(u.empty());
}

TEST_CASE("shiftRemoved clamps at the top of the key space") {
    ItemSelection s;
    s.add(kMax - 1, kMax);
    s.add(3, 3);
    s.shiftRemoved(kMax - 1, kMax);  // span runs past the end
    CHECK(rangesOf(s) == std::vector<R>{{3, 3}});
    s.shiftRemoved(0, kMax);
    CHECK(s.empty());
}

TEST_CASE("selections compare equal by their ranges") {
    ItemSelection a, b;
    a.add(1, 2);
    a.add(3, 3);
    b.add(1, 3);
    CHECK(a == b);
    b.toggle(9);
    CHECK_FALSE(a == b);
}

TEST_CASE("randomised operations match a std::set reference") {
    std::mt19937_64 rng(12345);
    ItemSelection s;
    std::set<std::uint64_t> ref;
    constexpr std::uint64_t kSpan = 200;
    auto key = [&] { return rng() % kSpan; };
    for (int step = 0; step < 4000; ++step) {
        const std::uint64_t a = key(), b = key();
        const std::uint64_t lo = std::min(a, b), hi = std::max(a, b);
        switch (rng() % 5) {
        case 0:
            s.add(a, b);
            for (auto k = lo; k <= hi; ++k) ref.insert(k);
            break;
        case 1:
            s.remove(a, b);
            for (auto k = lo; k <= hi; ++k) ref.erase(k);
            break;
        case 2:
            s.toggle(a);
            if (!ref.erase(a)) ref.insert(a);
            break;
        case 3: {
            const std::uint64_t n = rng() % 5;
            s.shiftInserted(a, n);
            std::set<std::uint64_t> next;
            for (auto k : ref) next.insert(k >= a ? k + n : k);
            ref = std::move(next);
            break;
        }
        default: {
            const std::uint64_t n = rng() % 5;
            s.shiftRemoved(a, n);
            std::set<std::uint64_t> next;
            for (auto k : ref) {
                if (k < a) next.insert(k);
                else if (k >= a + n) next.insert(k - n);
            }
            ref = std::move(next);
            break;
        }
        }
        // Ranges are sorted, disjoint and non-adjacent.
        for (std::size_t i = 0; i < s.ranges().size(); ++i) {
            const auto r = s.ranges()[i];
            REQUIRE(r.first <= r.last);
            if (i > 0) REQUIRE(s.ranges()[i - 1].last + 1 < r.first);
        }
        REQUIRE(s.count() == ref.size());
        if (step % 20 == 0) {
            for (std::uint64_t k = 0; k < kSpan + 12; ++k) REQUIRE(s.contains(k) == ref.contains(k));
        }
    }
}
