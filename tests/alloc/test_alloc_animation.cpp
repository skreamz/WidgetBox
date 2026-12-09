#include <cstddef>
#include <memory>
#include <vector>

#include <doctest/doctest.h>

#include "alloc_counter.hpp"
#include "test_support.hpp"
#include "widgetbox/animation.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widgets.hpp"

namespace {

wb::AnimationTrack track(wb::AnimProperty p, float from, float to, float duration) {
    return {.property = p, .duration = duration,
            .keys = {wb::AnimationKey{.at = 0, .value = from, .easing = wb::Ease::InOutCubic},
                     wb::AnimationKey{.at = 1, .value = to}}};
}

}  // namespace

TEST_CASE("a running looping animation allocates nothing per frame") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& grid = win.root().add<wb::Panel>();
    auto loop = std::make_shared<wb::Animation>();
    loop->tracks = {track(wb::AnimProperty::TranslateX, 0, 40, 0.7f), track(wb::AnimProperty::ScaleX, 1, 1.5f, 0.5f),
                    track(wb::AnimProperty::ScaleY, 1, 0.5f, 0.5f), track(wb::AnimProperty::Opacity, 1, 0.2f, 0.9f)};
    loop->repeat = -1;
    loop->yoyo = true;
    for (int i = 0; i < 50; ++i) {
        auto& p = grid.add<wb::Panel>();
        ctx.animator().start(p, loop);
    }
    auto frame = [&] {
        ctx.update(1.0 / 60);
        return ctx.paintWindow(win).vertices.size();
    };
    for (int i = 0; i < 30; ++i) frame();
    const auto evalsBefore = ctx.animator().stats().trackEvaluations;
    const std::size_t before = wb::test::allocations();
    for (int i = 0; i < 120; ++i) frame();
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(ctx.animator().stats().trackEvaluations - evalsBefore == 120u * 50u * 4u);
    CHECK(ctx.animator().running() == 50);
}

TEST_CASE("restarting a shared animation on a warm pool allocates nothing") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& panel = win.root().add<wb::Panel>();
    auto& button = panel.add<wb::Button>("OK");
    auto pulse = std::make_shared<wb::Animation>();
    pulse->tracks = {track(wb::AnimProperty::ScaleX, 1, 1.1f, 0.2f), track(wb::AnimProperty::ScaleY, 1, 1.1f, 0.2f)};
    pulse->yoyo = true;
    pulse->repeat = 1;
    int finished = 0;
    auto cycle = [&] {
        wb::AnimationHandle h = ctx.animator().start(button, pulse, {.onFinish = [&finished](wb::AnimationEnd) { ++finished; }});
        ctx.update(1.0 / 60);
        h.finish();
        ctx.update(1.0 / 60);
        ctx.paintWindow(win);
    };
    for (int i = 0; i < 20; ++i) cycle();
    const std::size_t before = wb::test::allocations();
    for (int i = 0; i < 100; ++i) cycle();
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(finished == 120);
    CHECK(ctx.animator().running() == 0);
}

TEST_CASE("style colour, radius and host property tracks allocate nothing per frame") {
    wb::Context ctx;
    // A long hover transition runs underneath the overrides through the measured frames.
    auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    theme->rule({"Button"}, {.transitionSeconds = 5});
    theme->rule({"Button", "", wb::WidgetState::Hovered}, {.border = wb::Color{0, 0, 255, 255}, .radius = 3, .transitionSeconds = 5});
    ctx.setTheme(theme);
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& grid = win.root().add<wb::Panel>();
    float sink = 0;
    std::vector<wb::Button*> buttons;
    for (int i = 0; i < 20; ++i) {
        auto& b = grid.add<wb::Button>("OK");
        buttons.push_back(&b);
        b.setAnimatableProperty("glow", [&sink](float v) { sink += v; }, [] { return 0.f; });
        wb::animate(b)
            .duration(0.4f)
            .ease(wb::Ease::InOutCubic)
            .colorTo(wb::AnimProperty::Background, wb::Color{255, 0, 0, 255})
            .color(wb::AnimProperty::Foreground, wb::Color{0, 0, 0, 255}, wb::Color{255, 255, 255, 255})
            .colorTo(wb::AnimProperty::BorderColor, wb::Color{0, 255, 0, 255})
            .radius(0, 8)
            .property("glow", 0, 1)
            .then()
            .duration(0.3f)
            .radius(8, 2)
            .repeat(-1)
            .yoyo();
    }
    auto frame = [&] {
        ctx.update(1.0 / 60);
        return ctx.paintWindow(win).vertices.size();
    };
    for (int i = 0; i < 30; ++i) frame();
    for (std::size_t i = 0; i < buttons.size(); i += 2) wb::test::setState(*buttons[i], wb::WidgetState::Hovered);
    frame();  // resolves the hovered styles and starts their transitions
    const auto evalsBefore = ctx.animator().stats().trackEvaluations;
    const std::size_t before = wb::test::allocations();
    for (int i = 0; i < 120; ++i) frame();
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(ctx.animator().stats().trackEvaluations - evalsBefore >= 120u * 20u * 5u);
    // The hover transition ran underneath the overrides and is still running: with them
    // cleared, the border is part way to blue.
    buttons[0]->clearAnimatedStyle();
    const wb::Color mid = buttons[0]->style().border;
    CHECK(mid != wb::Color{0, 0, 255, 255});
    CHECK(mid != theme->resolve("Button", "", {}).border);
    CHECK(ctx.animator().running() == 20);
    CHECK(sink > 0);
}

TEST_CASE("exits and trigger animations allocate nothing per frame") {
    wb::Context ctx;
    auto pulse = std::make_shared<wb::Animation>();
    pulse->name = "pulse";
    pulse->tracks = {track(wb::AnimProperty::ScaleX, 1, 1.1f, 0.3f), track(wb::AnimProperty::Opacity, 1, 0.8f, 0.4f)};
    pulse->repeat = -1;
    pulse->yoyo = true;
    auto out = std::make_shared<wb::Animation>();
    out->name = "out";
    out->tracks = {track(wb::AnimProperty::Opacity, 1, 0.2f, 0.5f), track(wb::AnimProperty::TranslateY, 0, 10, 0.5f)};
    out->repeat = -1;  // cut at Animator::kMaxExitSeconds, after the measured frames
    auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    theme->setAnimation(pulse);
    theme->rule({"Button", "", wb::WidgetState::Hovered}, {.onEnter = pulse});
    theme->rule({"Panel", "ghost"}, {.onDisappear = out});
    ctx.setTheme(theme);
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& grid = win.root().add<wb::Panel>();
    std::vector<wb::Panel*> ghosts;
    std::vector<wb::Button*> buttons;
    for (int i = 0; i < 10; ++i) {
        buttons.push_back(&grid.add<wb::Button>("OK"));
        auto& g = grid.add<wb::Panel>();
        g.setTag("ghost");
        ghosts.push_back(&g);
    }
    ctx.update(0);
    for (wb::Button* b : buttons) wb::test::setState(*b, wb::WidgetState::Hovered);  // starts each enter
    for (std::size_t i = 0; i < ghosts.size(); ++i) {
        if (i % 2) ghosts[i]->remove();
        else ghosts[i]->setVisible(false);
    }
    auto frame = [&] {
        ctx.update(1.0 / 60);
        return ctx.paintWindow(win).vertices.size();
    };
    for (int i = 0; i < 30; ++i) frame();
    const std::size_t before = wb::test::allocations();
    for (int i = 0; i < 120; ++i) frame();
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(ctx.animator().running() == 20);
    for (wb::Panel* g : ghosts) CHECK(g->exiting());
}

namespace {

// Hovers and unhovers 10 Buttons `cycles` times under `theme` (20 frames each way, painted);
// returns the allocations of the measured cycles, after 3 warm-up ones. `hovered` gets the
// running instances at the end of a hover.
std::size_t hoverCycles(const std::shared_ptr<wb::Theme>& theme, int cycles, std::size_t& hovered, wb::Context& ctx) {
    ctx.setTheme(theme);
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& grid = win.root().add<wb::Panel>();
    std::vector<wb::Button*> buttons;
    for (int i = 0; i < 10; ++i) buttons.push_back(&grid.add<wb::Button>("OK"));
    ctx.update(0);
    auto cycle = [&] {
        for (wb::Button* b : buttons) wb::test::setState(*b, wb::WidgetState::Hovered);
        for (int i = 0; i < 20; ++i) {  // the loops run while hovered
            ctx.update(1.0 / 60);
            ctx.paintWindow(win);
        }
        hovered = ctx.animator().running();
        for (wb::Button* b : buttons) wb::test::setState(*b, wb::WidgetState::Normal);  // stops each loop
        for (int i = 0; i < 20; ++i) {
            ctx.update(1.0 / 60);
            ctx.paintWindow(win);
        }
    };
    for (int i = 0; i < 3; ++i) cycle();
    const std::size_t before = wb::test::allocations();
    for (int i = 0; i < cycles; ++i) cycle();
    return wb::test::allocations() - before;
}

}  // namespace

TEST_CASE("hovering in and out of looping enter animations allocates nothing") {
    auto pulse = std::make_shared<wb::Animation>();
    pulse->name = "pulse";
    pulse->tracks = {track(wb::AnimProperty::ScaleX, 1, 1.1f, 0.3f), track(wb::AnimProperty::ScaleY, 1, 1.1f, 0.3f)};
    pulse->repeat = -1;
    pulse->yoyo = true;
    auto settle = std::make_shared<wb::Animation>();
    settle->name = "settle";
    settle->tracks = {track(wb::AnimProperty::ScaleX, 1.1f, 1, 0.2f)};
    auto animated = std::make_shared<wb::Theme>(*wb::themes::dark());
    animated->setAnimation(pulse);
    animated->setAnimation(settle);
    animated->rule({"Button", "", wb::WidgetState::Hovered}, {.onEnter = pulse, .onLeave = settle});
    // The same hovers without animations: what resolving the hovered styles costs.
    auto plain = std::make_shared<wb::Theme>(*wb::themes::dark());
    plain->rule({"Button", "", wb::WidgetState::Hovered}, {.radius = 2});
    std::size_t hovered = 0, ignored = 0;
    wb::Context ctx, base;
    const auto evalsBefore = ctx.animator().stats().trackEvaluations;
    const std::size_t withAnimations = hoverCycles(animated, 10, hovered, ctx);
    const std::size_t without = hoverCycles(plain, 10, ignored, base);
    CHECK(withAnimations == without);  // the animations add nothing
    CHECK(hovered == 10);
    CHECK(ctx.animator().running() == 0);
    CHECK(ctx.animator().stats().trackEvaluations - evalsBefore >= 13u * 10u * 20u * 2u);
}
