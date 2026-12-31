#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "gpu_core.hpp"
#include "present_mode.hpp"
#include "renderer_access.hpp"
#include "scene.hpp"
#include "shaders.hpp"
#include "widgetbox/sdl3.hpp"

namespace wb::sdl3 {

Renderer::Renderer(std::unique_ptr<detail::GpuCore> core, bool owning)
    : core_(std::move(core)), owning_(owning), scenes_(owning ? std::make_unique<detail::SceneHost>(*this) : nullptr) {
#if defined(SDL_PLATFORM_ANDROID)
  surfaceOf_ = [](SDL_Window* window) {
    return SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER, nullptr);
  };
#endif
}

Renderer::~Renderer() {
  if (!owning_) return;
  scenes_.reset();  // the callbacks and what they hold, while the device exists
  releaseDevice();
}

// Owning mode: releases the core's GPU objects and the claimed windows (kept in windows_), then
// destroys the device. Nothing to do in the failed state.
void Renderer::releaseDevice() {
  if (!core_) return;
  SDL_GPUDevice* device = core_->device();
  SDL_WaitForGPUIdle(device);  // fails on a lost device: nothing to wait for then
  core_.reset();               // releases its GPU objects while the device is alive
  for (const auto& [id, window] : windows_) SDL_ReleaseWindowFromGPUDevice(device, window);
  presentModes_.clear();
  standIns_.clear();
  SDL_DestroyGPUDevice(device);
}

bool Renderer::applySwapchain(SDL_GPUDevice* device, WindowId id, SDL_Window* window) {
  const SDL_GPUPresentMode mode = detail::presentModeFor(
      vsync_, [&](SDL_GPUPresentMode m) { return SDL_WindowSupportsGPUPresentMode(device, window, m); });
  const auto set = [&](SDL_GPUPresentMode m) {
    if (!SDL_SetGPUSwapchainParameters(device, window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, m)) return false;
    presentModes_[id] = m;
    return true;
  };
  return set(mode) || (mode != SDL_GPU_PRESENTMODE_VSYNC && set(SDL_GPU_PRESENTMODE_VSYNC));
}

bool Renderer::setVsync(bool on) {
  if (!owning_) return SDL_SetError("wb::sdl3: setVsync needs an owning renderer");
  if (scenes_->losing()) {  // for the next device
    vsync_ = on;
    return true;
  }
  if (scenes_->busy()) return SDL_SetError("wb::sdl3: setVsync: called from a Scene's prepare or record");
  if (on != vsync_) {
    vsync_ = on;
    // Without a device (the failed state) the next successful recreateDevice() applies it.
    if (core_)
      for (const auto& [id, window] : windows_) applySwapchain(core_->device(), id, window);
  }
  for (const auto& [id, mode] : presentModes_)
    if ((mode == SDL_GPU_PRESENTMODE_VSYNC) != on) return false;
  return true;
}

bool Renderer::vsync() const {
  if (vsync_) return true;
  for (const auto& [id, mode] : presentModes_)
    if (mode == SDL_GPU_PRESENTMODE_VSYNC) return true;
  return false;
}

// Owning mode, with no device: creates one from options_, its core, and claims every window in
// windows_. On failure everything is undone (core_ stays null) and SDL_GetError() says why.
bool Renderer::createDevice() {
  const SDL_PropertiesID props =
      detail::gpuDeviceProperties(options_.debug, options_.driver.empty() ? nullptr : options_.driver.c_str());
  if (props == 0) return false;
  SDL_GPUDevice* device = SDL_CreateGPUDeviceWithProperties(props);
  SDL_DestroyProperties(props);
  if (!device) return false;
  auto core = detail::GpuCore::create(device);
  std::vector<SDL_Window*> claimed;
  bool ok = core != nullptr;
  for (auto it = windows_.begin(); ok && it != windows_.end(); ++it) {
    SDL_Window* window = it->second;
    ok = SDL_ClaimWindowForGPUDevice(device, window);
    if (ok) {
      claimed.push_back(window);
      ok = applySwapchain(device, it->first, window);
    }
    // The swapchain format's pipelines, before any frame.
    if (ok) ok = core->preparePipelines(SDL_GetGPUSwapchainTextureFormat(device, window));
  }
  if (!ok) {
    const std::string error = SDL_GetError();  // the releases below may overwrite it
    core.reset();
    for (SDL_Window* window : claimed) SDL_ReleaseWindowFromGPUDevice(device, window);
    presentModes_.clear();
    SDL_DestroyGPUDevice(device);
    SDL_SetError("%s", error.c_str());
    return false;
  }
  core_ = std::move(core);
  scenes_->setDevice(device);
  for (const auto& [id, window] : windows_) notes_[id] = {.surface = surfaceNow(window)};
  core_->setLayerExtentLimit(extentLimit_);
  if (scenes_->worldScreens() > 0) core_->preparePipelines(kSceneFormat);  // as setWorldScreen does
  // The custom shaders, again under their ids (one that fails on the new device is dropped).
  for (auto it = shaders_.begin(); it != shaders_.end();) {
    const StoredShader& stored = it->second;
    const CustomShaderDesc desc{stored.spirv, stored.msl, stored.dxil, stored.mslEntry.c_str()};
    std::string why;
    if (core_->registerShader(it->first, desc, why)) {
      ++it;
    } else {
      SDL_LogError(SDL_LOG_CATEGORY_GPU, "%s (dropped on device re-creation)", why.c_str());
      it = shaders_.erase(it);
    }
  }
  return true;
}

std::unique_ptr<Renderer> Renderer::createOwning(const RendererOptions& options) {
  std::unique_ptr<Renderer> r(new Renderer(nullptr, true));
  r->options_ = {options.debug, options.driver ? options.driver : ""};
  if (!r->createDevice()) return nullptr;
  return r;
}

bool Renderer::recreateDevice() {
  if (!owning_) return SDL_SetError("wb::sdl3: recreateDevice needs an owning renderer");
  if (scenes_->busy()) return SDL_SetError("wb::sdl3: recreateDevice: called from a Scene's callback");
  waitIdle();
  scenes_->loseDevice();
  releaseDevice();
  frameFailures_ = 0;
  submittedFrames_ = 0;
  reachedWindow_ = false;
  if (std::exchange(injectedRecreateFailure_, false))
    return SDL_SetError("wb::sdl3: re-creation failure injected by RendererAccess::injectRecreateFailure()");
  return createDevice();
}

std::uint32_t Renderer::consecutiveFrameFailures() const { return frameFailures_; }

std::uint64_t Renderer::submittedFrames() const { return submittedFrames_; }

bool Renderer::claimWindow(WindowId id, SDL_Window* window) {
  if (!owning_) return SDL_SetError("wb::sdl3: claimWindow needs an owning renderer");
  if (!window) return SDL_SetError("wb::sdl3: claimWindow needs a window");
  if (scenes_->busy() && !scenes_->losing())
    return SDL_SetError("wb::sdl3: claimWindow: called from a Scene's prepare or record");
  const auto existing = windows_.find(id);
  if (existing != windows_.end()) {
    if (existing->second == window) return true;
    unclaimWindow(id);
  }
  // The failed state, or the device is about to go: claimed by the next successful recreateDevice().
  if (!core_ || scenes_->losing()) {
    windows_[id] = window;
    return true;
  }
  SDL_GPUDevice* device = core_->device();
  if (!SDL_ClaimWindowForGPUDevice(device, window)) return false;
  if (!applySwapchain(device, id, window)) {
    const std::string error = SDL_GetError();
    SDL_ReleaseWindowFromGPUDevice(device, window);
    return SDL_SetError("%s", error.c_str());
  }
  // The swapchain format's pipelines, before any frame (a format that is not a colour target only
  // fails its frames' geometry, as before).
  core_->preparePipelines(SDL_GetGPUSwapchainTextureFormat(device, window));
  windows_[id] = window;
  notes_[id] = {.surface = surfaceNow(window)};
  return true;
}

void Renderer::releaseWindow(WindowId id) {
  if (scenes_) scenes_->setScene(id, {});
  // The open command buffer may hold its swapchain image: renderOwning releases it after the submit.
  if (scenes_ && scenes_->recording()) releases_.push_back(id);
  else unclaimWindow(id);
}

void Renderer::unclaimWindow(WindowId id) {
  const auto it = windows_.find(id);
  if (it == windows_.end()) return;
  if (core_) {
    // A frame in flight may still present this window's swapchain image.
    SDL_WaitForGPUIdle(core_->device());
    SDL_ReleaseWindowFromGPUDevice(core_->device(), it->second);
  }
  windows_.erase(it);
  presentModes_.erase(id);
  notes_.erase(id);
}

// Android: SDL_GPU keeps the VkSurfaceKHR of the ANativeWindow it was claimed with. After an
// activity re-creation the window has a new ANativeWindow while the old one's BufferQueue is
// abandoned, and SDL 3.4.22 only re-creates the surface when an acquire reports it lost: a resize
// first re-creates the swapchain on the dead surface, which fails at every frame from then on.
// So a window whose ANativeWindow changed is released and claimed again (on the new one) before
// the frame; a failed claim is retried at the next frame, and logged once per ANativeWindow.
void Renderer::reclaimMovedSurfaces() {
  if (!surfaceOf_) return;
  for (const auto& [id, window] : windows_) {
    void* now = surfaceNow(window);
    WindowNote& note = notes_[id];
    if (!now || now == note.surface) continue;
    SDL_GPUDevice* device = core_->device();
    SDL_WaitForGPUIdle(device);
    SDL_ReleaseWindowFromGPUDevice(device, window);  // does nothing when the last claim failed
    note.surface = nullptr;  // at once: the next ANativeWindow may have the address of the old one
    bool claimed = true;
    if (reclaim_ == Reclaim::Real) claimed = SDL_ClaimWindowForGPUDevice(device, window);
    else if (reclaim_ == Reclaim::Fails)
      claimed = SDL_SetError("wb::sdl3: claim failure injected by RendererAccess::injectReclaim()");
    // Before 3.4.22 SDL also says that it claimed a window whose surface is 0x0, but does not keep it:
    // then its swapchain parameters cannot be set.
    if (!claimed || !applySwapchain(device, id, window)) {
      if (note.failedSurface != now) {
        SDL_LogError(SDL_LOG_CATEGORY_RENDER, "wb::sdl3: cannot claim window %u's new surface: %s",
                     static_cast<unsigned>(id), SDL_GetError());
        note.failedSurface = now;
      }
      if (claimed) SDL_ReleaseWindowFromGPUDevice(device, window);
      presentModes_.erase(id);
      continue;
    }
    core_->preparePipelines(SDL_GetGPUSwapchainTextureFormat(device, window));
    note.surface = now;
    note.failedSurface = nullptr;
  }
}

void Renderer::forgetImages() {
  for (auto& [id, note] : notes_) note.image = Image::None;
}

std::vector<WindowId> Renderer::claimedWindows() const {
  std::vector<WindowId> ids;
  ids.reserve(windows_.size());
  for (const auto& [id, window] : windows_) ids.push_back(id);
  return ids;
}

std::unique_ptr<Renderer> Renderer::createBorrowing(SDL_GPUDevice* device) {
  auto core = detail::GpuCore::create(device);
  if (!core) return nullptr;
  return std::unique_ptr<Renderer>(new Renderer(std::move(core), false));
}

SDL_GPUDevice* Renderer::device() const { return core_ ? core_->device() : nullptr; }

void Renderer::beginFrame(SDL_GPUCommandBuffer* cmd) {
  if (!owning_) cmd_ = cmd;
}

void Renderer::setTarget(WindowId window, const RenderTarget& target) {
  if (owning_) return;
  // The target format's pipelines are created here, never in the draw (R5).
  if (core_ && target.texture && target.format != SDL_GPU_TEXTUREFORMAT_INVALID)
    core_->preparePipelines(target.format);
  for (auto& [id, t] : targets_)
    if (id == window) {
      t = target;
      return;
    }
  targets_.emplace_back(window, target);
}

ShaderId Renderer::registerShader(const CustomShaderDesc& desc, std::string* error) {
  return registerShaderAs(wb::detail::nextShaderId(), desc, error);
}

ShaderId Renderer::registerShaderAs(ShaderId id, const CustomShaderDesc& desc, std::string* error) {
  std::string why;
  if (!core_) why = "wb::sdl3: registerShader: the renderer has no device (failed state)";
  if (why.empty() && core_->registerShader(id, desc, why)) {
    if (owning_) {
      StoredShader& stored = shaders_[id];
      stored.spirv.assign(desc.spirv.begin(), desc.spirv.end());
      stored.msl.assign(desc.msl.begin(), desc.msl.end());
      stored.dxil.assign(desc.dxil.begin(), desc.dxil.end());
      stored.mslEntry = desc.mslEntry ? desc.mslEntry : "main0";
    }
    return id;
  }
  SDL_SetError("%s", why.c_str());
  if (error) *error = std::move(why);
  return ShaderId::Invalid;
}

void Renderer::releaseShader(ShaderId id) {
  shaders_.erase(id);
  if (core_) core_->releaseShader(id);
}

Renderer::Stats Renderer::stats() const { return core_ ? core_->stats() : Stats{}; }

void Renderer::prepareFrame(std::span<const FrameOutput> frames) {
  if (core_ && !paused_) core_->prepareEffects(frames);
}

std::size_t Renderer::trimMemory() {
  // Never inside a frame: the host's command buffer is open between beginFrame and render, and a
  // Scene's callback runs between the frame's planning and its passes.
  if (!core_ || cmd_ || (scenes_ && scenes_->busy())) return 0;
  return core_->trimMemory();
}

std::size_t Renderer::textureCount() const { return core_ ? core_->textureCount() : 0; }

bool Renderer::hasTexture(TextureId id) const { return core_ && core_->hasTexture(id); }

std::uint64_t Renderer::gpuTexturesCreated() const { return core_ ? core_->texturesCreated() : 0; }

void Renderer::createTexture(TextureId id, const TextureDesc& desc, std::span<const std::byte> pixels) {
  if (!core_) return;
  // cmd_ is set only in borrowing mode, between beginFrame and the end of render(). The texture is
  // still created, so the frame draws, but SDL_CreateGPUTexture may submit while the host's `cmd`
  // is open (see "Frame order" in sdl3.hpp). Logged at ERROR, which SDL shows by default.
  if (cmd_ && !std::exchange(warnedLateTexture_, true))
    SDL_LogError(SDL_LOG_CATEGORY_GPU,
                "wb::sdl3: texture created while the host's command buffer is open; call "
                "Context::prepareFrame() before acquiring it (see sdl3.hpp)");
  if (scenes_ && scenes_->recording() && !std::exchange(warnedLateTexture_, true))
    SDL_LogError(SDL_LOG_CATEGORY_GPU,
                 "wb::sdl3: texture created in a Scene's record, while the command buffer is open; create it "
                 "in prepare (see sdl3.hpp)");
  core_->createTexture(id, desc, pixels);
}

void Renderer::updateTexture(TextureId id, int x, int y, int w, int h, std::span<const std::byte> pixels) {
  if (core_) core_->updateTexture(id, x, y, w, h, pixels);
}

void Renderer::destroyTexture(TextureId id) {
  if (core_) core_->destroyTexture(id);
}

void Renderer::setExternalTexture(TextureId id, SDL_GPUTexture* texture) {
  if (id == TextureId::Invalid || id == TextureId{1}) {
    SDL_SetError("wb::sdl3: setExternalTexture needs a user texture id (not Invalid or 1)");
    return;
  }
  if (core_) core_->setExternal(id, texture);
}

bool Renderer::hasExternalTexture(TextureId id) const { return core_ && core_->hasExternal(id); }

TextureId Renderer::registerExternal(Context& ctx, SDL_GPUTexture* texture, int width, int height) {
  if (!texture || width <= 0 || height <= 0) {
    SDL_SetError("wb::sdl3: registerExternal needs a texture and a positive size");
    return TextureId::Invalid;
  }
  const TextureId id = ctx.createExternalTexture({width, height, PixelFormat::RGBA8});
  setExternalTexture(id, texture);
  return id;
}

void Renderer::setPaused(bool paused) { paused_ = paused; }

bool Renderer::paused() const { return paused_; }

void Renderer::waitIdle() {
  if (core_) SDL_WaitForGPUIdle(core_->device());
}

void Renderer::render(std::span<const FrameOutput> frames) {
  if (owning_) {
    if (scenes_->busy()) {  // nothing is safe here: the frame is half recorded
      SDL_SetError("wb::sdl3: render: called from a Scene's callback");
      return;
    }
    reachedWindow_ = false;
    forgetImages();
    // Paused: nothing acquired, the uploads stay queued. Failed state: no device.
    if (!paused_ && core_) renderOwning(frames);
    return;
  }
  // Both are consumed by this call, whether or not anything is recorded.
  SDL_GPUCommandBuffer* cmd = std::exchange(cmd_, nullptr);
  if (cmd && !paused_) core_->record(cmd, frames, [this](WindowId id) { return targetFor(id); });
  // Otherwise (no beginFrame, or paused) the uploads stay queued for the next frame.
  targets_.clear();  // keeps its capacity
}

const RenderTarget* Renderer::targetFor(WindowId id) const {
  for (const auto& [window, target] : targets_)
    if (window == id) return &target;
  return nullptr;
}

}  // namespace wb::sdl3

namespace wb::sdl3 {

// No texture is created between acquiring the command buffer and submitting it: textures are
// created by Context::createTexture before render(), the offscreen layer textures by
// prepareFrame(), and record() creates only buffers (and, for a frame prepareFrame did not see,
// counted pool textures). (SDL_CreateGPUTexture submits an internal command buffer on Vulkan.)
void Renderer::renderOwning(std::span<const FrameOutput> frames) {
  reclaimMovedSurfaces();
  {
    const detail::SceneHost::FrameScope scope(*scenes_);
    // Every texture before the command buffer exists: the scenes' and world screens', the app's
    // own (prepare), then the offscreen layers' (prepareFrame() may already have made them; then
    // this only plans).
    scenes_->beginFrame(frames, [this](WindowId id) { return windows_.contains(id) || standIns_.contains(id); });
    const auto injected = [this] {
      if (injectedFrameFailures_ == 0) return false;
      --injectedFrameFailures_;
      return true;
    };
    try {
      scenes_->prepare();
    } catch (...) {
      // Perhaps because the device is lost, and with nothing submitted no frame would ever tell.
      if (injected() || !SDL_WaitForGPUIdle(core_->device())) ++frameFailures_;
      throw;
    }
    core_->prepareEffects(frames);
    SDL_GPUCommandBuffer* cmd = injected() ? nullptr : SDL_AcquireGPUCommandBuffer(core_->device());
    if (!cmd) {
      ++frameFailures_;
      return;  // the uploads stay queued for the next frame
    }
    targets_.clear();
    bool anyWindow = false;
    for (const FrameOutput& frame : frames) {
      if (targetFor(frame.window)) continue;
      if (const auto target = acquireTarget(cmd, frame.window)) {
        targets_.emplace_back(frame.window, *target);
        anyWindow = anyWindow || !scenes_->isWorldScreen(frame.window);
      }
    }
    core_->record(cmd, frames, [this](WindowId id) { return targetFor(id); }, scenes_.get());
    targets_.clear();
    // On failure SDL_GetError() says why.
    const bool submitted = SDL_SubmitGPUCommandBuffer(cmd);
    scenes_->submitted(submitted);
    if (submitted) {
      frameFailures_ = 0;
      ++submittedFrames_;
      reachedWindow_ = anyWindow;
    } else {
      ++frameFailures_;
      forgetImages();
    }
  }
  for (const WindowId id : releases_) unclaimWindow(id);
  releases_.clear();
  scenes_->rethrow();
}

std::optional<RenderTarget> Renderer::acquireTarget(SDL_GPUCommandBuffer* cmd, WindowId id) {
  if (scenes_->isWorldScreen(id)) return scenes_->worldTarget(id);
  if (const auto it = standIns_.find(id); it != standIns_.end()) {
    if (windows_.contains(id)) notes_[id].image = it->second.texture ? Image::Got : Image::Missing;
    return it->second.texture ? std::optional(it->second) : std::nullopt;
  }
  const auto it = windows_.find(id);
  if (it == windows_.end()) return std::nullopt;
  SDL_Window* window = it->second;
  Image& image = notes_[id].image;
  image = Image::Missing;
  // No ANativeWindow (Android, between surfaceDestroyed and surfaceCreated: HOME, an activity
  // re-creation): no acquire. SDL 3.4.22's Vulkan backend, once it saw the surface lost,
  // destroys the VkSurfaceKHR and re-creates it on the next acquire; with no ANativeWindow the
  // re-creation fails and leaves the destroyed handle, which the acquire after destroys again.
  if (surfaceOf_ && !surfaceNow(window)) return std::nullopt;
  SDL_GPUTexture* texture = nullptr;
  Uint32 w = 0, h = 0;
  if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd, window, &texture, &w, &h)) {
    image = Image::Refused;
    refusal_ = SDL_GetError();
    return std::nullopt;
  }
  if (!texture) return std::nullopt;  // hidden, minimised, or its surface was lost just now
  image = Image::Got;
  return RenderTarget{texture, SDL_GetGPUSwapchainTextureFormat(core_->device(), window), w, h, true, {0, 0, 0, 1}};
}

}  // namespace wb::sdl3

namespace wb::sdl3::detail {

void RendererAccess::injectFrameFailures(Renderer& renderer, std::uint32_t n) { renderer.injectedFrameFailures_ = n; }

void RendererAccess::injectRecreateFailure(Renderer& renderer) { renderer.injectedRecreateFailure_ = true; }

void RendererAccess::followSurfaces(Renderer& renderer, std::function<void*(SDL_Window*)> of) {
  renderer.surfaceOf_ = std::move(of);
  for (const auto& [id, window] : renderer.windows_) renderer.notes_[id].surface = renderer.surfaceNow(window);
}

bool RendererAccess::surfaceMoved(const Renderer& renderer, WindowId id, SDL_Window* window) {
  if (!renderer.surfaceOf_) return false;
  void* const now = renderer.surfaceNow(window);
  const auto it = renderer.notes_.find(id);
  return now && (it == renderer.notes_.end() || it->second.surface != now);
}

bool RendererAccess::busy(const Renderer& renderer) { return renderer.scenes_ && renderer.scenes_->busy(); }

void RendererAccess::standIn(Renderer& renderer, WindowId window, const RenderTarget& target) {
  renderer.standIns_[window] = target;
}

void RendererAccess::injectLayerExtentLimit(Renderer& renderer, int px) {
  renderer.extentLimit_ = px;
  if (renderer.core_) renderer.core_->setLayerExtentLimit(px);
}

void RendererAccess::injectEffectPassFailures(Renderer& renderer, std::uint32_t n, std::uint32_t after) {
  if (renderer.core_) renderer.core_->injectEffectPassFailures(n, after);
}

void RendererAccess::injectPipelineFailures(Renderer& renderer, std::uint32_t n, std::uint32_t after) {
  if (renderer.core_) renderer.core_->injectPipelineFailures(n, after);
}

std::size_t RendererAccess::retiredTextures(const Renderer& renderer) {
  return renderer.scenes_ ? renderer.scenes_->retiredTextures() : 0;
}

std::size_t RendererAccess::worldScreens(const Renderer& renderer) {
  return renderer.scenes_ ? renderer.scenes_->worldScreens() : 0;
}

}  // namespace wb::sdl3::detail
