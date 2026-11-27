#include <cstddef>
#include <cstdint>

#include <doctest/doctest.h>

#include "alloc_counter.hpp"
#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/transients.hpp"

namespace {

// A 400x300 window with a TransientLayer of capacity 128 filling it.
struct Fixture {
    wb::Context ctx;
    wb::Window& win;
    wb::TransientLayer& layer;
    int frame = 0;
    Fixture()
        : win(ctx.createWindow({.size{400, 300}})), layer(win.root().add<wb::Canvas>().add<wb::TransientLayer>()) {
        layer.layout().anchors = {0, 0, 1, 1};
        layer.setCapacity(128);
        ctx.update(0);
    }
};

}  // namespace

TEST_CASE("transients spawning and expiring allocate nothing per frame") {
    Fixture f;
    // Two numbers a frame: every digit and the sign appear in the first ten frames, and each
    // passes through every raster scale of its pop, so 30 frames shape every glyph. The live set
    // grows for one whole life (0.9 s, 54 frames), and the draw list with it, so the warm-up runs
    // 60 frames (as 3a's HUD case does) before measuring.
    auto step = [&] {
        const int i = f.frame++;
        const auto x = static_cast<float>(20 + (i * 37) % 360), y = static_cast<float>(40 + (i * 53) % 220);
        f.layer.spawnNumber(wb::Vec2{x, y}, -(i % 10) * 1111);
        f.layer.spawnNumber(wb::Vec2{y, x * 0.5f}, 1234567890 + i);
        f.ctx.update(1.0 / 60);
        return f.ctx.paintWindow(f.win).vertices.size();
    };
    for (int i = 0; i < 60; ++i) step();
    const std::size_t before = wb::test::allocations();
    std::size_t drawn = 0;
    for (int i = 0; i < 120; ++i) drawn += step();
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(drawn > 0);
    CHECK(f.layer.liveCount() > 100);  // 0.9 s of two a frame: 108 live, so entries expire
    CHECK(f.layer.liveCount() < 128);
}

TEST_CASE("transient overflow allocates nothing") {
    Fixture f;
    f.layer.setCapacity(4);
    for (int i = 0; i < 30; ++i) {
        f.layer.spawnNumber(wb::Vec2{100, 100}, i % 10);
        f.ctx.update(1.0 / 60);
        (void)f.ctx.paintWindow(f.win);
    }
    const std::size_t before = wb::test::allocations();
    for (int i = 0; i < 1000; ++i) f.layer.spawnNumber(wb::Vec2{100, 100}, i % 10);
    f.ctx.update(1.0 / 60);
    (void)f.ctx.paintWindow(f.win);
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(f.layer.liveCount() == 4);
}
