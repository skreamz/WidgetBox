#include <cstddef>
#include <cstdint>
#include <optional>

#include <doctest/doctest.h>

#include "alloc_counter.hpp"
#include "reference_hud.hpp"
#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/widgets.hpp"
#include "widgetbox/world_screen.hpp"

TEST_CASE("world screen pointer input allocates nothing") {
    wb::Context ctx;
    wb::WorldScreen screen(ctx, {.size{200, 100}});
    auto& ok = screen.content().add<wb::Button>("OK");
    ok.layout().offsets = {20, 20, 100, 50};
    int clicks = 0;
    ok.clicked.connect([&] { ++clicks; });
    ctx.update(0);
    int frame = 0;
    // Moves over and off the button, a click every 10 frames, a missed ray and a scroll every 5,
    // then the paint and the change check the host makes each frame. The pattern repeats every
    // 20 frames, so the warm-up sees each case (a scroll over the button and over nothing).
    auto step = [&] {
        const int i = frame++;
        const float u = 0.05f + 0.9f * static_cast<float>(i % 20) / 20.f;
        if (i % 5 == 4) screen.pointerMove(std::nullopt);
        else screen.pointerMove(wb::Vec2{u, 0.35f});
        if (i % 10 == 0) {
            screen.pointerMove(wb::Vec2{0.3f, 0.35f});
            screen.pointerButton(true);
            screen.pointerButton(false);
        }
        if (i % 5 == 2) screen.scroll({0, 1});
        ctx.update(1.0 / 60);
        (void)ctx.paintWindow(screen.window());
        const bool changed = screen.needsRender();
        if (changed) screen.markRendered();
        return changed;
    };
    for (int i = 0; i < 30; ++i) step();
    const int clicksBefore = clicks;
    const std::size_t before = wb::test::allocations();
    int renders = 0;
    for (int i = 0; i < 120; ++i) renders += step() ? 1 : 0;
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(clicks - clicksBefore == 12);
    CHECK(renders > 0);
    CHECK(screen.window().contentHash() != 0);
}

// The spec's reference HUD (section 8): bars, a counter, a minimap and a compass turning, 20
// world anchors under an orbiting camera, about 100 live transients and the touch controls. Each
// frame is the host's step, update, prepareFrame and render on a RecordingRenderer that keeps
// nothing (so only the library's own work is counted). The scene repeats every orbit (360
// frames): before 3a's 30 warm-up and 120 measured frames it runs one, so that each string and
// glyph size it shows has had its first shape (growth the constraints allow: a compass label
// first entering the view, a name plate first reaching a raster step, a counter's new digit).
TEST_CASE("the reference HUD allocates nothing per frame") {
    wb::Context ctx;
    wb::test::RecordingRenderer renderer;
    renderer.recordFrames = false;
    ctx.setRenderer(&renderer);
    wb::test::ReferenceHud hud = wb::test::buildReferenceHud(ctx);
    auto frame = [&] {
        hud.step(1.f / 60);
        ctx.update(1.0 / 60);
        ctx.prepareFrame();
        ctx.render();
    };
    for (int i = 0; i < wb::test::ReferenceHud::kCycleFrames + wb::test::ReferenceHud::kWarmUpFrames; ++i) frame();
    const int renders = renderer.renderCount;
    const std::size_t before = wb::test::allocations();
    for (int i = 0; i < wb::test::ReferenceHud::kMeasuredFrames; ++i) frame();
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(renderer.renderCount - renders == wb::test::ReferenceHud::kMeasuredFrames);
    CHECK(renderer.lastVertices > 0);
    CHECK(hud.transients->liveCount() >= 100);
}
