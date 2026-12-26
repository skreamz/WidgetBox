// A smooth scrollToIndex that runs while its view's rows change: it goes on to its row in every
// view, whatever gives the rows their heights (test_measured_rows.cpp has the measured ones).
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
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
#include "widgetbox/grid_view.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/table_view.hpp"
#include "widgetbox/tree_view.hpp"

namespace {

using wb::ItemKey;
using wb::RevealAlign;

bool near(double a, double b) { return std::abs(a - b) < 0.02; }

struct Random {
    std::uint32_t state;
    std::size_t operator()(std::size_t n) {
        state = state * 1664525u + 1013904223u;
        return n == 0 ? std::size_t{0} : static_cast<std::size_t>(state >> 8) % n;
    }
};

std::uint32_t seeds() {
    const char* s = std::getenv("WB_ORDER_SEEDS");
    return s ? static_cast<std::uint32_t>(std::max(1, std::atoi(s))) : 1u;
}

// Rows with an id (their text) and a height the app may give them.
struct IdModel : wb::ListModel {
    struct Row {
        int id;
        float height;
    };
    std::vector<Row> rows;
    int next = 0;
    std::size_t rowCount() const override { return rows.size(); }
    std::string text(std::size_t row, std::size_t) const override { return std::to_string(100000 + rows.at(row).id); }
    void insert(std::size_t first, std::size_t n) {
        std::vector<Row> add;
        for (std::size_t i = 0; i < n; ++i) {
            const int id = next++;
            add.push_back({id, 12.f + static_cast<float>(id * 7 % 60)});
        }
        rows.insert(rows.begin() + static_cast<std::ptrdiff_t>(first), add.begin(), add.end());
        rowsInserted.emit(first, n);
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
    void grow(std::size_t row, float h) {
        rows.at(row).height = h;
        rowsChanged.emit(row, 1);
    }
};

enum class Kind : std::uint8_t { List, ListHeights, Grid, Table, SortedTable, TableHeights };
constexpr std::array kKinds{Kind::List,  Kind::ListHeights, Kind::Grid,
                            Kind::Table, Kind::SortedTable, Kind::TableHeights};

// A 300 x 200 window filled by one of the views over an IdModel.
struct Rig {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    std::shared_ptr<IdModel> model = std::make_shared<IdModel>();
    wb::ItemView* view = nullptr;
    wb::TableView* table = nullptr;
    bool heights = false;

    explicit Rig(Kind kind, std::size_t n = 500) : heights(kind == Kind::ListHeights || kind == Kind::TableHeights) {
        model->insert(0, n);
        const auto height = [m = model](ItemKey k) { return m->rows.at(static_cast<std::size_t>(k)).height; };
        if (kind == Kind::List || kind == Kind::ListHeights) {
            auto& list = win.root().add<wb::ListView>();
            list.setModel(model);
            if (heights) list.setRowHeights(height);
            view = &list;
        } else if (kind == Kind::Grid) {
            auto& grid = win.root().add<wb::GridView>();
            grid.setCellSize({60, 40}).setModel(model);
            view = &grid;
        } else {
            table = &win.root().add<wb::TableView>();
            table->layout().stretch = 1;
            table->setColumns({{.title = "Id"}});
            table->setModel(model);
            if (kind == Kind::SortedTable) table->setSort(0, wb::SortOrder::Descending);
            if (heights) table->setRowHeights(height);
            view = &table->body();
        }
        view->setRowHeight(24);
        view->setSmoothScrolling(true);
        ctx.update(0);
    }
    std::optional<std::size_t> rowOf(int id) const {
        for (std::size_t i = 0; i < view->count(); ++i)
            if (model->rows[static_cast<std::size_t>(*view->keyOfIndex(i))].id == id) return i;
        return std::nullopt;
    }
    int idAt(std::size_t index) const { return model->rows[static_cast<std::size_t>(*view->keyOfIndex(index))].id; }
    // The first row that shows.
    std::size_t first() const {
        std::size_t i = 0;
        while (view->itemRect(i).y + view->itemRect(i).h <= view->bounds().y + 1) ++i;
        return i;
    }
    float y() const { return view->scrollOffset().y; }
    float end() const { return std::max(0.f, view->contentSize().h - view->contentViewportSize().h); }
    // Starts a smooth reveal and stops the clock in the middle of it. The id it goes to.
    int start(std::size_t index, RevealAlign align = RevealAlign::Start) {
        view->scrollToIndex(index, align);
        ctx.update(0);
        ctx.update(0.03);
        ctx.update(0.03);
        REQUIRE(view->scrollAnimating());
        return idAt(index);
    }
    void finish() {
        for (int i = 0; i < 40; ++i) ctx.update(0.05);
    }
    // Whether row `id` is where a reveal at `align` puts it, or as near as the content's ends let it.
    void checkLanded(int id, RevealAlign align) const {
        const std::optional<std::size_t> i = rowOf(id);
        REQUIRE(i);
        const wb::Rect v = view->contentViewport(), r = view->itemRect(*i);
        const float at = r.y - v.y;
        CAPTURE(at);
        CAPTURE(r.h);
        CAPTURE(y());
        CAPTURE(end());
        const float want = align == RevealAlign::Start ? 0 : align == RevealAlign::Center ? (v.h - r.h) / 2 : v.h - r.h;
        if (align == RevealAlign::Nearest) CHECK((at > -0.02f && at + r.h < v.h + 0.02f));
        else CHECK((near(at, want) || (at > want && near(y(), end())) || (at < want && y() == 0)));
    }
};

const char* nameOf(Kind k) {
    constexpr std::array names{"list", "list with heights", "grid", "table", "sorted table", "table with heights"};
    return names[static_cast<std::size_t>(k)];
}

}  // namespace

TEST_CASE("a running smooth reveal follows its row in every view") {
    for (const Kind kind : kKinds) {
        const char* const view = nameOf(kind);
        CAPTURE(view);
        Rig f(kind);
        // The change is made to the model's rows around the one the reveal goes to.
        const int id = f.start(300);
        const auto at = static_cast<std::size_t>(*f.view->keyOfIndex(300));
        SUBCASE("rows inserted above and below") {
            f.model->insert(10, 20);
            f.model->insert(f.model->rows.size() - 10, 20);
        }
        SUBCASE("rows removed above and below") {
            f.model->remove(10, 20);
            f.model->remove(f.model->rows.size() - 40, 20);
        }
        SUBCASE("moved itself") { f.model->move(at, 1, 100); }
        SUBCASE("other rows moved past it") {
            f.model->move(5, 30, 400);
            f.model->move(430, 12, 3);
        }
        SUBCASE("a row on the way grows") { f.model->grow(at > 250 ? at - 20 : at + 20, 170); }
        SUBCASE("changes in several updates") {
            for (int i = 0; i < 4; ++i) {
                f.model->insert(5, 7);
                f.model->remove(40, 3);
                f.ctx.update(0.02);
            }
        }
        SUBCASE("in the update that ends it") {
            f.model->insert(5, 9);
            f.ctx.update(1);
            f.ctx.update(0);
            CHECK_FALSE(f.view->scrollAnimating());
            f.checkLanded(id, RevealAlign::Start);
        }
        f.finish();
        CHECK_FALSE(f.view->scrollAnimating());
        f.checkLanded(id, RevealAlign::Start);
    }
}

TEST_CASE("a running smooth reveal follows its row through a sort and a change of the row height") {
    Rig f(Kind::Table);
    const int id = f.start(300);
    f.table->setSort(0, wb::SortOrder::Descending);
    f.ctx.update(0.01);
    f.view->setRowHeight(31);
    f.finish();
    f.checkLanded(id, RevealAlign::Start);
}

TEST_CASE("a grid's running reveal keeps to its cell when the columns change") {
    Rig f(Kind::Grid);
    const int id = f.start(300);
    f.win.resize({190, 200});
    f.finish();
    f.checkLanded(id, RevealAlign::Start);
}

TEST_CASE("no smooth reveal is left to move a view later") {
    for (const Kind kind : kKinds) {
        const char* const view = nameOf(kind);
        CAPTURE(view);
        Rig f(kind);
        const auto quiet = [&] {
            f.finish();
            CHECK_FALSE(f.view->scrollAnimating());
            const float y = f.y();
            const int id = f.idAt(f.first());
            // Rows added after everything (first of a descending sort: ids only grow).
            f.model->insert(f.model->rows.size(), 40);
            f.finish();
            if (kind == Kind::SortedTable) CHECK(f.y() == y);
            else CHECK(f.idAt(f.first()) == id);
            f.win.resize({300, 210});
            f.finish();
            CHECK(f.y() == y);
        };
        const int id = f.start(300);
        const auto at = static_cast<std::size_t>(*f.view->keyOfIndex(300));
        SUBCASE("it arrived") {
            f.finish();
            f.checkLanded(id, RevealAlign::Start);
            quiet();
        }
        SUBCASE("the row is removed") {
            f.model->remove(at, 1);
            f.ctx.update(0);
            CHECK_FALSE(f.view->scrollAnimating());
            quiet();
        }
        SUBCASE("a block around the row is removed") {
            f.model->remove(at - 10, 30);
            f.ctx.update(0);
            CHECK_FALSE(f.view->scrollAnimating());
            quiet();
        }
        SUBCASE("a reset without the row") {
            f.model->rows.resize(150);
            f.model->reset.emit();
            f.ctx.update(0);
            if (kind != Kind::SortedTable) CHECK_FALSE(f.view->scrollAnimating());
            quiet();
        }
        SUBCASE("a press stops it") {
            f.ctx.queueEvent(f.win.id(), wb::PointerEvent{wb::PointerAction::Down, wb::PointerType::Touch, {50, 100}, 0, 1, 1, {}});
            f.ctx.update(0);
            REQUIRE_FALSE(f.view->scrollAnimating());
            f.ctx.queueEvent(f.win.id(), wb::PointerEvent{wb::PointerAction::Up, wb::PointerType::Touch, {50, 100}, 0, 1, 1, {}});
            f.ctx.update(0);
            quiet();
        }
        SUBCASE("a wheel turn stops it") {
            f.ctx.queueEvent(f.win.id(), wb::ScrollEvent{{10, 100}, {0, -1}});
            f.ctx.update(0);
            quiet();
        }
        SUBCASE("setScrollOffset") {
            f.view->setScrollOffset({0, 1000});
            f.ctx.update(0);
            CHECK(f.y() == 1000);
            quiet();
        }
        SUBCASE("scrollTo") {
            f.view->scrollTo({0, 1000}, {.seconds = 0.2f});
            f.model->insert(f.model->rows.size(), 1);
            f.finish();
            CHECK(near(f.y(), 1000));
            quiet();
        }
    }
}

TEST_CASE("a reveal running over undisturbed uniform rows lands where a jump does") {
    // The rows bound on the way lay the view out again and again: its target does not drift.
    Rig f(Kind::List, 100000), jump(Kind::List, 100000);
    jump.view->setSmoothScrolling(false);
    for (Rig* r : {&f, &jump}) {
        r->view->setRowHeight(20.3f);
        r->ctx.update(0);
    }
    for (const std::size_t row : {std::size_t{71234}, std::size_t{33}, std::size_t{99000}}) {
        jump.view->scrollToIndex(row, RevealAlign::Start);
        jump.ctx.update(0);
        f.view->scrollToIndex(row, RevealAlign::Start);
        for (int i = 0; i < 60; ++i) f.ctx.update(0.01);
        CHECK_FALSE(f.view->scrollAnimating());
        CHECK(f.y() == jump.y());
    }
}

TEST_CASE("a tree's running reveal follows its item at uniform heights") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    auto store = std::make_shared<wb::TreeStore>();
    std::vector<ItemKey> top;
    for (int i = 0; i < 300; ++i) top.push_back(store->add(wb::kRootItem, "x"));
    for (int i = 0; i < 25; ++i) store->add(top[3], "child");
    wb::TreeView& v = win.root().add<wb::TreeView>();
    v.setRowHeight(24).setModel(store).setSmoothScrolling(true);
    const ItemKey target = top[200];
    const auto row = [&]() -> std::optional<std::size_t> {
        for (std::size_t i = 0; i < v.count(); ++i)
            if (v.keyOfIndex(i) == target) return i;
        return std::nullopt;
    };
    const auto start = [&] {
        ctx.update(0);
        v.scrollToIndex(*row(), RevealAlign::Start);
        ctx.update(0);
        ctx.update(0.03);
        REQUIRE(v.scrollAnimating());
    };
    SUBCASE("expanded above") {
        start();
        v.expand(top[3]);
    }
    SUBCASE("collapsed above") {
        v.expand(top[3]);
        start();
        v.collapse(top[3]);
    }
    SUBCASE("moved itself") {
        start();
        store->move(target, wb::kRootItem, 40);
    }
    SUBCASE("a reset that keeps it") {
        start();
        store->remove(top[5]);
        store->reset.emit();
    }
    for (int i = 0; i < 40; ++i) ctx.update(0.05);
    REQUIRE(row());
    CHECK(near(v.itemRect(*row()).y, 0));
}

TEST_CASE("random smooth reveals land on their row in every view while rows come and go") {
    for (std::uint32_t seed = 0; seed < seeds(); ++seed) {
        CAPTURE(seed);
        for (const Kind kind : kKinds) {
            const char* const view = nameOf(kind);
            CAPTURE(view);
            Random rnd{20270103u + seed * 16 + static_cast<std::uint32_t>(kind)};
            Rig f(kind, 300);
            int landed = 0;
            for (int round = 0; round < 25; ++round) {
                CAPTURE(round);
                if (f.model->rows.size() < 150) f.model->insert(rnd(100), 150);
                f.finish();
                const std::size_t row = rnd(f.view->count());
                const int id = f.idAt(row);
                const RevealAlign align =
                    std::array{RevealAlign::Start, RevealAlign::Center, RevealAlign::End, RevealAlign::Nearest}[rnd(4)];
                f.view->scrollToIndex(row, align);
                f.ctx.update(0);
                bool lands = true;
                for (int i = 0; i < 12; ++i) {
                    f.ctx.update(static_cast<double>(rnd(4)) * 0.01);
                    if (!f.view->scrollAnimating()) break;  // it is there: nothing holds the row any more
                    const std::size_t what = rnd(7), count = f.model->rows.size();
                    if (what == 0) f.model->insert(rnd(count + 1), 1 + rnd(12));
                    if (what == 1) f.model->remove(rnd(count - 12), 1 + rnd(12));
                    if (what == 2) f.model->move(rnd(count - 12), 1 + rnd(12), rnd(count - 12));
                    if (what == 3) f.model->grow(rnd(count), 10.f + static_cast<float>(rnd(90)));
                    if (what == 4 && rnd(4) == 0) f.win.resize({250.f + static_cast<float>(rnd(100)), 200});
                    if (!f.rowOf(id)) {
                        lands = false;
                        break;
                    }
                }
                f.ctx.update(0);
                const float stopped = f.y();
                f.finish();
                CHECK_FALSE(f.view->scrollAnimating());
                if (lands) {
                    ++landed;
                    f.checkLanded(id, align);
                } else {
                    CHECK(near(f.y(), stopped));
                }
                // Nothing is left of it.
                const float rest = f.y();
                f.view->invalidateLayout();
                f.finish();
                CHECK(f.y() == rest);
            }
            CHECK(landed > 5);
        }
    }
}

// Content of a row that runs a hook, once, in its own arrange.
namespace {
struct ArrangeHook : wb::Widget {
    std::function<void()> hook;
    wb::Size measure(wb::Size) override { return {10, 20}; }
    void arrange(wb::Rect r) override {
        Widget::arrange(r);
        if (const auto h = std::exchange(hook, nullptr)) h();
    }
};
}  // namespace

TEST_CASE("a row's content that scrolls the view while it is arranged wins over the reveal under way") {
    for (const bool toRow : {false, true}) {
        CAPTURE(toRow);
        wb::Context ctx;
        auto& w = ctx.createWindow({.size{300, 200}});
        auto& list = w.root().add<wb::ListView>();
        list.setModel(std::make_shared<wb::StringListModel>(std::vector<std::string>(200, "x")));
        list.setRowHeight(20);
        list.setDelegate({[](wb::ViewItem& i) -> wb::Widget& { return i.add<ArrangeHook>(); },
                          [](wb::ViewItem&, wb::Widget&) {}});
        ctx.update(0);
        auto& content = static_cast<ArrangeHook&>(*list.itemAt(2)->children().front());
        bool ran = false;
        content.hook = [&] {
            ran = true;
            if (toRow) list.scrollToIndex(150, RevealAlign::Start);
            else list.setScrollOffset({0, 40});
        };
        content.invalidateLayout();
        list.scrollToIndex(3, RevealAlign::Start);
        for (int i = 0; i < 3; ++i) ctx.update(0);
        CHECK(ran);
        CHECK(list.scrollOffset().y == (toRow ? 3000.f : 40.f));
    }
}
