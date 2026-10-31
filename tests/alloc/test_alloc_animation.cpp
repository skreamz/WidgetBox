#include <cstddef>
#include <memory>
#include <vector>

#include <doctest/doctest.h>

#include "alloc_counter.hpp"
#include "widgetbox/animation.hpp"
#include "widgetbox/context.hpp"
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
