#include <doctest/doctest.h>

#include <limits>

#include "widgetbox/context.hpp"
#include "widgetbox/flow_grid.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"

namespace {
struct Box : wb::Widget {
    wb::Size s;
    explicit Box(wb::Size size) : s(size) {}
    wb::Size measure(wb::Size) override { return s; }
};
}  // namespace

TEST_CASE("columns follow the min width and widen to fill") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{1000, 600}});
    auto& g = w.root().add<wb::FlowGrid>();
    g.setMinColumnWidth(240).setSpacing(16);
    auto& a = g.add<Box>(wb::Size{50, 40});
    auto& b = g.add<Box>(wb::Size{50, 40});
    auto& c = g.add<Box>(wb::Size{50, 40});
    auto& d = g.add<Box>(wb::Size{50, 40});
    ctx.update(0);
    CHECK(g.columns() == 3);
    const float cw = (1000.f - 32.f) / 3.f;
    CHECK(a.bounds().x == doctest::Approx(0));
    CHECK(a.bounds().w == doctest::Approx(cw));
    CHECK(b.bounds().x == doctest::Approx(cw + 16));
    CHECK(b.bounds().w == doctest::Approx(cw));
    CHECK(c.bounds().x == doctest::Approx(2 * (cw + 16)));
    CHECK(c.bounds().w == doctest::Approx(cw));
    CHECK(d.bounds().x == doctest::Approx(0));
    CHECK(d.bounds().y == doctest::Approx(40 + 16));
    CHECK(d.bounds().h == doctest::Approx(40));
}

TEST_CASE("a span-2 child takes two columns and the gap between them") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{1000, 600}});
    auto& g = w.root().add<wb::FlowGrid>();
    g.setMinColumnWidth(240).setSpacing(16);
    auto& a = g.add<Box>(wb::Size{50, 40});
    a.layout().gridColumnSpan = 2;
    auto& b = g.add<Box>(wb::Size{50, 40});
    ctx.update(0);
    const float cw = (1000.f - 32.f) / 3.f;
    CHECK(a.bounds().w == doctest::Approx(2 * cw + 16));
    CHECK(b.bounds().x == doctest::Approx(2 * (cw + 16)));
    CHECK(b.bounds().y == doctest::Approx(0));
}

TEST_CASE("a span larger than the column count is clamped") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{1000, 600}});
    auto& g = w.root().add<wb::FlowGrid>();
    g.setMinColumnWidth(240).setSpacing(16);
    auto& a = g.add<Box>(wb::Size{50, 40});
    a.layout().gridColumnSpan = 7;
    auto& b = g.add<Box>(wb::Size{50, 40});
    ctx.update(0);
    REQUIRE(g.columns() == 3);
    CHECK(a.bounds().x == doctest::Approx(0));
    CHECK(a.bounds().w == doctest::Approx(1000));
    CHECK(b.bounds().x == doctest::Approx(0));
    CHECK(b.bounds().y == doctest::Approx(56));
}

TEST_CASE("a child that does not fit the row starts the next") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{1000, 600}});
    auto& g = w.root().add<wb::FlowGrid>();
    g.setMinColumnWidth(240).setSpacing(16);
    auto& a = g.add<Box>(wb::Size{50, 40});
    a.layout().gridColumnSpan = 2;
    auto& b = g.add<Box>(wb::Size{50, 30});
    b.layout().gridColumnSpan = 2;
    auto& c = g.add<Box>(wb::Size{50, 30});
    ctx.update(0);
    const float cw = (1000.f - 32.f) / 3.f;
    CHECK(a.bounds().y == doctest::Approx(0));
    // b needs two columns but only one is left in the first row: that column stays empty.
    CHECK(b.bounds().x == doctest::Approx(0));
    CHECK(b.bounds().y == doctest::Approx(56));
    CHECK(b.bounds().w == doctest::Approx(2 * cw + 16));
    CHECK(c.bounds().x == doctest::Approx(2 * (cw + 16)));
    CHECK(c.bounds().y == doctest::Approx(56));
}

TEST_CASE("row height is the tallest child at its width") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200, 600}});
    auto& g = w.root().add<wb::FlowGrid>();
    g.setMinColumnWidth(100).setSpacing(0);
    auto& box = g.add<Box>(wb::Size{50, 10});
    // 11 characters at 8.4 = 92.4 wide: one line at 100.
    auto& l = g.add<wb::Label>("aaa bbb ccc");
    l.setWrap(true);
    auto& next = g.add<Box>(wb::Size{50, 10});
    ctx.update(0);
    REQUIRE(g.columns() == 2);
    CHECK(l.bounds().w == doctest::Approx(100));
    CHECK(box.bounds().h == doctest::Approx(16.8));
    CHECK(next.bounds().y == doctest::Approx(16.8));

    // At 180 wide with at least two columns, columns of 90: the Label wraps to two lines and the
    // row grows.
    w.resize({180, 600});
    g.setColumnLimits(2, 0);
    ctx.update(0);
    REQUIRE(g.columns() == 2);
    CHECK(l.bounds().w == doctest::Approx(90));
    CHECK(l.bounds().h == doctest::Approx(33.6));
    CHECK(box.bounds().h == doctest::Approx(33.6));
    CHECK(next.bounds().y == doctest::Approx(33.6));
    CHECK(g.measure({180, std::numeric_limits<float>::infinity()}).h == doctest::Approx(33.6 + 10));
}

TEST_CASE("column limits clamp the count") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{1000, 600}});
    auto& g = w.root().add<wb::FlowGrid>();
    g.setMinColumnWidth(100).setSpacing(0);
    for (int i = 0; i < 12; ++i) g.add<Box>(wb::Size{10, 10});
    ctx.update(0);
    CHECK(g.columns() == 10);
    g.setColumnLimits(1, 4);
    CHECK(g.minColumns() == 1);
    CHECK(g.maxColumns() == 4);
    ctx.update(0);
    CHECK(g.columns() == 4);
    CHECK(g.children()[0]->bounds().w == doctest::Approx(250));
    g.setColumnLimits(12, 0);
    ctx.update(0);
    CHECK(g.columns() == 12);
    CHECK(g.children()[0]->bounds().w == doctest::Approx(1000.f / 12.f));
}

TEST_CASE("without stretching the group is centred by contentAlign Center") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{1000, 600}});
    auto& g = w.root().add<wb::FlowGrid>();
    g.setMinColumnWidth(240).setSpacing(16).setStretchColumns(false).setContentAlign(wb::Align::Center);
    CHECK_FALSE(g.stretchColumns());
    CHECK(g.contentAlign() == wb::Align::Center);
    auto& a = g.add<Box>(wb::Size{50, 40});
    auto& b = g.add<Box>(wb::Size{50, 40});
    ctx.update(0);
    REQUIRE(g.columns() == 3);
    // Three columns of 240 and two gaps: 752 wide, centred in 1000.
    const float left = (1000.f - 752.f) / 2.f;
    CHECK(a.bounds().x == doctest::Approx(left));
    CHECK(a.bounds().w == doctest::Approx(240));
    CHECK(b.bounds().x == doctest::Approx(left + 256));
    g.setContentAlign(wb::Align::End);
    ctx.update(0);
    CHECK(a.bounds().x == doctest::Approx(1000 - 752));
    g.setContentAlign(wb::Align::Start);
    ctx.update(0);
    CHECK(a.bounds().x == doctest::Approx(0));
}

TEST_CASE("no children measures zero, hidden children take no cell") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{1000, 600}});
    auto& g = w.root().add<wb::FlowGrid>();
    g.setMinColumnWidth(240).setSpacing(16);
    CHECK(g.measure({1000, 600}).w == doctest::Approx(0));
    CHECK(g.measure({1000, 600}).h == doctest::Approx(0));
    auto& hidden = g.add<Box>(wb::Size{50, 40});
    hidden.setVisible(false, wb::Transition::Immediate);
    CHECK(g.measure({1000, 600}).h == doctest::Approx(0));
    auto& a = g.add<Box>(wb::Size{50, 40});
    auto& gone = g.add<Box>(wb::Size{50, 90});
    gone.setVisible(false, wb::Transition::Immediate);
    auto& b = g.add<Box>(wb::Size{50, 40});
    ctx.update(0);
    const float cw = (1000.f - 32.f) / 3.f;
    CHECK(a.bounds().x == doctest::Approx(0));
    CHECK(b.bounds().x == doctest::Approx(cw + 16));
    CHECK(g.measure({1000, 600}).h == doctest::Approx(40));
}

TEST_CASE("measure at an infinite width uses one row of min-width columns") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{1000, 600}});
    auto& g = w.root().add<wb::FlowGrid>();
    g.setMinColumnWidth(100).setSpacing(10);
    g.add<Box>(wb::Size{50, 40});
    g.add<Box>(wb::Size{50, 30}).layout().gridColumnSpan = 2;
    g.add<Box>(wb::Size{50, 20});
    const float inf = std::numeric_limits<float>::infinity();
    const wb::Size m = g.measure({inf, inf});
    CHECK(m.w == doctest::Approx(4 * 100 + 3 * 10));
    CHECK(m.h == doctest::Approx(40));
    const wb::Size n = g.measure({std::numeric_limits<float>::quiet_NaN(), inf});
    CHECK(n.w == doctest::Approx(430));
    g.setColumnLimits(1, 2);
    const wb::Size c = g.measure({inf, inf});
    CHECK(c.w == doctest::Approx(210));
    CHECK(c.h == doctest::Approx(40 + 10 + 30 + 10 + 20));
}

TEST_CASE("a resize that changes the column count relayouts") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{1000, 600}});
    auto& g = w.root().add<wb::FlowGrid>();
    g.setMinColumnWidth(240).setSpacing(16);
    auto& a = g.add<Box>(wb::Size{50, 40});
    auto& b = g.add<Box>(wb::Size{50, 40});
    auto& c = g.add<Box>(wb::Size{50, 40});
    ctx.update(0);
    REQUIRE(g.columns() == 3);
    CHECK(c.bounds().y == doctest::Approx(0));
    w.resize({600, 600});
    ctx.update(0);
    CHECK(g.columns() == 2);
    CHECK(a.bounds().w == doctest::Approx(292));
    CHECK(b.bounds().x == doctest::Approx(308));
    CHECK(c.bounds().x == doctest::Approx(0));
    CHECK(c.bounds().y == doctest::Approx(56));
    w.resize({200, 600});
    ctx.update(0);
    CHECK(g.columns() == 1);
    CHECK(a.bounds().w == doctest::Approx(200));
    CHECK(c.bounds().y == doctest::Approx(112));
}

TEST_CASE("FlowGrid honours each child's margin and crossAlign, and places aspect children as Grid does") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 600}});
    auto& g = w.root().add<wb::FlowGrid>();
    g.setMinColumnWidth(200).setSpacing(0);
    auto& tall = g.add<Box>(wb::Size{50, 100});
    auto& m = g.add<Box>(wb::Size{50, 20});
    m.layout().margin = {10, 5, 20, 5};
    m.layout().crossAlign = wb::Align::Start;
    auto& sq = g.add<Box>(wb::Size{50, 50});
    sq.layout().aspectRatio = 1.f;
    auto& e = g.add<Box>(wb::Size{50, 20});
    e.layout().crossAlign = wb::Align::End;
    ctx.update(0);
    REQUIRE(g.columns() == 2);
    CHECK(tall.bounds().h == doctest::Approx(100));
    CHECK(m.bounds().x == doctest::Approx(210));
    CHECK(m.bounds().y == doctest::Approx(5));
    CHECK(m.bounds().w == doctest::Approx(50));
    CHECK(m.bounds().h == doctest::Approx(20));
    // The square measures 200 x 200 at the column width; the row is 200 tall.
    CHECK(sq.bounds().y == doctest::Approx(100));
    CHECK(sq.bounds().w == doctest::Approx(200));
    CHECK(sq.bounds().h == doctest::Approx(200));
    CHECK(e.bounds().x == doctest::Approx(350));
    CHECK(e.bounds().y == doctest::Approx(100 + 180));
    CHECK(e.bounds().w == doctest::Approx(50));
}

TEST_CASE("FlowGrid setters report their values and sanitise limits") {
    wb::FlowGrid g;
    CHECK(g.typeName() == "FlowGrid");
    CHECK(g.minColumnWidth() == doctest::Approx(160));
    CHECK(g.minColumns() == 1);
    CHECK(g.maxColumns() == 0);
    CHECK(g.stretchColumns());
    CHECK(g.contentAlign() == wb::Align::Start);
    CHECK(g.spacing() == doctest::Approx(8));
    CHECK(g.columns() == 0);
    CHECK_FALSE(g.hitTestVisible());
    g.setColumnLimits(-3, -1);
    CHECK(g.minColumns() == 1);
    CHECK(g.maxColumns() == 0);
    g.setColumnLimits(4, 2);
    CHECK(g.minColumns() == 4);
    CHECK(g.maxColumns() == 4);
}
