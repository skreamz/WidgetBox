#include <doctest/doctest.h>

#include <algorithm>
#include <limits>
#include <memory>
#include <optional>
#include <string>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/grid_view.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/table_view.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/widgets.hpp"

// ScrollbarGutter: room kept beside the content for the scrollbar, always (Stable) or while the
// axis scrolls (Auto), and contentViewportSize(), the width item rows, grid columns and a
// table's columns are laid out in.

namespace {

using wb::ScrollbarGutter;

constexpr float kRoom = wb::ScrollArea::kGutterSize;  // 10
constexpr float kInf = std::numeric_limits<float>::infinity();
constexpr float kRow = 20;  // a 200-high view shows 10 rows

struct Rows : wb::ListModel {
    std::size_t rows = 0;
    explicit Rows(std::size_t n) : rows(n) {}
    std::size_t rowCount() const override { return rows; }
    std::string text(std::size_t row, std::size_t) const override { return "Row " + std::to_string(row); }
    void insertRows(std::size_t first, std::size_t n) {
        rows += n;
        rowsInserted.emit(first, n);
    }
};

// A ListView filling a 300 x 200 window with 20-unit rows.
struct ListFixture {
    wb::Context ctx;
    wb::Window& win;
    wb::ListView& list;
    std::shared_ptr<Rows> model;

    explicit ListFixture(std::size_t rows, ScrollbarGutter gutter)
        : win(ctx.createWindow({.size{300, 200}})), list(win.root().add<wb::ListView>()),
          model(std::make_shared<Rows>(rows)) {
        list.setRowHeight(kRow);
        list.setScrollbarGutter(gutter);
        list.setModel(model);
    }
    // The first row's width, laid out.
    float rowWidth() {
        ctx.update(0);
        const wb::ViewItem* item = list.itemAt(0);
        REQUIRE(item != nullptr);
        return item->bounds().w;
    }
};

// MSVC rejects the gnu:: attribute (C5030), so it is spelled for gcc and clang only.
#if defined(__GNUC__)
#define WB_TEST_NOINLINE __attribute__((noinline))
#else
#define WB_TEST_NOINLINE
#endif

// Counts its arranges and keeps the last width. The same file also creates plain Labels, so the
// override is kept out of line: gcc -O3 otherwise reports a bogus -Warray-bounds on its fields.
struct CountingLabel : wb::Label {
    int arranges = 0;
    float lastWidth = 0;
    explicit CountingLabel(std::string text) : Label(std::move(text)) {}
    WB_TEST_NOINLINE void arrange(wb::Rect r) override {
        ++arranges;
        lastWidth = r.w;
        Label::arrange(r);
    }
};

std::string longText() {
    std::string s;
    for (int i = 0; i < 400; ++i) s += "word ";
    return s;
}

}  // namespace

TEST_CASE("Overlay keeps rows at the full view width") {
    ListFixture f(100, ScrollbarGutter::Overlay);
    CHECK(f.list.scrollbarGutter() == ScrollbarGutter::Overlay);
    CHECK(f.rowWidth() == doctest::Approx(300));
    CHECK(f.list.contentViewportSize().w == doctest::Approx(300));
    CHECK(f.list.contentViewportSize().h == doctest::Approx(200));
}

TEST_CASE("the default gutter is Overlay") {
    wb::ScrollArea sa;
    CHECK(sa.scrollbarGutter() == ScrollbarGutter::Overlay);
}

TEST_CASE("Stable keeps room even when nothing overflows") {
    ListFixture f(3, ScrollbarGutter::Stable);
    CHECK(f.rowWidth() == doctest::Approx(300 - kRoom));
    CHECK(f.list.contentViewportSize().w == doctest::Approx(290));
    CHECK(f.list.contentViewportSize().h == doctest::Approx(200));  // no horizontal scrolling
    CHECK(f.list.viewportSize().w == doctest::Approx(300));
}

TEST_CASE("Auto keeps room only while the view scrolls") {
    SUBCASE("3 rows") {
        ListFixture f(3, ScrollbarGutter::Auto);
        CHECK(f.rowWidth() == doctest::Approx(300));
    }
    SUBCASE("100 rows") {
        ListFixture f(100, ScrollbarGutter::Auto);
        CHECK(f.rowWidth() == doctest::Approx(290));
        CHECK(f.list.contentViewportSize().w == doctest::Approx(290));
    }
}

TEST_CASE("Auto at exactly the view height has no gutter, one more row adds it") {
    ListFixture f(10, ScrollbarGutter::Auto);  // 10 rows of 20: exactly 200
    CHECK(f.rowWidth() == doctest::Approx(300));
    f.model->insertRows(10, 1);
    CHECK(f.rowWidth() == doctest::Approx(290));
    // Settled: further updates keep it (no flip back).
    f.ctx.update(0);
    CHECK(f.rowWidth() == doctest::Approx(290));
    CHECK(f.list.contentSize().h == doctest::Approx(220));
}

TEST_CASE("a wrapping Label in an Auto ScrollArea is laid out once at the narrower width") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    wb::ScrollArea& sa = win.root().add<wb::ScrollArea>();
    sa.setScrollbarGutter(ScrollbarGutter::Auto);
    CountingLabel& label = sa.add<CountingLabel>(longText());
    label.setWrap(true);
    ctx.update(0);
    CHECK(label.arranges == 1);
    CHECK(label.lastWidth == doctest::Approx(290));
    CHECK(label.bounds().w == doctest::Approx(290));
    const float wrapped = label.measure({290, kInf}).h;
    CHECK(wrapped > 200);
    CHECK(label.bounds().h == doctest::Approx(wrapped));
    CHECK(sa.contentSize().h == doctest::Approx(wrapped));
}

TEST_CASE("a GridView's columns and a table's header use the narrower width") {
    SUBCASE("GridView") {
        wb::Context ctx;
        wb::Window& win = ctx.createWindow({.size{300, 200}});
        wb::GridView& grid = win.root().add<wb::GridView>();
        // Padding 8 each side, no spacing: 284 / 94 gives 3 columns, 274 / 94 gives 2.
        grid.setCellSize({94, 50}).setCellSpacing(0);
        grid.setModel(std::make_shared<Rows>(100));
        ctx.update(0);
        CHECK(grid.columns() == 3);
        grid.setScrollbarGutter(ScrollbarGutter::Stable);
        ctx.update(0);
        CHECK(grid.columns() == 2);
        CHECK(grid.itemRect(1).x == doctest::Approx(8 + 94));
        CHECK(grid.itemRect(2).y == doctest::Approx(grid.itemRect(0).y + 50));
    }
    SUBCASE("TableView") {
        wb::Context ctx;
        wb::Window& win = ctx.createWindow({.size{300, 200}});
        wb::TableView& table = win.root().add<wb::TableView>();
        wb::TableColumn name;
        name.title = "Name";
        name.width = 100;
        wb::TableColumn size;
        size.title = "Size";
        size.width = 80;
        table.setColumns({name, size});
        table.setModel(std::make_shared<Rows>(100));
        table.body().setScrollbarGutter(ScrollbarGutter::Auto);
        ctx.update(0);
        CHECK(table.body().contentViewportSize().w == doctest::Approx(290));
        // The stretched last column ends at the gutter, in the header and in the rows.
        const wb::Rect last = table.header().sectionRect(1);
        CHECK(last.x + last.w == doctest::Approx(table.body().bounds().x + 290));
        const wb::ViewItem* row = table.body().itemAt(0);
        REQUIRE(row != nullptr);
        CHECK(row->bounds().w == doctest::Approx(290));
    }
}

TEST_CASE("the horizontal axis keeps room at the bottom") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    wb::ScrollArea& sa = win.root().add<wb::ScrollArea>();
    sa.setDirections(true, false).setScrollbarGutter(ScrollbarGutter::Stable);
    wb::Label& label = sa.add<wb::Label>("short");
    label.layout().stretch = 1;  // fills the content box's height
    ctx.update(0);
    CHECK(sa.contentViewportSize().w == doctest::Approx(300));
    CHECK(sa.contentViewportSize().h == doctest::Approx(200 - kRoom));
    CHECK(sa.contentSize().h == doctest::Approx(190));
    CHECK(label.bounds().h == doctest::Approx(190));
}

TEST_CASE("setScrollbarGutter relayouts") {
    ListFixture f(100, ScrollbarGutter::Overlay);
    CHECK(f.rowWidth() == doctest::Approx(300));
    CHECK(&f.list.setScrollbarGutter(ScrollbarGutter::Stable) == &f.list);
    CHECK(f.rowWidth() == doctest::Approx(290));
    f.list.setScrollbarGutter(ScrollbarGutter::Overlay);
    CHECK(f.rowWidth() == doctest::Approx(300));
}

TEST_CASE("the scroll range and the bar follow the narrowed viewport") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    wb::ScrollArea& sa = win.root().add<wb::ScrollArea>();
    sa.setDirections(true, true).setScrollbarGutter(ScrollbarGutter::Stable);
    wb::Widget& block = sa.add<wb::Widget>();
    block.layout().minSize = {500, 400};
    ctx.update(0);
    // The last 10 units on each axis stay reachable beside the other bar's room.
    sa.setScrollOffset({1e6f, 1e6f});
    ctx.update(0);
    CHECK(sa.scrollOffset().x == doctest::Approx(500 - 290));
    CHECK(sa.scrollOffset().y == doctest::Approx(400 - 190));
}

TEST_CASE("Stable measures room for the bar") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    wb::Row& row = win.root().add<wb::Row>();
    wb::ScrollArea& sa = row.add<wb::ScrollArea>();
    sa.setScrollbarGutter(ScrollbarGutter::Stable);
    wb::Widget& block = sa.add<wb::Widget>();
    block.layout().minSize = {100, 50};
    CHECK(sa.measure({kInf, 200}).w == doctest::Approx(100 + kRoom));
    ctx.update(0);
    CHECK(block.bounds().w == doctest::Approx(100));
}

TEST_CASE("reveals place their target inside the narrowed viewport") {
    SUBCASE("a pending scrollToIndex in a table body") {
        wb::Context ctx;
        wb::Window& win = ctx.createWindow({.size{300, 200}});
        wb::TableView& table = win.root().add<wb::TableView>();
        wb::TableColumn name;
        name.title = "Name";
        name.width = 100;
        table.setColumns({name});
        table.setModel(std::make_shared<Rows>(1000));
        table.body().setScrollbarGutter(ScrollbarGutter::Stable);  // both axes scroll: room below too
        table.scrollToIndex(500, wb::RevealAlign::End);            // before the first layout
        ctx.update(0);
        const wb::TableBody& body = table.body();
        CHECK(body.contentViewportSize().h == doctest::Approx(body.bounds().h - kRoom));
        const wb::Rect row = body.itemRect(500);
        CHECK(row.y + row.h == doctest::Approx(body.bounds().y + body.contentViewportSize().h));
    }
    SUBCASE("scrollToChild End in a ScrollArea") {
        wb::Context ctx;
        wb::Window& win = ctx.createWindow({.size{300, 200}});
        wb::ScrollArea& sa = win.root().add<wb::ScrollArea>();
        sa.setDirections(true, true).setScrollbarGutter(ScrollbarGutter::Stable);
        wb::Widget* blocks[10]{};
        for (auto& b : blocks) {
            b = &sa.add<wb::Widget>();
            b->layout().minSize = {500, 50};
        }
        ctx.update(0);
        sa.scrollToChild(*blocks[6], wb::RevealAlign::End);
        ctx.update(0);
        const wb::Rect r = blocks[6]->bounds();
        CHECK(r.y + r.h == doctest::Approx(sa.bounds().y + 190));
    }
}

TEST_CASE("Auto with both axes: an axis that fits only beside the other bar's room gets room too") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    wb::ScrollArea& sa = win.root().add<wb::ScrollArea>();
    sa.setDirections(true, true).setScrollbarGutter(ScrollbarGutter::Auto);
    wb::Widget& block = sa.add<wb::Widget>();
    SUBCASE("195 high: fits 200, not 190") {
        block.layout().minSize = {500, 195};
        ctx.update(0);
        CHECK(sa.contentViewportSize().w == doctest::Approx(290));
        CHECK(sa.contentViewportSize().h == doctest::Approx(190));
    }
    SUBCASE("185 high: fits beside the horizontal room") {
        block.layout().minSize = {500, 185};
        ctx.update(0);
        CHECK(sa.contentViewportSize().w == doctest::Approx(300));
        CHECK(sa.contentViewportSize().h == doctest::Approx(190));
    }
}

TEST_CASE("the bar sits in the gutter and its thumb maps the narrowed range") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    wb::ScrollArea& sa = win.root().add<wb::ScrollArea>();
    sa.setDirections(true, true).setScrollbarGutter(ScrollbarGutter::Stable);
    sa.add<wb::Widget>().layout().minSize = {500, 400};
    ctx.update(0);
    auto ptr = [&](wb::PointerAction a, wb::Vec2 p) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, wb::PointerType::Mouse, p, 0, 0});
        ctx.update(0);
    };
    // The vertical track: x 292..298, y 2..190 (200 - 2 insets - the horizontal bar and its
    // inset). The thumb: max(24, 190 * 190 / 400) long, mapping 0..(400 - 190).
    const float travel = 188.f - 190.f * 190.f / 400.f;
    ptr(wb::PointerAction::Down, {295, 10});
    ptr(wb::PointerAction::Move, {295, 10 + travel / 2});
    CHECK(sa.scrollOffset().y == doctest::Approx(105));
    ptr(wb::PointerAction::Up, {295, 10 + travel / 2});
    // Left of the room is content: a mouse press there does not drag.
    ptr(wb::PointerAction::Down, {285, 100});
    ptr(wb::PointerAction::Move, {285, 150});
    ptr(wb::PointerAction::Up, {285, 150});
    CHECK(sa.scrollOffset().y == doctest::Approx(105));
}

TEST_CASE("a table body arranged on its own lays the columns out for its gutter") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    wb::TableView& table = win.root().add<wb::TableView>();
    wb::TableColumn name;
    name.title = "Name";
    name.width = 100;
    table.setColumns({name});
    table.setModel(std::make_shared<Rows>(100));
    ctx.update(0);
    const wb::Rect before = table.header().sectionRect(0);
    CHECK(before.x + before.w == doctest::Approx(table.bounds().x + 300));
    // Only the body is arranged (no TableView pass): its placeContent catches the new width.
    table.body().setScrollbarGutter(ScrollbarGutter::Stable);
    table.body().arrange(table.body().bounds());
    const wb::Rect after = table.header().sectionRect(0);
    CHECK(after.x + after.w == doctest::Approx(table.bounds().x + 290));
}

TEST_CASE("a TextEdit honours the gutter") {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    ctx.setPlatform(&platform);
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    wb::TextEdit& te = win.root().add<wb::TextEdit>();
    te.setScrollbarGutter(ScrollbarGutter::Stable);
    SUBCASE("wrapped text stays out of the vertical bar's room") {
        te.setWrapMode(wb::WrapMode::Viewport);
        const std::string word(400, 'x');  // one word: it breaks at any cluster, filling each row
        te.setText(word);
        ctx.update(0);
        ctx.update(0);
        CHECK(te.contentViewportSize().w == doctest::Approx(290));
        const float limit = te.bounds().x + 290 - te.style().padding.right;
        float right = 0;
        int seen = 0;
        for (std::size_t c = 0; c < word.size(); ++c)
            if (const auto r = te.rectAt({0, c})) {
                right = std::max(right, r->x + r->w);
                ++seen;
            }
        CHECK(seen > 0);
        CHECK(right <= limit + 0.01f);
        CHECK(right > limit - 12);  // the rows fill the narrowed width, to within one cluster
    }
    SUBCASE("a caret revealed at the bottom stays above the horizontal bar's room") {
        std::string lines;
        for (int i = 0; i < 200; ++i) lines += "line " + std::to_string(i) + "\n";
        te.setText(lines);
        ctx.update(0);
        CHECK(te.contentViewportSize().h == doctest::Approx(190));
        te.revealPosition({150, 0}, wb::RevealAlign::End);
        ctx.update(0);
        const auto r = te.rectAt({150, 0});
        REQUIRE(r.has_value());
        CHECK(r->y + r->h + te.style().padding.bottom == doctest::Approx(te.bounds().y + 190).epsilon(0.001));
        // The last line is reachable above the room too.
        te.setScrollOffset({0, 1e7f});
        ctx.update(0);
        CHECK(te.scrollOffset().y == doctest::Approx(te.contentSize().h - 190));
    }
}

TEST_CASE("kGutterSize is the bar and its two insets") {
    CHECK(wb::ScrollArea::kGutterSize == wb::ScrollArea::kBarThickness + 2 * wb::ScrollArea::kBarInset);
    CHECK(wb::ScrollArea::kGutterSize == 10);
}

TEST_CASE("StableBothEdges keeps the room on both sides, so the content stays centred") {
    SUBCASE("ListView rows") {
        ListFixture f(3, ScrollbarGutter::StableBothEdges);
        CHECK(f.rowWidth() == doctest::Approx(300 - 2 * kRoom));
        CHECK(f.list.contentViewportSize().w == doctest::Approx(280));
        CHECK(f.list.contentViewport().x == doctest::Approx(f.list.bounds().x + kRoom));
        CHECK(f.list.itemAt(0)->bounds().x == doctest::Approx(f.list.bounds().x + kRoom));
        CHECK(f.list.itemRect(0).x == doctest::Approx(f.list.bounds().x + kRoom));
        // A press in a row's middle finds it.
        CHECK(f.list.indexAt({f.list.bounds().x + 150, f.list.bounds().y + 5}) == std::optional<std::size_t>{0});
    }
    SUBCASE("a ScrollArea's content and its bar") {
        wb::Context ctx;
        wb::Window& win = ctx.createWindow({.size{300, 200}});
        wb::ScrollArea& sa = win.root().add<wb::ScrollArea>();
        sa.setDirections(false, true).setScrollbarGutter(ScrollbarGutter::StableBothEdges);
        wb::Widget& content = sa.add<wb::Widget>();
        content.layout().minSize.h = 400;
        ctx.update(0);
        CHECK(content.bounds().x == doctest::Approx(10));
        CHECK(content.bounds().w == doctest::Approx(280));
        // The bar sits in the trailing room: a drag at x 295 scrolls, one at x 5 (the leading
        // room, content-free) does not.
        auto ptr = [&](wb::PointerAction a, wb::Vec2 p) {
            ctx.queueEvent(win.id(), wb::PointerEvent{a, wb::PointerType::Mouse, p, 0, 0});
            ctx.update(0);
        };
        ptr(wb::PointerAction::Down, {295, 10});
        ptr(wb::PointerAction::Move, {295, 60});
        ptr(wb::PointerAction::Up, {295, 60});
        CHECK(sa.scrollOffset().y > 0);
        // Measured with room on both sides.
        CHECK(sa.measure({kInf, kInf}).w == doctest::Approx(2 * kRoom));
    }
    SUBCASE("GridView columns") {
        wb::Context ctx;
        wb::Window& win = ctx.createWindow({.size{300, 200}});
        wb::GridView& grid = win.root().add<wb::GridView>();
        grid.setStylePatch(wb::StylePatch{.padding = wb::Insets{}});
        grid.setCellSize({50, 50}).setCellSpacing(0).setMinCellWidth(70);
        grid.setModel(std::make_shared<Rows>(100));
        grid.setScrollbarGutter(ScrollbarGutter::StableBothEdges);
        ctx.update(0);
        // 280 wide: 4 columns of 70, from x 10 to 290.
        CHECK(grid.columns() == 4);
        CHECK(grid.itemRect(0).x == doctest::Approx(grid.bounds().x + 10));
        const wb::Rect last = grid.itemRect(3);
        CHECK(last.x + last.w == doctest::Approx(grid.bounds().x + 290));
        CHECK(grid.indexAt({grid.bounds().x + 15, grid.bounds().y + 5}) == std::optional<std::size_t>{0});
    }
    SUBCASE("TableView header and rows line up") {
        wb::Context ctx;
        wb::Window& win = ctx.createWindow({.size{300, 200}});
        wb::TableView& table = win.root().add<wb::TableView>();
        wb::TableColumn name;
        name.title = "Name";
        name.width = 100;
        table.setColumns({name});
        table.setModel(std::make_shared<Rows>(100));
        table.body().setScrollbarGutter(ScrollbarGutter::StableBothEdges);
        ctx.update(0);
        const wb::Rect section = table.header().sectionRect(0);
        const wb::ViewItem* row = table.body().itemAt(0);
        REQUIRE(row != nullptr);
        CHECK(section.x == doctest::Approx(table.bounds().x + 10));
        CHECK(section.x + section.w == doctest::Approx(table.bounds().x + 290));
        CHECK(row->bounds().x == doctest::Approx(section.x));
        CHECK(row->bounds().w == doctest::Approx(section.w));
    }
    SUBCASE("reveals place their target inside the centred viewport") {
        ListFixture f(100, ScrollbarGutter::StableBothEdges);
        f.ctx.update(0);
        f.list.scrollToIndex(50, wb::RevealAlign::Start);
        f.ctx.update(0);
        CHECK(f.list.itemRect(50).y == doctest::Approx(f.list.bounds().y));
    }
    SUBCASE("a TextEdit's text starts past the leading room") {
        wb::test::FakePlatform platform;
        wb::Context ctx;
        ctx.setPlatform(&platform);
        wb::Window& win = ctx.createWindow({.size{300, 200}});
        wb::TextEdit& te = win.root().add<wb::TextEdit>();
        te.setText("hello");
        ctx.update(0);
        const auto before = te.rectAt({0, 0});
        REQUIRE(before.has_value());
        te.setScrollbarGutter(ScrollbarGutter::StableBothEdges);
        ctx.update(0);
        const auto after = te.rectAt({0, 0});
        REQUIRE(after.has_value());
        CHECK(after->x == doctest::Approx(before->x + kRoom));
        CHECK(te.contentViewport().x == doctest::Approx(te.bounds().x + kRoom));
    }
}

TEST_CASE("the content viewport keeps the last layout's lead and room until the next layout") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    wb::ScrollArea& sa = win.root().add<wb::ScrollArea>();
    sa.setDirections(false, true).setScrollbarGutter(ScrollbarGutter::StableBothEdges);
    sa.add<wb::Widget>().layout().minSize.h = 400;
    ctx.update(0);
    const wb::Rect b = sa.bounds();
    CHECK(sa.contentViewport().x == doctest::Approx(b.x + kRoom));
    // Switched but not laid out yet: the lead and the room are both still the last layout's.
    sa.setScrollbarGutter(ScrollbarGutter::Stable);
    CHECK(sa.contentViewport().x == doctest::Approx(b.x + kRoom));
    CHECK(sa.contentViewport().w == doctest::Approx(300 - 2 * kRoom));
    ctx.update(0);
    CHECK(sa.contentViewport().x == doctest::Approx(b.x));
    CHECK(sa.contentViewport().w == doctest::Approx(300 - kRoom));
}
