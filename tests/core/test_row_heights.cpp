// Rows of different heights: the index of heights, and the views the app gives each row's height
// (setRowHeights).
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "row_heights.hpp"
#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/grid_view.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/table_view.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/tree_view.hpp"

namespace {

using wb::ItemKey;
using wb::Key;

struct Random {
    std::uint32_t state;
    std::size_t operator()(std::size_t n) {
        state = state * 1664525u + 1013904223u;
        return n == 0 ? std::size_t{0} : static_cast<std::size_t>(state >> 8) % n;
    }
};

bool near(double a, double b) { return std::abs(a - b) < 0.01; }

// Rows with an id and a height the app knows. A row's text is its id.
struct HeightModel : wb::ListModel {
    struct Row {
        int id;
        float height;
    };
    std::vector<Row> rows;
    int next = 0;

    std::size_t rowCount() const override { return rows.size(); }
    std::string text(std::size_t row, std::size_t) const override { return "row " + std::to_string(rows.at(row).id); }
    bool canEdit(std::size_t, std::size_t) const override { return true; }
    std::optional<std::string> commitEdit(std::size_t, std::size_t, std::string) override { return std::nullopt; }

    void insert(std::size_t first, const std::vector<float>& heights) {
        for (std::size_t i = 0; i < heights.size(); ++i)
            rows.insert(rows.begin() + static_cast<std::ptrdiff_t>(first + i), Row{next++, heights[i]});
        rowsInserted.emit(first, heights.size());
    }
    void remove(std::size_t first, std::size_t n) {
        const auto a = rows.begin() + static_cast<std::ptrdiff_t>(first);
        rows.erase(a, a + static_cast<std::ptrdiff_t>(n));
        rowsRemoved.emit(first, n);
    }
    void move(std::size_t first, std::size_t n, std::size_t to) {
        const auto a = rows.begin() + static_cast<std::ptrdiff_t>(first);
        const std::vector<Row> block(a, a + static_cast<std::ptrdiff_t>(n));
        rows.erase(a, a + static_cast<std::ptrdiff_t>(n));
        rows.insert(rows.begin() + static_cast<std::ptrdiff_t>(to), block.begin(), block.end());
        rowsMoved.emit(first, n, to);
    }
    void setHeight(std::size_t row, float h) {
        rows.at(row).height = h;
        rowsChanged.emit(row, 1);
    }
};

struct OpenList : wb::ListView {
    using wb::ItemView::dropPlaceAt;
};

// A 300 x 200 window filled by a list of rows 20, 50 and 30 high, in turn.
struct Fixture {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    OpenList& list = win.root().add<OpenList>();
    std::shared_ptr<HeightModel> model = std::make_shared<HeightModel>();
    int asked = 0;
    int outOfRange = 0;

    explicit Fixture(std::size_t n = 30, std::vector<float> cycle = {20, 50, 30}) {
        std::vector<float> heights;
        for (std::size_t i = 0; i < n; ++i) heights.push_back(cycle[i % cycle.size()]);
        model->insert(0, heights);
        list.setRowHeight(24);
        list.setModel(model);
        ctx.setAppleModifiers(false);
    }
    std::function<float(ItemKey)> function() {
        return [this](ItemKey k) {
            ++asked;
            if (k >= model->rows.size()) {
                ++outOfRange;
                return 24.f;
            }
            return model->rows[static_cast<std::size_t>(k)].height;
        };
    }
    void start() {
        list.setRowHeights(function());
        ctx.update(0);
    }
    void key(Key k) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, {}});
        ctx.update(0);
    }
    // Checks every row's height and place against the model.
    void check() {
        double y = 0;
        const wb::Rect first = list.itemRect(0);
        REQUIRE(list.count() == model->rows.size());
        for (std::size_t i = 0; i < model->rows.size(); ++i) {
            CAPTURE(i);
            const wb::Rect r = list.itemRect(i);
            CHECK(near(r.h, model->rows[i].height));
            CHECK(near(r.y - first.y, y));
            if (const wb::ViewItem* it = list.itemAt(i); it && it->visible() && r.intersect(list.bounds()).h > 0) {
                CHECK(it->text() == model->text(i, 0));
                CHECK(it->bounds() == r);
            }
            y += static_cast<double>(model->rows[i].height);
        }
        CHECK(near(list.contentSize().h, std::max(y, static_cast<double>(list.bounds().h))));
        CHECK(outOfRange == 0);
    }
    float topOf(int id) const {
        for (std::size_t i = 0; i < model->rows.size(); ++i)
            if (model->rows[i].id == id) return list.itemRect(i).y;
        return std::numeric_limits<float>::quiet_NaN();
    }
};

template <class View>
concept TakesRowHeights = requires(View& v) {
    v.setRowHeights([](ItemKey) { return 1.f; });
    v.refreshRowHeights();
};
static_assert(TakesRowHeights<wb::ListView>);
static_assert(TakesRowHeights<wb::TreeView>);
static_assert(TakesRowHeights<wb::TableView>);
static_assert(TakesRowHeights<wb::TableBody>);
static_assert(!TakesRowHeights<wb::GridView>);

}  // namespace

TEST_CASE("row heights index matches a plain sum") {
    Random rnd{20261226u};
    wb::detail::RowHeights index;
    std::vector<float> ref;
    const auto height = [&] { return 0.25f * static_cast<float>(1 + rnd(400)); };
    const auto at = [&](std::size_t i) { return ref.begin() + static_cast<std::ptrdiff_t>(i); };
    for (int op = 0; op < 5000; ++op) {
        CAPTURE(op);
        const std::size_t n = ref.size();
        const std::size_t kind = rnd(20);
        if (kind == 0 && rnd(8) == 0) {
            const std::size_t count = rnd(200);
            const float h = height();
            index.reset(count, h);
            ref.assign(count, h);
        } else if (kind < 5) {
            const std::size_t first = rnd(n + 1), count = rnd(6);
            const float h = height();
            index.insert(first, count, h);
            ref.insert(at(first), count, h);
        } else if (kind < 8 && n > 0) {
            const std::size_t first = rnd(n), count = rnd(std::min<std::size_t>(n - first, 5) + 1);
            index.remove(first, count);
            ref.erase(at(first), at(first + count));
        } else if (kind < 11 && n > 0) {
            const std::size_t first = rnd(n), count = rnd(n - first + 1), to = rnd(n - count + 1);
            index.move(first, count, to);
            const std::vector<float> block(at(first), at(first + count));
            ref.erase(at(first), at(first + count));
            ref.insert(at(to), block.begin(), block.end());
        } else if (n > 0) {
            const std::size_t i = rnd(n);
            const float h = height();
            index.set(i, h);
            ref[i] = h;
        }
        REQUIRE(index.size() == ref.size());
        double total = 0;
        for (float h : ref) total += static_cast<double>(h);
        CHECK(index.total() == total);
        const std::size_t probe = rnd(ref.size() + 1);
        double sum = 0;
        for (std::size_t i = 0; i < probe; ++i) sum += static_cast<double>(ref[i]);
        CHECK(index.offset(probe) == sum);
        if (probe < ref.size()) {
            CHECK(index.height(probe) == ref[probe]);
            CHECK(index.indexAt(sum) == probe);
            CHECK(index.indexAt(sum + static_cast<double>(ref[probe]) - 0.125) == probe);
            CHECK(index.indexAt(sum + static_cast<double>(ref[probe])) == probe + 1);
        }
        CHECK(index.indexAt(-1) == 0);
        CHECK(index.indexAt(total) == ref.size());
        CHECK(index.indexAt(total + 5) == ref.size());
    }
}

TEST_CASE("rows take the app's heights") {
    Fixture f(9);
    CHECK(f.asked == 0);
    f.start();
    f.check();
    CHECK(f.asked == 9);
    CHECK(f.list.contentSize().h == 300);
    CHECK(f.list.rowHeight() == 24);  // the uniform height is what it was
    // Rows start at 0, 20, 70, 100, 120, 170, 200, ...
    const std::vector<float> starts{0, 20, 70, 100, 120, 170};
    for (std::size_t i = 0; i < starts.size(); ++i) {
        CAPTURE(i);
        CHECK(f.list.indexAt({10, starts[i]}) == i);
        if (i > 0) CHECK(f.list.indexAt({10, starts[i] - 0.25f}) == i - 1);
    }
    // Drops between rows: the halves of row 1 (20 to 70), and its middle once drops land on rows.
    f.list.setDropOnItems(false);
    auto place = f.list.dropPlaceAt({10, 44});
    REQUIRE(place);
    CHECK(place->position.kind == wb::DropPosition::Kind::Between);
    CHECK(place->position.index == 1);
    CHECK(place->box == wb::Rect{0, 20, 300, 0});
    place = f.list.dropPlaceAt({10, 46});
    REQUIRE(place);
    CHECK(place->position.index == 2);
    CHECK(place->box == wb::Rect{0, 70, 300, 0});
    f.list.setDropOnItems(true);
    place = f.list.dropPlaceAt({10, 45});
    REQUIRE(place);
    CHECK(place->position.kind == wb::DropPosition::Kind::OnItem);
    CHECK(place->position.item == 1);
    CHECK(place->box == wb::Rect{0, 20, 300, 50});
    // Uniform again.
    f.list.setRowHeights({});
    f.ctx.update(0);
    CHECK(f.asked == 9);
    CHECK(f.list.itemRect(2) == wb::Rect{0, 48, 300, 24});
    CHECK(f.list.contentSize().h == 216);
}

TEST_CASE("past the last row of different heights a drop goes to the end") {
    Fixture f(2);
    f.start();
    f.list.setDropOnItems(false);
    const auto place = f.list.dropPlaceAt({10, 150});
    REQUIRE(place);
    CHECK(place->position.index == 2);
    CHECK(place->box.y == 70);
    CHECK_FALSE(f.list.indexAt({10, 70}));
}

TEST_CASE("bad row heights count as rowHeight") {
    constexpr float inf = std::numeric_limits<float>::infinity();
    Fixture f(10, {0, -1, std::numeric_limits<float>::quiet_NaN(), inf, -inf, std::numeric_limits<float>::max(), 1e7f, 40});
    f.start();
    for (std::size_t i = 0; i < 10; ++i) {
        CAPTURE(i);
        CHECK(f.list.itemRect(i).h == (i == 7 ? 40.f : 24.f));
    }
    CHECK(f.list.itemRect(9).y == 7 * 24 + 40 + 24);  // the rows after them are in reach
    CHECK(f.list.contentSize().h == 9 * 24 + 40);
    // They follow a later row height, without being asked again.
    const int asked = f.asked;
    f.list.setRowHeight(30);
    f.ctx.update(0);
    CHECK(f.list.contentSize().h == 9 * 30 + 40);
    CHECK(f.asked == asked);
}

TEST_CASE("the height function is asked once per row, and again only for what changed") {
    Fixture f(30);
    f.start();
    CHECK(f.asked == 30);
    const auto after = [&](int expected) {
        f.asked = 0;
        f.ctx.update(0);
        f.ctx.update(0);
        CHECK(f.asked == expected);
        f.check();
    };
    after(0);
    f.list.setScrollOffset({0, 400});
    after(0);
    f.model->insert(3, {11, 12});
    after(2);
    f.model->remove(5, 4);
    after(0);
    f.model->move(2, 5, 20);
    after(0);
    f.model->setHeight(25, 77);  // off screen
    after(1);
    f.list.refreshRowHeights();
    after(static_cast<int>(f.model->rows.size()));
    f.model->rows.resize(12);
    f.model->reset.emit();
    after(12);
    f.list.setRowHeights(f.function());
    after(12);
    f.list.setRowHeights({});
    f.list.refreshRowHeights();
    f.asked = 0;
    f.ctx.update(0);
    CHECK(f.asked == 0);
}

TEST_CASE("scrollToIndex and Page keys with row heights") {
    Fixture f(30);  // 0: 20, 1: 50, 2: 30, and so on, 100 for each three
    // Asked for before the heights are known.
    f.list.scrollToIndex(20, wb::RevealAlign::Start);
    f.start();
    CHECK(near(f.list.itemRect(20).y, 0));
    CHECK(near(f.list.scrollOffset().y, 670));
    f.list.scrollToIndex(10);
    f.ctx.update(0);
    CHECK(near(f.list.scrollOffset().y, 320));
    f.list.scrollToIndex(25);
    f.ctx.update(0);
    CHECK(near(f.list.itemRect(25).y + f.list.itemRect(25).h, 200));

    f.list.focus();
    f.key(Key::Home);
    CHECK(f.list.currentIndex() == 0);
    // Rows 0 to 5 fill the view exactly.
    f.key(Key::PageDown);
    CHECK(f.list.currentIndex() == 5);
    f.key(Key::PageDown);  // rows 5 (30) to 10 end at 200 past it: 30 + 100 + 20 + 50
    CHECK(f.list.currentIndex() == 10);
    f.key(Key::PageUp);
    CHECK(f.list.currentIndex() == 5);
    f.key(Key::PageUp);
    CHECK(f.list.currentIndex() == 0);
    f.key(Key::End);
    CHECK(f.list.currentIndex() == 29);
    f.key(Key::PageDown);
    CHECK(f.list.currentIndex() == 29);
    CHECK(near(f.list.itemRect(29).y + f.list.itemRect(29).h, 200));
}

TEST_CASE("Page keys go one row on past a row higher than the view") {
    Fixture f(6, {500, 300});
    f.start();
    f.list.focus();
    f.key(Key::Home);
    f.key(Key::PageDown);
    CHECK(f.list.currentIndex() == 1);
    f.key(Key::PageDown);
    CHECK(f.list.currentIndex() == 2);
    f.key(Key::PageUp);
    CHECK(f.list.currentIndex() == 1);
}

TEST_CASE("an offset set before the heights are known is applied to the real content") {
    Fixture f(30);
    f.list.setScrollOffset({0, 790});  // past the end of 30 rows of 24
    f.start();
    CHECK(near(f.list.scrollOffset().y, 790));
    f.check();
}

TEST_CASE("a height change above keeps the first visible row in place") {
    Fixture f(60);
    f.start();
    f.list.setScrollOffset({0, 730});  // row 22 (720 to 770) first
    f.ctx.update(0);
    REQUIRE(f.list.itemRect(22).y == -10);
    int scrolls = 0;
    f.list.scrolled.connect([&](wb::Vec2) { ++scrolls; });
    const auto keeps = [&](float offset) {
        f.ctx.update(0);
        CHECK_FALSE(f.list.scrollAnimating());
        CHECK(near(f.list.scrollOffset().y, offset));
        CHECK(near(f.topOf(22), -10));
        f.check();
    };
    f.list.setSmoothScrolling(true);
    f.model->setHeight(3, 60);  // was 20
    keeps(770);
    CHECK(scrolls == 1);
    f.model->setHeight(4, 10);  // was 50
    keeps(730);
    f.model->setHeight(40, 90);  // below
    keeps(730);
    f.model->insert(0, {33, 44});
    keeps(807);
    f.model->remove(1, 3);  // 44, 20 and 50
    keeps(693);
    f.model->move(0, 2, 40);  // 33 and 30, to below
    keeps(630);
    f.model->move(45, 1, 2);  // back above
    f.ctx.update(0);
    CHECK(near(f.topOf(22), -10));
    // Several at once, with a wheel turn before the layout: both count.
    f.model->insert(0, {25});
    f.ctx.queueEvent(f.win.id(), wb::ScrollEvent{{10, 10}, {0, -1}});
    const float before = f.list.scrollOffset().y;
    f.ctx.update(0);
    const float wheel = f.list.scrollOffset().y - before - 25;
    CHECK(wheel > 0);
    CHECK(near(f.topOf(22), -10 - wheel));
    f.check();
}

TEST_CASE("the first visible row changing its own height keeps its top, and never leaves the view behind it") {
    Fixture f(60);
    f.start();
    f.list.setScrollOffset({0, 730});
    f.ctx.update(0);
    f.model->setHeight(22, 80);
    f.ctx.update(0);
    CHECK(near(f.topOf(22), -10));
    f.model->setHeight(22, 6);  // less than is scrolled past: row 23 starts the view
    f.ctx.update(0);
    CHECK(near(f.topOf(23), 0));
    f.model->remove(20, 5);  // the first visible row goes: the next one starts the view
    f.ctx.update(0);
    CHECK(near(f.topOf(25), 0));
    f.check();
}

TEST_CASE("at the top the view stays at the top") {
    Fixture f(60);
    f.start();
    f.model->setHeight(0, 90);
    f.ctx.update(0);
    CHECK(f.list.scrollOffset().y == 0);
    f.model->insert(0, {10, 10});
    f.ctx.update(0);
    CHECK(f.list.scrollOffset().y == 0);
    CHECK(f.list.itemRect(0).y == 0);
    f.list.refreshRowHeights();
    f.ctx.update(0);
    CHECK(f.list.scrollOffset().y == 0);
    f.check();
}

TEST_CASE("a touch pan goes on from the kept row when heights above change") {
    Fixture f(60);
    f.start();
    f.list.setScrollOffset({0, 730});
    f.ctx.update(0);
    const auto touch = [&](wb::PointerAction a, float y) {
        wb::PointerEvent p;
        p.action = a;
        p.pos = {50, y};
        p.type = wb::PointerType::Touch;
        p.pointerId = 1;
        f.ctx.queueEvent(f.win.id(), p);
        f.ctx.update(0);
    };
    touch(wb::PointerAction::Down, 150);
    touch(wb::PointerAction::Move, 120);
    REQUIRE(near(f.topOf(22), -40));
    f.model->setHeight(3, 120);
    f.ctx.update(0);
    CHECK(near(f.topOf(22), -40));
    touch(wb::PointerAction::Move, 125);
    CHECK(near(f.topOf(22), -35));
    touch(wb::PointerAction::Up, 125);
}

TEST_CASE("a thumb drag goes on from the kept row when heights above change") {
    Fixture f(60);
    f.start();
    const auto pointer = [&](wb::PointerAction a, float y) {
        wb::PointerEvent p;
        p.action = a;
        p.pos = {296, y};
        p.button = 0;
        f.ctx.queueEvent(f.win.id(), p);
        f.ctx.update(0);
    };
    pointer(wb::PointerAction::Down, 8);
    pointer(wb::PointerAction::Move, 70);
    const float before = f.list.scrollOffset().y;
    REQUIRE(before > 200);
    f.model->setHeight(0, 60);  // was 20
    f.ctx.update(0);
    CHECK(near(f.list.scrollOffset().y, before + 40));
    pointer(wb::PointerAction::Move, 71);
    CHECK(f.list.scrollOffset().y > before + 40);  // not back to where the thumb says it was
    pointer(wb::PointerAction::Up, 71);
}

TEST_CASE("a scroll animation heads for the same rows when heights above change") {
    Fixture f(200);
    f.start();
    f.list.setScrollOffset({0, 730});
    f.ctx.update(0);
    f.list.setSmoothScrolling(true);
    f.list.scrollToIndex(60, wb::RevealAlign::Start);
    f.ctx.update(0);
    f.ctx.update(0.05);
    REQUIRE(f.list.scrollAnimating());
    f.model->setHeight(3, 95);  // was 20
    for (int i = 0; i < 60; ++i) f.ctx.update(0.05);
    CHECK_FALSE(f.list.scrollAnimating());
    CHECK(near(f.list.itemRect(60).y, 0));
    // And one asked for with the change goes to where the row then is.
    f.model->setHeight(3, 20);
    f.list.scrollToIndex(90, wb::RevealAlign::Start);
    for (int i = 0; i < 60; ++i) f.ctx.update(0.05);
    CHECK(near(f.list.itemRect(90).y, 0));
}

TEST_CASE("setScrollOffset wins over keeping the first visible row") {
    Fixture f(60);
    f.start();
    f.list.setScrollOffset({0, 730});
    f.ctx.update(0);
    f.model->setHeight(3, 120);
    f.list.setScrollOffset({0, 300});
    f.ctx.update(0);
    CHECK(f.list.scrollOffset().y == 300);
    f.list.setScrollOffset({0, 400});
    f.model->insert(0, {50, 50});
    f.ctx.update(0);
    CHECK(f.list.scrollOffset().y == 400);
    f.model->reset.emit();
    f.ctx.update(0);
    CHECK(f.list.scrollOffset().y == 400);
    f.check();
}

TEST_CASE("turning row heights on and off keeps the first visible row") {
    Fixture f(60);
    f.ctx.update(0);
    f.list.setScrollOffset({0, 24 * 22 + 5});
    f.ctx.update(0);
    f.start();
    CHECK(near(f.topOf(22), -5));
    f.list.setRowHeights({});
    f.ctx.update(0);
    CHECK(near(f.topOf(22), -5));
}

TEST_CASE("an open editor stays on its row of another height") {
    Fixture f(30);
    f.list.setEditable(true);
    f.start();
    REQUIRE(f.list.beginEdit(4));
    f.ctx.update(0);
    const auto onRow = [&](std::size_t row) {
        const wb::Widget* field = f.win.focusedWidget();
        REQUIRE(field);
        REQUIRE(f.list.editing());
        const wb::Rect r = f.list.itemRect(row), b = field->bounds();
        CHECK(b.y >= r.y - 0.01f);
        CHECK(b.y + b.h <= r.y + r.h + 0.01f);
    };
    onRow(4);
    f.model->setHeight(1, 21);
    f.ctx.update(0);
    onRow(4);
    f.model->insert(0, {44});
    f.ctx.update(0);
    onRow(5);
    f.check();
}

TEST_CASE("tree and sorted table keep heights by item") {
    SUBCASE("tree") {
        wb::Context ctx;
        wb::Window& win = ctx.createWindow({.size{300, 400}});
        auto store = std::make_shared<wb::TreeStore>();
        const ItemKey a = store->add(wb::kRootItem, "a"), b = store->add(wb::kRootItem, "b"),
                      a1 = store->add(a, "a1"), a2 = store->add(a, "a2");
        std::map<ItemKey, int> asked;
        std::map<ItemKey, float> heights{{a, 20.f}, {b, 30.f}, {a1, 40.f}, {a2, 50.f}};
        wb::TreeView& v = win.root().add<wb::TreeView>();
        v.layout().stretch = 1;
        v.setRowHeight(24).setModel(store);
        v.setRowHeights([&](ItemKey k) {
            ++asked[k];
            return heights.contains(k) ? heights[k] : 10.f;
        });
        const auto rows = [&](const std::vector<ItemKey>& keys) {
            ctx.update(0);
            ctx.update(0);
            REQUIRE(v.count() == keys.size());
            float y = 0;
            for (std::size_t i = 0; i < keys.size(); ++i) {
                CAPTURE(i);
                CHECK(v.keyOfIndex(i) == keys[i]);
                CHECK(near(v.itemRect(i).y, y));
                CHECK(near(v.itemRect(i).h, heights[keys[i]]));
                y += heights[keys[i]];
            }
        };
        rows({a, b});
        CHECK(asked == std::map<ItemKey, int>{{a, 1}, {b, 1}});
        v.expand(a);
        rows({a, a1, a2, b});
        CHECK(asked == std::map<ItemKey, int>{{a, 1}, {b, 1}, {a1, 1}, {a2, 1}});
        v.collapse(a);
        rows({a, b});
        v.expand(a);
        rows({a, a1, a2, b});
        CHECK(store->move(a2, wb::kRootItem, 0));
        rows({a2, a, a1, b});
        CHECK(store->move(b, a, 0));
        rows({a2, a, b, a1});
        v.collapse(a);
        rows({a2, a});
        CHECK(store->move(a1, wb::kRootItem, 0));  // out of a collapsed parent
        rows({a1, a2, a});
        CHECK(asked == std::map<ItemKey, int>{{a, 1}, {b, 1}, {a1, 1}, {a2, 1}});
        // A change is asked for, also of an item that is not shown.
        heights[b] = 35;
        store->setText(b, "b!");
        heights[a] = 25;
        store->setText(a, "a!");
        rows({a1, a2, a});
        v.expand(a);
        rows({a1, a2, a, b});
        CHECK(asked == std::map<ItemKey, int>{{a, 2}, {b, 2}, {a1, 1}, {a2, 1}});
    }
    SUBCASE("sorted table") {
        wb::Context ctx;
        wb::Window& win = ctx.createWindow({.size{300, 400}});
        auto model = std::make_shared<HeightModel>();
        model->insert(0, {20, 50, 30, 40, 26});
        wb::TableView& t = win.root().add<wb::TableView>();
        t.layout().stretch = 1;
        t.body().setRowHeight(24);
        t.setColumns({{.title = "Row"}});
        t.setModel(model);
        int asked = 0;
        t.setRowHeights([&](ItemKey k) {
            ++asked;
            return model->rows.at(static_cast<std::size_t>(k)).height;
        });
        const auto rows = [&](const std::vector<int>& ids, int expected) {
            asked = 0;
            ctx.update(0);
            ctx.update(0);
            CHECK(asked == expected);
            REQUIRE(t.body().count() == ids.size());
            const float top = t.body().itemRect(0).y;
            float y = 0;
            for (std::size_t i = 0; i < ids.size(); ++i) {
                CAPTURE(i);
                const auto& row = model->rows.at(static_cast<std::size_t>(*t.body().keyOfIndex(i)));
                CHECK(row.id == ids[i]);
                CHECK(near(t.body().itemRect(i).h, row.height));
                CHECK(near(t.body().itemRect(i).y - top, y));
                y += row.height;
            }
        };
        rows({0, 1, 2, 3, 4}, 5);
        t.setSort(0, wb::SortOrder::Descending);
        rows({4, 3, 2, 1, 0}, 0);
        model->insert(1, {60, 70});  // ids 5 and 6
        rows({6, 5, 4, 3, 2, 1, 0}, 2);
        model->remove(0, 2);  // ids 0 and 5
        rows({6, 4, 3, 2, 1}, 0);
        model->move(0, 1, 3);
        rows({6, 4, 3, 2, 1}, 0);
        model->setHeight(0, 99);
        rows({6, 4, 3, 2, 1}, 1);
        t.setSort(0, wb::SortOrder::Unsorted);
        asked = 0;
        ctx.update(0);
        CHECK(asked == 0);
        CHECK(near(t.body().itemRect(0).h, 99));
        t.refreshRowHeights();
        ctx.update(0);
        CHECK(asked == 5);
    }
}

TEST_CASE("a sort keeps the scroll offset, and a change of a sorted table the first visible row") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    auto model = std::make_shared<HeightModel>();
    std::vector<float> heights;
    for (int i = 0; i < 80; ++i) heights.push_back(i % 2 == 0 ? 20.f : 45.f);
    model->next = 100;  // ids of one length: text order is id order
    model->insert(0, heights);
    wb::TableView& t = win.root().add<wb::TableView>();
    t.layout().stretch = 1;
    t.setColumns({{.title = "Row"}});
    t.setModel(model);
    t.setRowHeights([&](ItemKey k) { return model->rows.at(static_cast<std::size_t>(k)).height; });
    ctx.update(0);
    t.body().setScrollOffset({0, 500});
    ctx.update(0);
    t.setSort(0, wb::SortOrder::Descending);
    ctx.update(0);
    CHECK(near(t.body().scrollOffset().y, 500));
    const std::size_t first = *t.body().indexAt({10, t.body().bounds().y});
    const int id = model->rows[static_cast<std::size_t>(*t.body().keyOfIndex(first))].id;
    const float y = t.body().itemRect(first).y;
    const auto topOf = [&](int wanted) {
        for (std::size_t i = 0; i < t.body().count(); ++i)
            if (model->rows[static_cast<std::size_t>(*t.body().keyOfIndex(i))].id == wanted) return t.body().itemRect(i).y;
        return -1e9f;
    };
    model->insert(3, {70, 80});  // sorted first
    ctx.update(0);
    CHECK(near(topOf(id), y));
    model->setHeight(model->rows.size() - 1, 33);  // near the top
    ctx.update(0);
    CHECK(near(topOf(id), y));
}

TEST_CASE("100000 rows of different heights") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    wb::ListView& list = win.root().add<wb::ListView>();
    std::vector<std::string> texts(100000, "row");
    list.setModel(std::make_shared<wb::StringListModel>(std::move(texts)));
    int asked = 0;
    list.setRowHeights([&](ItemKey k) {
        ++asked;
        return 20.f + static_cast<float>(k % 37);
    });
    ctx.update(0);
    list.setScrollOffset({0, 1e9f});
    ctx.update(0);
    const wb::Rect last = list.itemRect(99999), view = list.bounds();
    CHECK(std::abs(last.y + last.h - (view.y + view.h)) < 0.01f);
    REQUIRE(list.itemAt(99999));
    CHECK(list.itemAt(99999)->bounds() == last);
    list.scrollToIndex(50000, wb::RevealAlign::Start);
    ctx.update(0);
    CHECK(std::abs(list.itemRect(50000).y - view.y) < 0.01f);
    CHECK(asked == 100000);
    CHECK(list.children().size() < 40);
}

// ---- The height function is user code ----

TEST_CASE("a height function that throws leaves the other rows to the next update") {
    Fixture f(30);
    int throws = 0;
    f.list.setRowHeights([&](ItemKey k) {
        ++f.asked;
        if (k == 4) {
            ++throws;
            throw std::runtime_error("app");
        }
        return f.model->rows.at(static_cast<std::size_t>(k)).height;
    });
    CHECK_THROWS_AS(f.ctx.update(0), std::runtime_error);
    CHECK(f.asked == 5);
    f.ctx.update(0);  // goes on; the row that threw counts as rowHeight()
    CHECK(throws == 1);
    CHECK(f.asked == 30);
    CHECK(f.list.itemRect(4).h == 24);
    CHECK(near(f.list.itemRect(5).y, 144));
    CHECK(near(f.list.itemRect(29).h, 30));
    REQUIRE(f.list.itemAt(5));
    f.model->rowsChanged.emit(4, 1);
    CHECK_THROWS_AS(f.ctx.update(0), std::runtime_error);  // asked again when it changed
    CHECK(throws == 2);
}

TEST_CASE("a height function may change the model") {
    Fixture f(30);
    bool once = false;
    std::map<int, int> asked;
    f.list.setRowHeights([&](ItemKey k) {
        REQUIRE(k < f.model->rows.size());
        const HeightModel::Row row = f.model->rows[static_cast<std::size_t>(k)];
        ++asked[row.id];
        if (row.id == 6 && !std::exchange(once, true)) {
            f.model->insert(0, {15, 16});
            f.model->remove(5, 1);  // id 3
            f.model->move(10, 3, 0);
        }
        return row.height;
    });
    f.ctx.update(0);
    f.ctx.update(0);
    f.check();
    for (const auto& [id, n] : asked) {
        CAPTURE(id);
        CHECK(n == 1);
    }
    CHECK(asked.size() == 32);
}

TEST_CASE("a height function that changes its own row or replaces the model ends") {
    Fixture f(8);
    bool replace = false;
    SUBCASE("rowsChanged for every row, each time") {}
    SUBCASE("another model") { replace = true; }
    auto other = std::make_shared<HeightModel>();
    other->insert(0, {61, 62, 63});
    f.list.setRowHeights([&](ItemKey k) {
        if (replace) {
            if (f.list.model() != other.get()) {
                f.list.setModel(other);
                return 5.f;
            }
            return other->rows.at(static_cast<std::size_t>(k)).height;
        }
        f.model->rowsChanged.emit(static_cast<std::size_t>(k), 1);
        return f.model->rows.at(static_cast<std::size_t>(k)).height;
    });
    f.ctx.update(0);
    f.ctx.update(0);
    if (replace) f.model = other;
    f.check();
}

TEST_CASE("a height function may remove the view, clear itself or set another") {
    SUBCASE("removes the view") {
        Fixture f(8);
        bool gone = false;
        f.list.destroyed.connect([&] { gone = true; });
        int asked = 0;
        f.list.setRowHeights([&](ItemKey) {
            if (++asked == 3) f.list.remove(wb::Transition::Immediate);
            return 20.f;
        });
        f.ctx.update(0);
        CHECK(gone);
        CHECK(asked == 3);
        f.ctx.update(0);
    }
    SUBCASE("clears itself") {
        Fixture f(8);
        int asked = 0;
        f.list.setRowHeights([&](ItemKey) {
            if (++asked == 3) f.list.setRowHeights({});
            return 40.f;
        });
        f.ctx.update(0);
        f.ctx.update(0);
        CHECK(asked == 3);
        CHECK(f.list.itemRect(1).y == 24);
    }
    SUBCASE("sets another") {
        Fixture f(8);
        int asked = 0;
        f.list.setRowHeights([&](ItemKey) {
            ++asked;
            f.list.setRowHeights(f.function());
            return 40.f;
        });
        f.ctx.update(0);
        f.ctx.update(0);
        CHECK(asked == 1);
        CHECK(f.asked == 8);
        f.check();
    }
    SUBCASE("runs an update") {
        Fixture f(30);
        f.list.setRowHeights([&, fn = f.function()](ItemKey k) {
            if (k % 7 == 3) f.ctx.update(0);
            return fn(k);
        });
        f.ctx.update(0);
        f.ctx.update(0);
        CHECK(f.asked == 30);
        f.check();
    }
}

TEST_CASE("a missed signal asks for every height again") {
    Fixture f(12);
    // A slot connected before the view's: it keeps one signal from the view.
    auto model = std::make_shared<HeightModel>();
    model->insert(0, {20, 50, 30, 20, 50, 30});
    bool fail = false;
    const wb::ScopedConnection c = model->rowsInserted.connect([&](std::size_t, std::size_t) {
        if (fail) throw std::runtime_error("app");
    });
    f.model = model;
    f.list.setModel(model);
    f.start();
    f.asked = 0;
    fail = true;
    CHECK_THROWS_AS(model->insert(2, {61, 62}), std::runtime_error);
    f.ctx.update(0);
    f.ctx.update(0);
    f.check();
    CHECK(f.asked == 8);
}

TEST_CASE("a tree whose model cannot tell removed items asks for hidden heights again") {
    struct Mute : wb::TreeStore {
        std::optional<bool> hasItem(ItemKey) const override { return std::nullopt; }
    };
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 300}});
    auto store = std::make_shared<Mute>();
    const ItemKey a = store->add(wb::kRootItem, "a"), a1 = store->add(a, "a1"), b = store->add(wb::kRootItem, "b");
    std::map<ItemKey, int> asked;
    wb::TreeView& v = win.root().add<wb::TreeView>();
    v.layout().stretch = 1;
    v.setModel(store);
    v.setRowHeights([&](ItemKey k) {
        ++asked[k];
        return 40.f;
    });
    v.expand(a);
    ctx.update(0);
    v.collapse(a);
    ctx.update(0);
    v.expand(a);
    ctx.update(0);
    CHECK(asked[a1] == 1);  // nothing was removed
    v.collapse(a);
    store->remove(b);
    ctx.update(0);
    v.expand(a);
    ctx.update(0);
    CHECK(asked[a1] == 2);
    CHECK(asked[a] == 1);
    CHECK(near(v.itemRect(1).h, 40));
}

TEST_CASE("the height function never runs while a view is behind its model") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    auto model = std::make_shared<HeightModel>();
    model->insert(0, {20, 50, 30, 40, 26});
    bool inside = false;
    int early = 0, asked = 0;
    // Connected before the view: the view is behind while it runs.
    const wb::ScopedConnection c = model->rowsInserted.connect([&](std::size_t, std::size_t) {
        inside = true;
        ctx.update(0);
        inside = false;
    });
    wb::ListView& list = win.root().add<wb::ListView>();
    list.setModel(model);
    list.setRowHeights([&](ItemKey k) {
        ++asked;
        if (inside) ++early;
        return model->rows.at(static_cast<std::size_t>(k)).height;
    });
    model->insert(1, {70, 80});
    CHECK(early == 0);
    CHECK(asked == 0);
    ctx.update(0);
    ctx.update(0);
    CHECK(asked == 7);
    CHECK(near(list.itemRect(2).h, 80));
    CHECK(near(list.itemRect(3).y, 170));
}

// ---- Random changes ----

TEST_CASE("random changes keep the first visible row that did not move in place") {
    Random rnd{20261227u};
    Fixture f(60);
    f.start();
    for (int round = 0; round < 600; ++round) {
        CAPTURE(round);
        std::vector<HeightModel::Row>& rows = f.model->rows;
        if (rows.size() < 30) {
            f.model->insert(rnd(rows.size() + 1), {31, 32, 33, 34, 35, 36, 37, 38, 39, 40});
            f.ctx.update(0);
        }
        f.list.setScrollOffset({0, static_cast<float>(rnd(static_cast<std::size_t>(f.list.contentSize().h)))});
        f.ctx.update(0);
        const bool top = f.list.scrollOffset().y == 0;
        std::vector<int> visible;  // from the first one on
        std::map<int, float> before;
        for (std::size_t i = 0; i < rows.size(); ++i) {
            const wb::Rect r = f.list.itemRect(i);
            if (r.y + r.h <= 0 || r.y >= 200) continue;
            visible.push_back(rows[i].id);
            before[rows[i].id] = r.y;
        }
        std::vector<int> disturbed;
        bool firstWent = false;
        const std::size_t steps = 1 + rnd(3);
        for (std::size_t s = 0; s < steps; ++s) {
            const std::size_t n = rows.size(), first = rnd(n), count = 1 + rnd(std::min<std::size_t>(4, n - first));
            const auto disturb = [&] {
                for (std::size_t i = first; i < first + count; ++i) disturbed.push_back(rows[i].id);
            };
            switch (rnd(4)) {
            case 0: f.model->insert(first, std::vector<float>(count, static_cast<float>(10 + rnd(60)))); break;
            case 1:
                disturb();
                firstWent = true;  // the next row may start the view instead
                f.model->remove(first, count);
                break;
            case 2:
                disturb();
                f.model->move(first, count, rnd(n - count + 1));
                break;
            default:
                if (rows[first].id == visible.front()) break;  // its own height is another test's
                f.model->setHeight(first, static_cast<float>(10 + rnd(60)));
            }
        }
        f.ctx.update(0);
        f.check();
        const float offset = f.list.scrollOffset().y, end = f.list.contentSize().h - 200;
        if (top) CHECK(offset == 0);
        const auto still = std::find_if(visible.begin(), visible.end(), [&](int id) {
            return std::find(disturbed.begin(), disturbed.end(), id) == disturbed.end();
        });
        if (top || still == visible.end() || offset <= 0 || offset >= end - 0.01f) continue;
        // Once another row stands in, later steps may change what is between the two.
        if (still != visible.begin() && (firstWent || steps > 1)) continue;
        CHECK(near(f.topOf(*still), before[*still]));
    }
}

TEST_CASE("random changes of a tree keep every item's height") {
    Random rnd{20261228u};
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 300}});
    auto store = std::make_shared<wb::TreeStore>();
    std::vector<ItemKey> items;
    std::map<ItemKey, int> version;
    std::map<ItemKey, int> asked;  // since the item last changed
    const auto height = [&](ItemKey k) { return static_cast<float>(12 + (k * 7 + static_cast<ItemKey>(version[k]) * 13) % 40); };
    wb::TreeView& v = win.root().add<wb::TreeView>();
    v.layout().stretch = 1;
    v.setRowHeight(20).setModel(store);
    int unknown = 0;
    v.setRowHeights([&](ItemKey k) {
        if (!store->contains(k)) ++unknown;
        ++asked[k];
        return height(k);
    });
    const auto any = [&] { return items.empty() ? wb::kRootItem : items[rnd(items.size())]; };
    for (int round = 0; round < 1500; ++round) {
        CAPTURE(round);
        const std::size_t kind = rnd(12);
        if (kind < 3 || items.size() < 5) {
            const ItemKey parent = rnd(3) == 0 ? wb::kRootItem : any();
            items.push_back(store->add(parent, "item", std::nullopt, rnd(store->childCount(parent) + 1)));
        } else if (kind == 3) {
            store->remove(any());
            std::erase_if(items, [&](ItemKey k) { return !store->contains(k); });
        } else if (kind < 6) {
            store->move(any(), rnd(3) == 0 ? wb::kRootItem : any(), rnd(4));
        } else if (kind == 6) {
            const ItemKey k = any();
            ++version[k];
            asked[k] = 0;
            store->setText(k, "changed");
        } else if (kind < 10) {
            v.expand(any(), rnd(4) == 0);
        } else {
            v.collapse(any(), rnd(4) == 0);
        }
        if (rnd(3) == 0 && kind != 3) v.setScrollOffset({0, static_cast<float>(rnd(600))});
        ctx.update(0);
        ctx.update(0);
        double y = 0;
        const float top = v.count() > 0 ? v.itemRect(0).y : 0.f;
        for (std::size_t i = 0; i < v.count(); ++i) {
            const ItemKey k = *v.keyOfIndex(i);
            const wb::Rect r = v.itemRect(i);
            CHECK(near(r.h, height(k)));
            CHECK(near(r.y - top, y));
            CHECK(asked[k] == 1);
            y += static_cast<double>(height(k));
        }
    }
    CHECK(unknown == 0);
}
