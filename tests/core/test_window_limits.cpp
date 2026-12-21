// Window size limits (gap batch 6): cleaned and ordered by the Window, applied by the platform.
#include <limits>

#include <doctest/doctest.h>

#include "test_support.hpp"
#include "widgetbox/context.hpp"

using wb::Size;
using wb::Window;
using wb::WindowLimits;

namespace {
struct LimitsFixture {
    wb::test::FakePlatform p;
    wb::Context ctx;
    Window& w;
    LimitsFixture() : w(ctx.createWindow({.size{320, 200}})) {
        p.caps.windowLimits = true;
        ctx.setPlatform(&p);
    }
    WindowLimits last() const {
        REQUIRE_FALSE(p.limitCalls.empty());
        return p.limitCalls.back().second;
    }
};
}  // namespace

TEST_CASE("window limits: the setters forward and a zero side is no limit") {
    LimitsFixture f;
    CHECK(f.p.limitCalls.empty());  // nothing asked, nothing sent
    CHECK(f.w.minSize() == Size{});
    CHECK(f.w.maxSize() == Size{});
    CHECK(f.w.resizable());
    f.w.setMinSize({640, 0});
    CHECK(f.w.minSize() == Size{640, 0});
    CHECK(f.last() == WindowLimits{.min{640, 0}});
    f.w.setMaxSize({0, 900});
    CHECK(f.last() == WindowLimits{.min{640, 0}, .max{0, 900}});
    f.w.setResizable(false);
    CHECK_FALSE(f.w.resizable());
    CHECK(f.last() == WindowLimits{.min{640, 0}, .max{0, 900}, .resizable = false});
    CHECK(f.p.limitCalls.size() == 3);
    f.w.setResizable(false);  // no change
    f.w.setMinSize({640, 0});
    CHECK(f.p.limitCalls.size() == 3);
    CHECK(f.w.size() == Size{320, 200});  // it follows the platform's report only
}

TEST_CASE("window limits: a maximum below the minimum counts as the minimum, whatever the order") {
    LimitsFixture f;
    f.w.setMaxSize({400, 300});
    f.w.setMinSize({640, 200});
    CHECK(f.w.maxSize() == Size{640, 300});
    CHECK(f.last() == WindowLimits{.min{640, 200}, .max{640, 300}});
    // The maximum that was asked for comes back with a lower minimum.
    f.w.setMinSize({100, 100});
    CHECK(f.w.maxSize() == Size{400, 300});
    CHECK(f.last().max == Size{400, 300});
}

TEST_CASE("window limits: NaN, infinite and negative values are no limit") {
    LimitsFixture f;
    constexpr float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    f.w.setMinSize({100, 100});
    f.w.setMinSize({nan, -5});
    CHECK(f.w.minSize() == Size{});
    f.w.setMaxSize({inf, 50});
    CHECK(f.w.maxSize() == Size{0, 50});
    CHECK(f.last() == WindowLimits{.max{0, 50}});
    Window& d = f.ctx.createWindow({.detached = true, .limits{.min{-1, 80}, .max{nan, 20}}});
    CHECK(d.minSize() == Size{0, 80});
    CHECK(d.maxSize() == Size{0, 80});
    CHECK(f.p.createdDescs.back().limits == WindowLimits{.min{0, 80}, .max{0, 80}});
}

TEST_CASE("window limits: setWindowSize asks within the limits, also when not resizable") {
    LimitsFixture f;
    f.w.setResizable(false);
    f.w.setWindowSize({500, 400});
    REQUIRE(f.p.sizeRequests.size() == 1);
    CHECK(f.p.sizeRequests[0].second == Size{500, 400});
    CHECK(f.w.size() == Size{320, 200});  // until the platform reports it
    f.w.setMinSize({640, 100});
    f.w.setMaxSize({0, 300});
    f.w.setWindowSize({500, 400});
    CHECK(f.p.sizeRequests.back().second == Size{640, 300});
    CHECK(f.p.rects.empty());  // never moved
    f.w.setWindowSize({0, 100});
    f.w.setWindowSize({100, std::numeric_limits<float>::quiet_NaN()});
    f.w.setWindowSize({-3, 100});
    CHECK(f.p.sizeRequests.size() == 2);
}

TEST_CASE("window limits: without a platform, or without the capability, the values are only kept") {
    wb::Context ctx;
    Window& w = ctx.createWindow({.size{320, 200}});
    w.setMinSize({640, 480});
    w.setWindowSize({700, 500});
    CHECK(w.minSize() == Size{640, 480});
    CHECK(w.size() == Size{320, 200});
    wb::test::FakePlatform none;
    ctx.setPlatform(&none);
    w.setMaxSize({800, 600});
    w.setWindowSize({700, 500});
    CHECK(none.limitCalls.empty());
    CHECK(none.sizeRequests.empty());
    // A platform set later gets them.
    wb::test::FakePlatform p;
    p.caps.windowLimits = true;
    ctx.setPlatform(&p);
    REQUIRE(p.limitCalls.size() == 1);
    CHECK(p.limitCalls[0].second == WindowLimits{.min{640, 480}, .max{800, 600}});
    ctx.setPlatform(nullptr);
}

TEST_CASE("window limits: a detached window starts with WindowDesc's and keeps them on another platform") {
    LimitsFixture f;
    const WindowLimits limits{.min{200, 100}, .max{900, 800}, .resizable = false};
    Window& d = f.ctx.createWindow({.detached = true, .limits = limits});
    CHECK(d.minSize() == Size{200, 100});
    CHECK_FALSE(d.resizable());
    CHECK(f.p.createdDescs.back().limits == limits);
    CHECK(f.p.limitCalls.empty());
    d.setResizable(true);
    wb::test::FakePlatform next;
    next.caps.windowLimits = true;
    f.ctx.setPlatform(&next);
    REQUIRE(next.createdDescs.size() == 1);
    CHECK(next.createdDescs[0].limits == WindowLimits{.min{200, 100}, .max{900, 800}});
    f.ctx.setPlatform(nullptr);
}

TEST_CASE("window limits: a Preview window ignores them") {
    LimitsFixture f;
    f.p.caps.previewWindows = true;
    Window& ghost =
        f.ctx.createWindow({.size{50, 20}, .detached = true, .kind = wb::WindowKind::Preview, .limits{.min{640, 480}}});
    CHECK(f.p.createdDescs.back().limits == WindowLimits{});
    ghost.setMinSize({640, 480});
    ghost.setResizable(false);
    ghost.setWindowSize({700, 500});
    CHECK(ghost.minSize() == Size{});
    CHECK(f.p.limitCalls.empty());
    CHECK(f.p.sizeRequests.empty());
}

TEST_CASE("window limits: setScreenRect's immediate size keeps within them") {
    LimitsFixture f;
    f.w.setMinSize({640, 480});
    f.w.setMaxSize({1000, 0});
    f.w.setScreenRect({10, 20, 320, 200});
    CHECK(f.w.size() == Size{640, 480});
    f.w.setScreenRect({10, 20, 2000, 900});
    CHECK(f.w.size() == Size{1000, 900});
    // Without the capability the size is what was asked, as before.
    f.p.caps.windowLimits = false;
    f.w.setScreenRect({10, 20, 320, 200});
    CHECK(f.w.size() == Size{320, 200});
}

TEST_CASE("window limits: a window created with them starts within them") {
    wb::test::FakePlatform p;
    p.caps.windowLimits = true;
    wb::Context ctx;
    ctx.setPlatform(&p);
    Window& small = ctx.createWindow({.size{100, 100}, .limits{.min{300, 200}}});
    CHECK(small.size() == Size{300, 200});
    Window& big = ctx.createWindow({.size{900, 900}, .limits{.min{300, 200}, .max{500, 0}}});
    CHECK(big.size() == Size{500, 900});
    ctx.setPlatform(nullptr);
    Window& loose = ctx.createWindow({.size{100, 100}, .limits{.min{300, 200}}});  // no platform
    CHECK(loose.size() == Size{100, 100});
}
