#include <doctest/doctest.h>

#include <cmath>
#include <memory>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/animation.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/timer.hpp"
#include "widgetbox/transients.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"

// Gap 29: Widget::setTimeScale scales a subtree's ticks, animation instances, style and theme
// transitions, exits and transients; timers stay on the unscaled app clock.

using doctest::Approx;

namespace {

constexpr wb::Color kRed{255, 0, 0, 255};
constexpr wb::Color kBlue{0, 0, 255, 255};

// Opacity `from` to `to` over `seconds`, linear.
std::shared_ptr<wb::Animation> fade(float from = 0, float to = 1, float seconds = 1, int repeat = 0) {
    auto a = std::make_shared<wb::Animation>();
    a->name = "fade";
    a->tracks.push_back({.property = wb::AnimProperty::Opacity, .duration = seconds,
                         .keys = {wb::AnimationKey{.at = 0, .value = from}, wb::AnimationKey{.at = 1, .value = to}}});
    a->repeat = repeat;
    return a;
}

struct Fixture {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{400, 300}});
    wb::Column& frozen = win.root().add<wb::Column>();
    wb::Column& open = win.root().add<wb::Column>();
    Fixture() { ctx.update(0); }
};

}  // namespace

TEST_CASE("setTimeScale defaults to 1 and timeScale returns what was set") {
    Fixture f;
    auto& w = f.frozen.add<wb::Panel>();
    CHECK(w.timeScale() == 1);
    CHECK(w.effectiveTimeScale() == 1);
    CHECK(&f.frozen.setTimeScale(0.5f) == &f.frozen);
    CHECK(f.frozen.timeScale() == 0.5f);
    CHECK(w.timeScale() == 1);
    CHECK(w.effectiveTimeScale() == Approx(0.5));
    w.setTimeScale(4);
    CHECK(w.effectiveTimeScale() == Approx(2));
    f.ctx.animator().setTimeScale(0.25f);
    CHECK(w.effectiveTimeScale() == Approx(0.5));
    // Outside a window there is no global scale: the product up the tree.
    wb::Panel loose;
    loose.setTimeScale(3);
    CHECK(loose.effectiveTimeScale() == Approx(3));
}

TEST_CASE("onTick dt is scaled by the subtree and the global scale") {
    Fixture f;
    auto& w = f.frozen.add<wb::Widget>();
    std::vector<float> dts;
    w.onTick([&](float dt) {
        dts.push_back(dt);
        return true;
    });
    f.frozen.setTimeScale(0.5f);
    f.ctx.animator().setTimeScale(0.5f);
    f.ctx.update(0.4);
    REQUIRE(dts.size() == 1);
    CHECK(dts[0] == Approx(0.1));
    CHECK(w.effectiveTimeScale() == Approx(0.25));
    // Changing an ancestor's scale reaches the descendant at once.
    f.frozen.setTimeScale(2);
    f.ctx.update(0.4);
    REQUIRE(dts.size() == 2);
    CHECK(dts[1] == Approx(0.4));
    // At 0 the tick does not run, and resumes with no time banked.
    f.frozen.setTimeScale(0);
    f.ctx.update(0.4);
    CHECK(dts.size() == 2);
    CHECK(w.isTicking());
    f.frozen.setTimeScale(1);
    f.ctx.update(0.2);
    REQUIRE(dts.size() == 3);
    CHECK(dts[2] == Approx(0.1));
}

TEST_CASE("time scale 0 freezes an animation instance and a theme transition in the subtree only") {
    auto t1 = std::make_shared<wb::Theme>(*wb::themes::dark());
    t1->rule({"Panel"}, {.background = kRed});
    auto t2 = std::make_shared<wb::Theme>(*wb::themes::dark());
    t2->rule({"Panel"}, {.background = kBlue});
    wb::Context ctx;
    ctx.setTheme(t1);
    wb::Window& win = ctx.createWindow({.size{400, 300}});
    auto& frozen = win.root().add<wb::Column>();
    auto& inside = frozen.add<wb::Panel>();
    auto& outside = win.root().add<wb::Panel>();
    ctx.update(0);
    REQUIRE(inside.style().background == kRed);
    frozen.setTimeScale(0);
    auto hi = ctx.animator().start(inside, fade());
    auto ho = ctx.animator().start(outside, fade());
    ctx.setTheme(t2, 1.f);
    ctx.update(0.5);
    CHECK(inside.opacity() == 0);
    CHECK(outside.opacity() == Approx(0.5));
    CHECK(inside.style().background == kRed);
    CHECK(outside.style().background != kRed);
    CHECK(outside.style().background != kBlue);
    ctx.update(1);
    CHECK(inside.opacity() == 0);
    CHECK(hi.running());
    CHECK_FALSE(ho.running());
    CHECK(outside.style().background == kBlue);
    CHECK(inside.style().background == kRed);
    // Thawed, both continue from where they were.
    frozen.setTimeScale(1);
    ctx.update(0.5);
    CHECK(inside.opacity() == Approx(0.5));
    CHECK(inside.style().background != kRed);
    CHECK(inside.style().background != kBlue);
    ctx.update(0.6);
    CHECK_FALSE(hi.running());
    CHECK(inside.style().background == kBlue);
}

TEST_CASE("a half time scale slows a state transition in the subtree") {
    auto t = std::make_shared<wb::Theme>(*wb::themes::dark());
    t->rule({"Panel"}, {.background = kRed, .transitionSeconds = 1.f, .transitionEase = wb::Easing{wb::Ease::Linear}});
    t->rule({.type = "Panel", .states = wb::WidgetStates{wb::WidgetState::Disabled}}, {.background = kBlue});
    wb::Context ctx;
    ctx.setTheme(t);
    wb::Window& win = ctx.createWindow({.size{400, 300}});
    auto& slow = win.root().add<wb::Column>();
    auto& a = slow.add<wb::Panel>();
    auto& b = win.root().add<wb::Panel>();
    ctx.update(0);
    REQUIRE(a.style().background == kRed);
    slow.setTimeScale(0.5f);
    a.setEnabled(false);
    b.setEnabled(false);
    ctx.update(0);
    ctx.update(1);
    CHECK(b.style().background == kBlue);
    CHECK(a.style().background != kBlue);
    CHECK(a.style().background != kRed);
    ctx.update(1);
    CHECK(a.style().background == kBlue);
}

TEST_CASE("a frozen subtree freezes its exit ghost and its transients") {
    auto t = std::make_shared<wb::Theme>(*wb::themes::dark());
    t->rule({"Button"}, {.onDisappear = fade(1, 0, 0.5f)});
    wb::Context ctx;
    ctx.setTheme(t);
    wb::Window& win = ctx.createWindow({.size{400, 300}});
    auto& frozen = win.root().add<wb::Column>();
    auto& button = frozen.add<wb::Button>("go");
    auto& layer = frozen.add<wb::TransientLayer>();
    ctx.update(0);
    REQUIRE(layer.spawnNumber(wb::Vec2{10, 10}, 5));
    ctx.update(0);
    frozen.setTimeScale(0);
    button.setVisible(false);
    REQUIRE(button.exiting());
    for (int i = 0; i < 20; ++i) ctx.update(1);  // far past the exit cap and a transient's life
    CHECK(button.exiting());
    CHECK(button.opacity() == 1);
    CHECK(layer.liveCount() == 1);
    frozen.setTimeScale(1);
    ctx.update(0.25);
    CHECK(button.opacity() == Approx(0.5));
    ctx.update(0.3);
    CHECK_FALSE(button.exiting());
    ctx.update(10);
    CHECK(layer.liveCount() == 0);
}

TEST_CASE("a widget moved out of a frozen subtree resumes at once") {
    Fixture f;
    auto& w = f.frozen.add<wb::Panel>();
    auto& child = w.add<wb::Widget>();
    int ticks = 0;
    child.onTick([&](float) {
        ++ticks;
        return true;
    });
    f.frozen.setTimeScale(0);
    auto h = f.ctx.animator().start(w, fade());
    f.ctx.update(0.5);
    CHECK(w.opacity() == 0);
    CHECK(ticks == 0);
    CHECK(child.effectiveTimeScale() == 0);
    REQUIRE(w.moveTo(f.open));
    CHECK(w.effectiveTimeScale() == 1);
    CHECK(child.effectiveTimeScale() == 1);
    f.ctx.update(0.25);
    CHECK(w.opacity() == Approx(0.25));
    CHECK(ticks == 1);
    // And moved back in, it freezes again.
    REQUIRE(w.moveTo(f.frozen));
    CHECK(child.effectiveTimeScale() == 0);
    f.ctx.update(0.25);
    CHECK(w.opacity() == Approx(0.25));
    CHECK(ticks == 1);
    CHECK(h.running());
}

TEST_CASE("NaN, negative and infinite scales count as 0") {
    Fixture f;
    auto& w = f.frozen.add<wb::Panel>();
    f.ctx.animator().start(w, fade());
    for (float bad : {NAN, -1.f, -INFINITY, INFINITY}) {
        f.frozen.setTimeScale(bad);
        CHECK(f.frozen.timeScale() == 0);
        CHECK(w.effectiveTimeScale() == 0);
        f.ctx.update(0.1);
        CHECK(w.opacity() == 0);
    }
    // A huge but finite product stays finite, and a huge dt stays finite with it.
    f.frozen.setTimeScale(3e38f);
    w.setTimeScale(3e38f);
    CHECK(std::isfinite(w.effectiveTimeScale()));
    f.ctx.update(0.1);
    CHECK(w.opacity() == 1);
}

TEST_CASE("timers ignore the subtree time scale") {
    Fixture f;
    auto& w = f.frozen.add<wb::Widget>();
    f.frozen.setTimeScale(0);
    int fired = 0, repeats = 0, raw = 0;
    wb::Timer timer(f.ctx);
    // Code of a frozen widget starts them.
    w.onTick([&](float) { return true; });
    timer.start(0.5, [&] { ++fired; });
    wb::Timer rep(f.ctx);
    rep.startRepeating(0.25, [&] { ++repeats; });
    f.ctx.addTimer(0.5, [&] { ++raw; });
    f.ctx.update(0.6);
    CHECK(fired == 1);
    CHECK(raw == 1);
    CHECK(repeats == 1);
    f.ctx.update(0.25);
    CHECK(repeats == 2);
    // And the next-wake time still reports a timer's due time.
    REQUIRE(f.ctx.timeUntilNextTimer());
    CHECK(*f.ctx.timeUntilNextTimer() == Approx(0.15));  // the repeat due at 1.0
}

TEST_CASE("a frozen subtree does not keep the app awake") {
    Fixture f;
    auto& w = f.frozen.add<wb::Panel>();
    auto& ticker = f.frozen.add<wb::Widget>();
    ticker.onTick([](float) { return true; });
    f.ctx.animator().start(w, fade(0, 1, 1, -1));  // endless, drawn
    auto delayed = fade();
    delayed->delay = 2;
    f.ctx.animator().start(f.frozen.add<wb::Panel>(), delayed);
    f.ctx.update(0.1);
    REQUIRE(f.ctx.timeUntilNextTimer());
    CHECK(*f.ctx.timeUntilNextTimer() == 0);
    f.frozen.setTimeScale(0);
    f.ctx.update(0.1);
    wb::test::clearRedraw(f.ctx);
    f.ctx.update(0.1);
    CHECK_FALSE(f.ctx.timeUntilNextTimer());
    CHECK_FALSE(f.ctx.needsRedraw());
    // A half scale doubles a delayed start's wake time.
    auto& other = f.open.add<wb::Panel>();
    f.ctx.animator().start(other, delayed);
    f.ctx.update(0);
    f.open.setTimeScale(0.5f);
    REQUIRE(f.ctx.timeUntilNextTimer());
    CHECK(*f.ctx.timeUntilNextTimer() == Approx(4));
    // Thawing asks for a redraw so the host wakes.
    wb::test::clearRedraw(f.ctx);
    f.frozen.setTimeScale(1);
    CHECK(f.ctx.needsRedraw());
    CHECK(*f.ctx.timeUntilNextTimer() == 0);
}
