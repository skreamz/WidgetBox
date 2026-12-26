// Rows of different heights: the index of heights, and the views the app gives each row's height
// (setRowHeights).
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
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

// How many seeds the random tests of what stays in place run: WB_ORDER_SEEDS in the environment,
// as for test_model_order.cpp.
std::uint32_t anchorSeeds() {
    const char* s = std::getenv("WB_ORDER_SEEDS");
    return s ? static_cast<std::uint32_t>(std::max(1, std::atoi(s))) : 3u;
}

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

namespace {

// Which row stays in place, worked out on a plain list of the rows: what one update's changes do
// to the view. Removed rows leave holes in the list while the first visible one is among them.
struct AnchorReference {
    struct Entry {
        int id;
        double shown;  // the height the view has until it asks: the uniform one for a new row
        bool live = true;
        bool anchor = false;
    };
    static constexpr double kView = 200, kUniform = 24;
    std::vector<Entry> seq;
    double into = 0;    // from the anchor row's top to the view's
    double offset = 0;  // the scroll offset before the changes
    bool byOffset = false;

    AnchorReference(const std::vector<HeightModel::Row>& rows, double at) : offset(at), byOffset(at <= 0) {
        double y = 0;
        for (const auto& r : rows) {
            const double h = static_cast<double>(r.height);
            seq.push_back({r.id, h});
            if (!byOffset && at + 0.01 >= y && at + 0.01 < y + h) {
                seq.back().anchor = true;
                into = at - y;
            }
            y += h;
        }
    }
    // The place in seq right after the i-th live row, or of the i-th live row itself.
    std::size_t place(std::size_t i, bool itself) const {
        std::size_t p = 0, live = 0;
        for (; p < seq.size(); ++p) {
            if (live == i && (!itself || seq[p].live)) break;
            if (seq[p].live) ++live;
        }
        return p;
    }
    std::size_t anchorPlace() const {
        return static_cast<std::size_t>(
            std::find_if(seq.begin(), seq.end(), [](const Entry& e) { return e.anchor; }) - seq.begin());
    }
    void giveUp() {
        byOffset = true;
        close();
        for (Entry& e : seq) e.anchor = false;
    }
    void close() {
        std::erase_if(seq, [](const Entry& e) { return !e.live; });
    }
    double top(std::size_t p) const {
        double y = 0;
        for (std::size_t k = 0; k < p; ++k) y += seq[k].live ? seq[k].shown : 0;
        return y;
    }
    void insert(std::size_t i, const std::vector<int>& ids) {
        std::size_t p = place(i, false);
        for (const int id : ids) {
            if (p < seq.size() && !seq[p].live) {
                const bool anchor = seq[p].anchor;
                seq[p] = {id, kUniform, true, anchor};
                ++p;
                if (anchor) close();
            } else {
                seq.insert(seq.begin() + static_cast<std::ptrdiff_t>(p++), Entry{id, kUniform});
            }
        }
    }
    void remove(std::size_t i, std::size_t n) {
        const std::size_t a = anchorPlace();
        const std::size_t from = place(i, true), last = place(i + n - 1, true);
        bool holes = !byOffset && from <= a && last >= a;
        if (!byOffset && !seq[a].live && last < a) {  // right above the hole
            holes = true;
            for (std::size_t k = last + 1; k < a; ++k) holes = holes && !seq[k].live;
        }
        for (std::size_t k = from; k <= last; ++k) seq[k].live = false;
        if (byOffset) {
            close();
            return;
        }
        // Only the holes up to the anchor's matter, and only those next to it.
        std::vector<Entry> left;
        for (std::size_t k = 0; k < seq.size(); ++k)
            if (seq[k].live || (k <= a && (k < from || k > last || holes))) left.push_back(seq[k]);
        seq = std::move(left);
        const std::size_t b = anchorPlace();
        if (!seq[b].live && std::none_of(seq.begin() + static_cast<std::ptrdiff_t>(b), seq.end(),
                                         [](const Entry& e) { return e.live; }))
            giveUp();
    }
    void move(std::size_t i, std::size_t n, std::size_t to) {
        if (to == i) return;
        if (!byOffset) {
            std::size_t a = anchorPlace();
            if (!seq[a].live) {
                std::size_t next = a;
                while (!seq[next].live) ++next;
                seq[next].anchor = true;
                seq[a].anchor = false;
                into = 0;
                close();
                a = anchorPlace();
            }
            const auto moves = [&](std::size_t k) { return k >= i && k < i + n; };
            if (moves(a)) {
                const double view = top(a) + std::min(into, seq[a].shown);
                std::size_t next = a;
                while (next < seq.size() && moves(next)) ++next;
                if (next < seq.size() && top(next) < view + kView) {
                    into = view - top(next);
                    seq[a].anchor = false;
                    seq[next].anchor = true;
                } else {
                    giveUp();
                }
            }
        }
        const auto a = seq.begin() + static_cast<std::ptrdiff_t>(i);
        const std::vector<Entry> block(a, a + static_cast<std::ptrdiff_t>(n));
        seq.erase(a, a + static_cast<std::ptrdiff_t>(n));
        seq.insert(seq.begin() + static_cast<std::ptrdiff_t>(to), block.begin(), block.end());
    }
    // The offset once every height is known.
    double expected(const std::vector<HeightModel::Row>& rows) {
        double total = 0;
        std::map<int, double> heights;
        for (const auto& r : rows) total += heights[r.id] = static_cast<double>(r.height);
        for (Entry& e : seq)
            if (e.live) e.shown = heights.at(e.id);
        double y = offset;
        if (!byOffset) {
            const std::size_t a = anchorPlace();
            y = top(a) + (seq[a].live ? std::min(into, seq[a].shown) : 0);
        }
        return std::clamp(y, 0.0, std::max(0.0, total - kView));
    }
};

}  // namespace

TEST_CASE("random changes keep the first visible row in place, or the one that takes over") {
    for (std::uint32_t seed = 0; seed < anchorSeeds(); ++seed) {
        CAPTURE(seed);
        Random rnd{20261227u + seed};
        Fixture f(60);
        f.start();
        for (int round = 0; round < 300; ++round) {
            CAPTURE(round);
            std::vector<HeightModel::Row>& rows = f.model->rows;
            if (rows.size() < 30) {
                f.model->insert(rnd(rows.size() + 1), std::vector<float>(30, 31.f));
                f.ctx.update(0);
            } else if (rows.size() > 150) {  // far within what a float offset tells apart
                f.model->remove(60, rows.size() - 60);
                f.ctx.update(0);
            }
            f.list.setScrollOffset({0, static_cast<float>(rnd(static_cast<std::size_t>(f.list.contentSize().h)))});
            f.ctx.update(0);
            AnchorReference ref(rows, static_cast<double>(f.list.scrollOffset().y));
            const std::size_t steps = 1 + rnd(5);
            std::size_t place = rnd(rows.size());  // most steps are near each other
            for (std::size_t s = 0; s < steps; ++s) {
                const std::size_t n = rows.size();
                if (rnd(3) == 0) {
                    if (const auto i = f.list.indexAt({10, 5})) place = *i;
                }
                const std::size_t first = std::min(place, n - std::min<std::size_t>(n, 1));
                const std::size_t most = rnd(6) == 0 ? n : 4;
                const std::size_t count = 1 + rnd(std::min(most, std::max<std::size_t>(n - first, 1)));
                const std::size_t kind = n == 0 ? 0 : n > 400 ? 2 : rnd(5);
                if (kind < 2) {
                    const std::size_t at = std::min(first + rnd(2), n);
                    std::vector<int> ids;
                    for (std::size_t k = 0; k < count; ++k) ids.push_back(f.model->next + static_cast<int>(k));
                    f.model->insert(at, std::vector<float>(count, static_cast<float>(10 + rnd(60))));
                    ref.insert(at, ids);
                } else if (kind == 2) {
                    f.model->remove(first, count);
                    ref.remove(first, count);
                } else if (kind == 3) {
                    const std::size_t to = rnd(n - count + 1);
                    f.model->move(first, count, to);
                    ref.move(first, count, to);
                } else {
                    f.model->setHeight(first, static_cast<float>(10 + rnd(60)));
                }
            }
            f.ctx.update(0);
            CHECK(near(f.list.scrollOffset().y, ref.expected(rows)));
            if (round % 10 == 0 && !rows.empty()) f.check();
            if (rows.empty()) {
                f.model->insert(0, std::vector<float>(40, 28.f));
                f.ctx.update(0);
            }
        }
    }
}

namespace {

// Rows with a sort key of their own, for a sorted table.
struct KeyedModel : wb::ListModel {
    struct Row {
        int id, key;
        float height;
    };
    std::vector<Row> rows;
    int next = 0;
    std::size_t rowCount() const override { return rows.size(); }
    std::string text(std::size_t row, std::size_t) const override { return std::to_string(1000 + rows.at(row).key); }
    // The ids as a table sorted ascending shows them.
    std::vector<int> sorted() const {
        std::vector<Row> r = rows;
        std::stable_sort(r.begin(), r.end(), [](const Row& a, const Row& b) { return a.key < b.key; });
        std::vector<int> ids;
        for (const Row& x : r) ids.push_back(x.id);
        return ids;
    }
};

struct SortedRig {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 220}});
    wb::TableView& table = win.root().add<wb::TableView>();
    std::shared_ptr<KeyedModel> model = std::make_shared<KeyedModel>();
    explicit SortedRig(int n) {
        for (int i = 0; i < n; ++i) model->rows.push_back({model->next++, i, i % 2 == 0 ? 30.f : 41.f});
        table.layout().stretch = 1;
        table.body().setRowHeight(24);
        table.setColumns({{.title = "Key"}});
        table.setModel(model);
        table.setSort(0, wb::SortOrder::Ascending);
        table.setRowHeights([this](ItemKey k) { return model->rows.at(static_cast<std::size_t>(k)).height; });
        ctx.update(0);
    }
    void scroll(float y) {
        table.body().setScrollOffset({0, y});
        ctx.update(0);
    }
    // A row's top from the view's.
    float topOf(int id) {
        const wb::TableBody& b = table.body();
        for (std::size_t i = 0; i < b.count(); ++i)
            if (model->rows[static_cast<std::size_t>(*b.keyOfIndex(i))].id == id) return b.itemRect(i).y - b.bounds().y;
        return std::numeric_limits<float>::quiet_NaN();
    }
};

}  // namespace

TEST_CASE("random changes of a sorted table keep the first visible row the sort left in place") {
    for (std::uint32_t seed = 0; seed < anchorSeeds(); ++seed) {
        CAPTURE(seed);
        Random rnd{20261229u + seed};
        SortedRig f(40);
        std::vector<KeyedModel::Row>& rows = f.model->rows;
        for (int round = 0; round < 150; ++round) {
            CAPTURE(round);
            f.scroll(static_cast<float>(1 + rnd(1000)));
            const float before = f.table.body().scrollOffset().y;
            if (before <= 0) continue;
            const double view = static_cast<double>(f.table.body().contentViewportSize().h);
            const std::vector<int> old = f.model->sorted();
            std::map<int, double> shown, was;
            for (const auto& r : rows) shown[r.id] = static_cast<double>(r.height);
            double y = 0;
            for (const int id : old) {
                was[id] = y;
                y += shown[id];
            }
            const std::size_t n = rows.size(), first = rnd(n);
            const std::size_t count = rnd(4) == 0 ? n - first : 1 + rnd(std::min<std::size_t>(n - first, 5));
            std::map<int, bool> named;
            const std::size_t kind = rnd(6);
            if (kind == 0 || n < 30) {
                const std::size_t m = 1 + rnd(8);
                for (std::size_t i = 0; i < m; ++i)
                    rows.insert(rows.begin() + static_cast<std::ptrdiff_t>(first + i),
                                {f.model->next++, static_cast<int>(rnd(60)), static_cast<float>(12 + rnd(40))});
                f.model->rowsInserted.emit(first, m);
            } else if (kind == 1) {
                const std::size_t m = std::min<std::size_t>(count, 8);
                rows.erase(rows.begin() + static_cast<std::ptrdiff_t>(first),
                           rows.begin() + static_cast<std::ptrdiff_t>(first + m));
                f.model->rowsRemoved.emit(first, m);
            } else {
                const bool keys = kind < 4;
                for (std::size_t i = first; i < first + count; ++i) {
                    named[rows[i].id] = true;
                    if (rnd(2) == 0) rows[i].height = static_cast<float>(12 + rnd(60));
                    if (keys && rnd(3) == 0) rows[i].key = static_cast<int>(rnd(60));
                }
                f.model->rowsChanged.emit(first, count);
            }
            f.ctx.update(0);
            // The rows in both orders, and the heaviest chains of them that kept their order (a
            // row the change did not name weighs more than all it did).
            const std::vector<int> now = f.model->sorted();
            std::map<int, std::size_t> place;
            for (std::size_t i = 0; i < now.size(); ++i) place[now[i]] = i;
            std::vector<int> both;
            for (const int id : old)
                if (place.contains(id)) both.push_back(id);
            const std::size_t m = both.size();
            const auto weight = [&](std::size_t i) { return named.contains(both[i]) ? std::size_t{1} : std::size_t{1000}; };
            std::vector<std::size_t> up(m), down(m);
            std::size_t best = 0;
            for (std::size_t i = 0; i < m; ++i) {
                up[i] = weight(i);
                for (std::size_t k = 0; k < i; ++k)
                    if (place[both[k]] < place[both[i]]) up[i] = std::max(up[i], up[k] + weight(i));
                best = std::max(best, up[i]);
            }
            for (std::size_t i = m; i-- > 0;) {
                down[i] = weight(i);
                for (std::size_t k = i + 1; k < m; ++k)
                    if (place[both[k]] > place[both[i]]) down[i] = std::max(down[i], down[k] + weight(i));
            }
            std::map<int, bool> kept;
            for (std::size_t i = 0; i < m; ++i)
                if (up[i] + down[i] - weight(i) == best) kept[both[i]] = true;
            // The new layout.
            std::map<int, double> height, top;
            for (const auto& r : rows) height[r.id] = static_cast<double>(r.height);
            double total = 0;
            for (const int id : now) {
                top[id] = total;
                total += height[id];
            }
            const double at = static_cast<double>(before);
            std::size_t a = 0;
            while (at + 0.01 >= was[old[a]] + shown[old[a]]) ++a;
            double expected = at;
            if (kept.contains(old[a])) {
                expected = top[old[a]] + std::min(at - was[old[a]], height[old[a]]);
            } else {
                const bool went = !place.contains(old[a]);
                std::size_t b = a + 1;
                while (b < old.size() && !kept.contains(old[b])) ++b;
                if (b < old.size() && went) expected = top[old[b]];
                else if (b < old.size() && was[old[b]] < at + view) expected = top[old[b]] + at - was[old[b]];
            }
            expected = std::clamp(expected, 0.0, std::max(0.0, total - view));
            CHECK(near(f.table.body().scrollOffset().y, expected));
        }
    }
}

TEST_CASE("clearing and refilling the model keeps the scroll offset") {
    SUBCASE("list") {
        Fixture f(60, {24});
        f.start();
        f.list.setScrollOffset({0, 480});
        f.ctx.update(0);
        SUBCASE("all rows") {
            f.model->remove(0, 60);
            f.model->insert(0, std::vector<float>(60, 24.f));
        }
        SUBCASE("one by one") {
            while (!f.model->rows.empty()) f.model->remove(0, 1);
            for (std::size_t i = 0; i < 60; ++i) f.model->insert(i, {24});
        }
        SUBCASE("from above the view to the end") {
            f.model->remove(15, 45);
            f.model->insert(15, std::vector<float>(45, 24.f));
        }
        SUBCASE("from the first visible row to the end") {
            f.model->remove(20, 40);
            f.model->insert(20, std::vector<float>(45, 24.f));
        }
        f.ctx.update(0);
        CHECK(f.list.scrollOffset().y == 480);
        f.check();
    }
    SUBCASE("table") {
        wb::Context ctx;
        wb::Window& win = ctx.createWindow({.size{300, 200}});
        auto model = std::make_shared<HeightModel>();
        model->insert(0, std::vector<float>(60, 24.f));
        wb::TableView& t = win.root().add<wb::TableView>();
        t.layout().stretch = 1;
        t.setColumns({{.title = "Row"}});
        t.setModel(model);
        t.setRowHeights([&](ItemKey k) { return model->rows.at(static_cast<std::size_t>(k)).height; });
        ctx.update(0);
        t.body().setScrollOffset({0, 600});
        ctx.update(0);
        model->remove(0, 60);
        model->insert(0, std::vector<float>(60, 24.f));
        ctx.update(0);
        CHECK(t.body().scrollOffset().y == 600);
    }
    SUBCASE("tree") {
        wb::Context ctx;
        wb::Window& win = ctx.createWindow({.size{300, 200}});
        auto store = std::make_shared<wb::TreeStore>();
        const auto fill = [&] {
            for (int i = 0; i < 60; ++i) store->add(wb::kRootItem, "item");
        };
        fill();
        wb::TreeView& v = win.root().add<wb::TreeView>();
        v.layout().stretch = 1;
        v.setModel(store);
        v.setRowHeights([](ItemKey) { return 24.f; });
        ctx.update(0);
        v.setScrollOffset({0, 480});
        ctx.update(0);
        while (store->childCount(wb::kRootItem) > 0) store->remove(store->child(wb::kRootItem, 0));
        fill();
        ctx.update(0);
        CHECK(v.scrollOffset().y == 480);
    }
}

TEST_CASE("rows inserted where the first visible one was removed take its place") {
    SUBCASE("list") {
        Fixture f(60, {24});
        f.start();
        f.list.setScrollOffset({0, 490});
        f.ctx.update(0);
        SUBCASE("that row") {
            f.model->remove(20, 1);
            f.model->insert(20, {24});
        }
        SUBCASE("a block around it") {
            f.model->remove(15, 12);
            f.model->insert(15, std::vector<float>(12, 24.f));
        }
        SUBCASE("a block around it, back one by one") {
            f.model->remove(15, 12);
            for (std::size_t i = 15; i < 27; ++i) f.model->insert(i, {24});
        }
        f.ctx.update(0);
        CHECK(f.list.scrollOffset().y == 490);
        // In a later update the next row has taken over: it is what stays.
        f.model->remove(20, 1);
        f.ctx.update(0);
        CHECK(f.list.scrollOffset().y == 480);
        f.model->insert(20, {24});
        f.ctx.update(0);
        CHECK(f.list.scrollOffset().y == 504);
    }
    SUBCASE("tree") {
        wb::Context ctx;
        wb::Window& win = ctx.createWindow({.size{300, 200}});
        auto store = std::make_shared<wb::TreeStore>();
        for (int i = 0; i < 60; ++i) store->add(wb::kRootItem, "item");
        wb::TreeView& v = win.root().add<wb::TreeView>();
        v.layout().stretch = 1;
        v.setModel(store);
        v.setRowHeights([](ItemKey) { return 24.f; });
        ctx.update(0);
        v.setScrollOffset({0, 490});
        ctx.update(0);
        store->remove(store->child(wb::kRootItem, 20));
        store->add(wb::kRootItem, "new", std::nullopt, 20);
        ctx.update(0);
        CHECK(v.scrollOffset().y == 490);
    }
}

TEST_CASE("a change of the first visible row of a sorted table keeps it unless the sort moves it") {
    SortedRig f(80);
    f.scroll(20 * 35.5f + 5);  // row 20 first, 5 of it out of view
    REQUIRE(near(f.topOf(20), -5));
    std::vector<KeyedModel::Row>& rows = f.model->rows;
    SUBCASE("its height") {
        rows[20].height = 90;
        f.model->rowsChanged.emit(20, 1);
        f.ctx.update(0);
        CHECK(near(f.topOf(20), -5));
    }
    SUBCASE("all rows, ten above higher") {
        for (std::size_t i = 0; i < 10; ++i) rows[i].height += 30;
        f.model->rowsChanged.emit(0, 80);
        f.ctx.update(0);
        CHECK(near(f.topOf(20), -5));
    }
    SUBCASE("all rows, another one goes to the end") {
        rows[3].key = 900;
        f.model->rowsChanged.emit(0, 80);
        f.ctx.update(0);
        CHECK(near(f.topOf(20), -5));
    }
    SUBCASE("it goes to the end: the next one stays") {
        const float next = f.topOf(21);
        rows[20].key = 900;
        SUBCASE("named alone") { f.model->rowsChanged.emit(20, 1); }
        SUBCASE("named with all") { f.model->rowsChanged.emit(0, 80); }
        f.ctx.update(0);
        CHECK(near(f.topOf(21), next));
    }
    SUBCASE("it changes places with the one above") {
        const float next = f.topOf(21);
        rows[20].key = 18;
        f.model->rowsChanged.emit(20, 1);
        f.ctx.update(0);
        CHECK(near(f.topOf(21), next));
    }
}

TEST_CASE("rows inserted where the first visible one of a sorted table was removed take its place") {
    SortedRig f(80);
    bool descending = false;
    SUBCASE("ascending") {}
    SUBCASE("descending") { descending = true; }
    if (descending) f.table.setSort(0, wb::SortOrder::Descending);
    f.scroll(20 * 35.5f + 5);  // the 21st row shown first, 5 of it out of view
    const auto keyOf = [&](int shown) { return descending ? 79 - shown : shown; };
    REQUIRE(near(f.topOf(keyOf(20)), -5));
    const float before = f.table.body().scrollOffset().y;
    std::vector<KeyedModel::Row>& rows = f.model->rows;
    const auto at = [&](int key) {
        return std::find_if(rows.begin(), rows.end(), [&](const KeyedModel::Row& r) { return r.key == key; }) - rows.begin();
    };
    const auto remove = [&](int key, int n) {
        const auto i = at(key);
        rows.erase(rows.begin() + i, rows.begin() + i + n);
        f.model->rowsRemoved.emit(static_cast<std::size_t>(i), static_cast<std::size_t>(n));
    };
    // New rows with these keys at the model's end: only the sort says where they show.
    const auto insert = [&](const std::vector<int>& keys) {
        const std::size_t first = rows.size();
        for (const int k : keys) rows.push_back({f.model->next++, k, k % 2 == 0 ? 30.f : 41.f});
        f.model->rowsInserted.emit(first, keys.size());
    };
    const int k = keyOf(20);
    SUBCASE("that row") {
        remove(k, 1);
        insert({k});
        f.ctx.update(0);
        CHECK(near(f.table.body().scrollOffset().y, before));
        CHECK(near(f.topOf(f.model->next - 1), -5));
        // In a later update the row that takes over is what stays.
        remove(k, 1);
        f.ctx.update(0);
        CHECK(near(f.topOf(keyOf(21)), 0));
        insert({k});
        f.ctx.update(0);
        CHECK(near(f.topOf(keyOf(21)), 0));
    }
    SUBCASE("a block around it") {
        remove(k - 3, 7);
        insert({k - 3, k - 2, k - 1, k, k + 1, k + 2, k + 3});
        f.ctx.update(0);
        CHECK(near(f.table.body().scrollOffset().y, before));
    }
    SUBCASE("a block around it, back one by one from the top") {
        remove(k - 3, 7);
        for (int i = 17; i <= 23; ++i) insert({keyOf(i)});
        f.ctx.update(0);
        CHECK(near(f.table.body().scrollOffset().y, before));
    }
    SUBCASE("a change of another row in between") {
        remove(k, 1);
        rows[static_cast<std::size_t>(at(keyOf(5)))].height += 9;
        f.model->rowsChanged.emit(static_cast<std::size_t>(at(keyOf(5))), 1);
        insert({k});
        f.ctx.update(0);
        CHECK(near(f.topOf(f.model->next - 1), -5));
    }
    SUBCASE("a row that lands elsewhere does not") {
        remove(k, 1);
        insert({keyOf(4)});
        f.ctx.update(0);
        CHECK(near(f.topOf(keyOf(21)), 0));
    }
}

TEST_CASE("a sorted table behind its model still knows which row changed when it sorts") {
    SortedRig f(80);
    f.scroll(20 * 35.5f + 5);
    const float next = f.topOf(21);
    REQUIRE(near(f.topOf(20), -5));
    std::vector<KeyedModel::Row>& rows = f.model->rows;
    // Two inserts made before either is signalled: the table is behind in between.
    rows.push_back({f.model->next++, 500, 30});
    rows.push_back({f.model->next++, 501, 30});
    f.model->rowsInserted.emit(80, 1);
    std::swap(rows[20].key, rows[21].key);
    // Row 20 is what the model says changed: it moves past row 21, which stays.
    f.model->rowsChanged.emit(20, 1);
    f.model->rowsInserted.emit(81, 1);
    f.ctx.update(0);
    REQUIRE(f.topOf(20) > f.topOf(21));
    CHECK(near(f.topOf(21), next));
}

TEST_CASE("between a change above and the layout, positions name the rows on screen") {
    Fixture f(60);
    f.list.setSelectionMode(wb::SelectionMode::Single);
    f.start();
    f.list.setScrollOffset({0, 730});
    f.ctx.update(0);
    const auto idAt = [&](float y) { return f.model->rows[f.list.indexAt({10, y}).value()].id; };
    const int id = idAt(50);
    const float y = f.topOf(id);
    const auto same = [&] {
        CHECK(idAt(50) == id);
        CHECK(near(f.topOf(id), y));
        const auto place = f.list.dropPlaceAt({10, 50});
        REQUIRE(place);
        CHECK(std::abs(place->box.y - y) < 80);
    };
    SUBCASE("inserted") { f.model->insert(0, {24, 24, 24}); }
    SUBCASE("removed") { f.model->remove(2, 5); }
    SUBCASE("moved") { f.model->move(0, 3, 50); }
    same();
    wb::PointerEvent p;
    p.pos = {10, 50};
    p.action = wb::PointerAction::Down;
    f.ctx.queueEvent(f.win.id(), p);
    p.action = wb::PointerAction::Up;
    f.ctx.queueEvent(f.win.id(), p);
    f.ctx.update(0);
    REQUIRE(f.list.currentIndex());
    CHECK(f.model->rows[*f.list.currentIndex()].id == id);
    same();
}

TEST_CASE("a wheel turn between a change above and the layout moves the rows by the turn") {
    Fixture f(60);
    f.start();
    f.list.setScrollOffset({0, 730});
    f.ctx.update(0);
    f.model->insert(0, {24, 24, 24});
    const float raw = f.list.scrollOffset().y;
    // The click after the turn, in the same update, is on the row the turn brought there.
    f.ctx.queueEvent(f.win.id(), wb::ScrollEvent{{10, 10}, {0, -1}});
    wb::PointerEvent p;
    p.pos = {10, 50};
    p.action = wb::PointerAction::Down;
    f.ctx.queueEvent(f.win.id(), p);
    p.action = wb::PointerAction::Up;
    f.ctx.queueEvent(f.win.id(), p);
    f.ctx.update(0);
    CHECK(f.list.scrollOffset().y > raw + 72);
    REQUIRE(f.list.currentIndex());
    CHECK(f.list.currentIndex() == f.list.indexAt({10, 50}));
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

// ---- A scroll in the update of a reset ----

namespace {

// 500 rows from 20 to 80 high (50 on average) with an estimate, scrolled to 5000.
struct ResetRig : Fixture {
    explicit ResetRig(float estimate) : Fixture(500, {20, 80, 50, 35, 65}) {
        list.setRowHeight(estimate);
        start();
        scroll(5000);
        REQUIRE(y() == 5000);
    }
    void scroll(float to) {
        list.setScrollOffset({0, to});
        ctx.update(0);
    }
    float y() const { return list.scrollOffset().y; }
    void touch(wb::PointerAction a, float at) {
        wb::PointerEvent p;
        p.action = a;
        p.pos = {50, at};
        p.type = wb::PointerType::Touch;
        p.pointerId = 1;
        ctx.queueEvent(win.id(), p);
    }
};

}  // namespace

TEST_CASE("a scroll in the update of a reset moves rows of different heights by the scroll") {
    for (const float estimate : {24.f, 50.f, 100.f}) {
        CAPTURE(estimate);
        ResetRig f(estimate);
        const float step = wb::ScrollArea::kWheelStep;
        SUBCASE("a wheel turn down") {
            f.model->reset.emit();
            f.ctx.queueEvent(f.win.id(), wb::ScrollEvent{{10, 10}, {0, -1}});
            f.ctx.update(0);
            CHECK(near(f.y(), 5000 + step));
        }
        SUBCASE("a wheel turn up, then another update") {
            f.model->reset.emit();
            f.ctx.queueEvent(f.win.id(), wb::ScrollEvent{{10, 10}, {0, 1}});
            f.ctx.update(0);
            f.ctx.update(0);
            CHECK(near(f.y(), 5000 - step));
        }
        SUBCASE("a touch pan") {
            f.touch(wb::PointerAction::Down, 150);
            f.ctx.update(0.01);
            f.touch(wb::PointerAction::Move, 110);
            f.ctx.update(0.01);
            const float at = f.y();
            REQUIRE(near(at, 5040));
            f.model->reset.emit();
            f.touch(wb::PointerAction::Move, 100);
            f.ctx.update(0.01);
            CHECK(near(f.y(), at + 10));
            f.touch(wb::PointerAction::Move, 90);  // and the pan goes on from there
            f.ctx.update(0.01);
            CHECK(near(f.y(), at + 20));
        }
        f.check();
    }
}

TEST_CASE("a smooth scroll goes on to its row through a reset of rows of different heights") {
    for (const float estimate : {24.f, 50.f, 100.f}) {
        CAPTURE(estimate);
        ResetRig f(estimate);
        f.list.setSmoothScrolling(true);
        f.list.scrollToIndex(300, wb::RevealAlign::Start);
        f.ctx.update(0);
        f.ctx.update(0.05);
        REQUIRE(f.list.scrollAnimating());
        const float at = f.y();
        f.model->reset.emit();
        f.ctx.update(0.01);
        CHECK(f.y() >= at);  // on its way, not somewhere else
        CHECK(f.y() < 15000);
        for (int i = 0; i < 40; ++i) f.ctx.update(0.05);
        CHECK_FALSE(f.list.scrollAnimating());
        CHECK(near(f.list.itemRect(300).y, 0));
        f.check();
    }
}
