// The game on wb::App of docs/guides/game-ui.md, section 3, on SDL's renderer: the listing there is
// the code between the markers (tests/core/test_game_ui_guide.cpp compares them), and it runs here.
#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <string>

#include <SDL3/SDL.h>

#include "gpu_support.hpp"
#include "widgetbox/app.hpp"
#include "widgetbox/hud.hpp"
#include "widgetbox/sdl3.hpp"
#include "widgetbox/widgets.hpp"
#include "widgetbox/world_screen.hpp"

namespace {

constexpr bool kDebugBuild = true;

// The least a game brings: its state, and what draws it with SDL_GPU.
struct World {
    int updates = 0, draws = 0, withTerminal = 0;
    bool gateOpen = false;
    std::uint32_t depthWidth = 0, depthHeight = 0;
    SDL_GPUDevice* device = nullptr;
    SDL_GPUTexture* depth = nullptr;

    void update(double) { ++updates; }
    bool over() const { return draws >= 5 || updates >= 2000; }
    std::int64_t score() const { return updates; }
    bool click(float, float) { return false; }
    void openGate() { gateOpen = true; }

    void resize(SDL_GPUDevice* d, std::uint32_t w, std::uint32_t h) {
        if (depth && w == depthWidth && h == depthHeight) return;
        release();
        SDL_GPUTextureCreateInfo ci{};
        ci.type = SDL_GPU_TEXTURETYPE_2D;
        ci.format = SDL_GPU_TEXTUREFORMAT_D16_UNORM;
        ci.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
        ci.width = w;
        ci.height = h;
        ci.layer_count_or_depth = 1;
        ci.num_levels = 1;
        device = d;
        depth = SDL_CreateGPUTexture(d, &ci);
        depthWidth = w;
        depthHeight = h;
    }
    void draw(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* image, SDL_GPUTexture* terminal) {
        SDL_GPUColorTargetInfo color{};
        color.texture = image;
        color.clear_color = {0.4f, 0.5f, 0.7f, 1};
        color.load_op = SDL_GPU_LOADOP_CLEAR;
        color.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPUDepthStencilTargetInfo z{};
        z.texture = depth;
        z.clear_depth = 1;
        z.load_op = SDL_GPU_LOADOP_CLEAR;
        z.store_op = SDL_GPU_STOREOP_DONT_CARE;
        z.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
        z.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color, 1, &z);
        if (!pass) return;
        SDL_EndGPURenderPass(pass);
        ++draws;
        withTerminal += terminal != nullptr;
    }
    void release() {
        if (depth) SDL_ReleaseGPUTexture(device, depth);
        depth = nullptr;
    }
};

// guide: begin
int playOnSdlGpu(World& world) {
    wb::App app(wb::AppOptions{.title = "My game", .gpuDebug = kDebugBuild, .keepAwake = true});
    wb::sdl3::Renderer* renderer = app.renderer();  // null in a headless App

    // The UI: a score over the world, and a terminal that stands in it.
    auto& score = app.window().root().add<wb::Counter>();
    wb::WorldScreen terminal(app.context(), {.size = {320, 200}});
    terminal.content().add<wb::Button>("Open gate").onClick([&] { world.openGate(); });

    // The world, under the UI.
    if (renderer) {
        renderer->setWorldScreen(terminal);
        renderer->setScene(app.window().id(), {
            .prepare = [&](std::uint32_t w, std::uint32_t h) { world.resize(renderer->device(), w, h); },
            .record = [&](const wb::sdl3::SceneFrame& f) {
                world.draw(f.cmd, f.color, f.renderer.worldTexture(terminal.window().id()));
            },
            .deviceLost = [&] { world.release(); },
        });
    }

    // The loop.
    app.setEventFilter([&](const SDL_Event& e) {
        return e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && world.click(e.button.x, e.button.y);
    });
    app.setUpdateHandler([&](double dt) {
        world.update(std::min(dt, 0.1));
        score.setValue(world.score());
        if (world.over()) app.quit();
    });
    app.setContinuous(true);
    const int code = app.run();
    world.release();  // the App still has its device
    return code;
}
// guide: end

}  // namespace

TEST_CASE("the game UI guide's game on SDL's renderer runs") {
    std::string skipped;
    World world;
    {
        const wb::sdl3::test::ValidationScope v;
        try {
            const int code = playOnSdlGpu(world);
            CHECK(code == 0);
            CHECK(world.draws >= 5);
            CHECK(world.withTerminal == world.draws);
            CHECK(world.updates < 2000);
        } catch (const std::runtime_error& e) {
            // The device is there (gpu_main.cpp), so it is the claim of the window.
            REQUIRE(world.updates == 0);
            skipped = std::string("skipped: this driver cannot present to an offscreen window: ") + e.what();
        }
    }
    if (!skipped.empty()) wb::sdl3::test::skipCase(skipped);
}

TEST_CASE("the game UI guide's game on SDL's renderer runs headless, without its scene") {
    REQUIRE(SDL_setenv_unsafe("WIDGETBOX_APP_HEADLESS", "1", 1) == 0);
    World world;
    const int code = playOnSdlGpu(world);
    SDL_unsetenv_unsafe("WIDGETBOX_APP_HEADLESS");
    CHECK(code == 0);
    CHECK(world.draws == 0);
    CHECK(world.updates == 2000);
}
