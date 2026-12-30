// wb::App's loop with a renderer: frames that reach no window, and scenes that throw. The App is
// made headless and given an owning renderer whose windows are drawn into stand-ins
// (RendererAccess::standIn), as the offscreen video driver has swapchains on some GPUs only.
#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>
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

namespace {

// A Game whose windows are on the screen, as wb::App's own renderer has them: claimed in name only, as
// the offscreen video driver has no swapchains on some GPUs.
struct Still : Game {
  std::vector<std::string> lines;  // what the log has at WARN and above
  wb::detail::AppRenderer& inner = *wb::detail::AppAccess::renderer(app);
  SDL_LogOutputFunction before = nullptr;
  void* data = nullptr;

  Still() {
    RendererAccess::recordWindow(*renderer, id, sdl(id));
    REQUIRE((SDL_GetWindowFlags(sdl(id)) & SDL_WINDOW_HIDDEN) == 0);
    ctx.requestRedraw();
    app.iterate(false);
    still(0.05);
    SDL_GetLogOutputFunction(&before, &data);
    SDL_SetLogOutputFunction(
        [](void* self, int, SDL_LogPriority priority, const char* message) {
          if (priority >= SDL_LOG_PRIORITY_WARN) static_cast<Still*>(self)->lines.emplace_back(message);
        },
        this);
  }
  ~Still() { SDL_SetLogOutputFunction(before, data); }
  SDL_Window* sdl(wb::WindowId w) { return app.platform().sdlWindow(w); }
  // Lets the App run for so long with nothing asked of it, and returns the frames it drew.
  std::uint64_t still(double time) {
    const std::uint64_t first = app.frameCount();
    bool over = false;
    ctx.addTimer(time, [&] { over = true; });
    while (!over) app.iterate(true);
    return app.frameCount() - first;
  }
  void frame() {
    ctx.requestRedraw();
    app.iterate(false);
  }
  // Another window on the screen, which SDL's device lets go of behind the renderer's back: each acquire
  // of it is refused. Throws where the device cannot claim it to begin with.
  wb::WindowId refused() {
    const wb::WindowId other = ctx.createWindow({.title = "tool", .size{40, 30}, .detached = true}).id();
    SDL_ReleaseWindowFromGPUDevice(renderer->device(), sdl(other));
    return other;
  }
  void draw(wb::WindowId w) {
    RendererAccess::standIn(*renderer, w, {image, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, 64, 48, true, {0, 0, 0, 1}});
  }
};

}  // namespace

TEST_CASE("app loop: a still UI gets the picture that a window without an image missed") {
  Still g;
  REQUIRE(g.still(0.05) == 0);
  g.hide();
  g.frame();
  CHECK(g.renderer->consecutiveFrameFailures() == 0);  // the frame went well otherwise
  CHECK(g.inner.missedFrames() == 1);
  g.show();
  CHECK(g.still(0.05) == 1);  // one, and then nothing more
  CHECK(RendererAccess::reachedWindow(*g.renderer));
  CHECK(g.inner.missedFrames() == 0);
  CHECK(g.lines.empty());
}

TEST_CASE("app loop: a still UI tries a window that stays without an image less and less often") {
  Still g;
  g.hide();
  g.frame();
  g.still(1);
  const std::uint64_t tries = g.still(1.1);
  CHECK(tries >= 3);
  CHECK(tries <= 5);
  CHECK(g.lines.empty());  // it only lacks an image
  SUBCASE("a new size starts over") {
    REQUIRE(SDL_SetWindowSize(g.sdl(g.id), 80, 60));
    CHECK(g.still(0.1) >= 3);
  }
  SUBCASE("hidden, minimised or occluded it lacks nothing, and starts over when it is back") {
    REQUIRE(SDL_HideWindow(g.sdl(g.id)));
    g.still(0.05);
    CHECK(g.inner.missedFrames() == 0);
    CHECK(g.still(0.6) == 0);
    REQUIRE(SDL_ShowWindow(g.sdl(g.id)));
    CHECK(g.still(0.1) >= 3);
  }
  SUBCASE("paused it asks for nothing") {
    g.renderer->setPaused(true);
    CHECK(g.inner.missedFrames() == 0);
    CHECK(g.still(0.6) == 0);
    g.renderer->setPaused(false);
    g.show();
    CHECK(g.still(0.3) >= 1);
    CHECK(RendererAccess::reachedWindow(*g.renderer));
  }
}

namespace {

void refusedWindow(Still& g, wb::WindowId tool) {  g.frame();
  g.frame();
  CHECK(g.renderer->consecutiveFrameFailures() == 0);
  CHECK(RendererAccess::reachedWindow(*g.renderer));  // the other has it
  CHECK(g.inner.missedFrames() > 0);
  g.still(1);
  const std::uint64_t tries = g.still(1.1);
  CHECK(tries >= 3);
  CHECK(tries <= 5);
  // One line of the App's; SDL's debug mode adds its own.
  const auto ours = [&] {
    return std::ranges::count_if(g.lines, [](const std::string& l) { return l.starts_with("wb::App"); });
  };
  CHECK(ours() == 1);
  const auto line = std::ranges::find_if(g.lines, [](const std::string& l) { return l.starts_with("wb::App"); });
  REQUIRE(line != g.lines.end());
  CHECK_MESSAGE(line->find("tool") != std::string::npos, *line);
  CHECK_MESSAGE(line->find("unclaimed") != std::string::npos, *line);  // SDL's reason
  g.draw(tool);
  g.still(0.3);
  CHECK(g.inner.missedFrames() == 0);
  CHECK(g.still(0.1) == 0);
  CHECK(ours() == 1);
  // A window that is gone is not asked about.
  RendererAccess::standIn(*g.renderer, tool, {});
  g.frame();
  REQUIRE(g.inner.missedFrames() == 1);
  for (wb::Window* w : g.ctx.windows())
    if (w->id() == tool) {
      g.ctx.destroyWindow(*w);
      break;
    }
  g.still(0.05);
  CHECK(g.inner.missedFrames() == 0);
}

}  // namespace

TEST_CASE("app loop: one window of two that SDL refuses an image") {
  std::string skipped;
  {
    Still g;
    wb::WindowId tool{};
    try {
      tool = g.refused();
    } catch (const std::runtime_error& e) {
      skipped = std::string("skipped: this driver cannot present to an offscreen window: ") + e.what();
    }
    if (skipped.empty()) refusedWindow(g, tool);
  }
  if (!skipped.empty()) wb::sdl3::test::skipCase(skipped);
}

TEST_CASE("app loop: a picture that changes while a scene runs the App's loop comes after the frame") {
  Still g;
  bool once = true;
  g.renderer->setScene(g.id, {.prepare = [&](std::uint32_t, std::uint32_t) {
                                if (!std::exchange(once, false)) return;
                                g.ctx.requestRedraw();
                                g.app.iterate(false);
                              },
                              .record = [](const SceneFrame&) {}});
  g.frame();
  REQUIRE_FALSE(once);
  CHECK(g.still(0.05) == 1);
}

TEST_CASE("app loop: a surface that was replaced without a lifecycle event is claimed on a still UI") {
  // On real swapchains, where the offscreen video driver has them.
  std::string skipped;
  {
    const ValidationScope v;
    std::map<SDL_Window*, void*> native;
    int first = 0, second = 0;
    std::optional<wb::App> app;
    try {
      app.emplace(wb::AppOptions{.size{64, 48}, .installText = false, .gpuDebug = true, .vsync = false});
    } catch (const std::runtime_error& e) {
      skipped = std::string("skipped: this driver cannot present to an offscreen window: ") + e.what();
    }
    if (app) {
      Renderer& r = *app->renderer();
      wb::detail::AppRenderer& inner = *wb::detail::AppAccess::renderer(*app);
      SDL_Window* const main = app->platform().sdlWindow(app->window().id());
      const auto still = [&](double time) {
        const std::uint64_t before = app->frameCount();
        bool over = false;
        app->context().addTimer(time, [&] { over = true; });
        while (!over) app->iterate(true);
        return app->frameCount() - before;
      };
      still(0.1);
      // A system that does not follow surfaces.
      CHECK(inner.missedFrames() == 0);
      REQUIRE(still(0.05) == 0);
      native[main] = &first;
      RendererAccess::followSurfaces(r, [&](SDL_Window* w) { return native[w]; });
      CHECK(inner.missedFrames() == 0);
      native[main] = &second;
      CHECK(inner.missedFrames() == 1);
      r.setPaused(true);
      CHECK(inner.missedFrames() == 0);
      r.setPaused(false);
      CHECK(still(0.05) == 1);
      CHECK(RendererAccess::reachedWindow(r));
      CHECK(inner.missedFrames() == 0);
      // Gone, it lacks nothing.
      native[main] = nullptr;
      app->context().requestRedraw();
      app->iterate(false);
      CHECK_FALSE(RendererAccess::reachedWindow(r));
      CHECK(inner.missedFrames() == 0);
      CHECK(still(0.1) == 0);
      native[main] = &first;
      CHECK(still(0.05) == 1);
      CHECK(RendererAccess::reachedWindow(r));
    }
  }
  if (!skipped.empty()) wb::sdl3::test::skipCase(skipped);
}

TEST_CASE("app loop: a replaced surface that cannot be claimed is tried less and less often, with one line") {
  Still g;
  int first = 0, second = 0;
  void* native = &first;
  RendererAccess::followSurfaces(*g.renderer, [&](SDL_Window*) { return native; });
  RendererAccess::dropStandIn(*g.renderer, g.id);
  RendererAccess::failReclaims(*g.renderer, true);
  native = &second;
  CHECK(g.inner.missedFrames() == 1);
  g.still(1);
  CHECK(RendererAccess::image(*g.renderer, g.id) == RendererAccess::Image::Refused);
  CHECK(g.renderer->consecutiveFrameFailures() == 0);
  const std::uint64_t tries = g.still(1.1);
  CHECK(tries >= 3);
  CHECK(tries <= 5);
  CHECK(std::ranges::count_if(g.lines, [](const std::string& l) {
          return l.find("new surface") != std::string::npos || l.starts_with("wb::App");
        }) == 1);
  // Then it can, where the offscreen video driver has swapchains.
  RendererAccess::failReclaims(*g.renderer, false);
  g.still(0.3);
  if (RendererAccess::reclaimFailed(*g.renderer, g.id)) return;
  CHECK(RendererAccess::reachedWindow(*g.renderer));
  CHECK(g.inner.missedFrames() == 0);
}
