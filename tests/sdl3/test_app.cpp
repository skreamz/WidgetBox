#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <climits>
#include <cstdint>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <stdexcept>
#include <string>
#include <optional>
#include <span>
#include <string_view>
#include <thread>
#include <vector>

#include <widgetbox/app.hpp>
#include <widgetbox/layout.hpp>
#include <widgetbox/sdl3.hpp>
#include <widgetbox/text_field.hpp>
#include <widgetbox/widgets.hpp>

#include "app_detail.hpp"
#include "sdl_support.hpp"
#if WB_SDL3_HAS_NATIVE
#include <widgetbox/native.hpp>

#include "native_detail.hpp"  // forceScreenReaderForTesting
#include "native_link_detail.hpp"  // setActivitySourceForTesting
#endif
#if WB_SDL3_HAS_TEXT
#include <widgetbox/text.hpp>
#endif

using namespace wb;

// The options of every App below. tests/app_vulkan builds this file a second time, where they give the
// App a renderer: WB_TEST_APP_RENDERER is 1 there.
#ifndef WB_TEST_APP_OPTIONS
#define WB_TEST_APP_OPTIONS(...) \
  AppOptions{__VA_ARGS__}
#define WB_TEST_APP_RENDERER 0
#endif

namespace {

// The frames until a new App rests: with a renderer one more, as the first came while the window was
// still hidden.
constexpr std::uint64_t kFirstFrames = WB_TEST_APP_RENDERER ? 2 : 1;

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
  App app(WB_TEST_APP_OPTIONS(.title = "Hello", .size{400, 300}, .headless = true));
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
    App app(WB_TEST_APP_OPTIONS(.headless = true));
#if WB_SDL3_HAS_TEXT
    REQUIRE(wb::text::installed(app.context()) != nullptr);
    CHECK(wb::text::installed(app.context()) == &app.context().fonts());
#else
    CHECK(dynamic_cast<wb::MonoTestFont*>(&app.context().fonts()) != nullptr);
#endif
  }
  {
    OffscreenDriver offscreen;
    App app(WB_TEST_APP_OPTIONS(.installText = false, .headless = true));
    CHECK(dynamic_cast<wb::MonoTestFont*>(&app.context().fonts()) != nullptr);
  }
}

TEST_CASE("the App installs native haptics unless the app replaced them") {
  struct Recording : HapticsBackend {
    std::vector<HapticFeedback> performed;
    void perform(HapticFeedback f) override { performed.push_back(f); }
  };
  {
    OffscreenDriver offscreen;
    App app(WB_TEST_APP_OPTIONS(.headless = true));
#if WB_SDL3_HAS_NATIVE
    REQUIRE(app.context().haptics() != nullptr);
    // The offscreen window has no native handle: nothing is attached and the request is dropped.
    app.context().haptic(HapticFeedback::Medium);
    app.iterate(false);
#else
    CHECK(app.context().haptics() == nullptr);
#endif
  }
  {
    OffscreenDriver offscreen;
    Recording mine;
    App app(WB_TEST_APP_OPTIONS(.headless = true));
    app.context().setHaptics(&mine);
    app.iterate(false);
    CHECK(app.context().haptics() == &mine);
    app.context().haptic(HapticFeedback::Light);
    CHECK(mine.performed == std::vector<HapticFeedback>{HapticFeedback::Light});
    // ~App leaves it installed: it is not the App's.
  }
}

TEST_CASE("the App installs and clears the bridge") {
  struct Mine : AccessibilityBridge {
    int calls = 0;
    void accessibilityEvents(AccessTree&, std::span<const AccessEvent>) override { ++calls; }
  };
  {
    OffscreenDriver offscreen;
    App app(WB_TEST_APP_OPTIONS(.headless = true));
    app.iterate(false);
#if WB_SDL3_HAS_NATIVE
    // The native Platform's bridge (wb::native::Platform::accessibility()), reached through the
    // App's test access: non-null on Android, iOS, Windows, macOS and Linux, null elsewhere.
    native::Platform* platform = detail::AppAccess::nativePlatform(app);
    REQUIRE(platform != nullptr);
    CHECK(app.context().accessibilityBridge() == platform->accessibility());
#if defined(SDL_PLATFORM_ANDROID) || defined(SDL_PLATFORM_IOS) || defined(SDL_PLATFORM_WINDOWS) || \
    defined(SDL_PLATFORM_MACOS) || defined(SDL_PLATFORM_LINUX)
    CHECK(app.context().accessibilityBridge() != nullptr);
#endif
#if defined(SDL_PLATFORM_WINDOWS) || defined(SDL_PLATFORM_MACOS) || \
    (defined(SDL_PLATFORM_LINUX) && !defined(SDL_PLATFORM_ANDROID))
    // UI Automation's, NSAccessibility's and AT-SPI's bridges build no tree until a reader is
    // active (the system's screen reader flag, or a client asking a window: none here, headless,
    // and ctest keeps Linux tests off any D-Bus).
    if (!app.context().screenReaderActive()) CHECK(app.context().accessibilityTree() == nullptr);
#endif
#else
    CHECK(detail::AppAccess::nativePlatform(app) == nullptr);
#endif
#if !defined(SDL_PLATFORM_ANDROID) && !defined(SDL_PLATFORM_IOS) && \
    !(WB_SDL3_HAS_NATIVE && (defined(SDL_PLATFORM_WINDOWS) || defined(SDL_PLATFORM_MACOS) || \
                             defined(SDL_PLATFORM_LINUX)))
    // No bridge on this platform: no tree and no work.
    CHECK(app.context().accessibilityBridge() == nullptr);
    CHECK(app.context().accessibilityTree() == nullptr);
#endif
    // ~App clears its own bridge before the native Platform goes.
  }
  {
    OffscreenDriver offscreen;
    Mine mine;
    App app(WB_TEST_APP_OPTIONS(.headless = true));
    app.context().setAccessibilityBridge(&mine);
    app.context().setScreenReaderActive(true);
    app.iterate(false);
    app.window().root().invalidatePaint();
    app.iterate(false);
    // The app's bridge is kept: the native poll does not replace it.
    CHECK(app.context().accessibilityBridge() == &mine);
    CHECK(mine.calls >= 1);
    app.context().setAccessibilityBridge(nullptr);
  }
}

TEST_CASE("the App test access forces the screen reader through the native Platform") {
#if WB_SDL3_HAS_NATIVE
  OffscreenDriver offscreen;
  App app(WB_TEST_APP_OPTIONS(.headless = true));
  app.iterate(false);
  native::Platform* platform = detail::AppAccess::nativePlatform(app);
  REQUIRE(platform != nullptr);
  CHECK_FALSE(app.context().screenReaderActive());
  // The smoke app's --wb-smoke-a11y path: the force is applied at the App's next native poll.
  native::detail::forceScreenReaderForTesting(*platform, true);
  app.iterate(false);
  CHECK(app.context().screenReaderActive());
  native::detail::forceScreenReaderForTesting(*platform, false);
  app.iterate(false);
  CHECK_FALSE(app.context().screenReaderActive());
#else
  OffscreenDriver offscreen;
  App app(WB_TEST_APP_OPTIONS(.headless = true));
  CHECK(detail::AppAccess::nativePlatform(app) == nullptr);
#endif
}

#if WB_SDL3_HAS_NATIVE
TEST_CASE("after a rest: a timer that a handler of a native change starts has its whole time") {
  OffscreenDriver offscreen;
  App app(WB_TEST_APP_OPTIONS(.headless = true));
  for (int i = 0; i < 5; ++i) app.iterate(false);
  native::Platform* platform = detail::AppAccess::nativePlatform(app);
  REQUIRE(platform != nullptr);
  int changed = 0, fired = 0;
  const ScopedConnection c = app.context().systemSettingsChanged.connect([&] {
    ++changed;
    app.context().addTimer(0.2, [&] { ++fired; });
  });
  SDL_Delay(300);
  native::detail::PlatformAccess::shared(*platform).postReducedMotion(!app.context().systemReducedMotion());
  app.iterate(false);
  REQUIRE(changed == 1);
  CHECK(fired == 0);
  SDL_Delay(210);
  app.iterate(false);
  CHECK(fired == 1);
}
#endif

TEST_CASE("a display density the native Platform reports becomes the main window's scale") {
#if WB_SDL3_HAS_NATIVE
  // Android reports the density on every configuration change (SDL 3.4.18 reads it only at
  // startup); here it is posted as WidgetBoxNative would.
  OffscreenDriver offscreen;
  App app(WB_TEST_APP_OPTIONS(.headless = true));
  app.iterate(false);
  native::Platform* platform = detail::AppAccess::nativePlatform(app);
  REQUIRE(platform != nullptr);
  const float before = app.window().dpiScale();
  const float pw = app.window().size().w * before, ph = app.window().size().h * before;  // pixels
  const float density = before * 2.0f;
  native::detail::PlatformAccess::shared(*platform).postDisplayDensity(density);
  const std::uint64_t frames = app.frameCount();
  app.iterate(false);
  CHECK(app.window().dpiScale() == doctest::Approx(density));
  CHECK(app.window().size().w == doctest::Approx(pw / density));
  CHECK(app.window().size().h == doctest::Approx(ph / density));
  CHECK(app.frameCount() == frames + 1);  // laid out and drawn at the new scale
  // The same density again (a configuration change that kept it): nothing changes, no frame.
  native::detail::PlatformAccess::shared(*platform).postDisplayDensity(density);
  app.iterate(false);
  CHECK(app.window().dpiScale() == doctest::Approx(density));
  CHECK(app.frameCount() == frames + 1);
#else
  OffscreenDriver offscreen;
  App app(WB_TEST_APP_OPTIONS(.headless = true));
  CHECK(detail::AppAccess::nativePlatform(app) == nullptr);
#endif
}

#if WB_SDL3_HAS_NATIVE
TEST_CASE("NativeLink: a density reported before the first poll applies at that poll") {
  // An embedded host's start (and wb::App's): Java's start reports the density as the window is
  // attached, before the host's first poll; the first frame has it.
  OffscreenDriver offscreen;
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform sdl;
  Window& w = ctx.createWindow({.title = "N", .size{320, 200}});
  SDL_Window* s = sdl.openWindow(w);
  REQUIRE(s != nullptr);
  ctx.setPlatform(&sdl);
  sdl.syncWindows(ctx);
  {
    native::Platform np(ctx);
    sdl3::NativeLink link(ctx, sdl, np);
    link.attach(w);  // the offscreen driver has no OS handles: nothing is attached
    const float before = w.dpiScale();
    const float density = before * 2.0f;
    native::detail::PlatformAccess::shared(np).postDisplayDensity(density);
    const sdl3::NativeLink::Polled r = link.poll();  // the first
    CHECK(r.any);
    CHECK_FALSE(r.reattached);  // off Android there is no activity to follow
    CHECK(w.dpiScale() == doctest::Approx(density));
    CHECK(w.size().w == doctest::Approx(320.0f * before / density));
    // No new report: the scale stays, and nothing was applied.
    CHECK_FALSE(link.poll().reattached);
    CHECK_FALSE(link.poll().any);
    CHECK(w.dpiScale() == doctest::Approx(density));
    link.detach(w.id());
  }
  ctx.setPlatform(nullptr);
}

TEST_CASE("NativeLink: the display-scale override is the host's until a density changes") {
  // Off Android no density is ever reported: the link never touches a host's own override. On
  // Android a report replaces it, and a repeat of the same density (which the native module drops)
  // leaves a host's later value alone.
  OffscreenDriver offscreen;
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform sdl;
  Window& w = ctx.createWindow({.title = "N", .size{320, 200}});
  REQUIRE(sdl.openWindow(w) != nullptr);
  ctx.setPlatform(&sdl);
  sdl.syncWindows(ctx);
  {
    native::Platform np(ctx);
    sdl3::NativeLink link(ctx, sdl, np);
    link.attach(w);
    const float sdlScale = w.dpiScale();
    REQUIRE(sdl.setDisplayScaleOverride(ctx, sdlScale * 1.5f));
    for (int i = 0; i < 3; ++i) link.poll();
    CHECK(w.dpiScale() == doctest::Approx(sdlScale * 1.5f));  // no density: untouched
    native::detail::PlatformAccess::shared(np).postDisplayDensity(sdlScale * 2.0f);
    link.poll();
    CHECK(w.dpiScale() == doctest::Approx(sdlScale * 2.0f));  // the report replaces it
    REQUIRE(sdl.setDisplayScaleOverride(ctx, sdlScale * 3.0f));
    native::detail::PlatformAccess::shared(np).postDisplayDensity(sdlScale * 2.0f);  // a repeat
    link.poll();
    link.poll();
    CHECK(w.dpiScale() == doctest::Approx(sdlScale * 3.0f));  // the host's value lasts
    native::detail::PlatformAccess::shared(np).postDisplayDensity(sdlScale * 2.5f);
    link.poll();
    CHECK(w.dpiScale() == doctest::Approx(sdlScale * 2.5f));  // until the density changes
  }
  ctx.setPlatform(nullptr);
}

TEST_CASE("NativeLink: a host that polls the native::Platform itself first still gets the density") {
  // Pins the density half of the rule (the density was compared at every poll before I-B too);
  // the activity half is the next test.
  OffscreenDriver offscreen;
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform sdl;
  Window& w = ctx.createWindow({.title = "N", .size{320, 200}});
  REQUIRE(sdl.openWindow(w) != nullptr);
  ctx.setPlatform(&sdl);
  sdl.syncWindows(ctx);
  {
    native::Platform np(ctx);
    sdl3::NativeLink link(ctx, sdl, np);
    link.attach(w);
    const float density = w.dpiScale() * 2.0f;
    native::detail::PlatformAccess::shared(np).postDisplayDensity(density);
    CHECK(np.poll());  // the host's own poll applied the report
    const sdl3::NativeLink::Polled r = link.poll();
    CHECK_FALSE(r.any);  // nothing left for the link's
    CHECK_FALSE(r.reattached);
    CHECK(w.dpiScale() == doctest::Approx(density));  // still applied
  }
  ctx.setPlatform(nullptr);
}

namespace {
// Replaces SDL's current activity for the link (native_link_detail.hpp) while it lives.
struct FakeActivity {
  const void* current;
  explicit FakeActivity(const void* first) : current(first) {
    sdl3::detail::setActivitySourceForTesting([this] { return current; });
  }
  ~FakeActivity() { sdl3::detail::setActivitySourceForTesting({}); }
  FakeActivity(const FakeActivity&) = delete;
  FakeActivity& operator=(const FakeActivity&) = delete;
};
}  // namespace

TEST_CASE("NativeLink: a re-creation is reported although the host's own native poll took its post") {
  // I-B: the host polls the native::Platform before the link, so its poll takes the re-creation's
  // post (activityChanged) and the link's sees nothing applied (any false). The link compares the
  // activity at every poll and still reports reattached, in the same iteration.
  OffscreenDriver offscreen;
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform sdl;
  Window& w = ctx.createWindow({.title = "N", .size{320, 200}});
  REQUIRE(sdl.openWindow(w) != nullptr);
  ctx.setPlatform(&sdl);
  {
    const int first = 0, second = 0;
    FakeActivity activity(&first);
    native::Platform np(ctx);
    sdl3::NativeLink link(ctx, sdl, np);
    link.attach(w);
    CHECK_FALSE(link.poll().reattached);
    activity.current = &second;  // SDL's activity is a new object
    native::detail::PlatformAccess::shared(np).postActivityChanged();
    np.poll();  // the host's own poll takes the post
    const sdl3::NativeLink::Polled r = link.poll();
    CHECK_FALSE(r.any);
    CHECK(r.reattached);
    CHECK_FALSE(link.poll().reattached);  // once
  }
  ctx.setPlatform(nullptr);
}

TEST_CASE("wb::App draws no frame in the iterate whose poll re-attached, even with nothing applied") {
  // I-1: Polled::reattached without Polled::any (the activity changed before anything was posted)
  // still skips the frame, once.
  const int first = 0, second = 0;
  FakeActivity activity(&first);
  OffscreenDriver offscreen;
  App app(WB_TEST_APP_OPTIONS(.headless = true));
  app.iterate(false);
  const std::uint64_t frames = app.frameCount();
  activity.current = &second;
  app.window().root().invalidatePaint();
  app.iterate(false);
  CHECK(app.frameCount() == frames);  // the re-attach: no frame
  app.iterate(false);
  CHECK(app.frameCount() == frames + 1);  // the next iterate draws
  app.window().root().invalidatePaint();
  app.iterate(false);
  CHECK(app.frameCount() == frames + 2);  // and no frame is skipped later
}

TEST_CASE("wb::App applies background and foreground itself when SDL gave none for a re-creation") {
  // The race of a kept re-creation whose new surface's resume came before the host's event pump:
  // SDL's queue cancelled the pause the re-creation queued, so SDL sends no lifecycle event for
  // it. The poll after the re-attach finds no background (NativeLink: lifecycleMissed) and the App
  // applies the four events, in order, then draws: the lifecycle handler sees a re-creation as a
  // background and a foreground either way, and the next iterate does not wait for input first.
  const int first = 0, second = 0;
  FakeActivity activity(&first);
  OffscreenDriver offscreen;
  App app(WB_TEST_APP_OPTIONS(.headless = true));
  std::vector<Lifecycle> seen;
  app.setLifecycleHandler([&seen](Lifecycle l) { seen.push_back(l); });
  app.iterate(false);
  const std::uint64_t frames = app.frameCount();
  activity.current = &second;
  app.iterate(true);  // the re-attach: no frame
  CHECK(app.frameCount() == frames);
  CHECK(seen.empty());
  CHECK(app.context().needsRedraw());  // so the next iterate(true) polls rather than waits
  app.iterate(true);  // no pause came: the App applies the pair, then draws
  CHECK(seen == std::vector<Lifecycle>{Lifecycle::WillEnterBackground, Lifecycle::DidEnterBackground,
                                       Lifecycle::WillEnterForeground, Lifecycle::DidEnterForeground});
  CHECK_FALSE(app.context().suspended());
  CHECK(app.frameCount() == frames + 1);
  app.iterate(false);
  CHECK(seen.size() == 4);  // once
}

TEST_CASE("wb::App adds nothing when SDL gives a re-creation its background and foreground") {
  // The usual order: the host's next pump takes the re-creation's pause (the background events)
  // and then SDL's resume (the foreground events); the App applies no second pair.
  const int first = 0, second = 0;
  FakeActivity activity(&first);
  OffscreenDriver offscreen;
  App app(WB_TEST_APP_OPTIONS(.headless = true));
  std::vector<Lifecycle> seen;
  app.setLifecycleHandler([&seen](Lifecycle l) { seen.push_back(l); });
  app.iterate(false);
  activity.current = &second;
  app.iterate(false);  // the re-attach
  for (const SDL_EventType type : {SDL_EVENT_WILL_ENTER_BACKGROUND, SDL_EVENT_DID_ENTER_BACKGROUND,
                                   SDL_EVENT_WILL_ENTER_FOREGROUND, SDL_EVENT_DID_ENTER_FOREGROUND}) {
    SDL_Event e{};
    e.type = type;
    SDL_PushEvent(&e);  // the watches see it, as SDL's own pump would raise it
  }
  app.iterate(false);
  app.iterate(false);
  CHECK(seen == std::vector<Lifecycle>{Lifecycle::WillEnterBackground, Lifecycle::DidEnterBackground,
                                       Lifecycle::WillEnterForeground, Lifecycle::DidEnterForeground});
}

TEST_CASE("NativeLink: lifecycleMissed only when no background came between a re-attach and the next poll") {
  OffscreenDriver offscreen;
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform sdl;
  Window& w = ctx.createWindow({.title = "N", .size{320, 200}});
  REQUIRE(sdl.openWindow(w) != nullptr);
  ctx.setPlatform(&sdl);
  {
    const int a = 0, b = 0, c = 0;
    FakeActivity activity(&a);
    native::Platform np(ctx);
    sdl3::NativeLink link(ctx, sdl, np);
    link.attach(w);
    CHECK_FALSE(link.poll().lifecycleMissed);
    activity.current = &b;
    CHECK(link.poll().reattached);
    const sdl3::NativeLink::Polled missed = link.poll();  // no background since
    CHECK(missed.lifecycleMissed);
    CHECK_FALSE(missed.reattached);
    CHECK_FALSE(link.poll().lifecycleMissed);  // once
    activity.current = &c;
    CHECK(link.poll().reattached);
    SDL_Event e{};
    e.type = SDL_EVENT_DID_ENTER_BACKGROUND;
    SDL_PushEvent(&e);  // the re-creation's pause, taken
    CHECK_FALSE(link.poll().lifecycleMissed);
    CHECK_FALSE(link.poll().lifecycleMissed);
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
  }
  ctx.setPlatform(nullptr);
}

TEST_CASE("NativeLink: two re-creations close together never report lifecycleMissed with reattached") {
  // The second re-creation re-attaches in the poll that would report the first one's missed pair:
  // that pair is dropped (its surface is gone, the next one's does not exist yet), and the second
  // re-creation's own deciding poll reports it if its pause does not come either.
  OffscreenDriver offscreen;
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform sdl;
  Window& w = ctx.createWindow({.title = "N", .size{320, 200}});
  REQUIRE(sdl.openWindow(w) != nullptr);
  ctx.setPlatform(&sdl);
  {
    const int a = 0, b = 0, c = 0;
    FakeActivity activity(&a);
    native::Platform np(ctx);
    sdl3::NativeLink link(ctx, sdl, np);
    link.attach(w);
    link.poll();
    activity.current = &b;
    CHECK(link.poll().reattached);  // re-creation 1
    activity.current = &c;          // re-creation 2, before the deciding poll; no pause came
    const sdl3::NativeLink::Polled both = link.poll();
    CHECK(both.reattached);
    CHECK_FALSE(both.lifecycleMissed);
    const sdl3::NativeLink::Polled after = link.poll();  // re-creation 2's deciding poll
    CHECK(after.lifecycleMissed);
    CHECK_FALSE(after.reattached);
    CHECK_FALSE(link.poll().lifecycleMissed);
  }
  ctx.setPlatform(nullptr);
}

TEST_CASE("wb::App: two re-creations close together give one pair, after the second") {
  const int first = 0, second = 0, third = 0;
  FakeActivity activity(&first);
  OffscreenDriver offscreen;
  App app(WB_TEST_APP_OPTIONS(.headless = true));
  std::vector<Lifecycle> seen;
  app.setLifecycleHandler([&seen](Lifecycle l) { seen.push_back(l); });
  app.iterate(false);
  const std::uint64_t frames = app.frameCount();
  activity.current = &second;
  app.iterate(false);  // re-creation 1: no frame
  activity.current = &third;
  app.iterate(false);  // re-creation 2 re-attaches: re-creation 1's pair dropped, no frame
  CHECK(seen.empty());
  CHECK(app.frameCount() == frames);
  app.iterate(false);  // no pause for re-creation 2 either: one pair, then a frame
  CHECK(seen == std::vector<Lifecycle>{Lifecycle::WillEnterBackground, Lifecycle::DidEnterBackground,
                                       Lifecycle::WillEnterForeground, Lifecycle::DidEnterForeground});
  CHECK(app.frameCount() == frames + 1);
}

TEST_CASE("wb::App: a missed pair while suspended (re-created in the background, back before the pump)") {
  // The App was in the background (suspended) when the activity was re-created, and the user came
  // back before its next pump: SDL sends no lifecycle event for the re-creation. The applied pair
  // leaves the App resumed and drawing. On a device the App is usually resumed by the time it
  // parks (the background re-creation's own foreground pair comes first), so this covers the
  // App's robustness to a missed pair from any state rather than an order seen on the device.
  const int first = 0, second = 0;
  FakeActivity activity(&first);
  OffscreenDriver offscreen;
  App app(WB_TEST_APP_OPTIONS(.headless = true));
  std::vector<Lifecycle> seen;
  app.setLifecycleHandler([&seen](Lifecycle l) { seen.push_back(l); });
  app.iterate(false);
  for (const SDL_EventType type : {SDL_EVENT_WILL_ENTER_BACKGROUND, SDL_EVENT_DID_ENTER_BACKGROUND}) {
    SDL_Event e{};
    e.type = type;
    SDL_PushEvent(&e);
  }
  app.iterate(false);
  REQUIRE(app.context().suspended());
  seen.clear();
  const std::uint64_t frames = app.frameCount();
  activity.current = &second;
  app.iterate(false);  // the re-attach
  app.iterate(false);  // the missed pair
  CHECK(seen == std::vector<Lifecycle>{Lifecycle::WillEnterBackground, Lifecycle::DidEnterBackground,
                                       Lifecycle::WillEnterForeground, Lifecycle::DidEnterForeground});
  CHECK_FALSE(app.context().suspended());
  CHECK(app.frameCount() == frames + 1);
}

TEST_CASE("NativeLink: an unmapped window is not attached, and settings events refresh harmlessly") {
  OffscreenDriver offscreen;
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform sdl;
  Window& mapped = ctx.createWindow({.title = "M", .size{320, 200}});
  Window& unmapped = ctx.createWindow({.title = "U", .size{100, 100}});
  REQUIRE(sdl.openWindow(mapped) != nullptr);
  ctx.setPlatform(&sdl);
  {
    native::Platform np(ctx);
    sdl3::NativeLink link(ctx, sdl, np);
    link.attach(unmapped);  // not mapped in the sdl3::Platform: nothing to attach
    link.attach(mapped);
    SDL_Event e{};
    for (const Uint32 type : {static_cast<Uint32>(SDL_EVENT_WINDOW_FOCUS_GAINED),
                              static_cast<Uint32>(SDL_EVENT_DID_ENTER_FOREGROUND),
                              static_cast<Uint32>(SDL_EVENT_SYSTEM_THEME_CHANGED),
                              static_cast<Uint32>(SDL_EVENT_MOUSE_MOTION)}) {
      e.type = type;
      link.processEvent(e);
    }
    CHECK_FALSE(link.poll().reattached);
  }  // ~NativeLink detaches the mapped window, before the native::Platform goes
  ctx.setPlatform(nullptr);
}
#endif

TEST_CASE("iterate renders only on demand") {
  OffscreenDriver offscreen;
  App app(WB_TEST_APP_OPTIONS(.headless = true));
  CHECK(app.iterate(false));
  CHECK(app.frameCount() == 1);
  CHECK(app.iterate(false));
  CHECK(app.iterate(false));
  CHECK(app.frameCount() == kFirstFrames);
  app.window().root().invalidatePaint();
  CHECK(app.iterate(false));
  CHECK(app.frameCount() == kFirstFrames + 1);
  CHECK(app.iterate(false));
  CHECK(app.frameCount() == kFirstFrames + 1);
  // A resize of the SDL window is picked up by syncWindows and redraws.
  SDL_Window* s = app.platform().sdlWindow(app.window().id());
  REQUIRE(s != nullptr);
  REQUIRE(SDL_SetWindowSize(s, 500, 320));
  SDL_SyncWindow(s);
  CHECK(app.iterate(false));
  CHECK(app.window().size().w == doctest::Approx(500));
  CHECK(app.frameCount() == kFirstFrames + 2);
}

TEST_CASE("designSize keeps the user scale fitted to the main window") {
  OffscreenDriver offscreen;
  App app(WB_TEST_APP_OPTIONS(.size{1920, 1080}, .headless = true, .designSize = Size{1280, 720}));
  Context& ctx = app.context();
  CHECK(ctx.userScale() == doctest::Approx(1.5f).epsilon(1e-4));  // from the start
  CHECK(app.iterate(false));
  CHECK(ctx.userScale() == doctest::Approx(1.5f).epsilon(1e-4));
  CHECK(app.window().layoutSize().w == doctest::Approx(1280.f));

  SDL_Window* s = app.platform().sdlWindow(app.window().id());
  REQUIRE(s != nullptr);
  REQUIRE(SDL_SetWindowSize(s, 1280, 720));
  SDL_SyncWindow(s);
  CHECK(app.iterate(false));
  REQUIRE(app.window().size().w == doctest::Approx(1280.f));
  CHECK(ctx.userScale() == doctest::Approx(1.f).epsilon(1e-4));

  // A scale preset still multiplies in.
  ctx.setScalePreset(presets::tv());
  CHECK(ctx.userScale() == doctest::Approx(1.5f).epsilon(1e-4));
  REQUIRE(SDL_SetWindowSize(s, 640, 720));
  SDL_SyncWindow(s);
  CHECK(app.iterate(false));
  CHECK(ctx.userScale() == doctest::Approx(0.5f * 1.5f).epsilon(1e-4));  // Contain: the width
}

TEST_CASE("designFit picks the axis, and without designSize the user scale is left alone") {
  OffscreenDriver offscreen;
  {
    App app(WB_TEST_APP_OPTIONS(.size{1000, 1000}, .headless = true, .designSize = Size{1280, 720},
                       .designFit = ScaleFit::Cover));
    CHECK(app.context().userScale() == doctest::Approx(1000.f / 720.f).epsilon(1e-4));
  }
  {
    App app(WB_TEST_APP_OPTIONS(.size{1000, 1000}, .headless = true));
    app.context().setUserScale(2);
    SDL_Window* s = app.platform().sdlWindow(app.window().id());
    REQUIRE(SDL_SetWindowSize(s, 800, 600));
    SDL_SyncWindow(s);
    CHECK(app.iterate(false));
    CHECK(app.context().userScale() == 2.f);
  }
}

TEST_CASE("a still App renders no frames over 200 iterations") {
  OffscreenDriver offscreen;
  App app(WB_TEST_APP_OPTIONS(.headless = true));
  // A still window: widgets, nothing focused, no animation started.
  auto& page = app.window().root().add<wb::Column>();
  page.add<wb::Label>("still");
  page.add<wb::Button>("button");
  page.add<wb::TextField>("not focused");
  page.add<wb::ProgressBar>().setValue(0.5f);
  // The first frames: the first one, and the one after the window shows.
  for (int i = 0; i < 5; ++i) REQUIRE(app.iterate(false));
  const std::uint64_t settled = app.frameCount();
  CHECK(settled >= 1);
  for (int i = 0; i < 200; ++i) REQUIRE(app.iterate(false));
  CHECK(app.frameCount() == settled);
  // What the loop checks before it blocks: nothing to draw and no wake pending.
  CHECK_FALSE(app.context().needsRedraw());
  CHECK_FALSE(app.context().timeUntilNextTimer().has_value());
}

TEST_CASE("post from another thread wakes a blocking iterate") {
  OffscreenDriver offscreen;
  App app(WB_TEST_APP_OPTIONS(.headless = true));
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
  App app(WB_TEST_APP_OPTIONS(.headless = true));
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
    App app(WB_TEST_APP_OPTIONS(.headless = true));
    app.iterate(false);
    pushCloseRequest(app.platform().sdlWindow(app.window().id()));
    CHECK(app.run() == 0);
  }
  {
    OffscreenDriver offscreen;
    App app(WB_TEST_APP_OPTIONS(.headless = true));
    App* p = &app;
    app.context().post([p] { p->quit(3); });
    CHECK(app.run() == 3);
  }
  {
    // The first quit wins. Within one iterate events are drained before posted jobs run, so
    // the job's quit(3) runs one iterate before the later main-window close, SDL_EVENT_QUIT
    // and quit(5), none of which may overwrite it.
    OffscreenDriver offscreen;
    App app(WB_TEST_APP_OPTIONS(.headless = true));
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
    App app(WB_TEST_APP_OPTIONS(.headless = true));
    SDL_Event e;
    SDL_zero(e);
    e.type = SDL_EVENT_QUIT;
    REQUIRE(SDL_PushEvent(&e));
    CHECK(app.run() == 0);
  }
}

TEST_CASE("closing a detached window destroys it") {
  OffscreenDriver offscreen;
  App app(WB_TEST_APP_OPTIONS(.headless = true));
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

TEST_CASE("closing a detached window with a close handler runs it instead of destroying the window") {
  OffscreenDriver offscreen;
  App app(WB_TEST_APP_OPTIONS(.headless = true));
  app.iterate(false);
  Window& tool = app.context().createWindow({.title = "Tool", .size{200, 100}, .detached = true});
  const WindowId id = tool.id();
  int calls = 0;
  bool dispatching = false;
  tool.setCloseHandler([&] {
    ++calls;
    dispatching = app.context().dispatching();
  });
  SDL_Window* s = app.platform().sdlWindow(id);
  REQUIRE(s != nullptr);
  pushCloseRequest(s);
  CHECK(app.iterate(false));
  CHECK(calls == 1);
  CHECK(dispatching);
  CHECK(hasWindow(app.context(), id));  // the handler decides: it kept the window
  CHECK(app.platform().sdlWindow(id) == s);
  // A handler that destroys its own window.
  tool.setCloseHandler([&] { app.context().destroyWindow(tool); });
  pushCloseRequest(s);
  CHECK(app.iterate(false));
  CHECK_FALSE(hasWindow(app.context(), id));
  CHECK(app.platform().sdlWindow(id) == nullptr);
  CHECK(hasWindow(app.context(), app.window().id()));
}

TEST_CASE("without a handler it is destroyed as before") {
  OffscreenDriver offscreen;
  App app(WB_TEST_APP_OPTIONS(.headless = true));
  app.iterate(false);
  Window& tool = app.context().createWindow({.title = "Tool", .size{200, 100}, .detached = true});
  const WindowId id = tool.id();
  tool.setCloseHandler([] {});
  tool.setCloseHandler(nullptr);  // cleared: the App's default applies again
  SDL_Window* s = app.platform().sdlWindow(id);
  REQUIRE(s != nullptr);
  pushCloseRequest(s);
  CHECK(app.iterate(false));
  CHECK_FALSE(hasWindow(app.context(), id));
  CHECK(app.platform().sdlWindow(id) == nullptr);
  // The main window without a handler quits.
  pushCloseRequest(app.platform().sdlWindow(app.window().id()));
  CHECK_FALSE(app.iterate(false));
}

TEST_CASE("closing the main window with a close handler runs it and quits only if it does") {
  OffscreenDriver offscreen;
  App app(WB_TEST_APP_OPTIONS(.headless = true));
  app.iterate(false);
  SDL_Window* s = app.platform().sdlWindow(app.window().id());
  REQUIRE(s != nullptr);
  int calls = 0;
  bool dispatching = false;
  app.window().setCloseHandler([&] {
    ++calls;
    dispatching = app.context().dispatching();
  });
  pushCloseRequest(s);
  CHECK(app.iterate(false));  // the handler kept the app running
  CHECK(calls == 1);
  CHECK(dispatching);
  CHECK(hasWindow(app.context(), app.window().id()));

  SUBCASE("SDL_EVENT_QUIT goes through the handler too") {
    SDL_Event e;
    SDL_zero(e);
    e.type = SDL_EVENT_QUIT;
    REQUIRE(SDL_PushEvent(&e));
    CHECK(app.iterate(false));
    CHECK(calls == 2);
  }
  SUBCASE("a close request and SDL_EVENT_QUIT in one drain run it once") {
    // SDL sends both when the last window's close button is pressed.
    pushCloseRequest(s);
    SDL_Event e;
    SDL_zero(e);
    e.type = SDL_EVENT_QUIT;
    REQUIRE(SDL_PushEvent(&e));
    CHECK(app.iterate(false));
    CHECK(calls == 2);
    pushCloseRequest(s);  // a later close runs it again
    CHECK(app.iterate(false));
    CHECK(calls == 3);
  }
  SUBCASE("a handler that quits ends run with its code") {
    app.window().setCloseHandler([&] {
      ++calls;
      app.quit(4);
    });
    pushCloseRequest(s);
    CHECK(app.run() == 4);
    CHECK(calls == 2);
  }
  SUBCASE("a cleared handler quits as before") {
    app.window().setCloseHandler(nullptr);
    pushCloseRequest(s);
    CHECK_FALSE(app.iterate(false));
    CHECK(calls == 1);
  }
  SUBCASE("after a quit the handler is not run") {
    app.quit(2);
    pushCloseRequest(s);
    CHECK_FALSE(app.iterate(false));
    CHECK(calls == 1);
    CHECK(app.run() == 2);
  }
}

TEST_CASE("destroying an App with detached windows tears down cleanly") {
  // Run under ASan: ~App clears the platform callbacks before the renderer goes away, and
  // ~Platform then destroys the detached SDL windows.
  int destroyed = 0;
  {
    OffscreenDriver offscreen;
    App app(WB_TEST_APP_OPTIONS(.headless = true));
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
  App app(WB_TEST_APP_OPTIONS(.headless = true));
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
  App app(WB_TEST_APP_OPTIONS(.headless = true));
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
  App app(WB_TEST_APP_OPTIONS(.headless = true));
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
    App app(WB_TEST_APP_OPTIONS(.headless = true));
    // Returns without a quit: three non-blocking iterations, only the first of which renders (with a
    // renderer the second too).
    CHECK(app.run() == 0);
    CHECK(app.frameCount() == kFirstFrames);
  }
  SDL_unsetenv_unsafe("WIDGETBOX_APP_SMOKE_ITERATIONS");
}

TEST_CASE("the accessibility walk names each nameless interactive node by its path") {
  struct Sink : AccessibilityBridge {
    void accessibilityEvents(AccessTree&, std::span<const AccessEvent>) override {}
  };
  Context ctx;
  Window& w = ctx.createWindow({.title = "Walk", .size{400, 300}});
  auto& panel = w.root().add<Column>();
  panel.setAccessibleName("Tools");
  panel.setAccessibleRole(AccessRole::Group);
  panel.add<Button>("OK");
  panel.add<Slider>(0.f, 1.f, 0.5f);         // focusable, no name
  panel.add<Label>("Just text");             // not interactive
  auto& named = panel.add<Slider>(0.f, 1.f, 0.5f);
  named.setAccessibleName("Volume");
  struct Focusable : Widget {
    bool focusable() const override { return true; }
  };
  auto& generic = w.root().add<Focusable>();  // a named, focusable Generic node
  generic.setAccessibleName("Thing");
  Sink sink;
  ctx.setAccessibilityBridge(&sink);
  ctx.setScreenReaderActive(true);
  ctx.update(0);
  REQUIRE(ctx.accessibilityTree() != nullptr);
  std::size_t nodes = 0;
  const std::vector<std::string> failures = detail::accessibilityCheck(*ctx.accessibilityTree(), &nodes);
  CHECK(nodes >= 6);
  REQUIRE(failures.size() == 2);
  CHECK(failures[0] == "Slider at Window \"Walk\" > Group \"Tools\" > Slider[1] has no name");
  CHECK(failures[1] == "Generic at Window \"Walk\" > Generic \"Thing\" has no role");
  named.setAccessibleName("");
  ctx.update(0);
  CHECK(detail::accessibilityCheck(*ctx.accessibilityTree()).size() == 3);
  ctx.setAccessibilityBridge(nullptr);
}

TEST_CASE("WIDGETBOX_APP_A11Y_CHECK fails run with exit code 3 on a nameless node") {
  REQUIRE(SDL_setenv_unsafe("WIDGETBOX_APP_SMOKE_ITERATIONS", "2", 1) == 0);
  REQUIRE(SDL_setenv_unsafe("WIDGETBOX_APP_A11Y_CHECK", "1", 1) == 0);
  {
    OffscreenDriver offscreen;
    App app(WB_TEST_APP_OPTIONS(.headless = true));
    // The checking bridge holds the slot, with the reader active, from the constructor on.
    CHECK(app.context().accessibilityBridge() != nullptr);
    CHECK(app.context().screenReaderActive());
#if WB_SDL3_HAS_NATIVE
    CHECK(app.context().accessibilityBridge() != detail::AppAccess::nativePlatform(app)->accessibility());
#endif
    app.window().root().add<Button>("Named");
    CHECK(app.run() == 0);
  }
  {
    OffscreenDriver offscreen;
    App app(WB_TEST_APP_OPTIONS(.headless = true));
    app.window().root().add<Slider>(0.f, 1.f, 0.5f);
    CHECK(app.run() == 3);
  }
#if WB_SDL3_HAS_NATIVE
  {
    // A platform's report of no reader (macOS's refresh posts VoiceOver off; AT-SPI's status
    // turning off) never clears the check's reader: the App forces it through the Platform.
    OffscreenDriver offscreen;
    App app(WB_TEST_APP_OPTIONS(.headless = true));
    native::Platform* platform = detail::AppAccess::nativePlatform(app);
    REQUIRE(platform != nullptr);
    native::detail::PlatformAccess::shared(*platform).postScreenReader(false);
    platform->refresh();
    app.iterate(false);
    CHECK(app.context().screenReaderActive());
    app.window().root().add<Button>("Named");
    CHECK(app.run() == 0);
  }
#endif
  {
    // An app driving iterate() itself: the walk runs when iterate() returns false.
    SDL_unsetenv_unsafe("WIDGETBOX_APP_SMOKE_ITERATIONS");
    OffscreenDriver offscreen;
    App app(WB_TEST_APP_OPTIONS(.headless = true));
    app.window().root().add<Slider>(0.f, 1.f, 0.5f);
    app.iterate(false);
    app.quit(0);
    CHECK_FALSE(app.iterate(false));
  }
  SDL_unsetenv_unsafe("WIDGETBOX_APP_A11Y_CHECK");
  SDL_unsetenv_unsafe("WIDGETBOX_APP_SMOKE_ITERATIONS");
}

TEST_CASE("WIDGETBOX_APP_HEADLESS forces headless") {
  REQUIRE(SDL_setenv_unsafe("WIDGETBOX_APP_HEADLESS", "1", 1) == 0);
  {
    OffscreenDriver offscreen;
    App app(WB_TEST_APP_OPTIONS(.headless = false));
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
    App app(WB_TEST_APP_OPTIONS(.headless = true));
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
  App app(WB_TEST_APP_OPTIONS(.headless = true));
  app.iterate(false);
  const auto f0 = app.frameCount();
  SDL_Event e = live(mainSdlId(app));
  REQUIRE(SDL_PushEvent(&e));
  CHECK(app.frameCount() == f0 + 1);  // before any iterate
}

TEST_CASE("an ordinary expose or one pushed from another thread is left to the loop") {
  OffscreenDriver offscreen;
  App app(WB_TEST_APP_OPTIONS(.headless = true));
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
  App app(WB_TEST_APP_OPTIONS(.headless = true));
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
  App app(WB_TEST_APP_OPTIONS(.headless = true));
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
  App app(WB_TEST_APP_OPTIONS(.headless = true));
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
  App app(WB_TEST_APP_OPTIONS(.headless = true));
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
    App app(WB_TEST_APP_OPTIONS(.headless = true));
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
  App app(WB_TEST_APP_OPTIONS(.size{400, 800}, .headless = true));
  auto& probe = app.window().root().add<RootWidthProbe>();
  app.iterate(false);
  REQUIRE(probe.paints == 1);
  REQUIRE(probe.rootWidth == doctest::Approx(400));
  Context& ctx = app.context();
  sdl3::test::sendAppEvent(SDL_EVENT_DID_ENTER_BACKGROUND);
  REQUIRE(ctx.suspended());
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
  sdl3::test::sendAppEvent(SDL_EVENT_WILL_ENTER_FOREGROUND);
  REQUIRE(!ctx.suspended());
  app.iterate(false);
  CHECK(probe.paints == 2);
  CHECK(probe.rootWidth == doctest::Approx(800));
}

TEST_CASE("an unhandled Back reaches the App's Back handler, a handled one does not") {
  OffscreenDriver offscreen;
  App app(WB_TEST_APP_OPTIONS(.headless = true));
  int count = 0;
  bool result = true;
  Window* from = nullptr;
  CHECK(&app.setBackHandler([&](Window& w) {
    ++count;
    from = &w;
    return result;
  }) == &app);
  app.iterate(false);
  SDL_Window* s = app.platform().sdlWindow(app.window().id());
  pushBack(s);
  app.iterate(false);
  CHECK(count == 1);
  CHECK(from == &app.window());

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
  app.setBackHandler(nullptr);
  pushBack(s);
  CHECK(app.iterate(false));
  CHECK(count == 2);
}

TEST_CASE("Back from a detached OS window reaches the App's Back handler with that window") {
  OffscreenDriver offscreen;
  App app(WB_TEST_APP_OPTIONS(.headless = true));
  REQUIRE(app.supportsMultipleWindows());
  int count = 0;
  Window* from = nullptr;
  app.setBackHandler([&](Window& w) {
    ++count;
    from = &w;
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
  CHECK(from == tool);

  // Created outside iterate, then Back before any frame.
  Window& tool2 = app.context().createWindow({.title = "Tool 2", .size{200, 100}, .detached = true});
  pushBack(app.platform().sdlWindow(tool2.id()));
  app.iterate(false);
  CHECK(count == 2);
  CHECK(from == &tool2);
}

namespace {

// An App whose lifecycle handler records every event, with the show and focus events of its first
// frames drained, so only what a test sends is queued.
struct LifecycleApp {
  OffscreenDriver offscreen;
  App app{WB_TEST_APP_OPTIONS(.headless = true)};
  std::vector<Lifecycle> seen;
  LifecycleApp() {
    CHECK(&app.setLifecycleHandler([this](Lifecycle l) { seen.push_back(l); }) == &app);
    app.iterate(false);
    app.iterate(false);
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);  // nothing is pending: no wake flag is left set
  }
  bool wakeQueued() {
    const Uint32 t = app.platform().wakeEventType();
    return SDL_PeepEvents(nullptr, 0, SDL_PEEKEVENT, t, t) == 1;
  }
};

}  // namespace

TEST_CASE("DID_ENTER_BACKGROUND on the UI thread suspends before the watch returns") {
  LifecycleApp a;
  sdl3::test::sendAppEvent(SDL_EVENT_DID_ENTER_BACKGROUND);
  CHECK(a.app.context().suspended());
  CHECK(a.seen == std::vector<Lifecycle>{Lifecycle::DidEnterBackground});
  CHECK_FALSE(a.wakeQueued());
  const auto f = a.app.frameCount();
  a.app.context().requestRedraw();
  CHECK(a.app.iterate(false));
  CHECK(a.app.frameCount() == f);  // frames count only while not suspended
  CHECK(a.seen.size() == 1);
}

TEST_CASE("WILL_ENTER_FOREGROUND resumes synchronously and wakes a blocking iterate") {
  LifecycleApp a;
  sdl3::test::sendAppEvent(SDL_EVENT_DID_ENTER_BACKGROUND);
  REQUIRE(a.app.context().suspended());
  a.app.iterate(false);
  const auto f = a.app.frameCount();
  sdl3::test::sendAppEvent(SDL_EVENT_WILL_ENTER_FOREGROUND);
  CHECK(!a.app.context().suspended());
  CHECK(a.seen.size() == 2);
  CHECK(a.seen.back() == Lifecycle::WillEnterForeground);
  CHECK(a.wakeQueued());
  Watchdog watchdog("the foreground wake test", 30);
  const auto t0 = Clock::now();
  CHECK(a.app.iterate(true));
  CHECK(msSince(t0) < 500);
  CHECK(a.app.frameCount() == f + 1);
}

TEST_CASE("WILL_ENTER_FOREGROUND wakes a blocking iterate whose window is hidden") {
  // With no visible window a pending redraw does not shorten the wait (waitTimeoutMs), so only
  // the wake event ends it. A 3 s timer bounds the wait if the wake were missing.
  LifecycleApp a;
  SDL_Window* s = a.app.platform().sdlWindow(a.app.window().id());
  REQUIRE(SDL_HideWindow(s));
  SDL_SyncWindow(s);
  a.app.iterate(false);
  SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
  sdl3::test::sendAppEvent(SDL_EVENT_DID_ENTER_BACKGROUND);
  REQUIRE(a.app.context().suspended());
  a.app.iterate(false);
  REQUIRE_FALSE(a.wakeQueued());
  sdl3::test::sendAppEvent(SDL_EVENT_WILL_ENTER_FOREGROUND);
  REQUIRE(!a.app.context().suspended());
  REQUIRE(a.app.context().needsRedraw());
  REQUIRE(waitTimeoutMs(true, false, std::nullopt) == -1);  // the wait the wake must end
  CHECK(a.wakeQueued());
  bool timerFired = false;
  a.app.context().addTimer(3.0, [&] { timerFired = true; });
  Watchdog watchdog("the hidden-window foreground wake test", 30);
  const auto t0 = Clock::now();
  CHECK(a.app.iterate(true));
  CHECK(msSince(t0) < 1000);
  CHECK_FALSE(timerFired);
}

TEST_CASE("a lifecycle event sent from another thread is applied once by the next iterate") {
  LifecycleApp a;
  Watchdog watchdog("the off-thread lifecycle test", 30);
  std::thread bg([] { sdl3::test::sendAppEvent(SDL_EVENT_DID_ENTER_BACKGROUND); });
  bg.join();
  CHECK(!a.app.context().suspended());
  CHECK(a.seen.empty());
  CHECK(a.wakeQueued());
  auto t0 = Clock::now();
  CHECK(a.app.iterate(true));  // returns at once: the watch pushed the wake event
  CHECK(msSince(t0) < 500);
  CHECK(a.app.context().suspended());
  CHECK(a.seen == std::vector<Lifecycle>{Lifecycle::DidEnterBackground});

  std::thread fg([] { sdl3::test::sendAppEvent(SDL_EVENT_WILL_ENTER_FOREGROUND); });
  fg.join();
  CHECK(a.app.context().suspended());
  t0 = Clock::now();
  CHECK(a.app.iterate(true));
  CHECK(msSince(t0) < 500);
  CHECK(!a.app.context().suspended());
  CHECK(a.seen == std::vector<Lifecycle>{Lifecycle::DidEnterBackground, Lifecycle::WillEnterForeground});
}

TEST_CASE("an off-thread background then a UI-thread foreground while idle apply in order") {
  LifecycleApp a;
  Watchdog watchdog("the lifecycle ordering test", 30);
  std::thread bg([] { sdl3::test::sendAppEvent(SDL_EVENT_DID_ENTER_BACKGROUND); });
  bg.join();
  REQUIRE(a.seen.empty());  // deferred to the next iterate
  // The App is idle: the foreground is applied at once, after the earlier background.
  sdl3::test::sendAppEvent(SDL_EVENT_WILL_ENTER_FOREGROUND);
  CHECK(a.seen == std::vector<Lifecycle>{Lifecycle::DidEnterBackground, Lifecycle::WillEnterForeground});
  CHECK(!a.app.context().suspended());
  CHECK(a.app.iterate(false));
  CHECK(!a.app.context().suspended());
  CHECK(a.seen == std::vector<Lifecycle>{Lifecycle::DidEnterBackground, Lifecycle::WillEnterForeground});
  SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
}

TEST_CASE("an event a live-resize frame deferred is applied before a later idle one") {
  LifecycleApp a;
  bool ran = false;
  a.app.context().post([&] {
    ran = true;
    sdl3::test::sendAppEvent(SDL_EVENT_DID_ENTER_BACKGROUND);  // inside the watch frame: deferred
  });
  SDL_Event e = live(mainSdlId(a.app));
  REQUIRE(SDL_PushEvent(&e));  // the watch frame runs update, which runs the post
  REQUIRE(ran);
  REQUIRE(a.seen.empty());
  sdl3::test::sendAppEvent(SDL_EVENT_WILL_ENTER_FOREGROUND);
  CHECK(a.seen == std::vector<Lifecycle>{Lifecycle::DidEnterBackground, Lifecycle::WillEnterForeground});
  CHECK(!a.app.context().suspended());
  CHECK(a.app.iterate(false));
  CHECK(!a.app.context().suspended());
  CHECK(a.seen == std::vector<Lifecycle>{Lifecycle::DidEnterBackground, Lifecycle::WillEnterForeground});
  SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
}

TEST_CASE("a lifecycle event raised during the App's own update is applied at the end of that iterate") {
  LifecycleApp a;
  bool ran = false;
  a.app.context().post([&] {
    ran = true;
    sdl3::test::sendAppEvent(SDL_EVENT_DID_ENTER_BACKGROUND);
    CHECK(!a.app.context().suspended());
    CHECK(a.seen.empty());
  });
  CHECK(a.app.iterate(false));
  REQUIRE(ran);
  CHECK(a.app.context().suspended());
  CHECK(a.seen == std::vector<Lifecycle>{Lifecycle::DidEnterBackground});
  SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
}

TEST_CASE("a queued copy of a lifecycle event is ignored by the drain") {
  LifecycleApp a;
  SDL_Event e{};
  e.type = SDL_EVENT_DID_ENTER_BACKGROUND;
  REQUIRE(SDL_PushEvent(&e));  // the watch applies it, then SDL queues the copy
  CHECK(a.seen.size() == 1);
  REQUIRE(SDL_HasEvent(SDL_EVENT_DID_ENTER_BACKGROUND));
  // Resumed behind the copy's back: applying the copy would suspend again.
  sdl3::test::sendAppEvent(SDL_EVENT_WILL_ENTER_FOREGROUND);
  REQUIRE(!a.app.context().suspended());
  CHECK(a.app.iterate(false));
  CHECK_FALSE(SDL_HasEvent(SDL_EVENT_DID_ENTER_BACKGROUND));
  CHECK(!a.app.context().suspended());
  CHECK(a.seen == std::vector<Lifecycle>{Lifecycle::DidEnterBackground, Lifecycle::WillEnterForeground});
}

TEST_CASE("TERMINATING quits and wakes, LOW_MEMORY only notifies") {
  {
    LifecycleApp a;
    sdl3::test::sendAppEvent(SDL_EVENT_TERMINATING);
    CHECK(a.seen == std::vector<Lifecycle>{Lifecycle::Terminating});
    CHECK(a.wakeQueued());
    CHECK_FALSE(a.app.iterate(true));  // a requested quit never blocks
  }
  {
    LifecycleApp a;
    sdl3::test::sendAppEvent(SDL_EVENT_LOW_MEMORY);
    CHECK(a.seen == std::vector<Lifecycle>{Lifecycle::LowMemory});
    CHECK(!a.app.context().suspended());
    CHECK_FALSE(a.wakeQueued());
    CHECK(a.app.iterate(false));
  }
}

#if WB_SDL3_HAS_TEXT
TEST_CASE("LowMemory trims before the lifecycle handler") {
  OffscreenDriver offscreen;
  App app(WB_TEST_APP_OPTIONS(.headless = true));
  app.window().root().add<Label>("Some text to lay out");
  app.iterate(false);
  app.iterate(false);
  REQUIRE(app.context().textCache().bytes() > 0);
  LogCapture log;
  std::optional<MemoryTrimReport> seen;
  app.setLifecycleHandler([&](Lifecycle l) {
    if (l == Lifecycle::LowMemory) seen = app.lastTrim();
  });
  sdl3::test::sendAppEvent(SDL_EVENT_LOW_MEMORY);
  REQUIRE(seen.has_value());
  CHECK(seen->textLayoutBytes > 0);
  CHECK(app.context().textCache().bytes() == 0);
  const std::string want = "wb::App: low memory, freed " + std::to_string(seen->total()) + " bytes (text " +
                           std::to_string(seen->textLayoutBytes) + ", glyphs " + std::to_string(seen->glyphBytes) +
                           ", images " + std::to_string(seen->imagePixelBytes) + ", renderer " +
                           std::to_string(seen->rendererBytes) + ")";
  bool logged = false;
  for (const auto& line : log.lines) logged = logged || line == want;
  CHECK_MESSAGE(logged, want);
  CHECK(app.context().needsRedraw());  // the trim asks for the next frame
  CHECK(app.iterate(false));
}
#endif

TEST_CASE("the App logs a texture whose reload failed") {
  OffscreenDriver offscreen;
  App app(WB_TEST_APP_OPTIONS(.headless = true));
  Context& ctx = app.context();
  const std::vector<std::byte> px(16, std::byte{9});
  const TextureId id = ctx.createTexture({2, 2, PixelFormat::RGBA8}, px);
  ctx.setTextureReloader(id, [] { return std::optional<std::vector<std::byte>>{}; });
  app.iterate(false);
  LogCapture log;
  ctx.trimMemory();
  const std::byte one[4]{};
  ctx.updateTexture(id, 0, 0, 1, 1, one);  // a partial update reloads the dropped copy: it fails
  app.iterate(false);
  const std::string want = "wb::App: texture " + std::to_string(static_cast<std::uint64_t>(id)) +
                           " could not be reloaded; it is blank";
  int logged = 0;
  for (const auto& line : log.lines) logged += line == want ? 1 : 0;
  CHECK_MESSAGE(logged == 1, want);
}

TEST_CASE("WILL_ENTER_BACKGROUND only notifies, DID_ENTER_FOREGROUND requests a redraw and wakes") {
  LifecycleApp a;
  REQUIRE_FALSE(a.app.context().needsRedraw());
  sdl3::test::sendAppEvent(SDL_EVENT_WILL_ENTER_BACKGROUND);
  CHECK(a.seen == std::vector<Lifecycle>{Lifecycle::WillEnterBackground});
  CHECK(!a.app.context().suspended());
  CHECK_FALSE(a.app.context().needsRedraw());
  CHECK_FALSE(a.wakeQueued());
  sdl3::test::sendAppEvent(SDL_EVENT_DID_ENTER_FOREGROUND);
  CHECK(a.seen.back() == Lifecycle::DidEnterForeground);
  CHECK(a.app.context().needsRedraw());
  CHECK(a.wakeQueued());
  const auto f = a.app.frameCount();
  CHECK(a.app.iterate(false));
  CHECK(a.app.frameCount() == f + 1);
}

TEST_CASE("an exception from the lifecycle handler is rethrown by the next iterate") {
  LifecycleApp a;
  a.app.setLifecycleHandler([](Lifecycle) { throw std::runtime_error("handler failed"); });
  sdl3::test::sendAppEvent(SDL_EVENT_DID_ENTER_BACKGROUND);  // never unwinds through SDL
  CHECK(a.app.context().suspended());
  CHECK_THROWS_WITH_AS(a.app.iterate(false), "handler failed", std::runtime_error);
  CHECK(a.app.iterate(false));  // rethrown once
}

TEST_CASE("a second watch error before the next iterate is logged, the first is rethrown") {
  LifecycleApp a;
  LogCapture log;
  int n = 0;
  a.app.setLifecycleHandler([&n](Lifecycle) { throw std::runtime_error(++n == 1 ? "first" : "second"); });
  sdl3::test::sendAppEvent(SDL_EVENT_LOW_MEMORY);
  sdl3::test::sendAppEvent(SDL_EVENT_LOW_MEMORY);
  REQUIRE(n == 2);
  bool loggedSecond = false;
  for (const auto& line : log.lines)
    loggedSecond = loggedSecond || line == "wb::App: the lifecycle handler threw: second (dropped: an earlier error is pending)";
  CHECK(loggedSecond);
  CHECK_THROWS_WITH_AS(a.app.iterate(false), "first", std::runtime_error);
  CHECK(a.app.iterate(false));
}

TEST_CASE("lifecycle events on the UI thread while workers post never deadlock") {
  LifecycleApp a;
  std::atomic<int> counter{0};
  {
    Watchdog watchdog("the lifecycle deadlock test", 90);
    std::vector<std::thread> workers;
    struct JoinAll {
      std::vector<std::thread>& threads;
      ~JoinAll() {
        for (auto& t : threads)
          if (t.joinable()) t.join();
      }
    } joinAll{workers};
    for (int t = 0; t < 4; ++t)
      workers.emplace_back([&] {
        for (int i = 0; i < 2000; ++i) a.app.context().post([&] { ++counter; });
      });
    // Each pair suspends and resumes inside the watch (resume pushes the wake event) while the
    // workers' wake pushes race for SDL's watch lock. An iterate after each pair consumes the
    // wake event, so the workers keep pushing.
    for (int pair = 0; pair < 200; ++pair) {
      sdl3::test::sendAppEvent(SDL_EVENT_DID_ENTER_BACKGROUND);
      sdl3::test::sendAppEvent(SDL_EVENT_WILL_ENTER_FOREGROUND);
      a.app.iterate(false);
    }
    for (auto& w : workers) w.join();
    for (int i = 0; i < 5 && counter.load() != 8000; ++i) a.app.iterate(false);
  }
  CHECK(counter.load() == 8000);
  CHECK(!a.app.context().suspended());
  CHECK(a.seen.size() == 400);
}

TEST_CASE("App is not mobile on the desktop") {
  OffscreenDriver offscreen;
  App app(WB_TEST_APP_OPTIONS(.headless = true));
  CHECK_FALSE(app.mobile());
  CHECK(app.supportsMultipleWindows());
}

TEST_CASE("App logs its first frame once") {
  OffscreenDriver offscreen;
  App app(WB_TEST_APP_OPTIONS(.size{400, 300}, .headless = true));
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
  App app(WB_TEST_APP_OPTIONS(.headless = true));
  const SDL_WindowID id = mainSdlId(app);
  CHECK(detail::isLiveResizeExpose(exposeEvent(id, 1)));
  CHECK_FALSE(detail::isLiveResizeExpose(exposeEvent(id, 0)));
  SDL_Event wake{};
  wake.type = app.platform().wakeEventType();
  wake.window.data1 = 1;
  CHECK_FALSE(detail::isLiveResizeExpose(wake));
}

TEST_CASE("setOrientation: SDL's hint text names both ways up") {
  CHECK(std::string(detail::orientationHint(ScreenOrientation::Portrait)) == "Portrait PortraitUpsideDown");
  CHECK(std::string(detail::orientationHint(ScreenOrientation::Landscape)) == "LandscapeLeft LandscapeRight");
  CHECK(std::string(detail::orientationHint(ScreenOrientation::Any)) ==
        "Portrait PortraitUpsideDown LandscapeLeft LandscapeRight");
}

TEST_CASE("setOrientation does nothing on the desktop") {
  OffscreenDriver offscreen;
  App app(WB_TEST_APP_OPTIONS(.size = {320, 200}, .headless = true));
  REQUIRE_FALSE(app.mobile());
  app.setOrientation(ScreenOrientation::Portrait);
  CHECK(SDL_GetHint(SDL_HINT_ORIENTATIONS) == nullptr);
  app.iterate(false);
  CHECK(app.window().size().w == doctest::Approx(320.f));
}
