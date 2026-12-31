#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <SDL3/SDL.h>

#include <widgetbox/app.hpp>
#include <widgetbox/theme_file.hpp>

namespace wb {
class AccessTree;
class Context;
}
namespace wb::native {
class Platform;
}

namespace wb::sdl3::detail {

class ContextLink;

// Runs quit (SDL_Quit) with every live child process's pipes closed first and no ChildProcess
// call into SDL in progress, so a child that outlives SDL (its transport finishing on a
// detached thread) never touches what SDL_Quit released (process.cpp).
void quitWithChildProcesses(const std::function<void()>& quit);
// Runs init (SDL_Init and the hints before it) under the same lock, so no released child's
// SDL_DestroyProcess runs while SDL creates its global state again.
void initWithChildProcesses(const std::function<void()>& init);

// Test hooks for setAppIcon (platform.cpp). Applied: the SDL_SetWindowIcon calls attempted since
// the icon was last set; decoded: whether the registered PNG decoded. Both reset by setAppIcon.
int appIconAppliedForTesting();
bool appIconDecodedForTesting();

}  // namespace wb::sdl3::detail

namespace wb::detail {

// Test access (the App tests and the mobile smoke app): the App's widgetbox::native Platform, for
// native::detail::forceScreenReaderForTesting and the like. Null without widgetbox::native
// (WB_SDL3_HAS_NATIVE 0). UI thread only; valid while the App lives.
struct AppAccess {
  static native::Platform* nativePlatform(App& app);
  // The token App::fileSystem()'s answers are posted through (the native dialog tests).
  static std::shared_ptr<sdl3::detail::ContextLink> contextLink(App& app);
  // Gives a headless App an open renderer (the GPU tests: wrapSdl3Renderer, its window drawn into a
  // stand-in, see sdl3::detail::RendererAccess, where the video driver has no swapchain). It claims
  // no window. Between iterates.
  static void setRenderer(App& app, std::unique_ptr<AppRenderer> renderer);
  // Null when headless. A library that made one knows it by AppRenderer::kind.
  static AppRenderer* renderer(App& app);
};

// The accessibility walk of WIDGETBOX_APP_A11Y_CHECK=1 (see app.hpp): every node of every window
// of `tree` that is focusable or lists an action must have a name and a role other than Generic.
// Returns one line per node that does not: "<role> at <path> has no name" (or "has no role" for
// a named Generic node). <path> is the chain from the window's root to the node, each step its
// role then its name in quotes, or [i] (its index among its parent's children) when it has none:
// Window "Hello" > Group "Tools" > Button[2]. `nodes` receives the number of nodes walked.
std::vector<std::string> accessibilityCheck(AccessTree& tree, std::size_t* nodes = nullptr);

// Installs wb::text as ctx's font provider when it is built (app_text.cpp); otherwise a no-op
// (app_notext.cpp). Returns whether it installed one.
bool installDefaultText(Context& ctx);

// App::loadTheme's font loader: registers the @font with FontSystem::addFont when ctx's font
// provider is a wb::text::FontSystem (looked up at each call). Returns nullopt when it was
// added, otherwise the Warning message: "fonts need a loader: '<path>' is not loaded" (no
// FontSystem, or built without wb::text) or "the font file '<path>' was rejected" (FreeType or
// HarfBuzz refused it). App logs it at the @font (ThemeFontRef::file, line and column).
std::optional<std::string> addThemeFont(Context& ctx, const ThemeFontRef& font, std::span<const std::byte> data);

// Whether a window with these flags shows what is rendered (the loop's "visible"): not hidden,
// minimized or occluded.
inline bool countsAsVisible(SDL_WindowFlags flags) {
  return (flags & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN | SDL_WINDOW_OCCLUDED)) == 0;
}

// The system action for a Back nothing handled: on Android SDL_SendAndroidBackButton() (the
// activity's default handling: it finishes the activity or, on Android 12+ for a root activity,
// moves the task to the background); a no-op elsewhere.
inline void systemBack() {
#ifdef SDL_PLATFORM_ANDROID
  SDL_SendAndroidBackButton();
#endif
}

// SDL_HINT_ORIENTATIONS' text for `o`. UIKit drops PortraitUpsideDown on iPhones itself.
inline const char* orientationHint(ScreenOrientation o) {
  switch (o) {
    case ScreenOrientation::Portrait: return "Portrait PortraitUpsideDown";
    case ScreenOrientation::Landscape: return "LandscapeLeft LandscapeRight";
    case ScreenOrientation::Any: break;
  }
  return "Portrait PortraitUpsideDown LandscapeLeft LandscapeRight";
}

// A live-resize expose: Windows and macOS send SDL_EVENT_WINDOW_EXPOSED with data1 == 1 from
// inside their modal resize loop, where wb::App's own loop is stalled. Never the wake event.
inline bool isLiveResizeExpose(const SDL_Event& e) {
  return e.type == SDL_EVENT_WINDOW_EXPOSED && e.window.data1 == 1;
}

// The loop events after which wb::App re-reads the native settings (native::Platform::refresh):
// the system theme, a window gaining focus and a display's content scale changing. The fourth,
// SDL_EVENT_DID_ENTER_FOREGROUND, is a lifecycle event the App applies in applyLifecycle.
// sdl3::NativeLink::processEvent uses the same rule (plus the foreground) for embedded hosts.
inline bool refreshesSettings(Uint32 type) {
  return type == SDL_EVENT_SYSTEM_THEME_CHANGED || type == SDL_EVENT_WINDOW_FOCUS_GAINED ||
         type == SDL_EVENT_DISPLAY_CONTENT_SCALE_CHANGED;
}

// The Lifecycle value of SDL's six lifecycle event types; nullopt for any other type.
inline std::optional<Lifecycle> lifecycleOf(Uint32 type) {
  switch (type) {
    case SDL_EVENT_WILL_ENTER_BACKGROUND: return Lifecycle::WillEnterBackground;
    case SDL_EVENT_DID_ENTER_BACKGROUND: return Lifecycle::DidEnterBackground;
    case SDL_EVENT_WILL_ENTER_FOREGROUND: return Lifecycle::WillEnterForeground;
    case SDL_EVENT_DID_ENTER_FOREGROUND: return Lifecycle::DidEnterForeground;
    case SDL_EVENT_LOW_MEMORY: return Lifecycle::LowMemory;
    case SDL_EVENT_TERMINATING: return Lifecycle::Terminating;
    default: return std::nullopt;
  }
}

// A stick or trigger below this is at rest: the level at which the Context releases the direction
// or button it had pressed for it (kRelease in src/core/gamepad_state.cpp and input_capture.cpp).
inline constexpr float kAxisAtRest = 0.35f;

// Whether App::setEventFilter's `true` keeps `e` from the UI. Only input can be kept, and none that
// ends something the UI may have seen begin: it would stay pressed, repeat, compose or be hovered.
// (Window::letGoOf in src/core/input.cpp lets the same events through to a blocked window.)
inline bool filterMayKeep(const SDL_Event& e) {
  switch (e.type) {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP: return e.key.down;  // what translateEvent goes by
    case SDL_EVENT_TEXT_INPUT:
    case SDL_EVENT_MOUSE_MOTION:
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_WHEEL:
    case SDL_EVENT_FINGER_DOWN:
    case SDL_EVENT_FINGER_MOTION:
    case SDL_EVENT_PEN_DOWN:
    case SDL_EVENT_PEN_MOTION:
    case SDL_EVENT_PEN_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN: return true;
    case SDL_EVENT_TEXT_EDITING: return e.edit.text && *e.edit.text;  // an empty one ends it
    case SDL_EVENT_GAMEPAD_AXIS_MOTION: return std::fabs(static_cast<float>(e.gaxis.value) / 32767.f) >= kAxisAtRest;
    // Releases, a pen that leaves, a gamepad that comes (the Platform opens it) or goes, and what is
    // not input. The other input events are nothing to the UI.
    default: return false;
  }
}

// Whether the watch pushes the wake event after applying `l` on the UI thread: the loop must
// draw (foreground) or quit (terminating).
inline bool lifecycleWakes(Lifecycle l) {
  return l == Lifecycle::WillEnterForeground || l == Lifecycle::DidEnterForeground || l == Lifecycle::Terminating;
}

// GPU device-loss recovery (see "Device loss" in sdl3.hpp). Pure: the caller passes the time.
class DeviceLossPolicy {
public:
  enum class Action { None, Recreate, GiveUp };
  static constexpr std::uint32_t kFailedFrames = 3;
  static constexpr int kMaxAttempts = 5;
  static constexpr double kRetrySeconds = 1.0;

  // When `consecutiveFailures` reached kFailedFrames or a failed attempt is pending: GiveUp
  // after kMaxAttempts unconfirmed attempts, otherwise Recreate once `now` >= nextAttempt().
  // None otherwise.
  Action onFrame(std::uint32_t consecutiveFailures, double now) const;
  // The outcome of an attempt made at `now`. Every attempt counts, also a successful one: a
  // device that is re-created but fails every submit must still reach GiveUp. A failure
  // schedules the next attempt kRetrySeconds later; a success clears the pending retry.
  void onRecreate(bool ok, double now);
  // A frame was submitted on the current device: the attempts made so far are forgiven (unless
  // a failed attempt is pending).
  void onFrameSubmitted();
  // Whether a failed attempt waits for a retry.
  bool pending() const { return pending_; }
  double nextAttempt() const { return nextAttempt_; }

private:
  int attempts_ = 0;  // since the last frame submitted on a working device
  bool pending_ = false;
  double nextAttempt_ = 0;
};

// What stepDeviceLoss acts on. wb::App's is AppDeviceLossHost.
class DeviceLossHost {
public:
  virtual ~DeviceLossHost() = default;
  virtual std::uint32_t failures() = 0;  // the renderer's consecutive failed frames
  virtual bool suspended() const = 0;    // backgrounded: no GPU work may start
  virtual bool frameSubmitted() = 0;     // a frame was submitted on the current device
  virtual bool recreate() = 0;           // re-creates the device; false on failure
  virtual void deviceLost() = 0;
  virtual void resume() = 0;
  virtual void notifyReset() = 0;  // the lifecycle handler, with DeviceReset
  virtual void requestRedraw() = 0;
  virtual std::string error() = 0;  // why the last re-creation failed
};

// One device-loss step, run on every iterate after the frame:
//   - While suspended: nothing (a pending attempt stays pending); returns nullopt, so the loop
//     does not wake in the background. Recovery continues after the foreground.
//   - When frameSubmitted(): policy.onFrameSubmitted().
//   - When failures() rose above `lastFailures`: requestRedraw(), so an idle UI keeps rendering
//     the frames that detect the loss. `lastFailures` follows failures().
//   - On Recreate: deviceLost(), recreate(), then on success resume() and notifyReset().
//   - On GiveUp (also right after the last failed attempt; a re-created device that never
//     submits a frame counts its attempts too) throws std::runtime_error("wb::App:
//     the GPU device was lost and could not be re-created: " + error()).
// Returns the seconds until the next attempt while one is pending, otherwise nullopt.
std::optional<double> stepDeviceLoss(DeviceLossPolicy& policy, DeviceLossHost& host, std::uint32_t& lastFailures,
                                     double now);

// The loop's wait in seconds: the earlier of `timerSeconds` (the next Context timer) and the
// time left until `retryAt` (a pending re-creation attempt, on the clock of `now`). nullopt when
// neither is set. Can be <= 0 (overdue), which waitTimeoutMs turns into no wait.
inline std::optional<double> capWait(std::optional<double> timerSeconds, std::optional<double> retryAt,
                                     double now) {
  if (!retryAt) return timerSeconds;
  const double retry = *retryAt - now;
  return timerSeconds && *timerSeconds < retry ? *timerSeconds : retry;
}

// When wb::App's next frame may come: the frame limit (App::setFrameLimit), the wait after a frame
// that no window showed, and the wait after steps that failed. Pure: the caller passes the time in seconds.
class FramePacer {
public:
  // Frames per second; 0, negative or not finite: no limit.
  void setLimit(double fps) { fps_ = std::isfinite(fps) && fps > 0 ? fps : 0; }
  double limit() const { return fps_; }
  // Whether a frame may be rendered at `now`.
  bool due(double now) const { return fps_ == 0 || !slot_ || now >= *slot_ + 1 / fps_; }
  // The frame after one that reached no window waits this long, as vsync does not hold it back.
  static constexpr double kMissedWait = 0.016;
  // A frame is rendered at `now`. One a little late (the wait's whole milliseconds) keeps the
  // beat, so the average holds the limit; a later one starts a new beat, so lost time is never
  // made up with a burst.
  void onFrame(double now) {
    missed_.reset();
    if (fps_ > 0 && slot_) {
      const double interval = 1 / fps_, planned = *slot_ + interval;
      if (now >= planned && now - planned < interval / 2) {
        slot_ = planned;
        return;
      }
    }
    slot_ = now;
  }
  // After onFrame: the frame of `now` reached no window (minimised without telling, no swapchain
  // image, a failed frame). Only waitMs heeds it: an event that ends the wait may draw.
  void onMissed(double now) { missed_ = now; }
  // How long after a frame the next try comes for a window that has missed `missed` frames in a row
  // (AppRenderer::missedFrames): at once after the first, then doubling up to a quarter of a second,
  // so one that never works costs a still UI four frames a second.
  static constexpr double kLongestRetry = 0.25;
  static double retryDelay(std::uint32_t missed) {
    if (missed < 2) return 0;
    double delay = kMissedWait;
    for (std::uint32_t i = 2; i < missed && delay < kLongestRetry; ++i) delay *= 2;
    return std::min(delay, kLongestRetry);
  }
  // The step of `now` threw before the Context's update was done: the next one makes up for it at
  // once, but when that throws too, the one after waits kMissedWait, or the loop would spin for as
  // long as a caller catches and goes on.
  void onFailedStep(double now) {
    if (failedOnce_) failedAgain_ = now;
    failedOnce_ = true;
  }
  void onStep() {
    failedOnce_ = false;
    failedAgain_.reset();
  }
  // The least time the loop waits (for an event) before the next step.
  int retryMs(double now) const {
    const double left = failedAgain_ ? *failedAgain_ + kMissedWait - now : 0;
    return left > 0 ? waitTimeoutMs(false, true, left) : 0;
  }
  // The next frame is due at once.
  void reset() {
    slot_.reset();
    missed_.reset();
  }
  // The loop's wait: waitTimeoutMs, except that a redraw of a visible window which is not due yet
  // waits for its turn, or for a sooner timer. So does one after a frame that reached no window.
  int waitMs(bool needsRedraw, bool anyWindowVisible, std::optional<double> nextTimerSeconds, double now) const {
    double left = due(now) ? 0 : *slot_ + 1 / fps_ - now;
    if (missed_) left = std::max(left, *missed_ + kMissedWait - now);
    if (!needsRedraw || !anyWindowVisible || left <= 0)
      return waitTimeoutMs(needsRedraw, anyWindowVisible, nextTimerSeconds);
    if (nextTimerSeconds && !(*nextTimerSeconds >= left)) left = *nextTimerSeconds;
    return waitTimeoutMs(false, anyWindowVisible, left);
  }

private:
  double fps_ = 0;
  std::optional<double> slot_;    // when the last frame was planned
  std::optional<double> missed_;  // when the last frame was drawn, if it reached no window
  bool failedOnce_ = false;       // the last step threw
  std::optional<double> failedAgain_;  // when, if the one before it did too
};

// What became of one window in the App's frames: the count for AppRenderer::missedFrames, and when the
// log says that the window fails. Pure: the caller passes the time in seconds. The same rules for each
// renderer.
class WindowMisses {
public:
  enum class Frame {
    Shown,
    Missed,   // nothing unusual: no image, or its swapchain or surface went just now
    Broken,   // its swapchain or surface is away: logged when it stays so for three frames
    Refused,  // logged at once
  };
  // A frame was drawn. `onScreen`: visible, with an area and (Android) a native window. Returns whether
  // the log should say now that the window fails.
  bool onFrame(Frame frame, bool onScreen, double now) {
    if (failing_ && well_ > 0 && now - wellSince_ >= kWellSeconds) failing_ = false;
    if (frame == Frame::Shown) {
      stale_ = false;
      missed_ = 0;
      if (failing_ && ++well_ == 1) wellSince_ = now;
      if (well_ >= kWellFrames) failing_ = false;
      return false;
    }
    stale_ = true;
    well_ = 0;
    if (!onScreen) {
      missed_ = 0;
      return false;
    }
    ++missed_;
    if (failing_ || !(frame == Frame::Refused || (frame == Frame::Broken && missed_ >= kBrokenFrames))) return false;
    failing_ = true;
    return true;
  }
  // A frame ended before any window could get it (a scene's `prepare` threw): one more miss for a window
  // that lacks the picture already, so that the tries for it spread out. For another it is none.
  void onNoFrame(bool onScreen) {
    if (stale_ && onScreen) ++missed_;
  }
  // So many frames in a row it did not get while it was on the screen; at least 1 when it shows an
  // older picture, or nothing (`moved`: its native window is another by now, and lacks the picture
  // until a frame is shown on it).
  std::uint32_t count(bool onScreen, bool moved) {
    if (!onScreen) {
      missed_ = 0;  // it starts over when it comes back
      return 0;
    }
    if (moved) stale_ = true;
    return stale_ ? std::max<std::uint32_t>(missed_, 1) : 0;
  }
  // A new size, or a new device: the next tries come soon again.
  void restart() { missed_ = 0; }
  // Of two windows' counts the smaller that is not 0.
  static std::uint32_t fewest(std::uint32_t a, std::uint32_t b) {
    if (a == 0 || b == 0) return std::max(a, b);
    return std::min(a, b);
  }

private:
  // One frame that a swapchain or a surface went with is nothing unusual, nor is a missing image.
  static constexpr std::uint32_t kBrokenFrames = 3;
  // So many frames in a row, or so many seconds with the picture (a still UI draws no frames), end a
  // failure for the log: one that comes and goes is one line, not one every second frame.
  static constexpr std::uint32_t kWellFrames = 300;
  static constexpr double kWellSeconds = 10;

  bool stale_ = false;        // it did not get the last frame
  std::uint32_t missed_ = 0;  // so many in a row, while it was on the screen
  bool failing_ = false;      // the log has it, and it has not been well for long since
  std::uint32_t well_ = 0;    // frames it got in a row, while failing
  double wellSince_ = 0;      // when it got the first of them
};

// wb::App's DeviceLossHost: `ctx` and the App's `renderer`. suspended() is also true while the
// renderer is paused (a DID_ENTER_BACKGROUND raised off the owner thread pauses it before the
// Context is suspended). notifyReset() calls `onReset`; error() is the renderer's.
class AppDeviceLossHost final : public DeviceLossHost {
public:
  AppDeviceLossHost(Context& ctx, AppRenderer& renderer, std::function<void()> onReset)
      : ctx_(ctx), renderer_(renderer), onReset_(std::move(onReset)) {}

  std::uint32_t failures() override;
  bool suspended() const override;
  bool frameSubmitted() override;
  bool recreate() override;
  void deviceLost() override;
  void resume() override;
  void notifyReset() override;
  void requestRedraw() override;
  std::string error() override;

private:
  Context& ctx_;
  AppRenderer& renderer_;
  std::function<void()> onReset_;
};

}  // namespace wb::detail
