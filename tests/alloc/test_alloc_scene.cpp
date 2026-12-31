#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

#include "alloc_counter.hpp"
#include "widgetbox/widgetbox.hpp"

#if defined(WB_HAS_SDL3_GPU)
#include <cstdlib>

#include <SDL3/SDL.h>

#include "renderer_access.hpp"
#include "widgetbox/sdl3.hpp"
#include "widgetbox/world_screen.hpp"

namespace {

struct Fill : wb::Widget {
    wb::Color color{255, 255, 255, 255};
    void paintContent(wb::Painter& p) override { p.fillRect(bounds(), color); }
};

}  // namespace

// A game's frame on an owning wb::sdl3::Renderer: a world screen that changes every frame, a scene
// that shows it, and a backdrop blur over the scene. The whole of render() is counted, acquiring
// and submitting too. Skipped without a GPU device (exit code 77 under ctest), unless WB_REQUIRE_GPU
// is set.
TEST_CASE("a steady scene frame allocates nothing") {
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
    const bool video = SDL_InitSubSystem(SDL_INIT_VIDEO);
    auto renderer = video ? wb::sdl3::Renderer::createOwning() : nullptr;
    if (!renderer) {
        const char* require = std::getenv("WB_REQUIRE_GPU");
        if (require && *require) FAIL("no SDL_GPU device: " << std::string(SDL_GetError()));
        MESSAGE("skipped: no SDL_GPU device (" << std::string(SDL_GetError()) << ")");
        if (video) SDL_QuitSubSystem(SDL_INIT_VIDEO);
        if (const char* exits = std::getenv("WB_ALLOC_SKIP_EXITS"); exits && *exits) std::exit(77);
        return;
    }
    {
        wb::Context ctx;
        ctx.setRenderer(renderer.get());
        auto& win = ctx.createWindow({.size{320, 200}, .clearBackground = true});
        auto& glass = win.root().add<wb::Canvas>().add<wb::Panel>();
        glass.layout().offsets = {40, 40, 200, 120};
        glass.setEffects(wb::Effects{.backdrop = wb::BackdropBlur{.tint = {0, 0, 0, 40}}});
        wb::WorldScreen screen(ctx, {.size{64, 48}, .pixelsPerUnit = 1});
        auto& fill = screen.content().add<Fill>();
        fill.layout().anchors = {0, 0, 1, 1};

        SDL_GPUTextureCreateInfo ti{};
        ti.type = SDL_GPU_TEXTURETYPE_2D;
        ti.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        ti.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
        ti.width = 320;
        ti.height = 200;
        ti.layer_count_or_depth = 1;
        ti.num_levels = 1;
        SDL_GPUTexture* image = SDL_CreateGPUTexture(renderer->device(), &ti);
        REQUIRE(image != nullptr);
        wb::sdl3::detail::RendererAccess::standIn(*renderer, win.id(),
                                                  {image, ti.format, 320, 200, true, {0, 0, 0, 1}});
        renderer->setWorldScreen(screen);
        int prepared = 0, recorded = 0;
        renderer->setScene(win.id(), {.prepare = [&](std::uint32_t, std::uint32_t) { ++prepared; },
                                      .record =
                                          [&](const wb::sdl3::SceneFrame& f) {
                                              SDL_GPUBlitInfo blit{};
                                              blit.source.texture = f.renderer.worldTexture(screen.window().id());
                                              blit.source.w = 64;
                                              blit.source.h = 48;
                                              blit.destination.texture = f.color;
                                              blit.destination.w = f.width;
                                              blit.destination.h = f.height;
                                              if (!blit.source.texture) return;
                                              SDL_BlitGPUTexture(f.cmd, &blit);
                                              ++recorded;
                                          }});
        std::uint8_t shade = 0;
        const auto step = [&] {
            fill.color = {++shade, 100, 50, 255};
            ctx.requestRedraw();
            ctx.update(1.0 / 60);
            ctx.render();
        };
        for (int i = 0; i < 30; ++i) step();
        // The counter sees every thread. A software driver compiles its shaders on its own one, up to many
        // frames behind.
        renderer->waitIdle();
        const std::size_t before = wb::test::allocations();
        for (int i = 0; i < 120; ++i) step();
        const std::size_t after = wb::test::allocations();
        CHECK(after - before == 0);
        CHECK(prepared == 150);
        CHECK(recorded == 150);
        CHECK(renderer->submittedFrames() == 150);
        ctx.setRenderer(nullptr);
        SDL_ReleaseGPUTexture(renderer->device(), image);
    }
    renderer.reset();
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
}
#endif
