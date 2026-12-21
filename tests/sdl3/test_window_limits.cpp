// Window size limits on the SDL3 platform: conversion with the window's own factor, and what SDL
// is asked for owned and attached windows.
#include <doctest/doctest.h>

#include <limits>

#include <widgetbox/app.hpp>
#include <widgetbox/sdl3.hpp>

#include "platform_access.hpp"
#include "platform_math.hpp"
#include "sdl_support.hpp"

using namespace wb;
namespace d = wb::sdl3::detail;

namespace {
struct Ints {
  int w = 0, h = 0;
  bool operator==(const Ints&) const = default;
};
Ints minOf(SDL_Window* s) {
  Ints i;
  SDL_GetWindowMinimumSize(s, &i.w, &i.h);
  return i;
}
Ints maxOf(SDL_Window* s) {
  Ints i;
  SDL_GetWindowMaximumSize(s, &i.w, &i.h);
  return i;
}
Ints sizeOf(SDL_Window* s) {
  Ints i;
  SDL_GetWindowSize(s, &i.w, &i.h);
  return i;
}
void drain(sdl3::Platform& p, Context& ctx) {
  SDL_Event e;
  while (SDL_PollEvent(&e)) p.processEvent(ctx, e);
}
void checkLimits(const d::SdlLimits& s, int minW, int minH, int maxW, int maxH) {
  CHECK(s.minW == minW);
  CHECK(s.minH == minH);
  CHECK(s.maxW == maxW);
  CHECK(s.maxH == maxH);
}
}  // namespace

TEST_CASE("window limits: sdlLimits converts with the factor, a minimum up and a maximum down") {
  const WindowLimits l{.min{640, 0}, .max{801, 600}};
  checkLimits(d::sdlLimits(l, 1.0f), 640, 0, 801, 600);
  checkLimits(d::sdlLimits(l, 1.5f), 427, 0, 534, 400);
  checkLimits(d::sdlLimits(l, 0.5f), 1280, 0, 1602, 1200);
  // Whole results stay whole through the float factor (125 %, 150 %, 175 %).
  for (const float scale : {1.25f, 1.5f, 1.75f})
    checkLimits(d::sdlLimits({.min{640, 480}, .max{640, 480}}, 1.0f / scale), static_cast<int>(640.0f * scale),
                static_cast<int>(480.0f * scale), static_cast<int>(640.0f * scale), static_cast<int>(480.0f * scale));
  // An exact size that is no whole coordinate: the maximum never falls below the minimum.
  checkLimits(d::sdlLimits({.min{100, 100}, .max{100, 100}}, 1.5f), 67, 67, 67, 67);
  checkLimits(d::sdlLimits({}, 1.5f), 0, 0, 0, 0);
  checkLimits(d::sdlLimits({.min{0.2f, 0.2f}, .max{0.2f, 0.2f}}, 1.0f), 1, 1, 1, 1);
}

TEST_CASE("window limits: a limit the size breaks resizes the window, and size() follows") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  Window& w = ctx.createWindow({.size{320, 200}});
  SDL_Window* s = p.openWindow(w);
  REQUIRE(s != nullptr);
  ctx.setPlatform(&p);
  drain(p, ctx);
  w.setMinSize({400, 0});
  drain(p, ctx);
  CHECK(minOf(s) == Ints{400, 0});
  CHECK(w.size() == Size{400, 200});
  w.setMinSize({});
  w.setMaxSize({0, 150});
  drain(p, ctx);
  CHECK(minOf(s) == Ints{});
  CHECK(maxOf(s) == Ints{0, 150});
  CHECK(w.size() == Size{400, 150});
  // Past the old maximum, and back below the old minimum: SDL refuses either order alone.
  w.setMinSize({500, 300});
  drain(p, ctx);
  CHECK(minOf(s) == Ints{500, 300});
  CHECK(maxOf(s) == Ints{0, 300});
  CHECK(w.size() == Size{500, 300});
  w.setMinSize({});
  drain(p, ctx);
  CHECK(maxOf(s) == Ints{0, 150});
  CHECK(w.size() == Size{500, 150});
  ctx.setPlatform(nullptr);
}

TEST_CASE("window limits: setWindowSize resizes without moving, also a window the user cannot resize") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  ctx.setPlatform(&p);
  Window& w = ctx.createWindow({.size{320, 200}, .detached = true, .desktopPos = Vec2{70, 90},
                                .limits{.min{100, 100}, .resizable = false}});
  SDL_Window* s = p.sdlWindow(w.id());
  REQUIRE(s != nullptr);
  CHECK((SDL_GetWindowFlags(s) & SDL_WINDOW_RESIZABLE) == 0);
  drain(p, ctx);
  const std::optional<Vec2> before = p.windowOrigin(w.id());
  w.setWindowSize({500, 40});
  drain(p, ctx);
  CHECK(sizeOf(s) == Ints{500, 100});
  CHECK(w.size() == Size{500, 100});
  CHECK(p.windowOrigin(w.id()) == before);
  CHECK_FALSE(p.setWindowSize(WindowId{99}, {10, 10}));
  CHECK_NOTHROW(p.setWindowLimits(WindowId{99}, {.min{10, 10}}));
  ctx.setPlatform(nullptr);
}

TEST_CASE("window limits: a window is created within them") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  Window& w = ctx.createWindow({.size{320, 200}});
  w.setMinSize({640, 480});
  w.setResizable(false);
  SDL_Window* s = p.openWindow(w);
  REQUIRE(s != nullptr);
  CHECK(sizeOf(s) == Ints{640, 480});
  CHECK(minOf(s) == Ints{640, 480});
  CHECK((SDL_GetWindowFlags(s) & SDL_WINDOW_RESIZABLE) == 0);
}

TEST_CASE("window limits: each window converts with its own factor, again after a change of scale") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  SDL_Window* host = SDL_CreateWindow("host", 320, 200, SDL_WINDOW_HIDDEN | SDL_WINDOW_RESIZABLE);
  REQUIRE(host != nullptr);
  Window& a = ctx.createWindow({.size{320, 200}});
  Window& b = ctx.createWindow({.size{320, 200}});
  p.attachWindow(a, host);
  SDL_Window* own = p.openWindow(b);
  REQUIRE(own != nullptr);
  ctx.setPlatform(&p);
  d::PlatformAccess::setFactor(p, a.id(), 1.5f);
  d::PlatformAccess::setFactor(p, b.id(), 0.5f);
  a.setMinSize({300, 150});
  b.setMinSize({300, 150});
  b.setMaxSize({400, 300});
  CHECK(minOf(host) == Ints{200, 100});
  CHECK(minOf(own) == Ints{600, 300});
  CHECK(maxOf(own) == Ints{800, 600});
  b.setWindowSize({350, 200});
  CHECK(sizeOf(own) == Ints{700, 400});
  // The next sync reads the display's real factor (1 on the offscreen driver): 300 stays 300.
  p.syncWindows(ctx);
  CHECK(minOf(host) == Ints{300, 150});
  CHECK(minOf(own) == Ints{300, 150});
  CHECK(maxOf(own) == Ints{400, 300});
  p.detachWindow(a.id());
  SDL_DestroyWindow(host);
  ctx.setPlatform(nullptr);
}

TEST_CASE("window limits: an attached window keeps the host's own limits until one is set") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  SDL_Window* host = SDL_CreateWindow("host", 320, 200, SDL_WINDOW_HIDDEN);
  REQUIRE(host != nullptr);
  SDL_SetWindowMinimumSize(host, 50, 40);
  SDL_SetWindowMaximumSize(host, 500, 400);
  Window& w = ctx.createWindow({.size{320, 200}});
  p.attachWindow(w, host);
  ctx.setPlatform(&p);
  p.syncWindows(ctx);
  CHECK(minOf(host) == Ints{50, 40});
  CHECK(maxOf(host) == Ints{500, 400});
  w.setMinSize({100, 100});
  CHECK(minOf(host) == Ints{100, 100});
  CHECK(maxOf(host) == Ints{500, 400});
  CHECK((SDL_GetWindowFlags(host) & SDL_WINDOW_RESIZABLE) == 0);
  w.setMinSize({});  // set once: cleared again
  CHECK(minOf(host) == Ints{});
  p.detachWindow(w.id());
  SDL_DestroyWindow(host);
  ctx.setPlatform(nullptr);
}

TEST_CASE("window limits: a Preview window has none") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  ctx.setPlatform(&p);
  Window& ghost =
      ctx.createWindow({.size{50, 20}, .detached = true, .kind = WindowKind::Preview, .limits{.min{640, 480}}});
  SDL_Window* s = p.sdlWindow(ghost.id());
  REQUIRE(s != nullptr);
  p.setWindowLimits(ghost.id(), {.min{640, 480}});
  CHECK(minOf(s) == Ints{});
  CHECK(sizeOf(s) == Ints{50, 20});
  CHECK_FALSE(p.setWindowSize(ghost.id(), {10, 10}));
  ctx.setPlatform(nullptr);
}

TEST_CASE("window limits: an App's main window starts within AppOptions' limits, also for its design scale") {
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
  App app(AppOptions{.size{300, 200}, .headless = true, .designSize = Size{640, 480}, .minSize{640, 480}});
  CHECK(app.window().size() == Size{640, 480});
  CHECK(app.context().userScale() == doctest::Approx(1.0f));
}

TEST_CASE("window limits: an App's main window ignores NaN, infinite and negative limits for its size") {
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
  const float inf = std::numeric_limits<float>::infinity();
  const float nan = std::numeric_limits<float>::quiet_NaN();
  {
    App app(AppOptions{.size{300, 200}, .headless = true, .minSize{inf, nan}, .maxSize{-5.f, inf}});
    CHECK(app.window().size() == Size{300, 200});
  }
  {
    App app(AppOptions{.size{300, 200}, .headless = true, .minSize{nan, 250.f}, .maxSize{nan, -inf}});
    CHECK(app.window().size() == Size{300, 250});
  }
}
