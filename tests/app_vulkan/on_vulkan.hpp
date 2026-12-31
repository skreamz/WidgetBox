#pragma once

// An App on Vulkan with something to draw, for the cases of this program.
#include "app_vk_support.hpp"

#include <algorithm>
#include <cstdint>
#include <utility>

#include "app_detail.hpp"
#include "app_renderer.hpp"
#include "widgetbox/sdl3.hpp"
#include "widgetbox/widgets.hpp"

namespace wb::vulkan::test {

inline double seconds() { return static_cast<double>(SDL_GetTicksNS()) / 1e9; }

struct Fill : wb::Widget {
  wb::Color color{200, 40, 40, 255};
  void paintContent(wb::Painter& p) override { p.fillRect(bounds(), color); }
};

struct OnVulkan {
  wb::App app;
  wb::Context& ctx = app.context();
  wb::WindowId main = app.window().id();
  wb::vulkan::Device* device = wb::vulkan::deviceOf(app);
  wb::vulkan::Renderer* renderer = wb::vulkan::rendererOf(app);
  wb::vulkan::Presenter* presenter = wb::vulkan::presenterOf(app);

  explicit OnVulkan(wb::vulkan::AppRendererOptions r = {}, wb::AppOptions o = {.size{320, 200}, .installText = false})
      : app(onVulkan(std::move(o), std::move(r))) {
    REQUIRE(device != nullptr);
    REQUIRE(renderer != nullptr);
    REQUIRE(presenter != nullptr);
    app.window().root().add<Fill>();
    step(3);  // hidden for the first, then shown
  }
  // Frames, whether or not the UI changed.
  void step(int n = 1) {
    for (int i = 0; i < n; ++i) {
      ctx.requestRedraw();
      app.iterate(false);
    }
  }
  // Lets the App go on by itself until the window has the picture, at most three seconds.
  void untilShown(wb::WindowId id) {
    bool late = false;
    const wb::TimerId guard = ctx.addTimer(3, [&] { late = true; });
    while (!late && presenter->status(id) != wb::vulkan::Presenter::Status::Presented) app.iterate(true);
    ctx.cancelTimer(guard);
  }
  // Lets it run for so long, with nothing asked of it.
  void still(double time) {
    bool over = false;
    ctx.addTimer(time, [&] { over = true; });
    while (!over) app.iterate(true);
  }
  wb::Window& open(const char* title, wb::Size size = {160, 120}) {
    wb::Window& w = ctx.createWindow({.title = title, .size = size, .detached = true});
    w.root().add<Fill>();
    return w;
  }
  void close(wb::WindowId id) {
    for (wb::Window* w : ctx.windows())
      if (w->id() == id) return ctx.destroyWindow(*w);
  }
  SDL_Window* sdl(wb::WindowId id) { return app.platform().sdlWindow(id); }
  bool has(wb::WindowId id) const { return std::ranges::contains(presenter->windows(), id); }
  wb::detail::AppRenderer& inner() { return *wb::detail::AppAccess::renderer(app); }
};

inline bool sameExtent(VkExtent2D a, int w, int h) {
  return a.width == static_cast<std::uint32_t>(w) && a.height == static_cast<std::uint32_t>(h);
}

}  // namespace wb::vulkan::test
