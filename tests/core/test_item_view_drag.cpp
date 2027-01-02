#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/grid_view.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/table_view.hpp"
#include "widgetbox/tree_view.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using A = wb::PointerAction;
using wb::DropAction;
using wb::DropPosition;
using wb::ItemKey;
using wb::PointerType;
using wb::SelectionMode;
using Kind = wb::DropPosition::Kind;
using Keys = std::vector<ItemKey>;

std::shared_ptr<wb::StringListModel> rows(std::size_t n) {
    std::vector<std::string> v;
    for (std::size_t i = 0; i < n; ++i) v.push_back("Row " + std::to_string(i));
    return std::make_shared<wb::StringListModel>(std::move(v));
}

wb::ItemSelection range(ItemKey a, ItemKey b) {
    wb::ItemSelection s;
    s.add(a, b);
    return s;
}

template <class T>
T& place(T& w, float x0, float y0, float x1, float y1) {
    w.layout().offsets = {x0, y0, x1, y1};
    return w;
}

// The window's DragPreview, or null.
wb::Widget* preview(wb::Window& w) {
    for (const auto& c : w.overlay().children())
        if (c->typeName() == "DragPreview") return c.get();
    return nullptr;
}

std::vector<ItemKey> keysOf(const wb::ItemSelection& s) {
    std::vector<ItemKey> out;
    for (const auto& r : s.ranges())
        for (ItemKey k = r.first; k <= r.last; ++k) out.push_back(k);
    return out;
}

bool same(const std::optional<DropPosition>& p, Kind kind, ItemKey parent, std::size_t index,
          ItemKey item = wb::kRootItem) {
    return p && p->kind == kind && p->parent == parent && p->index == index && p->item == item;
}

std::string describe(const std::optional<DropPosition>& p) {
    if (!p) return "none";
    return std::string(p->kind == Kind::Between ? "Between" : "OnItem") + " parent " + std::to_string(p->parent) +
           " index " + std::to_string(p->index) + " item " + std::to_string(p->item);
}

// A window driver; views are placed by the tests.
struct Base {
    wb::test::FakePlatform plat;
    wb::Context ctx;
    wb::Window& win;
    explicit Base(wb::Size size = {400, 300}) : win(ctx.createWindow({.size = size})) { ctx.setPlatform(&plat); }
    ~Base() { ctx.setPlatform(nullptr); }
    void ptr(A act, wb::Vec2 p, PointerType t = PointerType::Mouse, std::uint64_t id = 0, wb::Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::PointerEvent{act, t, p, 0, id, 0, m});
        ctx.update(0);
    }
    void key(wb::Key k) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, {}});
        ctx.update(0);
    }
};

// A 400 x 300 window filled by a ListView of 20-unit rows "Row 0", "Row 1", ...
struct ListFixture : Base {
    wb::ListView& list;
    std::shared_ptr<wb::StringListModel> model;
    explicit ListFixture(std::size_t n = 10) : list(win.root().add<wb::ListView>()), model(rows(n)) {
        list.setModel(model)
            .setRowHeight(20)
            .setSelectionMode(SelectionMode::Multi)
            .setDragEnabled(true)
            .setDropEnabled(true);
        ctx.update(0);
    }
    wb::Vec2 at(std::size_t row, float frac = 0.5f) const {
        const wb::Rect r = list.itemRect(row);
        return {r.x + 50, r.y + r.h * frac};
    }
    // Presses row `row` and moves past the drag threshold.
    void startOn(std::size_t row) {
        ptr(A::Down, at(row));
        ptr(A::Move, at(row) + wb::Vec2{0, 6});
    }
};

}  // namespace

TEST_CASE("dragging selected rows carries their keys and text") {
    ListFixture f;
    f.list.setSelection(range(2, 4));
    Keys started;
    std::optional<std::string> text;
    std::optional<wb::DraggedItems> items;
    std::string label;
    f.list.onDragStarting([&](const std::vector<ItemKey>& keys, wb::DragData& d, wb::DragOptions& o) {
        started = keys;
        if (auto t = d.text(wb::kTextFormat)) text = std::string(*t);
        if (auto* v = d.value<wb::DraggedItems>(wb::kItemsFormat)) items = *v;
        label = o.label;
    });
    std::vector<std::pair<DropPosition, DropAction>> drops;
    f.list.onDropped([&](const wb::DragEvent&, const DropPosition& p, DropAction a) { drops.emplace_back(p, a); });
    f.startOn(3);
    REQUIRE(f.ctx.dragActive());
    CHECK(started == Keys{2, 3, 4});
    CHECK(text == std::optional<std::string>{"Row 2\nRow 3\nRow 4"});
    REQUIRE(items);
    CHECK(items->view == &f.list);
    CHECK(items->keys == Keys{2, 3, 4});
    CHECK(label == "Row 2 (+2)");
    REQUIRE(preview(f.win));
    CHECK(preview(f.win)->label() == "Row 2 (+2)");
    f.ptr(A::Move, f.at(8, 0.1f));
    f.ptr(A::Up, f.at(8, 0.1f));
    CHECK_FALSE(f.ctx.dragActive());
    REQUIRE(drops.size() == 1);
    CHECK(drops[0].second == DropAction::Move);
    CHECK(same(drops[0].first, Kind::Between, wb::kRootItem, 8));
    // The pending press (a plain press on a row of the selection) was cleared by the drag: the
    // selection is still rows 2-4.
    CHECK(keysOf(f.list.selection()) == Keys{2, 3, 4});
    // The drag forgot the press: a click where it started is a single click (the window counts
    // it as a second one), so nothing is activated, and it collapses the selection on release.
    int activated = 0;
    f.list.onActivated([&](ItemKey) { ++activated; });
    f.ptr(A::Down, f.at(3));
    f.ptr(A::Up, f.at(3));
    CHECK(activated == 0);
    CHECK(keysOf(f.list.selection()) == Keys{3});
}

TEST_CASE("dropping between rows reports the insertion index") {
    ListFixture f;  // 10 rows of 20: 100 units of space below them
    f.list.setSelection(range(0, 0));
    f.startOn(0);
    REQUIRE(f.ctx.dragActive());
    f.ptr(A::Move, f.at(5, 0.1f));
    CHECK(same(f.list.dropIndicator(), Kind::Between, wb::kRootItem, 5));
    f.ptr(A::Move, f.at(5, 0.9f));
    CHECK(same(f.list.dropIndicator(), Kind::Between, wb::kRootItem, 6));
    f.ptr(A::Move, f.at(5, 0.4f));  // the upper half, without drops on items
    CHECK(same(f.list.dropIndicator(), Kind::Between, wb::kRootItem, 5));
    f.ptr(A::Move, f.at(5, 0.6f));
    CHECK(same(f.list.dropIndicator(), Kind::Between, wb::kRootItem, 6));
    f.ptr(A::Move, {50, 280});  // below the last row
    CHECK(same(f.list.dropIndicator(), Kind::Between, wb::kRootItem, 10));
    f.list.setDropOnItems(true);
    f.ptr(A::Move, f.at(5, 0.5f));
    INFO(describe(f.list.dropIndicator()));
    CHECK(same(f.list.dropIndicator(), Kind::OnItem, wb::kRootItem, 5, 5));
    f.ptr(A::Move, f.at(5, 0.2f));
    CHECK(same(f.list.dropIndicator(), Kind::Between, wb::kRootItem, 5));
    f.ptr(A::Move, f.at(5, 0.8f));
    CHECK(same(f.list.dropIndicator(), Kind::Between, wb::kRootItem, 6));
    f.ptr(A::Up, f.at(5, 0.8f));
    CHECK_FALSE(f.list.dropIndicator());
}

namespace {

// A tree: a (expanded: a1, a2), b, c. Rows: a 0, a1 1, a2 2, b 3, c 4.
struct TreeFixture : Base {
    wb::TreeView& tree;
    std::shared_ptr<wb::TreeStore> store = std::make_shared<wb::TreeStore>();
    ItemKey a, a1, a2, b, c;
    TreeFixture() : tree(win.root().add<wb::TreeView>()) {
        a = store->add(wb::kRootItem, "a");
        a1 = store->add(a, "a1");
        a2 = store->add(a, "a2");
        b = store->add(wb::kRootItem, "b");
        c = store->add(wb::kRootItem, "c");
        tree.setModel(store)
            .setRowHeight(20)
            .setSelectionMode(SelectionMode::Multi)
            .setDragEnabled(true)
            .setDropEnabled(true);
        tree.expand(a);
        ctx.update(0);
    }
    wb::Vec2 at(std::size_t row, float frac = 0.5f) const {
        const wb::Rect r = tree.itemRect(row);
        return {r.x + 100, r.y + r.h * frac};
    }
    void startOn(std::size_t row) {
        ptr(A::Down, at(row));
        ptr(A::Move, at(row) + wb::Vec2{0, 6});
    }
};

}  // namespace

TEST_CASE("a tree reports the parent and child index, and OnItem in the middle") {
    TreeFixture f;
    CHECK(f.tree.dropOnItems());  // a tree's default
    f.tree.setSelection(range(f.c, f.c));
    f.startOn(4);
    REQUIRE(f.ctx.dragActive());
    f.ptr(A::Move, f.at(0, 0.9f));  // after an expanded parent's row: its first child
    CHECK(same(f.tree.dropIndicator(), Kind::Between, f.a, 0));
    f.ptr(A::Move, f.at(0, 0.1f));
    CHECK(same(f.tree.dropIndicator(), Kind::Between, wb::kRootItem, 0));
    f.ptr(A::Move, f.at(2, 0.1f));
    CHECK(same(f.tree.dropIndicator(), Kind::Between, f.a, 1));
    f.ptr(A::Move, f.at(2, 0.9f));
    CHECK(same(f.tree.dropIndicator(), Kind::Between, f.a, 2));
    f.ptr(A::Move, f.at(3, 0.5f));
    INFO(describe(f.tree.dropIndicator()));
    CHECK(same(f.tree.dropIndicator(), Kind::OnItem, wb::kRootItem, 1, f.b));
    f.ptr(A::Move, f.at(3, 0.9f));
    CHECK(same(f.tree.dropIndicator(), Kind::Between, wb::kRootItem, 2));
    f.ptr(A::Move, {100, 280});  // below the rows: the end of the top level
    CHECK(same(f.tree.dropIndicator(), Kind::Between, wb::kRootItem, 3));
    f.key(wb::Key::Escape);
    CHECK_FALSE(f.ctx.dragActive());
    CHECK_FALSE(f.tree.dropIndicator());
}

TEST_CASE("a tree refuses a drop into a dragged item's own subtree") {
    TreeFixture f;
    f.tree.setSelection(range(f.a, f.a));
    int dropped = 0;
    f.tree.onDropped([&](const wb::DragEvent&, const DropPosition&, DropAction) { ++dropped; });
    f.startOn(0);
    REQUIRE(f.ctx.dragActive());
    f.ptr(A::Move, f.at(1, 0.5f));  // onto a1, inside a
    CHECK_FALSE(f.tree.dropIndicator());
    REQUIRE(preview(f.win));
    CHECK(preview(f.win)->tag() == "refused");
    f.ptr(A::Move, f.at(2, 0.1f));  // between a1 and a2
    CHECK_FALSE(f.tree.dropIndicator());
    f.ptr(A::Move, f.at(0, 0.5f));  // onto a itself
    CHECK_FALSE(f.tree.dropIndicator());
    f.ptr(A::Move, f.at(0, 0.9f));  // a's first child
    CHECK_FALSE(f.tree.dropIndicator());
    f.ptr(A::Move, f.at(3, 0.1f));  // before b: allowed
    CHECK(same(f.tree.dropIndicator(), Kind::Between, wb::kRootItem, 1));
    CHECK(preview(f.win)->tag().empty());
    f.ptr(A::Move, f.at(1, 0.5f));
    f.ptr(A::Up, f.at(1, 0.5f));
    CHECK(dropped == 0);
}

TEST_CASE("a tree drop applied with TreeStore::move keeps the moved items selected, expanded and current") {
    TreeFixture f;
    f.tree.setSelection(range(f.a, f.a));
    f.tree.setCurrent(f.a);
    f.tree.onDropped([&](const wb::DragEvent& e, const DropPosition& p, DropAction act) {
        CHECK(act == DropAction::Move);
        const auto* items = e.data.value<wb::DraggedItems>(wb::kItemsFormat);
        REQUIRE(items);
        std::size_t index = p.index;
        for (ItemKey k : items->keys) {
            // The index counts after the item left: an item before the place shifts it down.
            const std::optional<std::size_t> from = f.store->indexOf(k);
            if (from && f.store->parentOf(k) == p.parent && *from < index) --index;
            CHECK(f.store->move(k, p.parent, index));
            ++index;
        }
    });
    f.startOn(0);
    f.ptr(A::Move, f.at(4, 0.9f));  // after c
    CHECK(same(f.tree.dropIndicator(), Kind::Between, wb::kRootItem, 3));
    f.ptr(A::Up, f.at(4, 0.9f));
    CHECK(f.store->indexOf(f.a) == 2u);
    CHECK(f.tree.isExpanded(f.a));
    CHECK(keysOf(f.tree.selection()) == Keys{f.a});
    CHECK(f.tree.current() == std::optional<ItemKey>{f.a});
    CHECK(f.tree.count() == 5);
    CHECK(f.tree.keyOfIndex(2) == std::optional<ItemKey>{f.a});
    CHECK(f.tree.keyOfIndex(3) == std::optional<ItemKey>{f.a1});
}

TEST_CASE("a tree drop of several items applied with moveItems keeps them selected and one current") {
    TreeFixture f;
    wb::ItemSelection sel;
    const ItemKey b = f.b;
    sel.add(f.a, f.a);
    sel.add(b, b);
    f.tree.setSelection(sel);
    f.tree.onDropped([&](const wb::DragEvent& e, const DropPosition& p, DropAction) {
        const auto* items = e.data.value<wb::DraggedItems>(wb::kItemsFormat);
        REQUIRE(items);
        CHECK(f.store->moveItems(items->keys, p.parent, p.index));
    });
    f.startOn(3);  // b, which becomes current
    f.ptr(A::Move, f.at(4, 0.9f));  // after c
    f.ptr(A::Up, f.at(4, 0.9f));
    CHECK(f.store->indexOf(f.a) == 1u);
    CHECK(f.store->indexOf(b) == 2u);
    CHECK(f.tree.isExpanded(f.a));
    CHECK(f.tree.selection().contains(f.a));
    CHECK(f.tree.selection().contains(b));
    CHECK(f.tree.selection().count() == 2);
    CHECK(f.tree.current() == std::optional<ItemKey>{b});
    CHECK(f.tree.keyOfIndex(4) == std::optional<ItemKey>{b});  // c, a, a's two children, b
}

TEST_CASE("a list drop of rows on both sides applied with moveRows keeps them selected and one current") {
    ListFixture f;
    wb::ItemSelection sel;
    for (ItemKey k : {ItemKey{1}, ItemKey{2}, ItemKey{5}, ItemKey{8}}) sel.add(k, k);
    f.list.setSelection(sel);
    f.list.onDropped([&](const wb::DragEvent& e, const DropPosition& p, DropAction) {
        const auto* items = e.data.value<wb::DraggedItems>(wb::kItemsFormat);
        REQUIRE(items);
        f.model->moveRows(items->keys, p.index);  // the view renumbers these keys while it runs
    });
    f.startOn(5);  // becomes current
    f.ptr(A::Move, f.at(4, 0.1f));  // before row 4
    REQUIRE(same(f.list.dropIndicator(), Kind::Between, wb::kRootItem, 4));
    f.ptr(A::Up, f.at(4, 0.1f));
    std::vector<std::string> now;
    for (std::size_t i = 0; i < 10; ++i) now.push_back(f.model->at(i));
    CHECK(now == std::vector<std::string>{"Row 0", "Row 3", "Row 1", "Row 2", "Row 5", "Row 8", "Row 4", "Row 6", "Row 7", "Row 9"});
    CHECK(keysOf(f.list.selection()) == Keys{2, 3, 4, 5});
    CHECK(f.list.current() == std::optional<ItemKey>{4});
}

TEST_CASE("a grid reports the index before or after a cell and OnItem in the middle") {
    Base f;
    auto& grid = f.win.root().add<wb::GridView>();
    grid.setModel(rows(5)).setSelectionMode(SelectionMode::Multi).setDragEnabled(true).setDropEnabled(true);
    f.ctx.update(0);
    CHECK(grid.dropOnItems());  // a grid's default
    REQUIRE(grid.columns() == 3);
    grid.setSelection(range(0, 1));
    const wb::Rect c0 = grid.itemRect(0);
    f.ptr(A::Down, {c0.x + 48, c0.y + 50});
    f.ptr(A::Move, {c0.x + 48, c0.y + 60});
    REQUIRE(f.ctx.dragActive());
    CHECK_FALSE(grid.marquee());
    const wb::Rect r = grid.itemRect(4);
    f.ptr(A::Move, {r.x + 10, r.y + 50});
    CHECK(same(grid.dropIndicator(), Kind::Between, wb::kRootItem, 4));
    f.ptr(A::Move, {r.x + 86, r.y + 50});
    CHECK(same(grid.dropIndicator(), Kind::Between, wb::kRootItem, 5));
    f.ptr(A::Move, {r.x + 48, r.y + 50});
    CHECK(same(grid.dropIndicator(), Kind::OnItem, wb::kRootItem, 4, 4));
    f.ptr(A::Move, {r.x + 104 + 48, r.y + 50});  // the empty place after the last cell
    CHECK(same(grid.dropIndicator(), Kind::Between, wb::kRootItem, 5));
    grid.setDropOnItems(false);
    f.ptr(A::Move, {r.x + 40, r.y + 50});
    CHECK(same(grid.dropIndicator(), Kind::Between, wb::kRootItem, 4));
    f.ptr(A::Move, {r.x + 56, r.y + 50});
    CHECK(same(grid.dropIndicator(), Kind::Between, wb::kRootItem, 5));
    f.ptr(A::Up, {r.x + 56, r.y + 50});
    // The press's selection is kept (no marquee, no pending press).
    CHECK(keysOf(grid.selection()) == Keys{0, 1});
    CHECK_FALSE(grid.marquee());
}

TEST_CASE("a sorted table's drop index maps to a model row with keyOfIndex") {
    Base f;
    auto& table = f.win.root().add<wb::TableView>();
    auto model = std::make_shared<wb::StringListModel>(std::vector<std::string>{"pear", "Apple", "fig", "banana"});
    wb::TableColumn col;
    col.title = "Name";
    table.setColumns({col}).setModel(model);
    table.setSelectionMode(SelectionMode::Multi).setDragEnabled(true).setDropEnabled(true);
    table.setSort(0, wb::SortOrder::Ascending);  // Apple 1, banana 3, fig 2, pear 0
    // A host filter (the default refuses own-row reorders of a sorted table).
    table.setDropFilter([&](const wb::DragEvent& e, const DropPosition&) {
        return e.source == &table.body() ? DropAction::Move : DropAction::Ignore;
    });
    f.ctx.update(0);
    std::optional<ItemKey> target;
    table.onDropped([&](const wb::DragEvent&, const DropPosition& p, DropAction) {
        target = table.body().keyOfIndex(p.index);
    });
    std::string text;
    table.onDragStarting([&](const std::vector<ItemKey>& keys, wb::DragData& d, wb::DragOptions&) {
        CHECK(keys == Keys{3, 0});  // view order: banana, pear
        text = std::string(d.text(wb::kTextFormat).value_or(""));
    });
    wb::ItemSelection s;
    s.add(0, 0);
    s.add(3, 3);
    table.body().setSelection(s);
    auto at = [&](std::size_t row, float frac) {
        const wb::Rect r = table.body().itemRect(row);
        return wb::Vec2{r.x + 40, r.y + r.h * frac};
    };
    f.ptr(A::Down, at(3, 0.5f));
    f.ptr(A::Move, at(3, 0.5f) + wb::Vec2{0, -6});
    REQUIRE(f.ctx.dragActive());
    CHECK(text == "banana\npear");
    f.ptr(A::Move, at(1, 0.1f));
    CHECK(same(table.body().dropIndicator(), Kind::Between, wb::kRootItem, 1));
    f.ptr(A::Up, at(1, 0.1f));
    CHECK(target == std::optional<ItemKey>{3});  // banana (unsorted, view index 1 is Apple, 1)
}

TEST_CASE("the drop indicator follows the position and clears on leave") {
    Base f;
    auto& canvas = f.win.root().add<wb::Canvas>();
    auto& list = place(canvas.add<wb::ListView>(), 0, 0, 200, 300);
    place(canvas.add<wb::Panel>(), 200, 0, 400, 300);
    list.setModel(rows(10)).setRowHeight(20).setDragEnabled(true).setDropEnabled(true);
    f.ctx.update(0);
    list.setSelection(range(0, 0));
    auto at = [&](std::size_t row, float frac) {
        const wb::Rect r = list.itemRect(row);
        return wb::Vec2{r.x + 50, r.y + r.h * frac};
    };
    CHECK_FALSE(list.dropIndicator());
    f.ptr(A::Down, at(0, 0.5f));
    f.ptr(A::Move, at(0, 0.5f) + wb::Vec2{0, 6});
    REQUIRE(f.ctx.dragActive());
    f.ptr(A::Move, at(3, 0.1f));
    CHECK(same(list.dropIndicator(), Kind::Between, wb::kRootItem, 3));
    f.ptr(A::Move, at(6, 0.9f));
    CHECK(same(list.dropIndicator(), Kind::Between, wb::kRootItem, 7));
    f.ptr(A::Move, {300, 100});  // over the panel: the list is left
    CHECK_FALSE(list.dropIndicator());
    f.ptr(A::Move, at(2, 0.1f));
    CHECK(same(list.dropIndicator(), Kind::Between, wb::kRootItem, 2));
    f.key(wb::Key::Escape);  // a cancel leaves it too
    CHECK_FALSE(f.ctx.dragActive());
    CHECK_FALSE(list.dropIndicator());
}

TEST_CASE("the default filter accepts only this view's items as a move") {
    Base f;
    auto& canvas = f.win.root().add<wb::Canvas>();
    auto& one = place(canvas.add<wb::ListView>(), 0, 0, 150, 300);
    auto& two = place(canvas.add<wb::ListView>(), 150, 0, 300, 300);
    auto& source = place(canvas.add<wb::Panel>(), 300, 0, 400, 300);
    for (wb::ListView* v : {&one, &two}) v->setModel(rows(10)).setRowHeight(20).setDragEnabled(true).setDropEnabled(true);
    f.ctx.update(0);
    std::vector<DropAction> finished;
    int droppedOnTwo = 0;
    two.onDropped([&](const wb::DragEvent&, const DropPosition&, DropAction) { ++droppedOnTwo; });
    one.onDragStarting([&](const std::vector<ItemKey>&, wb::DragData&, wb::DragOptions& o) {
        o.finished = [&](const wb::DragResult& r) { finished.push_back(r.action); };
    });
    one.setSelection(range(1, 1));
    const wb::Rect r1 = one.itemRect(1);
    f.ptr(A::Down, {r1.x + 20, r1.y + 10});
    f.ptr(A::Move, {r1.x + 20, r1.y + 16});
    REQUIRE(f.ctx.dragActive());
    CHECK(same(one.dropIndicator(), Kind::Between, wb::kRootItem, 2));  // its own: accepted
    const wb::Rect r2 = two.itemRect(4);
    f.ptr(A::Move, {r2.x + 20, r2.y + 2});
    CHECK_FALSE(two.dropIndicator());
    CHECK(preview(f.win)->tag() == "refused");
    f.ptr(A::Up, {r2.x + 20, r2.y + 2});
    CHECK(droppedOnTwo == 0);
    CHECK(finished == std::vector<DropAction>{DropAction::Ignore});

    // A kItemsFormat value naming `two` from another source: refused (the source decides, P20).
    source.setDragSource([&](wb::DragData& d, wb::DragOptions& o) {
        d.setValue(std::string(wb::kItemsFormat), wb::DraggedItems{&two, {1}});
        o.label = "x";
        return true;
    });
    f.ptr(A::Down, {350, 100});
    f.ptr(A::Move, {350, 110});
    REQUIRE(f.ctx.dragActive());
    f.ptr(A::Move, {r2.x + 20, r2.y + 2});
    CHECK_FALSE(two.dropIndicator());
    f.ptr(A::Up, {r2.x + 20, r2.y + 2});
    CHECK(droppedOnTwo == 0);

    // A source accepted while it lives (a filter that takes the value's view only from that
    // view as the source) is refused once destroyed: the source reads as null, while the value
    // still names its old address.
    source.setDragSource([&](wb::DragData& d, wb::DragOptions& o) {
        d.setValue(std::string(wb::kItemsFormat), wb::DraggedItems{&source, {1}});
        o.label = "x";
        return true;
    });
    const wb::Widget* const sourceAddr = &source;
    bool valueNamedSource = false;
    two.setDropFilter([&](const wb::DragEvent& e, const DropPosition&) {
        const auto* items = e.data.value<wb::DraggedItems>(wb::kItemsFormat);
        valueNamedSource = items && items->view == sourceAddr;
        return items && e.source && items->view == e.source ? DropAction::Copy : DropAction::Ignore;
    });
    f.ptr(A::Down, {350, 100});
    f.ptr(A::Move, {350, 110});
    REQUIRE(f.ctx.dragActive());
    f.ptr(A::Move, {r2.x + 20, r2.y + 2});
    CHECK(same(two.dropIndicator(), Kind::Between, wb::kRootItem, 4));
    source.remove();
    f.ctx.update(0);
    f.ptr(A::Move, {r2.x + 20, r2.y + 4});
    CHECK(valueNamedSource);
    CHECK_FALSE(two.dropIndicator());
    f.ptr(A::Up, {r2.x + 20, r2.y + 4});
    CHECK(droppedOnTwo == 0);
}

TEST_CASE("dragStarting may add formats and change the label") {
    ListFixture f;
    f.list.setSelection(range(1, 1));
    f.list.onDragStarting([&](const std::vector<ItemKey>& keys, wb::DragData& d, wb::DragOptions& o) {
        d.setText("app/rows", std::to_string(keys.size()));
        o.label = "One row";
        o.allowed = DropAction::Copy | DropAction::Move;
    });
    std::string seen;
    f.list.setDropFilter([&](const wb::DragEvent& e, const DropPosition&) {
        seen = std::string(e.data.text("app/rows").value_or(""));
        return e.source == &f.list ? DropAction::Move : DropAction::Ignore;
    });
    f.startOn(1);
    REQUIRE(f.ctx.dragActive());
    REQUIRE(preview(f.win));
    CHECK(preview(f.win)->label() == "One row");
    f.ptr(A::Move, f.at(5));
    CHECK(seen == "1");
    f.ptr(A::Up, f.at(5));
}

TEST_CASE("a filter lets a list drop onto a tree and dropped fires there") {
    Base f;
    auto& canvas = f.win.root().add<wb::Canvas>();
    auto& list = place(canvas.add<wb::ListView>(), 0, 0, 200, 300);
    auto& tree = place(canvas.add<wb::TreeView>(), 200, 0, 400, 300);
    auto store = std::make_shared<wb::TreeStore>();
    const ItemKey folder = store->add(wb::kRootItem, "folder");
    store->add(wb::kRootItem, "other");
    auto model = rows(10);
    list.setModel(model).setRowHeight(20).setSelectionMode(SelectionMode::Multi).setDragEnabled(true);
    tree.setModel(store).setRowHeight(20).setDropEnabled(true);
    tree.setDropFilter([&](const wb::DragEvent& e, const DropPosition& p) {
        const auto* items = e.data.value<wb::DraggedItems>(wb::kItemsFormat);
        if (!items || items->view != &list || e.source != &list || p.kind != Kind::OnItem) return DropAction::Ignore;
        return DropAction::Copy;
    });
    std::vector<std::pair<DropPosition, DropAction>> drops;
    tree.onDropped([&](const wb::DragEvent& e, const DropPosition& p, DropAction act) {
        drops.emplace_back(p, act);
        for (ItemKey k : e.data.value<wb::DraggedItems>(wb::kItemsFormat)->keys) store->add(p.item, model->at(k));
    });
    f.ctx.update(0);
    list.setSelection(range(3, 4));
    const wb::Rect r = list.itemRect(3);
    f.ptr(A::Down, {r.x + 20, r.y + 10});
    f.ptr(A::Move, {r.x + 20, r.y + 16});
    REQUIRE(f.ctx.dragActive());
    const wb::Rect t = tree.itemRect(0);
    f.ptr(A::Move, {t.x + 60, t.y + 2});  // the top quarter: Between, refused by the filter
    CHECK_FALSE(tree.dropIndicator());
    f.ptr(A::Move, {t.x + 60, t.y + 10});
    CHECK(same(tree.dropIndicator(), Kind::OnItem, wb::kRootItem, 0, folder));
    f.ptr(A::Up, {t.x + 60, t.y + 10});
    REQUIRE(drops.size() == 1);
    CHECK(drops[0].second == DropAction::Copy);
    CHECK(store->childCount(folder) == 2);
    CHECK(store->text(store->child(folder, 1), 0) == "Row 4");
    CHECK(list.count() == 10);
}

TEST_CASE("a touch long press on a row starts a drag of the selection") {
    ListFixture f(100);
    f.list.setSelection(range(2, 4));
    Keys started;
    f.list.onDragStarting([&](const std::vector<ItemKey>& keys, wb::DragData&, wb::DragOptions&) { started = keys; });
    int drops = 0;
    f.list.onDropped([&](const wb::DragEvent&, const DropPosition&, DropAction) { ++drops; });
    // A quick swipe pans and drags nothing.
    f.ptr(A::Down, f.at(5), PointerType::Touch, 1);
    f.ptr(A::Move, f.at(5) + wb::Vec2{0, -30}, PointerType::Touch, 1);
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(f.list.scrollOffset().y == doctest::Approx(30));
    f.ptr(A::Up, f.at(5) + wb::Vec2{0, -30}, PointerType::Touch, 1);
    f.ctx.update(5);  // any fling ends
    f.list.setScrollOffset({0, 0});
    f.ctx.update(0);
    CHECK(keysOf(f.list.selection()) == Keys{2, 3, 4});
    // A long press then a move drags the selection.
    f.ptr(A::Down, f.at(3), PointerType::Touch, 2);
    f.ctx.update(0.6);
    f.ptr(A::Move, f.at(3) + wb::Vec2{0, 20}, PointerType::Touch, 2);
    REQUIRE(f.ctx.dragActive());
    CHECK(started == Keys{2, 3, 4});
    CHECK(f.list.scrollOffset().y == 0);
    f.ptr(A::Move, f.at(8, 0.1f), PointerType::Touch, 2);
    f.ptr(A::Up, f.at(8, 0.1f), PointerType::Touch, 2);
    CHECK(drops == 1);
    CHECK(keysOf(f.list.selection()) == Keys{2, 3, 4});  // no tap selected the pressed row
    // A long press on an unselected row selects it and drags it.
    f.ptr(A::Down, f.at(7), PointerType::Touch, 3);
    f.ctx.update(0.6);
    f.ptr(A::Move, f.at(7) + wb::Vec2{0, 20}, PointerType::Touch, 3);
    REQUIRE(f.ctx.dragActive());
    CHECK(started == Keys{7});
    CHECK(keysOf(f.list.selection()) == Keys{7});
    f.ptr(A::Up, f.at(7) + wb::Vec2{0, 20}, PointerType::Touch, 3);
}

TEST_CASE("a drag near the bottom edge auto-scrolls the list") {
    ListFixture f(100);
    f.list.setSelection(range(0, 0));
    f.startOn(0);
    REQUIRE(f.ctx.dragActive());
    f.ptr(A::Move, {50, 295});
    for (int i = 0; i < 10; ++i) f.ctx.update(1.0 / 60);
    CHECK(f.list.scrollOffset().y > 50);
    // The indicator follows the rows under the pointer.
    const auto ind = f.list.dropIndicator();
    REQUIRE(ind);
    CHECK(ind->index > 15);
    f.ptr(A::Up, {50, 295});
    CHECK_FALSE(f.list.dropIndicator());
}

TEST_CASE("removing the source view's rows in dropped is safe") {
    Base f;
    auto& canvas = f.win.root().add<wb::Canvas>();
    auto& from = place(canvas.add<wb::ListView>(), 0, 0, 200, 300);
    auto& to = place(canvas.add<wb::ListView>(), 200, 0, 400, 300);
    auto source = rows(10), dest = rows(3);
    from.setModel(source).setRowHeight(20).setSelectionMode(SelectionMode::Multi).setDragEnabled(true);
    to.setModel(dest).setRowHeight(20).setDropEnabled(true);
    to.setDropFilter([&](const wb::DragEvent& e, const DropPosition&) {
        return e.source == &from ? DropAction::Move : DropAction::Ignore;
    });
    std::vector<DropAction> finished;
    from.onDragStarting([&](const std::vector<ItemKey>&, wb::DragData&, wb::DragOptions& o) {
        o.finished = [&](const wb::DragResult& r) { finished.push_back(r.action); };
    });
    to.onDropped([&](const wb::DragEvent& e, const DropPosition& p, DropAction) {
        const auto keys = e.data.value<wb::DraggedItems>(wb::kItemsFormat)->keys;
        std::size_t at = p.index;
        for (ItemKey k : keys) dest->insert(at++, source->at(k));
        // The source's rows go (last first), with their bound items.
        for (auto it = keys.rbegin(); it != keys.rend(); ++it) source->remove(*it);
    });
    f.ctx.update(0);
    from.setSelection(range(2, 6));
    const wb::Rect r = from.itemRect(4);
    f.ptr(A::Down, {r.x + 20, r.y + 10});
    f.ptr(A::Move, {r.x + 20, r.y + 16});
    REQUIRE(f.ctx.dragActive());
    const wb::Rect t = to.itemRect(1);
    f.ptr(A::Move, {t.x + 20, t.y + 2});
    f.ptr(A::Up, {t.x + 20, t.y + 2});
    f.ctx.update(0);
    CHECK(from.count() == 5);
    CHECK(to.count() == 8);
    CHECK(finished == std::vector<DropAction>{DropAction::Move});
    CHECK(from.selection().empty());
    CHECK(dest->at(1) == "Row 2");
    // The source still works.
    from.setSelection(range(0, 0));
    f.ptr(A::Down, {r.x + 20, from.itemRect(0).y + 10});
    f.ptr(A::Move, {r.x + 20, from.itemRect(0).y + 16});
    CHECK(f.ctx.dragActive());
    f.key(wb::Key::Escape);
    CHECK(finished.size() == 2);
}

TEST_CASE("the drop reads the position again after a model change at the same point") {
    ListFixture f;
    f.list.setSelection(range(0, 0));
    std::vector<DropPosition> drops;
    f.list.onDropped([&](const wb::DragEvent&, const DropPosition& p, DropAction) { drops.push_back(p); });
    f.startOn(0);
    REQUIRE(f.ctx.dragActive());
    const wb::Vec2 at = f.at(8, 0.1f);
    f.ptr(A::Move, at);
    CHECK(same(f.list.dropIndicator(), Kind::Between, wb::kRootItem, 8));
    f.model->remove(0, 6);  // four rows left: the point is past the last one
    f.ptr(A::Up, at);  // the same point: the session does not ask again
    REQUIRE(drops.size() == 1);
    CHECK(same(drops[0], Kind::Between, wb::kRootItem, 4));
}

TEST_CASE("a point beside a row is on that row") {
    // Rows inset 20 units from each side of the view.
    struct InsetList : wb::ListView {
        wb::Rect itemBox(std::size_t i, wb::Rect cb) const override {
            wb::Rect r = wb::ListView::itemBox(i, cb);
            r.x += 20;
            r.w -= 40;
            return r;
        }
    };
    Base f;
    auto& list = f.win.root().add<InsetList>();
    list.setModel(rows(10)).setRowHeight(20).setDragEnabled(true).setDropEnabled(true);
    f.ctx.update(0);
    list.setSelection(range(0, 0));
    const wb::Rect r0 = list.itemRect(0);
    f.ptr(A::Down, {r0.x + 50, r0.y + 10});
    f.ptr(A::Move, {r0.x + 50, r0.y + 16});
    REQUIRE(f.ctx.dragActive());
    const wb::Rect r5 = list.itemRect(5);
    f.ptr(A::Move, {list.bounds().x + 5, r5.y + 2});
    CHECK(same(list.dropIndicator(), Kind::Between, wb::kRootItem, 5));
    f.ptr(A::Move, {list.bounds().x + list.bounds().w - 5, r5.y + 18});
    CHECK(same(list.dropIndicator(), Kind::Between, wb::kRootItem, 6));
    f.key(wb::Key::Escape);
}

TEST_CASE("a drag start aborts when dragStarting changes the rows") {
    ListFixture f;
    f.list.setSelection(range(2, 4));
    int starts = 0;
    f.list.onDragStarting([&](const std::vector<ItemKey>&, wb::DragData&, wb::DragOptions&) {
        ++starts;
        f.model->remove(9);  // a row elsewhere: the keys and texts may be stale
    });
    f.startOn(3);
    CHECK(starts == 1);
    CHECK_FALSE(f.ctx.dragActive());
    CHECK_FALSE(preview(f.win));
    f.ptr(A::Move, f.at(6));  // no second attempt for this press
    CHECK(starts == 1);
    CHECK_FALSE(f.ctx.dragActive());
    // The press goes on as a plain press: its release selects the pressed row.
    f.ptr(A::Up, f.at(6));
    CHECK(keysOf(f.list.selection()) == Keys{3});
}

TEST_CASE("a tree's drop lookups read a bounded number of rows per move") {
    Base f;
    auto& tree = f.win.root().add<wb::TreeView>();
    auto store = std::make_shared<wb::TreeStore>();
    constexpr std::size_t kN = 100000;
    for (std::size_t i = 0; i < kN; ++i) store->add(wb::kRootItem, "n" + std::to_string(i));
    tree.setModel(store).setRowHeight(20).setDragEnabled(true).setDropEnabled(true);
    tree.scrollToIndex(kN - 1);
    f.ctx.update(0);
    const ItemKey dragged = *tree.keyOfIndex(kN - 3);
    tree.setSelection(range(dragged, dragged));
    auto at = [&](std::size_t row, float frac) {
        const wb::Rect r = tree.itemRect(row);
        return wb::Vec2{r.x + 100, r.y + r.h * frac};
    };
    f.ptr(A::Down, at(kN - 3, 0.5f));
    f.ptr(A::Move, at(kN - 3, 0.5f) + wb::Vec2{0, 6});
    REQUIRE(f.ctx.dragActive());
    f.ptr(A::Move, at(kN - 8, 0.5f));  // the first lookup walks back to the root once
    CHECK(same(tree.dropIndicator(), Kind::OnItem, wb::kRootItem, kN - 8, *tree.keyOfIndex(kN - 8)));
    const std::size_t before = wb::TestAccess::dropRowReads(tree);
    int moves = 0;
    for (int round = 0; round < 4; ++round)
        for (std::size_t row = kN - 10; row < kN; ++row)
            for (float frac : {0.1f, 0.5f, 0.9f}) {
                f.ptr(A::Move, at(row, frac));
                ++moves;
            }
    CHECK(same(tree.dropIndicator(), Kind::Between, wb::kRootItem, kN));
    const std::size_t perMoves = wb::TestAccess::dropRowReads(tree) - before;
    INFO("rows read over " << moves << " moves: " << perMoves);
    CHECK(perMoves <= kN + 20 * static_cast<std::size_t>(moves));  // the top-level count once, then O(1)
    // Onto the dragged row itself: refused (a binary search per Move).
    f.ptr(A::Move, at(kN - 3, 0.5f));
    CHECK_FALSE(tree.dropIndicator());
    const std::size_t again = wb::TestAccess::dropRowReads(tree);
    for (int i = 0; i < 20; ++i) f.ptr(A::Move, at(kN - 3, 0.4f + 0.01f * static_cast<float>(i)));
    CHECK(wb::TestAccess::dropRowReads(tree) - again <= 20);
    f.key(wb::Key::Escape);
}

TEST_CASE("a view's DropHandler hears leave only when its over made the view the target") {
    Base f;
    auto& canvas = f.win.root().add<wb::Canvas>();
    auto& list = place(canvas.add<wb::ListView>(), 0, 0, 200, 300);
    place(canvas.add<wb::Panel>(), 200, 0, 400, 300);
    list.setModel(rows(10)).setRowHeight(20).setDragEnabled(true).setDropEnabled(true);
    int overs = 0, leaves = 0, drops = 0;
    DropAction answer = DropAction::Ignore;
    list.setDropHandler({.over = [&](const wb::DragEvent&) { ++overs; return answer; },
                         .leave = [&] { ++leaves; },
                         .drop = [&](const wb::DragEvent&, DropAction) { ++drops; return true; }});
    f.ctx.update(0);
    list.setSelection(range(0, 0));
    auto at = [&](std::size_t row, float frac) {
        const wb::Rect r = list.itemRect(row);
        return wb::Vec2{r.x + 50, r.y + r.h * frac};
    };
    f.ptr(A::Down, at(0, 0.5f));
    f.ptr(A::Move, at(0, 0.5f) + wb::Vec2{0, 6});
    REQUIRE(f.ctx.dragActive());
    f.ptr(A::Move, at(4, 0.1f));
    CHECK(same(list.dropIndicator(), Kind::Between, wb::kRootItem, 4));
    // Drops turned off mid-hover: the indicator goes; the handler was never the target.
    list.setDropEnabled(false);
    CHECK_FALSE(list.dropIndicator());
    f.ptr(A::Move, {300, 100});
    CHECK(overs == 0);
    CHECK(leaves == 0);
    // Asked, but refusing: still no leave.
    f.ptr(A::Move, at(4, 0.1f));
    CHECK(overs == 1);
    f.ptr(A::Move, {300, 100});
    CHECK(leaves == 0);
    // Accepting: the handler is the target and hears leave, then the drop.
    answer = DropAction::Move;
    f.ptr(A::Move, at(4, 0.1f));
    f.ptr(A::Move, {300, 100});
    CHECK(leaves == 1);
    f.ptr(A::Move, at(4, 0.1f));
    f.ptr(A::Up, at(4, 0.1f));
    CHECK(drops == 1);
    CHECK(leaves == 1);
}

TEST_CASE("removing the target view mid-drag or in dropped is safe") {
    Base f;
    auto& canvas = f.win.root().add<wb::Canvas>();
    auto& from = place(canvas.add<wb::ListView>(), 0, 0, 200, 300);
    from.setModel(rows(10)).setRowHeight(20).setDragEnabled(true);
    std::vector<DropAction> finished;
    from.onDragStarting([&](const std::vector<ItemKey>&, wb::DragData&, wb::DragOptions& o) {
        o.finished = [&](const wb::DragResult& r) { finished.push_back(r.action); };
    });
    auto addTarget = [&] {
        auto& to = place(canvas.add<wb::ListView>(), 200, 0, 400, 300);
        to.setModel(rows(5)).setRowHeight(20).setDropEnabled(true);
        to.setDropFilter([&](const wb::DragEvent& e, const DropPosition&) {
            return e.source == &from ? DropAction::Copy : DropAction::Ignore;
        });
        return &to;
    };
    from.setSelection(range(1, 1));
    f.ctx.update(0);
    auto start = [&] {
        const wb::Rect r = from.itemRect(1);
        f.ptr(A::Down, {r.x + 20, r.y + 10});
        f.ptr(A::Move, {r.x + 20, r.y + 16});
    };
    // Removed while it shows the indicator.
    wb::ListView* to = addTarget();
    f.ctx.update(0);
    start();
    REQUIRE(f.ctx.dragActive());
    f.ptr(A::Move, {250, 22});
    CHECK(same(to->dropIndicator(), Kind::Between, wb::kRootItem, 1));
    to->remove();
    f.ctx.update(0);
    f.ptr(A::Move, {250, 24});
    f.ptr(A::Up, {250, 24});
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(finished == std::vector<DropAction>{DropAction::Ignore});
    // Removed by its own dropped handler.
    to = addTarget();
    int dropped = 0;
    to->onDropped([&](const wb::DragEvent&, const DropPosition&, DropAction) {
        ++dropped;
        to->remove();
    });
    f.ctx.update(0);
    start();
    REQUIRE(f.ctx.dragActive());
    f.ptr(A::Move, {250, 22});
    f.ptr(A::Up, {250, 22});
    f.ctx.update(0);
    CHECK(dropped == 1);
    CHECK(finished == std::vector<DropAction>{DropAction::Ignore, DropAction::Copy});
    CHECK(canvas.children().size() == 1);
}

TEST_CASE("a view's DropHandler whose over accepted and then refuses hears leave once") {
    Base f;
    auto& canvas = f.win.root().add<wb::Canvas>();
    auto& list = place(canvas.add<wb::ListView>(), 0, 0, 200, 300);
    list.setModel(rows(10)).setRowHeight(20).setDragEnabled(true);
    int leaves = 0, drops = 0;
    DropAction answer = DropAction::Move;
    list.setDropHandler({.over = [&](const wb::DragEvent&) { return answer; },
                         .leave = [&] { ++leaves; },
                         .drop = [&](const wb::DragEvent&, DropAction) { ++drops; return true; }});
    f.ctx.update(0);
    list.setSelection(range(0, 0));
    auto at = [&](std::size_t row) {
        const wb::Rect r = list.itemRect(row);
        return wb::Vec2{r.x + 50, r.y + r.h * 0.5f};
    };
    f.ptr(A::Down, at(0));
    f.ptr(A::Move, at(0) + wb::Vec2{0, 6});
    REQUIRE(f.ctx.dragActive());
    f.ptr(A::Move, at(4));  // accepted: the handler is the target
    CHECK(leaves == 0);
    answer = DropAction::Ignore;
    f.ptr(A::Move, at(5));  // the same view refuses now: leave, as a plain widget's handler gets
    CHECK(leaves == 1);
    f.ptr(A::Move, at(6));  // still refusing: no second leave
    CHECK(leaves == 1);
    answer = DropAction::Move;
    f.ptr(A::Move, at(4));
    f.ptr(A::Up, at(4));
    CHECK(drops == 1);
    CHECK(leaves == 1);
}

TEST_CASE("rows inserted or removed mid-drag keep the dragged keys on the same data") {
    ListFixture f;
    f.list.setSelection(range(2, 4));
    std::vector<Keys> seen;  // the keys the drop saw
    std::vector<std::string> texts;
    f.list.onDropped([&](const wb::DragEvent& e, const DropPosition&, DropAction) {
        const auto* items = e.data.value<wb::DraggedItems>(wb::kItemsFormat);
        REQUIRE(items);
        seen.push_back(items->keys);
        for (ItemKey k : items->keys) texts.push_back(f.model->text(static_cast<std::size_t>(k), 0));
    });
    f.startOn(3);
    REQUIRE(f.ctx.dragActive());
    f.model->insert(0, "new 0");  // above the dragged rows: their keys shift
    f.model->insert(0, "new 1");
    f.model->remove(5);           // Row 3, now at 5: dropped from the drag
    f.model->insert(11, "below");  // after them: no shift
    f.ctx.update(0);
    REQUIRE(f.ctx.dragActive());
    f.ptr(A::Move, f.at(9, 0.1f));
    f.ptr(A::Up, f.at(9, 0.1f));
    REQUIRE(seen.size() == 1);
    CHECK(seen[0] == Keys{4, 5});
    CHECK(texts == std::vector<std::string>{"Row 2", "Row 4"});
}

TEST_CASE("a sorted table's dragged keys follow model rows inserted mid-drag") {
    Base f;
    auto& table = f.win.root().add<wb::TableView>();
    auto model = std::make_shared<wb::StringListModel>(std::vector<std::string>{"pear", "Apple", "fig", "banana"});
    wb::TableColumn col;
    col.title = "Name";
    table.setColumns({col}).setModel(model);
    table.setSelectionMode(SelectionMode::Multi).setDragEnabled(true).setDropEnabled(true);
    table.setSort(0, wb::SortOrder::Ascending);  // Apple 1, banana 3, fig 2, pear 0
    table.setDropFilter([](const wb::DragEvent&, const DropPosition&) { return DropAction::Move; });
    f.ctx.update(0);
    std::vector<std::string> texts;
    table.onDropped([&](const wb::DragEvent& e, const DropPosition&, DropAction) {
        const auto* items = e.data.value<wb::DraggedItems>(wb::kItemsFormat);
        REQUIRE(items);
        for (ItemKey k : items->keys) texts.push_back(model->text(static_cast<std::size_t>(k), 0));
    });
    wb::ItemSelection s;
    s.add(0, 0);
    s.add(3, 3);
    table.body().setSelection(s);
    auto at = [&](std::size_t row, float frac) {
        const wb::Rect r = table.body().itemRect(row);
        return wb::Vec2{r.x + 40, r.y + r.h * frac};
    };
    f.ptr(A::Down, at(1, 0.5f));  // banana
    f.ptr(A::Move, at(1, 0.5f) + wb::Vec2{0, 6});
    REQUIRE(f.ctx.dragActive());
    model->insert(0, "cherry");  // model rows 0.. shift; the view re-sorts
    model->remove(2);            // Apple (model row 2 now): not dragged
    f.ctx.update(0);
    REQUIRE(f.ctx.dragActive());
    f.ptr(A::Move, at(0, 0.1f));
    f.ptr(A::Up, at(0, 0.1f));
    CHECK(texts == std::vector<std::string>{"banana", "pear"});
}

TEST_CASE("a tree drag drops the keys of removed items and keeps collapsed ones") {
    TreeFixture f;
    wb::ItemSelection s;
    s.add(f.a1, f.a1);
    s.add(f.b, f.b);
    s.add(f.c, f.c);
    f.tree.setSelection(s);
    std::optional<Keys> seen;
    f.tree.onDropped([&](const wb::DragEvent& e, const DropPosition&, DropAction) {
        if (const auto* items = e.data.value<wb::DraggedItems>(wb::kItemsFormat)) seen = items->keys;
    });
    f.startOn(3);  // b
    REQUIRE(f.ctx.dragActive());
    f.tree.collapse(f.a);  // a1's row goes, the item stays
    f.store->remove(f.b);
    f.ctx.update(0);
    REQUIRE(f.ctx.dragActive());
    f.ptr(A::Move, f.at(0, 0.1f));
    f.ptr(A::Up, f.at(0, 0.1f));
    CHECK(seen == std::optional<Keys>{Keys{f.a1, f.c}});
}

TEST_CASE("a tree drag drops keys of items removed while hidden") {
    TreeFixture f;
    const ItemKey x = f.store->add(f.a2, "x");
    const ItemKey y = f.store->add(f.a2, "y");
    f.tree.expand(f.a2);
    f.ctx.update(0);  // rows: a a1 a2 x y b c
    wb::ItemSelection s;
    s.add(x, y);
    f.tree.setSelection(s);
    std::optional<Keys> seen;
    f.tree.onDropped([&](const wb::DragEvent& e, const DropPosition&, DropAction) {
        if (const auto* items = e.data.value<wb::DraggedItems>(wb::kItemsFormat)) seen = items->keys;
    });
    f.startOn(3);  // x
    REQUIRE(f.ctx.dragActive());
    f.tree.collapse(f.a);
    f.store->remove(y);  // its parent is hidden: no row to report it
    f.ctx.update(0);
    REQUIRE(f.ctx.dragActive());
    f.ptr(A::Move, f.at(0, 0.1f));
    f.ptr(A::Up, f.at(0, 0.1f));
    CHECK(seen == std::optional<Keys>{Keys{x}});
}

TEST_CASE("a model reset of the source view cancels its drag") {
    ListFixture f;
    f.list.setSelection(range(2, 4));
    std::vector<DropAction> finished;
    f.list.onDragStarting([&](const std::vector<ItemKey>&, wb::DragData&, wb::DragOptions& o) {
        o.finished = [&](const wb::DragResult& r) { finished.push_back(r.action); };
    });
    int drops = 0;
    f.list.onDropped([&](const wb::DragEvent&, const DropPosition&, DropAction) { ++drops; });
    f.startOn(3);
    REQUIRE(f.ctx.dragActive());
    f.model->setRows({"x", "y", "z", "w", "v", "u"});
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(finished == std::vector<DropAction>{DropAction::Ignore});
    CHECK(preview(f.win) == nullptr);
    f.ptr(A::Move, f.at(1, 0.1f));
    f.ptr(A::Up, f.at(1, 0.1f));
    CHECK(drops == 0);
}

TEST_CASE("a sorted table's default filter refuses reorders of its own rows but not drops on them") {
    Base f;
    auto& table = f.win.root().add<wb::TableView>();
    auto model = std::make_shared<wb::StringListModel>(std::vector<std::string>{"pear", "Apple", "fig", "banana"});
    wb::TableColumn col;
    col.title = "Name";
    table.setColumns({col}).setModel(model);
    table.setSelectionMode(SelectionMode::Single).setDragEnabled(true).setDropEnabled(true);
    std::vector<DropPosition> drops;
    table.onDropped([&](const wb::DragEvent&, const DropPosition& p, DropAction) { drops.push_back(p); });
    f.ctx.update(0);
    auto at = [&](std::size_t row, float frac) {
        const wb::Rect r = table.body().itemRect(row);
        return wb::Vec2{r.x + 40, r.y + r.h * frac};
    };
    auto drag = [&](std::size_t from, std::size_t to, float frac) {
        table.body().setSelection(range(table.body().keyOfIndex(from).value(), table.body().keyOfIndex(from).value()));
        f.ptr(A::Down, at(from, 0.5f));
        f.ptr(A::Move, at(from, 0.5f) + wb::Vec2{0, 6});
        REQUIRE(f.ctx.dragActive());
        f.ptr(A::Move, at(to, frac));
        const std::optional<DropPosition> shown = table.body().dropIndicator();
        f.ptr(A::Up, at(to, frac));
        return shown;
    };
    // Unsorted: a reorder is offered.
    CHECK(drag(0, 2, 0.1f).has_value());
    REQUIRE(drops.size() == 1);
    table.setSort(0, wb::SortOrder::Ascending);
    f.ctx.update(0);
    // Sorted: the line between rows is refused, nothing is dropped.
    CHECK_FALSE(drag(0, 2, 0.1f).has_value());
    CHECK(drops.size() == 1);
    // OnItem positions still reach the default filter.
    table.setDropOnItems(true);
    const auto on = drag(0, 2, 0.5f);
    CHECK(same(on, Kind::OnItem, wb::kRootItem, 2, table.body().keyOfIndex(2).value()));
    CHECK(drops.size() == 2);
    // A host filter decides for itself.
    table.setDropOnItems(false).setDropFilter([](const wb::DragEvent&, const DropPosition&) { return DropAction::Move; });
    CHECK(drag(0, 2, 0.1f).has_value());
    CHECK(drops.size() == 3);
}

TEST_CASE("a touch long press on a drag-enabled view's row drags the row, not a drag-source ancestor") {
    Base f;
    auto& panel = f.win.root().add<wb::Panel>();
    auto& list = panel.add<wb::ListView>();
    list.setModel(rows(30)).setRowHeight(20).setSelectionMode(SelectionMode::Multi).setDragEnabled(true);
    int panelDrags = 0;
    panel.setDragSource([&](wb::DragData& d, wb::DragOptions&) {
        ++panelDrags;
        d.setText(std::string(wb::kTextFormat), "panel");
        return true;
    });
    f.ctx.update(0);
    list.setSelection(range(3, 3));
    const wb::Rect r = list.itemRect(3);
    const wb::Vec2 p{r.x + 50, r.y + r.h * 0.5f};
    Keys started;
    list.onDragStarting([&](const std::vector<ItemKey>& keys, wb::DragData&, wb::DragOptions&) { started = keys; });
    f.ptr(A::Down, p, PointerType::Touch, 1);
    f.ctx.update(0.6);
    f.ptr(A::Move, p + wb::Vec2{0, 20}, PointerType::Touch, 1);
    REQUIRE(f.ctx.dragActive());
    CHECK(panelDrags == 0);
    CHECK(started == Keys{3});
    f.ptr(A::Up, p + wb::Vec2{0, 20}, PointerType::Touch, 1);
    // A quick swipe still pans the list.
    f.ptr(A::Down, p, PointerType::Touch, 2);
    f.ptr(A::Move, p + wb::Vec2{0, -30}, PointerType::Touch, 2);
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(panelDrags == 0);
    CHECK(list.scrollOffset().y == doctest::Approx(30));
    f.ptr(A::Up, p + wb::Vec2{0, -30}, PointerType::Touch, 2);
}

TEST_CASE("a drag-enabled list inside an outer scroll area: a quick swipe pans the outer area, a long press drags the row") {
    Base f({400, 300});
    auto& outer = f.win.root().add<wb::ScrollArea>();  // vertical
    auto& list = outer.add<wb::ListView>();
    list.layout().preferred.h = 200;  // the list shows all its rows: it cannot scroll itself
    list.setModel(rows(10)).setRowHeight(20).setSelectionMode(SelectionMode::Multi).setDragEnabled(true);
    auto& filler = outer.add<wb::Panel>();
    filler.layout().preferred.h = 600;
    f.ctx.update(0);
    list.setSelection(range(3, 3));
    REQUIRE(list.scrollOffset().y == 0);
    const wb::Rect r = list.itemRect(3);
    const wb::Vec2 p{r.x + 50, r.y + r.h * 0.5f};
    // A quick swipe up pans the outer area.
    f.ptr(A::Down, p, PointerType::Touch, 1);
    f.ptr(A::Move, p + wb::Vec2{0, -30}, PointerType::Touch, 1);
    f.ptr(A::Move, p + wb::Vec2{0, -60}, PointerType::Touch, 1);
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(outer.scrollOffset().y > 20);
    f.ptr(A::Up, p + wb::Vec2{0, -60}, PointerType::Touch, 1);
    f.ctx.update(5);  // any fling ends
    outer.setScrollOffset({0, 0});
    f.ctx.update(0);
    // A long press then a move drags the row.
    Keys started;
    list.onDragStarting([&](const std::vector<ItemKey>& keys, wb::DragData&, wb::DragOptions&) { started = keys; });
    const wb::Rect r2 = list.itemRect(3);
    const wb::Vec2 q{r2.x + 50, r2.y + r2.h * 0.5f};
    f.ptr(A::Down, q, PointerType::Touch, 2);
    f.ctx.update(0.6);
    f.ptr(A::Move, q + wb::Vec2{0, 20}, PointerType::Touch, 2);
    REQUIRE(f.ctx.dragActive());
    CHECK(started == Keys{3});
    CHECK(outer.scrollOffset().y == 0);
    f.ptr(A::Up, q + wb::Vec2{0, 20}, PointerType::Touch, 2);
}

// ---- A drag at rest while the rows change ----

namespace {

// Text rows whose height is in their data (a delegate's content, or the app's function).
struct TallModel : wb::ListModel {
    std::vector<float> rows;
    std::size_t rowCount() const override { return rows.size(); }
    std::string text(std::size_t row, std::size_t) const override { return std::to_string(row); }
    void insert(std::size_t at, std::size_t n, float h) {
        rows.insert(rows.begin() + static_cast<std::ptrdiff_t>(at), n, h);
        rowsInserted.emit(at, n);
    }
    void remove(std::size_t at, std::size_t n) {
        const auto a = rows.begin() + static_cast<std::ptrdiff_t>(at);
        rows.erase(a, a + static_cast<std::ptrdiff_t>(n));
        rowsRemoved.emit(at, n);
    }
    void grow(std::size_t at, float h) {
        rows[at] = h;
        rowsChanged.emit(at, 1);
    }
};

struct Tall : wb::Widget {
    float h = 20;
    wb::Size measure(wb::Size) override { return {10, h}; }
};

enum class Mode : std::uint8_t { Uniform, Heights, Measured, Grid };
constexpr std::array kModes{Mode::Uniform, Mode::Heights, Mode::Measured, Mode::Grid};

// A 400 x 300 window filled by a list (or a grid) whose rows drag onto itself.
struct RestFixture : Base {
    std::shared_ptr<TallModel> model = std::make_shared<TallModel>();
    wb::ItemView* view = nullptr;
    std::vector<std::size_t> drops;

    RestFixture(Mode mode, std::size_t n) {
        for (std::size_t i = 0; i < n; ++i) model->rows.push_back(15.f + static_cast<float>(i * 13 % 50));
        if (mode == Mode::Grid) {
            view = &win.root().add<wb::GridView>().setCellSize({60, 40}).setModel(model);
        } else {
            auto& list = win.root().add<wb::ListView>();
            list.setModel(model);
            if (mode == Mode::Heights)
                list.setRowHeights([m = model](ItemKey k) { return m->rows.at(static_cast<std::size_t>(k)); });
            if (mode == Mode::Measured) {
                list.setRowSizing(wb::RowSizing::Measured);
                list.setDelegate({[](wb::ViewItem& i) -> wb::Widget& { return i.add<Tall>(); },
                                  [m = model](wb::ViewItem& i, wb::Widget& w) {
                                      static_cast<Tall&>(w).h = m->rows.at(i.index());
                                      w.invalidateLayout();
                                  }});
            }
            view = &list;
        }
        view->setRowHeight(24).setDragEnabled(true).setDropEnabled(true);
        view->onDropped([this](const wb::DragEvent&, const DropPosition& p, DropAction) { drops.push_back(p.index); });
        ctx.update(0);
        ctx.update(0);
    }
    // Presses the middle of a row that shows and drags it to p.
    void drag(wb::Vec2 p) {
        wb::Vec2 from{30, 100};
        while (!view->indexAt(from)) from.y += 3;  // not in a grid's spacing
        ptr(A::Down, from);
        ptr(A::Move, from + wb::Vec2{0, 8});
        REQUIRE(ctx.dragActive());
        ptr(A::Move, p);
    }
    // The line is where the row under p says, and a release there drops at the line.
    void checkDrop(wb::Vec2 p) {
        const std::optional<DropPosition> shown = view->dropIndicator();
        drops.clear();
        ptr(A::Up, p);
        REQUIRE(shown);
        REQUIRE(drops.size() == 1);
        CHECK(drops[0] == shown->index);
    }
    // The place in a list for a pointer at p.
    std::size_t placeAt(wb::Vec2 p) const {
        const std::optional<std::size_t> i = view->indexAt(p);
        if (!i) return view->count();
        const wb::Rect r = view->itemRect(*i);
        return p.y < r.y + r.h * 0.5f ? *i : *i + 1;
    }
};

}  // namespace

TEST_CASE("the drop line follows the rows under a drag at rest") {
    for (const Mode mode : kModes) {
        CAPTURE(static_cast<int>(mode));
        RestFixture f(mode, 200);
        f.view->setScrollOffset({0, 900});
        f.ctx.update(0);
        const wb::Vec2 p{40, 150};
        f.drag(p);
        REQUIRE(f.view->dropIndicator());
        const std::size_t before = f.view->dropIndicator()->index;
        SUBCASE("rows inserted above") { f.model->insert(1, 7, 33); }
        SUBCASE("rows removed above") { f.model->remove(1, 7); }
        SUBCASE("rows inserted where the line is") { f.model->insert(before, 3, 41); }
        SUBCASE("rows removed around the line") { f.model->remove(before - 2, 5); }
        SUBCASE("rows that show grow") {
            for (std::size_t i = before - 3; i < before + 1; ++i) f.model->grow(i, 90);
        }
        SUBCASE("few rows left") { f.model->remove(3, 190); }
        SUBCASE("the wheel scrolls") {
            f.ctx.queueEvent(f.win.id(), wb::ScrollEvent{p, {0, 2}});
        }
        SUBCASE("the row height changes") { f.view->setRowHeight(37); }
        f.ctx.update(0);
        REQUIRE(f.view->dropIndicator());
        if (mode != Mode::Grid) CHECK(f.view->dropIndicator()->index == f.placeAt(p));
        f.checkDrop(p);
    }
}

TEST_CASE("the drop line follows the rows a drag scrolls in") {
    for (const Mode mode : {Mode::Uniform, Mode::Heights, Mode::Measured}) {
        CAPTURE(static_cast<int>(mode));
        RestFixture f(mode, 400);
        f.view->scrollToIndex(300, wb::RevealAlign::Start);
        f.ctx.update(0);
        f.ctx.update(0);
        const wb::Vec2 p{40, 12};  // at the top: scrolls up, into rows not measured yet
        const std::size_t from = f.placeAt(p);
        f.drag(p);
        for (int i = 0; i < 80; ++i) {
            f.ctx.update(0.016);
            REQUIRE(f.view->dropIndicator());
            CHECK(f.view->dropIndicator()->index == f.placeAt(p));
        }
        CHECK(f.placeAt(p) + 5 < from);
        CHECK(f.placeAt(p) > 0);
        f.checkDrop(p);
    }
}

TEST_CASE("the drop line goes when a change makes its place refused") {
    TreeFixture f;
    f.tree.setSelection(range(f.a, f.a));
    f.ctx.update(0);
    const wb::Rect a = f.tree.itemRect(0), c = f.tree.itemRect(4);
    f.ptr(A::Down, {a.x + 60, a.y + 10});
    f.ptr(A::Move, {a.x + 60, a.y + 18});
    REQUIRE(f.ctx.dragActive());
    const wb::Vec2 p{c.x + 60, c.y + 2};
    f.ptr(A::Move, p);
    REQUIRE(f.tree.dropIndicator());
    // Two more children of the dragged item: the pointer is over them now.
    const ItemKey more = f.store->add(f.a, "a3");
    f.store->add(f.a, "a4");
    f.ctx.update(0);
    CHECK_FALSE(f.tree.dropIndicator());
    int drops = 0;
    f.tree.onDropped([&](const wb::DragEvent&, const DropPosition&, DropAction) { ++drops; });
    SUBCASE("a release there drops nothing") {
        f.ptr(A::Up, p);
        CHECK(drops == 0);
    }
    SUBCASE("it is back once the place is a good one again") {
        f.store->remove(more);
        f.store->remove(f.a2);
        f.ctx.update(0);
        REQUIRE(f.tree.dropIndicator());
        const DropPosition shown = *f.tree.dropIndicator();
        std::optional<DropPosition> got;
        f.tree.onDropped([&](const wb::DragEvent&, const DropPosition& at, DropAction) { got = at; });
        f.ptr(A::Up, p);
        REQUIRE(got);
        CHECK(same(got, shown.kind, shown.parent, shown.index, shown.item));
    }
    SUBCASE("it does not come back after the drag") {
        f.key(wb::Key::Escape);
        REQUIRE_FALSE(f.ctx.dragActive());
        f.store->remove(more);
        f.store->remove(f.a2);
        f.ctx.update(0);
        CHECK_FALSE(f.tree.dropIndicator());
    }
}

TEST_CASE("no drop line shows without an accepted drag, whatever the rows do") {
    RestFixture f(Mode::Heights, 200);
    const wb::Vec2 p{40, 150};
    bool take = true;
    f.view->setDropFilter([&](const wb::DragEvent&, const DropPosition&) { return take ? DropAction::Move : DropAction::Ignore; });
    f.drag(p);
    REQUIRE(f.view->dropIndicator());
    SUBCASE("refused by the filter") {
        take = false;
        f.ptr(A::Move, p + wb::Vec2{1, 0});
    }
    SUBCASE("cancelled") { f.key(wb::Key::Escape); }
    SUBCASE("drops turned off") { f.view->setDropEnabled(false); }
    SUBCASE("the pointer left") { f.ptr(A::Move, {40, 700}); }
    SUBCASE("dropped") { f.ptr(A::Up, p); }
    CHECK_FALSE(f.view->dropIndicator());
    f.model->insert(0, 5, 60);
    f.ctx.update(0);
    f.view->setScrollOffset({0, 90});
    f.ctx.update(0);
    CHECK_FALSE(f.view->dropIndicator());
}

TEST_CASE("setDropOnItems moves the line of a drag at rest") {
    RestFixture f(Mode::Uniform, 50);
    f.drag({40, 24 * 5 + 11});
    REQUIRE(f.view->dropIndicator());
    CHECK(f.view->dropIndicator()->kind == Kind::Between);
    f.view->setDropOnItems(true);
    f.ctx.update(0);
    REQUIRE(f.view->dropIndicator());
    CHECK(f.view->dropIndicator()->kind == Kind::OnItem);
}

TEST_CASE("random changes under a drag at rest never part the line from the drop") {
    const char* const env = std::getenv("WB_ORDER_SEEDS");
    const int seeds = env ? std::max(1, std::atoi(env)) : 1;
    for (int seed = 0; seed < seeds; ++seed) {
        CAPTURE(seed);
        std::uint32_t state = 20270202u + static_cast<std::uint32_t>(seed);
        const auto rnd = [&](std::size_t n) {
            state = state * 1664525u + 1013904223u;
            return static_cast<std::size_t>(state >> 8) % n;
        };
        for (const Mode mode : kModes) {
            CAPTURE(static_cast<int>(mode));
            for (int round = 0; round < 6; ++round) {
                CAPTURE(round);
                RestFixture f(mode, 60 + rnd(200));
                f.view->setScrollOffset({0, static_cast<float>(rnd(3000))});
                f.ctx.update(0);
                const wb::Vec2 p{static_cast<float>(20 + rnd(200)), static_cast<float>(2 + rnd(296))};
                f.drag(p);
                for (int i = 0; i < 12; ++i) {
                    const std::size_t n = f.model->rows.size(), what = rnd(6);
                    const float h = 10.f + static_cast<float>(rnd(90));
                    if (what == 0) f.model->insert(rnd(n + 1), 1 + rnd(6), h);
                    if (what == 1 && n > 40) f.model->remove(rnd(n - 6), 1 + rnd(6));
                    if (what == 2) f.model->grow(rnd(n), h);
                    if (what == 3)
                        f.ctx.queueEvent(f.win.id(), wb::ScrollEvent{p, {0, static_cast<float>(rnd(5)) - 2}});
                    f.ctx.update(static_cast<double>(rnd(3)) * 0.016);
                    REQUIRE(f.view->dropIndicator());
                    if (mode != Mode::Grid) CHECK(f.view->dropIndicator()->index == f.placeAt(p));
                }
                f.checkDrop(p);
            }
        }
    }
}

// ---- Disabled rows ----

TEST_CASE("a disabled row is not dragged, alone or with the selection") {
    ListFixture f;
    Keys started;
    f.list.onDragStarting([&](const std::vector<ItemKey>& keys, wb::DragData&, wb::DragOptions&) { started = keys; });
    f.model->setEnabled(3, false);
    f.ctx.update(0);
    f.startOn(3);
    CHECK_FALSE(f.ctx.dragActive());
    f.ptr(A::Up, f.at(3));
    f.list.setSelection(range(2, 4));  // app code may select it
    f.startOn(3);
    CHECK_FALSE(f.ctx.dragActive());
    f.ptr(A::Up, f.at(3));
    f.startOn(4);
    REQUIRE(f.ctx.dragActive());
    CHECK(started == Keys{2, 4});
    f.key(wb::Key::Escape);
}

TEST_CASE("a row disabled between the press and the drag is not dragged") {
    ListFixture f;
    f.ptr(A::Down, f.at(3));
    f.model->setEnabled(3, false);
    f.ptr(A::Move, f.at(3) + wb::Vec2{0, 8});
    CHECK_FALSE(f.ctx.dragActive());
    f.ptr(A::Up, f.at(3));
}

TEST_CASE("a drag ends when a row it carries is disabled, and not for another row") {
    ListFixture f;
    f.list.setSelection(range(2, 4));
    f.startOn(3);
    REQUIRE(f.ctx.dragActive());
    f.model->setEnabled(7, false);
    f.ctx.update(0);
    CHECK(f.ctx.dragActive());
    f.model->setEnabled(2, false);
    f.ctx.update(0);
    CHECK_FALSE(f.ctx.dragActive());
    f.ptr(A::Up, f.at(3));
}

TEST_CASE("nothing is dropped onto a disabled row, but between rows") {
    ListFixture f;
    f.list.setDropOnItems(true);
    int dropped = 0;
    f.list.onDropped([&](const wb::DragEvent&, const DropPosition&, DropAction) { ++dropped; });
    f.model->setEnabled(6, false);
    f.ctx.update(0);
    f.startOn(1);
    REQUIRE(f.ctx.dragActive());
    f.ptr(A::Move, f.at(5));
    CHECK(same(f.list.dropIndicator(), Kind::OnItem, wb::kRootItem, 5, 5));
    f.ptr(A::Move, f.at(6));
    CHECK_FALSE(f.list.dropIndicator());
    f.ptr(A::Move, f.at(6, 0.1f));
    CHECK(same(f.list.dropIndicator(), Kind::Between, wb::kRootItem, 6));
    f.ptr(A::Move, f.at(6));
    f.ptr(A::Up, f.at(6));
    CHECK(dropped == 0);
    // Disabled while the pointer rests on it.
    f.startOn(1);
    f.ptr(A::Move, f.at(5));
    f.model->setEnabled(5, false);
    f.ptr(A::Up, f.at(5));
    CHECK(dropped == 0);
}

TEST_CASE("a tree refuses a drop onto a disabled item and drags none") {
    TreeFixture f;
    f.store->setEnabled(f.b, false);
    f.ctx.update(0);
    f.startOn(3);
    CHECK_FALSE(f.ctx.dragActive());
    f.ptr(A::Up, f.at(3));
    f.startOn(4);
    REQUIRE(f.ctx.dragActive());
    f.ptr(A::Move, f.at(3, 0.5f));
    CHECK_FALSE(f.tree.dropIndicator());
    f.ptr(A::Move, f.at(3, 0.1f));
    CHECK(same(f.tree.dropIndicator(), Kind::Between, wb::kRootItem, 1));
    f.key(wb::Key::Escape);
}
