#include <widgetbox/app.hpp>

#include <climits>
#include <cmath>
#include <cstring>
#include <exception>
#include <stdexcept>
#include <utility>
#include <vector>

#include <widgetbox/sdl3.hpp>

#include "app_detail.hpp"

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

namespace {

bool envIs(const char* name, const char* value) {
  const char* v = SDL_getenv(name);
  return v && std::strcmp(v, value) == 0;
}

[[noreturn]] void throwSdlError() { throw std::runtime_error(SDL_GetError()); }

// Sets `flag` to `value` for the guard's scope, then back to !value, even on a throw.
class ScopedFlag {
public:
  ScopedFlag(bool& flag, bool value) : flag_(flag), value_(value) { flag_ = value_; }
  ~ScopedFlag() { flag_ = !value_; }
  ScopedFlag(const ScopedFlag&) = delete;
  ScopedFlag& operator=(const ScopedFlag&) = delete;

private:
  bool& flag_;
  bool value_;
};

}  // namespace

struct App::Impl {
  bool sdlUp = false;
  std::unique_ptr<sdl3::Platform> platform;
  std::unique_ptr<sdl3::Renderer> renderer;
  std::unique_ptr<Context> ctx;
  Window* main = nullptr;
  WindowId mainId{};
  SDL_Window* mainSdl = nullptr;
  bool shown = false;  // the main window has been shown once (it is created hidden)
  bool quitRequested = false;
  int exitCode = 0;
  std::uint64_t frames = 0;
  Uint64 lastTicks = 0;
  // Live-resize watch state. owner is written before the watch is added; busy, inWatch and
  // watchError are only touched on the owner thread.
  SDL_ThreadID owner = 0;
  bool busy = false;     // inside iterate, except in its SDL wait and polls
  bool inWatch = false;  // inside a watch frame
  std::exception_ptr watchError;  // thrown by a watch frame, rethrown by the next iterate
  std::function<bool()> backHandler;
  // OS windows created since the last frame: onWindowCreated fires before Context registers the
  // Window, so their backRequested is connected at the start of the next frame.
  std::vector<WindowId> backPending;
  bool loggedFirstFrame = false;

  Impl() = default;
  Impl(const Impl&) = delete;
  Impl& operator=(const Impl&) = delete;

  // Also runs after a constructor that threw part-way, so every step checks what exists.
  ~Impl() {
    // First: no watch frame may start while the rest is torn down.
    SDL_RemoveEventWatch(&Impl::liveResizeWatch, this);
    if (watchError) {
      // No later iterate() saw it: report rather than drop it silently.
      try {
        std::rethrow_exception(watchError);
      } catch (const std::exception& ex) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "wb::App: a live-resize frame threw: %s", ex.what());
      } catch (...) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "wb::App: a live-resize frame threw");
      }
    }
    // ~Platform fires onWindowDestroying for its windows after the renderer is gone: clear the
    // callbacks first so nothing reaches a destroyed renderer or Context.
    if (platform) {
      platform->onWindowCreated = nullptr;
      platform->onWindowDestroying = nullptr;
      platform->onCloseRequested = nullptr;
    }
    ctx.reset();
    renderer.reset();
    platform.reset();
    if (sdlUp) {
      // Only what App initialized: a host that also uses SDL (audio, say) keeps its subsystems.
      SDL_QuitSubSystem(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD);
      if (SDL_WasInit(0) == 0) SDL_Quit();
    }
  }

  void init(AppOptions o) {
    if (envIs("WIDGETBOX_APP_HEADLESS", "1")) o.headless = true;
#ifdef SDL_PLATFORM_ANDROID
    // Back arrives as SDLK_AC_BACK instead of finishing the activity; systemBack() finishes it.
    SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
#endif
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) throwSdlError();
    sdlUp = true;
    platform = std::make_unique<sdl3::Platform>();
    platform->createHidden = true;  // detached windows are shown after their first frame
    ctx = std::make_unique<Context>();
    main = &ctx->createWindow({.title = o.title, .size = o.size, .clearBackground = true});
    mainId = main->id();
    connectBack(*main);
    mainSdl = platform->openWindow(*main);
    if (!mainSdl) throwSdlError();
    ctx->setPlatform(platform.get());
    if (!o.headless) {
      renderer = sdl3::Renderer::createOwning({.debug = o.gpuDebug});
      if (!renderer) throwSdlError();
      if (!renderer->claimWindow(mainId, mainSdl)) throwSdlError();
      ctx->setRenderer(renderer.get());
    }
    // A throw makes Platform::createWindow destroy the SDL window and Context roll back.
    platform->onWindowCreated = [this](WindowId id, SDL_Window* s) {
      if (renderer && !renderer->claimWindow(id, s)) throwSdlError();
      backPending.push_back(id);
    };
    platform->onWindowDestroying = [this](WindowId id, SDL_Window*) {
      if (renderer) renderer->releaseWindow(id);
    };
    platform->onCloseRequested = [this](WindowId id) {
      if (id == mainId) {
        requestQuit(0);
        return;
      }
      for (Window* w : ctx->windows()) {
        if (w->id() == id) {
          ctx->destroyWindow(*w);
          return;
        }
      }
    };
    ctx->setWakeHook(platform->wakeHook());
    if (o.installText) detail::installDefaultText(*ctx);
    lastTicks = SDL_GetTicksNS();
    // Last: a watch frame may run as soon as the watch is added.
    // Safe only because the wake hook runs outside Context's post lock: no thread holds that
    // lock while it waits for SDL's watch-list lock, which a watch frame holds while it takes it.
    owner = SDL_GetCurrentThreadID();
    if (!SDL_AddEventWatch(&Impl::liveResizeWatch, this))
      SDL_LogWarn(SDL_LOG_CATEGORY_VIDEO, "wb::App: SDL_AddEventWatch failed: %s", SDL_GetError());
  }

  // The Window owns the connection: it ends with the window, which never outlives the Impl.
  void connectBack(Window& w) {
    w.backRequested.connect([this] {
      // A copy: the handler may replace itself through onBack.
      const std::function<bool()> handler = backHandler;
      if (!handler || !handler()) detail::systemBack();
    });
  }

  // A pending id whose window is gone (rolled back or destroyed) is dropped.
  void connectPendingBack() {
    for (WindowId id : std::exchange(backPending, {}))
      for (Window* w : ctx->windows())
        if (w->id() == id) connectBack(*w);
  }

  // The first quit wins: a later one never overwrites the exit code.
  void requestQuit(int code) {
    if (quitRequested) return;
    quitRequested = true;
    exitCode = code;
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

  // Runs inside SDL_PushEvent on whatever thread pushed, holding SDL's watch-list lock. Acts
  // only for a live-resize expose on the owner thread while the App is idle (not in its own
  // processEvent, update, render or show step, and not already in a watch frame); otherwise it
  // touches nothing. An exception is kept for the next iterate: it never unwinds through SDL.
  static bool SDLCALL liveResizeWatch(void* userdata, SDL_Event* e) {
    auto* self = static_cast<Impl*>(userdata);
    if (SDL_GetCurrentThreadID() != self->owner) return true;  // first: never read App state
    if (!detail::isLiveResizeExpose(*e) || self->busy || self->inWatch) return true;
    ScopedFlag watching(self->inWatch, true);
    try {
      self->platform->syncWindows(*self->ctx);
      self->frame(true);
    } catch (...) {
      if (!self->watchError) self->watchError = std::current_exception();
    }
    return true;
  }

  void rethrowWatchError() {
    if (auto e = std::exchange(watchError, nullptr)) std::rethrow_exception(e);
  }

  bool iterate(bool mayBlock) {
    ScopedFlag busyGuard(busy, true);
    rethrowWatchError();
    platform->syncWindows(*ctx);
    if (mayBlock && !quitRequested) {  // a requested quit never blocks
      const int timeout = waitTimeoutMs(ctx->needsRedraw(), anyWindowVisible(), ctx->timeUntilNextTimer());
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
    for (;;) {
      bool got;
      {
        ScopedFlag idle(busy, false);  // and in here
        got = SDL_PollEvent(&e);
      }
      if (!got) break;
      if (e.type == SDL_EVENT_QUIT) requestQuit(0);
      platform->processEvent(*ctx, e);
    }
    rethrowWatchError();
    frame(false);
    return !quitRequested;
  }

  // Loop steps 4-5 (see app.hpp), shared by iterate and the live-resize watch. forceRedraw
  // requests a frame first: the watch always draws the new size.
  void frame(bool forceRedraw) {
    if (forceRedraw) ctx->requestRedraw();
    connectPendingBack();  // before update routes the drained events
    const Uint64 now = SDL_GetTicksNS();
    const double dt = static_cast<double>(now - lastTicks) / 1e9;
    lastTicks = now;
    ctx->update(dt);
    // Windows created during update (jobs, timers, handlers) get the display's scale and size
    // before their first frame. Layout only runs in update(), so a change here is laid out and
    // drawn again in the next frame.
    const bool resynced = platform->syncWindows(*ctx);
    if (ctx->needsRedraw()) {
      ctx->render();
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
      if (showed && renderer) ctx->requestRedraw();
      if (!loggedFirstFrame && !ctx->suspended()) {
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
    return 0;
  }
  while (iterate(true)) {
  }
  return impl_->exitCode;
}

bool App::iterate(bool mayBlock) { return impl_->iterate(mayBlock); }

void App::quit(int exitCode) { impl_->requestQuit(exitCode); }

void App::onBack(std::function<bool()> handler) { impl_->backHandler = std::move(handler); }

bool App::mobile() const {
  const char* p = SDL_GetPlatform();
  return p && (std::strcmp(p, "Android") == 0 || std::strcmp(p, "iOS") == 0);
}

bool App::supportsMultipleWindows() const { return impl_->platform->supportsMultipleWindows(); }

sdl3::Platform& App::platform() { return *impl_->platform; }
sdl3::Renderer* App::renderer() { return impl_->renderer.get(); }
std::uint64_t App::frameCount() const { return impl_->frames; }

}  // namespace wb
