#include <widgetbox/app.hpp>

#include <climits>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <utility>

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

  Impl() = default;
  Impl(const Impl&) = delete;
  Impl& operator=(const Impl&) = delete;

  // Also runs after a constructor that threw part-way, so every step checks what exists.
  ~Impl() {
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
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) throwSdlError();
    sdlUp = true;
    platform = std::make_unique<sdl3::Platform>();
    platform->createHidden = true;  // detached windows are shown after their first frame
    ctx = std::make_unique<Context>();
    main = &ctx->createWindow({.title = o.title, .size = o.size, .clearBackground = true});
    mainId = main->id();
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

  bool iterate(bool mayBlock) {
    platform->syncWindows(*ctx);
    if (mayBlock && !quitRequested) {  // a requested quit never blocks
      const int timeout = waitTimeoutMs(ctx->needsRedraw(), anyWindowVisible(), ctx->timeUntilNextTimer());
      // Null event: the wait never consumes the event (the wake event must reach processEvent).
      if (timeout != 0) SDL_WaitEventTimeout(nullptr, timeout);
    }
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
      if (e.type == SDL_EVENT_QUIT) requestQuit(0);
      platform->processEvent(*ctx, e);
    }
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
    }
    return !quitRequested;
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

sdl3::Platform& App::platform() { return *impl_->platform; }
sdl3::Renderer* App::renderer() { return impl_->renderer.get(); }
std::uint64_t App::frameCount() const { return impl_->frames; }

}  // namespace wb
