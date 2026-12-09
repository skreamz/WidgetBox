// Reduced motion (Layer 4c, Task 2): animations, style transitions, overscroll and screen-stack
// transitions under Context::reducedMotion().
#include <doctest/doctest.h>

#include <memory>
#include <optional>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/animation.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/screen_stack.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"

using doctest::Approx;
using wb::AnimationEnd;
using wb::AnimationKey;
using wb::AnimProperty;

namespace {

std::shared_ptr<wb::Animation> fade(float from = 0, float to = 1, float duration = 1, int repeat = 0) {
    auto a = std::make_shared<wb::Animation>();
    a->tracks.push_back({.property = AnimProperty::Opacity, .duration = duration,
                         .keys = {AnimationKey{.at = 0, .value = from}, AnimationKey{.at = 1, .value = to}}});
    a->repeat = repeat;
    return a;
}

struct Fixture {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{400, 300}});
    wb::Panel& panel = win.root().add<wb::Panel>();
    Fixture() { ctx.update(0); }
};

}  // namespace

TEST_CASE("reduced motion is off by default and the override beats the system value both ways") {
    wb::Context ctx;
    CHECK_FALSE(ctx.systemReducedMotion());
    CHECK_FALSE(ctx.reducedMotion());
    int changes = 0;
    ctx.systemSettingsChanged.connect([&] { ++changes; });
    ctx.setSystemReducedMotion(true);
    CHECK(ctx.systemReducedMotion());
    CHECK(ctx.reducedMotion());
    CHECK(changes == 1);
    ctx.setSystemReducedMotion(true);  // no change
    CHECK(changes == 1);
    ctx.setReducedMotionOverride(false);
    CHECK_FALSE(ctx.reducedMotion());
    CHECK(changes == 1);  // the override is the app's own choice
    ctx.setSystemReducedMotion(false);
    CHECK(changes == 2);
    ctx.setReducedMotionOverride(true);
    CHECK(ctx.reducedMotion());
    CHECK_FALSE(ctx.systemReducedMotion());
    ctx.setReducedMotionOverride(std::nullopt);
    CHECK_FALSE(ctx.reducedMotion());
}

TEST_CASE("the override takes effect and requests a redraw") {
    Fixture f;
    wb::test::clearRedraw(f.ctx);
    f.ctx.setReducedMotionOverride(true);
    CHECK(f.ctx.needsRedraw());
    auto h = f.ctx.animator().start(f.panel, fade());
    CHECK(f.panel.opacity() == 0.f);
    f.ctx.update(0);
    CHECK(f.panel.opacity() == 1.f);
    CHECK_FALSE(h.running());
}

TEST_CASE("reduced motion finishes a finite animation at once") {
    Fixture f;
    f.ctx.setSystemReducedMotion(true);
    int completed = 0, stopped = 0;
    wb::Animator::StartOptions o;
    o.onFinish = [&](AnimationEnd e) { ++(e == AnimationEnd::Completed ? completed : stopped); };
    auto h = f.ctx.animator().start(f.panel, fade(0, 1, 1), std::move(o));
    f.ctx.update(0);
    CHECK(f.panel.opacity() == 1.f);
    CHECK(completed == 1);
    CHECK(stopped == 0);
    CHECK_FALSE(h.running());
    f.ctx.update(0.1);
    f.ctx.update(0);
    CHECK(completed == 1);
    CHECK_FALSE(f.ctx.timeUntilNextTimer().has_value());
}

TEST_CASE("a delayed finite animation and a Revert fill finish at once too") {
    Fixture f;
    f.ctx.setSystemReducedMotion(true);
    auto a = fade(0.2f, 0.6f, 1);
    a->delay = 3;
    f.ctx.animator().start(f.panel, a);
    CHECK(f.ctx.timeUntilNextTimer() == std::optional<double>(0.0));
    f.ctx.update(0);
    CHECK(f.panel.opacity() == Approx(0.6f));
    auto r = fade(0.2f, 0.6f, 1);
    r->fill = wb::AnimFill::Revert;
    f.ctx.animator().start(f.panel, r);
    f.ctx.update(0);
    CHECK(f.panel.opacity() == Approx(0.6f));  // restored to what it was before
}

TEST_CASE("an essential animation runs normally") {
    Fixture f;
    f.ctx.setSystemReducedMotion(true);
    wb::Animator::StartOptions o;
    o.essential = true;
    auto h = f.ctx.animator().start(f.panel, fade(0, 1, 1), std::move(o));
    f.ctx.update(0);
    CHECK(f.panel.opacity() == 0.f);
    f.ctx.update(0.5);
    CHECK(f.panel.opacity() == Approx(0.5f));
    CHECK(h.running());
}

TEST_CASE("a repeating animation holds its first frame and asks for no redraws") {
    Fixture f;
    f.ctx.setSystemReducedMotion(true);
    int finished = 0;
    wb::Animator::StartOptions o;
    o.onFinish = [&](AnimationEnd e) {
        CHECK(e == AnimationEnd::Stopped);
        ++finished;
    };
    auto h = f.ctx.animator().start(f.panel, fade(0.25f, 1, 1, -1), std::move(o));
    f.ctx.update(0);
    wb::test::clearRedraw(f.ctx);
    f.ctx.update(0.4);
    CHECK(f.panel.opacity() == Approx(0.25f));
    CHECK(h.running());
    CHECK_FALSE(h.paused());
    CHECK_FALSE(f.ctx.timeUntilNextTimer().has_value());
    CHECK_FALSE(f.ctx.needsRedraw());
    h.stop();
    CHECK_FALSE(h.running());
    f.ctx.update(0);
    CHECK(finished == 1);
}

TEST_CASE("reduced motion turning on finishes running animations once") {
    Fixture f;
    auto& other = f.win.root().add<wb::Panel>();
    f.ctx.update(0);
    int completed = 0;
    wb::Animator::StartOptions o;
    o.onFinish = [&](AnimationEnd e) {
        CHECK(e == AnimationEnd::Completed);
        ++completed;
    };
    auto finite = f.ctx.animator().start(f.panel, fade(0, 1, 1), std::move(o));
    auto loop = f.ctx.animator().start(other, fade(0.2f, 1, 1, -1));
    f.ctx.update(0.25);
    CHECK(f.panel.opacity() == Approx(0.25f));
    CHECK(other.opacity() == Approx(0.4f));

    f.ctx.setSystemReducedMotion(true);
    CHECK(f.ctx.timeUntilNextTimer() == std::optional<double>(0.0));
    f.ctx.update(0);
    CHECK(f.panel.opacity() == 1.f);
    CHECK(completed == 1);
    CHECK_FALSE(finite.running());
    CHECK(other.opacity() == Approx(0.2f));  // the loop's first values
    CHECK(loop.running());
    for (int i = 0; i < 3; ++i) f.ctx.update(0.1);
    CHECK(completed == 1);
    CHECK(other.opacity() == Approx(0.2f));

    // Turning it off leaves the frozen loop alone; what starts afterwards runs normally.
    f.ctx.setSystemReducedMotion(false);
    f.ctx.update(0.25);
    CHECK(other.opacity() == Approx(0.2f));
    f.ctx.animator().start(f.panel, fade(0, 1, 1));
    f.ctx.update(0.25);
    CHECK(f.panel.opacity() == Approx(0.25f));
}

TEST_CASE("style transitions snap under reduced motion") {
    wb::Context ctx;
    auto& w = ctx.createWindow({});
    auto t = std::make_shared<wb::Theme>(wb::themes::dark()->tokens());
    t->rule({"Widget"}, {.background = wb::Color{0, 0, 0, 255}, .transitionSeconds = 1.0f});
    t->rule({"Widget", "", wb::WidgetState::Hovered}, {.background = wb::Color{200, 200, 200, 255}});
    ctx.setTheme(t);
    auto& x = w.root().add<wb::Widget>();
    ctx.update(0);
    // One mid-way when reduced motion turns on snaps in the next update.
    wb::test::setState(x, wb::WidgetState::Hovered);
    ctx.update(0.5);
    CHECK(x.style().background.r == 100);
    ctx.setSystemReducedMotion(true);
    ctx.update(0);
    CHECK(x.style().background.r == 200);
    // A new one snaps at once.
    wb::test::setState(x, {});
    ctx.update(0);
    CHECK(x.style().background.r == 0);
    wb::test::clearRedraw(ctx);
    ctx.update(0.1);
    CHECK_FALSE(ctx.needsRedraw());
}

TEST_CASE("overscroll is off under reduced motion and a showing overscroll settles in one step") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 200}});
    ctx.setGestureSettings({.overscroll = wb::Overscroll::Bounce});
    auto& sa = win.root().add<wb::ScrollArea>();
    for (int i = 0; i < 25; ++i) sa.add<wb::Widget>().layout().preferred.h = 40;
    ctx.update(0);
    auto touch = [&](wb::PointerAction a, wb::Vec2 p, double dt = 1.0 / 60) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, wb::PointerType::Touch, p, 0, 1});
        ctx.update(dt);
    };
    // A pull down past the top, held, then released: the spring runs.
    float y = 50;
    touch(wb::PointerAction::Down, {100, y});
    while (y < 150) touch(wb::PointerAction::Move, {100, y += 20});
    ctx.update(0.2);
    touch(wb::PointerAction::Up, {100, y});
    REQUIRE(sa.overscroll().y < -10);
    REQUIRE(sa.flinging());

    ctx.setSystemReducedMotion(true);
    CHECK(sa.overscrollStyle() == wb::Overscroll::Off);
    ctx.update(1.0 / 60);
    CHECK(sa.overscroll() == wb::Vec2{0, 0});
    CHECK(sa.scrollOffset().y == 0);
    CHECK_FALSE(sa.flinging());
    CHECK_FALSE(ctx.timeUntilNextTimer().has_value());

    // A new pull past the edge shows none; a fling still runs (it is the user's own motion).
    y = 50;
    touch(wb::PointerAction::Down, {100, y});
    while (y < 150) touch(wb::PointerAction::Move, {100, y += 20});
    CHECK(sa.overscroll() == wb::Vec2{0, 0});
    touch(wb::PointerAction::Up, {100, y});
    y = 150;
    touch(wb::PointerAction::Down, {100, y});
    for (int i = 0; i < 5; ++i) touch(wb::PointerAction::Move, {100, y -= 20});
    touch(wb::PointerAction::Up, {100, y});
    CHECK(sa.flinging());
    const float at = sa.scrollOffset().y;
    ctx.update(1.0 / 60);
    CHECK(sa.scrollOffset().y > at);

    ctx.setReducedMotionOverride(false);
    CHECK(sa.overscrollStyle() == wb::Overscroll::Bounce);
}

TEST_CASE("a ScreenStack push is instant under reduced motion") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 200}});
    auto& stack = win.root().add<wb::ScreenStack>();
    stack.setTransition({wb::ScreenTransition::Kind::Slide, 0.5f, wb::Ease::Linear});
    auto& a = stack.push<wb::Panel>();
    ctx.update(0);
    ctx.setSystemReducedMotion(true);
    auto& b = stack.push<wb::Panel>();
    ctx.update(0);
    CHECK_FALSE(a.visible());
    CHECK(b.visible());
    CHECK(b.opacity() == 1.f);
    CHECK(b.renderTransform().translate.x == 0.f);
    CHECK(a.opacity() == 1.f);
    CHECK(a.renderTransform().translate.x == 0.f);
    CHECK_FALSE(ctx.timeUntilNextTimer().has_value());
}

TEST_CASE("theme triggers follow the Animator rule and an endless exit still ends") {
    auto fadeIn = fade(0, 1, 1);
    fadeIn->name = "in";
    auto out = fade(1, 0, 0.5f, -1);
    out->name = "out";
    auto t = std::make_shared<wb::Theme>(*wb::themes::dark());
    t->rule({"Button"}, {.onAppear = fadeIn, .onDisappear = out});
    wb::Context ctx;
    ctx.setTheme(t);
    ctx.setSystemReducedMotion(true);
    auto& win = ctx.createWindow({.size{300, 200}});
    auto& b = win.root().add<wb::Button>("b");
    ctx.update(0);  // the appear starts after layout
    ctx.update(0);
    CHECK(b.opacity() == 1.f);
    CHECK(ctx.animator().running() == 0);
    bool gone = false;
    b.destroyed.connect([&gone] { gone = true; });
    b.remove(wb::Transition::Animated);
    ctx.update(0);
    ctx.update(0);
    CHECK(gone);
    CHECK(ctx.animator().running() == 0);
    CHECK_FALSE(ctx.timeUntilNextTimer().has_value());
}
