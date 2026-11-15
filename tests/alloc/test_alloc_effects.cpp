#include <cstddef>
#include <vector>

#include <doctest/doctest.h>

#include "alloc_counter.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/effects.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/widgets.hpp"

namespace {

// A Canvas that fills its bounds, so a layer has content.
struct Tile : wb::Canvas {
    void paintContent(wb::Painter& p) override { p.fillRoundedRect(bounds(), 6, {90, 140, 220, 255}); }
};

}  // namespace

// The reference effect screen (plan, "Performance budget"): 4 glows, 2 shines, 2 wobbles, a
// backdrop, a dissolve and 2 isolated widgets, all animating.
TEST_CASE("painting layered, spread, wobbling and backdrop widgets allocates nothing per frame") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{640, 400}, .dpiScale = 1.5f});
    auto& canvas = win.root().add<wb::Canvas>();
    std::vector<Tile*> tiles;
    for (int i = 0; i < 12; ++i) {
        auto& t = canvas.add<Tile>();
        const float x = 20 + static_cast<float>(i % 4) * 150, y = 20 + static_cast<float>(i / 4) * 120;
        t.layout().offsets = {x, y, x + 110, y + 70};
        t.add<wb::Label>("Effect");
        tiles.push_back(&t);
    }
    const wb::ColorEffect shine{.kind = wb::ColorEffectKind::Shine, .speed = 1};
    tiles[4]->setEffects(wb::Effects{.color = shine});
    tiles[5]->setEffects(wb::Effects{.spread = wb::SpreadEffect{}, .color = shine});
    tiles[6]->setEffects(wb::Effects{.deform = wb::DeformEffect{}});
    tiles[7]->setEffects(wb::Effects{.deform = wb::DeformEffect{.kind = wb::DeformKind::Ripple}});
    tiles[8]->setEffects(wb::Effects{.backdrop = wb::BackdropBlur{.tint = {0, 0, 0, 40}}});
    tiles[10]->setEffects(wb::Effects{.isolate = true});
    tiles[11]->setEffects(wb::Effects{.isolate = true});
    int frame = 0;
    auto step = [&] {
        // The glows breathe (radius 4 to 11), the dissolve sweeps and the isolated pair fades;
        // shine and the deforms are time-driven. One cycle is 24 frames.
        const int k = frame % 24;
        for (int i = 0; i < 4; ++i)
            tiles[static_cast<std::size_t>(i)]->setEffects(
                wb::Effects{.spread = wb::SpreadEffect{.radius = 4 + static_cast<float>((k + i) % 8)}});
        tiles[9]->setEffects(wb::Effects{
            .color = wb::ColorEffect{.kind = wb::ColorEffectKind::Dissolve, .amount = static_cast<float>(k) / 24}});
        tiles[10]->setOpacity(0.5f + static_cast<float>(k) / 48);
        tiles[11]->setOpacity(1.f - static_cast<float>(k) / 48);
        ++frame;
        ctx.update(1.0 / 60);
        return ctx.paintWindow(win).layers.size();
    };
    // 30 warm-up frames: more than a whole cycle.
    for (int i = 0; i < 30; ++i) step();
    const std::size_t before = wb::test::allocations();
    std::size_t layers = 0;
    for (int i = 0; i < 120; ++i) layers += step();
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    // 11 layers (every tile but the backdrop) and the backdrop's entry, every frame.
    CHECK(layers == 120u * 12u);
}

#if defined(WB_HAS_SDL3_GPU)
#include <cstdint>
#include <cstdlib>

#include <SDL3/SDL.h>

#include "widgetbox/sdl3.hpp"

#if defined(__GNUC__)
// LeakSanitizer builds: third-party leaks of SDL video init and the Vulkan driver, as in
// tests/sdl3/gpu/gpu_main.cpp (libdbus, and per-thread driver state under pthread_once in modules
// unloaded before LeakSanitizer runs).
extern "C" __attribute__((used)) const char* __lsan_default_suppressions() {
    return "leak:libdbus-1.so\nleak:pthread_once\n";
}
#endif

namespace {

// A non-debug SDL_GPU device of the case's own (validation layers allocate through operator new),
// on the offscreen video driver. Null when none can be created.
struct OwnDevice {
    SDL_GPUDevice* device = nullptr;
    bool video = false;
    OwnDevice() {
        SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
        video = SDL_InitSubSystem(SDL_INIT_VIDEO);
        if (video)
            device = SDL_CreateGPUDevice(
                SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_DXIL | SDL_GPU_SHADERFORMAT_MSL, false, nullptr);
    }
    ~OwnDevice() {
        if (device) SDL_DestroyGPUDevice(device);
        if (video) SDL_QuitSubSystem(SDL_INIT_VIDEO);
    }
    OwnDevice(const OwnDevice&) = delete;
    OwnDevice& operator=(const OwnDevice&) = delete;
};

}  // namespace

// The reference effect screen of the case above, drawn by a borrowing wb::sdl3::Renderer into a
// texture: update, prepareFrame, beginFrame, setTarget and render are counted; acquiring,
// submitting and waiting (the host's calls) are not. Skipped (with a message) without a GPU
// device, unless WB_REQUIRE_GPU is set.
TEST_CASE("the SDL3 renderer draws the effect screen without allocating per frame") {
    OwnDevice own;
    if (!own.device) {
        const char* require = std::getenv("WB_REQUIRE_GPU");
        if (require && *require) FAIL("no SDL_GPU device: " << SDL_GetError());
        MESSAGE("skipped: no SDL_GPU device (" << SDL_GetError() << ")");
        return;
    }
    auto renderer = wb::sdl3::Renderer::createBorrowing(own.device);
    REQUIRE(renderer != nullptr);
    wb::Context ctx;
    ctx.setRenderer(renderer.get());
    auto& win = ctx.createWindow({.size{640, 400}, .dpiScale = 1.5f});
    auto& canvas = win.root().add<wb::Canvas>();
    std::vector<Tile*> tiles;
    for (int i = 0; i < 12; ++i) {
        auto& t = canvas.add<Tile>();
        const float x = 20 + static_cast<float>(i % 4) * 150, y = 20 + static_cast<float>(i / 4) * 120;
        t.layout().offsets = {x, y, x + 110, y + 70};
        t.add<wb::Label>("Effect");
        tiles.push_back(&t);
    }
    const wb::ColorEffect shine{.kind = wb::ColorEffectKind::Shine, .speed = 1};
    tiles[4]->setEffects(wb::Effects{.color = shine});
    tiles[5]->setEffects(wb::Effects{.spread = wb::SpreadEffect{}, .color = shine});
    tiles[6]->setEffects(wb::Effects{.deform = wb::DeformEffect{}});
    tiles[7]->setEffects(wb::Effects{.deform = wb::DeformEffect{.kind = wb::DeformKind::Ripple}});
    tiles[8]->setEffects(wb::Effects{.backdrop = wb::BackdropBlur{.tint = {0, 0, 0, 40}}});
    tiles[10]->setEffects(wb::Effects{.isolate = true});
    tiles[11]->setEffects(wb::Effects{.isolate = true});

    constexpr Uint32 kW = 960, kH = 600;
    SDL_GPUTextureCreateInfo ti{};
    ti.type = SDL_GPU_TEXTURETYPE_2D;
    ti.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    ti.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
    ti.width = kW;
    ti.height = kH;
    ti.layer_count_or_depth = 1;
    ti.num_levels = 1;
    SDL_GPUTexture* target = SDL_CreateGPUTexture(own.device, &ti);
    REQUIRE(target != nullptr);
    const wb::sdl3::RenderTarget rt{target, ti.format, kW, kH, true, {0, 0, 0, 1}};

    int frame = 0;
    std::size_t counted = 0;
    bool submitted = true;
    auto step = [&] {
        std::size_t before = wb::test::allocations();
        const int k = frame % 24;
        for (int i = 0; i < 4; ++i)
            tiles[static_cast<std::size_t>(i)]->setEffects(
                wb::Effects{.spread = wb::SpreadEffect{.radius = 4 + static_cast<float>((k + i) % 8)}});
        tiles[9]->setEffects(wb::Effects{
            .color = wb::ColorEffect{.kind = wb::ColorEffectKind::Dissolve, .amount = static_cast<float>(k) / 24}});
        tiles[10]->setOpacity(0.5f + static_cast<float>(k) / 48);
        tiles[11]->setOpacity(1.f - static_cast<float>(k) / 48);
        ++frame;
        ctx.update(1.0 / 60);
        ctx.prepareFrame();
        counted += wb::test::allocations() - before;

        SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(own.device);
        if (!cmd) {
            submitted = false;
            return;
        }
        before = wb::test::allocations();
        renderer->beginFrame(cmd);
        renderer->setTarget(win.id(), rt);
        ctx.render();
        counted += wb::test::allocations() - before;
        SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
        if (!fence) {
            submitted = false;
            return;
        }
        SDL_WaitForGPUFences(own.device, true, &fence, 1);
        SDL_ReleaseGPUFence(own.device, fence);
    };
    for (int i = 0; i < 30; ++i) step();
    counted = 0;
    const wb::sdl3::Renderer::Stats before = renderer->stats();
    for (int i = 0; i < 120; ++i) step();
    const std::size_t total = counted;
    const wb::sdl3::Renderer::Stats after = renderer->stats();
    CHECK(submitted);
    CHECK(total == 0);
    CHECK(after.pipelinesCreated == before.pipelinesCreated);
    CHECK(after.layerTexturesCreated == before.layerTexturesCreated);
    CHECK(after.layerPasses > before.layerPasses);  // the glows' rects change with their radius
    CHECK(after.layerCacheHits > before.layerCacheHits);
    CHECK(after.backdropCaptures == before.backdropCaptures + 120);
    ctx.setRenderer(nullptr);
    SDL_WaitForGPUIdle(own.device);
    SDL_ReleaseGPUTexture(own.device, target);
    renderer.reset();
}
#endif
