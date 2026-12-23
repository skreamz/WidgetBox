#include <doctest/doctest.h>

#include <limits>

#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"

namespace {
struct Fixed : wb::Widget {
    wb::Size s;
    explicit Fixed(wb::Size size) : s(size) {}
    wb::Size measure(wb::Size) override { return s; }
};
}  // namespace

TEST_CASE("a stretched child with aspect 1 in a Column is a centred square") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 500}});
    auto& col = w.root().add<wb::Column>();
    auto& c = col.add<Fixed>(wb::Size{10, 10});
    c.layout().stretch = 1;
    c.layout().aspectRatio = 1.f;
    ctx.update(0);
    CHECK(c.bounds().x == doctest::Approx(0));
    CHECK(c.bounds().y == doctest::Approx(100));
    CHECK(c.bounds().w == doctest::Approx(300));
    CHECK(c.bounds().h == doctest::Approx(300));
}

TEST_CASE("aspect 2 in a Row slot narrower than wide fits by width") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 400}});
    auto& row = w.root().add<wb::Row>();
    auto& c = row.add<Fixed>(wb::Size{10, 10});
    c.layout().stretch = 1;
    c.layout().aspectRatio = 2.f;
    ctx.update(0);
    // The largest 2:1 box in 300 x 400 is 300 x 150, centred down the 400.
    CHECK(c.bounds().x == doctest::Approx(0));
    CHECK(c.bounds().y == doctest::Approx(125));
    CHECK(c.bounds().w == doctest::Approx(300));
    CHECK(c.bounds().h == doctest::Approx(150));
}

TEST_CASE("crossAlign Start puts the fitted box at the cross start") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 500}});
    auto& row = w.root().add<wb::Row>();
    auto& c = row.add<Fixed>(wb::Size{10, 10});
    c.layout().stretch = 1;
    c.layout().aspectRatio = 1.f;
    SUBCASE("Start") {
        c.layout().crossAlign = wb::Align::Start;
        ctx.update(0);
        CHECK(c.bounds().y == doctest::Approx(0));
    }
    SUBCASE("End") {
        c.layout().crossAlign = wb::Align::End;
        ctx.update(0);
        CHECK(c.bounds().y == doctest::Approx(200));
    }
    SUBCASE("Fill centres") {
        ctx.update(0);
        CHECK(c.bounds().y == doctest::Approx(100));
    }
    CHECK(c.bounds().x == doctest::Approx(0));
    CHECK(c.bounds().w == doctest::Approx(300));
    CHECK(c.bounds().h == doctest::Approx(300));
}

TEST_CASE("crossAlign Start in a Column with the main axis tighter than the cross") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{500, 300}});
    auto& col = w.root().add<wb::Column>();
    auto& c = col.add<Fixed>(wb::Size{10, 10});
    c.layout().stretch = 1;
    c.layout().aspectRatio = 1.f;
    c.layout().crossAlign = wb::Align::Start;
    ctx.update(0);
    CHECK(c.bounds().x == doctest::Approx(0));
    CHECK(c.bounds().y == doctest::Approx(0));
    CHECK(c.bounds().w == doctest::Approx(300));
    CHECK(c.bounds().h == doctest::Approx(300));
}

TEST_CASE("min size wins over the fitted box") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{150, 400}});
    auto& col = w.root().add<wb::Column>();
    auto& c = col.add<Fixed>(wb::Size{10, 10});
    c.layout().stretch = 1;
    c.layout().aspectRatio = 1.f;
    c.layout().minSize = {200, 200};
    ctx.update(0);
    CHECK(c.bounds().w >= 200);
    CHECK(c.bounds().h >= 200);
}

TEST_CASE("max size bounds the fitted box and keeps the ratio") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 500}});
    auto& col = w.root().add<wb::Column>();
    auto& c = col.add<Fixed>(wb::Size{10, 10});
    c.layout().stretch = 1;
    c.layout().aspectRatio = 2.f;
    c.layout().maxSize = {100, 1000};
    ctx.update(0);
    CHECK(c.bounds().w == doctest::Approx(100));
    CHECK(c.bounds().h == doctest::Approx(50));
    CHECK(c.bounds().x == doctest::Approx(100));  // Fill centres across the 300
}

TEST_CASE("measure reports the ratio") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 400}});
    auto& col = w.root().add<wb::Column>();
    auto& c = col.add<Fixed>(wb::Size{10, 10});
    c.layout().aspectRatio = 1.5f;
    SUBCASE("a preferred width") {
        c.layout().preferred.w = 120.f;
        const wb::Size m = col.measure({400, std::numeric_limits<float>::infinity()});
        CHECK(m.w == doctest::Approx(120));
        CHECK(m.h == doctest::Approx(80));
    }
    SUBCASE("a preferred height") {
        c.layout().preferred.h = 80.f;
        const wb::Size m = col.measure({400, std::numeric_limits<float>::infinity()});
        CHECK(m.w == doctest::Approx(120));
        CHECK(m.h == doctest::Approx(80));
    }
    SUBCASE("no preferred size: the natural width with the ratio") {
        c.s = {60, 10};
        const wb::Size m = col.measure({300, std::numeric_limits<float>::infinity()});
        CHECK(m.w == doctest::Approx(60));
        CHECK(m.h == doctest::Approx(40));
    }
    SUBCASE("a natural size that overflows shrinks with the ratio kept") {
        c.s = {600, 10};  // 600 x 400 with the ratio
        SUBCASE("too wide") {
            const wb::Size m = col.measure({300, std::numeric_limits<float>::infinity()});
            CHECK(m.w == doctest::Approx(300));
            CHECK(m.h == doctest::Approx(200));
        }
        SUBCASE("too tall") {
            const wb::Size m = col.measure({1000, 100});
            CHECK(m.w == doctest::Approx(150));
            CHECK(m.h == doctest::Approx(100));
        }
    }
    SUBCASE("a preferred axis clamped by max or min gives the other") {
        SUBCASE("max") {
            c.layout().preferred.w = 500.f;
            c.layout().maxSize = {150, 1000};
            const wb::Size m = col.measure({400, std::numeric_limits<float>::infinity()});
            CHECK(m.w == doctest::Approx(150));
            CHECK(m.h == doctest::Approx(100));
        }
        SUBCASE("min") {
            c.layout().preferred.h = 10.f;
            c.layout().minSize = {0, 40};
            const wb::Size m = col.measure({400, std::numeric_limits<float>::infinity()});
            CHECK(m.w == doctest::Approx(60));
            CHECK(m.h == doctest::Approx(40));
        }
    }
    SUBCASE("unbounded both ways keeps the measured width") {
        const float inf = std::numeric_limits<float>::infinity();
        const wb::Size m = col.measure({inf, inf});
        CHECK(m.w == doctest::Approx(10));
        CHECK(m.h == doctest::Approx(10.f / 1.5f));
    }
}

TEST_CASE("aspect in a Grid cell") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 200}});
    auto& g = w.root().add<wb::Grid>();
    g.setColumns({1, 1}).setRows({1});
    g.add<Fixed>(wb::Size{10, 10}).layout().gridColumn = 0;
    auto& c = g.add<Fixed>(wb::Size{10, 10});
    c.layout().gridColumn = 1;
    c.layout().aspectRatio = 2.f;
    ctx.update(0);
    // The cell is 200 x 200 at x 200: the 2:1 box is 200 x 100, centred down it.
    CHECK(c.bounds().x == doctest::Approx(200));
    CHECK(c.bounds().y == doctest::Approx(50));
    CHECK(c.bounds().w == doctest::Approx(200));
    CHECK(c.bounds().h == doctest::Approx(100));
}

TEST_CASE("aspect on a Canvas child") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 300}});
    auto& cv = w.root().add<wb::Canvas>();
    auto& c = cv.add<Fixed>(wb::Size{10, 10});
    c.layout().anchors = {0, 0, 1, 1};
    c.layout().aspectRatio = 1.f;
    ctx.update(0);
    // Anchored to the whole 400 x 300: a 300 x 300 square, centred across.
    CHECK(c.bounds().x == doctest::Approx(50));
    CHECK(c.bounds().y == doctest::Approx(0));
    CHECK(c.bounds().w == doctest::Approx(300));
    CHECK(c.bounds().h == doctest::Approx(300));
}

TEST_CASE("aspect 0, negative or NaN changes nothing") {
    for (const float ratio : {0.f, -1.f, std::numeric_limits<float>::quiet_NaN(),
                              std::numeric_limits<float>::infinity()}) {
        CAPTURE(ratio);
        wb::Context ctx; auto& w = ctx.createWindow({.size{300, 500}});
        auto& col = w.root().add<wb::Column>();
        auto& c = col.add<Fixed>(wb::Size{40, 30});
        c.layout().stretch = 1;
        c.layout().aspectRatio = ratio;
        auto& d = col.add<Fixed>(wb::Size{40, 30});
        d.layout().aspectRatio = ratio;
        d.layout().crossAlign = wb::Align::Center;
        ctx.update(0);
        CHECK(c.bounds().x == doctest::Approx(0));
        CHECK(c.bounds().y == doctest::Approx(0));
        CHECK(c.bounds().w == doctest::Approx(300));
        CHECK(c.bounds().h == doctest::Approx(470));
        CHECK(d.bounds().x == doctest::Approx(130));
        CHECK(d.bounds().w == doctest::Approx(40));
        CHECK(d.bounds().h == doctest::Approx(30));
        const wb::Size m = col.measure({300, std::numeric_limits<float>::infinity()});
        CHECK(m.w == doctest::Approx(40));
        CHECK(m.h == doctest::Approx(60));
    }
}

TEST_CASE("a square child with no preferred size leaves a Label beside it its natural width") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{600, 800}});
    auto& row = w.root().add<wb::Row>();
    auto& image = row.add<Fixed>(wb::Size{100, 100});
    image.layout().aspectRatio = 1.f;
    auto& label = row.add<wb::Label>("Now playing: a fairly long title");
    ctx.update(0);
    const float natural = label.measure({std::numeric_limits<float>::infinity(), std::numeric_limits<float>::infinity()}).w;
    REQUIRE(natural > 0.f);
    CHECK(label.bounds().w == doctest::Approx(natural));
    CHECK(label.bounds().x == doctest::Approx(100));
    CHECK(image.bounds().w == doctest::Approx(100));
    CHECK(image.bounds().h == doctest::Approx(100));
}

TEST_CASE("a Row's cross size follows an aspect child's resolved width") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{600, 800}});
    auto& row = w.root().add<wb::Row>();
    auto& c = row.add<Fixed>(wb::Size{10, 10});
    c.layout().aspectRatio = 1.f;
    SUBCASE("stretched, the cross room smaller than the width") {
        c.layout().stretch = 1;
        CHECK(row.measure({600, 200}).h == doctest::Approx(200));
        CHECK(row.measure({600, std::numeric_limits<float>::infinity()}).h == doctest::Approx(600));
    }
    SUBCASE("at its natural width") {
        c.s = {50, 50};
        CHECK(row.measure({600, 200}).h == doctest::Approx(50));
    }
}

TEST_CASE("a point-anchored Canvas child with a ratio keeps its natural size with the ratio") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 300}});
    auto& cv = w.root().add<wb::Canvas>();
    auto& c = cv.add<Fixed>(wb::Size{40, 10});
    c.layout().aspectRatio = 2.f;
    c.layout().offsets = {20, 30, 0, 0};
    ctx.update(0);
    CHECK(c.bounds().x == doctest::Approx(20));
    CHECK(c.bounds().y == doctest::Approx(30));
    CHECK(c.bounds().w == doctest::Approx(40));
    CHECK(c.bounds().h == doctest::Approx(20));
}

TEST_CASE("a stretched square in a Column leaves the spare height to the other stretch child") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 600}});
    auto& col = w.root().add<wb::Column>();
    col.setSpacing(0);
    auto& square = col.add<Fixed>(wb::Size{10, 10});
    square.layout().stretch = 3;
    square.layout().aspectRatio = 1.f;
    auto& other = col.add<Fixed>(wb::Size{10, 20});
    other.layout().stretch = 1;
    ctx.update(0);
    // A 3:1 share would give the square's slot 10 + 570 * 3 / 4 = 437.5; its box stops at the
    // column's width, 300, and the other child takes the rest.
    CHECK(square.bounds().y == doctest::Approx(0));
    CHECK(square.bounds().w == doctest::Approx(300));
    CHECK(square.bounds().h == doctest::Approx(300));
    CHECK(other.bounds().y == doctest::Approx(300));
    CHECK(other.bounds().h == doctest::Approx(300));
}

TEST_CASE("a stretched 2:1 box in a Row leaves the spare width to the other stretch child") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{600, 100}});
    auto& row = w.root().add<wb::Row>();
    row.setSpacing(0);
    auto& box = row.add<Fixed>(wb::Size{10, 10});
    box.layout().stretch = 1;
    box.layout().aspectRatio = 2.f;
    auto& other = row.add<Fixed>(wb::Size{10, 10});
    other.layout().stretch = 1;
    ctx.update(0);
    CHECK(box.bounds().x == doctest::Approx(0));
    CHECK(box.bounds().w == doctest::Approx(200));
    CHECK(box.bounds().h == doctest::Approx(100));
    CHECK(other.bounds().x == doctest::Approx(200));
    CHECK(other.bounds().w == doctest::Approx(400));
}

TEST_CASE("with no other child to take it, the spare room stays in the aspect child's slot") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 600}});
    auto& col = w.root().add<wb::Column>();
    col.setSpacing(0);
    auto& square = col.add<Fixed>(wb::Size{10, 10});
    square.layout().stretch = 1;
    square.layout().aspectRatio = 1.f;
    auto& capped = col.add<Fixed>(wb::Size{10, 20});
    capped.layout().stretch = 1;
    capped.layout().maxSize.h = 50;
    ctx.update(0);
    // The capped child stops at 50; the square's slot takes the other 550 and centres the box.
    CHECK(capped.bounds().h == doctest::Approx(50));
    CHECK(square.bounds().h == doctest::Approx(300));
    CHECK(square.bounds().y == doctest::Approx(125));
}
