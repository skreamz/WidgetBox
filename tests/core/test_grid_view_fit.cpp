// GridView's min cell width (cells that fill the row) and its height-for-width function.
#include <doctest/doctest.h>

#include <cmath>
#include <limits>
#include <memory>
#include <optional>
#include <string>

#include "widgetbox/context.hpp"
#include "widgetbox/grid_view.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/scale_preset.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/text_scale.hpp"
#include "widgetbox/theme.hpp"

namespace {

using wb::GridView;

struct Cells : wb::ListModel {
    std::size_t rows;
    explicit Cells(std::size_t n) : rows(n) {}
    std::size_t rowCount() const override { return rows; }
    std::string text(std::size_t row, std::size_t) const override { return "Cell " + std::to_string(row); }
};

// A 600 x 400 window filled by an unpadded GridView, spacing 10.
struct Fit {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{600, 400}});
    GridView& grid = win.root().add<GridView>();

    explicit Fit(std::size_t cells = 100, float padding = 0) {
        grid.setStylePatch(wb::StylePatch{.padding = wb::Insets::all(padding)});
        grid.setCellSpacing(10);
        grid.setModel(std::make_shared<Cells>(cells));
    }
};

}  // namespace

TEST_CASE("min cell width fills the row exactly") {
    Fit f;
    f.grid.setMinCellWidth(140);
    f.ctx.update(0);
    CHECK(f.grid.minCellWidth() == 140);
    // (600 + 10) / (140 + 10) gives 4 columns; (600 - 3 * 10) / 4 = 142.5.
    CHECK(f.grid.columns() == 4);
    CHECK(f.grid.cellBox().w == doctest::Approx(142.5f));
    CHECK(f.grid.cellBox().h == doctest::Approx(112));  // cellSize().h without a function
    const wb::Rect b = f.grid.bounds();
    const wb::Rect r3 = f.grid.itemRect(3);
    CHECK(r3.x + r3.w == doctest::Approx(b.x + 600));
    CHECK(f.grid.itemRect(1).x == doctest::Approx(b.x + 152.5));
    CHECK(f.grid.itemRect(4).y == doctest::Approx(b.y + 122));  // the next row
    REQUIRE(f.grid.itemAt(0));
    CHECK(f.grid.itemAt(0)->bounds().w == doctest::Approx(142.5f));
    // The widened part of cell 0 belongs to it.
    CHECK(f.grid.indexAt({b.x + 141, b.y + 10}) == std::optional<std::size_t>{0});
}

TEST_CASE("height follows the width function") {
    Fit f;
    f.grid.setMinCellWidth(140);
    f.grid.setCellHeightForWidth([](float w) { return w + 20; });
    f.ctx.update(0);
    CHECK(f.grid.cellBox().w == doctest::Approx(142.5f));
    CHECK(f.grid.cellBox().h == doctest::Approx(162.5f));
    const wb::Rect b = f.grid.bounds();
    CHECK(f.grid.itemRect(4).y == doctest::Approx(b.y + 172.5));
    CHECK(f.grid.itemRect(4).h == doctest::Approx(162.5f));
    // 25 rows of 172.5, less the last spacing.
    CHECK(f.grid.contentSize().h == doctest::Approx(25 * 172.5 - 10));
}

TEST_CASE("a min width wider than the view gives one full-width column") {
    Fit f;
    f.grid.setMinCellWidth(1000);
    f.ctx.update(0);
    CHECK(f.grid.columns() == 1);
    CHECK(f.grid.cellBox().w == doctest::Approx(600));
    const wb::Rect r = f.grid.itemRect(0);
    CHECK(r.x == doctest::Approx(f.grid.bounds().x));
    CHECK(r.w == doctest::Approx(600));
}

TEST_CASE("a zero-width view does not crash and has one column") {
    Fit f;
    f.grid.setMinCellWidth(140);
    f.grid.setCellHeightForWidth([](float w) { return w * 2; });
    f.win.resize({0, 400});
    f.ctx.update(0);
    CHECK(f.grid.columns() == 1);
    CHECK(f.grid.cellBox().w >= 1);
    CHECK(f.grid.cellBox().h >= 1);
    CHECK(std::isfinite(f.grid.contentSize().h));
    f.win.resize({600, 400});
    f.ctx.update(0);
    CHECK(f.grid.columns() == 4);
}

TEST_CASE("a height function returning 0, negative or NaN gives at least 1") {
    Fit f;
    f.grid.setMinCellWidth(140);
    for (const float h : {0.f, -50.f, std::numeric_limits<float>::quiet_NaN(),
                          std::numeric_limits<float>::infinity()}) {
        CAPTURE(h);
        f.grid.setCellHeightForWidth([h](float) { return h; });
        f.ctx.update(0);
        CHECK(f.grid.cellBox().h == 1);
        CHECK(f.grid.itemRect(4).y == doctest::Approx(f.grid.bounds().y + 11));
    }
}

TEST_CASE("min width 0 keeps the fixed cell size") {
    Fit f;
    f.grid.setCellSize({96, 80});
    f.grid.setMinCellWidth(140);
    f.ctx.update(0);
    CHECK(f.grid.columns() == 4);
    f.grid.setMinCellWidth(0);
    f.ctx.update(0);
    CHECK(f.grid.minCellWidth() == 0);
    // (600 + 10) / (96 + 10) gives 5 columns of 96, the leftover at the right.
    CHECK(f.grid.columns() == 5);
    CHECK(f.grid.cellBox() == wb::Size{96, 80});
    CHECK(f.grid.itemRect(1).x == doctest::Approx(f.grid.bounds().x + 106));
    CHECK(f.grid.itemRect(1).w == doctest::Approx(96));
    // Negative and non-finite count as 0 as well.
    f.grid.setMinCellWidth(-5);
    CHECK(f.grid.minCellWidth() == 0);
    f.grid.setMinCellWidth(std::numeric_limits<float>::quiet_NaN());
    CHECK(f.grid.minCellWidth() == 0);
    // The height function applies to the fixed width too.
    f.grid.setCellHeightForWidth([](float w) { return w / 2; });
    f.ctx.update(0);
    CHECK(f.grid.cellBox() == wb::Size{96, 48});
}

TEST_CASE("the first visible row stays at the top when the column count changes") {
    Fit f(1000);
    f.grid.setMinCellWidth(140);
    f.grid.setCellHeightForWidth([](float w) { return w + 20; });
    f.ctx.update(0);
    f.grid.setScrollOffset({0, 10 * 172.5f});  // cell 40 starts the first visible row
    f.ctx.update(0);
    REQUIRE(f.grid.itemRect(40).y == doctest::Approx(f.grid.bounds().y));
    // 450 wide: (450 + 10) / 150 gives 3 columns of (450 - 20) / 3, cell 40 in row 13.
    f.win.resize({450, 400});
    f.ctx.update(0);
    CHECK(f.grid.columns() == 3);
    const float w = (450.f - 20.f) / 3.f;
    CHECK(f.grid.cellBox().w == doctest::Approx(w));
    CHECK(f.grid.scrollOffset().y == doctest::Approx(13 * (w + 30)));
    CHECK(f.grid.itemRect(40).y == doctest::Approx(f.grid.bounds().y).epsilon(1e-4));
    // And back: the first visible cell is now 39 (row 13 starts with it), in row 9 of 4 columns.
    f.win.resize({600, 400});
    f.ctx.update(0);
    CHECK(f.grid.columns() == 4);
    CHECK(f.grid.scrollOffset().y == doctest::Approx(9 * 172.5));
    CHECK(f.grid.itemRect(39).y == doctest::Approx(f.grid.bounds().y).epsilon(1e-4));
}

TEST_CASE("setMinCellWidth and setCellHeightForWidth relayout") {
    Fit f;
    f.ctx.update(0);
    REQUIRE(f.grid.columns() == 5);  // the default 96-wide cells
    CHECK(f.grid.cellBox() == wb::Size{96, 112});
    f.grid.setMinCellWidth(140);
    f.ctx.update(0);
    CHECK(f.grid.columns() == 4);
    CHECK(f.grid.cellBox().w == doctest::Approx(142.5f));
    f.grid.setCellHeightForWidth([](float w) { return w; });
    f.ctx.update(0);
    CHECK(f.grid.cellBox().h == doctest::Approx(142.5f));
    REQUIRE(f.grid.itemAt(0));
    CHECK(f.grid.itemAt(0)->bounds().h == doctest::Approx(142.5f));
    f.grid.setCellHeightForWidth({});  // back to cellSize().h
    f.ctx.update(0);
    CHECK(f.grid.cellBox().h == doctest::Approx(112));
    // Fluent.
    GridView& same = f.grid.setMinCellWidth(200).setCellHeightForWidth([](float w) { return w; });
    CHECK(&same == &f.grid);
}

TEST_CASE("padding and a Stable gutter narrow the width the columns fill") {
    Fit f(100, 20);
    f.grid.setMinCellWidth(140);
    f.grid.setScrollbarGutter(wb::ScrollbarGutter::Stable);
    f.ctx.update(0);
    // 600 less the gutter's 10 and 2 * 20 padding: 550; (550 + 10) / 150 gives 3 columns.
    CHECK(f.grid.columns() == 3);
    const float w = (550.f - 20.f) / 3.f;
    CHECK(f.grid.cellBox().w == doctest::Approx(w));
    const wb::Rect b = f.grid.bounds();
    CHECK(f.grid.itemRect(0).x == doctest::Approx(b.x + 20));
    const wb::Rect r2 = f.grid.itemRect(2);
    CHECK(r2.x + r2.w == doctest::Approx(b.x + 570));
}

TEST_CASE("a marquee selects by the widened cells") {
    Fit f;
    f.grid.setMinCellWidth(140);
    f.grid.setSelectionMode(wb::SelectionMode::Multi);
    f.ctx.update(0);
    const wb::Rect b = f.grid.bounds();
    auto ptr = [&](wb::PointerAction a, wb::Vec2 p) {
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{a, wb::PointerType::Mouse, p, 0, 0, 0, {}});
        f.ctx.update(0);
    };
    // From the spacing after cell 0 (142.5 to 152.5) into cell 0's widened part (past 96 and
    // 140) in the next row: cells 0 and 4.
    ptr(wb::PointerAction::Down, {b.x + 147, b.y + 5});
    ptr(wb::PointerAction::Move, {b.x + 141, b.y + 130});
    ptr(wb::PointerAction::Up, {b.x + 141, b.y + 130});
    const wb::ItemSelection& s = f.grid.selection();
    CHECK(s.contains(0));
    CHECK(s.contains(4));
    CHECK_FALSE(s.contains(1));
    CHECK_FALSE(s.contains(5));
}

TEST_CASE("the height function is asked again after a theme, scale preset or text scale change") {
    Fit f;
    f.grid.setMinCellWidth(140);
    float caption = 20;  // stands for a caption line measured with the theme's fonts
    int calls = 0;
    f.grid.setCellHeightForWidth([&](float w) {
        ++calls;
        return w + caption;
    });
    f.ctx.update(0);
    REQUIRE(f.grid.cellBox().h == doctest::Approx(162.5f));
    // The width is unchanged in each case: only the captured state moves.
    SUBCASE("theme") {
        caption = 30;
        f.ctx.setTheme(wb::themes::light());
        f.ctx.update(0);
        CHECK(f.grid.cellBox().h == doctest::Approx(172.5f));
        CHECK(f.grid.itemRect(4).y == doctest::Approx(f.grid.bounds().y + 182.5));
    }
    SUBCASE("theme, the state changing in the Context's signal") {
        f.ctx.themeChanged.connect([&] { caption = 40; });
        f.ctx.setTheme(wb::themes::light());
        f.ctx.update(0);
        CHECK(f.grid.cellBox().h == doctest::Approx(182.5f));
    }
    SUBCASE("scale preset") {
        caption = 30;
        wb::ScalePreset big = wb::presets::desktop();
        big.name = "big text";
        big.fontScale = 1.5f;
        f.ctx.setScalePreset(big);
        f.ctx.update(0);
        CHECK(f.grid.cellBox().w == doctest::Approx(142.5f));
        CHECK(f.grid.cellBox().h == doctest::Approx(172.5f));
    }
    SUBCASE("system text scale") {
        f.ctx.setTextScaleSettings({.followSystem = true, .maxScale = 2});
        f.ctx.update(0);
        caption = 30;
        f.ctx.setSystemTextScale(1.5f);
        f.ctx.update(0);
        CHECK(f.grid.cellBox().h == doctest::Approx(172.5f));
    }
    SUBCASE("an update that lays nothing out calls nothing") {
        const int before = calls;
        f.ctx.update(0);
        CHECK(calls == before);
    }
}

TEST_CASE("one layout pass asks the height function once per cell width") {
    Fit f;
    f.grid.setMinCellWidth(140);
    int calls = 0;
    f.grid.setCellHeightForWidth([&](float w) {
        ++calls;
        return w;
    });
    f.ctx.update(0);
    CHECK(calls >= 1);
    CHECK(calls <= 2);  // at most the measure's width and the arrange's
    // Clearing an already empty function does nothing.
    GridView& g = f.grid.setCellHeightForWidth({}).setCellHeightForWidth({});
    CHECK(&g == &f.grid);
}

TEST_CASE("a min cell width function is asked in each layout and after a theme, scale or text scale change") {
    Fit f;
    float minimum = 140;  // stands for the widest caption measured with the theme's fonts
    f.grid.setMinCellWidthFor([&] { return minimum; });
    CHECK(f.grid.minCellWidth() == 0);  // not asked before a layout
    f.ctx.update(0);
    CHECK(f.grid.minCellWidth() == 140);
    CHECK(f.grid.columns() == 4);
    CHECK(f.grid.cellBox().w == doctest::Approx(142.5f));
    SUBCASE("theme") {
        minimum = 190;
        f.ctx.setTheme(wb::themes::light());
        f.ctx.update(0);
        // (600 + 10) / (190 + 10) gives 3 columns; (600 - 20) / 3.
        CHECK(f.grid.minCellWidth() == 190);
        CHECK(f.grid.columns() == 3);
        CHECK(f.grid.cellBox().w == doctest::Approx(580.f / 3.f));
    }
    SUBCASE("scale preset") {
        minimum = 190;
        wb::ScalePreset big = wb::presets::desktop();
        big.name = "big text";
        big.fontScale = 1.5f;
        f.ctx.setScalePreset(big);
        f.ctx.update(0);
        CHECK(f.grid.columns() == 3);
    }
    SUBCASE("system text scale") {
        f.ctx.setTextScaleSettings({.followSystem = true, .maxScale = 2});
        f.ctx.update(0);
        minimum = 190;
        f.ctx.setSystemTextScale(1.5f);
        f.ctx.update(0);
        CHECK(f.grid.columns() == 3);
    }
    SUBCASE("a resize") {
        minimum = 290;
        f.win.resize({900, 400});
        f.ctx.update(0);
        // (900 + 10) / (290 + 10) gives 3 columns.
        CHECK(f.grid.columns() == 3);
    }
}

TEST_CASE("setMinCellWidth and setMinCellWidthFor replace each other") {
    Fit f;
    f.grid.setMinCellWidth(140);
    f.grid.setMinCellWidthFor([] { return 290.f; });
    f.ctx.update(0);
    CHECK(f.grid.minCellWidth() == 290);
    CHECK(f.grid.columns() == 2);
    SUBCASE("an empty function goes back to the number") {
        f.grid.setMinCellWidthFor({});
        f.ctx.update(0);
        CHECK(f.grid.minCellWidth() == 140);
        CHECK(f.grid.columns() == 4);
    }
    SUBCASE("a number replaces the function") {
        f.grid.setMinCellWidth(190);
        f.ctx.update(0);
        CHECK(f.grid.minCellWidth() == 190);
        CHECK(f.grid.columns() == 3);
        f.grid.setMinCellWidthFor({});  // no function left: nothing changes
        f.ctx.update(0);
        CHECK(f.grid.minCellWidth() == 190);
    }
    SUBCASE("a function's result is cleaned as the number is") {
        f.grid.setMinCellWidthFor([] { return std::numeric_limits<float>::quiet_NaN(); });
        f.ctx.update(0);
        CHECK(f.grid.minCellWidth() == 0);
        CHECK(f.grid.cellBox().w == doctest::Approx(96));  // cellSize().w
        f.grid.setMinCellWidthFor([] { return 0.5f; });
        f.ctx.update(0);
        CHECK(f.grid.minCellWidth() == 1);
    }
}
