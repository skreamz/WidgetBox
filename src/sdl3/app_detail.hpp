#pragma once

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
namespace wb::sdl3 {
class Renderer;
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

// wb::App's frame limit (App::setFrameLimit). Pure: the caller passes the time in seconds.
class FramePacer {
public:
  // Frames per second; 0, negative or not finite: no limit.
  void setLimit(double fps) { fps_ = std::isfinite(fps) && fps > 0 ? fps : 0; }
  double limit() const { return fps_; }
  // Whether a frame may be rendered at `now`.
  bool due(double now) const { return fps_ == 0 || !slot_ || now >= *slot_ + 1 / fps_; }
  // A frame is rendered at `now`. One a little late (the wait's whole milliseconds) keeps the
  // beat, so the average holds the limit; a later one starts a new beat, so lost time is never
  // made up with a burst.
  void onFrame(double now) {
    if (fps_ > 0 && slot_) {
      const double interval = 1 / fps_, planned = *slot_ + interval;
      if (now >= planned && now - planned < interval / 2) {
        slot_ = planned;
        return;
      }
    }
    slot_ = now;
  }
  // The next frame is due at once.
  void reset() { slot_.reset(); }
  // The loop's wait: waitTimeoutMs, except that a redraw of a visible window which is not due yet
  // waits for its turn, or for a sooner timer.
  int waitMs(bool needsRedraw, bool anyWindowVisible, std::optional<double> nextTimerSeconds, double now) const {
    if (!needsRedraw || !anyWindowVisible || due(now))
      return waitTimeoutMs(needsRedraw, anyWindowVisible, nextTimerSeconds);
    double left = *slot_ + 1 / fps_ - now;
    if (nextTimerSeconds && !(*nextTimerSeconds >= left)) left = *nextTimerSeconds;
    return waitTimeoutMs(false, anyWindowVisible, left);
  }

private:
  double fps_ = 0;
  std::optional<double> slot_;  // when the last frame was planned
};

// wb::App's DeviceLossHost: `ctx` and its owning `renderer`. suspended() is also true while the
// renderer is paused (a DID_ENTER_BACKGROUND raised off the owner thread pauses it before the
// Context is suspended). notifyReset() calls `onReset`; error() is SDL_GetError().
class AppDeviceLossHost final : public DeviceLossHost {
public:
  AppDeviceLossHost(Context& ctx, sdl3::Renderer& renderer, std::function<void()> onReset)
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
  sdl3::Renderer& renderer_;
  std::function<void()> onReset_;
};

}  // namespace wb::detail
