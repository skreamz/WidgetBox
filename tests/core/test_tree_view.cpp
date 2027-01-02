#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/item_selection.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/tree_view.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::ItemKey;
using wb::ItemSelection;
using wb::Key;
using wb::Modifiers;
using wb::PointerAction;
using wb::PointerType;
using wb::SelectionMode;
using wb::TreeView;
using wb::ViewItem;
using Currents = std::vector<std::optional<ItemKey>>;

constexpr Modifiers kAlt{.alt = true};

// Drives a window's input.
struct Driver {
    wb::Context& ctx;
    wb::Window& win;

    void pointer(PointerAction a, wb::Vec2 p, Modifiers m = {}, int clicks = 1, PointerType t = PointerType::Mouse) {
        wb::PointerEvent e{a, t, p, 0, 0};
        e.clicks = a == PointerAction::Down ? clicks : 0;
        e.mods = m;
        ctx.queueEvent(win.id(), e);
        ctx.update(0);
    }
    void click(wb::Vec2 p, Modifiers m = {}, int clicks = 1) {
        pointer(PointerAction::Down, p, m, clicks);
        pointer(PointerAction::Up, p, m);
    }
    void key(Key k, Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
        ctx.update(0);
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, m});
        ctx.update(0);
    }
};

// A (A1, A2, A3 (A3a)) and B, in a 300 x 200 window filled by a TreeView of 20-unit rows.
struct Fixture {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    TreeView& tree = win.root().add<TreeView>();
    std::shared_ptr<wb::TreeStore> store = std::make_shared<wb::TreeStore>();
    Driver in{ctx, win};
    ItemKey A = 0, A1 = 0, A2 = 0, A3 = 0, A3a = 0, B = 0;
    int selections = 0;
    Currents currents;
    std::vector<ItemKey> activations;
    std::vector<std::string> log;  // expanding/expanded/collapsed, as "<signal> <text>"

    Fixture() {
        ctx.setAppleModifiers(false);
        A = store->add(wb::kRootItem, "A");
        A1 = store->add(A, "A1");
        A2 = store->add(A, "A2");
        A3 = store->add(A, "A3");
        A3a = store->add(A3, "A3a");
        B = store->add(wb::kRootItem, "B");
        tree.setRowHeight(20);
        tree.setModel(store);
        tree.onSelectionChanged([this] { ++selections; })
            .onCurrentChanged([this](std::optional<ItemKey> k) { currents.push_back(k); })
            .onActivated([this](ItemKey k) { activations.push_back(k); })
            .onExpanding([this](ItemKey k) { log.push_back("expanding " + store->text(k, 0)); })
            .onExpanded([this](ItemKey k) { log.push_back("expanded " + store->text(k, 0)); })
            .onCollapsed([this](ItemKey k) { log.push_back("collapsed " + store->text(k, 0)); });
        ctx.update(0);
    }
    // The texts of the shown rows, in order (bound after an update).
    std::vector<std::string> rows() {
        ctx.update(0);
        std::vector<std::string> out;
        for (std::size_t i = 0; i < tree.count(); ++i) {
            ViewItem* it = tree.itemAt(i);
            out.push_back(it ? it->text() : "?");
        }
        return out;
    }
    // A point on row i's text, and on its branch arrow (20-unit rows, unscrolled).
    wb::Vec2 rowAt(std::size_t i) const { return {200, static_cast<float>(i) * 20 + 10}; }
    wb::Vec2 arrowAt(std::size_t i) {
        ViewItem* it = tree.itemAt(i);
        REQUIRE(it);
        const wb::Insets pad = it->style().padding;
        return {it->bounds().x + pad.left + static_cast<float>(it->depth()) * 16 + 6,
                static_cast<float>(i) * 20 + 10};
    }
    std::vector<ItemSelection::Range> ranges() const {
        auto r = tree.selection().ranges();
        return {r.begin(), r.end()};
    }
};

using Rows = std::vector<std::string>;

// A root with one item (id 1) holding `children` leaves (ids 2...); counts the calls a view makes.
struct CountingTree : wb::TreeModel {
    std::size_t children;
    mutable int childCountCalls = 0, childCalls = 0, hasChildrenCalls = 0, textCalls = 0;
    explicit CountingTree(std::size_t n) : children(n) {}
    std::size_t childCount(ItemKey parent) const override {
        ++childCountCalls;
        if (parent == wb::kRootItem) return 1;
        return parent == 1 ? children : 0;
    }
    ItemKey child(ItemKey parent, std::size_t index) const override {
        ++childCalls;
        return parent == wb::kRootItem ? 1 : 2 + index;
    }
    bool hasChildren(ItemKey item) const override {
        ++hasChildrenCalls;
        return item == 1;
    }
    std::string text(ItemKey item, std::size_t) const override {
        ++textCalls;
        return "Item " + std::to_string(item);
    }
    void zero() const { childCountCalls = childCalls = hasChildrenCalls = textCalls = 0; }
};

// A host's own tree. With `split` it reports a move as a removal and an insertion of the same id.
// Handlers may change it from any of its signals.
struct NamedTree : wb::TreeModel {
    std::unordered_map<ItemKey, std::vector<ItemKey>> kids;
    std::unordered_map<ItemKey, std::string> names;
    bool split = false;

    std::size_t childCount(ItemKey parent) const override {
        const auto it = kids.find(parent);
        return it == kids.end() ? 0 : it->second.size();
    }
    ItemKey child(ItemKey parent, std::size_t index) const override { return kids.at(parent).at(index); }
    std::string text(ItemKey item, std::size_t) const override { return names.at(item); }
    std::optional<bool> hasItem(ItemKey key) const override {
        return key == wb::kRootItem || std::ranges::contains(items(), key);
    }
    // Every item, depth first.
    std::vector<ItemKey> items(ItemKey under = wb::kRootItem) const {
        std::vector<ItemKey> out;
        for (std::size_t i = 0; i < childCount(under); ++i) {
            const ItemKey k = child(under, i);
            out.push_back(k);
            const std::vector<ItemKey> below = items(k);
            out.insert(out.end(), below.begin(), below.end());
        }
        return out;
    }

    std::pair<ItemKey, std::size_t> placeOf(ItemKey item) const {
        for (const auto& [parent, list] : kids)
            for (std::size_t i = 0; i < list.size(); ++i)
                if (list[i] == item) return {parent, i};
        FAIL("no such item");
        return {};
    }
    ItemKey add(ItemKey parent, std::string name, std::size_t index = wb::Widget::npos) {
        const ItemKey id = names.size() + 1;
        names[id] = std::move(name);
        put(id, parent, std::min(index, kids[parent].size()));
        return id;
    }
    void remove(ItemKey item) {
        const auto [parent, index] = take(item);
        childrenRemoved.emit(parent, index, 1);
    }
    void move(ItemKey item, ItemKey to, std::size_t index) {
        const auto [parent, old] = take(item);
        if (split) childrenRemoved.emit(parent, old, 1);
        if (hasItem(to) != std::optional<bool>(true)) return;  // a handler removed the new parent
        index = std::min(index, kids[to].size());
        if (split) {
            put(item, to, index);
            return;
        }
        kids[to].insert(kids[to].begin() + static_cast<std::ptrdiff_t>(index), item);
        childMoved.emit(parent, old, to, index);
    }

private:
    std::pair<ItemKey, std::size_t> take(ItemKey item) {
        const auto place = placeOf(item);
        std::vector<ItemKey>& list = kids[place.first];
        list.erase(list.begin() + static_cast<std::ptrdiff_t>(place.second));
        return place;
    }
    void put(ItemKey item, ItemKey parent, std::size_t index) {
        kids[parent].insert(kids[parent].begin() + static_cast<std::ptrdiff_t>(index), item);
        childrenInserted.emit(parent, index, 1);
    }
};

}  // namespace

TEST_CASE("a tree shows top-level items collapsed") {
    Fixture f;
    CHECK(f.tree.count() == 2);
    CHECK(f.rows() == Rows{"A", "B"});
    CHECK(f.tree.typeName() == "TreeView");
    CHECK(f.tree.role() == wb::Role::TreeView);
    REQUIRE(f.tree.itemAt(0));
    CHECK(f.tree.itemAt(0)->typeName() == "TreeRow");
    CHECK(f.tree.itemAt(0)->key() == f.A);
    CHECK(f.tree.itemAt(0)->branch() == ViewItem::Branch::Collapsed);
    CHECK(f.tree.itemAt(1)->branch() == ViewItem::Branch::Leaf);
    CHECK_FALSE(f.tree.isExpanded(f.A));
    CHECK(f.log.empty());
}

TEST_CASE("expanding inserts the children below their parent at depth 1") {
    Fixture f;
    f.tree.expand(f.A);
    CHECK(f.tree.count() == 5);
    CHECK(f.rows() == Rows{"A", "A1", "A2", "A3", "B"});
    REQUIRE(f.tree.itemAt(1));
    CHECK(f.tree.itemAt(1)->depth() == 1);
    CHECK(f.tree.itemAt(1)->key() == f.A1);
    CHECK(f.tree.itemAt(0)->branch() == ViewItem::Branch::Expanded);
    CHECK(f.tree.itemAt(3)->branch() == ViewItem::Branch::Collapsed);
    CHECK(f.tree.isExpanded(f.A));
    CHECK(f.log == Rows{"expanding A", "expanded A"});
    f.tree.expand(f.A);  // already expanded: nothing
    CHECK(f.log.size() == 2);
    CHECK(f.tree.depthOf(f.A1) == 1u);
    CHECK(f.tree.depthOf(f.A) == 0u);
    CHECK(f.tree.parentOf(f.A2) == f.A);
    CHECK(f.tree.parentOf(f.A) == wb::kRootItem);
    CHECK_FALSE(f.tree.parentOf(f.A3a));  // not shown
    CHECK_FALSE(f.tree.depthOf(f.A3a));
}

TEST_CASE("expanding emits expanding first so a lazy model can fill the children") {
    Fixture f;
    // A lazy item: reports children before it has them.
    struct Lazy : wb::TreeStore {
        ItemKey lazy = 0;
        bool hasChildren(ItemKey item) const override { return item == lazy || TreeStore::hasChildren(item); }
    };
    auto lazy = std::make_shared<Lazy>();
    const ItemKey L = lazy->add(wb::kRootItem, "L");
    lazy->lazy = L;
    f.tree.setModel(lazy);
    std::vector<std::string> order;
    f.tree.onExpanding([&](ItemKey k) {
        order.push_back("expanding");
        if (k == L && lazy->childCount(L) == 0) {
            lazy->add(L, "L1");
            lazy->add(L, "L2");
        }
    });
    f.tree.onExpanded([&](ItemKey) { order.push_back("expanded"); });
    f.ctx.update(0);
    REQUIRE(f.tree.itemAt(0));
    CHECK(f.tree.itemAt(0)->branch() == ViewItem::Branch::Collapsed);
    f.tree.expand(L);
    CHECK(order == Rows{"expanding", "expanded"});
    CHECK(f.tree.count() == 3);
    CHECK(f.rows() == Rows{"L", "L1", "L2"});
    CHECK(f.tree.itemAt(1)->depth() == 1);
}

TEST_CASE("collapsing removes the descendants, deselects them and moves current to the collapsed item") {
    Fixture f;
    f.tree.setSelectionMode(SelectionMode::Multi);
    f.tree.expand(f.A);
    f.tree.expand(f.A3);
    CHECK(f.rows() == Rows{"A", "A1", "A2", "A3", "A3a", "B"});
    ItemSelection s;
    s.add(f.A2, f.A2);
    s.add(f.A3a, f.A3a);
    s.add(f.B, f.B);
    f.tree.setSelection(s);
    REQUIRE(f.tree.setCurrent(f.A3a));
    f.selections = 0;
    f.currents.clear();
    f.log.clear();
    f.tree.collapse(f.A);
    CHECK(f.tree.count() == 2);
    CHECK(f.rows() == Rows{"A", "B"});
    CHECK(f.ranges() == std::vector<ItemSelection::Range>{{f.B, f.B}});
    CHECK(f.selections == 1);
    CHECK(f.tree.current() == f.A);
    CHECK(f.currents == Currents{f.A});
    CHECK(f.log == Rows{"collapsed A"});
    CHECK_FALSE(f.tree.isExpanded(f.A));
    CHECK(f.tree.isExpanded(f.A3));  // remembered
    CHECK(f.tree.itemAt(0)->branch() == ViewItem::Branch::Collapsed);
    f.tree.collapse(f.A);  // already collapsed: nothing
    CHECK(f.log.size() == 1);
}

TEST_CASE("re-expanding restores the expansion of descendants") {
    Fixture f;
    f.tree.expand(f.A);
    f.tree.expand(f.A3);
    f.tree.collapse(f.A);
    f.log.clear();
    f.tree.expand(f.A);
    CHECK(f.rows() == Rows{"A", "A1", "A2", "A3", "A3a", "B"});
    CHECK(f.tree.itemAt(4)->depth() == 2);
    CHECK(f.tree.itemAt(3)->branch() == ViewItem::Branch::Expanded);
    // expanding for every item whose children are read (P18); expanded only for A.
    CHECK(f.log == Rows{"expanding A", "expanding A3", "expanded A"});
    // An item expanded before it shows is remembered too.
    const ItemKey X = f.store->add(f.B, "X");
    f.store->add(X, "X1");
    f.tree.expand(X);
    CHECK(f.tree.isExpanded(X));
    CHECK(f.tree.count() == 6);
    f.tree.expand(f.B);
    CHECK(f.rows() == Rows{"A", "A1", "A2", "A3", "A3a", "B", "X", "X1"});
}

TEST_CASE("Right expands then moves to the first child, Left collapses then moves to the parent") {
    Fixture f;
    f.tree.focus();
    REQUIRE(f.tree.setCurrent(f.A));
    f.in.key(Key::Right);
    CHECK(f.tree.isExpanded(f.A));
    CHECK(f.tree.current() == f.A);
    f.in.key(Key::Right);
    CHECK(f.tree.current() == f.A1);
    CHECK(f.tree.isSelected(f.A1));
    f.in.key(Key::Right);  // a leaf: stays
    CHECK(f.tree.current() == f.A1);
    f.in.key(Key::Left);
    CHECK(f.tree.current() == f.A);
    CHECK(f.tree.isExpanded(f.A));
    f.in.key(Key::Left);
    CHECK_FALSE(f.tree.isExpanded(f.A));
    CHECK(f.tree.count() == 2);
    CHECK(f.tree.current() == f.A);
    f.in.key(Key::Down);  // the arrows still move
    CHECK(f.tree.current() == f.B);
}

TEST_CASE("a click on the branch arrow toggles without changing the selection") {
    Fixture f;
    f.in.click(f.rowAt(1));
    CHECK(f.tree.isSelected(f.B));
    CHECK(f.tree.current() == f.B);
    f.selections = 0;
    f.in.click(f.arrowAt(0));
    CHECK(f.tree.isExpanded(f.A));
    CHECK(f.tree.count() == 5);
    CHECK(f.selections == 0);
    CHECK(f.tree.isSelected(f.B));
    CHECK_FALSE(f.tree.isSelected(f.A));
    CHECK(f.tree.current() == f.B);
    f.in.click(f.arrowAt(0));
    CHECK_FALSE(f.tree.isExpanded(f.A));
    CHECK(f.tree.count() == 2);
    CHECK(f.selections == 0);
    // A touch tap on the arrow toggles on its release.
    f.in.pointer(PointerAction::Down, f.arrowAt(0), {}, 1, PointerType::Touch);
    CHECK_FALSE(f.tree.isExpanded(f.A));
    f.in.pointer(PointerAction::Up, f.arrowAt(0), {}, 0, PointerType::Touch);
    CHECK(f.tree.isExpanded(f.A));
    CHECK(f.tree.isSelected(f.B));
}

TEST_CASE("Alt+click on the arrow expands the whole subtree") {
    Fixture f;
    f.in.click(f.arrowAt(0), kAlt);
    CHECK(f.tree.isExpanded(f.A));
    CHECK(f.tree.isExpanded(f.A3));
    CHECK_FALSE(f.tree.isExpanded(f.A1));  // a leaf
    CHECK(f.rows() == Rows{"A", "A1", "A2", "A3", "A3a", "B"});
    f.in.click(f.arrowAt(0), kAlt);
    CHECK_FALSE(f.tree.isExpanded(f.A));
    CHECK_FALSE(f.tree.isExpanded(f.A3));
    CHECK(f.tree.count() == 2);
    // On an expanded item, a recursive expand adds the collapsed descendants in place.
    f.tree.expand(f.A);
    CHECK(f.tree.count() == 5);
    f.tree.setSelectionMode(SelectionMode::Multi);
    REQUIRE(f.tree.setCurrent(f.A2));
    f.currents.clear();
    f.tree.expand(f.A, true);
    CHECK(f.rows() == Rows{"A", "A1", "A2", "A3", "A3a", "B"});
    CHECK(f.tree.current() == f.A2);
    CHECK(f.currents.empty());
}

TEST_CASE("a double click on a parent toggles it and activates it") {
    Fixture f;
    f.in.click(f.rowAt(0), {}, 1);
    f.in.click(f.rowAt(0), {}, 2);
    CHECK(f.tree.isExpanded(f.A));
    CHECK(f.activations == std::vector<ItemKey>{f.A});
    f.in.click(f.rowAt(0), {}, 2);
    CHECK_FALSE(f.tree.isExpanded(f.A));
    CHECK(f.activations == std::vector<ItemKey>{f.A, f.A});
    f.tree.setExpandOnDoubleClick(false);
    f.in.click(f.rowAt(0), {}, 2);
    CHECK_FALSE(f.tree.isExpanded(f.A));
    CHECK(f.activations.size() == 3);
}

TEST_CASE("children inserted under an expanded parent appear in place") {
    Fixture f;
    f.tree.expand(f.A);
    f.tree.setSelectionMode(SelectionMode::Multi);
    REQUIRE(f.tree.setCurrent(f.A2));
    const ItemKey N = f.store->add(f.A, "N", std::nullopt, 1);
    CHECK(f.rows() == Rows{"A", "A1", "N", "A2", "A3", "B"});
    CHECK(f.tree.itemAt(2)->depth() == 1);
    CHECK(f.tree.current() == f.A2);
    CHECK(f.tree.currentIndex() == 3u);
    f.store->add(f.A, "Z");  // appended after A3's subtree
    CHECK(f.rows() == Rows{"A", "A1", "N", "A2", "A3", "Z", "B"});
    // A moved item keeps its remembered expansion where it lands.
    const ItemKey X = f.store->add(f.B, "X");
    f.store->add(X, "X1");
    f.tree.expand(X);
    f.log.clear();
    REQUIRE(f.store->move(X, f.A, 0));
    CHECK(f.rows() == Rows{"A", "X", "X1", "A1", "N", "A2", "A3", "Z", "B"});
    CHECK(f.tree.itemAt(2)->depth() == 2);
    CHECK(f.log == Rows{"expanding X"});
    CHECK(f.tree.parentOf(N) == f.A);
}

TEST_CASE("children added under a collapsed parent only show its branch arrow") {
    Fixture f;
    REQUIRE(f.tree.itemAt(1));
    CHECK(f.tree.itemAt(1)->branch() == ViewItem::Branch::Leaf);
    f.store->add(f.B, "B1");
    f.ctx.update(0);
    CHECK(f.tree.count() == 2);
    CHECK(f.tree.itemAt(1)->branch() == ViewItem::Branch::Collapsed);
    CHECK(f.log.empty());
}

TEST_CASE("removing an item removes its visible subtree and its selection") {
    Fixture f;
    f.tree.setSelectionMode(SelectionMode::Multi);
    f.tree.expand(f.A);
    f.tree.expand(f.A3);
    ItemSelection s;
    s.add(f.A3, f.A3);
    s.add(f.A3a, f.A3a);
    s.add(f.B, f.B);
    s.add(f.A1, f.A1);
    f.tree.setSelection(s);
    REQUIRE(f.tree.setCurrent(f.A3a));
    f.selections = 0;
    f.currents.clear();
    f.store->remove(f.A3);
    CHECK(f.rows() == Rows{"A", "A1", "A2", "B"});
    std::vector<ItemSelection::Range> want{{f.A1, f.A1}, {f.B, f.B}};
    CHECK(f.ranges() == want);
    CHECK(f.selections == 1);
    CHECK(f.tree.current() == f.B);  // the row now at its index, as in a list
    CHECK(f.currents == Currents{f.B});
    CHECK_FALSE(f.tree.isExpanded(f.A3));
    // Removing the last child leaves the parent without an arrow.
    f.store->remove(f.A1);
    f.store->remove(f.A2);
    CHECK(f.rows() == Rows{"A", "B"});
    CHECK(f.tree.itemAt(0)->branch() == ViewItem::Branch::Leaf);
    // A top-level item.
    f.store->remove(f.A);
    CHECK(f.rows() == Rows{"B"});
}

TEST_CASE("selection keys are item ids and survive expanding above them") {
    Fixture f;
    f.in.click(f.rowAt(1));
    CHECK(f.ranges() == std::vector<ItemSelection::Range>{{f.B, f.B}});
    f.selections = 0;
    f.tree.expand(f.A);
    f.tree.expand(f.A3);
    CHECK(f.selections == 0);
    CHECK(f.ranges() == std::vector<ItemSelection::Range>{{f.B, f.B}});
    CHECK(f.tree.current() == f.B);
    CHECK(f.tree.currentIndex() == 5u);
    f.ctx.update(0);
    REQUIRE(f.tree.itemAt(5));
    CHECK(f.tree.itemAt(5)->isSelected());
    CHECK_FALSE(f.tree.itemAt(1)->isSelected());
}

TEST_CASE("rows indent by depth") {
    Fixture f;
    f.tree.setDelegate({.create = [](ViewItem& item) -> wb::Widget& { return item.add<wb::Label>(""); },
                        .bind = [](ViewItem& item, wb::Widget& c) { static_cast<wb::Label&>(c).setText(item.text()); }});
    f.tree.expand(f.A);
    f.tree.expand(f.A3);
    f.ctx.update(0);
    ViewItem* top = f.tree.itemAt(0);
    ViewItem* deep = f.tree.itemAt(4);
    REQUIRE(top);
    REQUIRE(deep);
    REQUIRE(deep->content());
    CHECK(static_cast<wb::Label*>(deep->content())->text() == "A3a");
    CHECK(deep->content()->bounds().x == doctest::Approx(deep->bounds().x + deep->style().padding.left + 3 * 16));
    CHECK(top->content()->bounds().x == doctest::Approx(top->bounds().x + top->style().padding.left + 16));
    f.tree.setIndent(20);
    f.ctx.update(0);
    CHECK(deep->content()->bounds().x == doctest::Approx(deep->bounds().x + deep->style().padding.left + 3 * 20));
    // Under kBranchSize the effective indent is kBranchSize, so the arrow never overlaps the content.
    f.tree.setIndent(4);
    f.ctx.update(0);
    CHECK(f.tree.indent() == 4);
    CHECK(deep->content()->bounds().x == doctest::Approx(deep->bounds().x + deep->style().padding.left + 3 * 12));
}

TEST_CASE("a 100000-item tree expands with O(children) model calls and scrolls binding only visible rows") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    TreeView& tree = win.root().add<TreeView>();
    tree.setRowHeight(20);
    auto model = std::make_shared<CountingTree>(100000);
    tree.setModel(model);
    ctx.update(0);
    model->zero();
    tree.expand(1);
    CHECK(model->childCountCalls == 1);
    CHECK(model->childCalls == 100000);
    CHECK(model->hasChildrenCalls == 0);
    CHECK(model->textCalls == 0);
    CHECK(tree.count() == 100001);
    ctx.update(0);
    REQUIRE(tree.itemAt(1));
    CHECK(tree.itemAt(1)->text() == "Item 2");
    for (int step = 1; step <= 5; ++step) {
        model->zero();
        tree.setScrollOffset({0, 20.f * static_cast<float>(step)});
        ctx.update(0);
        CHECK(model->textCalls <= 3);
        CHECK(model->hasChildrenCalls <= 3);
        CHECK(model->childCalls == 0);
        CHECK(model->childCountCalls == 0);
    }
    // Collapsing reads nothing.
    model->zero();
    tree.collapse(1);
    CHECK(tree.count() == 1);
    CHECK(model->childCountCalls + model->childCalls + model->hasChildrenCalls + model->textCalls == 0);
}

TEST_CASE("a reset rebuilds from the root and clears the selection") {
    Fixture f;
    f.tree.expand(f.A);
    f.in.click(f.rowAt(1));
    CHECK(f.tree.isSelected(f.A1));
    f.selections = 0;
    f.currents.clear();
    f.store->add(wb::kRootItem, "C");
    f.store->reset.emit();
    CHECK(f.rows() == Rows{"A", "A1", "A2", "A3", "B", "C"});  // the expansion is remembered
    CHECK(f.tree.selection().empty());
    CHECK_FALSE(f.tree.current());
    CHECK(f.selections == 1);
    CHECK(f.currents == Currents{std::nullopt});
    // A new model forgets the expansion.
    auto other = std::make_shared<wb::TreeStore>();
    other->add(wb::kRootItem, "only");
    f.tree.setModel(other);
    CHECK(f.rows() == Rows{"only"});
    CHECK_FALSE(f.tree.isExpanded(f.A));
}

TEST_CASE("removing the tree from an expanding handler is safe") {
    SUBCASE("expand called by the host") {
        Fixture f;
        f.tree.onExpanding([&](ItemKey) { f.tree.remove(); });
        f.tree.expand(f.A);
        CHECK(f.win.root().children().empty());
        f.ctx.update(0);
    }
    SUBCASE("Right on the current row") {
        Fixture f;
        f.tree.focus();
        REQUIRE(f.tree.setCurrent(f.A));
        f.tree.onExpanding([&](ItemKey) { f.tree.remove(); });
        f.in.key(Key::Right);
        CHECK(f.win.root().children().empty());
    }
    SUBCASE("a remembered descendant") {
        Fixture f;
        f.tree.expand(f.A);
        f.tree.expand(f.A3);
        f.tree.collapse(f.A);
        f.tree.onExpanding([&](ItemKey k) {
            if (k == f.A3) f.tree.remove();
        });
        f.tree.expand(f.A);
        CHECK(f.win.root().children().empty());
    }
    SUBCASE("a collapse handler") {
        Fixture f;
        f.tree.expand(f.A);
        f.tree.onCollapsed([&](ItemKey) { f.tree.remove(); });
        f.tree.collapse(f.A, true);
        CHECK(f.win.root().children().empty());
    }
}

TEST_CASE("a model change from an expanding handler is applied") {
    Fixture f;
    f.tree.expand(f.A);
    f.tree.onExpanding([&](ItemKey k) {
        if (k == f.A3) f.store->remove(f.A1);  // a shown row, outside the subtree being read
    });
    f.tree.expand(f.A3);
    CHECK(f.rows() == Rows{"A", "A2", "A3", "A3a", "B"});
    // While the subtree of an inserted child is read.
    const ItemKey X = f.store->add(f.B, "X");
    f.store->add(X, "X1");
    f.tree.expand(X);
    f.tree.onExpanding([&](ItemKey k) {
        if (k == X && f.store->contains(f.A2)) f.store->remove(f.A2);
    });
    REQUIRE(f.store->move(X, f.A, 0));
    CHECK(f.rows() == Rows{"A", "X", "X1", "A3", "A3a", "B"});
    CHECK(f.tree.isExpanded(f.A));
    CHECK(f.tree.isExpanded(X));
}

TEST_CASE("fluent helpers chain on a TreeView") {
    Fixture f;
    int scrolls = 0;
    TreeView& t = f.tree.setTooltip("tip")
                      .onScrolled([&](wb::Vec2) { ++scrolls; })
                      .setIndent(20)
                      .setExpandOnDoubleClick(true)
                      .setSelectionMode(SelectionMode::Multi);
    CHECK(&t == &f.tree);
    CHECK(f.tree.indent() == 20);
}

TEST_CASE("Left and Right bubble when they would do nothing") {
    wb::Context ctx;
    ctx.setAppleModifiers(false);
    wb::Window& win = ctx.createWindow({.size{400, 200}});
    auto& row = win.root().add<wb::Row>();
    auto& left = row.add<wb::Button>("left");
    TreeView& tree = row.add<TreeView>();
    tree.layout().stretch = 1;
    auto& right = row.add<wb::Button>("right");
    auto store = std::make_shared<wb::TreeStore>();
    const ItemKey A = store->add(wb::kRootItem, "A");
    const ItemKey A1 = store->add(A, "A1");
    const ItemKey B = store->add(wb::kRootItem, "B");
    tree.setRowHeight(20);
    tree.setModel(store);
    ctx.update(0);
    Driver in{ctx, win};
    tree.focus();
    REQUIRE(tree.setCurrent(A));
    in.key(Key::Right);  // expands
    in.key(Key::Right);  // to A1
    CHECK(tree.current() == A1);
    CHECK(tree.hasFocus());
    in.key(Key::Right);  // a leaf: declined
    CHECK(right.hasFocus());
    tree.focus();
    REQUIRE(tree.setCurrent(B));
    in.key(Key::Right);  // a top-level leaf
    CHECK(right.hasFocus());
    tree.focus();
    in.key(Key::Left);  // a collapsed top-level row
    CHECK(left.hasFocus());
    CHECK(tree.current() == B);
}

TEST_CASE("the D-pad left and right expand, collapse and move") {
    Fixture f;
    f.tree.focus();
    REQUIRE(f.tree.setCurrent(f.A));
    auto pad = [&](wb::GamepadButton b) {
        f.ctx.queueEvent(f.win.id(), wb::GamepadEvent{b, true});
        f.ctx.update(0);
        f.ctx.queueEvent(f.win.id(), wb::GamepadEvent{b, false});
        f.ctx.update(0);
    };
    pad(wb::GamepadButton::DPadRight);
    CHECK(f.tree.isExpanded(f.A));
    pad(wb::GamepadButton::DPadRight);
    CHECK(f.tree.current() == f.A1);
    pad(wb::GamepadButton::DPadLeft);
    CHECK(f.tree.current() == f.A);
    pad(wb::GamepadButton::DPadLeft);
    CHECK_FALSE(f.tree.isExpanded(f.A));
    CHECK(f.tree.count() == 2);
    CHECK(f.tree.hasFocus());
}

TEST_CASE("an item its expanding handler removes is not expanded") {
    Fixture f;
    f.tree.onExpanding([&](ItemKey k) {
        if (k == f.A) f.store->remove(f.A);
    });
    f.tree.expand(f.A);
    CHECK_FALSE(f.tree.isExpanded(f.A));
    CHECK(f.rows() == Rows{"B"});
    CHECK(f.log == Rows{"expanding A"});  // no expanded
}

TEST_CASE("a double click on the branch arrow toggles once per press and does not activate") {
    Fixture f;
    const wb::Vec2 at = f.arrowAt(0);
    f.in.click(at, {}, 1);
    CHECK(f.tree.isExpanded(f.A));
    f.in.click(at, {}, 2);
    CHECK_FALSE(f.tree.isExpanded(f.A));
    CHECK(f.activations.empty());
    CHECK(f.tree.selection().empty());
}

TEST_CASE("a double click on a leaf only activates") {
    Fixture f;
    f.in.click(f.rowAt(1), {}, 1);
    f.in.click(f.rowAt(1), {}, 2);
    CHECK(f.activations == std::vector<ItemKey>{f.B});
    CHECK_FALSE(f.tree.isExpanded(f.B));
    CHECK(f.tree.count() == 2);
}

TEST_CASE("inserts and removes at nested boundaries land in place") {
    Fixture f;
    f.tree.expand(f.A);
    f.tree.expand(f.A3);
    f.store->add(f.A3, "A3x", std::nullopt, 0);  // first child at depth 2
    f.store->add(f.A3, "A3z");                   // last child at depth 2
    const ItemKey Am = f.store->add(f.A, "Am", std::nullopt, 2);  // between A2 and A3
    f.store->add(wb::kRootItem, "R", std::nullopt, 1);             // between A's subtree and B
    CHECK(f.rows() == Rows{"A", "A1", "A2", "Am", "A3", "A3x", "A3a", "A3z", "R", "B"});
    CHECK(f.tree.depthOf(Am) == 1u);
    CHECK(f.tree.itemAt(5)->depth() == 2);
    CHECK(f.tree.itemAt(8)->depth() == 0);
    f.store->remove(f.A2);  // a middle leaf
    CHECK(f.rows() == Rows{"A", "A1", "Am", "A3", "A3x", "A3a", "A3z", "R", "B"});
    f.store->remove(f.A1);  // a first child
    CHECK(f.rows() == Rows{"A", "Am", "A3", "A3x", "A3a", "A3z", "R", "B"});
    f.store->add(f.A, "An");  // after the last child's subtree
    CHECK(f.rows() == Rows{"A", "Am", "A3", "A3x", "A3a", "A3z", "An", "R", "B"});
    f.store->remove(f.A3);  // a middle child with an expanded subtree
    CHECK(f.rows() == Rows{"A", "Am", "An", "R", "B"});
    CHECK_FALSE(f.tree.isExpanded(f.A3));
}

TEST_CASE("children inserted under a hidden parent show when it expands") {
    Fixture f;
    f.tree.expand(f.A3);  // remembered: A is collapsed
    f.store->add(f.A3, "A3b");
    CHECK(f.tree.count() == 2);
    f.tree.expand(f.A);
    CHECK(f.rows() == Rows{"A", "A1", "A2", "A3", "A3a", "A3b", "B"});
}

TEST_CASE("a parent's row paints its branch arrow and a leaf's none") {
    Fixture f;
    auto th = std::make_shared<wb::Theme>(*wb::themes::dark());
    const wb::Color kArrow{200, 20, 120, 255};
    th->rule({"TreeRow", "", {}, "branch"}, {.foreground = kArrow});
    th->rule({"TreeRow", "", wb::WidgetState::Hovered, "branch"}, {.foreground = kArrow});
    f.ctx.setTheme(th);
    f.ctx.update(0);
    auto arrowVertices = [&](float y0, float y1) {
        const wb::DrawList& dl = f.ctx.paintWindow(f.win);
        int n = 0;
        for (const auto& v : dl.vertices)
            if (v.color == kArrow.packABGR() && v.pos.y >= y0 && v.pos.y < y1) ++n;
        return n;
    };
    CHECK(arrowVertices(0, 20) > 0);   // A: collapsed parent
    CHECK(arrowVertices(20, 40) == 0); // B: a leaf
    f.tree.expand(f.A);
    f.ctx.update(0);
    CHECK(arrowVertices(0, 20) > 0);   // A: expanded
    CHECK(arrowVertices(20, 40) == 0); // A1: a leaf
}

TEST_CASE("ItemView and ScrollArea setters chain as TreeView") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{300, 200}});
    auto store = std::make_shared<wb::TreeStore>();
    store->add(wb::kRootItem, "a");
    TreeView& tree = w.root()
                         .add<TreeView>()
                         .setRowHeight(24)
                         .setDelegate({})
                         .scrollToIndex(0)
                         .setKeyboardScroll(wb::KeyboardScroll::Never)
                         .setDirections(false, true)
                         .setModel(store);
    ctx.update(0);
    CHECK(tree.rowHeight() == 24);
    CHECK(tree.count() == 1);
    CHECK(tree.focusable());
}

TEST_CASE("a TreeStore move of a shown item keeps its expansion, selection and current row") {
    Fixture f;
    const ItemKey B1 = f.store->add(f.B, "B1");
    f.store->add(B1, "B1a");
    f.tree.setSelectionMode(SelectionMode::Multi);
    f.tree.expand(f.A);
    f.tree.expand(f.A3);
    f.tree.expand(f.B);
    f.tree.expand(B1);
    REQUIRE(f.rows() == Rows{"A", "A1", "A2", "A3", "A3a", "B", "B1", "B1a"});
    ItemSelection s;
    s.add(f.A3, f.A3);
    f.tree.setSelection(s);
    REQUIRE(f.tree.setCurrent(f.A3));
    f.selections = 0;
    f.currents.clear();
    f.log.clear();
    REQUIRE(f.store->move(f.A3, B1, 0));
    CHECK(f.rows() == Rows{"A", "A1", "A2", "B", "B1", "A3", "A3a", "B1a"});
    CHECK(f.tree.itemAt(5)->depth() == 2);
    CHECK(f.tree.itemAt(6)->depth() == 3);
    CHECK(f.tree.depthOf(f.A3a) == std::size_t{3});
    CHECK(f.tree.parentOf(f.A3) == B1);
    CHECK(f.tree.isExpanded(f.A3));
    CHECK(f.tree.itemAt(5)->branch() == ViewItem::Branch::Expanded);
    CHECK(f.ranges() == std::vector<ItemSelection::Range>{{f.A3, f.A3}});
    CHECK(f.tree.itemAt(5)->isSelected());
    CHECK(f.tree.current() == f.A3);
    CHECK(f.tree.currentIndex() == std::size_t{5});
    CHECK(f.tree.itemAt(5)->isCurrent());
    CHECK(f.selections == 0);
    CHECK(f.currents.empty());
    CHECK(f.log.empty());  // no collapsed, no expanding
    // The old parent's last child leaving drops its arrow.
    REQUIRE(f.store->move(f.A1, f.B, 0));
    REQUIRE(f.store->move(f.A2, f.B, 0));
    CHECK(f.rows() == Rows{"A", "B", "A2", "A1", "B1", "A3", "A3a", "B1a"});
    CHECK(f.tree.itemAt(0)->branch() == ViewItem::Branch::Leaf);
    CHECK(f.tree.current() == f.A3);
}

TEST_CASE("a move within one parent reorders the rows") {
    Fixture f;
    f.tree.expand(f.A);
    f.tree.expand(f.A3);
    REQUIRE(f.tree.setCurrent(f.A1));
    f.currents.clear();
    REQUIRE(f.store->move(f.A1, f.A, 2));
    CHECK(f.rows() == Rows{"A", "A2", "A3", "A3a", "A1", "B"});
    CHECK(f.tree.current() == f.A1);
    CHECK(f.tree.currentIndex() == std::size_t{4});
    REQUIRE(f.store->move(f.A3, f.A, 0));
    CHECK(f.rows() == Rows{"A", "A3", "A3a", "A2", "A1", "B"});
    CHECK(f.tree.isExpanded(f.A3));
    CHECK(f.tree.currentIndex() == std::size_t{4});
    // Top-level items too.
    REQUIRE(f.store->move(f.B, wb::kRootItem, 0));
    CHECK(f.rows() == Rows{"B", "A", "A3", "A3a", "A2", "A1"});
    CHECK(f.tree.currentIndex() == std::size_t{5});
    CHECK(f.currents.empty());
}

TEST_CASE("moving an item under a collapsed parent hides its rows and keeps it expanded for later") {
    Fixture f;
    f.store->add(f.B, "B1");
    f.tree.setSelectionMode(SelectionMode::Multi);
    f.tree.expand(f.A);
    f.tree.expand(f.A3);
    ItemSelection s;
    s.add(f.A3, f.A3);
    f.tree.setSelection(s);
    REQUIRE(f.tree.setCurrent(f.A3a));
    f.selections = 0;
    f.currents.clear();
    f.log.clear();
    REQUIRE(f.store->move(f.A3, f.B, 1));
    CHECK(f.rows() == Rows{"A", "A1", "A2", "B"});
    CHECK(f.tree.current() == f.B);  // the new parent's row
    CHECK(f.currents == Currents{f.B});
    CHECK(f.selections == 0);
    CHECK(f.tree.isSelected(f.A3));  // kept while hidden
    CHECK(f.tree.isExpanded(f.A3));
    CHECK_FALSE(f.tree.isExpanded(f.B));
    CHECK(f.tree.itemAt(3)->branch() == ViewItem::Branch::Collapsed);
    CHECK(f.log.empty());
    f.tree.expand(f.B);
    CHECK(f.rows() == Rows{"A", "A1", "A2", "B", "B1", "A3", "A3a"});
    CHECK(f.tree.itemAt(5)->isSelected());
    CHECK(f.tree.itemAt(5)->branch() == ViewItem::Branch::Expanded);
}

TEST_CASE("moving a hidden item under an expanded parent shows its subtree") {
    Fixture f;
    const ItemKey B1 = f.store->add(f.B, "B1");
    f.tree.expand(f.A3);  // not shown: remembered
    f.tree.expand(f.B);
    REQUIRE(f.rows() == Rows{"A", "B", "B1"});
    REQUIRE(f.tree.setCurrent(B1));
    f.currents.clear();
    REQUIRE(f.store->move(f.A3, f.B, 0));
    CHECK(f.rows() == Rows{"A", "B", "A3", "A3a", "B1"});
    CHECK(f.tree.itemAt(2)->depth() == 1);
    CHECK(f.tree.itemAt(3)->depth() == 2);
    CHECK(f.tree.itemAt(0)->branch() == ViewItem::Branch::Collapsed);  // A keeps A1 and A2
    CHECK(f.tree.currentIndex() == std::size_t{4});
    CHECK(f.currents.empty());
}

TEST_CASE("a move to a parent above the item's old place shifts its depth and keeps its state") {
    Fixture f;
    const ItemKey B1 = f.store->add(f.B, "B1");
    const ItemKey B1a = f.store->add(B1, "B1a");
    f.tree.setSelectionMode(SelectionMode::Multi);
    f.tree.expand(f.A);
    f.tree.expand(f.A3);
    f.tree.expand(f.B);
    f.tree.expand(B1);
    REQUIRE(f.rows() == Rows{"A", "A1", "A2", "A3", "A3a", "B", "B1", "B1a"});
    ItemSelection s;
    s.add(B1a, B1a);
    f.tree.setSelection(s);
    REQUIRE(f.tree.setCurrent(B1a));
    f.selections = 0;
    f.currents.clear();
    // B1 (depth 1, row 6) under A3 (depth 1, row 3) at its first child: depth 2, before A3a.
    REQUIRE(f.store->move(B1, f.A3, 0));
    CHECK(f.rows() == Rows{"A", "A1", "A2", "A3", "B1", "B1a", "A3a", "B"});
    CHECK(f.tree.itemAt(4)->depth() == 2);
    CHECK(f.tree.itemAt(5)->depth() == 3);
    CHECK(f.tree.itemAt(6)->depth() == 2);
    CHECK(f.tree.isExpanded(B1));
    CHECK(f.tree.current() == B1a);
    CHECK(f.tree.currentIndex() == std::size_t{5});
    CHECK(f.tree.itemAt(5)->isSelected());
    CHECK(f.selections == 0);
    CHECK(f.currents.empty());
    CHECK(f.tree.itemAt(7)->branch() == ViewItem::Branch::Leaf);  // B lost its only child
}

TEST_CASE("a Shift range after a tree move starts at the anchor's item") {
    Fixture f;
    f.tree.setSelectionMode(SelectionMode::Multi);
    f.tree.expand(f.A);
    REQUIRE(f.rows() == Rows{"A", "A1", "A2", "A3", "B"});
    f.in.click(f.rowAt(1));  // A1: current and anchor
    REQUIRE(f.tree.current() == f.A1);
    REQUIRE(f.store->move(f.A1, f.A, 2));  // A, A2, A3, A1, B
    REQUIRE(f.rows() == Rows{"A", "A2", "A3", "A1", "B"});
    f.in.click(f.rowAt(4), wb::Modifiers{.shift = true});  // B
    // From A1 (row 3) to B (row 4), not from row 1 (A2).
    std::vector<ItemSelection::Range> want{{f.A1, f.A1}, {f.B, f.B}};
    CHECK(f.ranges() == want);
    CHECK_FALSE(f.tree.isSelected(f.A2));
    CHECK_FALSE(f.tree.isSelected(f.A3));
}

namespace {

// A host tree model that reports a move as a removal then an insertion (no childMoved).
struct HostTree : wb::TreeModel {
    std::unordered_map<ItemKey, std::vector<ItemKey>> kids;
    std::unordered_map<ItemKey, std::string> names;
    std::size_t childCount(ItemKey p) const override {
        auto it = kids.find(p);
        return it == kids.end() ? 0 : it->second.size();
    }
    ItemKey child(ItemKey p, std::size_t i) const override {
        auto it = kids.find(p);
        return it == kids.end() || i >= it->second.size() ? wb::kRootItem : it->second[i];
    }
    std::string text(ItemKey k, std::size_t) const override {
        auto it = names.find(k);
        return it == names.end() ? std::string() : it->second;
    }
    void move(ItemKey item, ItemKey from, ItemKey to, std::size_t index) {
        auto& src = kids[from];
        const auto i = static_cast<std::size_t>(std::find(src.begin(), src.end(), item) - src.begin());
        src.erase(src.begin() + static_cast<std::ptrdiff_t>(i));
        childrenRemoved.emit(from, i, 1);
        auto& dst = kids[to];
        dst.insert(dst.begin() + static_cast<std::ptrdiff_t>(index), item);
        childrenInserted.emit(to, index, 1);
    }
};

}  // namespace

TEST_CASE("a host model emitting remove then insert keeps the 2b-1 behaviour") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    TreeView& tree = win.root().add<TreeView>();
    auto m = std::make_shared<HostTree>();
    // P (P1 (P1a)), Q (Q1)
    m->kids[wb::kRootItem] = {1, 4};
    m->kids[1] = {2};
    m->kids[2] = {3};
    m->kids[4] = {5};
    m->names = {{1, "P"}, {2, "P1"}, {3, "P1a"}, {4, "Q"}, {5, "Q1"}};
    tree.setRowHeight(20);
    tree.setModel(m);
    tree.expand(1);
    tree.expand(2);
    tree.expand(4);
    ItemSelection s;
    s.add(2, 2);
    tree.setSelection(s);
    REQUIRE(tree.setCurrent(2));
    m->move(2, 1, 4, 1);
    ctx.update(0);
    std::vector<std::string> rows;
    for (std::size_t i = 0; i < tree.count(); ++i) rows.push_back(tree.itemAt(i) ? tree.itemAt(i)->text() : "?");
    CHECK(rows == Rows{"P", "Q", "Q1", "P1"});
    // The removal forgot the moved item's expansion and selection; current moved off it.
    CHECK_FALSE(tree.isExpanded(2));
    CHECK(tree.selection().empty());
    CHECK(tree.current() == ItemKey{4});
}

TEST_CASE("an item removed under a collapsed parent leaves the expansion set and the selection") {
    Fixture f;
    f.tree.expand(f.A);
    f.tree.collapse(f.A);
    f.tree.expand(f.A3);  // remembered while A is collapsed
    ItemSelection s;
    s.add(f.A3, f.A3);
    f.tree.setSelection(s);
    f.selections = 0;
    REQUIRE(f.tree.isExpanded(f.A3));
    f.store->remove(f.A3);
    f.ctx.update(0);
    CHECK_FALSE(f.tree.isExpanded(f.A3));
    CHECK(f.tree.selection().empty());
    CHECK(f.selections == 1);
    f.ctx.update(0);
    CHECK(f.selections == 1);
}

namespace {
// A TreeModel over a TreeStore that cannot tell membership (or counts its answers).
struct ForwardModel : wb::TreeModel {
    std::shared_ptr<wb::TreeStore> inner;
    bool answers;
    mutable int asked = 0;
    wb::ScopedConnection c1, c2, c3;
    ForwardModel(std::shared_ptr<wb::TreeStore> s, bool a) : inner(std::move(s)), answers(a) {
        c1 = inner->childrenInserted.connect([this](ItemKey p, std::size_t f, std::size_t n) { childrenInserted.emit(p, f, n); });
        c2 = inner->childrenRemoved.connect([this](ItemKey p, std::size_t f, std::size_t n) { childrenRemoved.emit(p, f, n); });
        c3 = inner->reset.connect([this] { reset.emit(); });
    }
    std::size_t childCount(ItemKey p) const override { return inner->childCount(p); }
    ItemKey child(ItemKey p, std::size_t i) const override { return inner->child(p, i); }
    std::optional<bool> hasItem(ItemKey key) const override {
        ++asked;
        if (!answers) return std::nullopt;
        return inner->hasItem(key);
    }
};
}  // namespace

TEST_CASE("a host model that cannot tell keeps unshown keys as before") {
    Fixture f;
    auto m = std::make_shared<ForwardModel>(f.store, false);
    f.tree.setModel(m);
    f.tree.expand(f.A);
    f.tree.collapse(f.A);
    ItemSelection s;
    s.add(f.A3, f.A3);
    f.tree.setSelection(s);
    f.store->remove(f.A3);
    f.ctx.update(0);
    CHECK(f.tree.isSelected(f.A3));
}

TEST_CASE("removing many items prunes once per update") {
    Fixture f;
    std::vector<ItemKey> keys;
    for (int i = 0; i < 500; ++i) keys.push_back(f.store->add(f.B, "x"));
    auto m = std::make_shared<ForwardModel>(f.store, true);
    f.tree.setModel(m);
    f.tree.expand(f.B);
    f.ctx.update(0);
    ItemSelection s;
    for (ItemKey k : keys) s.add(k, k);
    f.tree.setSelection(s);
    f.tree.collapse(f.B);
    f.tree.setSelection(s);
    f.ctx.update(0);
    m->asked = 0;
    const std::size_t pruneBound = 1 + 1 + 500 + 10;  // root + expanded + selected keys, with slack
    for (ItemKey k : keys) f.store->remove(k);
    f.ctx.update(0);
    CHECK(m->asked <= static_cast<int>(pruneBound));
    CHECK(f.tree.selection().empty());
    m->asked = 0;
    f.ctx.update(0);
    CHECK(m->asked == 0);
}

TEST_CASE("a removal while the view has no window is remembered and later removals still prune") {
    Fixture f;
    f.tree.expand(f.A);
    f.tree.collapse(f.A);
    // A second view over the same store, built outside any window (a window-less view cannot
    // be attached later through moveTo, so only its state is checked).
    wb::Widget top;
    auto& tree2 = top.add<TreeView>();
    tree2.setRowHeight(20).setModel(f.store);
    tree2.expand(f.A);
    tree2.collapse(f.A);
    tree2.expand(f.A3);
    f.store->remove(f.A3);  // removed while tree2 has no window: must not throw or request
    CHECK(tree2.window() == nullptr);
    // The windowed view prunes the first removal and a second one after it.
    f.tree.expand(f.A2);
    ItemSelection s;
    s.add(f.A2, f.A2);
    f.tree.setSelection(s);
    f.store->remove(f.A2);
    f.ctx.update(0);
    CHECK(f.tree.selection().empty());
    CHECK_FALSE(f.tree.isExpanded(f.A2));
    f.tree.expand(f.A1);
    ItemSelection s2;
    s2.add(f.A1, f.A1);
    f.tree.setSelection(s2);
    f.store->remove(f.A1);
    f.ctx.update(0);
    CHECK(f.tree.selection().empty());
    CHECK_FALSE(f.tree.isExpanded(f.A1));
}

TEST_CASE("a selectionChanged handler removing another hidden selected item is pruned in the next update") {
    Fixture f;
    f.tree.expand(f.A);
    f.tree.collapse(f.A);
    ItemSelection s;
    s.add(f.A1, f.A2);
    f.tree.setSelection(s);
    const ItemKey a1 = f.A1, a2 = f.A2;
    f.store->remove(a1);
    bool removed = false;
    f.tree.onSelectionChanged([&] {
        if (!removed) {
            removed = true;
            f.store->remove(a2);
        }
    });
    f.ctx.update(0);
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(f.tree.selection().empty());
}

TEST_CASE("a host model that cannot tell keeps unshown expansion and dragged keys too") {
    Fixture f;
    auto m = std::make_shared<ForwardModel>(f.store, false);
    f.tree.setModel(m);
    f.tree.expand(f.A);
    f.tree.collapse(f.A);
    f.tree.expand(f.A3);
    f.store->remove(f.A3);
    f.ctx.update(0);
    CHECK(f.tree.isExpanded(f.A3));
}

TEST_CASE("rows stay findable when an expanding handler changes the model") {
    // How the children of P come to be read while its rows show, and whose expanding handler
    // makes the change.
    struct Read {
        std::string name;
        bool insert;  // an item with remembered expansion moves into P, else expand(P, true)
        std::string from;
    };
    const Read reads[] = {{"an insert into P", true, "x"}, {"expand(P, true)", false, "P"}, {"expand(P, true)", false, "c"}};
    using Id = std::function<ItemKey(const std::string&)>;  // an item by its name
    struct Change {
        std::string name;
        std::function<void(NamedTree&, const Id&)> run;
        std::string newParent = {};  // of b, when it moves to another shown parent
    };
    const Change changes[] = {
        {"b moves above, into Q", [](NamedTree& m, const Id& id) { m.move(id("b"), id("Q"), 0); }, "Q"},
        {"b moves above, to the top level", [](NamedTree& m, const Id& id) { m.move(id("b"), wb::kRootItem, 0); }},
        {"b moves below, into Low", [](NamedTree& m, const Id& id) { m.move(id("b"), id("Low"), 0); }, "Low"},
        {"b moves within P", [](NamedTree& m, const Id& id) { m.move(id("b"), id("P"), 0); }},
        {"b is removed", [](NamedTree& m, const Id& id) { m.remove(id("b")); }},
        {"an insert above, into Q", [](NamedTree& m, const Id& id) { m.add(id("Q"), "new", 0); }},
        {"an insert above, at the top level", [](NamedTree& m, const Id&) { m.add(wb::kRootItem, "new", 0); }},
        {"a removal above, from Q", [](NamedTree& m, const Id& id) { m.remove(id("q0")); }},
        {"a removal above, at the top level", [](NamedTree& m, const Id& id) { m.remove(id("Q")); }},
        {"an item above moves into P", [](NamedTree& m, const Id& id) { m.move(id("q0"), id("P"), 1); }},
    };
    for (const Read& read : reads)
        for (const Change& change : changes)
            for (const bool split : {false, true}) {
                CAPTURE(read.name);
                CAPTURE(read.from);
                CAPTURE(change.name);
                CAPTURE(split);
                wb::Context ctx;
                wb::Window& win = ctx.createWindow({.size{300, 80}});  // four rows: the rest scroll
                auto model = std::make_shared<NamedTree>();
                model->split = split;
                const Id id = [&](const std::string& name) {
                    for (const auto& [k, n] : model->names)
                        if (n == name) return k;
                    return wb::kRootItem;
                };
                model->add(wb::kRootItem, "Top");
                model->add(model->add(wb::kRootItem, "Q"), "q0");
                const ItemKey p = model->add(wb::kRootItem, "P");
                model->add(p, "a");
                model->add(model->add(p, "b"), "b0");
                model->add(model->add(p, "c"), "c0");
                model->add(model->add(wb::kRootItem, "Low"), "l0");
                const ItemKey x = model->add(model->add(wb::kRootItem, "Shut"), "x");
                model->add(x, "x0");
                TreeView& tree = win.root().add<TreeView>();
                tree.setRowHeight(20);
                tree.setSelectionMode(SelectionMode::Multi);
                tree.setModel(model);
                for (const char* open : {"Q", "P", "b", "c", "Low", "x"}) tree.expand(id(open));
                ctx.update(0);
                REQUIRE(tree.count() == 12);

                bool done = false;
                tree.onExpanding([&](ItemKey k) {
                    if (k != id(read.from) || done) return;
                    done = true;
                    change.run(*model, id);
                    // Already on its new row while P is still being read.
                    if (!change.newParent.empty()) CHECK(tree.parentOf(id("b")) == id(change.newParent));
                });
                if (read.insert) {
                    model->move(x, p, wb::Widget::npos);  // hidden until now: its expansion is remembered
                } else {
                    tree.expand(p, true);
                }
                REQUIRE(done);

                // What the model shows, walked through the expanded items.
                std::vector<std::pair<ItemKey, std::size_t>> want;
                const std::function<void(ItemKey, std::size_t)> walk = [&](ItemKey parent, std::size_t depth) {
                    for (std::size_t i = 0; i < model->childCount(parent); ++i) {
                        const ItemKey k = model->child(parent, i);
                        want.emplace_back(k, depth);
                        if (tree.isExpanded(k)) walk(k, depth + 1);
                    }
                };
                walk(wb::kRootItem, 0);
                CHECK(tree.isExpanded(p));
                REQUIRE(tree.count() == want.size());
                for (std::size_t i = 0; i < want.size(); ++i) {
                    const auto [k, depth] = want[i];
                    CAPTURE(model->names.at(k));
                    CHECK(tree.keyOfIndex(i) == k);
                    CHECK(tree.depthOf(k) == depth);
                    CHECK(tree.parentOf(k) == model->placeOf(k).first);
                    // Its row can be made current, selected and scrolled to by its key.
                    CHECK(tree.setCurrent(k));
                    CHECK(tree.currentIndex() == i);
                    ItemSelection s;
                    s.add(k, k);
                    tree.setSelection(s);
                    if (tree.currentIndex()) tree.scrollToIndex(*tree.currentIndex());
                    ctx.update(0);
                    const ViewItem* item = tree.itemAt(i);
                    REQUIRE(item);
                    CHECK(item->text() == model->names.at(k));
                    CHECK(item->isSelected());
                    CHECK(item->isCurrent());
                    CHECK(tree.bounds().intersect(item->bounds()).h == doctest::Approx(20));
                }
            }
}

namespace {

// The tree shows exactly what the model has: the walk through the expanded items, each row found
// by its key. Empty when it does, else what is wrong.
std::string disagreement(TreeView& tree, const NamedTree& model) {
    std::vector<std::pair<ItemKey, std::size_t>> want;
    const std::function<void(ItemKey, std::size_t)> walk = [&](ItemKey parent, std::size_t depth) {
        for (std::size_t i = 0; i < model.childCount(parent); ++i) {
            const ItemKey k = model.child(parent, i);
            want.emplace_back(k, depth);
            if (tree.isExpanded(k)) walk(k, depth + 1);
        }
    };
    walk(wb::kRootItem, 0);
    std::string shown, expected, lookups;
    for (std::size_t i = 0; i < tree.count(); ++i) shown += std::to_string(*tree.keyOfIndex(i)) + " ";
    for (std::size_t i = 0; i < want.size(); ++i) {
        const ItemKey k = want[i].first;
        expected += std::to_string(k) + " ";
        if (tree.depthOf(k) != want[i].second || tree.parentOf(k) != model.placeOf(k).first)
            lookups += std::to_string(k) + " ";
    }
    if (shown != expected) return "shown " + shown + "/ model " + expected;
    if (!lookups.empty()) return "in rows " + shown + "not found by key: " + lookups;
    return {};
}

// Random changes to a tree and its model, from outside and from the tree's own signals.
struct TreeStress {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{200, 100}});
    TreeView& tree = win.root().add<TreeView>();
    std::shared_ptr<NamedTree> model = std::make_shared<NamedTree>();
    std::mt19937_64 rng;
    int budget = 0;   // the changes handlers may still make in this step
    int depth = 0;    // of handlers making changes
    int reading = 0;  // of expanding signals: the item's parent may be half read
    bool quiet = false;
    // Lazy: half of the added items hold one "loading" item until their expanding replaces it.
    bool lazy;
    std::unordered_set<ItemKey> unread;
    std::string trace, problem;

    TreeStress(std::uint64_t seed, bool split, bool lazyItems = false) : rng(seed), lazy(lazyItems) {
        model->split = split;
        for (int i = 0; i < 12; ++i) add(i < 4 ? wb::kRootItem : anItem(), wb::Widget::npos);
        tree.setRowHeight(20);
        tree.setSelectionMode(SelectionMode::Multi);
        tree.setModel(model);
        tree.onExpanding([this](ItemKey k) {
            ++reading;
            if (unread.erase(k) > 0) load(k);
            handler("expanding");
            --reading;
        });
        tree.onSelectionChanged([this] { handler("selection"); });
        tree.onCurrentChanged([this](std::optional<ItemKey>) { handler("current"); });
        tree.onExpanded([this](ItemKey) { handler("expanded"); });
        tree.onCollapsed([this](ItemKey) { handler("collapsed"); });
        ctx.update(0);
    }
    std::size_t below(std::size_t n) { return static_cast<std::size_t>(rng() % n); }
    ItemKey anItem() {
        const std::vector<ItemKey> all = model->items();
        return all.empty() ? wb::kRootItem : all[below(all.size())];
    }
    void add(ItemKey parent, std::size_t at) {
        const ItemKey k = model->add(parent, "i", at);
        // A handler of the insertion may have removed it, or opened it already.
        if (!lazy || below(2) == 0 || model->hasItem(k) != std::optional<bool>(true) || tree.isExpanded(k)) return;
        unread.insert(k);
        model->add(k, "loading");
    }
    void load(ItemKey k) {
        trace += " load(" + std::to_string(k) + ")";
        for (const ItemKey c : model->items(k))
            if (model->names.at(c) == "loading" && model->placeOf(c).first == k) {
                model->remove(c);
                break;
            }
        for (std::size_t n = model->items().size() > 24 ? 0 : below(3); n > 0; --n)
            if (model->hasItem(k) == std::optional<bool>(true)) add(k, wb::Widget::npos);
    }
    void check(const char* where) {
        if (!problem.empty()) return;
        std::string d = disagreement(tree, *model);
        for (std::size_t i = 0; i < tree.count(); ++i)
            if (const ItemKey k = *tree.keyOfIndex(i); tree.isExpanded(k) && unread.contains(k))
                d += " open but never announced: " + std::to_string(k);
        if (!d.empty()) problem = std::string(where) + ": " + d + " after" + trace;
    }
    void handler(const char* name) {
        if (quiet) return;
        trace += std::string(" <") + name;
        // Outside a read the rows are complete whenever a handler runs.
        if (reading == 0) check(name);
        if (budget > 0 && depth < 3 && below(2) == 0) {
            --budget;
            ++depth;
            change();
            --depth;
            if (reading == 0) check("a change in a handler");
        }
        trace += ">";
    }
    void change() {
        if (below(50) == 0) {
            trace += " reset";
            model->reset.emit();
            return;
        }
        const std::size_t size = model->items().size();
        std::size_t op = below(12);
        if (size < 6) op = 0;
        if (size > 24 && op < 2) op = 2;
        const ItemKey item = anItem();
        auto note = [&](const std::string& s) { trace += " " + s; };
        const std::string name = std::to_string(item);
        if (op < 2) {
            const ItemKey parent = below(4) == 0 ? wb::kRootItem : item;
            const std::size_t at = below(model->childCount(parent) + 1);
            note("add(" + std::to_string(parent) + "," + std::to_string(at) + ")");
            add(parent, at);
        } else if (op == 2) {
            note("remove(" + name + ")");
            model->remove(item);
        } else if (op < 7) {
            const std::vector<ItemKey> inside = model->items(item);
            const ItemKey to = below(5) == 0 ? wb::kRootItem : anItem();
            if (to == item || std::ranges::contains(inside, to)) return;
            const std::size_t at = below(model->childCount(to) + 1);
            note("move(" + name + "," + std::to_string(to) + "," + std::to_string(at) + ")");
            model->move(item, to, at);
        } else if (op < 9) {
            const bool all = below(3) == 0;
            note("expand(" + name + (all ? ",all)" : ")"));
            tree.expand(item, all);
        } else if (op == 9) {
            const bool all = below(3) == 0;
            note("collapse(" + name + (all ? ",all)" : ")"));
            tree.collapse(item, all);
        } else if (tree.count() > 0) {
            const ItemKey k = *tree.keyOfIndex(below(tree.count()));
            if (op == 10) {
                note("current(" + std::to_string(k) + ")");
                tree.setCurrent(k);
            } else {
                note("select(" + std::to_string(k) + ")");
                ItemSelection s = tree.selection();
                s.toggle(k);
                tree.setSelection(s);
            }
        }
    }
    void step() {
        trace.clear();
        budget = 6;
        change();
        check("the end of the change");
        // An update drops the keys of removed items that were not shown.
        quiet = true;
        ctx.update(0);
        quiet = false;
        check("the update");
        if (!problem.empty()) return;
        const std::vector<ItemKey> all = model->items();
        for (const auto& r : tree.selection().ranges())
            for (ItemKey k = r.first; k <= r.last; ++k)
                if (!std::ranges::contains(all, k))
                    problem = "selected but gone: " + std::to_string(k) + " after" + trace;
        if (const auto c = tree.current(); c && !std::ranges::contains(all, *c))
            problem = "current but gone: " + std::to_string(*c) + " after" + trace;
    }
};

}  // namespace

TEST_CASE("a signal handler that changes the model mid-change leaves the tree on the model's rows") {
    for (const bool insert : {true, false})      // P is read for an insert, or by expand(P, true)
        for (const bool split : {false, true})   // how the model reports a move
            for (int change = 0; change < 4; ++change) {
                CAPTURE(insert);
                CAPTURE(split);
                CAPTURE(change);
                wb::Context ctx;
                wb::Window& win = ctx.createWindow({.size{300, 300}});
                auto model = std::make_shared<NamedTree>();
                const ItemKey q = model->add(wb::kRootItem, "Q");
                const ItemKey q0 = model->add(q, "q0");
                const ItemKey p = model->add(wb::kRootItem, "P");
                model->add(p, "a");
                const ItemKey b = model->add(p, "b");
                const ItemKey c = model->add(p, "c");
                const ItemKey x = model->add(model->add(wb::kRootItem, "Shut"), "x");
                model->add(x, "x0");
                TreeView& tree = win.root().add<TreeView>();
                tree.setModel(model);
                for (ItemKey k : {q, p, x}) tree.expand(k);
                if (change == 1) model->remove(q0);  // Q is empty: the handler takes b out again
                model->split = split;
                // A childMoved keeps b's selection and current row, so no signal follows it: there
                // the selection holds c, which leaves the model as well.
                const ItemKey selected = split ? b : c;
                ItemSelection s;
                s.add(selected, selected);
                tree.setSelection(s);
                REQUIRE(tree.setCurrent(b));

                bool moved = false, changed = false;
                std::string seen;
                tree.onExpanding([&](ItemKey k) {
                    if (k != (insert ? x : p) || std::exchange(moved, true)) return;
                    model->move(b, q, 0);
                    if (!split) model->remove(c);
                });
                auto handler = [&] {
                    if (!moved || std::exchange(changed, true)) return;
                    if (change == 0) model->add(q, "new", 0);
                    if (change == 1 && model->hasItem(b) == std::optional<bool>(true)) model->remove(b);
                    if (change == 2 && model->hasItem(b) == std::optional<bool>(true)) model->move(b, wb::kRootItem, 0);
                    if (change == 3) {
                        tree.collapse(p);
                        tree.expand(p);
                        model->add(p, "more", 0);
                    }
                };
                tree.onSelectionChanged(handler).onCurrentChanged([&](std::optional<ItemKey>) { handler(); });
                if (insert) model->move(x, p, 0);
                else tree.expand(p, true);
                REQUIRE(moved);
                REQUIRE(changed);
                CHECK(disagreement(tree, *model) == "");
                ctx.update(0);
                CHECK(disagreement(tree, *model) == "");
            }
}

TEST_CASE("random changes from the tree's own signals keep its rows on the model") {
    for (const bool lazy : {false, true})
        for (const bool split : {false, true}) {
            CAPTURE(lazy);
            CAPTURE(split);
            TreeStress t(20261225, split, lazy);
            for (int i = 0; i < 1500 && t.problem.empty(); ++i) t.step();
            CHECK(t.problem == "");
        }
}

namespace {

// A TreeStore filled as it opens: an unread folder holds one "loading" item, which its expanding
// handler replaces by `wide` folders, or by leaves on the last of `levels` levels.
struct LazyFolders {
    int wide;
    bool noisy = false;  // each load also adds a top-level item
    std::shared_ptr<wb::TreeStore> store = std::make_shared<wb::TreeStore>();
    std::unordered_map<ItemKey, int> unread;  // folder -> the levels from it down
    std::unordered_map<ItemKey, int> announced;
    int loads = 0;
    ItemKey root;

    LazyFolders(int width, int levels) : wide(width), root(folder(wb::kRootItem, levels)) {}
    ItemKey folder(ItemKey parent, int levels) {
        const ItemKey id = store->add(parent, "folder");
        store->add(id, "loading");
        unread[id] = levels;
        return id;
    }
    void expanding(ItemKey k) {
        ++announced[k];
        const auto it = unread.find(k);
        if (it == unread.end()) return;
        const int levels = it->second;
        unread.erase(it);
        ++loads;
        store->remove(store->child(k, 0));
        if (noisy) store->add(wb::kRootItem, "note", std::nullopt, 0);
        for (int i = 0; i < wide; ++i) {
            if (levels > 1) folder(k, levels - 1);
            else store->add(k, "leaf");
        }
    }
};

}  // namespace

TEST_CASE("expanding everything loads every folder of a lazy model once") {
    struct Size {
        int wide, levels, folders;
    };
    for (const Size size : {Size{3, 3, 13}, Size{2, 4, 15}, Size{10, 3, 111}})
        for (const int kind : {0, 1, 2, 3}) {
            const bool open = (kind & 1) != 0;   // the root folder is expanded first
            const bool noisy = (kind & 2) != 0;  // every load makes the tree read again
            CAPTURE(size.wide);
            CAPTURE(open);
            CAPTURE(noisy);
            wb::Context ctx;
            wb::Window& win = ctx.createWindow({.size{300, 200}});
            TreeView& tree = win.root().add<TreeView>();
            LazyFolders lazy(size.wide, size.levels);
            lazy.noisy = noisy;
            tree.setModel(lazy.store);
            tree.onExpanding([&](ItemKey k) { lazy.expanding(k); });
            std::unordered_map<ItemKey, int> expanded;
            tree.onExpanded([&](ItemKey k) { ++expanded[k]; });
            if (open) {
                tree.expand(lazy.root);
                CHECK(lazy.loads == 1);
                lazy.announced.clear();
            }
            tree.expand(lazy.root, true);
            CHECK(lazy.loads == size.folders);
            CHECK(lazy.unread.empty());
            CHECK(lazy.announced.size() == static_cast<std::size_t>(size.folders));
            CHECK(expanded.size() == static_cast<std::size_t>(size.folders));
            for (const auto& [k, n] : lazy.announced) {
                CHECK(n == 1);
                CHECK(expanded[k] == 1);
                CHECK(tree.isExpanded(k));
            }
            int loading = 0, folders = 0;
            for (std::size_t i = 0; i < tree.count(); ++i) {
                const std::string text = lazy.store->text(*tree.keyOfIndex(i), 0);
                loading += text == "loading";
                folders += text == "folder";
            }
            CHECK(loading == 0);
            CHECK(folders == size.folders);
        }
}

TEST_CASE("an expand of a model whose handlers add items for ever ends") {
    for (const bool front : {false, true}) {  // where each handler adds two folders to P
        CAPTURE(front);
        wb::Context ctx;
        wb::Window& win = ctx.createWindow({.size{300, 200}});
        TreeView& tree = win.root().add<TreeView>();
        auto model = std::make_shared<NamedTree>();
        const ItemKey p = model->add(wb::kRootItem, "P");
        std::vector<ItemKey> first;
        for (int i = 0; i < 8; ++i) {
            first.push_back(model->add(p, "folder"));
            model->add(first.back(), "leaf");
        }
        tree.setModel(model);
        std::unordered_map<ItemKey, int> announced;
        int calls = 0;
        tree.onExpanding([&](ItemKey k) {
            ++announced[k];
            if (++calls > 1000) return;  // it did not end
            for (int i = 0; i < 2; ++i) model->add(model->add(p, "folder", front ? 0 : wb::Widget::npos), "leaf");
        });
        tree.expand(p, true);
        CHECK(calls < 50);
        CHECK(disagreement(tree, *model) == "");
        // The folders there from the start are open; one added later is open only if announced.
        for (const ItemKey k : first) CHECK(tree.isExpanded(k));
        std::size_t collapsed = 0;
        for (const ItemKey k : model->items(p)) {
            if (tree.isExpanded(k)) CHECK(announced[k] == 1);
            else if (model->childCount(k) > 0) ++collapsed;
        }
        CHECK(collapsed > 0);
        // A collapsed one opens as usual.
        ctx.update(0);
        CHECK(disagreement(tree, *model) == "");
        for (const ItemKey k : model->items(p))
            if (!tree.isExpanded(k) && model->childCount(k) > 0) {
                tree.expand(k);
                CHECK(announced[k] == 1);
                CHECK(tree.isExpanded(k));
                break;
            }
    }
}

TEST_CASE("remembered items that keep arriving during a read end up collapsed, not open unannounced") {
    for (const bool reset : {false, true}) {  // read by a reset, or by expand(P)
        CAPTURE(reset);
        wb::Context ctx;
        wb::Window& win = ctx.createWindow({.size{300, 400}});
        TreeView& tree = win.root().add<TreeView>();
        auto model = std::make_shared<NamedTree>();
        const ItemKey p = model->add(wb::kRootItem, "P");
        const ItemKey a = model->add(p, "a");
        model->add(a, "a0");
        const ItemKey shut = model->add(wb::kRootItem, "Shut");
        std::vector<ItemKey> hidden;
        for (int i = 0; i < 8; ++i) {
            hidden.push_back(model->add(shut, "h"));
            model->add(hidden.back(), "h0");
        }
        tree.setModel(model);
        for (const ItemKey k : hidden) tree.expand(k);
        tree.expand(a);
        if (reset) tree.expand(p);
        ctx.update(0);
        std::unordered_map<ItemKey, int> announced;
        std::vector<ItemKey> collapsed;
        std::size_t next = 0;
        tree.onExpanding([&](ItemKey k) {
            ++announced[k];
            if (k != p && next < hidden.size()) model->move(hidden[next++], p, wb::Widget::npos);
        });
        tree.onCollapsed([&](ItemKey k) {
            CHECK(disagreement(tree, *model) == "");
            collapsed.push_back(k);
        });
        if (reset) model->reset.emit();
        else tree.expand(p);
        CHECK(disagreement(tree, *model) == "");
        CHECK(tree.isExpanded(a));
        std::vector<ItemKey> shutNow;
        for (const ItemKey k : hidden)
            if (model->placeOf(k).first == p) {
                CHECK(tree.isExpanded(k) == (announced[k] > 0));
                if (!tree.isExpanded(k)) shutNow.push_back(k);
            }
        CHECK(!shutNow.empty());
        CHECK(collapsed == shutNow);
        ctx.update(0);
        for (const ItemKey k : shutNow) {
            REQUIRE(tree.setCurrent(k));
            const ViewItem* row = tree.itemAt(*tree.currentIndex());
            REQUIRE(row);
            CHECK(row->branch() == ViewItem::Branch::Collapsed);
        }
    }
}

TEST_CASE("an item its own expanding handler removes while it is hidden is not expanded") {
    struct Bare : NamedTree {  // notes the items asked for that it does not have
        mutable std::vector<ItemKey> asked;
        mutable bool looking = false;
        std::size_t childCount(ItemKey parent) const override {
            if (!looking) {
                looking = true;
                if (hasItem(parent) != std::optional<bool>(true)) asked.push_back(parent);
                looking = false;
            }
            return NamedTree::childCount(parent);
        }
    };
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    auto& tree = win.root().add<TreeView>();
    const auto model = std::make_shared<Bare>();
    const ItemKey top = model->add(wb::kRootItem, "top");
    const ItemKey mid = model->add(top, "mid");
    const ItemKey low = model->add(mid, "low");
    model->add(low, "leaf");
    tree.setModel(model);
    ctx.update(0);
    std::vector<ItemKey> expanding, expanded;
    std::function<void(ItemKey)> then;
    tree.onExpanding([&](ItemKey k) {
        expanding.push_back(k);
        if (then) then(k);
    });
    tree.onExpanded([&](ItemKey k) { expanded.push_back(k); });
    SUBCASE("by its own handler") {
        then = [&](ItemKey k) {
            if (k == mid) model->remove(mid);
        };
        tree.expand(mid, true);
        CHECK(expanding == std::vector<ItemKey>{mid});
        CHECK(expanded.empty());
        CHECK_FALSE(tree.isExpanded(mid));
    }
    SUBCASE("with the item above it") {
        then = [&](ItemKey k) {
            if (k == mid) model->remove(top);
        };
        tree.expand(mid, true);
        CHECK(expanded.empty());
        CHECK_FALSE(tree.isExpanded(mid));
    }
    SUBCASE("by a descendant's handler") {
        then = [&](ItemKey k) {
            if (k == low) model->remove(mid);
        };
        tree.expand(mid, true);
        CHECK(expanded.empty());
        CHECK_FALSE(tree.isExpanded(mid));
        CHECK_FALSE(tree.isExpanded(low));
    }
    SUBCASE("moved instead") {
        model->split = false;
        then = [&](ItemKey k) {
            if (k == mid) model->move(mid, wb::kRootItem, 0);
        };
        tree.expand(mid, true);
        CHECK(expanded == std::vector<ItemKey>{mid, low});
        CHECK(tree.isExpanded(mid));
    }
    SUBCASE("taken out and put back") {
        model->split = true;
        then = [&](ItemKey k) {
            if (k == mid) model->move(mid, top, 0);
        };
        tree.expand(mid, true);
        CHECK(expanded == std::vector<ItemKey>{mid, low});
    }
    CHECK(model->asked.empty());
    ctx.update(0);
}

// ---- Disabled items ----

TEST_CASE("a disabled tree item opens and closes, by its arrow and by Left and Right") {
    Fixture f;
    f.store->setEnabled(f.A, false);
    f.ctx.update(0);
    REQUIRE(f.tree.itemAt(0));
    CHECK(f.tree.itemAt(0)->state().has(wb::WidgetState::Disabled));
    f.in.click(f.arrowAt(0));
    CHECK(f.rows() == Rows{"A", "A1", "A2", "A3", "B"});
    CHECK_FALSE(f.tree.itemAt(1)->state().has(wb::WidgetState::Disabled));
    f.in.pointer(PointerAction::Down, f.arrowAt(0), {}, 1, PointerType::Touch);
    f.in.pointer(PointerAction::Up, f.arrowAt(0), {}, 1, PointerType::Touch);
    CHECK(f.rows() == Rows{"A", "B"});
    f.tree.focus();
    f.tree.setCurrent(f.A);
    f.in.key(Key::Right);
    CHECK(f.tree.isExpanded(f.A));
    f.in.key(Key::Left);
    CHECK_FALSE(f.tree.isExpanded(f.A));
    CHECK(f.ranges().empty());
    // Elsewhere on the row nothing happens, a double click neither.
    f.in.click(f.rowAt(0));
    f.in.click(f.rowAt(0), {}, 2);
    CHECK_FALSE(f.tree.isExpanded(f.A));
    CHECK(f.activations.empty());
    CHECK(f.ranges().empty());
}

TEST_CASE("Left and Right in a tree pass over disabled items") {
    Fixture f;
    f.tree.expand(f.A);
    f.tree.expand(f.A3);
    f.store->setEnabled(f.A3, false);
    f.store->setEnabled(f.A1, false);
    f.ctx.update(0);
    f.tree.focus();
    f.tree.setCurrent(f.A);
    f.in.key(Key::Right);
    CHECK(f.tree.current() == f.A2);
    f.in.key(Key::Down);
    CHECK(f.tree.current() == f.A3a);
    f.in.key(Key::Left);
    CHECK(f.tree.current() == f.A);
    f.store->setEnabled(f.A, false);
    f.tree.setCurrent(f.A3a);
    f.in.key(Key::Left);  // no enabled item around it
    CHECK(f.tree.current() == f.A3a);
    f.in.key(Key::Home);
    CHECK(f.tree.current() == f.A2);
}

TEST_CASE("Right to left, Left and Right in a tree pass over disabled items too") {
    Fixture f;
    f.win.root().setLayoutDirection(wb::LayoutDirection::RightToLeft);
    f.store->setEnabled(f.A1, false);
    f.tree.expand(f.A);
    f.ctx.update(0);
    f.tree.focus();
    f.tree.setCurrent(f.A);
    f.in.key(Key::Left);
    CHECK(f.tree.current() == f.A2);
    f.in.key(Key::Right);
    CHECK(f.tree.current() == f.A);
}

TEST_CASE("Select All and a Shift range in a tree leave disabled items out") {
    Fixture f;
    f.tree.setSelectionMode(SelectionMode::Multi);
    f.tree.expand(f.A);
    f.store->setEnabled(f.A2, false);
    f.ctx.update(0);
    f.tree.focus();
    f.in.key(Key::A, {.ctrl = true});
    CHECK(f.tree.isSelected(f.A));
    CHECK(f.tree.isSelected(f.B));
    CHECK_FALSE(f.tree.isSelected(f.A2));
    CHECK(f.tree.selection().count() == 4);
    f.in.click(f.rowAt(1));
    f.in.click(f.rowAt(3), {.shift = true});
    CHECK(f.tree.selection().count() == 2);
    CHECK_FALSE(f.tree.isSelected(f.A2));
}

TEST_CASE("a removed current item goes to an enabled one, a closed item takes it disabled or not") {
    Fixture f;
    f.tree.expand(f.A);
    f.store->setEnabled(f.A, false);
    f.store->setEnabled(f.A2, false);
    f.ctx.update(0);
    f.tree.setCurrent(f.A1);
    f.store->remove(f.A1);
    CHECK(f.tree.current() == f.A3);
    f.tree.collapse(f.A);
    CHECK(f.tree.current() == f.A);
    CHECK_FALSE(f.tree.itemEnabled(0));
    f.tree.setCurrent(f.B);
    f.store->remove(f.B);  // only the disabled A is left
    CHECK(f.tree.current() == f.A);
}
