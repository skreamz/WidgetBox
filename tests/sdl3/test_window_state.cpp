// Window state on the SDL3 platform: what SDL's window events report reaches Window::state().
#include <doctest/doctest.h>

#include <functional>
#include <vector>

#include <widgetbox/app.hpp>
#include <widgetbox/sdl3.hpp>

#include "platform_math.hpp"
#include "sdl_support.hpp"

using namespace wb;
namespace d = wb::sdl3::detail;

namespace {
void drain(sdl3::Platform& p, Context& ctx) {
  SDL_Event e;
  while (SDL_PollEvent(&e)) p.processEvent(ctx, e);
}
void send(sdl3::Platform& p, Context& ctx, SDL_Window* s, Uint32 type) {
  SDL_Event e{};
  e.type = type;
  e.window.windowID = SDL_GetWindowID(s);
  CHECK(p.processEvent(ctx, e));
}
}  // namespace

TEST_CASE("window state: stateFromFlags ranks minimised, fullscreen, maximised") {
  CHECK(d::stateFromFlags(0) == WindowState::Normal);
  CHECK(d::stateFromFlags(SDL_WINDOW_RESIZABLE | SDL_WINDOW_INPUT_FOCUS) == WindowState::Normal);
  CHECK(d::stateFromFlags(SDL_WINDOW_MAXIMIZED) == WindowState::Maximized);
  CHECK(d::stateFromFlags(SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MAXIMIZED) == WindowState::Fullscreen);
  CHECK(d::stateFromFlags(SDL_WINDOW_MINIMIZED | SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MAXIMIZED) == WindowState::Minimized);
}

TEST_CASE("window state: phones offer fullscreen only, and no size limits") {
  const PlatformCapabilities phone = d::platformCapabilities(true, true);
  CHECK(phone.windowStates);
  CHECK_FALSE(phone.windowLimits);
  CHECK_FALSE(phone.raiseWindows);
  CHECK_FALSE(phone.windowPositions);
  const PlatformCapabilities desktop = d::platformCapabilities(false, false);  // Wayland
  CHECK(desktop.windowStates);
  CHECK(desktop.windowLimits);
  CHECK(desktop.raiseWindows);
  CHECK_FALSE(desktop.moveWindows);
  // On a phone SDL's minimise would send the whole app to the background.
  CHECK_FALSE(d::windowStateOffered(WindowState::Maximized, true));
  CHECK_FALSE(d::windowStateOffered(WindowState::Minimized, true));
  CHECK_FALSE(d::windowStateOffered(WindowState::Normal, true));
  CHECK(d::windowStateOffered(WindowState::Fullscreen, true));
  CHECK(d::windowStateOffered(WindowState::Minimized, false));
}

TEST_CASE("window state: SDL's events reach an owned and an attached window") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  SDL_Window* host = nullptr;
  Window& w = ctx.createWindow({.size{320, 200}});
  SUBCASE("owned") {
    host = p.openWindow(w);
    SDL_ShowWindow(host);
  }
  SUBCASE("attached") {
    host = SDL_CreateWindow("host", 320, 200, 0);
    p.attachWindow(w, host);
  }
  REQUIRE(host != nullptr);
  ctx.setPlatform(&p);
  drain(p, ctx);
  std::vector<WindowState> seen;
  w.stateChanged.connect([&](WindowState s) { seen.push_back(s); });
  // The user maximises with the window's own button, goes fullscreen from there and back.
  send(p, ctx, host, SDL_EVENT_WINDOW_MAXIMIZED);
  CHECK(w.state() == WindowState::Maximized);
  send(p, ctx, host, SDL_EVENT_WINDOW_ENTER_FULLSCREEN);
  CHECK(w.isFullscreen());
  send(p, ctx, host, SDL_EVENT_WINDOW_LEAVE_FULLSCREEN);
  CHECK(w.state() == WindowState::Maximized);
  send(p, ctx, host, SDL_EVENT_WINDOW_MINIMIZED);
  CHECK(w.state() == WindowState::Minimized);
  send(p, ctx, host, SDL_EVENT_WINDOW_RESTORED);
  CHECK(w.state() == WindowState::Normal);
  send(p, ctx, host, SDL_EVENT_WINDOW_RESTORED);  // no change
  CHECK(seen == std::vector<WindowState>{WindowState::Maximized, WindowState::Fullscreen, WindowState::Maximized,
                                         WindowState::Minimized, WindowState::Normal});
  const bool attached = !((SDL_GetWindowFlags(host) & SDL_WINDOW_RESIZABLE) != 0);
  p.detachWindow(w.id());
  if (attached) SDL_DestroyWindow(host);
  ctx.setPlatform(nullptr);
}

TEST_CASE("window state: an attached window starts in the state the host gave it") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  SDL_Window* host = SDL_CreateWindow("host", 320, 200, 0);
  REQUIRE(host != nullptr);
  REQUIRE(SDL_SetWindowFullscreen(host, true));
  SDL_FlushEvents(SDL_EVENT_WINDOW_FIRST, SDL_EVENT_WINDOW_LAST);
  Window& w = ctx.createWindow({.size{320, 200}});
  p.attachWindow(w, host);
  CHECK(w.isFullscreen());
  p.detachWindow(w.id());
  SDL_DestroyWindow(host);
}

TEST_CASE("window state: setFullscreen is reported once SDL reports it, and the last request wins") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  Window& w = ctx.createWindow({.size{320, 200}});
  SDL_Window* s = p.openWindow(w);
  REQUIRE(s != nullptr);
  ctx.setPlatform(&p);
  SDL_ShowWindow(s);
  drain(p, ctx);
  w.setFullscreen(true);
  CHECK_FALSE(w.isFullscreen());  // asked, not yet reported
  drain(p, ctx);
  CHECK(w.isFullscreen());
  w.setFullscreen(false);
  w.setFullscreen(true);
  w.setFullscreen(false);
  drain(p, ctx);
  CHECK(w.state() == WindowState::Normal);
  CHECK((SDL_GetWindowFlags(s) & SDL_WINDOW_FULLSCREEN) == 0);
  ctx.setPlatform(nullptr);
}

TEST_CASE("window state: a request before the first show is applied at the show") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  p.setCreateHidden(true);
  ctx.setPlatform(&p);
  Window& w = ctx.createWindow({.size{320, 200}, .detached = true});
  w.setFullscreen(true);
  drain(p, ctx);
  CHECK(w.state() == WindowState::Normal);
  CHECK(p.isPendingShow(w.id()));
  p.showPendingWindows();
  drain(p, ctx);
  CHECK(w.isFullscreen());
  ctx.setPlatform(nullptr);
}

TEST_CASE("window state: a stateChanged slot may destroy the window or ask again inside processEvent") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  ctx.setPlatform(&p);
  Window& w = ctx.createWindow({.size{320, 200}, .detached = true});
  drain(p, ctx);
  int changes = 0;  // outlives the slots: setPlatform(nullptr) below reports the window Normal
  SUBCASE("destroy") {
    w.stateChanged.connect([&](WindowState) { ctx.destroyWindow(w); });
    w.setFullscreen(true);
    drain(p, ctx);
    CHECK(ctx.windows().empty());
  }
  SUBCASE("ask again") {
    w.stateChanged.connect([&](WindowState) {
      ++changes;
      w.setFullscreen(true);
    });
    w.setFullscreen(true);
    drain(p, ctx);
    CHECK(changes == 1);
    w.setFullscreen(false);  // the slot takes it back
    drain(p, ctx);
    // An event raised while draining comes with the next drain (SDL ends a poll loop at the events
    // it began with), so even a slot that always asks for the opposite never hangs the loop.
    drain(p, ctx);
    CHECK(w.isFullscreen());
    CHECK(changes == 3);
  }
  ctx.setPlatform(nullptr);
}

TEST_CASE("window state: requests for unknown ids and Preview windows are refused") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  CHECK_FALSE(p.setWindowState(WindowId{99}, WindowState::Maximized));
  CHECK_FALSE(p.setWindowFullscreen(WindowId{99}, true));
  ctx.setPlatform(&p);
  Window& ghost = ctx.createWindow({.size{50, 50}, .detached = true, .kind = WindowKind::Preview});
  CHECK_FALSE(p.setWindowFullscreen(ghost.id(), true));
  CHECK_FALSE(p.setWindowState(ghost.id(), WindowState::Fullscreen));
  ctx.setPlatform(nullptr);
}

TEST_CASE("window state: fullscreen asked of an App before its first frame") {
  App app(AppOptions{.size = {320, 200}, .installText = false, .headless = true});
  app.window().setFullscreen(true);
  CHECK_FALSE(app.window().isFullscreen());
  for (int i = 0; i < 3; ++i) app.iterate(false);
  CHECK(app.window().isFullscreen());
  CHECK(app.window().size().w > 320.f);  // the display's size
  app.window().setFullscreen(false);
  for (int i = 0; i < 2; ++i) app.iterate(false);
  CHECK(app.window().state() == WindowState::Normal);
  CHECK(app.window().size().w == doctest::Approx(320.f));
}
