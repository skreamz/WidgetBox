#include <doctest/doctest.h>

#include <memory>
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
