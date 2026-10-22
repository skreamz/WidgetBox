#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <climits>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <stdexcept>
#include <string>
#include <optional>
#include <string_view>
#include <thread>
#include <vector>

#include <widgetbox/app.hpp>
#include <widgetbox/sdl3.hpp>

#include "app_detail.hpp"
#if WB_SDL3_HAS_TEXT
#include <widgetbox/text.hpp>
#endif

using namespace wb;

namespace {

using Clock = std::chrono::steady_clock;

long long msSince(Clock::time_point t0) {
  return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count();
}

void pushCloseRequest(SDL_Window* s) {
  SDL_Event e;
  SDL_zero(e);
  e.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED;
  e.window.windowID = SDL_GetWindowID(s);
  REQUIRE(SDL_PushEvent(&e));
}

// SDL_Quit (run by ~App) resets every hint, including the offscreen driver test_main.cpp sets.
// Declared before the App: it sets the hint for the App and restores it after ~App.
struct OffscreenDriver {
  OffscreenDriver() { set(); }
  ~OffscreenDriver() { set(); }
  OffscreenDriver(const OffscreenDriver&) = delete;
  OffscreenDriver& operator=(const OffscreenDriver&) = delete;
  static void set() { SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen"); }
};

// Records, while it is painted, its window's dpi scale and whether the SDL window is hidden.
struct PaintProbe : Widget {
  sdl3::Platform* platform = nullptr;
  int paints = 0;
  float dpi = 0;
  bool hidden = false;
  void paintContent(Painter&) override {
    ++paints;
    dpi = window()->dpiScale();
    SDL_Window* s = platform->sdlWindow(window()->id());
    hidden = s && (SDL_GetWindowFlags(s) & SDL_WINDOW_HIDDEN) != 0;
  }
};

// A window event built field by field: aggregate init would put data1 in the timestamp's slot.
SDL_Event exposeEvent(SDL_WindowID sdlId, Sint32 data1) {
  SDL_Event e{};
  e.window.type = SDL_EVENT_WINDOW_EXPOSED;
  e.window.windowID = sdlId;
  e.window.data1 = data1;
  return e;
}

// What Windows and macOS send from inside their modal live-resize loop.
SDL_Event live(SDL_WindowID sdlId) { return exposeEvent(sdlId, 1); }

SDL_WindowID mainSdlId(App& app) { return SDL_GetWindowID(app.platform().sdlWindow(app.window().id())); }

// Aborts the process with a message if not disarmed within `seconds`, so a deadlocked test
// reports instead of wedging (ctest's TIMEOUT is the backstop).
class Watchdog {
public:
  Watchdog(const char* what, int seconds)
      : thread_([this, what, seconds] {
          std::unique_lock lock(m_);
          if (!cv_.wait_for(lock, std::chrono::seconds(seconds), [this] { return done_; })) {
            std::fprintf(stderr, "Watchdog: %s did not finish within %d s (deadlock?)\n", what, seconds);
            std::fflush(stderr);
            std::abort();
          }
        }) {}
  ~Watchdog() {
    {
      std::lock_guard lock(m_);
      done_ = true;
    }
    cv_.notify_one();
    thread_.join();
  }
  Watchdog(const Watchdog&) = delete;
  Watchdog& operator=(const Watchdog&) = delete;

private:
  std::mutex m_;
  std::condition_variable cv_;
  bool done_ = false;
  std::thread thread_;
};

bool hasWindow(Context& ctx, WindowId id) {
  for (Window* w : ctx.windows())
    if (w->id() == id) return true;
  return false;
}

}  // namespace

TEST_CASE("waitTimeoutMs") {
  CHECK(wb::waitTimeoutMs(true, true, std::nullopt) == 0);
  CHECK(wb::waitTimeoutMs(false, true, std::nullopt) == -1);
  CHECK(wb::waitTimeoutMs(false, true, 0.0105) == 11);
  CHECK(wb::waitTimeoutMs(true, false, std::nullopt) == -1);  // minimized and animating: no spin
  CHECK(wb::waitTimeoutMs(true, false, 0.5) == 500);
  CHECK(wb::waitTimeoutMs(false, true, -1.0) == 0);
  CHECK(wb::waitTimeoutMs(false, true, 1e12) == INT_MAX);
}

TEST_CASE("App creates a titled main window that clears its background") {
  OffscreenDriver offscreen;
  App app(AppOptions{.title = "Hello", .size{400, 300}, .headless = true});
  CHECK(std::string_view(SDL_GetCurrentVideoDriver()) == "offscreen");
  CHECK(app.renderer() == nullptr);
  Window& w = app.window();
  CHECK(w.title() == "Hello");
  CHECK(w.clearBackground());
  CHECK_FALSE(w.isFallbackFloating());
  REQUIRE(app.context().windows().size() == 1);
  CHECK(app.context().windows()[0] == &w);
  SDL_Window* s = app.platform().sdlWindow(w.id());
  REQUIRE(s != nullptr);
  CHECK(std::string(SDL_GetWindowTitle(s)) == "Hello");
  int sw = 0, sh = 0;
  SDL_GetWindowSize(s, &sw, &sh);
  CHECK(sw == 400);
  CHECK(sh == 300);
  // Hidden until the first frame is rendered, then shown.
  CHECK((SDL_GetWindowFlags(s) & SDL_WINDOW_HIDDEN) != 0);
  CHECK(app.frameCount() == 0);
  app.iterate(false);
  CHECK(app.frameCount() == 1);
  CHECK((SDL_GetWindowFlags(s) & SDL_WINDOW_HIDDEN) == 0);
}

TEST_CASE("App installs wb::text when it is built, unless told not to") {
  {
    OffscreenDriver offscreen;
    App app(AppOptions{.headless = true});
#if WB_SDL3_HAS_TEXT
    CHECK(dynamic_cast<wb::text::FontSystem*>(&app.context().fonts()) != nullptr);
#else
    CHECK(dynamic_cast<wb::MonoTestFont*>(&app.context().fonts()) != nullptr);
#endif
  }
  {
    OffscreenDriver offscreen;
    App app(AppOptions{.installText = false, .headless = true});
    CHECK(dynamic_cast<wb::MonoTestFont*>(&app.context().fonts()) != nullptr);
  }
}

TEST_CASE("iterate renders only on demand") {
  OffscreenDriver offscreen;
  App app(AppOptions{.headless = true});
  CHECK(app.iterate(false));
  CHECK(app.frameCount() == 1);
  CHECK(app.iterate(false));
  CHECK(app.frameCount() == 1);
  app.window().root().invalidatePaint();
  CHECK(app.iterate(false));
  CHECK(app.frameCount() == 2);
  CHECK(app.iterate(false));
  CHECK(app.frameCount() == 2);
  // A resize of the SDL window is picked up by syncWindows and redraws.
  SDL_Window* s = app.platform().sdlWindow(app.window().id());
  REQUIRE(s != nullptr);
  REQUIRE(SDL_SetWindowSize(s, 500, 320));
  SDL_SyncWindow(s);
  CHECK(app.iterate(false));
  CHECK(app.window().size().w == doctest::Approx(500));
  CHECK(app.frameCount() == 3);
}

TEST_CASE("post from another thread wakes a blocking iterate") {
  OffscreenDriver offscreen;
  App app(AppOptions{.headless = true});
  app.iterate(false);  // consume the initial redraw
  // Showing the main window queued events (shown, focus); drain them so only the post can end
  // the wait.
  app.iterate(false);
  REQUIRE_FALSE(SDL_HasEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST));
  // Two rounds: the first wake event must be consumed through processEvent, or the coalesced
  // wake hook never pushes the second.
  for (int round = 0; round < 2; ++round) {
    CAPTURE(round);
    std::atomic<bool> ran{false};
    const auto t0 = Clock::now();
    std::thread poster([&] {
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      app.context().post([&] { ran = true; });
    });
    CHECK(app.iterate(true));
    const auto elapsed = msSince(t0);
    poster.join();
    CHECK(ran.load());
    CHECK(elapsed >= 40);  // it really blocked until the post
    CHECK(elapsed < 1500);
  }
}

TEST_CASE("a timer wakes a blocking iterate") {
  OffscreenDriver offscreen;
  App app(AppOptions{.headless = true});
  app.iterate(false);
  // Drain the events showing the main window queued, so only the timer can end the wait.
  app.iterate(false);
  REQUIRE_FALSE(SDL_HasEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST));
  bool fired = false;
  app.context().addTimer(0.05, [&] { fired = true; });
  const auto t0 = Clock::now();
  for (int i = 0; i < 3 && !fired; ++i) app.iterate(true);
  const auto elapsed = msSince(t0);
  CHECK(fired);
  CHECK(elapsed >= 40);  // it really blocked until the timer
  CHECK(elapsed < 1000);
}

TEST_CASE("closing the main window ends run with 0, quit(3) from a job ends it with 3") {
  {
    OffscreenDriver offscreen;
    App app(AppOptions{.headless = true});
    app.iterate(false);
    pushCloseRequest(app.platform().sdlWindow(app.window().id()));
    CHECK(app.run() == 0);
  }
  {
    OffscreenDriver offscreen;
    App app(AppOptions{.headless = true});
    App* p = &app;
    app.context().post([p] { p->quit(3); });
    CHECK(app.run() == 3);
  }
  {
    // The first quit wins. Within one iterate events are drained before posted jobs run, so
    // the job's quit(3) runs one iterate before the later main-window close, SDL_EVENT_QUIT
    // and quit(5), none of which may overwrite it.
    OffscreenDriver offscreen;
    App app(AppOptions{.headless = true});
    App* p = &app;
    app.context().post([p] { p->quit(3); });
    CHECK_FALSE(app.iterate(false));
    pushCloseRequest(app.platform().sdlWindow(app.window().id()));
    SDL_Event e;
    SDL_zero(e);
    e.type = SDL_EVENT_QUIT;
    REQUIRE(SDL_PushEvent(&e));
    app.context().post([p] { p->quit(5); });
    CHECK_FALSE(app.iterate(false));
    CHECK_FALSE(SDL_HasEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST));  // the close and quit were handled
    CHECK(app.run() == 3);
  }
  {
    // SDL_EVENT_QUIT ends the loop too.
    OffscreenDriver offscreen;
    App app(AppOptions{.headless = true});
    SDL_Event e;
    SDL_zero(e);
    e.type = SDL_EVENT_QUIT;
    REQUIRE(SDL_PushEvent(&e));
    CHECK(app.run() == 0);
  }
}

TEST_CASE("closing a detached window destroys it") {
  OffscreenDriver offscreen;
  App app(AppOptions{.headless = true});
  app.iterate(false);
  Window& tool = app.context().createWindow({.title = "Tool", .size{200, 100}, .detached = true});
  const WindowId id = tool.id();
  SDL_Window* s = app.platform().sdlWindow(id);
  REQUIRE(s != nullptr);
  pushCloseRequest(s);
  CHECK(app.iterate(false));  // the app keeps running
  CHECK_FALSE(hasWindow(app.context(), id));
  CHECK(app.platform().sdlWindow(id) == nullptr);
  CHECK(hasWindow(app.context(), app.window().id()));
}

TEST_CASE("destroying an App with detached windows tears down cleanly") {
  // Run under ASan: ~App clears the platform callbacks before the renderer goes away, and
  // ~Platform then destroys the detached SDL windows.
  int destroyed = 0;
  {
    OffscreenDriver offscreen;
    App app(AppOptions{.headless = true});
    for (int i = 0; i < 3; ++i) {
      Window& w = app.context().createWindow({.title = "Tool", .size{120, 80}, .detached = true});
      w.root().destroyed.connect([&] { ++destroyed; });
      REQUIRE(app.platform().sdlWindow(w.id()) != nullptr);
    }
    app.iterate(false);
    CHECK(app.context().windows().size() == 4);
  }
  CHECK(destroyed == 3);
  // SDL_Quit ran: video is down again.
  CHECK(SDL_WasInit(SDL_INIT_VIDEO) == 0);
}

TEST_CASE("an iterate with nothing to do after a minimize does not spin") {
  OffscreenDriver offscreen;
  App app(AppOptions{.headless = true});
  app.iterate(false);
  SDL_Window* s = app.platform().sdlWindow(app.window().id());
  REQUIRE(s != nullptr);
  SDL_HideWindow(s);  // hidden after its first show: no longer visible
  app.iterate(false);
  app.context().requestRedraw();
  bool fired = false;
  app.context().addTimer(0.05, [&] { fired = true; });
  // needsRedraw with no visible window waits for the timer instead of returning at once.
  const auto t0 = Clock::now();
  app.iterate(true);
  CHECK(msSince(t0) >= 40);
  CHECK(fired);
}

TEST_CASE("only shown, unminimized, unoccluded windows count as visible") {
  CHECK(detail::countsAsVisible(0));
  CHECK(detail::countsAsVisible(SDL_WINDOW_RESIZABLE | SDL_WINDOW_INPUT_FOCUS));
  CHECK_FALSE(detail::countsAsVisible(SDL_WINDOW_HIDDEN));
  CHECK_FALSE(detail::countsAsVisible(SDL_WINDOW_MINIMIZED));
  CHECK_FALSE(detail::countsAsVisible(SDL_WINDOW_OCCLUDED));
  CHECK_FALSE(detail::countsAsVisible(SDL_WINDOW_OCCLUDED | SDL_WINDOW_RESIZABLE));
}

TEST_CASE("a detached window created in update is painted hidden at the display scale, then shown") {
  OffscreenDriver offscreen;
  App app(AppOptions{.headless = true});
  app.iterate(false);
  PaintProbe* probe = nullptr;
  WindowId id{};
  app.context().post([&] {
    // A dpi the display does not have: syncWindows must correct it before the first frame.
    Window& w = app.context().createWindow({.title = "Tool", .size{200, 100}, .dpiScale = 3.0f, .detached = true});
    id = w.id();
    probe = &w.root().add<PaintProbe>();
    probe->platform = &app.platform();
  });
  app.iterate(false);
  REQUIRE(probe != nullptr);
  SDL_Window* s = app.platform().sdlWindow(id);
  REQUIRE(s != nullptr);
  CHECK(probe->paints >= 1);
  CHECK(probe->hidden);  // the first frame was painted before the show
  CHECK(probe->dpi == doctest::Approx(SDL_GetWindowDisplayScale(s)));
  CHECK((SDL_GetWindowFlags(s) & SDL_WINDOW_HIDDEN) == 0);
}

TEST_CASE("a detached window waiting for its first frame counts as visible") {
  OffscreenDriver offscreen;
  App app(AppOptions{.headless = true});
  app.iterate(false);
  SDL_HideWindow(app.platform().sdlWindow(app.window().id()));
  app.iterate(false);
  // The only window that could show is the new, still hidden one: the loop must render it now
  // rather than block. The timer only bounds a wrong wait.
  Window& tool = app.context().createWindow({.title = "Tool", .size{200, 100}, .detached = true});
  REQUIRE(app.platform().isPendingShow(tool.id()));
  app.context().addTimer(1.0, [] {});
  SDL_PumpEvents();
  SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
  const auto t0 = Clock::now();
  app.iterate(true);
  CHECK(msSince(t0) < 500);
  CHECK_FALSE(app.platform().isPendingShow(tool.id()));
  CHECK((SDL_GetWindowFlags(app.platform().sdlWindow(tool.id())) & SDL_WINDOW_HIDDEN) == 0);
}

TEST_CASE("WIDGETBOX_APP_SMOKE_ITERATIONS bounds run") {
  REQUIRE(SDL_setenv_unsafe("WIDGETBOX_APP_SMOKE_ITERATIONS", "3", 1) == 0);
  {
    OffscreenDriver offscreen;
    App app(AppOptions{.headless = true});
    // Returns without a quit: three non-blocking iterations, only the first of which renders.
    CHECK(app.run() == 0);
    CHECK(app.frameCount() == 1);
  }
  SDL_unsetenv_unsafe("WIDGETBOX_APP_SMOKE_ITERATIONS");
}

TEST_CASE("WIDGETBOX_APP_HEADLESS forces headless") {
  REQUIRE(SDL_setenv_unsafe("WIDGETBOX_APP_HEADLESS", "1", 1) == 0);
  {
    OffscreenDriver offscreen;
    App app(AppOptions{.headless = false});
    CHECK(app.renderer() == nullptr);
    app.iterate(false);
    CHECK(app.frameCount() == 1);
  }
  SDL_unsetenv_unsafe("WIDGETBOX_APP_HEADLESS");
}

TEST_CASE("~App leaves SDL subsystems a host initialized itself") {
  OffscreenDriver offscreen;
  REQUIRE(SDL_InitSubSystem(SDL_INIT_EVENTS));
  {
    App app(AppOptions{.headless = true});
    app.iterate(false);
  }
  CHECK(SDL_WasInit(SDL_INIT_EVENTS) != 0);
  CHECK(SDL_WasInit(SDL_INIT_VIDEO) == 0);
  // SDL was kept alive, so the hints survived the App.
  const char* driver = SDL_GetHint(SDL_HINT_VIDEO_DRIVER);
  CHECK((driver && std::string_view(driver) == "offscreen"));
  SDL_QuitSubSystem(SDL_INIT_EVENTS);
  CHECK(SDL_WasInit(0) == 0);
  SDL_Quit();
}

TEST_CASE("a live-resize expose on the UI thread renders a frame from the event watch") {
  OffscreenDriver offscreen;
  App app(AppOptions{.headless = true});
  app.iterate(false);
  const auto f0 = app.frameCount();
  SDL_Event e = live(mainSdlId(app));
  REQUIRE(SDL_PushEvent(&e));
  CHECK(app.frameCount() == f0 + 1);  // before any iterate
}

TEST_CASE("an ordinary expose or one pushed from another thread is left to the loop") {
  OffscreenDriver offscreen;
  App app(AppOptions{.headless = true});
  app.iterate(false);
  const auto f0 = app.frameCount();
  SDL_Event ordinary = exposeEvent(mainSdlId(app), 0);
  REQUIRE(SDL_PushEvent(&ordinary));
  CHECK(app.frameCount() == f0);
  app.iterate(false);
  CHECK(app.frameCount() == f0 + 1);

  bool pushed = false;
  std::thread other([&] {
    SDL_Event e = live(mainSdlId(app));
    pushed = SDL_PushEvent(&e);
  });
  other.join();
  REQUIRE(pushed);
  CHECK(app.frameCount() == f0 + 1);
  app.iterate(false);
  CHECK(app.frameCount() == f0 + 2);
}

TEST_CASE("an expose raised during the App's own update is not handled re-entrantly") {
  OffscreenDriver offscreen;
  App app(AppOptions{.headless = true});
  app.iterate(false);
  const auto f0 = app.frameCount();
  const SDL_WindowID id = mainSdlId(app);
  bool pushed = false;
  std::uint64_t framesAfterPush = 0;
  app.context().post([&] {
    SDL_Event e = live(id);
    pushed = SDL_PushEvent(&e);
    framesAfterPush = app.frameCount();
    // After the push: a re-entrant watch frame would not absorb it, so the loop's own frame
    // would come on top.
    app.window().root().invalidatePaint();
  });
  app.iterate(false);
  CHECK(pushed);
  CHECK(framesAfterPush == f0);
  CHECK(app.frameCount() == f0 + 1);
}

TEST_CASE("posts from worker threads during live-resize frames never deadlock") {
  OffscreenDriver offscreen;
  App app(AppOptions{.headless = true});
  app.iterate(false);
  const auto f0 = app.frameCount();
  const SDL_WindowID id = mainSdlId(app);
  std::atomic<int> counter{0};
  std::atomic<int> finished{0};
  int exposes = 0;
  {
    Watchdog watchdog("the live-resize deadlock test", 90);
    std::vector<std::thread> workers;
    // Joined even when a REQUIRE throws, so a failure reports instead of std::terminate.
    struct JoinAll {
      std::vector<std::thread>& threads;
      ~JoinAll() {
        for (auto& t : threads)
          if (t.joinable()) t.join();
      }
    } joinAll{workers};
    for (int t = 0; t < 4; ++t)
      workers.emplace_back([&] {
        for (int i = 0; i < 2000; ++i) app.context().post([&] { ++counter; });
        ++finished;
      });
    // The wake hook is coalesced: a worker's post pushes the wake event only after processEvent
    // consumed the last one. So each live expose (a watch frame) is followed by an iterate that
    // consumes it, keeping the workers' wake pushes racing the watch frames until they finish.
    while (exposes < 300 || finished.load() < 4) {
      SDL_Event e = live(id);
      REQUIRE(SDL_PushEvent(&e));
      ++exposes;
      app.iterate(false);
    }
    for (auto& w : workers) w.join();
    for (int i = 0; i < 5 && counter.load() != 8000; ++i) app.iterate(false);
  }
  CAPTURE(exposes);
  CHECK(counter.load() == 8000);
  CHECK(app.frameCount() >= f0 + 300);
}

TEST_CASE("an exception from a live-resize frame is rethrown by the next iterate") {
  OffscreenDriver offscreen;
  App app(AppOptions{.headless = true});
  app.iterate(false);
  app.context().post([] { throw std::runtime_error("job failed"); });
  SDL_Event e = live(mainSdlId(app));
  REQUIRE(SDL_PushEvent(&e));  // the watch frame runs the job and keeps its exception
  CHECK_THROWS_WITH_AS(app.iterate(false), "job failed", std::runtime_error);
  // Rethrown once: the App and its watch keep working.
  CHECK(app.iterate(false));
  const auto f0 = app.frameCount();
  REQUIRE(SDL_PushEvent(&e));
  CHECK(app.frameCount() == f0 + 1);
}

TEST_CASE("an event dequeued by the poll a watch frame threw in is still processed") {
  OffscreenDriver offscreen;
  App app(AppOptions{.headless = true});
  app.iterate(false);
  app.iterate(false);  // drain the show and focus events
  const SDL_WindowID id = mainSdlId(app);
  const Uint32 wakeType = app.platform().wakeEventType();
  bool quitFirst = false;
  SUBCASE("the wake event") {}
  SUBCASE("SDL_EVENT_QUIT") { quitFirst = true; }
  if (quitFirst) {
    SDL_Event q{};
    q.type = SDL_EVENT_QUIT;
    REQUIRE(SDL_PushEvent(&q));
  }
  // The post queues the wake event (behind the quit, if any).
  app.context().post([] { throw std::runtime_error("job failed"); });
  // A main-thread callback runs inside the next SDL_PollEvent's pump, while the App is idle, as
  // a modal resize loop does: its live expose runs a watch frame there, which runs the job.
  static SDL_WindowID target;
  target = id;
  std::thread other([] {
    SDL_RunOnMainThread(
        [](void*) {
          SDL_Event e = live(target);
          SDL_PushEvent(&e);
        },
        nullptr, false);
  });
  other.join();
  CHECK_THROWS_WITH_AS(app.iterate(false), "job failed", std::runtime_error);
  if (quitFirst) {
    CHECK_FALSE(app.iterate(false));  // the quit was not lost
  } else {
    // The wake event was consumed through processEvent: the next post pushes a new one.
    REQUIRE_FALSE(SDL_HasEvent(wakeType));
    app.context().post([] {});
    CHECK(SDL_HasEvent(wakeType));
  }
}

TEST_CASE("~App logs a live-resize frame error no iterate rethrew") {
  OffscreenDriver offscreen;
  SDL_LogOutputFunction oldFn = nullptr;
  void* oldData = nullptr;
  SDL_GetLogOutputFunction(&oldFn, &oldData);
  // Restores the log function on every exit, a failed REQUIRE or a throw included.
  struct LogRestore {
    SDL_LogOutputFunction fn;
    void* data;
    ~LogRestore() { SDL_SetLogOutputFunction(fn, data); }
  } restore{oldFn, oldData};
  static std::string logged;
  logged.clear();
  SDL_SetLogOutputFunction(
      [](void*, int, SDL_LogPriority priority, const char* message) {
        if (priority == SDL_LOG_PRIORITY_ERROR) logged += message;
      },
      nullptr);
  {
    App app(AppOptions{.headless = true});
    app.iterate(false);
    app.context().post([] { throw std::runtime_error("job failed"); });
    SDL_Event e = live(mainSdlId(app));
    REQUIRE(SDL_PushEvent(&e));
  }
  CHECK(logged == "wb::App: a live-resize frame threw: job failed");
}

namespace {

// Records the root's width each time it is painted.
struct RootWidthProbe : Widget {
  int paints = 0;
  float rootWidth = 0;
  void paintContent(Painter&) override {
    ++paints;
    rootWidth = window()->root().bounds().w;
  }
};

// Handles Back itself while focused.
struct BackEater : Widget {
  int backs = 0;
  bool focusable() const override { return true; }
  bool handleEvent(const Event& e) override {
    if (const auto* k = std::get_if<KeyEvent>(&e); k && k->key == Key::Back) {
      ++backs;
      return true;
    }
    return false;
  }
};

void pushBack(SDL_Window* s) {
  SDL_Event e{};
  e.key.type = SDL_EVENT_KEY_DOWN;
  e.key.windowID = SDL_GetWindowID(s);
  e.key.key = SDLK_AC_BACK;
  e.key.down = true;
  REQUIRE(SDL_PushEvent(&e));
}

struct LogCapture {
  SDL_LogOutputFunction oldFn = nullptr;
  void* oldData = nullptr;
  std::vector<std::string> lines;
  LogCapture() {
    SDL_GetLogOutputFunction(&oldFn, &oldData);
    SDL_SetLogOutputFunction(
        [](void* self, int, SDL_LogPriority, const char* msg) { static_cast<LogCapture*>(self)->lines.emplace_back(msg); },
        this);
  }
  ~LogCapture() { SDL_SetLogOutputFunction(oldFn, oldData); }
  LogCapture(const LogCapture&) = delete;
  LogCapture& operator=(const LogCapture&) = delete;
};

}  // namespace

TEST_CASE("a resize while suspended is laid out before the first frame after resume") {
  OffscreenDriver offscreen;
  App app(AppOptions{.size{400, 800}, .headless = true});
  auto& probe = app.window().root().add<RootWidthProbe>();
  app.iterate(false);
  REQUIRE(probe.paints == 1);
  REQUIRE(probe.rootWidth == doctest::Approx(400));
  Context& ctx = app.context();
  // Task 4 switches this to SDL_EVENT_DID_ENTER_BACKGROUND through the lifecycle path.
  ctx.suspend();
  SDL_Window* s = app.platform().sdlWindow(app.window().id());
  REQUIRE(SDL_SetWindowSize(s, 800, 400));
  SDL_SyncWindow(s);
  SDL_Event e{};
  e.window.type = SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED;
  e.window.windowID = SDL_GetWindowID(s);
  e.window.data1 = 800;
  e.window.data2 = 400;
  REQUIRE(SDL_PushEvent(&e));
  app.iterate(false);
  CHECK(probe.paints == 1);  // nothing is painted while suspended
  CHECK(app.window().size().w == doctest::Approx(800));
  ctx.resume();
  app.iterate(false);
  CHECK(probe.paints == 2);
  CHECK(probe.rootWidth == doctest::Approx(800));
}

TEST_CASE("an unhandled Back reaches App::onBack, a handled one does not") {
  OffscreenDriver offscreen;
  App app(AppOptions{.headless = true});
  int count = 0;
  bool result = true;
  app.onBack([&] {
    ++count;
    return result;
  });
  app.iterate(false);
  SDL_Window* s = app.platform().sdlWindow(app.window().id());
  pushBack(s);
  app.iterate(false);
  CHECK(count == 1);

  auto& eater = app.window().root().add<BackEater>();
  app.iterate(false);
  eater.focus();
  pushBack(s);
  app.iterate(false);
  CHECK(eater.backs == 1);
  CHECK(count == 1);

  // A handler that declines runs the system action: a no-op off Android.
  eater.remove();
  result = false;
  pushBack(s);
  app.iterate(false);
  CHECK(count == 2);
  CHECK(app.iterate(false));

  // Without a handler the system action runs.
  app.onBack(nullptr);
  pushBack(s);
  CHECK(app.iterate(false));
  CHECK(count == 2);
}

TEST_CASE("Back from a detached OS window reaches App::onBack") {
  OffscreenDriver offscreen;
  App app(AppOptions{.headless = true});
  REQUIRE(app.supportsMultipleWindows());
  int count = 0;
  app.onBack([&] {
    ++count;
    return true;
  });
  app.iterate(false);
  Window* tool = nullptr;
  app.context().post([&] { tool = &app.context().createWindow({.title = "Tool", .size{200, 100}, .detached = true}); });
  app.iterate(false);
  REQUIRE(tool != nullptr);
  SDL_Window* s = app.platform().sdlWindow(tool->id());
  REQUIRE(s != nullptr);
  pushBack(s);
  app.iterate(false);
  CHECK(count == 1);

  // Created outside iterate, then Back before any frame.
  Window& tool2 = app.context().createWindow({.title = "Tool 2", .size{200, 100}, .detached = true});
  pushBack(app.platform().sdlWindow(tool2.id()));
  app.iterate(false);
  CHECK(count == 2);
}

TEST_CASE("App is not mobile on the desktop") {
  OffscreenDriver offscreen;
  App app(AppOptions{.headless = true});
  CHECK_FALSE(app.mobile());
  CHECK(app.supportsMultipleWindows());
}

TEST_CASE("App logs its first frame once") {
  OffscreenDriver offscreen;
  App app(AppOptions{.size{400, 300}, .headless = true});
  LogCapture log;
  for (int i = 0; i < 3; ++i) {
    app.window().root().invalidatePaint();
    app.iterate(false);
  }
  REQUIRE(app.frameCount() == 3);
  int pw = 0, ph = 0;
  SDL_GetWindowSizeInPixels(app.platform().sdlWindow(app.window().id()), &pw, &ph);
  const std::string expected = "wb::App: first frame " + std::to_string(pw) + "x" + std::to_string(ph) + " px";
  int firstFrame = 0;
  for (const std::string& l : log.lines)
    if (l.starts_with("wb::App: first frame")) {
      ++firstFrame;
      CHECK(l == expected);
    }
  CHECK(firstFrame == 1);
}

TEST_CASE("isLiveResizeExpose") {
  OffscreenDriver offscreen;
  App app(AppOptions{.headless = true});
  const SDL_WindowID id = mainSdlId(app);
  CHECK(detail::isLiveResizeExpose(exposeEvent(id, 1)));
  CHECK_FALSE(detail::isLiveResizeExpose(exposeEvent(id, 0)));
  SDL_Event wake{};
  wake.type = app.platform().wakeEventType();
  wake.window.data1 = 1;
  CHECK_FALSE(detail::isLiveResizeExpose(wake));
}
