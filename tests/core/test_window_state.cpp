// Window state (gap batch 6): the requests forward to the platform, and state() is only ever what
// applyState reported.
#include <stdexcept>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

#include "test_support.hpp"
#include "widgetbox/context.hpp"

using wb::Window;
using wb::WindowState;

namespace {
struct StateFixture {
    wb::test::FakePlatform p;
    wb::Context ctx;
    Window& w;
    std::vector<WindowState> seen;
    StateFixture() : w(ctx.createWindow({.size{320, 200}})) {
        p.caps.windowStates = true;
        ctx.setPlatform(&p);
        w.stateChanged.connect([this](WindowState s) { seen.push_back(s); });
    }
};
}  // namespace

TEST_CASE("window state: each request reaches the platform and changes nothing by itself") {
    StateFixture f;
    f.w.maximize();
    f.w.minimize();
    f.w.restore();
    f.w.setFullscreen(true);
    f.w.setFullscreen(false);
    using P = std::pair<wb::WindowId, WindowState>;
    CHECK(f.p.stateRequests == std::vector<P>{{f.w.id(), WindowState::Maximized},
                                              {f.w.id(), WindowState::Minimized},
                                              {f.w.id(), WindowState::Normal}});
    using B = std::pair<wb::WindowId, bool>;
    CHECK(f.p.fullscreenRequests == std::vector<B>{{f.w.id(), true}, {f.w.id(), false}});
    CHECK(f.w.state() == WindowState::Normal);
    CHECK_FALSE(f.w.isFullscreen());
    CHECK(f.seen.empty());
}

TEST_CASE("window state: applyState reports each real change once") {
    StateFixture f;
    f.w.applyState(WindowState::Normal);  // no change
    CHECK(f.seen.empty());
    f.w.applyState(WindowState::Maximized);  // the user pressed the window's own button
    CHECK(f.w.state() == WindowState::Maximized);
    f.w.applyState(WindowState::Maximized);
    f.w.applyState(WindowState::Fullscreen);
    CHECK(f.w.isFullscreen());
    f.w.applyState(WindowState::Maximized);
    CHECK(f.seen == std::vector<WindowState>{WindowState::Maximized, WindowState::Fullscreen, WindowState::Maximized});
}

TEST_CASE("window state: a request the window already seems to satisfy still reaches the platform") {
    // On then off before the platform has applied the first: state() still says Normal, and the
    // second request must win.
    StateFixture f;
    f.w.setFullscreen(true);
    f.w.setFullscreen(false);
    REQUIRE(f.p.fullscreenRequests.size() == 2);
    CHECK_FALSE(f.p.fullscreenRequests[1].second);
    f.w.applyState(WindowState::Fullscreen);  // the platform catches up with both
    f.w.applyState(WindowState::Normal);
    CHECK(f.w.state() == WindowState::Normal);
}

TEST_CASE("window state: without a platform, or one without the capability, nothing happens") {
    wb::Context ctx;
    Window& w = ctx.createWindow({});
    w.setFullscreen(true);
    w.maximize();
    w.minimize();
    w.restore();
    CHECK(w.state() == WindowState::Normal);
    wb::test::FakePlatform p;
    ctx.setPlatform(&p);
    w.setFullscreen(true);
    w.maximize();
    CHECK(p.stateRequests.empty());
    CHECK(p.fullscreenRequests.empty());
}

TEST_CASE("window state: a platform that throws counts as unsupported") {
    StateFixture f;
    f.p.throwOnState = true;
    CHECK_NOTHROW(f.w.setFullscreen(true));
    CHECK_NOTHROW(f.w.maximize());
    CHECK(f.w.state() == WindowState::Normal);
}

TEST_CASE("window state: a Preview window has no state requests") {
    StateFixture f;
    Window& ghost = f.ctx.createWindow({.detached = true, .kind = wb::WindowKind::Preview});
    ghost.maximize();
    ghost.setFullscreen(true);
    CHECK(f.p.stateRequests.empty());
    CHECK(f.p.fullscreenRequests.empty());
}

TEST_CASE("window state: a stateChanged slot may destroy the window") {
    StateFixture f;
    Window& d = f.ctx.createWindow({.detached = true});
    int later = 0;
    d.stateChanged.connect([&](WindowState) { f.ctx.destroyWindow(d); });
    d.stateChanged.connect([&](WindowState) { ++later; });  // the window lives until the emit ends
    d.applyState(WindowState::Fullscreen);
    CHECK(later == 1);
    CHECK(f.ctx.windows().size() == 1);
    CHECK(f.p.destroyed.size() == 1);
}

TEST_CASE("window state: a stateChanged slot that asks again settles, each slot seeing the changes in order") {
    StateFixture f;
    // A platform that applies at once, from inside the request.
    f.p.onFullscreen = [&](wb::WindowId, bool on) {
        f.w.applyState(on ? WindowState::Fullscreen : WindowState::Normal);
    };
    // Connected after the fixture's own slot, and before `later`.
    f.w.stateChanged.connect([&](WindowState) { f.w.setFullscreen(true); });  // insists on it
    std::vector<WindowState> later;
    f.w.stateChanged.connect([&](WindowState s) { later.push_back(s); });
    f.w.applyState(WindowState::Maximized);
    const std::vector<WindowState> expected{WindowState::Maximized, WindowState::Fullscreen};
    CHECK(f.seen == expected);
    CHECK(later == expected);
    CHECK(f.w.isFullscreen());
}

TEST_CASE("window state: a throwing slot leaves the state applied and later changes reported") {
    StateFixture f;
    bool fail = true;
    f.w.stateChanged.connect([&](WindowState) {
        if (std::exchange(fail, false)) throw std::runtime_error("slot");
    });
    CHECK_THROWS_AS(f.w.applyState(WindowState::Maximized), std::runtime_error);
    CHECK(f.w.state() == WindowState::Maximized);
    f.w.applyState(WindowState::Normal);
    CHECK(f.seen.size() == 2);
}

TEST_CASE("window state: a detached window re-homed on another platform starts Normal and asks for its state again") {
    StateFixture f;
    Window& d = f.ctx.createWindow({.detached = true});
    d.applyState(WindowState::Fullscreen);
    std::vector<WindowState> seen;
    d.stateChanged.connect([&](WindowState s) { seen.push_back(s); });
    wb::test::FakePlatform next;
    next.caps.windowStates = true;
    f.ctx.setPlatform(&next);
    CHECK(d.state() == WindowState::Normal);
    CHECK(seen == std::vector<WindowState>{WindowState::Normal});
    REQUIRE(next.fullscreenRequests.size() == 1);
    CHECK(next.fullscreenRequests[0] == std::pair{d.id(), true});
    f.ctx.setPlatform(nullptr);
}

TEST_CASE("window state: each request returns whether the platform took it") {
    StateFixture f;
    CHECK(f.w.setFullscreen(true));
    CHECK(f.w.maximize());
    CHECK(f.w.minimize());
    CHECK(f.w.restore());
    f.p.refuseStates = true;
    CHECK_FALSE(f.w.setFullscreen(true));
    CHECK_FALSE(f.w.maximize());
    CHECK_FALSE(f.w.minimize());
    CHECK_FALSE(f.w.restore());
    f.p.refuseStates = false;
    f.p.throwOnState = true;
    CHECK_FALSE(f.w.setFullscreen(true));
    CHECK_FALSE(f.w.maximize());
    f.p.throwOnState = false;
    f.p.caps.windowStates = false;
    CHECK_FALSE(f.w.setFullscreen(true));
    CHECK_FALSE(f.w.restore());
    wb::Context bare;
    CHECK_FALSE(bare.createWindow({}).setFullscreen(true));
}

TEST_CASE("window state: a detached window floating in its host asks the platform nothing") {
    wb::test::FakePlatform p;
    p.multi = false;  // no OS window per detached window: it floats
    p.caps.windowStates = true;
    p.caps.windowLimits = true;
    wb::Context ctx;
    ctx.createWindow({.size{800, 600}});
    ctx.setPlatform(&p);
    Window& d = ctx.createWindow({.size{200, 100}, .detached = true});
    REQUIRE(p.created.empty());
    CHECK_FALSE(d.setFullscreen(true));
    CHECK_FALSE(d.maximize());
    CHECK_FALSE(d.minimize());
    CHECK_FALSE(d.restore());
    d.setMinSize({100, 50});
    d.setWindowSize({300, 200});
    CHECK(p.fullscreenRequests.empty());
    CHECK(p.stateRequests.empty());
    CHECK(p.limitCalls.empty());
    CHECK(p.sizeRequests.empty());
    ctx.setPlatform(nullptr);
}

TEST_CASE("window state: an error a stateChanged slot defers while setPlatform re-homes a window throws from setPlatform") {
    StateFixture f;
    Window& d = f.ctx.createWindow({.detached = true});
    d.applyState(WindowState::Maximized);
    wb::test::FakePlatform next;
    next.caps.windowStates = true;
    wb::Context& ctx = f.ctx;
    // The slot destroys the window it is told about; inside setPlatform's dispatch scope that waits,
    // and the new platform's destroyWindow then fails: an error deferred, not thrown by the slot.
    d.stateChanged.connect([&ctx, &d, &next](WindowState) {
        next.throwOnDestroy = true;
        ctx.destroyWindow(d);
    });
    CHECK_THROWS_WITH_AS(f.ctx.setPlatform(&next), "destroyWindow failed", std::runtime_error);
    next.throwOnDestroy = false;
    CHECK_NOTHROW(f.ctx.update(0));  // not kept for a later update
    f.ctx.setPlatform(nullptr);
}
