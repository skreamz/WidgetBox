#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/grid_view.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/theme.hpp"

namespace {

using wb::GridView;
using wb::ItemView;
using wb::PointerAction;
using wb::PointerType;
using wb::ViewItem;

// Cells named "Cell <i>", optionally with a 32 x 16 icon; counts the text calls.
struct CellModel : wb::ListModel {
    std::size_t rows = 0;
    bool icons = false;
    mutable int textCalls = 0;
    explicit CellModel(std::size_t n, bool withIcons = false) : rows(n), icons(withIcons) {}
    std::size_t rowCount() const override { return rows; }
    std::string text(std::size_t row, std::size_t) const override {
        ++textCalls;
        return "Cell " + std::to_string(row);
    }
    std::optional<wb::Icon> icon(std::size_t, std::size_t) const override {
        if (!icons) return std::nullopt;
        return wb::Icon{.texture = wb::TextureId{77}, .size = {32, 16}, .monochrome = false};
    }
};

// A 400 x 300 window filled by a GridView (default 96 x 112 cells, spacing 8, padding 8: three
// columns, a grid-row stride of 120).
struct Fixture {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{400, 300}});
    GridView& grid = win.root().add<GridView>();
    std::shared_ptr<CellModel> model;

    explicit Fixture(std::size_t cells = 1000, bool icons = false)
        : model(std::make_shared<CellModel>(cells, icons)) {
        ctx.setAppleModifiers(false);  // Primary is Ctrl here on every platform (Cmd on Apple by default)
        grid.setModel(model);
        ctx.update(0);
    }
    void ptr(PointerAction a, wb::Vec2 p, wb::Modifiers mods = {}, PointerType t = PointerType::Mouse) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, t, p, 0, 0, 0, mods});
        ctx.update(0);
    }
    void key(wb::Key k, wb::Modifiers mods = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, mods});
        ctx.update(0);
    }
    std::size_t bound() const {
        std::size_t n = 0;
        for (std::size_t i = 0; i < grid.count(); ++i)
            if (grid.itemAt(i)) ++n;
        return n;
    }
};

std::vector<wb::ItemKey> keysOf(const wb::ItemSelection& s) {
    std::vector<wb::ItemKey> out;
    for (const auto& r : s.ranges())
        for (wb::ItemKey k = r.first; k <= r.last; ++k) out.push_back(k);
    return out;
}

}  // namespace

TEST_CASE("cells flow into as many columns as fit") {
    Fixture f;
    CHECK(f.grid.typeName() == "GridView");
    CHECK(f.grid.role() == wb::Role::GridView);
    CHECK(f.grid.cellSize() == wb::Size{96, 112});
    CHECK(f.grid.columns() == 3);
    const wb::Rect b = f.grid.bounds();
    const wb::Rect r = f.grid.itemRect(4);
    CHECK(r.x == doctest::Approx(b.x + 8 + 104));
    CHECK(r.y == doctest::Approx(b.y + 8 + 120));
    CHECK(r.w == doctest::Approx(96));
    CHECK(r.h == doctest::Approx(112));
    REQUIRE(f.grid.itemAt(4));
    CHECK(f.grid.itemAt(4)->typeName() == "GridCell");
    CHECK(f.grid.itemAt(4)->itemLayout() == ViewItem::Layout::Tile);
    CHECK(f.grid.itemAt(4)->bounds() == r);
    // 334 grid rows of 120, less the last spacing, plus the padding.
    CHECK(f.grid.contentSize().h == doctest::Approx(8 + 334 * 120 - 8 + 8));
    CHECK(f.grid.indexAt({b.x + 8 + 104 + 10, b.y + 8 + 120 + 10}) == std::optional<std::size_t>{4});
    CHECK_FALSE(f.grid.indexAt({b.x + 8 + 96 + 4, b.y + 20}));  // the spacing between columns
}

TEST_CASE("a narrower window reflows the cells and keeps the first visible row at the top") {
    Fixture f;
    f.grid.setScrollOffset({0, 8 + 10 * 120});  // cell 30 starts the first visible row
    f.ctx.update(0);
    REQUIRE(f.grid.itemRect(30).y == doctest::Approx(f.grid.bounds().y));
    f.win.resize({300, 300});
    f.ctx.update(0);
    CHECK(f.grid.columns() == 2);
    // Cell 30 is now in grid row 15, still at the top.
    CHECK(f.grid.scrollOffset().y == doctest::Approx(8 + 15 * 120));
    CHECK(f.grid.itemRect(30).y == doctest::Approx(f.grid.bounds().y));
    REQUIRE(f.grid.itemAt(30));
    CHECK(f.grid.itemAt(30)->bounds().y == doctest::Approx(f.grid.bounds().y));
    // And back.
    f.win.resize({400, 300});
    f.ctx.update(0);
    CHECK(f.grid.columns() == 3);
    CHECK(f.grid.itemRect(30).y == doctest::Approx(f.grid.bounds().y));
}

TEST_CASE("a 100000-cell grid materialises only visible cells") {
    Fixture f(100000);
    const std::size_t cols = f.grid.columns();
    REQUIRE(cols == 3);
    const auto rows = static_cast<std::size_t>(std::ceil(f.grid.viewportSize().h / 120.0)) + 1;
    const std::size_t limit = rows * cols + 2 * ItemView::kOverscan;
    CHECK(f.bound() > 0);
    CHECK(f.bound() <= limit);
    const int before = f.model->textCalls;
    f.grid.setScrollOffset({0, 120});  // one grid row
    f.ctx.update(0);
    CHECK(f.model->textCalls - before <= static_cast<int>(cols));
    CHECK(f.bound() <= limit);
    f.grid.setScrollOffset({0, 120.0f * 50000});
    f.ctx.update(0);
    CHECK(f.bound() <= limit);
    CHECK(f.grid.children().size() <= 2 * limit);
}

TEST_CASE("Left and Right move by one, Up and Down by a row") {
    Fixture f(20);
    f.grid.focus();
    f.key(wb::Key::Right);  // no current cell: the first
    CHECK(f.grid.currentIndex() == std::optional<std::size_t>{0});
    REQUIRE(f.grid.setCurrent(4));
    f.key(wb::Key::Right);
    CHECK(f.grid.currentIndex() == std::optional<std::size_t>{5});
    CHECK(f.grid.isSelected(5));
    f.key(wb::Key::Left);
    CHECK(f.grid.currentIndex() == std::optional<std::size_t>{4});
    f.key(wb::Key::Down);
    CHECK(f.grid.currentIndex() == std::optional<std::size_t>{7});
    f.key(wb::Key::Up);
    f.key(wb::Key::Up);
    CHECK(f.grid.currentIndex() == std::optional<std::size_t>{1});
    f.key(wb::Key::Up);  // the first row: stays
    CHECK(f.grid.currentIndex() == std::optional<std::size_t>{1});
    f.key(wb::Key::Left);
    f.key(wb::Key::Left);
    CHECK(f.grid.currentIndex() == std::optional<std::size_t>{0});
    // Cell 16 is in the last full row; Down goes to the last cell of the partial row below.
    REQUIRE(f.grid.setCurrent(16));
    f.key(wb::Key::Down);
    CHECK(f.grid.currentIndex() == std::optional<std::size_t>{19});
    f.key(wb::Key::Down);
    CHECK(f.grid.currentIndex() == std::optional<std::size_t>{19});
    f.key(wb::Key::Right);
    CHECK(f.grid.currentIndex() == std::optional<std::size_t>{19});
    f.key(wb::Key::Home);
    CHECK(f.grid.currentIndex() == std::optional<std::size_t>{0});
    f.key(wb::Key::End);
    CHECK(f.grid.currentIndex() == std::optional<std::size_t>{19});
    // Shift extends from the anchor (Multi).
    f.grid.setSelectionMode(wb::SelectionMode::Multi);
    REQUIRE(f.grid.setCurrent(4));
    f.key(wb::Key::Down, {.shift = true});
    CHECK(keysOf(f.grid.selection()) == std::vector<wb::ItemKey>{4, 5, 6, 7});
}

TEST_CASE("PageDown moves by the visible rows") {
    Fixture f;
    f.grid.focus();
    REQUIRE(f.grid.setCurrent(1));
    // (300 - 16 + 8) / 120: two whole grid rows fit.
    f.key(wb::Key::PageDown);
    CHECK(f.grid.currentIndex() == std::optional<std::size_t>{7});
    f.key(wb::Key::PageDown);
    CHECK(f.grid.currentIndex() == std::optional<std::size_t>{13});
    const wb::Rect r = f.grid.itemRect(13);
    const wb::Rect b = f.grid.bounds();
    CHECK(r.y >= b.y - 0.01f);
    CHECK(r.y + r.h <= b.y + b.h + 0.01f);
    f.key(wb::Key::PageUp);
    CHECK(f.grid.currentIndex() == std::optional<std::size_t>{7});
    f.key(wb::Key::PageUp);
    f.key(wb::Key::PageUp);
    CHECK(f.grid.currentIndex() == std::optional<std::size_t>{1});
}

TEST_CASE("setCellSize changes the columns and keeps the current cell visible") {
    Fixture f;
    REQUIRE(f.grid.setCurrent(50));
    f.grid.scrollToIndex(50);
    f.ctx.update(0);
    f.grid.setCellSize({150, 150});
    CHECK(f.grid.cellSize() == wb::Size{150, 150});
    f.ctx.update(0);
    CHECK(f.grid.columns() == 2);  // (400 - 16 + 8) / 158
    const wb::Rect r = f.grid.itemRect(50);
    const wb::Rect b = f.grid.bounds();
    CHECK(r.w == doctest::Approx(150));
    CHECK(r.y >= b.y - 0.01f);
    CHECK(r.y + r.h <= b.y + b.h + 0.01f);
    REQUIRE(f.grid.itemAt(50));
    CHECK(f.grid.itemAt(50)->bounds() == r);
    f.grid.setCellSpacing(0);
    f.ctx.update(0);
    CHECK(f.grid.columns() == 2);  // (400 - 16) / 150
    CHECK(f.grid.itemRect(1).x == doctest::Approx(b.x + 8 + 150));
}

TEST_CASE("a cell shows its icon fitted in the top square and its text below") {
    Fixture f(3, true);
    const wb::DrawList& dl = f.ctx.paintWindow(f.win);
    // Cell 0 is at (8, 8), 96 x 112; padding 6: the square is (14, 14), 84 wide. A 32 x 16 icon
    // fits as 84 x 42, centred vertically in the square.
    const wb::Rect cell{8, 8, 96, 112};
    float ix0 = 1e9f, iy0 = 1e9f, ix1 = -1e9f, iy1 = -1e9f;
    float tx0 = 1e9f, ty0 = 1e9f, tx1 = -1e9f, ty1 = -1e9f;
    for (const wb::DrawCmd& c : dl.commands) {
        for (std::uint32_t i = 0; i < c.indexCount; ++i) {
            const wb::Vec2 v = dl.vertices[dl.indices[c.indexOffset + i]].pos;
            if (!(v.x >= cell.x && v.x <= cell.x + cell.w && v.y >= cell.y && v.y <= cell.y + cell.h)) continue;
            if (c.texture == wb::TextureId{77}) {
                ix0 = std::min(ix0, v.x), iy0 = std::min(iy0, v.y), ix1 = std::max(ix1, v.x), iy1 = std::max(iy1, v.y);
            } else if (c.texture == wb::TextureId{1}) {
                tx0 = std::min(tx0, v.x), ty0 = std::min(ty0, v.y), tx1 = std::max(tx1, v.x), ty1 = std::max(ty1, v.y);
            }
        }
    }
    CHECK(ix0 == doctest::Approx(14));
    CHECK(ix1 == doctest::Approx(14 + 84));
    CHECK(iy0 == doctest::Approx(14 + 21));
    CHECK(iy1 == doctest::Approx(14 + 21 + 42));
    // "Cell 0": 6 glyphs of 8.4, centred below the square.
    REQUIRE(tx1 > tx0);
    CHECK(ty0 >= 14 + 84 - 1);
    CHECK((tx0 + tx1) / 2 == doctest::Approx(14 + 42).epsilon(0.02));
    CHECK(tx1 - tx0 == doctest::Approx(6 * 0.6 * 14).epsilon(0.05));
}

TEST_CASE("a marquee over empty space selects the cells it touches") {
    Fixture f;
    f.grid.setSelectionMode(wb::SelectionMode::Multi);
    f.grid.setSelection([] {
        wb::ItemSelection s;
        s.add(20, 20);
        return s;
    }());
    int changes = 0;
    f.grid.onSelectionChanged([&] { ++changes; });
    // Right of the third column (which ends at 312) is empty space.
    f.ptr(PointerAction::Down, {350, 20});
    CHECK(f.grid.hasFocus());
    REQUIRE(f.grid.marquee());
    CHECK(f.grid.selection().empty());  // a plain marquee replaces the selection
    f.ptr(PointerAction::Move, {150, 200});
    REQUIRE(f.grid.marquee());
    CHECK(*f.grid.marquee() == wb::Rect{150, 20, 200, 180});
    // Columns 1 and 2 (112..208, 216..312), grid rows 0 and 1 (8..120, 128..240).
    CHECK(keysOf(f.grid.selection()) == std::vector<wb::ItemKey>{1, 2, 4, 5});
    f.ptr(PointerAction::Move, {150, 100});
    CHECK(keysOf(f.grid.selection()) == std::vector<wb::ItemKey>{1, 2});
    const int before = changes;
    f.ptr(PointerAction::Move, {151, 101});  // the same cells: no signal
    CHECK(changes == before);
    f.ptr(PointerAction::Up, {151, 101});
    CHECK_FALSE(f.grid.marquee());
    CHECK(keysOf(f.grid.selection()) == std::vector<wb::ItemKey>{1, 2});
    // A press on a cell selects it, as in any item view (no marquee).
    f.ptr(PointerAction::Down, {50, 50});
    CHECK_FALSE(f.grid.marquee());
    CHECK(keysOf(f.grid.selection()) == std::vector<wb::ItemKey>{0});
    f.ptr(PointerAction::Up, {50, 50});
    // Touch pans instead.
    f.ptr(PointerAction::Down, {350, 200}, {}, PointerType::Touch);
    CHECK_FALSE(f.grid.marquee());
    f.ptr(PointerAction::Move, {350, 100}, {}, PointerType::Touch);
    CHECK_FALSE(f.grid.marquee());
    CHECK(f.grid.scrollOffset().y == doctest::Approx(100));
    f.ptr(PointerAction::Up, {350, 100}, {}, PointerType::Touch);
    CHECK(keysOf(f.grid.selection()) == std::vector<wb::ItemKey>{0});
}

TEST_CASE("Primary marquee adds to the selection") {
    Fixture f;
    f.grid.setSelectionMode(wb::SelectionMode::Multi);
    f.grid.setSelection([] {
        wb::ItemSelection s;
        s.add(0, 0);
        s.add(9, 9);
        return s;
    }());
    f.ptr(PointerAction::Down, {350, 20}, {.ctrl = true});
    REQUIRE(f.grid.marquee());
    CHECK(keysOf(f.grid.selection()) == std::vector<wb::ItemKey>{0, 9});
    f.ptr(PointerAction::Move, {150, 100}, {.ctrl = true});
    CHECK(keysOf(f.grid.selection()) == std::vector<wb::ItemKey>{0, 1, 2, 9});
    f.ptr(PointerAction::Move, {350, 30}, {.ctrl = true});  // shrunk again: back to the base
    CHECK(keysOf(f.grid.selection()) == std::vector<wb::ItemKey>{0, 9});
    f.ptr(PointerAction::Up, {350, 30});
    CHECK_FALSE(f.grid.marquee());
}

TEST_CASE("a marquee past the bottom edge auto-scrolls") {
    Fixture f;
    f.grid.setSelectionMode(wb::SelectionMode::Multi);
    f.ptr(PointerAction::Down, {350, 20});
    f.ptr(PointerAction::Move, {150, 320});  // past the bottom edge: full speed
    CHECK(f.grid.scrollOffset().y == 0);
    for (int i = 0; i < 6; ++i) f.ctx.update(1.0 / 60);
    // 1200 units/s for 0.1 s.
    CHECK(f.grid.scrollOffset().y == doctest::Approx(120).epsilon(0.01));
    // The marquee kept its start on the content: it now reaches content y 440 (grid row 3).
    REQUIRE(f.grid.marquee());
    CHECK(f.grid.marquee()->y == doctest::Approx(20 - 120).epsilon(0.01));
    CHECK(keysOf(f.grid.selection()) == std::vector<wb::ItemKey>{1, 2, 4, 5, 7, 8, 10, 11});
    // Back inside, away from the edges: the scrolling stops.
    f.ptr(PointerAction::Move, {150, 150});
    const float y = f.grid.scrollOffset().y;
    for (int i = 0; i < 6; ++i) f.ctx.update(1.0 / 60);
    CHECK(f.grid.scrollOffset().y == y);
    CHECK_FALSE(f.ctx.timeUntilNextTimer());
    // Near the top edge: back toward the start, slower (12 units inside: half speed).
    f.ptr(PointerAction::Move, {150, 12});
    for (int i = 0; i < 6; ++i) f.ctx.update(1.0 / 60);
    CHECK(f.grid.scrollOffset().y == doctest::Approx(y - 60).epsilon(0.01));
    f.ptr(PointerAction::Up, {150, 12});
    CHECK_FALSE(f.grid.marquee());
    f.ctx.update(1.0 / 60);
    CHECK_FALSE(f.ctx.timeUntilNextTimer());
}

TEST_CASE("Escape cancels a marquee and restores the selection it started from") {
    Fixture f;
    f.grid.setSelectionMode(wb::SelectionMode::Multi);
    f.grid.setSelection([] {
        wb::ItemSelection s;
        s.add(20, 21);
        return s;
    }());
    SUBCASE("a plain marquee") {
        f.ptr(PointerAction::Down, {350, 20});
        f.ptr(PointerAction::Move, {150, 320});  // auto-scrolling too
        CHECK(f.ctx.timeUntilNextTimer());
        CHECK(keysOf(f.grid.selection()) == std::vector<wb::ItemKey>{1, 2, 4, 5, 7, 8});
    }
    SUBCASE("a Primary marquee") {
        f.ptr(PointerAction::Down, {350, 20}, {.ctrl = true});
        f.ptr(PointerAction::Move, {150, 100}, {.ctrl = true});
        CHECK(keysOf(f.grid.selection()) == std::vector<wb::ItemKey>{1, 2, 20, 21});
    }
    int changes = 0;
    f.grid.onSelectionChanged([&] { ++changes; });
    f.ctx.queueEvent(f.win.id(), wb::KeyEvent{wb::Key::Escape, true, true, {}});  // a repeat: ignored
    f.ctx.update(0);
    CHECK(f.grid.marquee());
    f.key(wb::Key::Escape);
    CHECK_FALSE(f.grid.marquee());
    CHECK(keysOf(f.grid.selection()) == std::vector<wb::ItemKey>{20, 21});
    CHECK(changes == 1);
    CHECK_FALSE(f.ctx.timeUntilNextTimer());
    // The rest of the drag changes nothing; the release is no click.
    f.ptr(PointerAction::Move, {150, 200});
    f.ptr(PointerAction::Up, {150, 200});
    CHECK(keysOf(f.grid.selection()) == std::vector<wb::ItemKey>{20, 21});
    // Without a marquee Escape is not the grid's.
    f.key(wb::Key::Escape);
    CHECK(keysOf(f.grid.selection()) == std::vector<wb::ItemKey>{20, 21});
}

TEST_CASE("auto-scroll keeps going while the pointer is held still near an edge") {
    Fixture f;
    f.grid.setSelectionMode(wb::SelectionMode::Multi);
    f.ptr(PointerAction::Down, {350, 20});
    f.ptr(PointerAction::Move, {150, 290});  // 10 inside the bottom edge, then held still
    for (int i = 0; i < 60; ++i) f.ctx.update(1.0 / 60);
    // depth 14 of 24: 700 units/s for one second, no further Move.
    CHECK(f.grid.scrollOffset().y == doctest::Approx(700).epsilon(0.01));
    CHECK(f.ctx.timeUntilNextTimer());
    f.ptr(PointerAction::Up, {150, 290});
    CHECK_FALSE(f.ctx.timeUntilNextTimer());
}

TEST_CASE("hiding the grid during a marquee ends it and its auto-scroll") {
    Fixture f;
    f.grid.setSelectionMode(wb::SelectionMode::Multi);
    f.ptr(PointerAction::Down, {350, 20});
    f.ptr(PointerAction::Move, {150, 320});
    CHECK(f.ctx.timeUntilNextTimer());
    f.grid.setVisible(false);
    CHECK_FALSE(f.grid.marquee());
    CHECK_FALSE(f.ctx.timeUntilNextTimer());
    for (int i = 0; i < 3; ++i) f.ctx.update(1.0 / 60);
    CHECK(f.grid.scrollOffset().y == 0);
}

TEST_CASE("removing the grid during a marquee is safe") {
    SUBCASE("from outside a handler") {
        Fixture f;
        f.grid.setSelectionMode(wb::SelectionMode::Multi);
        f.ptr(PointerAction::Down, {350, 20});
        f.ptr(PointerAction::Move, {150, 320});
        CHECK(f.ctx.timeUntilNextTimer());
        f.grid.remove();
        CHECK(f.win.root().children().empty());
        CHECK_FALSE(f.ctx.timeUntilNextTimer());
        for (int i = 0; i < 3; ++i) f.ctx.update(1.0 / 60);
        f.ptr(PointerAction::Move, {150, 330});
        f.ptr(PointerAction::Up, {150, 330});
        CHECK(f.win.root().children().empty());
    }
    SUBCASE("from a selectionChanged handler during an auto-scroll step") {
        Fixture f;
        f.grid.setSelectionMode(wb::SelectionMode::Multi);
        f.ptr(PointerAction::Down, {350, 20});
        f.ptr(PointerAction::Move, {150, 320});
        GridView* g = &f.grid;
        f.grid.onSelectionChanged([g] { g->remove(); });
        for (int i = 0; i < 6; ++i) f.ctx.update(1.0 / 60);
        CHECK(f.win.root().children().empty());
        CHECK_FALSE(f.ctx.timeUntilNextTimer());
        f.ptr(PointerAction::Up, {150, 330});
        CHECK(f.win.root().children().empty());
    }
}

TEST_CASE("GridView fluent helpers return the grid") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{400, 300}});
    int n = 0;
    GridView& g = win.root()
                      .add<GridView>()
                      .setModel(std::make_shared<CellModel>(10))
                      .setCellSize({64, 80})
                      .setCellSpacing(4)
                      .setSelectionMode(wb::SelectionMode::Multi)
                      .setTooltip("grid")
                      .onSelectionChanged([&] { ++n; })
                      .onCurrentChanged([&](std::optional<wb::ItemKey>) { ++n; })
                      .onActivated([&](wb::ItemKey) { ++n; })
                      .onScrolled([&](wb::Vec2) { ++n; })
                      .scrollToIndex(3)
                      .setKeyboardScroll(wb::KeyboardScroll::Auto)
                      .setDirections(false, true)
                      .clearSelection();
    CHECK(g.cellSpacing() == 4);
    CHECK(g.model()->rowCount() == 10);
    ctx.update(0);
    CHECK(g.columns() == 5);  // (400 - 16 + 4) / 68
}

TEST_CASE("the columns follow the viewport width when the grid also scrolls horizontally") {
    Fixture f;
    f.grid.setDirections(true, true);
    f.ctx.update(0);
    CHECK(f.grid.columns() == 3);
    CHECK(f.grid.contentSize().w == doctest::Approx(400));
    CHECK(f.grid.contentSize().h == doctest::Approx(8 + 334 * 120 - 8 + 8));
    const wb::Rect r = f.grid.itemRect(4);
    CHECK(r.x == doctest::Approx(8 + 104));
    CHECK(r.y == doctest::Approx(8 + 120));
    // The measure (an infinite width) agrees with the arrange.
    CHECK(f.grid.measure({400, 300}).h == doctest::Approx(300));
    f.win.resize({300, 300});
    f.ctx.update(0);
    CHECK(f.grid.columns() == 2);
    CHECK(f.grid.contentSize().h == doctest::Approx(8 + 500 * 120 - 8 + 8));
    CHECK(f.grid.scrollOffset().x == 0);
}

TEST_CASE("a user scroll drops a pending scrollToIndex") {
    SUBCASE("autoScroll") {
        Fixture f;
        f.grid.scrollToIndex(600);
        CHECK(f.grid.autoScroll({200, 299}, 0.1f));  // past the bottom margin: +120 * (23 / 24)
        f.ctx.update(0);
        CHECK(f.grid.scrollOffset().y == doctest::Approx(115));
    }
    SUBCASE("the wheel") {
        Fixture f;
        f.grid.scrollToIndex(600);
        f.ctx.queueEvent(f.win.id(), wb::ScrollEvent{{200, 150}, {0, -1}});
        f.ctx.update(0);
        CHECK(f.grid.scrollOffset().y == doctest::Approx(wb::ScrollArea::kWheelStep));
    }
    SUBCASE("without one the reveal applies") {
        Fixture f;
        f.grid.scrollToIndex(600);
        f.ctx.update(0);
        CHECK(f.grid.scrollOffset().y > 1000);
    }
}

TEST_CASE("an auto-scroll step integrates at most 0.1 s after a stalled frame") {
    Fixture f;
    f.grid.setSelectionMode(wb::SelectionMode::Multi);
    f.ptr(PointerAction::Down, {350, 20});
    f.ptr(PointerAction::Move, {150, 320});  // past the edge: 1200 units/s
    f.ctx.update(2.0);
    CHECK(f.grid.scrollOffset().y == doctest::Approx(120));
    f.ctx.update(1.0 / 60);
    CHECK(f.grid.scrollOffset().y == doctest::Approx(140));
    f.ptr(PointerAction::Up, {150, 320});
}

TEST_CASE("a second pointer does not start or end a running marquee") {
    Fixture f;
    f.grid.setSelectionMode(wb::SelectionMode::Multi);
    f.ptr(PointerAction::Down, {350, 20});
    f.ptr(PointerAction::Move, {150, 100});
    REQUIRE(f.grid.marquee());
    const wb::Rect r = *f.grid.marquee();
    // A pen pressing empty space elsewhere.
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Pen, {350, 250}, 0, 7});
    f.ctx.update(0);
    REQUIRE(f.grid.marquee());
    CHECK(*f.grid.marquee() == r);
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Up, PointerType::Pen, {350, 250}, 0, 7});
    f.ctx.update(0);
    // The mouse still drives it.
    f.ptr(PointerAction::Move, {150, 200});
    REQUIRE(f.grid.marquee());
    CHECK(keysOf(f.grid.selection()) == std::vector<wb::ItemKey>{1, 2, 4, 5});
    f.ptr(PointerAction::Up, {150, 200});
    CHECK_FALSE(f.grid.marquee());
}

TEST_CASE("PageDown into a partial last row keeps the column or goes to the last cell") {
    Fixture f(20);  // the last grid row holds 18 and 19
    f.grid.focus();
    REQUIRE(f.grid.setCurrent(12));
    f.key(wb::Key::PageDown);
    CHECK(f.grid.currentIndex() == std::optional<std::size_t>{18});
    REQUIRE(f.grid.setCurrent(13));
    f.key(wb::Key::PageDown);
    CHECK(f.grid.currentIndex() == std::optional<std::size_t>{19});
    REQUIRE(f.grid.setCurrent(14));
    f.key(wb::Key::PageDown);
    CHECK(f.grid.currentIndex() == std::optional<std::size_t>{19});
}

TEST_CASE("setCellSize without a current cell keeps the first visible row at the top") {
    Fixture f;
    f.grid.setScrollOffset({0, 8 + 10 * 120});  // cell 30 starts the first visible row
    f.ctx.update(0);
    REQUIRE_FALSE(f.grid.currentIndex());
    f.grid.setCellSize({150, 150});
    f.ctx.update(0);
    CHECK(f.grid.columns() == 2);
    CHECK(f.grid.scrollOffset().y == doctest::Approx(8 + 15 * 158));
    CHECK(f.grid.itemRect(30).y == doctest::Approx(f.grid.bounds().y));
}

TEST_CASE("a pointer Cancel ends a marquee and keeps its selection") {
    Fixture f;
    f.grid.setSelectionMode(wb::SelectionMode::Multi);
    f.ptr(PointerAction::Down, {350, 20});
    f.ptr(PointerAction::Move, {150, 320});
    CHECK(f.ctx.timeUntilNextTimer());
    f.ptr(PointerAction::Cancel, {150, 320});
    CHECK_FALSE(f.grid.marquee());
    CHECK_FALSE(f.ctx.timeUntilNextTimer());
    CHECK(keysOf(f.grid.selection()) == std::vector<wb::ItemKey>{1, 2, 4, 5, 7, 8});
}

TEST_CASE("a press on empty space in Single mode draws no marquee") {
    Fixture f;
    REQUIRE(f.grid.selectionMode() == wb::SelectionMode::Single);
    f.grid.setSelection([] {
        wb::ItemSelection s;
        s.add(5, 5);
        return s;
    }());
    f.ptr(PointerAction::Down, {350, 20});
    CHECK_FALSE(f.grid.marquee());
    f.ptr(PointerAction::Move, {150, 200});
    CHECK_FALSE(f.grid.marquee());
    f.ptr(PointerAction::Up, {150, 200});
    CHECK(keysOf(f.grid.selection()) == std::vector<wb::ItemKey>{5});
}

// ---- Disabled cells ----

namespace {

struct OffCells : CellModel {
    std::vector<std::size_t> off;
    mutable std::size_t asked = 0;
    OffCells(std::size_t n, std::vector<std::size_t> disabled) : CellModel(n), off(std::move(disabled)) {}
    bool enabled(std::size_t row) const override {
        ++asked;
        return std::find(off.begin(), off.end(), row) == off.end();
    }
};

}  // namespace

TEST_CASE("arrows in a grid pass over disabled cells, up and down in their column") {
    // 0 1 2 / 3 4 5 / 6 7 8 / 9 10 11
    Fixture f(0);
    auto cells = std::make_shared<OffCells>(12, std::vector<std::size_t>{4, 5, 11});
    f.grid.setModel(cells);
    f.ctx.update(0);
    f.grid.focus();
    const auto cur = [&] { return f.grid.currentIndex().value_or(99); };
    f.grid.setCurrent(1);
    f.key(wb::Key::Down);
    CHECK(cur() == 7);
    f.key(wb::Key::Up);
    CHECK(cur() == 1);
    f.grid.setCurrent(3);
    f.key(wb::Key::Right);
    CHECK(cur() == 6);
    f.key(wb::Key::Left);
    CHECK(cur() == 3);
    f.grid.setCurrent(8);
    f.key(wb::Key::Down);  // nothing below in the column, nor after it: stays
    CHECK(cur() == 8);
    f.key(wb::Key::End);
    CHECK(cur() == 10);
    f.key(wb::Key::Home);
    CHECK(cur() == 0);
}

TEST_CASE("arrows in a right-to-left grid pass over disabled cells") {
    Fixture f(0);
    f.win.root().setLayoutDirection(wb::LayoutDirection::RightToLeft);
    f.grid.setModel(std::make_shared<OffCells>(6, std::vector<std::size_t>{1}));
    f.ctx.update(0);
    f.grid.focus();
    f.grid.setCurrent(0);
    f.key(wb::Key::Left);
    CHECK(f.grid.currentIndex() == std::optional<std::size_t>{2});
    f.key(wb::Key::Right);
    CHECK(f.grid.currentIndex() == std::optional<std::size_t>{0});
}

TEST_CASE("a marquee and a press leave disabled cells out") {
    Fixture f(0);
    auto cells = std::make_shared<OffCells>(9, std::vector<std::size_t>{1, 3});
    f.grid.setSelectionMode(wb::SelectionMode::Multi);
    f.grid.setModel(cells);
    f.ctx.update(0);
    REQUIRE(f.grid.itemAt(1));
    CHECK(f.grid.itemAt(1)->state().has(wb::WidgetState::Disabled));
    const wb::Rect b = f.grid.bounds();
    f.ptr(PointerAction::Down, {b.x + 390, b.y + 2});  // right of the cells
    f.ptr(PointerAction::Move, {b.x + 10, b.y + 150});
    REQUIRE(f.grid.marquee());
    CHECK(keysOf(f.grid.selection()) == std::vector<wb::ItemKey>{0, 2, 4, 5});
    const std::size_t asked = cells->asked;
    f.ptr(PointerAction::Move, {b.x + 12, b.y + 152});
    CHECK(cells->asked == asked);  // once per cell
    f.ptr(PointerAction::Up, {b.x + 12, b.y + 152});
    // A press on a disabled cell starts none and clears nothing.
    const wb::Rect r = f.grid.itemRect(1);
    f.ptr(PointerAction::Down, {r.x + 20, r.y + 20});
    f.ptr(PointerAction::Move, {r.x + 20, r.y + 160});
    CHECK_FALSE(f.grid.marquee());
    f.ptr(PointerAction::Up, {r.x + 20, r.y + 160});
    CHECK(keysOf(f.grid.selection()) == std::vector<wb::ItemKey>{0, 2, 4, 5});
}

TEST_CASE("row keys in a grid whose last row is partial and ends in a disabled cell") {
    // 0 1 2 / 3 4 5 / 6 7 8 / 9 10 (right to left each row the other way round)
    for (const bool mirrored : {false, true}) {
        CAPTURE(mirrored);
        Fixture f(0);
        if (mirrored) f.win.root().setLayoutDirection(wb::LayoutDirection::RightToLeft);
        auto cells = std::make_shared<OffCells>(11, std::vector<std::size_t>{10});
        f.grid.setModel(cells);
        f.ctx.update(0);
        REQUIRE(f.grid.columns() == 3);
        f.grid.focus();
        const auto cur = [&] { return f.grid.currentIndex().value_or(99); };
        for (const wb::Key down : {wb::Key::Down, wb::Key::PageDown}) {
            f.grid.setCurrent(8);
            f.key(down);
            CHECK(cur() == 9);
            f.key(down);  // the last row: stays
            CHECK(cur() == 9);
        }
        f.key(wb::Key::Up);
        CHECK(cur() == 6);
        f.grid.setCurrent(9);
        f.key(wb::Key::PageUp);
        CHECK(cur() % 3 == 0);
        CHECK(cur() < 9);
        // From the cell above the disabled one: its column has no other, so it stays.
        f.grid.setCurrent(7);
        f.key(wb::Key::Down);
        CHECK(cur() == 7);
        // No enabled cell in the last row.
        cells->off = {9, 10};
        cells->rowsChanged.emit(9, 2);
        f.ctx.update(0);
        for (const wb::Key down : {wb::Key::Down, wb::Key::PageDown}) {
            f.grid.setCurrent(8);
            f.key(down);
            CHECK(cur() == 8);
        }
    }
}
