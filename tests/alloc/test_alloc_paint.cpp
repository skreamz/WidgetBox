#include <cstddef>
#include <optional>
#include <vector>

#include <doctest/doctest.h>

#include "alloc_counter.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/widgets.hpp"

TEST_CASE("painting a static window allocates nothing after warm-up") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& panel = win.root().add<wb::Panel>();
    panel.add<wb::Button>("OK");
    panel.add<wb::Label>("Score");
    panel.add<wb::Checkbox>("Sound");
    panel.add<wb::ProgressBar>().setValue(0.4f);
    for (int i = 0; i < 3; ++i) {
        ctx.update(1.0 / 60);
        ctx.paintWindow(win);
    }
    const std::size_t before = wb::test::allocations();
    std::size_t vertices = 0;
    for (int i = 0; i < 100; ++i) {
        ctx.update(1.0 / 60);
        vertices += ctx.paintWindow(win).vertices.size();
    }
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(vertices > 0);  // the frames painted something
}

TEST_CASE("a moving, scaled, rotated and translucent subtree paints without allocating") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& panel = win.root().add<wb::Panel>();
    auto& inner = panel.add<wb::Panel>();
    inner.add<wb::Button>("OK");
    inner.add<wb::Label>("Score");
    panel.setOpacity(0.75f);
    inner.setOpacity(0.5f);
    auto frame = [&](int i) {
        inner.setRenderTransform({.translate = {static_cast<float>(i % 8), 2}, .scale = {1.1f, 1.1f},
                                  .rotate = 10});
        ctx.update(1.0 / 60);
        return ctx.paintWindow(win).vertices.size();
    };
    for (int i = 0; i < 16; ++i) frame(i);
    const std::size_t before = wb::test::allocations();
    std::size_t vertices = 0;
    for (int i = 0; i < 100; ++i) vertices += frame(i);
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(vertices > 0);
}

// 4d: textures with reloaders (Context::setTextureReloader) cost a steady frame nothing while no
// trim runs, and neither does a reload failure queue that stays empty.
TEST_CASE("a steady frame with reloadable textures and no trim allocates nothing") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    const std::vector<std::byte> px(4 * 4 * 4, std::byte{200});
    const wb::TextureId id = ctx.createTexture({4, 4, wb::PixelFormat::RGBA8}, px);
    ctx.setTextureReloader(id, [px] { return std::optional<std::vector<std::byte>>(px); });
    auto& panel = win.root().add<wb::Panel>();
    panel.add<wb::Label>("Score");
    panel.add<wb::Image>(id, wb::Size{16, 16});
    auto frame = [&] {
        ctx.update(1.0 / 60);
        return ctx.paintWindow(win).vertices.size();
    };
    for (int i = 0; i < 100; ++i) frame();  // the whole measured script once
    const std::size_t before = wb::test::allocations();
    std::size_t vertices = 0;
    for (int i = 0; i < 100; ++i) vertices += frame();
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(vertices > 0);
}

TEST_CASE("an editor that shows direction marks paints without allocating") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& te = win.root().add<wb::TextEdit>("a\xE2\x80\xAE" "b \xD7\x90\xE2\x81\xA6\xE2\x80\x8F\nplain\n\xD8\x9C");
    te.setDirectionMarksShown(true);
    te.selectAll();  // the selection is behind them
    const auto frame = [&](int i) {
        te.setOpacity(i % 2 == 0 ? 1.f : 0.5f);  // painted again each frame
        ctx.update(1.0 / 60);
        return ctx.paintWindow(win).vertices.size();
    };
    for (int i = 0; i < 16; ++i) frame(i);
    const std::size_t before = wb::test::allocations();
    std::size_t vertices = 0;
    for (int i = 0; i < 100; ++i) vertices += frame(i);
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(vertices > 0);
}
