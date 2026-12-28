// The direction of an item's text (ViewItem::setTextDirection): what it paints as a row, a row of cells and a
// tile, and what a reused row starts from.
#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "bidi_support.hpp"
#include "painted_text.hpp"
#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/grid_view.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/item_view.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/table_view.hpp"

namespace {

using wb::TextDirection;
using wb::ViewItem;
using wb::test::bidiText;
using wb::test::paintedRows;
using Rows = std::vector<std::string>;

struct Texts : wb::ListModel {
    std::vector<std::string> rows;
    explicit Texts(std::vector<std::string> r) : rows(std::move(r)) {}
    std::size_t rowCount() const override { return rows.size(); }
    std::string text(std::size_t row, std::size_t) const override { return rows[row]; }
};

struct Named {
    wb::Context ctx;
    wb::Window& win;
    Named() : win(ctx.createWindow({.size{300, 200}})) {
        ctx.setFontProvider(std::make_unique<wb::test::NamedGlyphs>());
    }
    Rows shown(const wb::Widget& w) { return paintedRows(ctx.paintWindow(win), w.bounds()); }
};

// It starts with a Hebrew letter: read by its letters, it is turned around.
void checkBothWays(Named& f, ViewItem& item) {
    CHECK(item.textDirection() == TextDirection::Auto);
    CHECK(f.shown(item) == Rows{"b+c=A"});
    item.setTextDirection(TextDirection::LeftToRight);
    CHECK(f.ctx.needsRedraw());
    f.ctx.update(0);
    CHECK(f.shown(item) == Rows{"A=b+c"});
}

// Rows that read from the left where `code` says so.
struct SomeCode : wb::ListView {
    std::function<bool(std::size_t)> code;
    int binds = 0;

protected:
    void bindItem(ViewItem& item, std::size_t index) override {
        ++binds;
        ListView::bindItem(item, index);
        if (code(index)) item.setTextDirection(TextDirection::LeftToRight);
    }
};

}  // namespace

TEST_CASE("an item paints its text in its direction: a row") {
    Named f;
    auto& list = f.win.root().add<wb::ListView>();
    list.setModel(std::make_shared<Texts>(std::vector{bidiText("A = b + c")}));
    f.ctx.update(0);
    REQUIRE(list.itemAt(0));
    checkBothWays(f, *list.itemAt(0));
}

TEST_CASE("an item paints its text in its direction: a row of cells") {
    Named f;
    auto& table = f.win.root().add<wb::TableView>();
    wb::TableColumn col;
    col.title = "t";
    col.width = 200;
    table.setColumns({col});
    table.setModel(std::make_shared<Texts>(std::vector{bidiText("A = b + c")}));
    f.ctx.update(0);
    ViewItem* row = table.body().itemAt(0);
    REQUIRE(row);
    REQUIRE(row->cells().size() == 1);
    checkBothWays(f, *row);
}

TEST_CASE("an item paints its text in its direction: a tile") {
    Named f;
    auto& grid = f.win.root().add<wb::GridView>();
    grid.setModel(std::make_shared<Texts>(std::vector{bidiText("A = b + c")}));
    f.ctx.update(0);
    REQUIRE(grid.itemAt(0));
    REQUIRE(grid.itemAt(0)->itemLayout() == ViewItem::Layout::Tile);
    checkBothWays(f, *grid.itemAt(0));
}

TEST_CASE("a reused row does not keep the direction of the row it showed before") {
    Named f;
    auto& list = f.win.root().add<SomeCode>();
    list.code = [](std::size_t i) { return i < 20; };
    list.setModel(std::make_shared<Texts>(std::vector<std::string>(500, bidiText("A = b + c"))));
    f.ctx.update(0);
    REQUIRE(list.itemAt(0));
    CHECK(f.shown(*list.itemAt(0)) == Rows{"A=b+c"});
    std::vector<const ViewItem*> before;
    for (std::size_t i = 0; i < 20; ++i)
        if (list.itemAt(i)) before.push_back(list.itemAt(i));
    list.scrollToIndex(400);
    f.ctx.update(0);
    f.ctx.update(0);
    std::size_t reused = 0;
    for (std::size_t i = 20; i < 500; ++i) {
        ViewItem* item = list.itemAt(i);
        if (!item) continue;
        reused += std::ranges::count(before, item) > 0;
        CHECK(item->textDirection() == TextDirection::Auto);
    }
    CHECK(reused > 0);
    REQUIRE(list.itemAt(400));
    CHECK(f.shown(*list.itemAt(400)) == Rows{"b+c=A"});
    list.scrollToIndex(0);
    f.ctx.update(0);
    f.ctx.update(0);
    REQUIRE(list.itemAt(0));
    CHECK(f.shown(*list.itemAt(0)) == Rows{"A=b+c"});
}

TEST_CASE("a row bound again with the same direction asks for no repaint of its own") {
    Named f;
    auto& list = f.win.root().add<SomeCode>();
    bool code = true;
    list.code = [&](std::size_t) { return code; };
    auto model = std::make_shared<Texts>(std::vector{bidiText("A = b + c")});
    list.setModel(model);
    f.ctx.update(0);
    // How often a repaint is asked for while the row is bound again (the view asks once, whatever the rows do).
    const auto rebound = [&] {
        const int binds = list.binds;
        model->rowsChanged.emit(0, 1);
        const std::uint64_t before = wb::TestAccess::redrawRequests(f.ctx);
        f.ctx.update(0);
        CHECK(list.binds == binds + 1);
        return wb::TestAccess::redrawRequests(f.ctx) - before;
    };
    code = false;
    rebound();
    const std::uint64_t untouched = rebound();
    code = true;
    CHECK(rebound() == untouched + 1);
    CHECK(list.itemAt(0)->textDirection() == TextDirection::LeftToRight);
    CHECK(rebound() == untouched);
    CHECK(list.itemAt(0)->textDirection() == TextDirection::LeftToRight);
    code = false;
    CHECK(rebound() == untouched + 1);
    CHECK(f.shown(*list.itemAt(0)) == Rows{"b+c=A"});
}
