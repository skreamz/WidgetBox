#include <widgetbox/app.hpp>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <exception>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <widgetbox/accessibility.hpp>
#include <widgetbox/sdl3.hpp>

#include "app_detail.hpp"
#include "app_renderer.hpp"
#include "file_picker.hpp"
#include "platform_access.hpp"
#include "platform_math.hpp"

#if WB_SDL3_HAS_NATIVE
#include <widgetbox/native.hpp>

#include "native_detail.hpp"  // forceScreenReaderForTesting (WIDGETBOX_APP_A11Y_CHECK)
#endif

#if defined(SDL_PLATFORM_ANDROID)
// Activity re-creation (WidgetBoxActivity, src/native/android.cpp, sdl3::NativeLink) relies
// on SDL 3.4.18 internals: SDLActivity.onDestroy skipping its quit while mBrokenLibraries is set,
// SDL.initialize() nulling mSDLThread, nativeSetupJNI replacing the native lifecycle semaphore
// (Android_LifecycleEventSem) but not its event queue, Android_SendLifecycleEvent's pause/resume
// cancellation and wake/low-memory deduplication, SDL_HINT_ANDROID_ALLOW_RECREATE_ACTIVITY,
// SDL_GPU's Vulkan surface handling (Renderer::reclaimMovedSurfaces), and the native window property
// that app_vulkan follows (null from surfaceDestroyed to surfaceCreated). Re-verify on a device (the
// extended Android smoke's re-creation step) before changing SDL.
static_assert(SDL_VERSION == SDL_VERSIONNUM(3, 4, 18),
              "re-verify Android activity re-creation (Layer 4d Task 6) for this SDL version");
#endif

namespace wb {

int waitTimeoutMs(bool needsRedraw, bool anyWindowVisible, std::optional<double> nextTimerSeconds) {
  if (needsRedraw && anyWindowVisible) return 0;
  if (!nextTimerSeconds) return -1;
  const double t = *nextTimerSeconds;
  if (std::isnan(t) || t <= 0.0) return 0;
  const double ms = std::ceil(t * 1000.0);
  if (ms >= static_cast<double>(INT_MAX)) return INT_MAX;
  return static_cast<int>(ms);
}

namespace detail {

DeviceLossPolicy::Action DeviceLossPolicy::onFrame(std::uint32_t consecutiveFailures, double now) const {
  if (consecutiveFailures < kFailedFrames && !pending_) return Action::None;
  if (attempts_ >= kMaxAttempts) return Action::GiveUp;
  return now >= nextAttempt_ ? Action::Recreate : Action::None;
}

void DeviceLossPolicy::onRecreate(bool ok, double now) {
  ++attempts_;
  pending_ = !ok;
  nextAttempt_ = ok ? 0 : now + kRetrySeconds;
}

void DeviceLossPolicy::onFrameSubmitted() {
  if (!pending_) attempts_ = 0;
}

std::optional<double> stepDeviceLoss(DeviceLossPolicy& policy, DeviceLossHost& host, std::uint32_t& lastFailures,
                                     double now) {
  // Backgrounded: no device, no resume, no frame and no wake until the foreground (iOS kills an
  // app that submits GPU work in the background).
  if (host.suspended()) return std::nullopt;
  if (host.frameSubmitted()) policy.onFrameSubmitted();
  const std::uint32_t failures = host.failures();
  if (failures > lastFailures) host.requestRedraw();
  lastFailures = failures;
  const auto giveUp = [&host] {
    throw std::runtime_error("wb::App: the GPU device was lost and could not be re-created: " + host.error());
  };
  switch (policy.onFrame(failures, now)) {
    case DeviceLossPolicy::Action::None: break;
    case DeviceLossPolicy::Action::GiveUp: giveUp(); break;
    case DeviceLossPolicy::Action::Recreate: {
      host.deviceLost();
      const bool ok = host.recreate();
      policy.onRecreate(ok, now);
      if (ok) {
        lastFailures = 0;
        host.resume();
        host.notifyReset();
      } else if (policy.onFrame(failures, now) == DeviceLossPolicy::Action::GiveUp) {
        giveUp();  // now, while error() still describes the last attempt
      }
      break;
    }
  }
  if (!policy.pending()) return std::nullopt;
  return std::max(0.0, policy.nextAttempt() - now);
}

std::uint32_t AppDeviceLossHost::failures() { return renderer_.failures(); }
bool AppDeviceLossHost::suspended() const { return ctx_.suspended() || renderer_.paused(); }
bool AppDeviceLossHost::frameSubmitted() { return renderer_.frameSubmitted(); }
bool AppDeviceLossHost::recreate() { return renderer_.recreate(); }
void AppDeviceLossHost::deviceLost() { ctx_.deviceLost(); }
void AppDeviceLossHost::resume() { ctx_.resume(); }
void AppDeviceLossHost::notifyReset() {
  if (onReset_) onReset_();
}
void AppDeviceLossHost::requestRedraw() { ctx_.requestRedraw(); }
std::string AppDeviceLossHost::error() { return renderer_.error(); }

namespace {

// One node of the walk and its subtree; `path` ends with the node's own step.
void checkNode(AccessTree& tree, const AccessNode& n, std::string& path, std::vector<std::string>& out,
               std::size_t& count) {
  ++count;
  const AccessInfo& info = n.info;
  if (info.states.focusable || info.actions.bits != 0) {
    const char* missing = info.name.empty() ? "name" : info.role == AccessRole::Generic ? "role" : nullptr;
    if (missing) {
      std::string line(accessRoleName(info.role));
      line += " at ";
      line += path;
      line += " has no ";
      line += missing;
      out.push_back(std::move(line));
    }
  }
  const std::size_t keep = path.size();
  for (std::size_t i = 0; i < n.children.size(); ++i) {
    const AccessNode* c = tree.node(n.children[i]);
    if (!c) continue;
    path += " > ";
    path += accessRoleName(c->info.role);
    if (c->info.name.empty()) {
      path += '[';
      path += std::to_string(i);
      path += ']';
    } else {
      path += " \"";
      path += c->info.name;
      path += '"';
    }
    checkNode(tree, *c, path, out, count);
    path.resize(keep);
  }
}

}  // namespace

std::vector<std::string> accessibilityCheck(AccessTree& tree, std::size_t* nodes) {
  std::vector<std::string> out;
  std::size_t count = 0;
  const std::span<const WindowId> listed = tree.windows();
  const std::vector<WindowId> windowIds(listed.begin(), listed.end());
  for (WindowId w : windowIds) {
    const AccessNode* r = tree.root(w);
    if (!r) continue;
    std::string path(accessRoleName(r->info.role));
    path += " \"";
    path += r->info.name;
    path += '"';
    checkNode(tree, *r, path, out, count);
  }
  if (nodes) *nodes = count;
  return out;
}

}  // namespace detail

namespace {

double nowSeconds() { return static_cast<double>(SDL_GetTicksNS()) / 1e9; }

bool envIs(const char* name, const char* value) {
  const char* v = SDL_getenv(name);
  return v && std::strcmp(v, value) == 0;
}

[[noreturn]] void throwSdlError() { throw std::runtime_error(SDL_GetError()); }

// Sets `flag` to `value` for the guard's scope, then back to what it was, even on a throw. (An
// iterate() inside another leaves the outer one's flags as they were.)
class ScopedFlag {
public:
  ScopedFlag(bool& flag, bool value) : flag_(flag), before_(std::exchange(flag, value)) {}
  ~ScopedFlag() { flag_ = before_; }
  ScopedFlag(const ScopedFlag&) = delete;
  ScopedFlag& operator=(const ScopedFlag&) = delete;

private:
  bool& flag_;
  bool before_;
};

// Puts SDL hints back, unless keep() was called: an App that could not start leaves them as they were.
class ScopedHints {
public:
  explicit ScopedHints(std::initializer_list<const char*> names) {
    for (const char* name : names) {
      const char* value = SDL_GetHint(name);
      hints_.emplace_back(name, value ? std::optional<std::string>(value) : std::nullopt);
    }
  }
  ~ScopedHints() {
    if (keep_) return;
    for (const auto& [name, value] : hints_) {
      if (value) SDL_SetHint(name, value->c_str());
      else SDL_ResetHint(name);
    }
  }
  ScopedHints(const ScopedHints&) = delete;
  ScopedHints& operator=(const ScopedHints&) = delete;
  void keep() { keep_ = true; }

private:
  std::vector<std::pair<const char*, std::optional<std::string>>> hints_;
  bool keep_ = false;
};

}  // namespace

namespace {

bool isMobilePlatform() {
  const char* p = SDL_GetPlatform();
  return p && (std::strcmp(p, "Android") == 0 || std::strcmp(p, "iOS") == 0);
}

constexpr SDL_InitFlags kAppSubsystems = SDL_INIT_VIDEO | SDL_INIT_GAMEPAD;

// SDL_Init for the App. A headless one shows nothing, so it takes a video driver without a display
// (no window on the desktop, and it runs where there is none), unless a driver was chosen (a hint or
// the environment, which SDL_GetHint reads too) or video is up. The hint is set for the init alone:
// a later App that is not headless gets the real driver. Not on phones, whose lifecycle events, safe
// areas and OS views come with the real one.
bool initSdl(bool headless) {
  if (headless && !isMobilePlatform() && SDL_WasInit(SDL_INIT_VIDEO) == 0 && !SDL_GetHint(SDL_HINT_VIDEO_DRIVER)) {
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen,dummy");
    const bool ok = SDL_Init(kAppSubsystems);
    SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
    if (ok) return true;
    // An SDL built without them: its own choice, below.
  }
  return SDL_Init(kAppSubsystems);
}

// SDL frees the strings of an event it handed out at the next pump, which the event filter may run. One
// of these per drained event: an iterate inside the filter drains others.
class EventStrings {
public:
  EventStrings() = default;
  EventStrings(const EventStrings&) = delete;
  EventStrings& operator=(const EventStrings&) = delete;
  // Copies e's strings and points e at the copies.
  void own(SDL_Event& e) {
    switch (e.type) {
      case SDL_EVENT_TEXT_INPUT: copy(e.text.text, text_); break;
      case SDL_EVENT_TEXT_EDITING: copy(e.edit.text, text_); break;
      case SDL_EVENT_TEXT_EDITING_CANDIDATES:
        copyList(e.edit_candidates.candidates, e.edit_candidates.num_candidates);
        break;
      case SDL_EVENT_DROP_FILE:
      case SDL_EVENT_DROP_TEXT:
      case SDL_EVENT_DROP_BEGIN:
      case SDL_EVENT_DROP_POSITION:
      case SDL_EVENT_DROP_COMPLETE:
        copy(e.drop.data, text_);
        copy(e.drop.source, source_);
        break;
      case SDL_EVENT_CLIPBOARD_UPDATE: copyList(e.clipboard.mime_types, e.clipboard.num_mime_types); break;
      default: break;
    }
  }

private:
  static void copy(const char*& s, std::string& own) {
    if (!s) return;
    own = s;
    s = own.c_str();
  }
  template <class List>
  void copyList(List& list, Sint32 count) {
    if (!list || count <= 0) return;
    for (Sint32 i = 0; i < count; ++i) items_.emplace_back(list[i] ? list[i] : "");
    for (const std::string& s : items_) pointers_.push_back(s.c_str());
    pointers_.push_back(nullptr);
    list = pointers_.data();
  }

  std::string text_, source_;
  std::vector<std::string> items_;
  std::vector<const char*> pointers_;
};

}  // namespace

struct App::Impl {
  bool sdlUp = false;
  std::unique_ptr<sdl3::Platform> platform;
  std::unique_ptr<detail::AppRenderer> renderer;  // null when headless
  std::unique_ptr<Context> ctx;
  Window* main = nullptr;
  WindowId mainId{};
  SDL_Window* mainSdl = nullptr;
  bool shown = false;  // the main window has been shown once (it is created hidden)
  bool quitRequested = false;
  bool mainClosedThisDrain = false;  // see closeMain
  int exitCode = 0;
  std::uint64_t frames = 0;
  Uint64 lastTicks = 0;
  // Event watch state. owner and wake are written before the watch is added; busy, rendering,
  // inWatch, watchError, pendingLifecycle and lifecycleHandler are only touched on the owner thread.
  SDL_ThreadID owner = 0;
  bool busy = false;     // inside iterate, except in its SDL wait and polls
  // Inside Context::render(), AppRenderer::present() or a re-creation of the device, whose callbacks
  // (a scene's) may run iterate(). No lifecycle event is applied meanwhile, however it arrives:
  // enterBackground would come inside the frame, which still submits, and phones forbid that. The
  // events stay queued for the outer iterate, or the next one.
  bool rendering = false;
  bool frameInFrame = false;  // a frame was drawn inside the one being drawn (renderAndPresent)
  bool inWatch = false;  // inside a watch frame or a lifecycle event applied by the watch
  std::exception_ptr watchError;  // thrown in the watch (or by the lifecycle handler), rethrown by iterate
  const char* watchErrorSource = "";  // what threw it, for ~Impl's log
  std::function<void()> wake;         // the Platform's wake hook
  // Lifecycle (see app.hpp). Events deferred on the owner thread wait in pendingLifecycle; those
  // raised on other threads in offThreadLifecycle. lifecycleMutex is taken only inside the watch
  // (holding SDL's watch lock) and at the start of iterate (holding nothing), so the lock order
  // stays watch lock, then lifecycleMutex.
  // Each with the time it was raised (SDL_GetTicksNS), for the update handler's dt.
  struct Raised {
    Lifecycle what;
    Uint64 at;
  };
  std::function<void(Lifecycle)> lifecycleHandler;
  std::deque<Raised> pendingLifecycle;
  std::mutex lifecycleMutex;
  std::vector<Raised> offThreadLifecycle;
  std::optional<Uint64> backgroundSince;  // App::suspended(), and since when
  std::function<bool(Window&)> backHandler;
  // The game's handlers. Shared, so that a call holds on to the one it runs (a handler may replace
  // or remove itself) without copying what it captured: no allocation, and its own state stays.
  std::shared_ptr<const std::function<void(double)>> updateHandler;
  std::shared_ptr<const std::function<bool(const SDL_Event&)>> eventFilter;
  // Up to when the update handler has been given the time; nullopt before its first call. Moved on
  // by each background's length.
  std::optional<Uint64> updatedTo;
  bool continuous = false;
  // An update must follow before the loop waits: events were drained that no finished one has seen, or
  // a handler was told the time (tellHandlers), and what it started may be due sooner than the wait would
  // end. It stays when an exception kept the Context from that update: the next iterate must not block
  // as for a still UI (the wake event of a post is consumed by then, and a timer that ended the wait is
  // still due). So an announced update also never waits through a rest.
  bool updateOwed = false;
  MemoryTrimReport lastTrim;  // the last LowMemory's (App::lastTrim)
  // OS windows created since the last frame: the Platform's window-created handler fires before
  // Context registers the Window, so their backRequested is connected at the start of the next
  // frame.
  std::vector<WindowId> backPending;
  bool loggedFirstFrame = false;
  std::shared_ptr<wb::FileSystem> fileSystem;  // App::fileSystem, created on the first call
  bool headless = false;
  bool nativeFileDialogs = false;  // AppOptions::nativeFileDialogs, for fileSystem()
  // The weak token App::fileSystem's system picker posts its answers through: detached right
  // before the Context is destroyed, so a late answer is dropped.
  std::shared_ptr<sdl3::detail::ContextLink> contextLink;
  std::shared_ptr<wb::ProcessLauncher> processLauncher;  // App::processLauncher, likewise
  // Device loss (see sdl3.hpp): the policy, the failure count seen by the last step, and when
  // the pending re-creation attempt is due (nowSeconds()), which caps the loop's wait.
  detail::DeviceLossPolicy deviceLoss;
  detail::FramePacer pacer;  // App::setFrameLimit
  bool vsync = true;         // what was asked for (App::vsync without a renderer)
  // Whether the screen saver was allowed on a video subsystem that was up before the App, which
  // gets it back; nullopt when the App brought video up.
  std::optional<bool> hostScreenSaver;
  double lastPresent = 0;  // when the last AppRenderer::present was over (nowSeconds())
  std::uint32_t lastFrameFailures = 0;
  std::optional<double> deviceLossRetryAt;
  // App::loadTheme's files. Cleared right before the Context: each cancels its poll timer and
  // destroys its textures through the Context (and the still-attached renderer).
  std::vector<std::unique_ptr<ThemeFile>> themeFiles;
#if WB_SDL3_HAS_NATIVE
  // The system text size and reduced motion (and the phone keyboard), polled each iterate, and
  // the haptics backend the Context uses unless the app set its own.
  // Destroyed first in ~Impl: it holds the Context and OS registrations.
  std::unique_ptr<native::Platform> nativePlatform;
  // The windows' OS handles for it, the activity re-creation and the density (sdl3::NativeLink).
  std::unique_ptr<sdl3::NativeLink> nativeLink;
#endif
  std::optional<ScreenOrientation> orientation;  // App::setOrientation's last (phones)
  bool activityRebound = false;  // pollNative re-bound the activity: this iterate draws no frame
  // WIDGETBOX_APP_A11Y_CHECK=1 (smoke tests): a bridge that walks the tree at each flush that
  // has events (so the states a smoke run passes through are checked, not only the last one,
  // which may sit behind a modal dialog), logging each failure the first time it is seen.
  // Installed with the reader marked active before initNative, so the native bridge (installed
  // only into an empty slot) never runs beside it.
  struct A11yCheckBridge final : AccessibilityBridge {
    std::vector<std::string> failures;  // each logged once
    std::size_t nodes = 0;              // the most nodes one walk saw
    void check(AccessTree& tree) {
      std::size_t n = 0;
      for (std::string& f : detail::accessibilityCheck(tree, &n)) {
        if (std::find(failures.begin(), failures.end(), f) != failures.end()) continue;
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "wb::App: a11y: %s", f.c_str());
        failures.push_back(std::move(f));
      }
      nodes = std::max(nodes, n);
    }
    void accessibilityEvents(AccessTree& tree, std::span<const AccessEvent>) override { check(tree); }
  };
  std::unique_ptr<A11yCheckBridge> a11yCheck;
  bool a11yWalked = false;
  bool a11yFailed = false;

  Impl() = default;
  Impl(const Impl&) = delete;
  Impl& operator=(const Impl&) = delete;

  // Also runs after a constructor that threw part-way, so every step checks what exists.
  ~Impl() {
    // First: no watch frame may start while the rest is torn down.
    SDL_RemoveEventWatch(&Impl::eventWatch, this);
    // No later iterate() saw it: report rather than drop it silently.
    if (watchError) logError(watchError, watchErrorSource, "");
    if (a11yCheck && ctx && ctx->accessibilityBridge() == a11yCheck.get()) ctx->setAccessibilityBridge(nullptr);
#if WB_SDL3_HAS_NATIVE
    // Before the Context and the windows: it removes its OS registrations. Its haptics and its
    // accessibility bridge first leave the Context, unless the app replaced them (then they are
    // the app's).
    if (nativePlatform && ctx && ctx->haptics() == &nativePlatform->haptics()) ctx->setHaptics(nullptr);
    if (nativePlatform && ctx && ctx->accessibilityBridge() &&
        ctx->accessibilityBridge() == nativePlatform->accessibility())
      ctx->setAccessibilityBridge(nullptr);
    nativeLink.reset();
    nativePlatform.reset();
#endif
    // ~Platform fires the window-destroying handler for its windows after the renderer is gone:
    // clear the handlers first so nothing reaches a destroyed renderer or Context.
    if (platform) {
      platform->setWindowCreatedHandler(nullptr);
      platform->setWindowDestroyingHandler(nullptr);
      platform->setCloseRequestHandler(nullptr);
    }
    themeFiles.clear();
    if (contextLink) contextLink->detach();
    ctx.reset();
    renderer.reset();  // lets go of its windows, which the Platform then destroys
    platform.reset();
    if (sdlUp) {
      if (hostScreenSaver) setScreenSaver(*hostScreenSaver);
      // Only what App initialized: a host that also uses SDL (audio, say) keeps its subsystems.
      SDL_QuitSubSystem(kAppSubsystems);
      // Child processes still alive (a language server's transport finishing on a detached
      // thread) lose their pipes first: SDL_Quit destroys what those are found through.
      if (SDL_WasInit(0) == 0) sdl3::detail::quitWithChildProcesses([] { SDL_Quit(); });
    }
  }

  static void setScreenSaver(bool allowed) {
    if (allowed) SDL_EnableScreenSaver();
    else SDL_DisableScreenSaver();
  }

  void init(AppOptions o) {
    if (envIs("WIDGETBOX_APP_HEADLESS", "1")) o.headless = true;
    bool initialized = false;
    // SDL's video init keeps the display on unless the hint allows sleep. The host's own value
    // stands; else the App's choice does, set only for the init, so a later App in this process
    // does not take it for the host's.
    const bool hostSaverHint = SDL_GetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER) != nullptr;
    if (SDL_WasInit(SDL_INIT_VIDEO) != 0) hostScreenSaver = SDL_ScreenSaverEnabled();
    // Those set below for as long as the App lives.
    ScopedHints hints{
#ifdef SDL_PLATFORM_ANDROID
        SDL_HINT_ANDROID_TRAP_BACK_BUTTON, SDL_HINT_ANDROID_ALLOW_RECREATE_ACTIVITY,
#endif
        SDL_HINT_IME_IMPLEMENTED_UI};
    // Under the child-process lock: a child released by an earlier App's quit may be destroyed
    // on another thread right now (see quitWithChildProcesses).
    sdl3::detail::initWithChildProcesses([&] {
#ifdef SDL_PLATFORM_ANDROID
      // Back arrives as SDLK_AC_BACK instead of going to the activity; systemBack() passes it on.
      SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
      // A re-created activity (a configuration change configChanges cannot list) keeps this main:
      // WidgetBoxActivity keeps SDL's thread, and the App re-binds the activity.
      SDL_SetHint(SDL_HINT_ANDROID_ALLOW_RECREATE_ACTIVITY, "1");
#endif
      // TextField draws the composition inline; the OS draws only the candidate list.
      SDL_SetHint(SDL_HINT_IME_IMPLEMENTED_UI, "composition");
      if (!hostSaverHint) SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, o.keepAwake ? "0" : "1");
      initialized = initSdl(o.headless);
      if (!hostSaverHint) SDL_ResetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER);
    });
    if (!initialized) throwSdlError();
    sdlUp = true;
    if (o.keepAwake || !hostSaverHint) setScreenSaver(!o.keepAwake);  // also when video was up already
    platform = std::make_unique<sdl3::Platform>();
    platform->setCreateHidden(true);  // detached windows are shown after their first frame
    // Before another thread can push: the App's watch applies the lifecycle events itself.
    platform->setManageLifecycle(false);
    ctx = std::make_unique<Context>();
    contextLink = std::make_shared<sdl3::detail::ContextLink>(*ctx);
    // Emitted once per texture, on its first failed reload only (later failures are silent).
    ctx->textureReloadFailed.connect([](TextureId id) {
      SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "wb::App: texture %u could not be reloaded; it is blank",
                  static_cast<unsigned>(id));
    });
    if (isMobilePlatform()) ctx->setInputFamily(InputFamily::Touch);  // phones start with touch
    // The platform is set only after the window exists, so the Window cannot keep its first size
    // within the limits itself: the size starts within them here, as the OS window will (the design
    // scale's first fit reads it). Phones ignore the limits.
    const WindowLimits mainLimits{o.minSize, o.maxSize, o.resizable};
    const Size mainSize = isMobilePlatform() ? o.size : sdl3::detail::withinLimits(o.size, mainLimits);
    main = &ctx->createWindow({.title = o.title, .size = mainSize, .clearBackground = true, .limits = mainLimits});
    mainId = main->id();
    if (o.designSize) {
      // Design-resolution scaling: now, and on every size change of the main window (the
      // window and the Context die together, so the slot never outlives what it uses).
      auto fit = [c = ctx.get(), design = *o.designSize, how = o.designFit](Size size) {
        if (size.w > 0.f && size.h > 0.f) c->setUserScale(fitScale(size, design, how));
      };
      fit(main->size());
      main->resized.connect(fit);
    }
    connectBack(*main);
    // Before the window, which may need flags for it.
    if (!o.headless) {
      renderer = o.renderer ? o.renderer() : detail::makeSdl3AppRenderer(o.gpuDebug);
      if (!renderer) throw std::runtime_error("wb::App: AppOptions::renderer made no renderer");
      sdl3::detail::PlatformAccess::setWindowFlags(*platform, renderer->windowFlags());
    }
    mainSdl = platform->openWindow(*main);
    if (!mainSdl) throwSdlError();
    ctx->setPlatform(platform.get());
    // Hidden still: SDL applies it at the show, before the first frame the user sees.
    if (o.windowState != WindowState::Normal) platform->setWindowState(mainId, o.windowState);
    vsync = o.vsync;
    pacer.setLimit(o.frameLimit);
    headless = o.headless;
    nativeFileDialogs = o.nativeFileDialogs && !o.headless;
    if (renderer) {
      renderer->open(mainId, mainSdl, o.vsync);
      renderer->claimWindow(mainId, mainSdl);
      ctx->setRenderer(&renderer->backend());
    }
    // A throw makes Platform::createWindow destroy the SDL window and Context roll back.
    platform->setWindowCreatedHandler([this](WindowId id, SDL_Window* s) {
      if (renderer) renderer->claimWindow(id, s);
      backPending.push_back(id);
      attachNative(id);
    });
    platform->setWindowDestroyingHandler([this](WindowId id, SDL_Window*) {
      detachNative(id);
      if (renderer) renderer->releaseWindow(id);
    });
    platform->setCloseRequestHandler([this](WindowId id) {
      if (id == mainId) {
        closeMain();
        return;
      }
      // A detached window: its close handler decides (Window::requestClose); without one it is
      // destroyed. An exception from the handler propagates out of iterate().
      for (Window* w : ctx->windows()) {
        if (w->id() == id) {
          if (!w->requestClose()) ctx->destroyWindow(*w);
          return;
        }
      }
    });
    ctx->setWakeHook(platform->wakeHook());
    wake = platform->wakeHook();
    // SDL reports dark or light everywhere (Platform::processEvent follows later changes).
    ctx->setSystemAppearance(sdl3::appearanceFromSdl(SDL_GetSystemTheme()));
    // Before initNative: the checking bridge holds the Context's slot, so the native one (which
    // is installed only into an empty slot) never runs beside it.
    if (envIs("WIDGETBOX_APP_A11Y_CHECK", "1")) {
      a11yCheck = std::make_unique<A11yCheckBridge>();
      ctx->setAccessibilityBridge(a11yCheck.get());
      // Without widgetbox::native, nothing else reports a reader; with it, initNative forces the
      // reader through the Platform as well, so no platform report clears it.
      ctx->setScreenReaderActive(true);
    }
    initNative();
    if (o.installText) detail::installDefaultText(*ctx);
    lastTicks = SDL_GetTicksNS();
    // Last: a watch frame may run as soon as the watch is added.
    // Safe only because the wake hook runs outside Context's post lock: no thread holds that
    // lock while it waits for SDL's watch-list lock, which a watch frame holds while it takes it.
    owner = SDL_GetCurrentThreadID();
    if (!SDL_AddEventWatch(&Impl::eventWatch, this))
      SDL_LogWarn(SDL_LOG_CATEGORY_VIDEO, "wb::App: SDL_AddEventWatch failed: %s", SDL_GetError());
    hints.keep();
  }

  // The native module: created after the Context, woken through the Platform's wake event (any
  // thread), read now and polled each iterate. Settings the OS does not push (Windows: text
  // size and animations) are re-read on focus gained and on foreground (NativeLink::processEvent,
  // applyLifecycle): one changed while the app keeps focus shows at the next focus or
  // foreground. No Windows message hook: WM_SETTINGCHANGE is sent straight to the window
  // procedure, so SDL's message hook never sees it.
  void initNative() {
#if WB_SDL3_HAS_NATIVE
    nativePlatform = std::make_unique<native::Platform>(*ctx);
    // WIDGETBOX_APP_A11Y_CHECK: the reader is forced on in the Platform's own state (effective =
    // reported || forced) before its first refresh() and poll(), so a platform's report of no
    // reader (macOS's refresh posts VoiceOver's flag, AT-SPI its status) never clears it. The
    // smoke mode is what the "ForTesting" hook exists for; no public API is added for it.
    if (a11yCheck) native::detail::forceScreenReaderForTesting(*nativePlatform, true);
    nativePlatform->setWake(platform->wakeHook());
    // Real haptics, unless the Context already has a backend. An app sets its own after the App
    // exists (setHaptics), which replaces this one.
    if (!ctx->haptics()) ctx->setHaptics(&nativePlatform->haptics());
    // The screen reader bridge (Android, iOS, Windows, macOS and Linux; null elsewhere), likewise
    // unless the Context already has one. It is the Platform's, so it outlives an activity
    // re-creation (re-attach).
    if (!ctx->accessibilityBridge())
      if (AccessibilityBridge* bridge = nativePlatform->accessibility()) ctx->setAccessibilityBridge(bridge);
    nativeLink = std::make_unique<sdl3::NativeLink>(*ctx, *platform, *nativePlatform);
    attachNative(mainId);
    nativePlatform->refresh();
    // Also applies a density this first poll took (Java's start reported it already).
    nativeLink->poll();
#endif
  }

  void refreshNative() {
#if WB_SDL3_HAS_NATIVE
    if (nativePlatform) nativePlatform->refresh();
#endif
  }

  void pollNative() {
#if WB_SDL3_HAS_NATIVE
    if (!nativeLink) return;
    // Also the Android re-attach after a re-creation, and the density as every window's display
    // scale (sdl3::NativeLink::poll).
    const sdl3::NativeLink::Polled r = nativeLink->poll();
    if (r.lifecycleMissed) {
      // A resume reached SDL's lifecycle queue before this host's next event pump and cancelled
      // the re-creation's pause: SDL sends no background or foreground for it. Applied here, in order, so the Context, the
      // renderer and the lifecycle handler see a re-creation the same way either way (the
      // renderer claims the window's new surface at its next frame: reclaimMovedSurfaces).
      SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "wb::App: the re-creation's pause was cancelled; "
                                                "applying background and foreground");
      for (const Lifecycle l : {Lifecycle::WillEnterBackground, Lifecycle::DidEnterBackground,
                                Lifecycle::WillEnterForeground, Lifecycle::DidEnterForeground})
        pendingLifecycle.push_back({l, SDL_GetTicksNS()});
      applyPending();
    }
    if (r.reattached) {
      reapplyAfterRecreation();
      activityRebound = true;
      ctx->requestRedraw();  // the next iterate must not block before its poll (lifecycleMissed)
    }
#endif
  }

  // Android: after an activity re-creation (WidgetBoxActivity keeps this main running) SDL's
  // activity is a new object, and the NativeLink has moved the native module's listeners to it.
  // The new activity starts without what the App had set on the old one.
  void reapplyAfterRecreation() {
#if WB_SDL3_HAS_NATIVE && defined(SDL_PLATFORM_ANDROID)
    // The new activity starts with the system bars shown; SDL still has the window fullscreen.
    if (main->isFullscreen()) platform->setWindowFullscreen(mainId, true);
    if (!SDL_ScreenSaverEnabled()) {  // likewise the flag that keeps the display on
      setScreenSaver(true);
      setScreenSaver(false);
    }
    if (orientation) nativePlatform->setOrientation(*orientation);
    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "wb::App: activity re-created");
#endif
  }

  void attachNative([[maybe_unused]] WindowId id) {
#if WB_SDL3_HAS_NATIVE
    if (nativeLink) nativeLink->attach(id);
#endif
  }

  void detachNative([[maybe_unused]] WindowId id) {
#if WB_SDL3_HAS_NATIVE
    if (nativeLink) nativeLink->detach(id);
#endif
  }

  // The Window owns the connection: it ends with the window, which never outlives the Impl.
  void connectBack(Window& w) {
    w.backRequested.connect([this, &w] {
      // A copy: the handler may replace itself through setBackHandler.
      const std::function<bool(Window&)> handler = backHandler;
      if (!handler || !handler(w)) detail::systemBack();
    });
  }

  // A pending id whose window is gone (rolled back or destroyed) is dropped.
  void connectPendingBack() {
    for (WindowId id : std::exchange(backPending, {}))
      for (Window* w : ctx->windows())
        if (w->id() == id) connectBack(*w);
  }

  // Closing the main window (its close request, or SDL_EVENT_QUIT on the desktop): its close
  // handler decides; without one the App quits with 0. SDL sends SDL_EVENT_QUIT right after the
  // close request of the last window, so the handler runs at most once per drain of the event
  // queue. After a quit was requested nothing more is asked.
  void closeMain() {
    if (quitRequested || mainClosedThisDrain) return;
    mainClosedThisDrain = true;
    for (Window* w : ctx->windows())
      if (w->id() == mainId) {
        if (!w->requestClose()) requestQuit(0);
        return;
      }
    requestQuit(0);
  }

  // The first quit wins: a later one never overwrites the exit code.
  void requestQuit(int code) {
    if (quitRequested) return;
    quitRequested = true;
    exitCode = code;
  }

  // The WIDGETBOX_APP_A11Y_CHECK walk at the end, once: the last state is walked too, the
  // outcome is logged and a failure sets the exit code to 3. The reader is marked active again
  // first, which builds the tree now if it was freed (with widgetbox::native the Platform's force
  // already keeps it active; without it nothing else clears it, so this is belt and braces).
  void walkAccessibility() {
    if (!a11yCheck || a11yWalked) return;
    a11yWalked = true;
    if (!ctx->accessibilityBridge()) ctx->setAccessibilityBridge(a11yCheck.get());
    ctx->setScreenReaderActive(true);
    if (AccessTree* tree = ctx->accessibilityTree()) {
      a11yCheck->check(*tree);
    } else {
      SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "wb::App: a11y: no accessibility tree to walk");
      a11yCheck->failures.emplace_back("no tree");
    }
    SDL_Log("wb::App: a11y check: up to %u nodes per walk, %u without a name or role",
            static_cast<unsigned>(a11yCheck->nodes), static_cast<unsigned>(a11yCheck->failures.size()));
    a11yFailed = !a11yCheck->failures.empty();
    if (a11yFailed) exitCode = 3;
  }

  bool anyWindowVisible() const {
    for (Window* w : ctx->windows()) {
      SDL_Window* s = platform->sdlWindow(w->id());
      if (!s) continue;
      // Windows not shown yet count: rendering their first frame is what shows them.
      if ((w->id() == mainId && !shown) || platform->isPendingShow(w->id())) return true;
      if (detail::countsAsVisible(SDL_GetWindowFlags(s))) return true;
    }
    return false;
  }

  // Runs inside SDL_PushEvent (or SDL_SendAppEvent) on whatever thread raised the event, holding
  // SDL's watch-list lock. It handles:
  //   - a live-resize expose on the owner thread while the App is idle (not in its own
  //     processEvent, update, render or show step, and not already in a watch frame): a frame;
  //   - the six lifecycle events (see app.hpp): applied at once on the owner thread while idle,
  //     otherwise deferred (pendingLifecycle on the owner thread, offThreadLifecycle elsewhere).
  //     Inside a frame the App is never idle for them, also not in the wait or poll of an iterate
  //     that a scene's callback runs.
  // Everything else is left to the loop. An exception is kept for the next iterate: it never
  // unwinds through SDL.
  static bool SDLCALL eventWatch(void* userdata, SDL_Event* e) {
    auto* self = static_cast<Impl*>(userdata);
    const std::optional<Lifecycle> lifecycle = detail::lifecycleOf(e->type);
    if (SDL_GetCurrentThreadID() != self->owner) {
      // First: off the owner thread it touches only `renderer` (set before the watch is added,
      // reset after it is removed; recreate keeps the object; setPaused may come from any thread),
      // lifecycleMutex/offThreadLifecycle and the wake hook.
      if (lifecycle) self->deferOffThread(*lifecycle);
      return true;
    }
    if (lifecycle) {
      self->lifecycleOnOwner(*lifecycle);
      return true;
    }
    if (!detail::isLiveResizeExpose(*e) || self->busy || self->inWatch) return true;
    ScopedFlag watching(self->inWatch, true);
    try {
      self->tellHandlers();  // the windows' resize handlers run
      self->platform->syncWindows(*self->ctx);
      self->frame(true);
    } catch (...) {
      self->keepWatchError("a live-resize frame");
    }
    return true;
  }

  // Keeps the first error for the next iterate; a later one is logged, not dropped silently.
  void keepWatchError(const char* source) {
    if (watchError) {
      logError(std::current_exception(), source, " (dropped: an earlier error is pending)");
      return;
    }
    watchError = std::current_exception();
    watchErrorSource = source;
  }

  static void logError(const std::exception_ptr& error, const char* source, const char* note) {
    try {
      std::rethrow_exception(error);
    } catch (const std::exception& ex) {
      SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "wb::App: %s threw: %s%s", source, ex.what(), note);
    } catch (...) {
      SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "wb::App: %s threw%s", source, note);
    }
  }

  // Any thread but the owner: the renderer is paused at once, the event waits for
  // the start of the next iterate, which the wake event starts.
  void deferOffThread(Lifecycle l) {
    if (l == Lifecycle::DidEnterBackground && renderer) renderer->setPaused(true);
    {
      std::lock_guard lock(lifecycleMutex);
      offThreadLifecycle.push_back({l, SDL_GetTicksNS()});
    }
    wake();
  }

  // The owner thread. Idle: applied before the watch returns (iOS: no GPU work after
  // DID_ENTER_BACKGROUND's watch), after every earlier deferred event (raised off the owner
  // thread, or deferred by a watch frame), so the events apply in the order they were raised.
  // Busy or in a watch frame (SDL pumped inside the App's own processing): only the pause now, and
  // the wait for the GPU, which may still have the frame before. The rest comes at the end of this
  // iterate (or at the start of the next one, outside iterate); the wake event makes a wait in
  // progress return. Inside a frame there is no wait either: that frame still submits.
  void lifecycleOnOwner(Lifecycle l) {
    const Raised raised{l, SDL_GetTicksNS()};
    const bool toBackground = l == Lifecycle::DidEnterBackground && renderer;
    if (toBackground) renderer->setPaused(true);
    // Queued also when it is applied now: the handler of an earlier event may run iterate(), which then
    // applies this one before it draws, and before what it pumps itself.
    takeOffThreadLifecycle();  // raised before
    pendingLifecycle.push_back(raised);
    if (busy || inWatch || rendering) {
      wake();
      if (toBackground && !rendering) renderer->waitForGpu();
      return;
    }
    bool wakes = false;
    for (const Raised& each : pendingLifecycle) wakes = wakes || detail::lifecycleWakes(each.what);
    {
      ScopedFlag watching(inWatch, true);  // an event raised by the lifecycle handler is deferred
      applyPending();
    }
    if (wakes || updateOwed) wake();
  }

  // Applies one event on the owner thread, then calls the lifecycle handler. Never throws: an exception
  // is kept for iterate (this also runs inside the watch).
  void applyLifecycle(const Raised& raised) {
    const Lifecycle l = raised.what;
    bool told = false, redraw = false;  // the handler was called, and as it was before
    std::optional<double> timer;
    try {
      switch (l) {
        case Lifecycle::DidEnterBackground:
          if (!backgroundSince) backgroundSince = raised.at;
          ctx->suspend();
          if (renderer) {
            renderer->setPaused(true);
            renderer->enterBackground();
          }
          break;
        case Lifecycle::WillEnterForeground:
          // Every path unpauses before resuming, also when the renderer throws: it is never left
          // paused while the Context runs, nor the App suspended in the foreground.
          leaveBackground(raised.at);
          if (renderer) {
            try {
              renderer->enterForeground();
            } catch (...) {
              keepWatchError("the renderer's return to the foreground");
            }
            renderer->setPaused(false);
          }
          ctx->resume();
          break;
        case Lifecycle::DidEnterForeground:
          ctx->requestRedraw();
          refreshNative();  // a setting may have changed while in the background
          break;
        case Lifecycle::Terminating: requestQuit(0); break;
        case Lifecycle::LowMemory: trimMemory(); break;
        case Lifecycle::WillEnterBackground:
        case Lifecycle::DeviceReset: break;  // notify only
      }
      // A copy: the handler may replace itself through setLifecycleHandler.
      if (const std::function<void(Lifecycle)> handler = lifecycleHandler) {
        tellTime(SDL_GetTicksNS());
        told = true;
        redraw = ctx->needsRedraw();
        timer = ctx->timeUntilNextTimer();
        handler(l);
      }
    } catch (...) {
      keepWatchError("the lifecycle handler");
    }
    if (l == Lifecycle::DidEnterBackground) {
      // The next update may be the one after the return: what was started up to here lives through that.
      detail::UpdateHook::done(*ctx);
    } else if (told) {
      // The loop may be in its wait: what the handler started needs an update now, and may be due sooner
      // than the wait would end.
      const std::optional<double> next = ctx->timeUntilNextTimer();
      if (detail::lifecycleWakes(l) || (ctx->needsRedraw() && !redraw) || (next && (!timer || *next < *timer)))
        updateOwed = true;
      else if (!updateOwed) detail::UpdateHook::done(*ctx);
    }
  }

  // The time in the background is not the update handler's: the part of it after its last call is
  // skipped. (The part before was given out already: both events can be applied late.)
  void leaveBackground(Uint64 at) {
    if (!backgroundSince) return;
    if (updatedTo) {
      const Uint64 from = std::max(*backgroundSince, *updatedTo);
      if (at > from) *updatedTo += at - from;
    }
    backgroundSince.reset();
  }

  // LowMemory: frees what can be rebuilt, before the lifecycle handler (which reads it via lastTrim()).
  // Only from applyLifecycle: never inside a frame's layout, paint or render (the events wait
  // while the App is busy, see lifecycleOnOwner).
  void trimMemory() {
    lastTrim = ctx->trimMemory();
    const MemoryTrimReport& r = lastTrim;
    const auto n = [](std::size_t v) { return static_cast<unsigned long long>(v); };
    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "wb::App: low memory, freed %llu bytes (text %llu, glyphs %llu, images %llu, renderer %llu)",
                n(r.total()), n(r.textLayoutBytes), n(r.glyphBytes), n(r.imagePixelBytes), n(r.rendererBytes));
  }

  // Applies the deferred events in order, also any a handler defers meanwhile. Nothing inside a frame:
  // the outer iterate or the next one does.
  void applyPending() {
    if (rendering) return;
    while (!pendingLifecycle.empty()) {
      const Raised raised = pendingLifecycle.front();
      pendingLifecycle.pop_front();
      applyLifecycle(raised);
    }
  }

  void takeOffThreadLifecycle() {
    std::vector<Raised> raised;
    {
      std::lock_guard lock(lifecycleMutex);
      raised.swap(offThreadLifecycle);
    }
    pendingLifecycle.insert(pendingLifecycle.end(), raised.begin(), raised.end());
  }

  void rethrowWatchError() {
    if (auto e = std::exchange(watchError, nullptr)) std::rethrow_exception(e);
  }

  // Whether a continuous App asks for a frame now (App::setContinuous). In every other state the
  // loop waits as for a still UI, so it never spins where no frame can show.
  bool drawsContinuously() const {
    return continuous && !quitRequested && !backgroundSince && !ctx->suspended() &&
           !(renderer && renderer->paused()) && anyWindowVisible();
  }

  // The event filter's answer for a drained event: whether the UI must not see it. When the filter
  // throws the UI gets the event, the drain goes on, and iterate rethrows after it. `strings` holds
  // the event's until the UI has it.
  bool keptByFilter(SDL_Event& e, EventStrings& strings) {
    if (!eventFilter || e.type == platform->wakeEventType()) return false;
    strings.own(e);
    const auto filter = eventFilter;
    bool kept = false;
    try {
      kept = (*filter)(e) && detail::filterMayKeep(e);
    } catch (...) {
      keepWatchError("the event filter");
    }
    tellHandlers();  // again, for the UI's handlers: the filter may have taken long, or run an iterate
    return kept;
  }

  bool iterate(bool mayBlock) {
    ScopedFlag busyGuard(busy, true);
    rethrowWatchError();
    takeOffThreadLifecycle();
    applyPending();
    {
      const bool owed = updateOwed;
      tellHandlers();  // the windows' resize handlers run
      if (!platform->syncWindows(*ctx) && !owed) {
        updateOwed = false;
        detail::UpdateHook::done(*ctx);
      }
    }
    if (drawsContinuously()) ctx->requestRedraw();
    if (mayBlock && !quitRequested) {  // a requested quit never blocks
      const double now = nowSeconds();
      std::optional<double> next = detail::capWait(ctx->timeUntilNextTimer(), deviceLossRetryAt, now);
      next = detail::capWait(next, retryMissed(now), now);
      int timeout = updateOwed ? 0 : pacer.waitMs(ctx->needsRedraw(), anyWindowVisible(), next, now);
      if (timeout >= 0) timeout = std::max(timeout, pacer.retryMs(now));
      // Null event: the wait never consumes the event (the wake event must reach processEvent).
      if (timeout != 0) {
        ScopedFlag idle(busy, false);  // a modal resize loop may run in here
        SDL_WaitEventTimeout(nullptr, timeout);
      }
    }
    // A watch frame that threw in the wait or a poll is rethrown only once the queue is drained:
    // never with an event dequeued but unprocessed (a lost wake event would stall every later
    // post, a lost SDL_EVENT_QUIT the exit).
    SDL_Event e;
    mainClosedThisDrain = false;
    for (;;) {
      bool got;
      {
        ScopedFlag idle(busy, false);  // and in here
        got = SDL_PollEvent(&e);
      }
      if (!got) break;
      // The watch applied it: only a push (tests) queues a copy, which must not apply twice.
      if (detail::lifecycleOf(e.type)) continue;
      tellHandlers();  // for each: a poll or a handler may take long, or draw a frame
      EventStrings strings;
      if (e.type == SDL_EVENT_QUIT) {
        // On a phone the OS ends the app (the activity is finishing): no handler can keep it.
        if (isMobilePlatform()) requestQuit(0);
        else closeMain();
      } else if (keptByFilter(e, strings)) {
        // From NativeLink too, which acts on settings events only: those cannot be kept.
        platform->noteKeptInput(*ctx, e);
        continue;
      }
      platform->processEvent(*ctx, e);
#if WB_SDL3_HAS_NATIVE
      // Re-reads the native settings on the events that call for it (the foreground's refresh is
      // applyLifecycle's: lifecycle events do not reach here).
      if (nativeLink) nativeLink->processEvent(e);
#endif
    }
    rethrowWatchError();
    // After the events, before update: what the OS reported (on any thread) reaches the Context.
    // Right after an activity re-creation SDL has not yet taken the pause the old activity sent
    // (WidgetBoxActivity queued it again for the new activity): no frame until the next pump,
    // which pauses the renderer until the new surface is up. Only `reattached` decides: it can
    // come without `any` (NativeLink::Polled).
    // Changed settings and a screen reader's actions call handlers. So does frame(): an iterate inside its
    // update handler finds updateOwed, and leaves the announcement to this one.
    tellHandlers();
    pollNative();
    if (!std::exchange(activityRebound, false)) {
      try {
        frame(false);
      } catch (...) {
        // A scene that throws in every frame, perhaps because the device is lost, must not keep the
        // device from being made again. Its exception is the one that leaves; this step's own (it
        // gave up) leaves the next iterate.
        try {
          stepDeviceLoss();
        } catch (...) {
          keepWatchError("the device's recovery");
        }
        throw;
      }
    }
    applyPending();  // raised during this iterate's processing
    stepDeviceLoss();
    rethrowWatchError();
    if (quitRequested) walkAccessibility();
    return !quitRequested;
  }

  // For a window on the screen that did not get the last frame (AppRenderer::missedFrames): asks for
  // another once it is due, else returns when that is.
  std::optional<double> retryMissed(double now) {
    if (!renderer || ctx->suspended()) return std::nullopt;
    const std::uint32_t missed = renderer->missedFrames();
    if (missed == 0) return std::nullopt;
    const double due = lastPresent + detail::FramePacer::retryDelay(missed);
    if (now < due) return due;
    ctx->requestRedraw();
    return std::nullopt;
  }

  // Every iterate, not only after a render: a failed re-creation is retried while the UI idles.
  // After applyPending, so a background raised during this iterate is seen first (after a frame that
  // threw it is still pending, and the renderer paused, which ends the step as well). An iterate inside
  // a frame leaves it to the outer one: nothing can be made again there.
  void stepDeviceLoss() {
    if (!renderer || rendering) return;
    const ScopedFlag recreating(rendering, true);
    const double now = nowSeconds();
    detail::AppDeviceLossHost host(*ctx, *renderer, [this] {
      const ScopedFlag made(rendering, false);  // the handler comes after it
      applyLifecycle({Lifecycle::DeviceReset, SDL_GetTicksNS()});
    });
    const std::optional<double> wait = detail::stepDeviceLoss(deviceLoss, host, lastFrameFailures, now);
    deviceLossRetryAt = wait ? std::optional<double>(now + *wait) : std::nullopt;
  }

  // The game's step, up to `now`. The time is given out before the call, so none is lost or counted
  // twice when the handler throws or is replaced.
  void callUpdateHandler(Uint64 now) {
    if (!updateHandler || backgroundSince) return;
    const auto handler = updateHandler;
    const double dt = updatedTo ? static_cast<double>(now - *updatedTo) / 1e9 : 0;
    updatedTo = now;
    (*handler)(dt);
  }

  // Before what runs ahead of a frame's Context::update (the handlers): the time that update will
  // bring, so that an animation started there does not count as one that lived through it.
  double tellTime(Uint64 now) {
    // An iterate inside the update handler may have given the Context the time up to later than `now`.
    const double dt = now > lastTicks ? static_cast<double>(now - lastTicks) / 1e9 : 0;
    detail::UpdateHook::announce(*ctx, dt);
    return dt;
  }

  // The same for the handlers that run before frame(): the update must then come before the loop waits.
  void tellHandlers() {
    updateOwed = true;
    tellTime(SDL_GetTicksNS());
  }

  // Right after Context::render(), for the frame of `now`: without a window that shows it nothing
  // holds the next one back.
  void present(double now) {
    if (!renderer) return;
    try {
      if (!renderer->present()) pacer.onMissed(now);
    } catch (...) {
      pacer.onMissed(now);
      lastPresent = nowSeconds();
      throw;
    }
    lastPresent = nowSeconds();
  }

  void renderAndPresent(double now) {
    // One inside another (a scene's callback runs iterate()) takes the redraw request but reaches no
    // window: what changed for it comes in a frame after the outer one.
    frameInFrame = rendering;
    const auto follow = [this] {
      if (!rendering && frameInFrame) ctx->requestRedraw();
    };
    try {
      renderAndPresentOnce(now);
    } catch (...) {
      follow();
      throw;
    }
    follow();
  }

  void renderAndPresentOnce(double now) {
    const ScopedFlag inFrame(rendering, true);
    try {
      ctx->render();
    } catch (...) {  // a Scene's callback, say: a window may have got the frame all the same
      try {
        present(now);
      } catch (...) {
        logError(std::current_exception(), "the renderer", " (dropped: the frame threw already)");
      }
      throw;
    }
    present(now);
  }

  // Loop steps 4-5 (see app.hpp), shared by iterate and the live-resize watch. forceRedraw
  // requests a frame first, and ignores the frame limit: the watch always draws the new size.
  void frame(bool forceRedraw) {
    if (forceRedraw) ctx->requestRedraw();
    const Uint64 now = SDL_GetTicksNS();
    try {
      tellTime(now);
      try {
        callUpdateHandler(now);
      } catch (...) {
        updateOwed = true;  // with this step's time, as lastTicks stays
        throw;
      }
      const double dt = tellTime(now);
      lastTicks = std::max(lastTicks, now);
      connectPendingBack();  // before update routes the drained events
      struct Done {
        Context& ctx;
        ~Done() { detail::UpdateHook::done(ctx); }
      } done{*ctx};
      ctx->update(dt);
    } catch (...) {
      pacer.onFailedStep(static_cast<double>(now) / 1e9);
      throw;
    }
    updateOwed = false;
    pacer.onStep();
    // Windows created during update (jobs, timers, handlers) get the display's scale and size
    // before their first frame. Layout only runs in update(), so a change here is laid out and
    // drawn again in the next frame.
    const bool resynced = platform->syncWindows(*ctx);
    if (ctx->needsRedraw() && ctx->suspended()) {
      // Frames count only while not suspended: no show step, no count, no first-frame log.
      // render() then paints and draws nothing; it only clears the request, so a suspended loop
      // does not spin (resume() requests a new frame).
      ctx->render();
      return;
    }
    // Not due yet under the frame limit: the request stays, and the loop's wait ends when it is.
    const double nowS = static_cast<double>(now) / 1e9;
    retryMissed(nowS);
    if (rendering && !pendingLifecycle.empty()) {
      // In a scene's callback, with events that wait for the outer frame's end: no further frame before
      // they are applied. The request stays, and a loop in the callback does not spin on it.
      pacer.onMissed(nowS);
      return;
    }
    if (ctx->needsRedraw() && (forceRedraw || pacer.due(nowS))) {
      pacer.onFrame(nowS);
      renderAndPresent(nowS);
      if (resynced) ctx->requestRedraw();
      ++frames;
      bool showed = platform->showPendingWindows();
      if (!shown) {
        // Never touch a main window that was destroyed (unsupported, but not a crash).
        if (platform->sdlWindow(mainId) == mainSdl) SDL_ShowWindow(mainSdl);
        shown = true;
        showed = true;
      }
      // A hidden window has no swapchain image (the acquire returns null at once, on Wayland
      // and X11), so the renderer skipped it in that frame: draw the first visible one now
      // rather than relying on the platform to send an expose after the show.
      // The frame limit does not hold it back (the window would stay blank).
      if (showed && renderer) {
        ctx->requestRedraw();
        pacer.reset();
      }
      if (!loggedFirstFrame) {
        loggedFirstFrame = true;
        int pw = 0, ph = 0;
        if (platform->sdlWindow(mainId) == mainSdl) SDL_GetWindowSizeInPixels(mainSdl, &pw, &ph);
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "wb::App: first frame %dx%d px", pw, ph);
      }
    }
  }
};

App::App(std::string title, Size size) : App(AppOptions{.title = std::move(title), .size = size}) {}

App::App(AppOptions options) : impl_(std::make_unique<Impl>()) { impl_->init(std::move(options)); }

App::~App() = default;

Context& App::context() { return *impl_->ctx; }
Window& App::window() { return *impl_->main; }

int App::run() {
  if (const char* n = SDL_getenv("WIDGETBOX_APP_SMOKE_ITERATIONS"); n && *n) {
    const int count = SDL_atoi(n);
    for (int i = 0; i < count; ++i)
      if (!iterate(false)) break;
    impl_->walkAccessibility();
    return impl_->a11yFailed ? 3 : 0;
  }
  while (iterate(true)) {
  }
  return impl_->exitCode;
}

bool App::iterate(bool mayBlock) { return impl_->iterate(mayBlock); }

void App::quit(int exitCode) { impl_->requestQuit(exitCode); }

void App::setVsync(bool on) {
  impl_->vsync = on;
  if (impl_->renderer) impl_->renderer->setVsync(on);
}
bool App::vsync() const { return impl_->renderer ? impl_->renderer->vsync() : impl_->vsync; }

void App::setFrameLimit(double fps) { impl_->pacer.setLimit(fps); }
double App::frameLimit() const { return impl_->pacer.limit(); }

App& App::setContinuous(bool on) {
  // The wake: called from inside the loop's wait (the lifecycle handler, a main-thread callback)
  // nothing else would end it.
  if (on && !impl_->continuous) impl_->wake();
  impl_->continuous = on;
  return *this;
}
bool App::continuous() const { return impl_->continuous; }

App& App::setUpdateHandler(std::function<void(double dt)> handler) {
  if (!handler || !impl_->updateHandler) impl_->updatedTo.reset();  // a first handler starts at 0
  impl_->updateHandler =
      handler ? std::make_shared<std::function<void(double)>>(std::move(handler)) : nullptr;
  return *this;
}

App& App::setEventFilter(std::function<bool(const SDL_Event&)> filter) {
  impl_->eventFilter =
      filter ? std::make_shared<std::function<bool(const SDL_Event&)>>(std::move(filter)) : nullptr;
  return *this;
}

bool App::suspended() const { return impl_->backgroundSince.has_value(); }

void App::setKeepAwake(bool on) { Impl::setScreenSaver(!on); }
bool App::keepAwake() const { return !SDL_ScreenSaverEnabled(); }

void App::setOrientation(ScreenOrientation o) {
  if (!mobile()) return;
  impl_->orientation = o;
  // SDL reads the hint when it creates a window, and on iOS each time UIKit asks; the native
  // module sets Android's activity and has UIKit ask again.
  SDL_SetHint(SDL_HINT_ORIENTATIONS, detail::orientationHint(o));
#if WB_SDL3_HAS_NATIVE
  if (impl_->nativePlatform) impl_->nativePlatform->setOrientation(o);
#endif
}

App& App::setBackHandler(std::function<bool(Window&)> handler) {
  impl_->backHandler = std::move(handler);
  return *this;
}

App& App::setLifecycleHandler(std::function<void(Lifecycle)> handler) {
  impl_->lifecycleHandler = std::move(handler);
  return *this;
}

bool App::mobile() const { return isMobilePlatform(); }

bool App::supportsMultipleWindows() const { return impl_->platform->supportsMultipleWindows(); }

namespace {

void logThemeDiagnostic(const ThemeDiagnostic& d) {
  const std::string text = d.format();
  if (d.severity == ThemeDiagnostic::Severity::Error)
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s", text.c_str());
  else
    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "%s", text.c_str());
}

}  // namespace

ThemeFile& App::loadTheme(std::string path, ThemeFileOptions options) {
  if (!options.read)
    options.read = [cap = options.maxFileBytes](const std::string& p) { return sdl3::readFile(p, cap); };
  if (!options.loadFont) {
    // A message becomes a Warning in the diagnostics, which the onDiagnostics below logs.
    options.loadFont = [ctx = impl_->ctx.get()](const ThemeFontRef& font, std::span<const std::byte> data) {
      return detail::addThemeFont(*ctx, font, data);
    };
  }
  // Always logged first, so the log shows every problem even when the app handles them too.
  options.onDiagnostics = [user = std::move(options.onDiagnostics)](std::span<const ThemeDiagnostic> diagnostics) {
    for (const ThemeDiagnostic& d : diagnostics) logThemeDiagnostic(d);
    if (user) user(diagnostics);
  };
  if (mobile()) options.watch = false;  // phones: no hot reload
  auto file = std::make_unique<ThemeFile>(*impl_->ctx, std::move(path), std::move(options));
  ThemeFile& ref = *file;
  impl_->themeFiles.push_back(std::move(file));
  impl_->ctx->setTheme(ref.theme());
  return ref;
}

bool App::unloadTheme(ThemeFile& file) {
  auto& files = impl_->themeFiles;
  const auto it = std::find_if(files.begin(), files.end(), [&](const auto& f) { return f.get() == &file; });
  if (it == files.end()) return false;
  Context& ctx = *impl_->ctx;
  // Following the file's theme (by App::followSystemAppearance or the Context's own): stop, so
  // no later flip switches to it.
  if (ctx.followsTheme(file.theme().get())) ctx.stopFollowingSystemAppearance();
  // Before the textures go, the current theme is replaced (every widget re-resolves at once):
  // by the followed theme while a following goes on (one this file is not part of, with the
  // appearance Unknown), which keeps following; else by the default.
  if (&ctx.theme() == file.theme().get()) {
    if (ctx.followsSystemAppearance())
      detail::FollowedThemeHook::apply(ctx);
    else
      ctx.setTheme(nullptr);
  }
  const std::unique_ptr<ThemeFile> owned = std::move(*it);
  files.erase(it);
  return true;
}

void App::followSystemAppearance(ThemeFile& dark, ThemeFile& light, float transitionSeconds) {
  impl_->ctx->followSystemAppearance({dark.theme(), light.theme(), transitionSeconds});
}

sdl3::Platform& App::platform() { return *impl_->platform; }

std::shared_ptr<wb::FileSystem> App::fileSystem() {
  if (!impl_->fileSystem) {
    auto fs = std::make_shared<sdl3::FileSystem>();
    fs->setContextLink(impl_->contextLink);
    if (impl_->headless) fs->forbidNativeDialogs();
    fs->setNativeDialogs(impl_->nativeFileDialogs);
    impl_->fileSystem = std::move(fs);
  }
  return impl_->fileSystem;
}

std::shared_ptr<wb::ProcessLauncher> App::processLauncher() {
  if (!impl_->processLauncher) impl_->processLauncher = std::make_shared<sdl3::ProcessLauncher>();
  return impl_->processLauncher;
}

sdl3::Renderer* App::renderer() {
  return impl_->renderer ? detail::sdl3RendererOf(*impl_->renderer) : nullptr;
}
std::uint64_t App::frameCount() const { return impl_->frames; }

MemoryTrimReport App::lastTrim() const { return impl_->lastTrim; }

std::shared_ptr<sdl3::detail::ContextLink> detail::AppAccess::contextLink(App& app) { return app.impl_->contextLink; }

void detail::AppAccess::setRenderer(App& app, std::unique_ptr<AppRenderer> renderer) {
  app.impl_->renderer = std::move(renderer);
  app.impl_->ctx->setRenderer(&app.impl_->renderer->backend());
}

detail::AppRenderer* detail::AppAccess::renderer(App& app) { return app.impl_->renderer.get(); }

native::Platform* detail::AppAccess::nativePlatform([[maybe_unused]] App& app) {
#if WB_SDL3_HAS_NATIVE
  return app.impl_->nativePlatform.get();
#else
  return nullptr;
#endif
}

}  // namespace wb
