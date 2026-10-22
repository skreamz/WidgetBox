// Embedded: a host that owns its SDL window, its SDL_GPUDevice and its main loop, and embeds
// WidgetBox with the borrowing renderer. The host renders a scene texture that a widget shows,
// clears every window to its own background and lets WidgetBox draw over it in the same command
// buffer. See docs/guides/embedding-sdl3.md.
//
// WIDGETBOX_EMBEDDED_SMOKE_ITERATIONS=N runs N frames, presses "Tear off" on frame 1 and exits.
// Under the offscreen video driver no window can be claimed, so smoke mode draws each window into
// an offscreen texture instead, on the same real device.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <memory>
#include <stdexcept>

#include <SDL3/SDL.h>
#include <widgetbox/painter.hpp>
#include <widgetbox/sdl3.hpp>
#include <widgetbox/widgets.hpp>
#if WB_SDL3_HAS_TEXT
#include <widgetbox/text.hpp>
#endif

namespace {

constexpr SDL_FColor kHostBackground{0.08f, 0.09f, 0.11f, 1};
constexpr SDL_GPUTextureFormat kRgba8 = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
constexpr Uint32 kOffscreenW = 960, kOffscreenH = 640, kSceneSize = 256;

// What the host keeps per WidgetBox window: claimed for a swapchain, or (smoke mode only) drawn
// into an offscreen texture of its own.
struct HostWindow {
  SDL_Window* window = nullptr;
  bool claimed = false;
  SDL_GPUTexture* offscreen = nullptr;
};

SDL_GPUTexture* makeTexture(SDL_GPUDevice* device, Uint32 w, Uint32 h) {
  SDL_GPUTextureCreateInfo ti{};
  ti.type = SDL_GPU_TEXTURETYPE_2D;
  ti.format = kRgba8;
  ti.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
  ti.width = w;
  ti.height = h;
  ti.layer_count_or_depth = 1;
  ti.num_levels = 1;
  return SDL_CreateGPUTexture(device, &ti);
}

// Claims `window` on the host's device. In smoke mode a failed claim gives it an offscreen target.
HostWindow attachToDevice(SDL_GPUDevice* device, SDL_Window* window, bool smoke) {
  HostWindow hw{.window = window};
  hw.claimed = SDL_ClaimWindowForGPUDevice(device, window);
  if (!hw.claimed && smoke) hw.offscreen = makeTexture(device, kOffscreenW, kOffscreenH);
  if (!hw.claimed && !hw.offscreen) throw std::runtime_error(SDL_GetError());
  return hw;
}

// One host render pass that only clears `target`.
void clearPass(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* target, SDL_FColor color) {
  SDL_GPUColorTargetInfo info{};
  info.texture = target;
  info.clear_color = color;
  info.load_op = SDL_GPU_LOADOP_CLEAR;
  info.store_op = SDL_GPU_STOREOP_STORE;
  if (SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &info, 1, nullptr)) SDL_EndGPURenderPass(pass);
}

// Shows the host's scene texture.
class HostView : public wb::Widget {
public:
  explicit HostView(wb::TextureId id) : id_(id) {
    layout().minSize = layout().maxSize = wb::Size{kSceneSize, kSceneSize};
    layout().crossAlign = wb::Align::Center;
  }
  wb::Size measure(wb::Size) override { return {kSceneSize, kSceneSize}; }

protected:
  void paintContent(wb::Painter& p) override {
    const wb::Rect contentRect = bounds().inset(style().padding);
    p.image(id_, contentRect, {0, 0, 1, 1});
  }

private:
  wb::TextureId id_;
};

// Smoke mode: counts SDL_GPU warnings (the renderer's "created a texture inside the host's
// command buffer" warning among them) and forwards every message to SDL's default output.
int g_gpuWarnings = 0;
void SDLCALL countGpuWarnings(void*, int category, SDL_LogPriority priority, const char* message) {
  if (category == SDL_LOG_CATEGORY_GPU && priority >= SDL_LOG_PRIORITY_WARN) ++g_gpuWarnings;
  SDL_GetDefaultLogOutputFunction()(nullptr, category, priority, message);
}

}  // namespace

int main() try {
  const char* smokeEnv = SDL_getenv("WIDGETBOX_EMBEDDED_SMOKE_ITERATIONS");
  const bool smoke = smokeEnv && *smokeEnv;
  const int iterations = smoke ? SDL_atoi(smokeEnv) : 0;
  if (smoke) SDL_SetLogOutputFunction(&countGpuWarnings, nullptr);

  // 1. Host setup: the host's window, device and claim.
  if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) throw std::runtime_error(SDL_GetError());
  // SDL shows only errors by default; the renderer's frame-order warning is an SDL_GPU warning.
  SDL_SetLogPriority(SDL_LOG_CATEGORY_GPU, SDL_LOG_PRIORITY_WARN);
  SDL_Window* mainSdl =
      SDL_CreateWindow("WidgetBox embedded", 960, 640, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
  if (!mainSdl) throw std::runtime_error(SDL_GetError());
  SDL_GPUDevice* device =
      SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_DXIL | SDL_GPU_SHADERFORMAT_MSL, false, nullptr);
  if (!device) {
    const char* require = SDL_getenv("WB_REQUIRE_GPU");
    std::fprintf(stderr, "widgetbox_embedded: no GPU device: %s\n", SDL_GetError());
    SDL_DestroyWindow(mainSdl);
    SDL_Quit();
    return require && *require ? 1 : 77;
  }
  std::map<wb::WindowId, HostWindow> hostWindows;
  const HostWindow mainHost = attachToDevice(device, mainSdl, smoke);
  SDL_GPUTexture* scene = makeTexture(device, kSceneSize, kSceneSize);
  if (!scene) throw std::runtime_error(SDL_GetError());
  int exitCode = 0;
  {
    // Declared in this order so they are destroyed as the teardown rules want: the Context, then
    // the renderer, then the platform. Its callbacks stay set: they capture only the host's
    // device and window records, so ~Platform releases every window still mapped.
    wb::sdl3::Platform platform;
    platform.onWindowCreated = [&](wb::WindowId id, SDL_Window* s) {
      hostWindows[id] = attachToDevice(device, s, smoke);  // a throw rolls the window back
    };
    platform.onWindowDestroying = [&](wb::WindowId id, SDL_Window*) {
      const auto it = hostWindows.find(id);
      if (it == hostWindows.end()) return;
      SDL_WaitForGPUIdle(device);  // no frame in flight still uses its swapchain or target
      if (it->second.claimed) SDL_ReleaseWindowFromGPUDevice(device, it->second.window);
      if (it->second.offscreen) SDL_ReleaseGPUTexture(device, it->second.offscreen);
      hostWindows.erase(it);
    };

    // 2. WidgetBox setup.
    std::unique_ptr<wb::sdl3::Renderer> renderer = wb::sdl3::Renderer::createBorrowing(device);
    if (!renderer) throw std::runtime_error(SDL_GetError());
    wb::Context ctx;
    wb::Window& main = ctx.createWindow({.title = "WidgetBox embedded", .size = {960, 640}});
    hostWindows[main.id()] = mainHost;
    platform.attachWindow(main, mainSdl);
    ctx.setPlatform(&platform);
    ctx.setRenderer(renderer.get());
    ctx.setWakeHook(platform.wakeHook());
#if WB_SDL3_HAS_TEXT
    // Smoke mode uses tiny atlas pages, so frames create pages (textures) and prove that
    // prepareFrame creates them before the command buffer exists.
    wb::text::install(ctx, smoke ? wb::text::FontSystemOptions{.pageSize = 32, .maxPages = 1}
                                 : wb::text::FontSystemOptions{});
#endif
    bool running = true;
    platform.onCloseRequested = [&](wb::WindowId id) {
      if (id == main.id()) {
        running = false;
        return;
      }
      for (wb::Window* w : ctx.windows())
        if (w->id() == id) return ctx.destroyWindow(*w);
    };

    // 3. The host scene: a texture the host renders and WidgetBox samples.
    const wb::TextureId sceneId = renderer->registerExternal(ctx, scene, kSceneSize, kSceneSize);
    if (sceneId == wb::TextureId::Invalid) throw std::runtime_error(SDL_GetError());

    // 4. UI.
    auto& panel = main.root().add<wb::Panel>();
    panel.setSpacing(12);
    panel.layout().margin = wb::Insets::all(24);
    panel.add<wb::Label>("Embedded in a host loop");
    panel.add<HostView>(sceneId);
    auto& buttons = panel.add<wb::Row>();
    buttons.setSpacing(8);
    auto& tearOff = buttons.add<wb::Button>("Tear off");
    tearOff.onClick([&] {
      try {
        auto& w = ctx.createWindow({.title = "Torn off", .size = {360, 240}, .detached = true,
                                    .clearBackground = false});  // the host clears it
        w.root().add<wb::Panel>().add<wb::Label>("A detached window on the host's device");
      } catch (const std::exception& e) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Tear off failed: %s", e.what());
      }
    });
    buttons.add<wb::Button>("Quit").onClick([&] { running = false; });

    // 5. The host's loop.
    Uint64 last = SDL_GetTicksNS();
    for (int frame = 0; running && (!smoke || frame < iterations); ++frame) {
      SDL_Event e;
      while (SDL_PollEvent(&e)) {
        if (e.type == SDL_EVENT_QUIT) running = false;
        platform.processEvent(ctx, e);
      }
      if (smoke && frame == 1) tearOff.clicked.emit();
      platform.syncWindows(ctx);
      const Uint64 now = SDL_GetTicksNS();
      ctx.update(static_cast<double>(now - last) / 1e9);
      last = now;
      // Paints now, so every texture this frame needs exists before `cmd` does.
      ctx.prepareFrame();

      SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device);
      if (!cmd) throw std::runtime_error(SDL_GetError());
      // The host's own pass: a premultiplied colour that cycles with time.
      const auto t = static_cast<float>(ctx.time());
      const float a = 0.9f;
      clearPass(cmd, scene, {a * (0.5f + 0.5f * std::sin(t)), a * (0.5f + 0.5f * std::sin(t + 2.1f)),
                             a * (0.5f + 0.5f * std::sin(t + 4.2f)), a});

      renderer->beginFrame(cmd);
      bool acquired = false;
      for (wb::Window* w : ctx.windows()) {
        const auto it = hostWindows.find(w->id());
        if (it == hostWindows.end()) continue;
        SDL_GPUTexture* tex = it->second.offscreen;
        Uint32 tw = kOffscreenW, th = kOffscreenH;
        SDL_GPUTextureFormat fmt = kRgba8;
        if (it->second.claimed) {
          if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd, it->second.window, &tex, &tw, &th))
            SDL_LogError(SDL_LOG_CATEGORY_GPU, "Acquiring a swapchain failed: %s", SDL_GetError());
          fmt = SDL_GetGPUSwapchainTextureFormat(device, it->second.window);
        }
        if (!tex) continue;  // minimized, say
        acquired = true;
        clearPass(cmd, tex, kHostBackground);
        renderer->setTarget(w->id(), {.texture = tex, .format = fmt, .width = tw, .height = th, .clear = false});
      }
      ctx.render();
      if (!SDL_SubmitGPUCommandBuffer(cmd)) throw std::runtime_error(SDL_GetError());
      if (!acquired) SDL_WaitEventTimeout(nullptr, 16);  // nothing visible: do not spin
    }

    if (smoke) {
      const auto windows = ctx.windows().size();
      std::printf("widgetbox_embedded smoke: %d frames, %zu windows, %d GPU warnings\n", iterations, windows,
                  g_gpuWarnings);
      if (windows != 2 || g_gpuWarnings != 0) exitCode = 1;
    }
    platform.onCloseRequested = nullptr;  // it captures the Context, destroyed next
  }

  // 6. Teardown of what the host owns. ~Platform has released every window from the device.
  SDL_ReleaseGPUTexture(device, scene);
  SDL_DestroyGPUDevice(device);
  SDL_DestroyWindow(mainSdl);
  SDL_Quit();
  return exitCode;
} catch (const std::exception& e) {
  std::fprintf(stderr, "widgetbox_embedded: %s\n", e.what());
  return 1;
}
