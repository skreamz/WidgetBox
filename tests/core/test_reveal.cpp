#include <doctest/doctest.h>

#include <memory>
#include <string>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/widgets.hpp"

// RevealAlign on scrollToIndex, revealPosition and scrollIntoView, and pending reveals that wait
// for a layout able to carry them out.

namespace {

using wb::RevealAlign;

// MSVC rejects the gnu:: attribute (C5030), so it is spelled for gcc and clang only.
#if defined(__GNUC__)
#define WB_TEST_NOINLINE __attribute__((noinline))
#else
#define WB_TEST_NOINLINE
#endif

constexpr float kRow = 20;  // the list's row height: a 200-high view shows 10 rows

// Rows named "Row <i>", with model signals the tests fire.
struct Rows : wb::ListModel {
    std::size_t rows = 0;
    explicit Rows(std::size_t n) : rows(n) {}
    std::size_t rowCount() const override { return rows; }
    std::string text(std::size_t row, std::size_t) const override { return "Row " + std::to_string(row); }
    void insertRows(std::size_t first, std::size_t n) {
        rows += n;
        rowsInserted.emit(first, n);
    }
    void resetTo(std::size_t n) {
        rows = n;
        reset.emit();
    }
};

// A ListView filling a window (300 x 200 unless given) with 20-unit rows.
struct ListFixture {
    wb::Context ctx;
    wb::Window& win;
    wb::ListView& list;
    std::shared_ptr<Rows> model;

    explicit ListFixture(std::size_t rows = 100, wb::Size size = {300, 200})
        : win(ctx.createWindow({.size = size})), list(win.root().add<wb::ListView>()),
          model(std::make_shared<Rows>(rows)) {
        list.setRowHeight(kRow);
        list.setModel(model);
    }
    float offset() const { return list.scrollOffset().y; }
};

// MonoTestFont at the theme's size 14: a line is 16.8 high, and the editor's padding is 6 above
// and below. A 600 x 348 window shows 20 lines.
constexpr float kLine = 16.8f;
constexpr float kTwentyLines = 20 * kLine + 12;

std::string numberedLines(int n) {
    std::string s;
    for (int i = 0; i < n; ++i) {
        if (i) s += '\n';
        s += "line " + std::to_string(i);
    }
    return s;
}

// A TextEdit filling a window.
struct EditFixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win;
    wb::TextEdit& te;

    explicit EditFixture(wb::Size size)
        : win(ctx.createWindow({.size = size})), te(win.root().add<wb::TextEdit>()) {
        ctx.setPlatform(&platform);
        te.setText(numberedLines(200));
    }
    float firstLine() const { return te.scrollOffset().y / kLine; }
};

// A Column that records the rects its reveal(Rect) gets; it overrides no revealRect.
struct RecordingColumn : wb::Column {
    std::vector<wb::Rect> revealed;
    WB_TEST_NOINLINE bool reveal(wb::Rect windowRect) override {
        revealed.push_back(windowRect);
        return false;
    }
};

}  // namespace

TEST_CASE("scrollToIndex Center puts the row in the middle of the view") {
    ListFixture f;
    f.ctx.update(0);
    f.list.scrollToIndex(50, RevealAlign::Center);
    f.ctx.update(0);
    CHECK(f.offset() == doctest::Approx(50 * kRow - 4.5f * kRow));
}

TEST_CASE("scrollToIndex Start and End align the row's edges") {
    ListFixture f;
    f.ctx.update(0);
    f.list.scrollToIndex(50, RevealAlign::Start);
    f.ctx.update(0);
    CHECK(f.offset() == doctest::Approx(50 * kRow));
    f.list.scrollToIndex(50, RevealAlign::End);
    f.ctx.update(0);
    CHECK(f.offset() == doctest::Approx(51 * kRow - 200));
    // Nearest, the default, moves nothing for a row already in view.
    f.list.scrollToIndex(45);
    f.ctx.update(0);
    CHECK(f.offset() == doctest::Approx(51 * kRow - 200));
}

TEST_CASE("scrollToIndex Center near the end clamps to the last page") {
    ListFixture f;
    f.ctx.update(0);
    f.list.scrollToIndex(99, RevealAlign::Center);
    f.ctx.update(0);
    CHECK(f.offset() == doctest::Approx(100 * kRow - 200));
}

TEST_CASE("a reveal before the first real layout waits for one") {
    ListFixture f(100, {0, 0});
    f.list.scrollToIndex(50, RevealAlign::Center);
    f.ctx.update(0);  // a 0 x 0 view cannot centre anything
    CHECK(f.offset() == doctest::Approx(0));
    f.win.resize({300, 200});
    f.ctx.update(0);
    CHECK(f.offset() == doctest::Approx(50 * kRow - 4.5f * kRow));
}

TEST_CASE("a reveal of a row not yet in the model waits for the row") {
    ListFixture f(0);
    f.list.scrollToIndex(50, RevealAlign::Start);
    f.ctx.update(0);
    CHECK(f.offset() == doctest::Approx(0));
    f.model->insertRows(0, 100);
    f.ctx.update(0);
    CHECK(f.offset() == doctest::Approx(50 * kRow));
}

TEST_CASE("a user scroll, setScrollOffset or a model reset drops a pending reveal") {
    SUBCASE("a user scroll") {
        ListFixture f;
        f.ctx.update(0);
        f.list.scrollToIndex(50, RevealAlign::Start);
        f.ctx.queueEvent(f.win.id(), wb::ScrollEvent{{150, 100}, {0, -1}});
        f.ctx.update(0);
        CHECK(f.offset() == doctest::Approx(wb::ScrollArea::kWheelStep));
    }
    SUBCASE("setScrollOffset") {
        ListFixture f(0);
        f.list.scrollToIndex(50, RevealAlign::Start);
        f.ctx.update(0);  // waiting for the row
        f.list.setScrollOffset({0, 40});
        f.model->insertRows(0, 100);
        f.ctx.update(0);
        CHECK(f.offset() == doctest::Approx(40));
    }
    SUBCASE("a model reset") {
        ListFixture f(0);
        f.list.scrollToIndex(50, RevealAlign::Start);
        f.ctx.update(0);  // waiting for the row
        f.model->resetTo(100);
        f.ctx.update(0);
        CHECK(f.offset() == doctest::Approx(0));
    }
}

TEST_CASE("revealPosition Center centres the line") {
    EditFixture f({600, kTwentyLines});
    f.ctx.update(0);
    f.te.revealPosition({100, 0}, RevealAlign::Center);
    f.ctx.update(0);
    CHECK(f.firstLine() > 100 - 9.5f - 1);
    CHECK(f.firstLine() < 100 - 9.5f + 1);
}

TEST_CASE("revealPosition before the first layout is kept until the view has a size") {
    EditFixture f({600, 0});
    f.te.revealPosition({100, 0}, RevealAlign::Center);
    f.ctx.update(0);  // no height: nothing to centre in
    CHECK(f.te.scrollOffset().y == doctest::Approx(0));
    f.win.resize({600, kTwentyLines});
    f.ctx.update(0);
    CHECK(f.firstLine() > 100 - 9.5f - 1);
    CHECK(f.firstLine() < 100 - 9.5f + 1);
}

TEST_CASE("scrollIntoView Center centres a child in a ScrollArea") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 300}});
    wb::Column& col = win.root().add<wb::Column>();
    wb::ScrollArea& sa = col.add<wb::ScrollArea>();
    sa.layout().preferred = wb::Size{200, 100};
    sa.layout().crossAlign = wb::Align::Start;
    std::vector<wb::Widget*> blocks;
    for (int i = 0; i < 10; ++i) {
        wb::Widget& b = sa.add<wb::Widget>();
        b.layout().preferred.h = 40;
        blocks.push_back(&b);
    }
    ctx.update(0);
    blocks[5]->scrollIntoView(RevealAlign::Center);  // content 200..240 around the view's 50
    CHECK(sa.scrollOffset().y == doctest::Approx(170));
    blocks[5]->scrollIntoView(RevealAlign::Start);
    CHECK(sa.scrollOffset().y == doctest::Approx(200));
    blocks[5]->scrollIntoView(RevealAlign::End);
    CHECK(sa.scrollOffset().y == doctest::Approx(140));
    blocks[5]->scrollIntoView();  // Nearest: already shown
    CHECK(sa.scrollOffset().y == doctest::Approx(140));

    // scrollToChild carries the align into its arrange too.
    sa.scrollToChild(*blocks[8], RevealAlign::Center);
    ctx.update(0);
    CHECK(sa.scrollOffset().y == doctest::Approx(290));
}

TEST_CASE("scrollToChild before a real layout waits for one") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{0, 0}});
    wb::ScrollArea& sa = win.root().add<wb::ScrollArea>();
    std::vector<wb::Widget*> blocks;
    for (int i = 0; i < 10; ++i) {
        wb::Widget& b = sa.add<wb::Widget>();
        b.layout().preferred.h = 40;
        blocks.push_back(&b);
    }
    sa.scrollToChild(*blocks[5], RevealAlign::Start);
    ctx.update(0);
    CHECK(sa.scrollOffset().y == doctest::Approx(0));
    win.resize({200, 100});
    ctx.update(0);
    CHECK(sa.scrollOffset().y == doctest::Approx(200));
}

TEST_CASE("an override of reveal(Rect) still runs for scrollIntoView with an align") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 300}});
    RecordingColumn& col = win.root().add<RecordingColumn>();
    wb::Widget& child = col.add<wb::Widget>();
    child.layout().preferred = wb::Size{50, 30};
    ctx.update(0);
    child.scrollIntoView(RevealAlign::Center);
    REQUIRE(col.revealed.size() == 1);
    CHECK(col.revealed[0].w == doctest::Approx(child.bounds().w));
    CHECK(col.revealed[0].h == doctest::Approx(child.bounds().h));
    child.scrollIntoView();
    CHECK(col.revealed.size() == 2);
}
