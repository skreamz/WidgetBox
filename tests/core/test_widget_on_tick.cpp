#include <doctest/doctest.h>

#include <memory>
#include <vector>

#include "widgetbox/animation.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"

namespace {

struct Fixture {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{400, 300}});
    Fixture() { ctx.update(0); }
};

// Overrides tick: counts its ticks and keeps ticking.
struct OwnTick : wb::Widget {
    int n = 0;
    bool tick(float) override {
        ++n;
        return true;
    }
};

// Sets its handler in its constructor, before it is in any window.
struct EarlyTick : wb::Widget {
    int n = 0;
    EarlyTick() {
        onTick([this](float) {
            ++n;
            return true;
        });
    }
};

}  // namespace

TEST_CASE("onTick runs each update with dt until it returns false") {
    Fixture f;
    auto& w = f.win.root().add<wb::Widget>();
    std::vector<float> dts;
    w.onTick([&](float dt) {
        dts.push_back(dt);
        return dts.size() < 3;
    });
    CHECK(w.isTicking());
    f.ctx.update(0.1);
    f.ctx.update(0.2);
    f.ctx.update(0.05);
    f.ctx.update(0.1);  // returned false last time: not called
    REQUIRE(dts.size() == 3);
    CHECK(dts[0] == doctest::Approx(0.1));
    CHECK(dts[1] == doctest::Approx(0.2));
    CHECK(dts[2] == doctest::Approx(0.05));
    CHECK_FALSE(w.isTicking());
    // Setting it again starts it again.
    w.onTick([&](float dt) {
        dts.push_back(dt);
        return false;
    });
    f.ctx.update(0.1);
    CHECK(dts.size() == 4);
}

TEST_CASE("dt is scaled by the animator time scale and none runs at time scale 0") {
    Fixture f;
    auto& w = f.win.root().add<wb::Widget>();
    std::vector<float> dts;
    w.onTick([&](float dt) {
        dts.push_back(dt);
        return true;
    });
    f.ctx.animator().setTimeScale(2);
    f.ctx.update(0.1);
    REQUIRE(dts.size() == 1);
    CHECK(dts[0] == doctest::Approx(0.2));
    f.ctx.animator().setTimeScale(0);
    f.ctx.update(0.1);
    f.ctx.update(0.1);
    CHECK(dts.size() == 1);
    f.ctx.animator().setTimeScale(1);
    f.ctx.update(0.1);
    CHECK(dts.size() == 2);
}

TEST_CASE("an empty function stops it") {
    Fixture f;
    auto& w = f.win.root().add<wb::Widget>();
    int n = 0;
    w.onTick([&](float) {
        ++n;
        return true;
    });
    f.ctx.update(0.1);
    CHECK(n == 1);
    w.onTick({});
    f.ctx.update(0.1);
    f.ctx.update(0.1);
    CHECK(n == 1);
    CHECK_FALSE(w.isTicking());
}

TEST_CASE("a subclass tick override still runs and the handler is not called") {
    Fixture f;
    auto& w = f.win.root().add<OwnTick>();
    int handler = 0;
    w.onTick([&](float) {
        ++handler;
        return true;
    });
    f.ctx.update(0.1);
    f.ctx.update(0.1);
    CHECK(w.n == 2);
    CHECK(handler == 0);
}

TEST_CASE("onTick handler destroying its widget") {
    Fixture f;
    auto& w = f.win.root().add<wb::Widget>();
    int n = 0;
    w.onTick([&](float) {
        ++n;
        w.remove();
        return true;
    });
    f.ctx.update(0.1);
    CHECK(n == 1);
    CHECK(f.win.root().children().empty());
    f.ctx.update(0.1);
    f.ctx.update(0.1);
    CHECK(n == 1);
}

TEST_CASE("onTick handler replacing itself keeps the new handler") {
    Fixture f;
    auto& w = f.win.root().add<wb::Widget>();
    int first = 0, second = 0;
    w.onTick([&](float) {
        ++first;
        w.onTick([&](float) {
            ++second;
            return true;
        });
        return false;  // the old handler is done; the new one carries on
    });
    f.ctx.update(0.1);
    f.ctx.update(0.1);
    f.ctx.update(0.1);
    CHECK(first == 1);
    CHECK(second == 2);
    CHECK(w.isTicking());
}

TEST_CASE("onTick before the widget is in a window starts when it is added") {
    Fixture f;
    auto& w = f.win.root().add<EarlyTick>();
    CHECK(w.isTicking());
    f.ctx.update(0.1);
    f.ctx.update(0.1);
    CHECK(w.n == 2);
}
