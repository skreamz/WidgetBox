#include <doctest/doctest.h>

#include <limits>
#include <memory>
#include <string>

#include "widgetbox/context.hpp"
#include "widgetbox/grid_view.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/table_view.hpp"
#include "widgetbox/tree_view.hpp"
#include "widgetbox/scale_preset.hpp"

namespace {

constexpr float kInf = std::numeric_limits<float>::infinity();

struct Rows : wb::ListModel {
    std::size_t rows = 0;
    explicit Rows(std::size_t n) : rows(n) {}
    std::size_t rowCount() const override { return rows; }
    std::string text(std::size_t row, std::size_t) const override { return "Row " + std::to_string(row); }
};

wb::TableColumn col(std::string title, float width) {
    wb::TableColumn c;
    c.title = std::move(title);
    c.width = width;
    return c;
}

}  // namespace

TEST_CASE("a ListView with 6 visible rows measures 6 rows") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 600}});
    auto& column = w.root().add<wb::Column>();
    auto& list = column.add<wb::ListView>();
    list.setModel(std::make_shared<Rows>(100));
    CHECK(list.visibleRows() == 0.f);
    CHECK(&list.setVisibleRows(6) == &list);
    CHECK(list.visibleRows() == 6.f);
    ctx.update(0);
    const float rh = list.rowHeight();
    REQUIRE(rh > 0.f);
    CHECK(list.measure({300, kInf}).h == doctest::Approx(6 * rh));
    CHECK(list.bounds().h == doctest::Approx(6 * rh));

    SUBCASE("a larger font scale raises it") {
        wb::ScalePreset big = wb::presets::desktop();
        big.name = "big text";
        big.fontScale = 1.5f;
        ctx.setScalePreset(big);
        ctx.update(0);
        const float bigRh = list.rowHeight();
        CHECK(bigRh > rh);
        CHECK(list.bounds().h == doctest::Approx(6 * bigRh));
    }
    SUBCASE("fractional rows") {
        list.setVisibleRows(2.5f);
        ctx.update(0);
        CHECK(list.bounds().h == doctest::Approx(2.5f * rh));
    }
    SUBCASE("a view with fewer rows still measures the visible rows") {
        list.setModel(std::make_shared<Rows>(2));
        ctx.update(0);
        CHECK(list.bounds().h == doctest::Approx(6 * rh));
    }
    SUBCASE("a layout can still give it more room") {
        list.layout().stretch = 1;
        ctx.update(0);
        CHECK(list.bounds().h == doctest::Approx(600));
    }
    SUBCASE("0 and non-finite or negative values restore the content's measure") {
        list.setVisibleRows(-3);
        CHECK(list.visibleRows() == 0.f);
        list.setVisibleRows(std::numeric_limits<float>::quiet_NaN());
        CHECK(list.visibleRows() == 0.f);
        list.setVisibleRows(0);
        ctx.update(0);
        CHECK(list.measure({300, kInf}).h == doctest::Approx(100 * rh));
    }
}

TEST_CASE("visible rows 0 keeps the content's measure") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 600}});
    auto& list = w.root().add<wb::ListView>();
    list.setModel(std::make_shared<Rows>(3));
    ctx.update(0);
    CHECK(list.measure({300, kInf}).h == doctest::Approx(3 * list.rowHeight()));
}

TEST_CASE("a Stable gutter adds its room below the visible rows of a horizontally scrolling view") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 600}});
    auto& list = w.root().add<wb::ListView>();
    list.setModel(std::make_shared<Rows>(100));
    list.setDirections(true, true);
    list.setScrollbarGutter(wb::ScrollbarGutter::Stable);
    list.setVisibleRows(4);
    ctx.update(0);
    CHECK(list.measure({300, kInf}).h == doctest::Approx(4 * list.rowHeight() + wb::ScrollArea::kGutterSize));
}

TEST_CASE("a TableView's visible rows include its header") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 600}});
    auto& table = w.root().add<wb::TableView>();
    table.setColumns({col("Name", 100), col("Size", 120)});
    table.setModel(std::make_shared<Rows>(100));
    CHECK(&table.setVisibleRows(6) == &table);
    CHECK(table.visibleRows() == 6.f);
    CHECK(table.body().visibleRows() == 6.f);
    ctx.update(0);
    const float header = table.header().measure({400, kInf}).h;
    REQUIRE(header > 0.f);
    CHECK(table.measure({400, kInf}).h == doctest::Approx(header + 6 * table.body().rowHeight()));
}

TEST_CASE("a GridView's visible rows count rows of cells with the spacing and padding") {
    // Default cells 96 x 112, spacing 8, padding 8.
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 600}});
    auto& grid = w.root().add<wb::GridView>();
    grid.setModel(std::make_shared<Rows>(100));
    CHECK(&grid.setVisibleRows(2) == &grid);
    ctx.update(0);
    CHECK(grid.measure({400, kInf}).h == doctest::Approx(8 + 2 * 112 + 8 + 8));
    SUBCASE("fractional rows show part of the next row after its gap") {
        grid.setVisibleRows(2.5f);
        CHECK(grid.measure({400, kInf}).h == doctest::Approx(8 + 2.5 * 112 + 2 * 8 + 8));
    }
    SUBCASE("a height function sizes the rows") {
        grid.setCellHeightForWidth([](float) { return 50.f; });
        ctx.update(0);
        CHECK(grid.measure({400, kInf}).h == doctest::Approx(8 + 2 * 50 + 8 + 8));
    }
}

TEST_CASE("visible rows with minContent keep their rows in a crowded Column") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 100}});
    auto& column = w.root().add<wb::Column>();
    auto& list = column.add<wb::ListView>();
    list.setModel(std::make_shared<Rows>(100));
    list.setVisibleRows(4);
    list.layout().minContent = true;
    auto& big = column.add<wb::Column>();
    big.layout().preferred = wb::Size{10, 500};
    ctx.update(0);
    const float rh = list.rowHeight();
    REQUIRE(rh > 0.f);
    // Measured at less height than the rows need, the view still reports the rows.
    CHECK(list.measure({300, 50}).h == doctest::Approx(4 * rh));
    CHECK(list.bounds().h == doctest::Approx(4 * rh));
    CHECK(big.bounds().y == doctest::Approx(4 * rh));
    SUBCASE("without minContent the view takes its share of the shrink") {
        list.layout().minContent = false;
        ctx.update(0);
        CHECK(list.bounds().h < 4 * rh);
    }
}

TEST_CASE("a GridView's visible-rows measure asks the height function afresh after a font scale change") {
    // Default spacing 8, padding 8. No themeChanged: only the scale preset changes.
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 600}});
    auto& column = w.root().add<wb::Column>();
    auto& grid = column.add<wb::GridView>();
    grid.setModel(std::make_shared<Rows>(100));
    grid.setVisibleRows(2);
    grid.setCellHeightForWidth([&ctx](float) { return 50.f * ctx.scalePreset().fontScale; });
    ctx.update(0);
    CHECK(grid.measure({400, kInf}).h == doctest::Approx(8 + 2 * 50 + 8 + 8));
    wb::ScalePreset big = wb::presets::desktop();
    big.name = "big text";
    big.fontScale = 2.f;
    ctx.setScalePreset(big);
    CHECK(grid.measure({400, kInf}).h == doctest::Approx(8 + 2 * 100 + 8 + 8));
    ctx.update(0);
    CHECK(grid.bounds().h == doctest::Approx(8 + 2 * 100 + 8 + 8));
}

TEST_CASE("an Auto GridView's visible-rows measure is the two rows it lays out") {
    // Default spacing 8, padding 8. More rows than shown: the view scrolls, so Auto keeps the
    // vertical bar's room and the cells are laid out 10 narrower than the view.
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 600}});
    auto& column = w.root().add<wb::Column>();
    auto& grid = column.add<wb::GridView>();
    grid.setModel(std::make_shared<Rows>(100));
    grid.setScrollbarGutter(wb::ScrollbarGutter::Auto);
    grid.setMinCellWidth(100);
    grid.setCellHeightForWidth([](float cw) { return cw; });
    grid.setVisibleRows(2);
    ctx.update(0);
    REQUIRE(grid.contentViewportSize().w == doctest::Approx(400 - wb::ScrollArea::kGutterSize));
    const float cellH = grid.cellBox().h;
    // Three columns of (390 - 16 - 2 * 8) / 3.
    REQUIRE(cellH == doctest::Approx((390.f - 16.f - 16.f) / 3.f));
    CHECK(grid.measure({400, kInf}).h == doctest::Approx(8 + 2 * cellH + 8 + 8));
    CHECK(grid.bounds().h == doctest::Approx(8 + 2 * cellH + 8 + 8));
    SUBCASE("with no more rows than shown it keeps no room") {
        grid.setModel(std::make_shared<Rows>(6));
        ctx.update(0);
        CHECK(grid.contentViewportSize().w == doctest::Approx(400));
        CHECK(grid.measure({400, kInf}).h == doctest::Approx(8 + 2 * grid.cellBox().h + 8 + 8));
    }
}

TEST_CASE("a TreeView with 5 visible rows measures 5 rows") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 600}});
    auto& column = w.root().add<wb::Column>();
    auto& tree = column.add<wb::TreeView>();
    auto model = std::make_shared<wb::TreeStore>();
    for (int i = 0; i < 50; ++i) model->add(wb::kRootItem, "Node " + std::to_string(i));
    tree.setModel(model);
    CHECK(&tree.setVisibleRows(5) == &tree);
    ctx.update(0);
    const float rh = tree.rowHeight();
    REQUIRE(rh > 0.f);
    CHECK(tree.measure({300, kInf}).h == doctest::Approx(5 * rh));
    CHECK(tree.bounds().h == doctest::Approx(5 * rh));
}

TEST_CASE("the item views chain setVisibleRows and setScrollbarGutter with their own setters") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 600}});
    auto& column = w.root().add<wb::Column>();
    auto& list = column.add<wb::ListView>();
    CHECK(&list.setScrollbarGutter(wb::ScrollbarGutter::Auto).setVisibleRows(3).setSelectionMode(wb::SelectionMode::Multi) == &list);
    auto& tree = column.add<wb::TreeView>();
    CHECK(&tree.setScrollbarGutter(wb::ScrollbarGutter::Stable).setVisibleRows(3).setSelectionMode(wb::SelectionMode::Single) == &tree);
    auto& grid = column.add<wb::GridView>();
    CHECK(&grid.setScrollbarGutter(wb::ScrollbarGutter::Stable).setVisibleRows(2).setMinCellWidth(80) == &grid);
    auto& table = column.add<wb::TableView>();
    CHECK(&table.body().setScrollbarGutter(wb::ScrollbarGutter::Auto).setVisibleRows(4).setSelectionMode(wb::SelectionMode::Single) == &table.body());
    CHECK(&table.setScrollbarGutter(wb::ScrollbarGutter::Stable).setVisibleRows(4) == &table);
    CHECK(table.scrollbarGutter() == wb::ScrollbarGutter::Stable);
    CHECK(table.body().scrollbarGutter() == wb::ScrollbarGutter::Stable);
    CHECK(list.scrollbarGutter() == wb::ScrollbarGutter::Auto);
    CHECK(list.visibleRows() == 3.f);
    CHECK(grid.visibleRows() == 2.f);
}
