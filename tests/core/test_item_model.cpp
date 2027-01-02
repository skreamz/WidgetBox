#include <doctest/doctest.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <random>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/item_model.hpp"

namespace {
using wb::ItemKey;
using wb::kRootItem;
using wb::ScopedConnection;

struct Rec {
    std::string kind;
    ItemKey parent;
    std::size_t first, count;
    std::size_t to = 0;
    friend bool operator==(const Rec&, const Rec&) = default;
};
using Log = std::vector<Rec>;

struct ListLog {
    Log log;
    ScopedConnection a, b, c, d, e;
    explicit ListLog(wb::ListModel& m) {
        a = m.rowsInserted.connect([this](std::size_t f, std::size_t n) { log.push_back({"ins", 0, f, n}); });
        b = m.rowsRemoved.connect([this](std::size_t f, std::size_t n) { log.push_back({"rem", 0, f, n}); });
        c = m.rowsChanged.connect([this](std::size_t f, std::size_t n) { log.push_back({"chg", 0, f, n}); });
        d = m.reset.connect([this] { log.push_back({"reset", 0, 0, 0}); });
        e = m.rowsMoved.connect([this](std::size_t f, std::size_t n, std::size_t to) { log.push_back({"mov", 0, f, n, to}); });
    }
};

struct TreeLog {
    Log log;
    ScopedConnection a, b, c, d;
    explicit TreeLog(wb::TreeModel& m) {
        a = m.childrenInserted.connect([this](ItemKey p, std::size_t f, std::size_t n) { log.push_back({"ins", p, f, n}); });
        b = m.childrenRemoved.connect([this](ItemKey p, std::size_t f, std::size_t n) { log.push_back({"rem", p, f, n}); });
        c = m.itemChanged.connect([this](ItemKey k) { log.push_back({"chg", k, 0, 0}); });
        d = m.reset.connect([this] { log.push_back({"reset", 0, 0, 0}); });
    }
};

using Keys = std::vector<ItemKey>;

std::string joined(const wb::StringListModel& m) {
    std::string s;
    for (std::size_t i = 0; i < m.rowCount(); ++i) s += m.at(i);
    return s;
}

// The tree as text: "a(xy)b" is a with the children x and y, then b.
std::string shape(const wb::TreeStore& t, ItemKey parent = kRootItem) {
    std::string s;
    for (std::size_t i = 0; i < t.childCount(parent); ++i) {
        const ItemKey k = t.child(parent, i);
        s += t.text(k, 0);
        if (t.childCount(k) > 0) s += "(" + shape(t, k) + ")";
    }
    return s;
}

// a(x(uv)yz)b(p)cd, by letter.
struct Letters {
    std::shared_ptr<wb::TreeStore> store = std::make_shared<wb::TreeStore>();
    wb::TreeStore& t = *store;
    ItemKey a = t.add(kRootItem, "a"), b = t.add(kRootItem, "b"), c = t.add(kRootItem, "c"), d = t.add(kRootItem, "d");
    ItemKey x = t.add(a, "x"), y = t.add(a, "y"), z = t.add(a, "z"), u = t.add(x, "u"), v = t.add(x, "v");
    ItemKey p = t.add(b, "p");
    int moves = 0;
    ScopedConnection count = t.childMoved.connect([this](ItemKey, std::size_t, ItemKey, std::size_t) { ++moves; });
};
}  // namespace

TEST_CASE("StringListModel emits inserted removed changed and reset with first and count") {
    wb::StringListModel m({"a", "b", "c"});
    ListLog l(m);
    CHECK(m.rowCount() == 3);
    CHECK(m.text(1, 0) == "b");
    CHECK(m.text(1, 1).empty());
    CHECK(m.text(9, 0).empty());
    CHECK_FALSE(m.icon(0, 0).has_value());
    m.insert(1, "x");
    CHECK(m.at(1) == "x");
    CHECK(m.rowCount() == 4);
    m.set(0, "z");
    CHECK(m.text(0, 0) == "z");
    m.remove(1, 2);
    CHECK(m.rowCount() == 2);
    m.setRows({"q"});
    CHECK(m.rowCount() == 1);
    CHECK(l.log == Log{{"ins", 0, 1, 1}, {"chg", 0, 0, 1}, {"rem", 0, 1, 2}, {"reset", 0, 0, 0}});
}

TEST_CASE("StringListModel signals fire after the change") {
    wb::StringListModel m({"a"});
    std::size_t seen = 0;
    ScopedConnection c = m.rowsInserted.connect([&](std::size_t, std::size_t) { seen = m.rowCount(); });
    m.insert(0, "b");
    CHECK(seen == 2);
}

TEST_CASE("remove clamps to the rows that exist") {
    wb::StringListModel m({"a", "b", "c"});
    ListLog l(m);
    m.remove(1, 100);
    CHECK(m.rowCount() == 1);
    CHECK(l.log == Log{{"rem", 0, 1, 2}});
    l.log.clear();
    m.remove(0, 0);   // nothing to remove
    m.remove(5, 1);   // past the end
    m.remove(1);      // the end
    CHECK(l.log.empty());
    CHECK(m.rowCount() == 1);
}

TEST_CASE("StringListModel::move moves a block and emits rowsMoved once after it") {
    auto rowsOf = [](const wb::StringListModel& m) {
        std::string s;
        for (std::size_t i = 0; i < m.rowCount(); ++i) s += m.at(i);
        return s;
    };
    wb::StringListModel m({"A", "B", "C", "D", "E", "F", "G", "H"});
    ListLog l(m);
    std::string seen;
    ScopedConnection c = m.rowsMoved.connect([&](std::size_t, std::size_t, std::size_t) { seen = rowsOf(m); });
    m.move(1, 2, 5);
    CHECK(rowsOf(m) == "ADEFGBCH");
    CHECK(seen == "ADEFGBCH");
    CHECK(l.log == Log{{"mov", 0, 1, 2, 5}});
    m.move(5, 2, 1);
    CHECK(rowsOf(m) == "ABCDEFGH");
    CHECK(l.log == Log{{"mov", 0, 1, 2, 5}, {"mov", 0, 5, 2, 1}});
}

TEST_CASE("StringListModel::move clamps and skips no-ops") {
    constexpr std::size_t kHuge = static_cast<std::size_t>(-1);
    wb::StringListModel m({"a", "b", "c", "d"});
    ListLog l(m);
    m.move(2, kHuge, 0);  // count clamped to the two rows that exist
    CHECK(m.at(0) == "c");
    CHECK(m.at(1) == "d");
    CHECK(l.log == Log{{"mov", 0, 2, 2, 0}});
    l.log.clear();
    m.move(0, 1, kHuge);  // `to` clamped to the rows left
    CHECK(m.at(3) == "c");
    CHECK(l.log == Log{{"mov", 0, 0, 1, 3}});
    l.log.clear();
    m.move(1, 0, 3);      // nothing to move
    m.move(4, 1, 0);      // past the end
    m.move(kHuge, 2, 0);
    m.move(1, 2, 1);      // already there
    m.move(2, 2, 9);      // already there once clamped
    m.move(0, kHuge, 3);  // every row: nowhere to go
    CHECK(l.log.empty());
    CHECK(m.at(0) == "d");
    CHECK(m.at(3) == "c");
    wb::StringListModel none;
    ListLog n(none);
    none.move(0, 1, 0);
    CHECK(n.log.empty());
}

TEST_CASE("StringListModel insert past the end appends and bad rows throw") {
    wb::StringListModel m({"a"});
    ListLog l(m);
    m.insert(50, "b");
    CHECK(m.at(1) == "b");
    CHECK(l.log == Log{{"ins", 0, 1, 1}});
    CHECK_THROWS_AS(m.set(2, "x"), std::out_of_range);
    CHECK_THROWS_AS(m.at(2), std::out_of_range);
    CHECK(l.log.size() == 1);
}

TEST_CASE("TreeStore ids start at 1 and are never reused") {
    wb::TreeStore t;
    CHECK(t.size() == 0);
    const ItemKey a = t.add(kRootItem, "a");
    const ItemKey b = t.add(a, "b");
    CHECK(a == 1);
    CHECK(b == 2);
    t.remove(b);
    CHECK_FALSE(t.contains(b));
    CHECK(t.add(kRootItem, "c") == 3);
    CHECK(t.size() == 2);
    CHECK_FALSE(t.contains(kRootItem));
}

TEST_CASE("TreeStore add inserts at an index and emits childrenInserted") {
    wb::TreeStore t;
    TreeLog l(t);
    const ItemKey a = t.add(kRootItem, "a");
    const ItemKey b = t.add(kRootItem, "b");
    const ItemKey c = t.add(kRootItem, "c", std::nullopt, 1);
    CHECK(t.childCount(kRootItem) == 3);
    CHECK(t.child(kRootItem, 0) == a);
    CHECK(t.child(kRootItem, 1) == c);
    CHECK(t.child(kRootItem, 2) == b);
    CHECK(t.indexOf(b) == 2u);
    CHECK(t.indexOf(c) == 1u);
    CHECK(t.parentOf(c) == kRootItem);
    CHECK(t.text(c, 0) == "c");
    CHECK(t.text(c, 1).empty());
    CHECK(l.log == Log{{"ins", 0, 0, 1}, {"ins", 0, 1, 1}, {"ins", 0, 1, 1}});
}

TEST_CASE("removing a TreeStore item removes its subtree and emits childrenRemoved once") {
    wb::TreeStore t;
    const ItemKey a = t.add(kRootItem, "a");
    const ItemKey b = t.add(a, "b");
    const ItemKey c = t.add(b, "c");
    const ItemKey d = t.add(kRootItem, "d");
    TreeLog l(t);
    t.remove(a);
    CHECK(l.log == Log{{"rem", kRootItem, 0, 1}});
    CHECK_FALSE(t.contains(a));
    CHECK_FALSE(t.contains(b));
    CHECK_FALSE(t.contains(c));
    CHECK(t.size() == 1);
    CHECK(t.indexOf(d) == 0u);
}

TEST_CASE("TreeStore ignores unknown keys in remove setText and setIcon") {
    wb::TreeStore t;
    t.add(kRootItem, "a");
    TreeLog l(t);
    t.remove(99);
    t.remove(kRootItem);
    t.setText(99, "x");
    t.setIcon(kRootItem, wb::Icon{});
    CHECK(l.log.empty());
    CHECK(t.size() == 1);
    CHECK_FALSE(t.parentOf(99));
    CHECK_FALSE(t.indexOf(99));
    CHECK_FALSE(t.parentOf(kRootItem));
    CHECK_FALSE(t.indexOf(kRootItem));
    CHECK_FALSE(t.move(99, kRootItem, 0));
    CHECK(t.child(kRootItem, 5) == kRootItem);
    CHECK(t.childCount(99) == 0);
}

TEST_CASE("TreeStore setText and setIcon emit itemChanged") {
    wb::TreeStore t;
    const ItemKey a = t.add(kRootItem, "a");
    TreeLog l(t);
    t.setText(a, "z");
    wb::Icon icon;
    icon.monochrome = false;
    t.setIcon(a, icon);
    CHECK(t.text(a, 0) == "z");
    CHECK(t.icon(a, 0) == std::optional<wb::Icon>(icon));
    CHECK(l.log == Log{{"chg", a, 0, 0}, {"chg", a, 0, 0}});
}

TEST_CASE("move refuses a move into the item's own subtree") {
    wb::TreeStore t;
    const ItemKey a = t.add(kRootItem, "a");
    const ItemKey b = t.add(a, "b");
    const ItemKey c = t.add(b, "c");
    TreeLog l(t);
    CHECK_FALSE(t.move(a, a, 0));
    CHECK_FALSE(t.move(a, c, 0));
    CHECK_FALSE(t.move(a, 77, 0));
    CHECK(l.log.empty());
    CHECK(t.parentOf(a) == kRootItem);
    CHECK(t.parentOf(c) == b);
}

TEST_CASE("move emits childMoved once with the old and new places") {
    wb::TreeStore t;
    const ItemKey a = t.add(kRootItem, "a");
    const ItemKey b = t.add(kRootItem, "b");
    const ItemKey c = t.add(a, "c");
    const ItemKey d = t.add(a, "d");
    TreeLog l(t);
    std::vector<std::tuple<ItemKey, std::size_t, ItemKey, std::size_t>> moves;
    ScopedConnection m = t.childMoved.connect([&](ItemKey op, std::size_t oi, ItemKey np, std::size_t ni) {
        // Emitted after the move completed: the store already shows the new place.
        CHECK(t.parentOf(t.child(np, ni)) == np);
        CHECK(t.indexOf(t.child(np, ni)) == ni);
        moves.emplace_back(op, oi, np, ni);
    });
    CHECK(t.move(c, b, 0));
    CHECK(moves == decltype(moves){{a, 0, b, 0}});
    CHECK(l.log.empty());  // no removed or inserted
    CHECK(t.parentOf(c) == b);
    CHECK(t.indexOf(d) == 0u);
    CHECK(t.childCount(a) == 1);
    // Within one parent the index counts after the item left.
    const ItemKey e = t.add(a, "e");
    l.log.clear();
    moves.clear();
    CHECK(t.move(d, a, 99));
    CHECK(t.child(a, 1) == d);
    CHECK(t.child(a, 0) == e);
    CHECK(moves == decltype(moves){{a, 0, a, 1}});
    CHECK(l.log.empty());
    // A move to where the item already is emits nothing.
    moves.clear();
    CHECK(t.move(d, a, 1));
    CHECK(moves.empty());
}

TEST_CASE("TreeStore indexOf stays right after inserts removals and moves") {
    wb::TreeStore t;
    std::vector<ItemKey> ids;
    for (int i = 0; i < 20; ++i) ids.push_back(t.add(kRootItem, std::to_string(i)));
    t.add(kRootItem, "front", std::nullopt, 0);
    t.remove(ids[5]);
    t.move(ids[19], kRootItem, 3);
    for (std::size_t i = 0; i < t.childCount(kRootItem); ++i) {
        CHECK(t.indexOf(t.child(kRootItem, i)) == i);
    }
}

TEST_CASE("hasChildren follows the child count") {
    wb::TreeStore t;
    const ItemKey a = t.add(kRootItem, "a");
    CHECK_FALSE(t.hasChildren(a));
    const ItemKey b = t.add(a, "b");
    CHECK(t.hasChildren(a));
    t.remove(b);
    CHECK_FALSE(t.hasChildren(a));
}

TEST_CASE("adding under an unknown parent throws invalid_argument") {
    wb::TreeStore t;
    TreeLog l(t);
    CHECK_THROWS_AS(t.add(42, "x"), std::invalid_argument);
    CHECK(t.size() == 0);
    CHECK(l.log.empty());
}

TEST_CASE("TreeStore indexOf renumbers lazily and at most once per change") {
    wb::TreeStore t;
    const ItemKey p = t.add(kRootItem, "p");
    constexpr int kN = 100000;
    std::vector<ItemKey> ids;
    ids.reserve(kN);
    for (int i = 0; i < kN; ++i) {
        ids.push_back(t.add(p, "c"));
        if (i % 1000 == 0) CHECK(t.indexOf(ids.back()) == static_cast<std::size_t>(i));
    }
    // Pure appends never invalidate an index: nothing was renumbered.
    CHECK(wb::TestAccess::renumbered(t) == 0);
    t.add(p, "front", std::nullopt, 0);
    // One insert at the front, then every lookup: a single renumbering pass, not one per query.
    for (int i = 0; i < kN; ++i) CHECK(t.indexOf(ids[static_cast<std::size_t>(i)]) == static_cast<std::size_t>(i) + 1);
    CHECK(wb::TestAccess::renumbered(t) <= static_cast<std::size_t>(kN) + 1);
    CHECK(t.parentOf(ids.back()) == p);
    t.remove(p);
    CHECK(t.size() == 0);
}

TEST_CASE("a childMoved handler that removes the moved item leaves a consistent store") {
    wb::TreeStore t;
    const ItemKey a = t.add(kRootItem, "a");
    const ItemKey x = t.add(a, "x");
    const ItemKey y = t.add(a, "y");
    const ItemKey b = t.add(kRootItem, "b");
    const ItemKey sub = t.add(x, "sub");
    ScopedConnection c = t.childMoved.connect([&](ItemKey, std::size_t, ItemKey, std::size_t) { t.remove(x); });
    TreeLog l(t);
    CHECK(t.move(x, b, 0));
    CHECK_FALSE(t.contains(x));
    CHECK_FALSE(t.contains(sub));
    CHECK(t.childCount(a) == 1);
    CHECK(t.indexOf(y) == 0u);
    CHECK(t.childCount(b) == 0);
    CHECK(t.size() == 3);
    // The handler's removal is signalled from the new place.
    CHECK(l.log == Log{{"rem", b, 0, 1}});
}

TEST_CASE("a handler that adds a sibling under the old parent keeps indices correct") {
    wb::TreeStore t;
    const ItemKey a = t.add(kRootItem, "a");
    const ItemKey c0 = t.add(a, "c0");
    const ItemKey x = t.add(a, "x");
    const ItemKey c2 = t.add(a, "c2");
    const ItemKey b = t.add(kRootItem, "b");
    ItemKey added = 0;
    bool once = false;
    ScopedConnection c = t.childMoved.connect([&](ItemKey, std::size_t, ItemKey, std::size_t) {
        if (!once) { once = true; added = t.add(a, "new", std::nullopt, 0); }
    });
    CHECK(t.move(x, b, 0));
    CHECK(t.childCount(a) == 3);
    CHECK(t.child(a, 0) == added);
    CHECK(t.indexOf(added) == 0u);
    CHECK(t.indexOf(c0) == 1u);
    CHECK(t.indexOf(c2) == 2u);
    CHECK(t.parentOf(x) == b);
    CHECK(t.indexOf(x) == 0u);
}

TEST_CASE("a throwing childMoved handler leaves the item moved") {
    wb::TreeStore t;
    const ItemKey a = t.add(kRootItem, "a");
    const ItemKey x = t.add(a, "x");
    const ItemKey b = t.add(kRootItem, "b");
    ScopedConnection c = t.childMoved.connect([](ItemKey, std::size_t, ItemKey, std::size_t) {
        throw std::runtime_error("boom");
    });
    TreeLog l(t);
    CHECK_THROWS_AS(t.move(x, b, 0), std::runtime_error);
    CHECK(t.parentOf(x) == b);
    CHECK(t.indexOf(x) == 0u);
    CHECK(t.childCount(a) == 0);
    CHECK(l.log.empty());
    CHECK(t.size() == 3);
}

TEST_CASE("moveRows gathers rows at a gap counted before the move") {
    struct Case {
        Keys rows;
        std::size_t gap;
        std::string after;
        std::size_t signals;
    };
    const std::vector<Case> cases{
        {{0, 1, 3}, 6, "CEFABDGH", 2},              // above, two blocks
        {{4, 6, 7}, 1, "AEGHBCDF", 2},              // below
        {{0, 2, 5, 7}, 4, "BDACFHEG", 4},           // on both sides
        {{2, 3, 4}, 3, "ABCDEFGH", 0},              // the gap inside the block
        {{2, 3, 4}, 2, "ABCDEFGH", 0},              // at its start
        {{2, 3, 4}, 5, "ABCDEFGH", 0},              // at its end
        {{1, 3, 4, 6}, 4, "ACBDEGFH", 2},           // inside a block of a larger set
        {{0, 1, 2, 3, 4, 5, 6, 7}, 3, "ABCDEFGH", 0},
        {{3}, 0, "DABCEFGH", 1},
        {{3}, 8, "ABCEFGHD", 1},
        {{3}, static_cast<std::size_t>(-1), "ABCEFGHD", 1},  // past the end
        {{6, 1, 4}, 0, "BEGACDFH", 3},              // any order
        {{1, 4, 1, 4, 4}, 0, "BEACDFGH", 2},        // repeats
        {{99, 2, 8, static_cast<ItemKey>(-1)}, 0, "CABDEFGH", 1},  // rows that do not exist
        {{}, 3, "ABCDEFGH", 0},
        {{50}, 3, "ABCDEFGH", 0},
    };
    for (const Case& c : cases) {
        CAPTURE(c.after);
        CAPTURE(c.gap);
        wb::StringListModel m({"A", "B", "C", "D", "E", "F", "G", "H"});
        ListLog l(m);
        m.moveRows(c.rows, c.gap);
        CHECK(joined(m) == c.after);
        CHECK(l.log.size() == c.signals);
        CHECK(std::ranges::all_of(l.log, [](const Rec& r) { return r.kind == "mov"; }));
    }
    wb::StringListModel none;
    none.moveRows(Keys{0}, 0);
    CHECK(none.rowCount() == 0);
}

TEST_CASE("each step of moveRows is a move of its own") {
    wb::StringListModel m({"A", "B", "C", "D", "E", "F", "G", "H"});
    std::vector<std::string> mirror{"A", "B", "C", "D", "E", "F", "G", "H"};
    ScopedConnection c = m.rowsMoved.connect([&](std::size_t first, std::size_t count, std::size_t to) {
        const auto at = mirror.begin() + static_cast<std::ptrdiff_t>(first);
        const std::vector<std::string> block(at, at + static_cast<std::ptrdiff_t>(count));
        mirror.erase(at, at + static_cast<std::ptrdiff_t>(count));
        mirror.insert(mirror.begin() + static_cast<std::ptrdiff_t>(to), block.begin(), block.end());
        std::string now;
        for (const std::string& s : mirror) now += s;
        CHECK(joined(m) == now);
    });
    m.moveRows(Keys{0, 2, 5, 7}, 4);
    CHECK(joined(m) == "BDACFHEG");
}

TEST_CASE("random moveRows match a plain vector") {
    std::mt19937 rng(7);
    for (int round = 0; round < 400; ++round) {
        const std::size_t n = 1 + rng() % 12;
        std::vector<std::string> plain;
        for (std::size_t i = 0; i < n; ++i) plain.push_back(std::string(1, static_cast<char>('a' + i)));
        wb::StringListModel m(plain);
        Keys rows;
        for (std::size_t i = 0; i < n + 2; ++i)
            if (rng() % 2 == 0) rows.push_back(i);
        std::ranges::shuffle(rows, rng);
        const std::size_t gap = rng() % (n + 2);
        std::string expected, moved, tail;
        for (std::size_t i = 0; i < n; ++i) {
            const bool taken = std::ranges::find(rows, static_cast<ItemKey>(i)) != rows.end();
            (taken ? moved : i < gap ? expected : tail) += plain[i];
        }
        expected += moved + tail;
        m.moveRows(rows, gap);
        CHECK(joined(m) == expected);
    }
}

TEST_CASE("moveRows stops when a handler changes the rows") {
    // The rows not moved yet are numbers: after another change they may name other rows.
    const auto run = [](const std::function<void(wb::StringListModel&)>& change) {
        auto m = std::make_shared<wb::StringListModel>(std::vector<std::string>{"A", "B", "C", "D", "E", "F"});
        int moves = 0;
        ScopedConnection c = m->rowsMoved.connect([&](std::size_t, std::size_t, std::size_t) {
            if (++moves == 1) change(*m);
        });
        m->moveRows(Keys{1, 3, 5}, 0);
        return joined(*m);
    };
    CHECK(run([](wb::StringListModel&) {}) == "BDFACE");
    CHECK(run([](wb::StringListModel& m) { m.insert(0, "x"); }) == "xBACDEF");
    CHECK(run([](wb::StringListModel& m) { m.remove(4); }) == "BACDF");
    CHECK(run([](wb::StringListModel& m) { m.setRows({"1", "2", "3", "4", "5", "6"}); }) == "123456");
    CHECK(run([](wb::StringListModel& m) { m.set(0, "b"); }) == "bDFACE");     // the rows stayed
    CHECK(run([](wb::StringListModel& m) { m.remove(0, 0); }) == "BDFACE");    // nothing changed
}

TEST_CASE("moveRows keeps the moves made when a handler throws") {
    wb::StringListModel m({"A", "B", "C", "D", "E", "F"});
    ScopedConnection c = m.rowsMoved.connect([](std::size_t, std::size_t, std::size_t) { throw std::runtime_error("boom"); });
    CHECK_THROWS_AS(m.moveRows(Keys{1, 3}, 0), std::runtime_error);
    CHECK(joined(m) == "BACDEF");
}

TEST_CASE("a handler may let the model go in the middle of moveRows and moveItems") {
    auto m = std::make_shared<wb::StringListModel>(std::vector<std::string>{"A", "B", "C", "D"});
    int moves = 0;
    m->rowsMoved.connect([&](std::size_t, std::size_t, std::size_t) {
        ++moves;
        m.reset();
    });
    m->moveRows(Keys{1, 3}, 0);
    CHECK(moves == 1);
    auto t = std::make_shared<wb::TreeStore>();
    t->add(kRootItem, "a");
    const Keys items{t->add(kRootItem, "b"), t->add(kRootItem, "c")};
    t->childMoved.connect([&](ItemKey, std::size_t, ItemKey, std::size_t) {
        ++moves;
        t.reset();
    });
    t->moveItems(items, kRootItem, 0);
    CHECK(moves == 2);
}

TEST_CASE("moveItems gathers items under a parent in tree order") {
    using L = Letters;
    struct Case {
        std::function<Keys(const L&)> items;
        ItemKey L::* parent;  // null: the root
        std::size_t index;
        std::string after;
        int moves;
    };
    const std::vector<Case> cases{
        {[](const L& f) { return Keys{f.a, f.b}; }, nullptr, 4, "cda(x(uv)yz)b(p)", 2},       // above
        {[](const L& f) { return Keys{f.c, f.d}; }, nullptr, 1, "a(x(uv)yz)cdb(p)", 2},       // below
        {[](const L& f) { return Keys{f.a, f.d}; }, nullptr, 2, "b(p)a(x(uv)yz)dc", 2},       // both sides
        {[](const L& f) { return Keys{f.b, f.c}; }, nullptr, 2, "a(x(uv)yz)b(p)cd", 0},       // inside
        {[](const L& f) { return Keys{f.b, f.c}; }, nullptr, 1, "a(x(uv)yz)b(p)cd", 0},
        {[](const L& f) { return Keys{f.b, f.c}; }, nullptr, 3, "a(x(uv)yz)b(p)cd", 0},
        {[](const L& f) { return Keys{f.a, f.b, f.c, f.d}; }, nullptr, 2, "a(x(uv)yz)b(p)cd", 0},
        {[](const L& f) { return Keys{f.d, f.z, f.u}; }, &L::b, 0, "a(x(v)y)b(uzdp)c", 3},    // from anywhere
        {[](const L& f) { return Keys{f.d, f.z, f.u}; }, &L::b, 99, "a(x(v)y)b(puzd)c", 3},   // past the end
        {[](const L& f) { return Keys{f.u, f.x, f.v}; }, &L::b, 1, "a(yz)b(px(uv))cd", 1},    // with their parent
        {[](const L& f) { return Keys{f.u, f.a}; }, &L::d, 0, "b(p)cd(a(x(uv)yz))", 1},       // a grandparent
        {[](const L& f) { return Keys{f.z, f.z, 77, kRootItem}; }, &L::a, 0, "a(zx(uv)y)b(p)cd", 1},
        {[](const L&) { return Keys{77}; }, nullptr, 0, "a(x(uv)yz)b(p)cd", 0},
        {[](const L&) { return Keys{}; }, nullptr, 0, "a(x(uv)yz)b(p)cd", 0},
    };
    for (const Case& c : cases) {
        CAPTURE(c.after);
        L f;
        CHECK(f.t.moveItems(c.items(f), c.parent ? f.*c.parent : kRootItem, c.index));
        CHECK(shape(f.t) == c.after);
        CHECK(f.moves == c.moves);
    }
}

TEST_CASE("moveItems refuses a target inside an item and then moves nothing") {
    Letters f;
    const std::string before = shape(f.t);
    CHECK_FALSE(f.t.moveItems(Keys{f.d, f.a}, f.x, 0));
    CHECK_FALSE(f.t.moveItems(Keys{f.c, f.b}, f.b, 0));
    CHECK_FALSE(f.t.moveItems(Keys{f.c}, 77, 0));  // no such parent
    CHECK(shape(f.t) == before);
    CHECK(f.moves == 0);
}

TEST_CASE("random moveItems match a plain tree") {
    std::mt19937 rng(11);
    for (int round = 0; round < 300; ++round) {
        // The plain tree: each parent's children, by key.
        wb::TreeStore t;
        std::vector<Keys> kids(1);
        const std::size_t n = 2 + rng() % 12;
        for (std::size_t i = 0; i < n; ++i) {
            const ItemKey parent = rng() % (i + 1);
            const ItemKey k = t.add(parent, std::string(1, static_cast<char>('a' + i)));
            REQUIRE(k == i + 1);
            kids.emplace_back();
            kids[parent].push_back(k);
        }
        Keys items;
        for (ItemKey k = 1; k <= n; ++k)
            if (rng() % 3 == 0) items.push_back(k);
        std::ranges::shuffle(items, rng);
        const auto listed = [&](ItemKey k) { return std::ranges::find(items, k) != items.end(); };
        const ItemKey into = rng() % (n + 1);
        const std::size_t index = rng() % (kids[into].size() + 2);
        // The top items in tree order, and whether `into` is inside one.
        Keys tops;
        bool refused = false;
        std::function<void(ItemKey, bool)> walk = [&](ItemKey k, bool inside) {
            if (k != kRootItem && listed(k)) {
                if (!inside) tops.push_back(k);
                inside = true;
            }
            if (k == into) refused = inside;
            for (ItemKey c : kids[k]) walk(c, inside);
        };
        walk(kRootItem, false);
        if (!refused) {
            Keys before, after;
            for (std::size_t i = 0; i < kids[into].size(); ++i)
                if (!listed(kids[into][i])) (i < index ? before : after).push_back(kids[into][i]);
            for (Keys& k : kids) std::erase_if(k, [&](ItemKey c) { return std::ranges::find(tops, c) != tops.end(); });
            before.insert(before.end(), tops.begin(), tops.end());
            before.insert(before.end(), after.begin(), after.end());
            kids[into] = before;
        }
        std::function<std::string(ItemKey)> plain = [&](ItemKey parent) {
            std::string s;
            for (ItemKey k : kids[parent]) {
                s += static_cast<char>('a' + (k - 1));
                if (!kids[k].empty()) s += "(" + plain(k) + ")";
            }
            return s;
        };
        CHECK(t.moveItems(items, into, index) == !refused);
        CHECK(shape(t) == plain(kRootItem));
        for (std::size_t i = 0; i < t.childCount(into); ++i) CHECK(t.indexOf(t.child(into, i)) == i);
    }
}

TEST_CASE("moveItems goes on with its own items when a handler changes the store") {
    // Keys name the same item whatever else changed.
    const auto run = [](const std::function<void(Letters&)>& change) {
        Letters f;
        ScopedConnection c = f.t.childMoved.connect([&](ItemKey, std::size_t, ItemKey, std::size_t) {
            if (f.moves == 1) change(f);
        });
        CHECK(f.t.moveItems(Keys{f.x, f.c, f.d}, f.b, 0));  // d goes first, then c, then x
        return shape(f.t);
    };
    CHECK(run([](Letters&) {}) == "a(yz)b(x(uv)cdp)");
    CHECK(run([](Letters& f) { f.t.add(f.b, "n", std::nullopt, 0); }) == "a(yz)b(nx(uv)cdp)");
    CHECK(run([](Letters& f) { f.t.remove(f.c); }) == "a(yz)b(x(uv)dp)");      // an item still to move
    CHECK(run([](Letters& f) { f.t.remove(f.d); }) == "a(yz)b(x(uv)cp)");      // the one just moved
    CHECK(run([](Letters& f) { f.t.move(f.d, kRootItem, 9); }) == "a(yz)b(x(uv)cp)d");
    CHECK(run([](Letters& f) { f.t.remove(f.d); f.t.remove(f.p); }) == "a(yz)b(x(uv)c)");
    CHECK(run([](Letters& f) { f.t.remove(f.b); }) == "a(x(uv)yz)c");          // the target
    CHECK(run([](Letters& f) { f.t.move(f.b, f.c, 0); }) == "a(yz)c(b(x(uv)dp))");  // c would hold itself
}

TEST_CASE("moveItems keeps the moves made when a handler throws") {
    Letters f;
    ScopedConnection c = f.t.childMoved.connect([](ItemKey, std::size_t, ItemKey, std::size_t) { throw std::runtime_error("boom"); });
    CHECK_THROWS_AS(f.t.moveItems(Keys{f.c, f.d}, f.b, 0), std::runtime_error);
    CHECK(shape(f.t) == "a(x(uv)yz)b(dp)c");
}

// ---- Disabled rows ----

TEST_CASE("a StringListModel's disabled rows keep with their text") {
    wb::StringListModel m({"a", "b", "c", "d", "e"});
    const auto off = [&] {
        std::string s;
        for (std::size_t i = 0; i < m.rowCount(); ++i)
            if (!m.enabled(i)) s += m.at(i);
        return s;
    };
    ListLog log(m);
    CHECK(off().empty());
    CHECK(m.enabled(99));
    CHECK(&m.setEnabled(1, false) == &m);
    m.setEnabled(3, false);
    CHECK(log.log == Log{{"chg", 0, 1, 1}, {"chg", 0, 3, 1}});
    m.setEnabled(3, false);  // no change, no signal
    m.setEnabled(0, true);
    CHECK(log.log.size() == 2);
    CHECK(off() == "bd");
    m.insert(1, "x");
    CHECK(off() == "bd");
    m.insert(99, "y");
    CHECK(off() == "bd");
    m.move(2, 2, 0);  // "bc" to the front
    CHECK(joined(m) == "bcaxdey");
    CHECK(off() == "bd");
    m.move(0, 1, 5);
    CHECK(off() == "db");
    m.moveRows(Keys{1, 4}, 0);
    CHECK(off() == "db");
    m.set(m.rowCount() - 1, "z");
    CHECK(off() == "db");
    m.remove(0, 1);
    CHECK(off() == "db");
    for (std::size_t i = 0; i < m.rowCount(); ++i)
        if (m.at(i) == "b") {
            m.remove(i, 1);
            break;
        }
    CHECK(off() == "d");
    for (std::size_t i = 0; i < m.rowCount(); ++i)
        if (m.at(i) == "d") m.setEnabled(i, true);
    CHECK(off().empty());
    m.setEnabled(0, false);
    m.setRows({"p", "q"});
    CHECK(off().empty());
    CHECK_THROWS_AS(m.setEnabled(2, false), std::out_of_range);
}

TEST_CASE("a TreeStore's disabled items keep their state through a move, and children have their own") {
    wb::TreeStore t;
    const ItemKey a = t.add(kRootItem, "a"), a1 = t.add(a, "a1"), b = t.add(kRootItem, "b");
    TreeLog log(t);
    t.setEnabled(a, false);
    CHECK(log.log == Log{{"chg", a, 0, 0}});
    t.setEnabled(a, false);
    t.setEnabled(b, true);
    t.setEnabled(12345, false);
    CHECK(log.log.size() == 1);
    CHECK_FALSE(t.enabled(a));
    CHECK(t.enabled(a1));
    CHECK(t.enabled(12345));
    REQUIRE(t.move(a, b, 0));
    CHECK_FALSE(t.enabled(a));
    t.setEnabled(a, true);
    CHECK(t.enabled(a));
}
