// What wb::App asks of its renderer, and when (detail::AppRenderer), with a renderer that only logs.
#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <widgetbox/app.hpp>
#include <widgetbox/sdl3.hpp>

#include "app_detail.hpp"
#include "fake_app_renderer.hpp"
#include "sdl_support.hpp"

using namespace wb;
using wb::sdl3::test::fakeAppRenderer;
using wb::sdl3::test::FakeAppRendererState;
using wb::sdl3::test::sendAppEvent;

namespace {

using Calls = std::vector<std::string>;

double seconds() { return static_cast<double>(SDL_GetTicksNS()) / 1e9; }

AppOptions with(FakeAppRendererState& state) {
  AppOptions o;
  o.size = {320, 200};
  o.installText = false;
  o.renderer = fakeAppRenderer(state);
  return o;
}

// An App on a logging renderer, with its first frames drawn and the log empty.
struct Drawn {
  FakeAppRendererState fake;
  App app{with(fake)};
  Context& ctx = app.context();
  std::string id = std::to_string(static_cast<std::uint32_t>(app.window().id()));

  Drawn() {
    for (int i = 0; i < 5; ++i) app.iterate(false);
    REQUIRE_FALSE(ctx.needsRedraw());
    fake.take();
  }
  // Iterates until the App asks for no frame.
  void settle() {
    for (int i = 0; i < 5; ++i) app.iterate(false);
  }
};

std::string idOf(const Window& w) { return std::to_string(static_cast<std::uint32_t>(w.id())); }

int recreates(const Calls& calls) { return static_cast<int>(std::count(calls.begin(), calls.end(), "recreate")); }

int sdlWindows() {
  int n = 0;
  SDL_Window** list = SDL_GetWindows(&n);
  SDL_free(list);
  return n;
}

// Collects SDL's log while it lives.
struct LogCapture {
  std::string text;
  LogCapture() {
    SDL_GetLogOutputFunction(&before_, &data_);
    SDL_SetLogOutputFunction(
        [](void* self, int, SDL_LogPriority, const char* message) {
          static_cast<LogCapture*>(self)->text.append(message).append("\n");
        },
        this);
  }
  ~LogCapture() { SDL_SetLogOutputFunction(before_, data_); }
  LogCapture(const LogCapture&) = delete;
  LogCapture& operator=(const LogCapture&) = delete;

private:
  SDL_LogOutputFunction before_ = nullptr;
  void* data_ = nullptr;
};

std::string hint(const char* name) {
  const char* value = SDL_GetHint(name);
  return value ? value : "(none)";
}

}  // namespace

TEST_CASE("the App's renderer: start and end") {
  FakeAppRendererState fake;
  fake.flags = SDL_WINDOW_ALWAYS_ON_TOP;
  {
    std::vector<int> windows;  // how many SDL windows there were at each call
    fake.during = [&](const std::string&) { windows.push_back(sdlWindows()); };
    std::optional<App> app;
    AppOptions o = with(fake);
    SUBCASE("vsync") {}
    SUBCASE("no vsync") { o.vsync = false; }
    app.emplace(o);
    fake.during = nullptr;
    const std::string id = idOf(app->window());
    CHECK(fake.take() == Calls{"windowFlags", "open " + id + (o.vsync ? " vsync" : " no vsync"), "claim " + id});
    CHECK(windows == std::vector<int>{0, 1, 1});
    CHECK(app->renderer() == nullptr);  // SDL's only
    CHECK(fake.alive == 1);
    SDL_Window* main = app->platform().sdlWindow(app->window().id());
    CHECK((SDL_GetWindowFlags(main) & SDL_WINDOW_ALWAYS_ON_TOP) != 0);
    app->iterate(false);
    CHECK(fake.renders == 1);

    // One opened later: the same flags, and the same way in and out.
    fake.take();
    Window& tool = app->context().createWindow({.title = "Tool", .size{120, 80}, .detached = true});
    const std::string toolId = idOf(tool);
    CHECK((SDL_GetWindowFlags(app->platform().sdlWindow(tool.id())) & SDL_WINDOW_ALWAYS_ON_TOP) != 0);
    CHECK(fake.take() == Calls{"claim " + toolId});
    app->context().destroyWindow(tool);
    CHECK(fake.take() == Calls{"release " + toolId});
    CHECK(sdlWindows() == 1);

    // Two at the end: the renderer goes with both still there (the fake checks it), and no window
    // reaches it afterwards.
    app->context().createWindow({.title = "Tool", .size{120, 80}, .detached = true});
    CHECK(fake.windows.size() == 2);
    fake.take();
  }
  CHECK(fake.take() == Calls{"gone"});
  CHECK(fake.alive == 0);
  CHECK(SDL_WasInit(0) == 0);
}

TEST_CASE("the App's renderer: each frame is rendered, then presented once") {
  Drawn d;
  d.app.iterate(false);
  CHECK(d.fake.take().empty());  // nothing to draw
  d.ctx.requestRedraw();
  d.app.iterate(false);
  CHECK(d.fake.take() == Calls{"render", "present"});
  // A live-resize frame, from inside the event watch, too.
  SDL_Event e{};
  e.window.type = SDL_EVENT_WINDOW_EXPOSED;
  e.window.windowID = SDL_GetWindowID(d.app.platform().sdlWindow(d.app.window().id()));
  e.window.data1 = 1;
  REQUIRE(SDL_PushEvent(&e));
  CHECK(d.fake.take() == Calls{"render", "present"});
}

TEST_CASE("the App's renderer: a frame that reaches no window holds the next one back") {
  Drawn d;
  const auto quickest = [&](int n) {
    double best = 1;
    for (int i = 0; i < n; ++i) {
      d.ctx.requestRedraw();
      const double start = seconds();
      d.app.iterate(true);
      best = std::min(best, seconds() - start);
    }
    return best;
  };
  quickest(2);
  CHECK(quickest(20) < 0.010);
  d.fake.reaches = false;
  quickest(2);
  const double start = seconds();
  quickest(10);
  CHECK(seconds() - start >= 0.12);  // 10 x 16 ms, less what the steps themselves took
}

TEST_CASE("the App's renderer: a window that did not get the picture gets another frame") {
  Drawn d;
  // Lets the App go on by itself for so long on its own clock, waiting as in run(). Returns the
  // frames, and when each came.
  std::vector<double> at;
  const auto frames = [&](double time) {
    at.clear();
    bool over = false;
    d.ctx.addTimer(time, [&] { over = true; });
    const double start = seconds();
    int iterates = 0;
    while (!over) {
      const int before = d.fake.renders;
      d.app.iterate(true);
      if (d.fake.renders != before) at.push_back(seconds() - start);
      ++iterates;
    }
    CHECK(iterates <= static_cast<int>(at.size()) * 2 + 3);  // it sleeps between them
    return at.size();
  };
  d.ctx.requestRedraw();  // the only one
  SUBCASE("one frame missed") {
    d.fake.missNext = 1;
    CHECK(frames(0.5) == 2);
  }
  SUBCASE("three, with other windows shown") {
    d.fake.missNext = 3;
    CHECK(frames(0.5) == 4);
  }
  SUBCASE("three, and no window shown") {
    d.fake.missNext = 3;
    d.fake.reaches = false;
    CHECK(frames(0.5) == 4);
    CHECK(at.back() >= 0.05);  // 16 ms after the first, which nothing else holds back, then 16 and 32
  }
  SUBCASE("for good") {
    d.fake.missNext = 1000000;
    CHECK(frames(1.5) <= 12);  // at 0, 0, 16, 48, 112, 240 ms, then every quarter of a second
    REQUIRE(at.size() >= 7);
    CHECK(at.back() - at[at.size() - 2] >= 0.24);
    // A picture ends it.
    d.fake.missNext = 0;
    CHECK(frames(0.6) == 1);
    // And the next time starts over.
    d.fake.missNext = 2;
    d.ctx.requestRedraw();
    CHECK(frames(0.2) == 3);
  }
  SUBCASE("other frames meanwhile come as asked for") {
    d.fake.missNext = 1000000;
    frames(0.6);
    const int before = d.fake.renders;
    for (int i = 0; i < 20; ++i) {
      d.ctx.requestRedraw();
      d.app.iterate(false);
    }
    CHECK(d.fake.renders == before + 20);
  }
  SUBCASE("a host that never blocks") {
    d.fake.missNext = 3;
    const int before = d.fake.renders;
    d.app.iterate(false);
    d.app.iterate(false);
    CHECK(d.fake.renders == before + 2);
    const double start = seconds();
    while (d.fake.missed > 0 && seconds() - start < 2) d.app.iterate(false);
    CHECK(d.fake.renders == before + 4);
  }
  SUBCASE("not while the app has suspended the Context") {
    d.fake.missNext = 1000000;
    d.app.iterate(false);
    d.ctx.suspend();
    d.fake.take();
    CHECK(frames(0.2) == 0);
    CHECK(d.fake.take() == Calls{});  // nothing presented either
    d.ctx.resume();
    CHECK(frames(0.1) >= 2);
  }
  SUBCASE("not in the background") {
    d.fake.missNext = 1000000;
    d.app.iterate(false);
    sendAppEvent(SDL_EVENT_DID_ENTER_BACKGROUND);
    CHECK(frames(0.4) == 0);
    sendAppEvent(SDL_EVENT_WILL_ENTER_FOREGROUND);
    CHECK(frames(0.1) >= 2);
  }
}

TEST_CASE("the App's renderer: an exception from render or present leaves iterate") {
  Drawn d;
  const std::uint64_t frames = d.app.frameCount();
  const auto fails = [&](const char* what) {
    d.ctx.requestRedraw();
    CHECK_THROWS_WITH_AS(d.app.iterate(false), what, std::runtime_error);
  };
  SUBCASE("render") {
    // The renderer still says whether a window got the frame.
    d.fake.throwIn = "render";
    fails("render");
    CHECK(d.fake.take() == Calls{"render", "present"});
  }
  SUBCASE("present") {
    d.fake.throwIn = "present";
    fails("present");
    CHECK(d.fake.take() == Calls{"render", "present"});
    // Nothing held the caller back, so the next one waits.
    const double start = seconds();
    for (int i = 0; i < 10; ++i) {
      d.ctx.requestRedraw();
      CHECK_THROWS_WITH_AS(d.app.iterate(true), "present", std::runtime_error);
    }
    CHECK(seconds() - start >= 0.12);
  }
  SUBCASE("both") {
    // The first one is the one to know about.
    d.fake.during = [&](const std::string& call) {
      if (call == "render") throw std::runtime_error("the scene");
    };
    d.fake.throwIn = "present";
    fails("the scene");
    CHECK(d.fake.take() == Calls{"render", "present"});
    d.fake.during = nullptr;
  }
  CHECK(d.app.frameCount() == frames);
  d.fake.throwIn.clear();
  d.ctx.requestRedraw();
  CHECK_NOTHROW(d.app.iterate(false));
  CHECK(d.app.frameCount() == frames + 1);
}

TEST_CASE("the App's renderer: a window whose first frame throws is shown with the next") {
  FakeAppRendererState fake;
  App app(with(fake));
  SDL_Window* main = app.platform().sdlWindow(app.window().id());
  fake.throwIn = "present";
  CHECK_THROWS_WITH_AS(app.iterate(false), "present", std::runtime_error);
  CHECK((SDL_GetWindowFlags(main) & SDL_WINDOW_HIDDEN) != 0);
  CHECK(app.frameCount() == 0);
  fake.throwIn.clear();
  app.context().requestRedraw();
  app.iterate(false);
  CHECK((SDL_GetWindowFlags(main) & SDL_WINDOW_HIDDEN) == 0);
  CHECK(app.frameCount() == 1);
}

TEST_CASE("the App's renderer: a frame drawn inside a frame is followed by one that windows get") {
  for (const char* where : {"render", "present"}) {
    CAPTURE(where);
    Drawn d;
    bool once = true;
    d.fake.during = [&](const std::string& call) {
      if (call != where || !std::exchange(once, false)) return;
      d.ctx.requestRedraw();  // the picture changed
      d.app.iterate(false);
      CHECK_FALSE(d.ctx.needsRedraw());
    };
    d.ctx.requestRedraw();
    d.app.iterate(false);
    REQUIRE_FALSE(once);
    d.fake.take();
    d.app.iterate(false);
    CHECK(d.fake.take() == Calls{"render", "present"});
    d.app.iterate(false);
    CHECK(d.fake.take().empty());
  }
}

TEST_CASE("the App's renderer: background and foreground") {
  Drawn d;
  std::vector<std::pair<std::string, bool>> states;  // each call, and whether the Context was suspended
  d.fake.during = [&](const std::string& call) { states.emplace_back(call, d.ctx.suspended()); };
  std::vector<Lifecycle> seen;
  d.app.setLifecycleHandler([&](Lifecycle l) {
    seen.push_back(l);
    CHECK(d.fake.paused == (l == Lifecycle::DidEnterBackground));
  });
  SUBCASE("while the App is idle, at once") {
    sendAppEvent(SDL_EVENT_DID_ENTER_BACKGROUND);
    CHECK(d.fake.take() == Calls{"pause", "pause", "background"});
    CHECK(states == std::vector<std::pair<std::string, bool>>{{"background", true}});
    CHECK(seen == std::vector{Lifecycle::DidEnterBackground});
    // Nothing is drawn or presented meanwhile.
    d.app.setContinuous(true);
    for (int i = 0; i < 5; ++i) {
      d.ctx.requestRedraw();
      d.app.iterate(false);
    }
    CHECK(d.fake.take().empty());
    d.app.setContinuous(false);
    states.clear();
    sendAppEvent(SDL_EVENT_WILL_ENTER_FOREGROUND);
    CHECK(d.fake.take() == Calls{"foreground", "unpause"});
    CHECK(states == std::vector<std::pair<std::string, bool>>{{"foreground", true}});
    CHECK_FALSE(d.ctx.suspended());
    d.app.iterate(false);
    CHECK(d.fake.take() == Calls{"render", "present"});
  }
  SUBCASE("raised during a step: paused and the GPU idle at once, the rest at its end") {
    bool once = true;
    d.app.setUpdateHandler([&](double) {
      if (!std::exchange(once, false)) return;
      sendAppEvent(SDL_EVENT_DID_ENTER_BACKGROUND);
      CHECK(d.fake.take() == Calls{"pause", "wait"});  // before the watch returns
      CHECK(d.fake.paused);
      CHECK_FALSE(d.ctx.suspended());
    });
    d.app.iterate(false);
    CHECK_FALSE(once);
    CHECK(d.fake.take() == Calls{"pause", "background"});
    CHECK(d.ctx.suspended());
  }
}

TEST_CASE("the App's renderer: a foreground that throws does not leave the App suspended") {
  Drawn d;
  bool deferred = false, handlerThrows = false;
  SUBCASE("at once") {}
  SUBCASE("at once, and the handler throws too") { handlerThrows = true; }
  SUBCASE("raised on another thread") { deferred = true; }
  SUBCASE("raised on another thread, and the handler throws too") { deferred = handlerThrows = true; }
  std::vector<Lifecycle> seen;
  d.app.setLifecycleHandler([&](Lifecycle l) {
    seen.push_back(l);
    if (l != Lifecycle::WillEnterForeground) return;
    CHECK_FALSE(d.app.suspended());
    CHECK_FALSE(d.ctx.suspended());
    CHECK_FALSE(d.fake.paused);
    if (handlerThrows) throw std::runtime_error("the handler");
  });
  sendAppEvent(SDL_EVENT_DID_ENTER_BACKGROUND);
  REQUIRE(d.ctx.suspended());
  d.fake.take();
  // What the App logs, and what it says if no iterate comes any more.
  LogCapture log;
  d.fake.throwIn = "foreground";
  if (deferred) {
    std::thread([] {
      SDL_Event e{};
      e.type = SDL_EVENT_WILL_ENTER_FOREGROUND;
      SDL_PushEvent(&e);
    }).join();
    CHECK(d.fake.take().empty());
  } else {
    sendAppEvent(SDL_EVENT_WILL_ENTER_FOREGROUND);
    CHECK(d.fake.take() == Calls{"foreground", "unpause"});
    CHECK(seen.size() == 2);
  }
  // The renderer's error leaves the next iterate, also when the handler's came after it.
  CHECK_THROWS_WITH_AS(d.app.iterate(false), "foreground", std::runtime_error);
  if (deferred) CHECK(d.fake.take() == Calls{"foreground", "unpause"});
  CHECK(seen == std::vector{Lifecycle::DidEnterBackground, Lifecycle::WillEnterForeground});
  CHECK_FALSE(d.ctx.suspended());
  CHECK_FALSE(d.app.suspended());
  CHECK_FALSE(d.fake.paused);
  CHECK((log.text.find("the lifecycle handler threw: the handler (dropped") != std::string::npos) == handlerThrows);
  // And the App draws again.
  d.fake.throwIn.clear();
  const std::uint64_t before = d.app.frameCount();
  CHECK_NOTHROW(d.app.iterate(false));
  CHECK(d.fake.take() == Calls{"render", "present"});
  CHECK(d.app.frameCount() == before + 1);
}

TEST_CASE("the App's renderer: a foreground error that no iterate rethrew is logged as the renderer's") {
  LogCapture log;
  {
    Drawn d;
    sendAppEvent(SDL_EVENT_DID_ENTER_BACKGROUND);
    d.fake.throwIn = "foreground";
    sendAppEvent(SDL_EVENT_WILL_ENTER_FOREGROUND);
  }
  CHECK(log.text.find("the renderer's return to the foreground threw: foreground") != std::string::npos);
  CHECK(log.text.find("the lifecycle handler threw") == std::string::npos);
}

TEST_CASE("the App's renderer: windows and vsync change from inside present") {
  Drawn d;
  const Window& tool = d.ctx.createWindow({.title = "Tool", .size{120, 80}, .detached = true});
  const WindowId toolId = tool.id();
  d.app.iterate(false);
  d.app.iterate(false);
  SDL_Window* toolSdl = d.app.platform().sdlWindow(toolId);
  REQUIRE(toolSdl != nullptr);
  d.fake.take();
  Window* opened = nullptr;
  const std::string expectRelease = "release " + std::to_string(static_cast<std::uint32_t>(toolId));
  bool once = true;
  d.fake.during = [&](const std::string& call) {
    if (call != "present" || !std::exchange(once, false)) return;
    // At once, not after present: the SDL window is gone when this returns.
    for (Window* w : d.ctx.windows())
      if (w->id() == toolId) {
        d.ctx.destroyWindow(*w);
        break;
      }
    CHECK_FALSE(d.fake.windows.contains(toolId));
    CHECK(SDL_GetWindowID(toolSdl) == 0);
    opened = &d.ctx.createWindow({.title = "New", .size{120, 80}, .detached = true});
    CHECK(d.fake.windows.contains(opened->id()));
    d.app.setVsync(false);
    // A step of the App: a frame inside the frame.
    d.ctx.requestRedraw();
    d.app.iterate(false);
  };
  const std::uint64_t before = d.app.frameCount();
  d.ctx.requestRedraw();
  d.app.iterate(false);
  REQUIRE(opened != nullptr);
  CHECK(d.fake.take() ==
        Calls{"render", "present", expectRelease, "claim " + idOf(*opened), "vsync off", "render", "present"});
  CHECK(d.app.frameCount() == before + 2);
  CHECK_FALSE(d.app.vsync());
  d.fake.during = nullptr;
  // The new window is an ordinary one from here on.
  d.settle();
  CHECK((SDL_GetWindowFlags(d.app.platform().sdlWindow(opened->id())) & SDL_WINDOW_HIDDEN) == 0);
  CHECK(sdlWindows() == 2);
  CHECK_FALSE(d.ctx.needsRedraw());
}

TEST_CASE("the App's renderer: an off-thread pause") {
  Drawn d;
  // Raised on another thread while the owner thread is inside the renderer (present).
  bool once = true;
  d.fake.during = [&](const std::string& call) {
    if (call != "present" || !std::exchange(once, false)) return;
    std::thread([] {
      SDL_Event e{};
      e.type = SDL_EVENT_DID_ENTER_BACKGROUND;
      SDL_PushEvent(&e);
    }).join();
    CHECK(d.fake.paused);
  };
  d.ctx.requestRedraw();
  d.app.iterate(false);
  CHECK_FALSE(once);
  // Only the pause came from there. The rest waits for the next step, on the owner thread (the fake
  // checks the thread).
  CHECK(d.fake.take() == Calls{"render", "present", "pause"});
  CHECK_FALSE(d.ctx.suspended());
  d.app.iterate(false);
  CHECK(d.fake.take() == Calls{"pause", "background"});
  CHECK(d.ctx.suspended());
}

// The App's loop run from inside its renderer, as a scene's callback may: phones forbid GPU work after
// the background event, and the frame around it still has some to do.
namespace {

enum class RaisedBy { InnerPump, Thread, OuterStep };

void checkNested(const std::string& where, bool throws, RaisedBy by) {
  Drawn d;
  std::vector<Lifecycle> seen;
  d.app.setLifecycleHandler([&](Lifecycle l) { seen.push_back(l); });
  if (where == "recreate") d.fake.failures = 3;
  bool once = true;
  d.fake.during = [&](const std::string& call) {
    if (call != where || !std::exchange(once, false)) return;
    const auto toBackground = [](void*) { sendAppEvent(SDL_EVENT_DID_ENTER_BACKGROUND); };
    if (by == RaisedBy::Thread) std::thread([&] { toBackground(nullptr); }).join();
    // SDL's pump raises it on this thread, as on phones.
    if (by == RaisedBy::InnerPump) std::thread([&] { SDL_RunOnMainThread(toBackground, nullptr, false); }).join();
    d.app.iterate(false);
    if (by == RaisedBy::OuterStep) toBackground(nullptr);
    CHECK(d.fake.paused);  // at once, wherever it comes from
    const int renders = d.fake.renders;
    d.ctx.requestRedraw();
    d.app.iterate(false);
    const double start = seconds();
    for (int i = 0; i < 5; ++i) d.app.iterate(true);
    CHECK(seconds() - start >= 0.03);  // it sleeps
    CHECK(seconds() - start < 1);      // but not for good
    CHECK(d.fake.renders == renders);  // no frame before the event is applied
    CHECK_FALSE(d.ctx.suspended());
    CHECK_FALSE(d.app.suspended());
    CHECK(seen.empty());
    if (throws) throw std::runtime_error("the scene");
  };
  d.ctx.requestRedraw();
  if (throws) CHECK_THROWS_WITH_AS(d.app.iterate(false), "the scene", std::runtime_error);
  else d.app.iterate(false);
  REQUIRE_FALSE(once);
  // Applied by the next step at the latest, before a frame.
  d.app.iterate(false);
  CHECK(d.ctx.suspended());
  CHECK(d.app.suspended());
  std::vector<Lifecycle> expected{Lifecycle::DidEnterBackground};
  if (where == "recreate") expected.insert(expected.begin(), Lifecycle::DeviceReset);
  CHECK(seen == expected);
  const Calls calls = d.fake.take();
  REQUIRE_FALSE(calls.empty());
  CHECK(calls.back() == "background");
  CHECK(std::count(calls.begin(), calls.end(), "background") == 1);
  CHECK(recreates(calls) == (where == "recreate" ? 1 : 0));
  CHECK(std::count(calls.begin(), calls.end(), "wait") == 0);  // the frame around it was still open
  sendAppEvent(SDL_EVENT_WILL_ENTER_FOREGROUND);
  d.app.iterate(false);
  CHECK(d.fake.take() == Calls{"foreground", "unpause", "render", "present"});
}

}  // namespace

TEST_CASE("the App's renderer: a loop inside a frame applies no lifecycle event") {
  for (const RaisedBy by : {RaisedBy::InnerPump, RaisedBy::Thread, RaisedBy::OuterStep}) {
    CAPTURE(static_cast<int>(by));
    for (const char* where : {"render", "present"}) {
      for (const bool throws : {false, true}) {
        CAPTURE(where);
        CAPTURE(throws);
        checkNested(where, throws, by);
      }
    }
    checkNested("recreate", false, by);
  }
}

TEST_CASE("the App's renderer: a loop in the DeviceReset handler is inside no frame") {
  Drawn d;
  bool reset = false;
  d.app.setLifecycleHandler([&](Lifecycle l) {
    if (l != Lifecycle::DeviceReset) return;
    reset = true;
    const auto toBackground = [](void*) { sendAppEvent(SDL_EVENT_DID_ENTER_BACKGROUND); };
    std::thread([&] { SDL_RunOnMainThread(toBackground, nullptr, false); }).join();
    d.app.iterate(false);
    CHECK(d.app.suspended());
    CHECK(d.ctx.suspended());
  });
  d.fake.failures = 3;
  d.app.iterate(false);
  CHECK(reset);
  CHECK(d.app.suspended());
}

TEST_CASE("the App's renderer: a background event while the lifecycle handler runs waits for the GPU") {
  Drawn d;
  d.app.setLifecycleHandler([&](Lifecycle l) {
    if (l != Lifecycle::LowMemory) return;
    d.fake.take();
    sendAppEvent(SDL_EVENT_DID_ENTER_BACKGROUND);
    CHECK(d.fake.take() == Calls{"pause", "wait"});
  });
  sendAppEvent(SDL_EVENT_LOW_MEMORY);
  d.app.iterate(false);
  CHECK(d.fake.take() == Calls{"pause", "background"});
  CHECK(d.app.suspended());
}

TEST_CASE("the App's renderer: a queued event's handler does not overtake the background") {
  for (const bool returns : {false, true}) {
    CAPTURE(returns);
    Drawn d;
    std::vector<Lifecycle> seen;
    d.app.setLifecycleHandler([&](Lifecycle l) {
      seen.push_back(l);
      if (l != Lifecycle::LowMemory) return;
      CHECK(d.fake.paused);  // at once
      if (returns)
        std::thread([] {
          SDL_RunOnMainThread([](void*) { sendAppEvent(SDL_EVENT_WILL_ENTER_FOREGROUND); }, nullptr, false);
        }).join();
      d.ctx.requestRedraw();
      d.app.iterate(false);
    });
    std::thread([] { sendAppEvent(SDL_EVENT_LOW_MEMORY); }).join();
    CHECK(seen.empty());
    d.fake.take();
    sendAppEvent(SDL_EVENT_DID_ENTER_BACKGROUND);
    // All of it before the watch returns.
    std::vector<Lifecycle> expected{Lifecycle::LowMemory, Lifecycle::DidEnterBackground};
    if (returns) expected.push_back(Lifecycle::WillEnterForeground);
    CHECK(seen == expected);
    CHECK(d.ctx.suspended() == !returns);
    CHECK(d.fake.paused == !returns);
    const Calls calls = d.fake.take();
    const auto background = std::find(calls.begin(), calls.end(), "background");
    CHECK(background != calls.end());
    CHECK(std::find(calls.begin(), calls.end(), "render") >= background);  // no frame before it
    if (!returns) CHECK(std::find(calls.begin(), calls.end(), "render") == calls.end());
  }
}

TEST_CASE("the App's renderer: a loop inside a frame keeps the events' order") {
  Drawn d;
  std::vector<Lifecycle> seen;
  d.app.setLifecycleHandler([&](Lifecycle l) { seen.push_back(l); });
  bool once = true;
  d.fake.during = [&](const std::string& call) {
    if (call != "present" || !std::exchange(once, false)) return;
    sendAppEvent(SDL_EVENT_LOW_MEMORY);
    std::thread([] { sendAppEvent(SDL_EVENT_DID_ENTER_BACKGROUND); }).join();
    sendAppEvent(SDL_EVENT_WILL_ENTER_FOREGROUND);
    d.app.iterate(false);
    CHECK(seen.empty());
    sendAppEvent(SDL_EVENT_DID_ENTER_FOREGROUND);
  };
  d.ctx.requestRedraw();
  d.app.iterate(false);
  CHECK(seen == std::vector{Lifecycle::LowMemory, Lifecycle::DidEnterBackground, Lifecycle::WillEnterForeground,
                            Lifecycle::DidEnterForeground});
  CHECK_FALSE(d.ctx.suspended());
  CHECK_FALSE(d.fake.paused);
}

TEST_CASE("the App's renderer: the App is still busy after a loop inside its step") {
  Drawn d;
  bool once = true;
  d.app.setUpdateHandler([&](double) {
    if (!std::exchange(once, false)) return;
    d.app.iterate(false);
    d.fake.take();
    sendAppEvent(SDL_EVENT_DID_ENTER_BACKGROUND);
    CHECK_FALSE(d.ctx.suspended());
    CHECK(d.fake.take() == Calls{"pause", "wait"});
  });
  d.app.iterate(false);
  CHECK(d.fake.take() == Calls{"pause", "background"});
}

TEST_CASE("the App's renderer: a loop inside a frame leaves the lost device to the outer one") {
  Drawn d;
  bool once = true;
  d.fake.during = [&](const std::string& call) {
    if (call != "present" || !std::exchange(once, false)) return;
    d.fake.failures = 3;
    d.app.iterate(false);
    CHECK(recreates(d.fake.calls()) == 0);
  };
  d.ctx.requestRedraw();
  d.app.iterate(false);
  CHECK(recreates(d.fake.take()) == 1);
}

TEST_CASE("the App's renderer: a lost device is made again also when every frame throws") {
  for (const char* where : {"render", "present"}) {
    CAPTURE(where);
    const auto lost = [&](const auto& then) {
      Drawn d;
      std::vector<Lifecycle> seen;
      d.app.setLifecycleHandler([&](Lifecycle l) { seen.push_back(l); });
      d.fake.throwIn = where;
      d.fake.failures = 3;
      then(d, seen, [&] {
        d.ctx.requestRedraw();
        CHECK_THROWS_WITH_AS(d.app.iterate(false), where, std::runtime_error);
      });
    };
    lost([](Drawn& d, const std::vector<Lifecycle>& seen, const auto& fails) {
      fails();
      CHECK(recreates(d.fake.take()) == 1);
      CHECK(seen == std::vector{Lifecycle::DeviceReset});
    });
    // Not once the background was raised.
    lost([&](Drawn& d, const std::vector<Lifecycle>& seen, const auto& fails) {
      d.fake.during = [&](const std::string& call) {
        if (call == where && !d.fake.paused) sendAppEvent(SDL_EVENT_DID_ENTER_BACKGROUND);
      };
      fails();
      CHECK(recreates(d.fake.take()) == 0);
      CHECK(seen.empty());
    });
    // It never comes back: the scene's error is not hidden, and the App's is the next.
    lost([](Drawn& d, const std::vector<Lifecycle>&, const auto& fails) {
      d.fake.submitted = false;
      for (int i = 0; i < 6; ++i) {
        d.fake.failures = 3;
        fails();
      }
      CHECK(recreates(d.fake.take()) == 5);
      CHECK_THROWS_WITH_AS(d.app.iterate(false),
                           "wb::App: the GPU device was lost and could not be re-created: the fake's error",
                           std::runtime_error);
    });
  }
}

TEST_CASE("the App's renderer: device loss steps") {
  Drawn d;
  std::vector<Lifecycle> seen;
  d.app.setLifecycleHandler([&](Lifecycle l) { seen.push_back(l); });
  // While the device is made again the Context knows that it is gone: a trim does not reach the
  // renderer (it would be logged).
  d.fake.during = [&](const std::string& call) {
    if (call == "recreate") d.ctx.trimMemory();
  };
  const auto claimed = d.fake.windows;

  SUBCASE("a rising count asks for frames, the third failure re-creates") {
    for (std::uint32_t n = 1; n <= 2; ++n) {
      d.fake.failures = n;
      d.app.iterate(false);
      CHECK(d.ctx.needsRedraw());
      CHECK(recreates(d.fake.take()) == 0);
    }
    d.fake.failures = 3;
    d.app.iterate(false);
    CHECK(d.fake.take() == Calls{"render", "present", "recreate"});  // no claim: the renderer keeps them
    CHECK(d.fake.windows == claimed);
    CHECK(seen == std::vector{Lifecycle::DeviceReset});
    d.app.iterate(false);
    CHECK(d.fake.take() == Calls{"render", "present"});
    d.ctx.trimMemory();
    CHECK(d.fake.take() == Calls{"trim"});  // resumed
  }
  SUBCASE("a failed attempt is made again a second later, and not in the background") {
    d.fake.failures = 3;
    d.fake.failRecreates = 1;
    const double start = seconds();
    d.app.iterate(false);
    CHECK(d.fake.take() == Calls{"recreate"});
    CHECK(seen.empty());
    d.app.iterate(false);
    CHECK(recreates(d.fake.take()) == 0);
    // The loop's wait ends for it, though the UI is still.
    while (seen.empty() && seconds() - start < 5) d.app.iterate(true);
    CHECK(seconds() - start >= 0.99);
    CHECK(recreates(d.fake.take()) == 1);
    CHECK(seen == std::vector{Lifecycle::DeviceReset});
  }
  SUBCASE("a window opened while there is no device waits for it") {
    d.fake.failures = 3;
    d.fake.failRecreates = 1;
    d.app.iterate(false);
    REQUIRE(d.fake.take() == Calls{"recreate"});
    Window* tool = nullptr;
    CHECK_NOTHROW(tool = &d.ctx.createWindow({.title = "Tool", .size{120, 80}, .detached = true}));
    REQUIRE(tool != nullptr);
    Window& gone = d.ctx.createWindow({.title = "Gone", .size{120, 80}, .detached = true});
    CHECK(d.fake.recorded == std::vector{tool->id(), gone.id()});
    d.ctx.destroyWindow(gone);
    d.fake.take();
    const double start = seconds();
    while (seen.empty() && seconds() - start < 5) d.app.iterate(true);
    REQUIRE(seen == std::vector{Lifecycle::DeviceReset});
    // recreate took it: the App claims nothing again.
    const Calls calls = d.fake.take();
    CHECK(std::none_of(calls.begin(), calls.end(), [](const std::string& c) { return c.starts_with("claim"); }));
    CHECK(d.fake.recorded.empty());
    CHECK(d.fake.windows.size() == 2);
    CHECK(d.fake.windows.contains(tool->id()));
  }
  SUBCASE("none while paused") {
    sendAppEvent(SDL_EVENT_DID_ENTER_BACKGROUND);
    d.fake.failures = 3;
    d.fake.take();
    d.app.iterate(false);
    CHECK(d.fake.take().empty());
    sendAppEvent(SDL_EVENT_WILL_ENTER_FOREGROUND);
    d.app.iterate(false);
    CHECK(recreates(d.fake.take()) == 1);
  }
  SUBCASE("a device that never submits ends in the renderer's error") {
    d.fake.submitted = false;
    for (int i = 0; i < 5; ++i) {
      d.fake.failures = 3;
      CHECK_NOTHROW(d.app.iterate(false));
    }
    d.fake.failures = 3;
    CHECK_THROWS_WITH_AS(d.app.iterate(false),
                         "wb::App: the GPU device was lost and could not be re-created: the fake's error",
                         std::runtime_error);
    CHECK(recreates(d.fake.take()) == 5);
  }
  SUBCASE("submitted frames forgive the attempts") {
    for (int i = 0; i < 12; ++i) {
      d.fake.failures = 3;
      CHECK_NOTHROW(d.app.iterate(false));
    }
    CHECK(recreates(d.fake.take()) == 12);
  }
}

TEST_CASE("the App's renderer: a claim that throws rolls the window back") {
  Drawn d;
  d.fake.throwIn = "claim";
  const std::size_t windows = d.ctx.windows().size();
  CHECK_THROWS_WITH_AS(d.ctx.createWindow({.title = "Tool", .size{120, 80}, .detached = true}), "claim",
                       std::runtime_error);
  CHECK(d.ctx.windows().size() == windows);
  CHECK(sdlWindows() == 1);
  // Released all the same: the renderer ignores what it does not have.
  const Calls calls = d.fake.take();
  REQUIRE(calls.size() == 2);
  CHECK(calls[0].starts_with("claim "));
  CHECK(calls[1] == "release " + calls[0].substr(6));
  CHECK(d.fake.windows.size() == 1);
  // The App goes on, and the next window is an ordinary one.
  d.fake.throwIn.clear();
  Window& tool = d.ctx.createWindow({.title = "Tool", .size{120, 80}, .detached = true});
  d.app.iterate(false);
  CHECK((SDL_GetWindowFlags(d.app.platform().sdlWindow(tool.id())) & SDL_WINDOW_HIDDEN) == 0);
  CHECK(d.fake.windows.size() == 2);
}

TEST_CASE("the App's renderer: vsync goes through it") {
  Drawn d;
  CHECK(d.app.vsync());
  d.app.setVsync(false);
  CHECK(d.fake.take() == Calls{"vsync off"});
  CHECK_FALSE(d.app.vsync());
  d.fake.vsyncInUse = true;  // the device has nothing else
  CHECK(d.app.vsync());
}

TEST_CASE("the App's renderer: low memory trims it") {
  Drawn d;
  d.fake.trimmed = 4096;
  sendAppEvent(SDL_EVENT_LOW_MEMORY);
  CHECK(d.fake.take() == Calls{"trim"});
  CHECK(d.app.lastTrim().rendererBytes == 4096);
}

TEST_CASE("the App's renderer: a headless App makes none") {
  FakeAppRendererState fake;
  AppOptions o = with(fake);
  int made = 0;
  o.renderer = [&, make = fakeAppRenderer(fake)] {
    ++made;
    return make();
  };
  SUBCASE("the option") { o.headless = true; }
  SUBCASE("the environment") { SDL_setenv_unsafe("WIDGETBOX_APP_HEADLESS", "1", 1); }
  {
    App app(o);
    SDL_unsetenv_unsafe("WIDGETBOX_APP_HEADLESS");
    for (int i = 0; i < 3; ++i) app.iterate(false);
    CHECK(app.frameCount() >= 1);
    CHECK(app.renderer() == nullptr);
  }
  CHECK(made == 0);
  CHECK(fake.take().empty());
}

// Every step at which the constructor can throw: what it says, and that nothing stays behind.
TEST_CASE("the App's renderer: an open that throws leaves SDL as it was") {
  FakeAppRendererState fake;
  AppOptions o = with(fake);
  std::string expected;
  Calls calls;  // up to the throw, without the window's id
  bool driver = false;
  SUBCASE("SDL") {
    driver = true;
    expected = "";  // SDL's own words
  }
  SUBCASE("the factory") {
    o.renderer = []() -> std::unique_ptr<detail::AppRenderer> { throw std::runtime_error("factory"); };
    expected = "factory";
  }
  SUBCASE("a factory that makes nothing") {
    o.renderer = []() -> std::unique_ptr<detail::AppRenderer> { return nullptr; };
    expected = "wb::App: AppOptions::renderer made no renderer";
  }
  SUBCASE("the flags") {
    fake.throwIn = expected = "windowFlags";
    calls = {"windowFlags", "gone"};
  }
  SUBCASE("the window") {
    fake.flags = SDL_WINDOW_VULKAN | SDL_WINDOW_OPENGL;  // SDL refuses both
    expected = "";
    calls = {"windowFlags", "gone"};
  }
  SUBCASE("open") {
    fake.throwIn = expected = "open";
    calls = {"windowFlags", "open", "gone"};
  }
  SUBCASE("claim") {
    fake.throwIn = expected = "claim";
    calls = {"windowFlags", "open", "claim", "gone"};
  }
  // A host with SDL up already keeps what it has.
  for (const bool host : {false, true}) {
    CAPTURE(host);
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
    if (host) REQUIRE(SDL_InitSubSystem(SDL_INIT_EVENTS));
    const SDL_InitFlags before = SDL_WasInit(0);
    SDL_ResetHint(SDL_HINT_IME_IMPLEMENTED_UI);
    if (host) SDL_SetHint(SDL_HINT_IME_IMPLEMENTED_UI, "candidates");
    const std::string ime = hint(SDL_HINT_IME_IMPLEMENTED_UI), saver = hint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER);
    if (driver) SDL_setenv_unsafe("SDL_VIDEO_DRIVER", "none such", 1);
    std::string what;
    try {
      const App app(o);
      what = "(no exception)";
    } catch (const std::runtime_error& e) {
      what = e.what();
    }
    if (driver) SDL_setenv_unsafe("SDL_VIDEO_DRIVER", "offscreen", 1);
    if (expected.empty()) {
      CHECK_FALSE(what.empty());
      CHECK(what != "(no exception)");
    } else {
      CHECK(what == expected);
    }
    Calls got = fake.take();
    for (std::string& c : got) c = c.substr(0, c.find(' '));
    CHECK(got == calls);
    CHECK(fake.alive == 0);
    CHECK(SDL_WasInit(0) == before);
    CHECK(sdlWindows() == 0);
    CHECK(hint(SDL_HINT_IME_IMPLEMENTED_UI) == ime);
    CHECK(hint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER) == saver);
    if (host) {
      // No watch is left: neither the App's nor the Platform's (ASan sees a call into a dead one).
      sendAppEvent(SDL_EVENT_DID_ENTER_BACKGROUND);
      CHECK(fake.take().empty());
      SDL_QuitSubSystem(SDL_INIT_EVENTS);
    }
  }
  // An App without the option starts in the same process.
  App app(AppOptions{.size{320, 200}, .installText = false, .headless = true});
  app.iterate(false);
  CHECK(app.frameCount() == 1);
}
