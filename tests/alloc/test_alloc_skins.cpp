#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

#include <doctest/doctest.h>

#include "alloc_counter.hpp"
#include "skin_screen.hpp"
#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/widgets.hpp"

// The reference skin screen (skin_screen.hpp) painted by the core: each measured frame checks
// that every texture the screen claims to exercise is drawn.
TEST_CASE("painting skinned animated and cross-fading widgets allocates nothing per frame") {
    wb::Context ctx;
    // Ids the Context never registered: the core draws them all the same.
    constexpr std::array<std::uint32_t, wb::test::kSkinRoles> kIds{10, 11, 12, 13, 14, 15, 16, 17,
                                                                     18, 20, 21, 30, 31, 40, 90};
    wb::test::SkinIds ids{};
    for (std::size_t i = 0; i < ids.size(); ++i) ids[i] = static_cast<wb::TextureId>(kIds[i]);
    wb::test::SkinScreen screen(ctx, ids);
    REQUIRE(screen.win->focusVisible());
    REQUIRE(screen.ringButton->hasFocus());

    // The textures the screen exercises: drawn in every measured frame, except the Fade buttons'
    // resting and hovered skins, which alternate and are each drawn in some frame.
    std::array<int, wb::test::kSkinRoles> framesWith{};
    int measured = 0;
    bool measuring = false;

    const std::size_t textures = wb::test::registeredTextures(ctx);
    std::size_t drawn = 0;
    bool resolved = true;
    auto step = [&] {
        screen.toggle();
        ctx.update(1.0 / 60);  // no texture names pending
        resolved = resolved && ctx.lookupTexture(screen.name) != nullptr;
        const wb::DrawList& dl = ctx.paintWindow(*screen.win);
        drawn += dl.commands.size();
        if (!measuring) return;
        ++measured;
        for (std::size_t t = 0; t < ids.size(); ++t) {
            bool seen = false;
            for (const wb::DrawCmd& c : dl.commands) seen = seen || (c.indexCount > 0 && c.texture == ids[t]);
            if (seen) ++framesWith[t];
        }
    };
    for (int i = 0; i < 30; ++i) step();
    const int layoutPasses = screen.layoutPasses();
    REQUIRE(screen.fading[0]->style().transitionSeconds > 0);  // the hover toggles cross-fade
    measuring = true;
    const std::size_t before = wb::test::allocations();
    for (int i = 0; i < 120; ++i) step();
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    REQUIRE(measured == 120);
    for (std::size_t t = 0; t < ids.size(); ++t) {
        CAPTURE(kIds[t]);
        if (t == wb::test::kFadeRest || t == wb::test::kFadeHover) CHECK(framesWith[t] > 0);
        else CHECK(framesWith[t] == measured);
    }
    CHECK(screen.layoutPasses() == layoutPasses);
    CHECK(wb::test::registeredTextures(ctx) == textures);
    CHECK(resolved);
    CHECK(drawn > 0);
}

#if defined(WB_HAS_SDL3_GPU)
#include <cstdlib>

#include <SDL3/SDL.h>

#include "widgetbox/sdl3.hpp"

namespace {

// A non-debug SDL_GPU device of the case's own (validation layers allocate through operator new),
// on the offscreen video driver. Null when none can be created.
struct SkinDevice {
    SDL_GPUDevice* device = nullptr;
    bool video = false;
    SkinDevice() {
        SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
        video = SDL_InitSubSystem(SDL_INIT_VIDEO);
        if (video)
            device = SDL_CreateGPUDevice(
                SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_DXIL | SDL_GPU_SHADERFORMAT_MSL, false, nullptr);
    }
    ~SkinDevice() {
        if (device) SDL_DestroyGPUDevice(device);
        if (video) SDL_QuitSubSystem(SDL_INIT_VIDEO);
    }
    SkinDevice(const SkinDevice&) = delete;
    SkinDevice& operator=(const SkinDevice&) = delete;
};

}  // namespace

// The reference skin screen drawn by a borrowing wb::sdl3::Renderer into a texture, its looping
// flipbooks sampled Nearest and everything else Linear: update, prepareFrame, beginFrame,
// setTarget and render are counted; acquiring, submitting and waiting (the host's calls) are not.
// Skipped (with a message) without a GPU device, unless WB_REQUIRE_GPU is set.
TEST_CASE("the SDL3 renderer draws the skin screen without allocating per frame") {
    SkinDevice own;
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
    const wb::test::SkinIds ids = wb::test::createSkinTextures(ctx);
    wb::test::SkinScreen screen(ctx, ids, wb::TextureFilter::Nearest);
    REQUIRE(screen.ringButton->hasFocus());

    constexpr Uint32 kW = 1200, kH = 2100;  // the window's pixel size at scale 1.5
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

    std::size_t counted = 0;
    bool submitted = true;
    auto step = [&] {
        std::size_t before = wb::test::allocations();
        screen.toggle();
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
        renderer->setTarget(screen.win->id(), rt);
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
    const int layoutPasses = screen.layoutPasses();
    const std::size_t textures = renderer->textureCount(), registered = wb::test::registeredTextures(ctx);
    const wb::sdl3::Renderer::Stats before = renderer->stats();
    for (int i = 0; i < 120; ++i) step();
    const std::size_t total = counted;
    const wb::sdl3::Renderer::Stats after = renderer->stats();
    CHECK(submitted);
    CHECK(total == 0);
    CHECK(screen.layoutPasses() == layoutPasses);
    CHECK(renderer->textureCount() == textures);
    CHECK(textures >= wb::test::kSkinRoles);
    CHECK(wb::test::registeredTextures(ctx) == registered);
    CHECK(after.pipelinesCreated == before.pipelinesCreated);
    CHECK(after.samplersCreated == 2);
    CHECK(after.layerTexturesCreated == before.layerTexturesCreated);
    ctx.setRenderer(nullptr);
    SDL_WaitForGPUIdle(own.device);
    SDL_ReleaseGPUTexture(own.device, target);
    renderer.reset();
}
#endif

TEST_CASE("an image that changes between known texture names allocates nothing") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size = {200, 100}});
    auto& image = win.root().add<wb::Image>("a");
    const std::array<std::string, 2> names{"a", "b"};
    const auto step = [&](std::size_t i) {
        image.setTextureName(names[i % 2]);
        ctx.update(1.0 / 60);
        ctx.paintWindow(win);
    };
    for (std::size_t i = 0; i < 8; ++i) step(i);
    const std::size_t before = wb::test::allocations();
    for (std::size_t i = 0; i < 20; ++i) step(i);
    CHECK(wb::test::allocations() - before == 0);
}
