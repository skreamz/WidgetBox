// wb::App's loop with a renderer: frames that reach no window, and scenes that throw. The App is
// made headless and given an owning renderer whose windows are drawn into stand-ins
// (RendererAccess::standIn), as the offscreen video driver has swapchains on some GPUs only.
#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "app_detail.hpp"
#include "app_renderer.hpp"
#include "gpu_support.hpp"
#include "renderer_access.hpp"
#include "../sdl_support.hpp"
#include "widgetbox/app.hpp"
#include "widgetbox/world_screen.hpp"

using wb::sdl3::Renderer;
using wb::sdl3::SceneFrame;
using wb::sdl3::detail::RendererAccess;
using wb::sdl3::test::sendAppEvent;
using wb::sdl3::test::ValidationScope;

namespace {

double seconds() { return static_cast<double>(SDL_GetTicksNS()) / 1e9; }

struct Game {
  ValidationScope validation;  // first: it looks after the device is gone
  wb::App app{[] {
    wb::AppOptions o;
    o.size = {64, 48};
    o.installText = false;
    o.headless = true;
    return o;
  }()};
  wb::Context& ctx = app.context();
  wb::WindowId id = app.window().id();
  Renderer* renderer = nullptr;
  SDL_GPUTexture* image = nullptr;

  explicit Game(bool started = true) {
    std::unique_ptr<Renderer> r = Renderer::createOwning({.debug = true});
    REQUIRE_MESSAGE(r != nullptr, SDL_GetError());
    renderer = r.get();
    wb::detail::AppAccess::setRenderer(app, wb::detail::wrapSdl3Renderer(std::move(r)));
    SDL_GPUTextureCreateInfo ti{};
    ti.type = SDL_GPU_TEXTURETYPE_2D;
    ti.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    ti.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
    ti.width = 64;
    ti.height = 48;
    ti.layer_count_or_depth = 1;
    ti.num_levels = 1;
    image = SDL_CreateGPUTexture(renderer->device(), &ti);
    REQUIRE_MESSAGE(image != nullptr, SDL_GetError());
    REQUIRE(app.renderer() == renderer);
    if (!started) return;
    show();
    for (int i = 0; i < 5; ++i) app.iterate(false);
    REQUIRE_FALSE(ctx.needsRedraw());
  }
  ~Game() { dropImage(); }
  Game(const Game&) = delete;
  Game& operator=(const Game&) = delete;

  void dropImage() {
    if (image) SDL_ReleaseGPUTexture(renderer->device(), image);
    image = nullptr;
  }
  // The window gets an image each frame, or none.
  void show() {
    RendererAccess::standIn(*renderer, id, {image, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, 64, 48, true, {0, 0, 0, 1}});
  }
  void hide() { RendererAccess::standIn(*renderer, id, {}); }
  // `n` steps, each after `before`: how long all took and the quickest.
  struct Took {
    double all = 0, quickest = 1e9;
  };
  Took steps(int n, const std::function<void()>& before = {}) {
    Took t;
    for (int i = 0; i < n; ++i) {
      if (before) before();
      const double start = seconds();
      app.iterate(true);
      const double one = seconds() - start;
      t.all += one;
      t.quickest = std::min(t.quickest, one);
    }
    return t;
  }
};

}  // namespace

TEST_CASE("app loop: a frame that reaches no window holds the next one back") {
  Game g;
  const auto redraw = [&] { g.ctx.requestRedraw(); };
  for (const bool continuous : {false, true}) {
    CAPTURE(continuous);
    g.app.setContinuous(continuous);
    g.show();
    g.steps(2, redraw);
    CHECK(RendererAccess::reachedWindow(*g.renderer));
    CHECK(g.steps(20, redraw).quickest < 0.010);
    g.hide();
    g.steps(2, redraw);
    CHECK_FALSE(RendererAccess::reachedWindow(*g.renderer));
    const std::uint64_t before = g.app.frameCount();
    CHECK(g.steps(10, redraw).all >= 0.12);  // 10 x 16 ms, less what the steps themselves took
    CHECK(g.app.frameCount() == before + 10);
    // It waits for events, so one that is there already ends it at once.
    const auto post = [&] {
      redraw();
      g.ctx.post([] {});
    };
    CHECK(g.steps(20, post).quickest < 0.010);
  }
  // Nothing to draw: the wait is the ordinary one.
  g.app.setContinuous(false);
  g.app.iterate(false);
  g.ctx.addTimer(0.1, [] {});
  CHECK(g.steps(1).all >= 0.08);
}

TEST_CASE("app loop: a window's first frame after it is shown is not held back") {
  bool continuous = false;
  SUBCASE("continuous") { continuous = true; }
  SUBCASE("not continuous") {}
  double quickest = 1;
  // The best of up to 20: a loaded machine takes longer now and then, a held frame always does, once
  // the events of the show are gone: any of them would end the wait.
  for (int i = 0; i < 20 && quickest >= 0.010; ++i) {
    // No image while the window is hidden, as SDL gives none.
    Game g(false);
    g.hide();
    g.app.setContinuous(continuous);
    g.app.iterate(true);  // draws, then shows the window
    CHECK_FALSE(RendererAccess::reachedWindow(*g.renderer));
    CHECK(g.ctx.needsRedraw());
    g.show();
    SDL_PumpEvents();
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    const double start = seconds();
    g.app.iterate(true);
    quickest = std::min(quickest, seconds() - start);
    CHECK(RendererAccess::reachedWindow(*g.renderer));
    CHECK(g.app.frameCount() == 2);
  }
  CHECK(quickest < 0.010);
}

TEST_CASE("app loop: an App makes, uses and lets go of SDL's renderer itself") {
  // On a real swapchain, where the offscreen video driver has one.
  std::string skipped;
  {
    const ValidationScope v;
    const auto windows = [] {
      int n = 0;
      SDL_free(SDL_GetWindows(&n));
      return n;
    };
    const int before = windows();
    std::optional<wb::App> app;
    try {
      app.emplace(wb::AppOptions{.size{64, 48}, .installText = false, .gpuDebug = true, .vsync = false});
    } catch (const std::runtime_error& e) {
      // The device is there (gpu_main.cpp), so it is the claim; and it left nothing.
      skipped = std::string("skipped: this driver cannot present to an offscreen window: ") + e.what();
      CHECK(windows() == before);
    }
    if (app) {
      wb::Context& ctx = app->context();
      Renderer* r = app->renderer();
      REQUIRE(r != nullptr);
      CHECK(r->owning());
      CHECK(r->claimedWindows() == std::vector{app->window().id()});
      CHECK(app->vsync() == r->vsync());
      for (int i = 0; i < 3; ++i) app->iterate(false);
      CHECK(r->submittedFrames() >= 2);
      CHECK(RendererAccess::reachedWindow(*r));
      wb::Window& tool = ctx.createWindow({.title = "Tool", .size{40, 30}, .detached = true});
      CHECK(r->claimedWindows().size() == 2);
      app->iterate(false);
      // The device made again, by the loop's own step: the windows stay claimed.
      std::vector<wb::Lifecycle> seen;
      app->setLifecycleHandler([&](wb::Lifecycle l) { seen.push_back(l); });
      RendererAccess::injectFrameFailures(*r, 3);
      ctx.requestRedraw();
      for (int i = 0; i < 6; ++i) app->iterate(false);
      CHECK(seen == std::vector{wb::Lifecycle::DeviceReset});
      CHECK(app->renderer() == r);
      CHECK(r->claimedWindows().size() == 2);
      CHECK(RendererAccess::reachedWindow(*r));
      ctx.destroyWindow(tool);
      CHECK(r->claimedWindows() == std::vector{app->window().id()});
      app->iterate(false);
    }
    app.reset();
    CHECK(windows() == before);
  }
  if (!skipped.empty()) wb::sdl3::test::skipCase(skipped);
}

TEST_CASE("app loop: a world screen's picture reaches no window") {
  Game g;
  wb::WorldScreen screen(g.ctx, wb::WorldScreenDesc{.size{32, 24}, .pixelsPerUnit = 1});
  g.renderer->setWorldScreen(screen);
  g.hide();
  g.ctx.requestRedraw();
  g.app.iterate(false);
  CHECK(g.renderer->worldTexture(screen.window().id()) != nullptr);
  CHECK_FALSE(RendererAccess::reachedWindow(*g.renderer));
  g.show();
  g.ctx.requestRedraw();
  g.app.iterate(false);
  CHECK(RendererAccess::reachedWindow(*g.renderer));
}

TEST_CASE("app loop: failed frames and a lost device do not spin") {
  Game g;
  g.app.setContinuous(true);
  g.steps(1);
  REQUIRE(RendererAccess::reachedWindow(*g.renderer));
  RendererAccess::injectFrameFailures(*g.renderer, 1);
  g.app.iterate(false);
  CHECK_FALSE(RendererAccess::reachedWindow(*g.renderer));
  g.steps(1);
  CHECK(RendererAccess::reachedWindow(*g.renderer));
  // No device at all, until a re-creation succeeds.
  g.dropImage();
  RendererAccess::injectRecreateFailure(*g.renderer);
  REQUIRE_FALSE(g.renderer->recreateDevice());
  CHECK_FALSE(RendererAccess::reachedWindow(*g.renderer));
  g.steps(1);
  CHECK(g.steps(10).all >= 0.12);
}

TEST_CASE("app loop: a device found lost while the scene's prepare throws is made again") {
  Game g;
  std::vector<wb::Lifecycle> seen;
  g.app.setLifecycleHandler([&](wb::Lifecycle l) { seen.push_back(l); });
  g.renderer->setScene(g.id, {.prepare = [](std::uint32_t, std::uint32_t) { throw std::runtime_error("scene"); },
                              .record = [](const SceneFrame&) {}});
  const auto fails = [&] {
    g.ctx.requestRedraw();
    CHECK_THROWS_WITH_AS(g.app.iterate(false), "scene", std::runtime_error);
  };
  // On a device that works, it is only the scene's trouble.
  for (int i = 0; i < 5; ++i) fails();
  CHECK(g.renderer->consecutiveFrameFailures() == 0);
  // Its last images go with the device.
  g.hide();
  g.dropImage();
  RendererAccess::injectFrameFailures(*g.renderer, 3);
  for (int i = 0; i < 3; ++i) {
    CHECK(seen.empty());
    fails();
  }
  CHECK(seen == std::vector{wb::Lifecycle::DeviceReset});
  CHECK(g.renderer->consecutiveFrameFailures() == 0);
}

TEST_CASE("app loop: a background event in the update handler returns with the GPU idle") {
  Game g;
  SDL_GPUDevice* const device = g.renderer->device();
  const SDL_GPUTextureCreateInfo info{.type = SDL_GPU_TEXTURETYPE_2D,
                                      .format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                      .usage = SDL_GPU_TEXTUREUSAGE_SAMPLER,
                                      .width = 2048,
                                      .height = 2048,
                                      .layer_count_or_depth = 1,
                                      .num_levels = 1,
                                      .sample_count = SDL_GPU_SAMPLECOUNT_1,
                                      .props = 0};
  SDL_GPUTexture* const from = SDL_CreateGPUTexture(device, &info);
  SDL_GPUTexture* const to = SDL_CreateGPUTexture(device, &info);
  REQUIRE(from != nullptr);
  REQUIRE(to != nullptr);
  bool once = true;
  g.app.setUpdateHandler([&](double) {
    if (!std::exchange(once, false)) return;
    // Much for the GPU to do, as a frame before may have left it.
    SDL_GPUCommandBuffer* const cmd = SDL_AcquireGPUCommandBuffer(device);
    REQUIRE(cmd != nullptr);
    SDL_GPUCopyPass* const pass = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTextureLocation a{}, b{};
    a.texture = from;
    b.texture = to;
    for (int i = 0; i < 300; ++i) SDL_CopyGPUTextureToTexture(pass, &a, &b, 2048, 2048, 1, false);
    SDL_EndGPUCopyPass(pass);
    SDL_GPUFence* const fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
    REQUIRE(fence != nullptr);
    sendAppEvent(SDL_EVENT_DID_ENTER_BACKGROUND);
    CHECK(SDL_QueryGPUFence(device, fence));
    SDL_ReleaseGPUFence(device, fence);
    CHECK_FALSE(g.app.suspended());
  });
  g.app.iterate(false);
  CHECK_FALSE(once);
  CHECK(g.app.suspended());
  SDL_ReleaseGPUTexture(device, from);
  SDL_ReleaseGPUTexture(device, to);
}

TEST_CASE("app loop: continuous frames stop while the renderer is paused") {
  Game g;
  g.app.setContinuous(true);
  g.steps(2);
  g.renderer->setPaused(true);
  g.app.iterate(false);
  const std::uint64_t before = g.app.frameCount();
  g.ctx.addTimer(0.1, [] {});
  CHECK(g.steps(1).all >= 0.08);
  g.app.iterate(false);
  CHECK(g.app.frameCount() == before);
  g.renderer->setPaused(false);
  g.steps(5);
  CHECK(g.app.frameCount() == before + 5);
}

TEST_CASE("app loop: after a scene threw, the app asks for the next frame itself") {
  Game g;
  bool inPrepare = false;
  SUBCASE("prepare") { inPrepare = true; }
  SUBCASE("record") {}
  bool fail = true;
  int drawn = 0;
  g.renderer->setScene(g.id, {.prepare = [&](std::uint32_t, std::uint32_t) {
                                if (inPrepare && fail) throw std::runtime_error("scene");
                              },
                              .record = [&](const SceneFrame&) {
                                if (!inPrepare && fail) throw std::runtime_error("scene");
                                ++drawn;
                              }});
  g.ctx.requestRedraw();
  CHECK_THROWS_WITH_AS(g.app.iterate(false), "scene", std::runtime_error);
  // What the picture of a throwing `record` holds is still presented; without a `prepare` nothing is.
  CHECK(RendererAccess::reachedWindow(*g.renderer) == !inPrepare);
  fail = false;
  // As Scene's comment says: no frame comes by itself...
  CHECK_FALSE(g.ctx.needsRedraw());
  g.app.iterate(false);
  CHECK(drawn == 0);
  // ... until the app asks,
  g.ctx.requestRedraw();
  g.app.iterate(false);
  CHECK(drawn == 1);
  // or is continuous.
  fail = true;
  g.app.setContinuous(true);
  CHECK_THROWS_WITH_AS(g.app.iterate(false), "scene", std::runtime_error);
  fail = false;
  g.app.iterate(false);
  CHECK(drawn == 2);
  // One that throws every time does not spin either, when nothing is presented.
  fail = true;
  const double start = seconds();
  for (int i = 0; i < 10; ++i) CHECK_THROWS_WITH_AS(g.app.iterate(true), "scene", std::runtime_error);
  if (inPrepare) CHECK(seconds() - start >= 0.12);
}
