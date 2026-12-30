// Frame pacing, vsync and keep-awake (App), without a GPU.
#include <doctest/doctest.h>

#include <chrono>
#include <climits>
#include <cmath>
#include <functional>
#include <limits>
#include <optional>
#include <thread>
#include <vector>

#include <widgetbox/app.hpp>
#include <widgetbox/sdl3.hpp>

#include "app_detail.hpp"
#include "present_mode.hpp"
#include "sdl_support.hpp"

using namespace wb;
using wb::detail::FramePacer;

namespace {

double seconds() { return static_cast<double>(SDL_GetTicksNS()) / 1e9; }

AppOptions headless() {
  AppOptions o;
  o.size = {320, 200};
  o.installText = false;
  o.headless = true;
  return o;
}

// Runs the start-up frames, so nothing but the test asks for a redraw.
void settle(App& app) {
  for (int i = 0; i < 5; ++i) app.iterate(false);
  REQUIRE_FALSE(app.context().needsRedraw());
}

// One loop step with a redraw pending, as a running animation leaves one after each frame. (Not a
// real animation: a CI machine that asks for reduced motion would end it at once.)
bool animatedStep(App& app, bool mayBlock) {
  app.context().requestRedraw();
  return app.iterate(mayBlock);
}

}  // namespace

TEST_CASE("frame pacing: without a limit the waits are waitTimeoutMs exactly") {
  FramePacer p;
  p.onFrame(10);
  CHECK(p.due(10));
  for (const bool redraw : {false, true})
    for (const bool visible : {false, true})
      for (const std::optional<double> timer : {std::optional<double>{}, std::optional<double>{0.0105},
                                                std::optional<double>{-1.0}, std::optional<double>{1e12}})
        CHECK(p.waitMs(redraw, visible, timer, 10.001) == waitTimeoutMs(redraw, visible, timer));
}

TEST_CASE("frame pacing: a pending frame waits for its turn or for a sooner timer") {
  FramePacer p;
  p.setLimit(30);
  CHECK(p.due(5));  // the first frame is never held back
  CHECK(p.waitMs(true, true, std::nullopt, 5) == 0);
  p.onFrame(5);
  CHECK_FALSE(p.due(5.02));
  CHECK(p.waitMs(true, true, std::nullopt, 5.0) == 34);  // 33.3 ms, up
  CHECK(p.waitMs(true, true, 0.005, 5.0) == 5);
  CHECK(p.waitMs(true, true, 9.0, 5.0) == 34);
  CHECK(p.waitMs(true, true, 0.0, 5.0) == 0);
  CHECK(p.waitMs(true, true, std::nan(""), 5.0) == 0);
  CHECK(p.waitMs(true, false, std::nullopt, 5.0) == -1);  // no visible window: as without a limit
  CHECK(p.waitMs(false, true, std::nullopt, 5.0) == -1);  // idle: nothing to wait for
  CHECK(p.waitMs(true, true, std::nullopt, 5.034) == 0);
  p.setLimit(0.0001);
  CHECK(p.waitMs(true, true, std::nullopt, 5.0) == 10'000'000);
}

TEST_CASE("frame pacing: the average holds 30 and 144 frames a second") {
  for (const double fps : {30.0, 144.0}) {
    FramePacer p;
    p.setLimit(fps);
    double now = 1;
    int frames = 0;
    while (now < 11) {
      REQUIRE(p.due(now));
      p.onFrame(now);
      ++frames;
      const int wait = p.waitMs(true, true, std::nullopt, now);
      REQUIRE(wait > 0);  // it sleeps between frames
      now += wait / 1000.0;
    }
    CHECK(frames == doctest::Approx(fps * 10).epsilon(0.005));
  }
}

TEST_CASE("frame pacing: a late frame is not made up with a burst") {
  FramePacer p;
  p.setLimit(10);
  p.onFrame(1);
  p.onFrame(1.55);  // five frames late
  CHECK_FALSE(p.due(1.6));
  CHECK_FALSE(p.due(1.649));
  CHECK(p.due(1.651));
  p.reset();
  CHECK(p.due(1.56));
}

TEST_CASE("frame pacing: a negative or non-finite limit is none") {
  FramePacer p;
  for (const double fps : {0.0, -30.0, std::nan(""), std::numeric_limits<double>::infinity()}) {
    p.setLimit(60);
    p.setLimit(fps);
    CHECK(p.limit() == 0);
    p.onFrame(1);
    CHECK(p.due(1));
  }
  App app(headless());
  CHECK(app.frameLimit() == 0);
  app.setFrameLimit(-5);
  CHECK(app.frameLimit() == 0);
  app.setFrameLimit(48);
  CHECK(app.frameLimit() == 48);
}

TEST_CASE("frame pacing: before the next frame is due iterate handles events and keeps the redraw") {
  App app(headless());
  settle(app);
  app.setFrameLimit(5);  // 200 ms
  app.context().requestRedraw();
  while (app.context().needsRedraw()) app.iterate(true);  // its turn, after the start-up frames
  const double drawn = seconds();
  const std::uint64_t frames = app.frameCount();
  bool ran = false;
  app.context().post([&] { ran = true; });
  app.context().requestRedraw();
  app.iterate(false);
  // A machine that stalled here for the whole interval proves nothing.
  if (seconds() - drawn < 0.15) {
    CHECK(app.frameCount() == frames);
    CHECK(app.context().needsRedraw());
  }
  CHECK(ran);
  while (app.context().needsRedraw() && seconds() - drawn < 10) app.iterate(true);
  CHECK(app.frameCount() == frames + 1);
  CHECK(seconds() - drawn > 0.1);  // 200 ms, less the half a late frame may take back
}

TEST_CASE("frame pacing: a running animation sleeps between frames") {
  App app(headless());
  app.setFrameLimit(50);
  const double start = seconds();
  const std::uint64_t before = app.frameCount();
  int iterations = 0;
  while (seconds() - start < 0.4) {
    animatedStep(app, true);
    ++iterations;
  }
  const double took = seconds() - start;
  const auto frames = static_cast<double>(app.frameCount() - before);
  CHECK(frames >= 2);
  // At most one more than the time holds, and one for the window's first show.
  CHECK(frames <= took * 50 + 3);
  // No busy loop: about one wait per frame, with room for start-up events.
  CHECK(iterations <= frames * 2 + 20);
}

TEST_CASE("frame pacing: a post and a sooner timer wake the wait at once") {
  App app(headless());
  app.setFrameLimit(0.1);  // a frame every 10 s
  for (int i = 0; i < 5; ++i) animatedStep(app, false);
  REQUIRE(app.context().needsRedraw());
  const double start = seconds();
  bool posted = false, fired = false;
  SUBCASE("post") {
    std::thread other([&] {
      std::this_thread::sleep_for(std::chrono::milliseconds(30));
      app.context().post([&] { posted = true; });
    });
    while (!posted && seconds() - start < 9) animatedStep(app, true);
    other.join();
    CHECK(posted);
  }
  SUBCASE("timer") {
    app.context().addTimer(0.03, [&] { fired = true; });
    while (!fired && seconds() - start < 9) animatedStep(app, true);
    CHECK(fired);
  }
  SUBCASE("key") {
    SDL_Event e{};
    e.type = SDL_EVENT_KEY_DOWN;
    e.key.windowID = SDL_GetWindowID(app.platform().sdlWindow(app.window().id()));
    e.key.key = SDLK_A;
    std::thread other([&] {
      std::this_thread::sleep_for(std::chrono::milliseconds(30));
      SDL_PushEvent(&e);
    });
    animatedStep(app, true);
    other.join();
  }
  CHECK(seconds() - start < 5);
}

TEST_CASE("frame pacing: live-resize frames ignore the limit") {
  App app(headless());
  settle(app);
  app.setFrameLimit(0.1);
  app.context().requestRedraw();
  app.iterate(false);
  const std::uint64_t frames = app.frameCount();
  SDL_Event e{};
  e.type = SDL_EVENT_WINDOW_EXPOSED;
  e.window.windowID = SDL_GetWindowID(app.platform().sdlWindow(app.window().id()));
  e.window.data1 = 1;
  SDL_PushEvent(&e);
  SDL_PushEvent(&e);
  CHECK(app.frameCount() == frames + 2);
}

TEST_CASE("frame pacing: smoke iterations end under a limit") {
  REQUIRE(SDL_setenv_unsafe("WIDGETBOX_APP_SMOKE_ITERATIONS", "20", 1) == 0);
  {
    AppOptions o = headless();
    o.frameLimit = 0.1;
    App app(o);
    CHECK(app.frameLimit() == doctest::Approx(0.1));
      // A redraw pending at every iteration.
    std::function<void()> again = [&] {
      app.context().requestRedraw();
      app.context().post(again);
    };
    app.context().post(again);
    CHECK(app.run() == 0);
    CHECK(app.frameCount() >= 1);
    CHECK(app.frameCount() < 20);
  }
  SDL_unsetenv_unsafe("WIDGETBOX_APP_SMOKE_ITERATIONS");
}

TEST_CASE("vsync: off takes the lowest-latency mode there is, else stays on") {
  using wb::sdl3::detail::presentModeFor;
  const auto with = [](std::vector<SDL_GPUPresentMode> modes) {
    return [modes](SDL_GPUPresentMode m) {
      for (const SDL_GPUPresentMode have : modes)
        if (have == m) return true;
      return false;
    };
  };
  const auto all = with({SDL_GPU_PRESENTMODE_VSYNC, SDL_GPU_PRESENTMODE_IMMEDIATE, SDL_GPU_PRESENTMODE_MAILBOX});
  CHECK(presentModeFor(true, all) == SDL_GPU_PRESENTMODE_VSYNC);
  CHECK(presentModeFor(false, all) == SDL_GPU_PRESENTMODE_MAILBOX);
  CHECK(presentModeFor(false, with({SDL_GPU_PRESENTMODE_IMMEDIATE})) == SDL_GPU_PRESENTMODE_IMMEDIATE);
  CHECK(presentModeFor(false, with({})) == SDL_GPU_PRESENTMODE_VSYNC);
}

TEST_CASE("vsync: a headless App returns what was asked") {
  AppOptions o = headless();
  CHECK(App(o).vsync());
  o.vsync = false;
  App app(o);
  CHECK_FALSE(app.vsync());
  app.setVsync(true);
  CHECK(app.vsync());
}

TEST_CASE("keep-awake: the display may sleep unless the app asks otherwise") {
  {
    App app(headless());
    CHECK_FALSE(app.keepAwake());
    CHECK(SDL_ScreenSaverEnabled());
    app.setKeepAwake(true);
    CHECK(app.keepAwake());
    CHECK_FALSE(SDL_ScreenSaverEnabled());
    app.setKeepAwake(false);
    CHECK(SDL_ScreenSaverEnabled());
    // The App's own choice is not left behind as if the host had made it.
    CHECK(SDL_GetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER) == nullptr);
  }
  AppOptions o = headless();
  o.keepAwake = true;
  App app(o);
  CHECK(app.keepAwake());
}

TEST_CASE("keep-awake: a host's own hint stands until setKeepAwake") {
  SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "0");
  {
    App app(headless());
    CHECK(app.keepAwake());
    app.setKeepAwake(false);
    CHECK_FALSE(app.keepAwake());
  }
  SDL_ResetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER);
}

TEST_CASE("keep-awake: a host whose video was up already gets its setting back") {
  sdl3::test::SdlVideo host;
  REQUIRE_FALSE(SDL_ScreenSaverEnabled());  // SDL's default
  {
    App app(headless());
    CHECK(SDL_ScreenSaverEnabled());
  }
  CHECK_FALSE(SDL_ScreenSaverEnabled());
}

TEST_CASE("AppOptions: the main window opens with its limits and in its state") {
  AppOptions o = headless();
  o.minSize = {400, 0};
  o.maxSize = {0, 150};
  o.resizable = false;
  o.windowState = WindowState::Fullscreen;
  App app(o);
  Window& w = app.window();
  CHECK(w.minSize() == Size{400, 0});
  CHECK(w.maxSize() == Size{0, 150});
  CHECK_FALSE(w.resizable());
  SDL_Window* s = app.platform().sdlWindow(w.id());
  int width = 0, height = 0;
  SDL_GetWindowSize(s, &width, &height);
  CHECK(width == 400);
  CHECK(height == 150);
  CHECK(w.state() == WindowState::Normal);  // not shown yet
  for (int i = 0; i < 3; ++i) app.iterate(false);
  CHECK(w.isFullscreen());
}

TEST_CASE("window misses: the count") {
  using wb::detail::WindowMisses;
  using Frame = WindowMisses::Frame;
  WindowMisses w;
  CHECK(w.count(true, false) == 0);
  CHECK(w.count(false, true) == 0);
  CHECK(w.count(true, true) == 1);
  for (std::uint32_t i = 1; i <= 3; ++i) {
    w.onFrame(Frame::Missed, true, 0);
    CHECK(w.count(true, false) == i);
  }
  w.restart();
  CHECK(w.count(true, false) == 1);  // it still lacks the picture
  w.onFrame(Frame::Missed, true, 0);
  w.onFrame(Frame::Missed, true, 0);
  CHECK(w.count(false, false) == 0);
  CHECK(w.count(true, false) == 1);  // back: from the start
  w.onFrame(Frame::Missed, false, 0);
  CHECK(w.count(true, false) == 1);
  // A frame that threw before any window got an image: a miss only for one that lacks the picture.
  w.onNoFrame(true);
  w.onNoFrame(true);
  CHECK(w.count(true, false) == 2);
  w.onNoFrame(false);
  CHECK(w.count(true, false) == 2);
  w.onFrame(Frame::Shown, true, 0);
  CHECK(w.count(true, false) == 0);
  w.onNoFrame(true);
  CHECK(w.count(true, false) == 0);
  // Another native window lacks it until it was shown, also once it is claimed.
  CHECK(w.count(true, true) == 1);
  CHECK(w.count(true, false) == 1);
  w.onFrame(Frame::Shown, true, 0);
  CHECK(w.count(true, false) == 0);
  CHECK(WindowMisses::fewest(0, 0) == 0);
  CHECK(WindowMisses::fewest(0, 4) == 4);
  CHECK(WindowMisses::fewest(4, 0) == 4);
  CHECK(WindowMisses::fewest(4, 2) == 2);
}
