#include <doctest/doctest.h>

#include <atomic>
#include <thread>
#include <vector>

#include <widgetbox/sdl3.hpp>

#include "sdl_support.hpp"

using namespace wb;

namespace {
int windowCount() {
  int n = 0;
  SDL_Window** w = SDL_GetWindows(&n);
  SDL_free(w);
  return n;
}
}  // namespace

TEST_CASE("openWindow maps a context window to a hidden SDL window with its title and size") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  Window& w = ctx.createWindow({.title = "Main", .size{320, 200}});
  SDL_Window* s = p.openWindow(w);
  REQUIRE(s != nullptr);
  CHECK(std::string(SDL_GetWindowTitle(s)) == "Main");
  int sw = 0, sh = 0;
  SDL_GetWindowSize(s, &sw, &sh);
  CHECK(sw == 320);
  CHECK(sh == 200);
  CHECK((SDL_GetWindowFlags(s) & SDL_WINDOW_HIDDEN) != 0);
  CHECK(p.sdlWindow(w.id()) == s);
  auto id = p.windowId(SDL_GetWindowID(s));
  REQUIRE(id.has_value());
  CHECK(*id == w.id());
  CHECK(!p.windowId(SDL_GetWindowID(s) + 1000).has_value());
}

TEST_CASE("a detached context window gets an SDL window and destroyWindow destroys it") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  std::vector<WindowId> created, destroying;
  p.onWindowCreated = [&](WindowId id, SDL_Window* s) {
    CHECK(s != nullptr);
    created.push_back(id);
  };
  p.onWindowDestroying = [&](WindowId id, SDL_Window* s) {
    // The SDL window must still be alive when the callback runs.
    CHECK(SDL_GetWindowID(s) != 0);
    destroying.push_back(id);
  };
  ctx.setPlatform(&p);
  CHECK(p.supportsMultipleWindows());
  const int before = windowCount();
  Window& w = ctx.createWindow({.title = "Tool", .size{200, 100}, .detached = true});
  CHECK(windowCount() == before + 1);
  REQUIRE(created.size() == 1);
  CHECK(created[0] == w.id());
  CHECK(p.sdlWindow(w.id()) != nullptr);
  CHECK((SDL_GetWindowFlags(p.sdlWindow(w.id())) & SDL_WINDOW_HIDDEN) == 0);
  const WindowId id = w.id();
  ctx.destroyWindow(w);
  CHECK(windowCount() == before);
  REQUIRE(destroying.size() == 1);
  CHECK(destroying[0] == id);
  CHECK(p.sdlWindow(id) == nullptr);
  ctx.setPlatform(nullptr);
}

TEST_CASE("Window::setTitle and setScreenRect reach the SDL window") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  ctx.setPlatform(&p);
  // The offscreen driver ignores SDL_SetWindowPosition on a window that is shown, so the
  // position is checked on a hidden (openWindow) window; the platform path is the same.
  Window& w = ctx.createWindow({.title = "A", .size{200, 100}});
  SDL_Window* s = p.openWindow(w);
  REQUIRE(s != nullptr);
  w.setTitle("Renamed");
  w.setScreenRect({10, 20, 400, 300});
  SDL_SyncWindow(s);
  CHECK(std::string(SDL_GetWindowTitle(s)) == "Renamed");
  int x = 0, y = 0, sw = 0, sh = 0;
  SDL_GetWindowSize(s, &sw, &sh);
  SDL_GetWindowPosition(s, &x, &y);
  CHECK(sw == 400);
  CHECK(sh == 300);
  CHECK(x == 10);
  CHECK(y == 20);
  // Unknown ids are ignored.
  p.setWindowTitle(WindowId{9999}, "x");
  p.setWindowRect(WindowId{9999}, {0, 0, 1, 1});
  p.setTextInput(WindowId{9999}, true);
  p.destroyWindow(WindowId{9999});
  // A shown detached window takes the size too.
  Window& d = ctx.createWindow({.title = "D", .size{200, 100}, .detached = true});
  d.setScreenRect({0, 0, 250, 150});
  SDL_SyncWindow(p.sdlWindow(d.id()));
  SDL_GetWindowSize(p.sdlWindow(d.id()), &sw, &sh);
  CHECK(sw == 250);
  CHECK(sh == 150);
  ctx.setPlatform(nullptr);
}

TEST_CASE("attachWindow never destroys a host window") {
  sdl3::test::SdlVideo v;
  Context ctx;
  SDL_Window* host = SDL_CreateWindow("host", 100, 100, SDL_WINDOW_HIDDEN);
  REQUIRE(host != nullptr);
  const SDL_WindowID hostId = SDL_GetWindowID(host);
  int destroying = 0;
  {
    sdl3::Platform p;
    p.onWindowDestroying = [&](WindowId, SDL_Window*) { ++destroying; };
    Window& w = ctx.createWindow({.title = "H", .size{100, 100}});
    p.attachWindow(w, host);
    CHECK(p.sdlWindow(w.id()) == host);
    CHECK(*p.windowId(hostId) == w.id());
    p.detachWindow(w.id());
    CHECK(SDL_GetWindowID(host) == hostId);
    p.attachWindow(w, host);
  }
  CHECK(destroying == 2);
  CHECK(SDL_GetWindowID(host) == hostId);
  SDL_DestroyWindow(host);
}

TEST_CASE("syncWindows applies scale and size and drops windows the context destroyed") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  std::vector<WindowId> destroying;
  p.onWindowDestroying = [&](WindowId id, SDL_Window*) { destroying.push_back(id); };
  Window& w = ctx.createWindow({.title = "M", .size{320, 200}, .dpiScale = 3.0f});
  SDL_Window* s = p.openWindow(w);
  REQUIRE(s != nullptr);
  SDL_SetWindowSize(s, 640, 480);
  SDL_SyncWindow(s);
  p.syncWindows(ctx);
  const float scale = SDL_GetWindowDisplayScale(s);
  CHECK(w.dpiScale() == doctest::Approx(scale));
  int pw = 0, ph = 0;
  SDL_GetWindowSizeInPixels(s, &pw, &ph);
  CHECK(w.size().w == doctest::Approx(pw / scale));
  CHECK(w.size().h == doctest::Approx(ph / scale));

  // Unchanged values do not request a redraw.
  ctx.render();
  CHECK(!ctx.needsRedraw());
  p.syncWindows(ctx);
  CHECK(!ctx.needsRedraw());

  const WindowId id = w.id();
  const int before = windowCount();
  ctx.destroyWindow(w);
  p.syncWindows(ctx);
  CHECK(windowCount() == before - 1);
  REQUIRE(destroying.size() == 1);
  CHECK(destroying[0] == id);
  CHECK(p.sdlWindow(id) == nullptr);
}

TEST_CASE("clipboard round-trips and an unsupported cursor is a no-op") {
  sdl3::test::SdlVideo v;
  sdl3::Platform p;
  p.setClipboardText("hello \xC3\xA9 clip");
  CHECK(p.clipboardText() == "hello \xC3\xA9 clip");
  p.setClipboardText("");
  CHECK(p.clipboardText().empty());
  for (auto c : {PlatformBackend::Cursor::Arrow, PlatformBackend::Cursor::IBeam, PlatformBackend::Cursor::Hand,
                 PlatformBackend::Cursor::ResizeH, PlatformBackend::Cursor::ResizeV, PlatformBackend::Cursor::Move}) {
    // System cursors may be unavailable (offscreen): this must be a quiet no-op.
    CHECK_NOTHROW(p.setCursor(c));
    CHECK_NOTHROW(p.setCursor(c));
  }
}

TEST_CASE("setTextInput starts and stops text input") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  Window& w = ctx.createWindow({.title = "T", .size{100, 100}});
  SDL_Window* s = p.openWindow(w);
  REQUIRE(s != nullptr);
  CHECK(!SDL_TextInputActive(s));
  p.setTextInput(w.id(), true);
  CHECK(SDL_TextInputActive(s));
  p.setTextInput(w.id(), false);
  CHECK(!SDL_TextInputActive(s));
}

TEST_CASE("the wake hook pushes one event however many posts arrive") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  ctx.setWakeHook(p.wakeHook());
  const Uint32 t = p.wakeEventType();
  REQUIRE(t != 0);
  SDL_PumpEvents();
  SDL_FlushEvents(t, t);

  std::atomic<int> ran{0};
  std::vector<std::thread> threads;
  for (int i = 0; i < 4; ++i)
    threads.emplace_back([&] {
      for (int k = 0; k < 250; ++k) ctx.post([&] { ++ran; });
    });
  for (auto& th : threads) th.join();
  CHECK(SDL_PeepEvents(nullptr, 0, SDL_PEEKEVENT, t, t) == 1);

  SDL_Event e;
  int drained = 0;
  while (SDL_PollEvent(&e)) {
    if (e.type == t) {
      CHECK(p.processEvent(ctx, e));
      ++drained;
    }
  }
  CHECK(drained == 1);
  CHECK(SDL_PeepEvents(nullptr, 0, SDL_PEEKEVENT, t, t) == 0);

  ctx.post([&] { ++ran; });
  ctx.post([&] { ++ran; });
  CHECK(SDL_PeepEvents(nullptr, 0, SDL_PEEKEVENT, t, t) == 1);
  ctx.update(0.0);
  CHECK(ran == 1002);
  ctx.setWakeHook(nullptr);
}
