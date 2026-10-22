#include <doctest/doctest.h>

#include <cmath>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/widget.hpp"

TEST_CASE("a timer fires once, in the first update at or past its due time") {
    wb::Context ctx; int n = 0;
    ctx.addTimer(0.1, [&] { ++n; });
    ctx.update(0.05); CHECK(n == 0);
    ctx.update(0.05); CHECK(n == 1);
    ctx.update(1.0);  CHECK(n == 1);
}
TEST_CASE("time sums only finite positive dt") {
    wb::Context ctx;
    ctx.update(0.5); ctx.update(std::nan("")); ctx.update(-1); ctx.update(INFINITY);
    CHECK(ctx.time() == 0.5);
}
TEST_CASE("timers fire in due order, ties by creation") {
    wb::Context ctx; std::string s;
    ctx.addTimer(0.2, [&] { s += 'c'; });
    ctx.addTimer(0.1, [&] { s += 'a'; });
    ctx.addTimer(0.1, [&] { s += 'b'; });
    ctx.update(1);
    CHECK(s == "abc");
}
TEST_CASE("cancelTimer prevents firing, also from another timer's callback, and ignores unknown ids") {
    wb::Context ctx; std::string s;
    auto a = ctx.addTimer(0.5, [&] { s += 'a'; });
    wb::TimerId c = wb::TimerId::Invalid;
    ctx.addTimer(0.1, [&] { s += 'x'; ctx.cancelTimer(c); });
    c = ctx.addTimer(0.2, [&] { s += 'c'; });
    ctx.cancelTimer(a);
    ctx.cancelTimer(wb::TimerId::Invalid);
    ctx.cancelTimer(static_cast<wb::TimerId>(9999));
    ctx.update(1);
    CHECK(s == "x");
    ctx.cancelTimer(c);  // already cancelled: ignored
    auto d = ctx.addTimer(0, [&] { s += 'd'; });
    ctx.update(0);
    CHECK(s == "xd");
    ctx.cancelTimer(d);  // already fired: ignored
    CHECK(!ctx.timeUntilNextTimer());
}
TEST_CASE("a zero-delay timer added by a timer callback fires on the next update") {
    wb::Context ctx; int outer = 0, inner = 0;
    ctx.addTimer(0, [&] { ++outer; ctx.addTimer(0, [&] { ++inner; }); });
    ctx.update(0); CHECK(outer == 1); CHECK(inner == 0);
    ctx.update(0); CHECK(inner == 1);
}
TEST_CASE("timeUntilNextTimer") {
    wb::Context ctx; CHECK(!ctx.timeUntilNextTimer());
    ctx.update(1); ctx.addTimer(0.25, [] {});
    CHECK(*ctx.timeUntilNextTimer() == doctest::Approx(0.25));
    ctx.update(0.1); CHECK(*ctx.timeUntilNextTimer() == doctest::Approx(0.15));
    ctx.update(1);
    CHECK(!ctx.timeUntilNextTimer());
    ctx.addTimer(0, [] {});
    CHECK(*ctx.timeUntilNextTimer() == 0.0);
}
TEST_CASE("addTimer rejects an empty callback or an infinite delay, NaN or negative delay is 0") {
    wb::Context ctx; CHECK(ctx.addTimer(1, {}) == wb::TimerId::Invalid);
    CHECK(ctx.addTimer(INFINITY, [] {}) == wb::TimerId::Invalid);
    CHECK(!ctx.timeUntilNextTimer());
    int n = 0;
    CHECK(ctx.addTimer(std::nan(""), [&] { ++n; }) != wb::TimerId::Invalid);
    CHECK(ctx.addTimer(-5, [&] { ++n; }) != wb::TimerId::Invalid);
    ctx.update(0); CHECK(n == 2);
}
TEST_CASE("timers run after posted jobs, inside a dispatch scope") {
    wb::Context ctx; auto& w = ctx.createWindow({});
    auto& child = w.root().add<wb::Widget>();
    bool destroyed = false, wasDispatching = false, aliveInCallback = false;
    child.destroyed.connect([&] { destroyed = true; });
    std::string s;
    ctx.addTimer(0, [&] {
        s += 't'; wasDispatching = ctx.dispatching();
        child.remove();
        aliveInCallback = !destroyed;
    });
    ctx.post([&] { s += 'j'; });
    ctx.update(0);
    CHECK(s == "jt");
    CHECK(wasDispatching);
    CHECK(aliveInCallback);
    CHECK(destroyed);
    CHECK_FALSE(ctx.dispatching());
}
TEST_CASE("a throwing timer propagates and the other due timers fire on the next update") {
    wb::Context ctx; std::string s;
    ctx.addTimer(0.1, [&] { s += 'a'; });
    ctx.addTimer(0.2, [&] { throw std::runtime_error("boom"); });
    ctx.addTimer(0.3, [&] { s += 'c'; });
    CHECK_THROWS_AS(ctx.update(1), std::runtime_error);
    CHECK_FALSE(ctx.dispatching());
    CHECK(s == "a");
    ctx.update(0);
    CHECK(s == "ac");
    CHECK(!ctx.timeUntilNextTimer());
}
TEST_CASE("~Context drops pending timers unrun") {
    auto token = std::make_shared<int>(0); int n = 0;
    {
        wb::Context ctx;
        ctx.addTimer(0, [&n, token] { ++n; });
        CHECK(token.use_count() == 2);
    }
    CHECK(n == 0);
    CHECK(token.use_count() == 1);
}

TEST_CASE("addTimer returns Invalid when time plus delay is not finite") {
    wb::Context ctx;
    CHECK(ctx.addTimer(1e308 * 10, [] {}) == wb::TimerId::Invalid);
    ctx.update(1e308);
    CHECK(ctx.addTimer(1e308, [] {}) == wb::TimerId::Invalid);
    CHECK_FALSE(ctx.timeUntilNextTimer().has_value());
}
TEST_CASE("a self-re-adding timer skips missed periods after a large dt") {
    wb::Context ctx; int n = 0;
    std::function<void()> tick = [&] { ++n; ctx.addTimer(0.25, tick); };
    ctx.addTimer(0.25, tick);
    ctx.update(1.0);  CHECK(n == 1);  // four periods elapsed, one firing
    ctx.update(0.0);  CHECK(n == 1);
    ctx.update(0.25); CHECK(n == 2);
}
TEST_CASE("a timer firing does not request a redraw unless the callback does") {
    wb::Context ctx; ctx.createWindow({.size{10, 10}});
    ctx.update(0);
    wb::test::clearRedraw(ctx);
    ctx.addTimer(0.1, [] {});
    ctx.update(1);
    CHECK_FALSE(ctx.needsRedraw());
    ctx.addTimer(0.1, [&] { ctx.requestRedraw(); });
    ctx.update(1);
    CHECK(ctx.needsRedraw());
}
