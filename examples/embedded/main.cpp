// Embedded: a host that owns its SDL window, its SDL_GPUDevice and its main loop, and embeds
// WidgetBox with the borrowing renderer. The host renders a scene texture that a widget shows,
// clears every window to its own background and lets WidgetBox draw over it in the same command
// buffer. See docs/guides/embedding-sdl3.md.
//
// WIDGETBOX_EMBEDDED_SMOKE_ITERATIONS=N runs N frames, presses "Open window" on frame 1 and exits.
// Under the offscreen video driver no window can be claimed, so smoke mode draws each window into
// an offscreen texture instead, on the same real device.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <memory>
#include <stdexcept>
#include <utility>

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

// What the host keeps per SDL window it draws: claimed for a swapchain, or (smoke mode only)
// drawn into an offscreen texture of its own.
struct HostWindow {
  bool claimed = false;
  SDL_GPUTexture* offscreen = nullptr;
};

// Everything the host owns. The destructor is the host's teardown, on the normal path and when
// something throws: it runs after every WidgetBox object is gone.
struct Host {
  SDL_Window* window = nullptr;
  SDL_GPUDevice* device = nullptr;
  SDL_GPUTexture* scene = nullptr;
  // Keyed by SDL window. ~Platform empties it through the window-destroying handler; whatever
  // is left (an error before the Platform existed) is released here.
  std::map<SDL_Window*, HostWindow> windows;

  Host() = default;
  Host(const Host&) = delete;
  Host& operator=(const Host&) = delete;
  ~Host() {
    if (device) {
      SDL_WaitForGPUIdle(device);
      for (auto& [w, hw] : windows) release(w, hw);
      if (scene) SDL_ReleaseGPUTexture(device, scene);
      SDL_DestroyGPUDevice(device);
    }
    if (window) SDL_DestroyWindow(window);
    SDL_Quit();
  }
  void release(SDL_Window* w, const HostWindow& hw) const {
    if (hw.claimed) SDL_ReleaseWindowFromGPUDevice(device, w);
    if (hw.offscreen) SDL_ReleaseGPUTexture(device, hw.offscreen);
  }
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
  HostWindow hw;
  hw.claimed = SDL_ClaimWindowForGPUDevice(device, window);
  if (!hw.claimed && smoke) hw.offscreen = makeTexture(device, kOffscreenW, kOffscreenH);
  if (!hw.claimed && !hw.offscreen) throw std::runtime_error(SDL_GetError());
  return hw;
}

// One frame's command buffer. If the frame throws before submit(), the destructor cancels it, or
// submits it once a swapchain texture was acquired (SDL cannot cancel such a buffer).
class FrameCommands {
public:
  explicit FrameCommands(SDL_GPUDevice* device) : cmd_(SDL_AcquireGPUCommandBuffer(device)) {
    if (!cmd_) throw std::runtime_error(SDL_GetError());
  }
  ~FrameCommands() {
    if (!cmd_) return;
    if (swapchainAcquired_) SDL_SubmitGPUCommandBuffer(cmd_);
    else SDL_CancelGPUCommandBuffer(cmd_);
  }
  FrameCommands(const FrameCommands&) = delete;
  FrameCommands& operator=(const FrameCommands&) = delete;

  SDL_GPUCommandBuffer* get() const { return cmd_; }
  bool acquireSwapchain(SDL_Window* w, SDL_GPUTexture** tex, Uint32* width, Uint32* height) {
    const bool ok = SDL_WaitAndAcquireGPUSwapchainTexture(cmd_, w, tex, width, height);
    if (ok && *tex) swapchainAcquired_ = true;
    return ok;
  }
  void submit() {
    if (!SDL_SubmitGPUCommandBuffer(std::exchange(cmd_, nullptr))) throw std::runtime_error(SDL_GetError());
  }

private:
  SDL_GPUCommandBuffer* cmd_;
  bool swapchainAcquired_ = false;
};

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

// Smoke mode: counts SDL_GPU messages at WARN or above (the renderer's "texture created while
// the host's command buffer is open" error among them) and forwards every message to SDL's
// default output.
int g_gpuWarnings = 0;
void SDLCALL countGpuWarnings(void*, int category, SDL_LogPriority priority, const char* message) {
  if (category == SDL_LOG_CATEGORY_GPU && priority >= SDL_LOG_PRIORITY_WARN) ++g_gpuWarnings;
  SDL_GetDefaultLogOutputFunction()(nullptr, category, priority, message);
}

// SDL_GPU asks for four optional device features by default (clip distances, depth clamping,
// indirect draws' first instance, anisotropy) and refuses a GPU without any one of them: Mali
// GPUs have no clip distances. WidgetBox's renderer uses none of them, so a host can opt out.
SDL_GPUDevice* createGpuDevice(SDL_GPUShaderFormat formats) {
  const SDL_PropertiesID props = SDL_CreateProperties();
  if (props == 0) return nullptr;
  SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN, (formats & SDL_GPU_SHADERFORMAT_SPIRV) != 0);
  SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_DXIL_BOOLEAN, (formats & SDL_GPU_SHADERFORMAT_DXIL) != 0);
  SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_MSL_BOOLEAN, (formats & SDL_GPU_SHADERFORMAT_MSL) != 0);
  SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN, false);  // SDL's default is true
  SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_CLIP_DISTANCE_BOOLEAN, false);
  SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_DEPTH_CLAMPING_BOOLEAN, false);
  SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_INDIRECT_DRAW_FIRST_INSTANCE_BOOLEAN, false);
  SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_ANISOTROPY_BOOLEAN, false);
  SDL_GPUDevice* device = SDL_CreateGPUDeviceWithProperties(props);
  SDL_DestroyProperties(props);
  return device;
}

}  // namespace

int main() try {
  const char* smokeEnv = SDL_getenv("WIDGETBOX_EMBEDDED_SMOKE_ITERATIONS");
  const bool smoke = smokeEnv && *smokeEnv;
  const int iterations = smoke ? SDL_atoi(smokeEnv) : 0;
  if (smoke) SDL_SetLogOutputFunction(&countGpuWarnings, nullptr);

  // 1. Host setup: the host's window, device and claim.
  Host host;
  if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) throw std::runtime_error(SDL_GetError());
  // Smoke mode also counts SDL_GPU warnings, which SDL filters out by default.
  if (smoke) SDL_SetLogPriority(SDL_LOG_CATEGORY_GPU, SDL_LOG_PRIORITY_WARN);
  host.window =
      SDL_CreateWindow("WidgetBox embedded", 960, 640, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
  if (!host.window) throw std::runtime_error(SDL_GetError());
  constexpr SDL_GPUShaderFormat kFormats =
      SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_DXIL | SDL_GPU_SHADERFORMAT_MSL;
  host.device = createGpuDevice(kFormats);
  if (!host.device) {
    // Skip (77) only when no SDL_GPU backend is usable here at all, as the GPU tests do; a
    // backend that exists but fails is a real error, never reported as a skip.
    const char* require = SDL_getenv("WB_REQUIRE_GPU");
    const bool skip = !SDL_GPUSupportsShaderFormats(kFormats, nullptr) && !(require && *require);
    std::fprintf(stderr, "widgetbox_embedded: no GPU device (%s): %s\n", skip ? "skipping" : "failing",
                 SDL_GetError());
    return skip ? 77 : 1;
  }
  host.windows[host.window] = attachToDevice(host.device, host.window, smoke);
  host.scene = makeTexture(host.device, kSceneSize, kSceneSize);
  if (!host.scene) throw std::runtime_error(SDL_GetError());

  // Declared in this order so they are destroyed as the teardown rules want: the Context, then
  // the renderer, then the platform. Its callbacks stay set: they capture only the host, so
  // ~Platform releases every window still mapped. Then ~Host releases the rest.
  wb::sdl3::Platform platform;
  platform.setWindowCreatedHandler([&](wb::WindowId, SDL_Window* s) {
    host.windows[s] = attachToDevice(host.device, s, smoke);  // a throw rolls the window back
  });
  platform.setWindowDestroyingHandler([&](wb::WindowId, SDL_Window* s) {
    const auto it = host.windows.find(s);
    if (it == host.windows.end()) return;
    SDL_WaitForGPUIdle(host.device);  // no frame in flight still uses its swapchain or target
    host.release(s, it->second);
    host.windows.erase(it);
  });

  // 2. WidgetBox setup.
  std::unique_ptr<wb::sdl3::Renderer> renderer = wb::sdl3::Renderer::createBorrowing(host.device);
  if (!renderer) throw std::runtime_error(SDL_GetError());
  wb::Context ctx;
  wb::Window& main = ctx.createWindow({.title = "WidgetBox embedded", .size = {960, 640}});
  platform.attachWindow(main, host.window);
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
  // It captures the Context, which is destroyed before the Platform. That is safe: only
  // processEvent calls the close-request handler, never ~Platform. A detached window's close
  // goes through its close handler (Window::requestClose; a dock's OS float closes its panels), and a window
  // without one is destroyed. Nothing touches w after requestClose() returned true.
  platform.setCloseRequestHandler([&running, mainId = main.id(), &ctx](wb::WindowId id) {
    if (id == mainId) {
      running = false;
      return;
    }
    for (wb::Window* w : ctx.windows())
      if (w->id() == id) {
        if (!w->requestClose()) ctx.destroyWindow(*w);
        return;
      }
  });

  // 3. The host scene: a texture the host renders and WidgetBox samples.
  const wb::TextureId sceneId = renderer->registerExternal(ctx, host.scene, kSceneSize, kSceneSize);
  if (sceneId == wb::TextureId::Invalid) throw std::runtime_error(SDL_GetError());

  // 4. UI.
  auto& panel = main.root().add<wb::Panel>();
  panel.setSpacing(12);
  panel.layout().margin = wb::Insets::all(24);
  panel.add<wb::Label>("Embedded in a host loop");
  panel.add<HostView>(sceneId);
  auto& buttons = panel.add<wb::Row>();
  buttons.setSpacing(8);
  auto& openWindow = buttons.add<wb::Button>("Open window");
  openWindow.onClick([&] {
    try {
      auto& w = ctx.createWindow({.title = "Second window", .size = {360, 240}, .detached = true,
                                  .clearBackground = false});  // the host clears it
      w.root().add<wb::Panel>()
          .add<wb::Label>("A second window on the host's GPU device: the host clears it, WidgetBox draws on top.")
          .setWrap(true);
    } catch (const std::exception& e) {
      SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Opening a window failed: %s", e.what());
    }
  });
  buttons.add<wb::Button>("Quit").onClick([&] { running = false; });

  // 5. The host's loop.
  Uint64 last = SDL_GetTicksNS();
  bool loggedAcquireFailure = false;
  for (int frame = 0; running && (!smoke || frame < iterations); ++frame) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
      if (e.type == SDL_EVENT_QUIT) running = false;
      platform.processEvent(ctx, e);
    }
    if (smoke && frame == 1) openWindow.clicked.emit();
    platform.syncWindows(ctx);
    const Uint64 now = SDL_GetTicksNS();
    ctx.update(static_cast<double>(now - last) / 1e9);
    last = now;
    // Paints now, so every texture this frame needs exists before `cmd` does.
    ctx.prepareFrame();

    FrameCommands cmd(host.device);
    // The host's own pass: a premultiplied colour that cycles with time.
    const auto t = static_cast<float>(ctx.time());
    const float a = 0.9f;
    clearPass(cmd.get(), host.scene, {a * (0.5f + 0.5f * std::sin(t)), a * (0.5f + 0.5f * std::sin(t + 2.1f)),
                                      a * (0.5f + 0.5f * std::sin(t + 4.2f)), a});

    renderer->beginFrame(cmd.get());
    bool acquired = false;
    for (wb::Window* w : ctx.windows()) {
      SDL_Window* s = platform.sdlWindow(w->id());
      const auto it = host.windows.find(s);
      if (!s || it == host.windows.end()) continue;
      SDL_GPUTexture* tex = it->second.offscreen;
      Uint32 tw = kOffscreenW, th = kOffscreenH;
      SDL_GPUTextureFormat fmt = kRgba8;
      if (it->second.claimed) {
        if (!cmd.acquireSwapchain(s, &tex, &tw, &th) && !std::exchange(loggedAcquireFailure, true))
          SDL_LogError(SDL_LOG_CATEGORY_GPU, "Acquiring a swapchain failed: %s", SDL_GetError());
        fmt = SDL_GetGPUSwapchainTextureFormat(host.device, s);
      }
      if (!tex) continue;  // minimized, say
      acquired = true;
      clearPass(cmd.get(), tex, kHostBackground);
      renderer->setTarget(w->id(), {.texture = tex, .format = fmt, .width = tw, .height = th, .clear = false});
    }
    ctx.render();
    cmd.submit();
    if (!acquired) SDL_WaitEventTimeout(nullptr, 16);  // nothing visible: do not spin
  }

  if (smoke) {
    const auto windows = ctx.windows().size();
    std::printf("widgetbox_embedded smoke: %d frames, %zu windows, %d GPU warnings\n", iterations, windows,
                g_gpuWarnings);
    if (windows != 2 || g_gpuWarnings != 0) return 1;
  }
  // 6. Teardown, in reverse declaration order: ctx, renderer, platform (releasing every window
  // still claimed), then ~Host: the scene texture, the device, the main window, SDL_Quit.
  return 0;
} catch (const std::exception& e) {
  std::fprintf(stderr, "widgetbox_embedded: %s\n", e.what());
  return 1;
}
