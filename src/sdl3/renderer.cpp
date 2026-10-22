#include <cstdint>
#include <map>
#include <string>
#include <utility>

#include "gpu_core.hpp"
#include "shaders.hpp"
#include "widgetbox/sdl3.hpp"

namespace wb::sdl3 {

Renderer::Renderer(std::unique_ptr<detail::GpuCore> core, bool owning)
    : core_(std::move(core)), owning_(owning) {}

Renderer::~Renderer() {
  if (!owning_) return;
  SDL_GPUDevice* device = core_->device();
  SDL_WaitForGPUIdle(device);
  core_.reset();  // releases its GPU objects while the device is alive
  for (const auto& [id, window] : windows_) SDL_ReleaseWindowFromGPUDevice(device, window);
  SDL_DestroyGPUDevice(device);
}

std::unique_ptr<Renderer> Renderer::createOwning(const RendererOptions& options) {
  SDL_GPUDevice* device = SDL_CreateGPUDevice(detail::kShaderFormats, options.debug, options.driver);
  if (!device) return nullptr;
  auto core = detail::GpuCore::create(device);
  if (!core) {
    const std::string error = SDL_GetError();  // destroying the device may overwrite it
    SDL_DestroyGPUDevice(device);
    SDL_SetError("%s", error.c_str());
    return nullptr;
  }
  return std::unique_ptr<Renderer>(new Renderer(std::move(core), true));
}

bool Renderer::claimWindow(WindowId id, SDL_Window* window) {
  if (!owning_) return SDL_SetError("wb::sdl3: claimWindow needs an owning renderer");
  if (!window) return SDL_SetError("wb::sdl3: claimWindow needs a window");
  const auto existing = windows_.find(id);
  if (existing != windows_.end()) {
    if (existing->second == window) return true;
    releaseWindow(id);
  }
  SDL_GPUDevice* device = core_->device();
  if (!SDL_ClaimWindowForGPUDevice(device, window)) return false;
  if (!SDL_SetGPUSwapchainParameters(device, window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR,
                                     SDL_GPU_PRESENTMODE_VSYNC)) {
    const std::string error = SDL_GetError();
    SDL_ReleaseWindowFromGPUDevice(device, window);
    return SDL_SetError("%s", error.c_str());
  }
  windows_[id] = window;
  return true;
}

void Renderer::releaseWindow(WindowId id) {
  const auto it = windows_.find(id);
  if (it == windows_.end()) return;
  // A frame in flight may still present this window's swapchain image.
  SDL_WaitForGPUIdle(core_->device());
  SDL_ReleaseWindowFromGPUDevice(core_->device(), it->second);
  windows_.erase(it);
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

SDL_GPUDevice* Renderer::device() const { return core_->device(); }

void Renderer::beginFrame(SDL_GPUCommandBuffer* cmd) {
  if (!owning_) cmd_ = cmd;
}

void Renderer::setTarget(WindowId window, const RenderTarget& target) {
  if (!owning_) targets_[window] = target;
}

std::size_t Renderer::textureCount() const { return core_->textureCount(); }

bool Renderer::hasTexture(TextureId id) const { return core_->hasTexture(id); }

std::uint64_t Renderer::gpuTexturesCreated() const { return core_->texturesCreated(); }

void Renderer::createTexture(TextureId id, const TextureDesc& desc, std::span<const std::byte> pixels) {
  // cmd_ is set only in borrowing mode, between beginFrame and the end of render(). The texture is
  // still created, so the frame draws, but SDL_CreateGPUTexture may submit while the host's `cmd`
  // is open (see "Frame order" in sdl3.hpp). Logged at ERROR, which SDL shows by default.
  if (cmd_ && !std::exchange(warnedLateTexture_, true))
    SDL_LogError(SDL_LOG_CATEGORY_GPU,
                "wb::sdl3: texture created while the host's command buffer is open; call "
                "Context::prepareFrame() before acquiring it (see sdl3.hpp)");
  core_->createTexture(id, desc, pixels);
}

void Renderer::updateTexture(TextureId id, int x, int y, int w, int h, std::span<const std::byte> pixels) {
  core_->updateTexture(id, x, y, w, h, pixels);
}

void Renderer::destroyTexture(TextureId id) { core_->destroyTexture(id); }

void Renderer::setExternalTexture(TextureId id, SDL_GPUTexture* texture) {
  if (id == TextureId::Invalid || id == TextureId{1}) {
    SDL_SetError("wb::sdl3: setExternalTexture needs a user texture id (not Invalid or 1)");
    return;
  }
  core_->setExternal(id, texture);
}

bool Renderer::hasExternalTexture(TextureId id) const { return core_->hasExternal(id); }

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

void Renderer::waitIdle() { SDL_WaitForGPUIdle(device()); }

void Renderer::render(std::span<const FrameOutput> frames) {
  if (owning_) {
    if (!paused_) renderOwning(frames);  // paused: nothing acquired, the uploads stay queued
    return;
  }
  // Both are consumed by this call, whether or not anything is recorded.
  SDL_GPUCommandBuffer* cmd = std::exchange(cmd_, nullptr);
  const auto targets = std::exchange(targets_, {});
  if (!cmd || paused_) return;  // no beginFrame, or paused: the uploads stay queued for the next frame
  core_->record(cmd, frames, [&targets](WindowId id) -> const RenderTarget* {
    const auto it = targets.find(id);
    return it == targets.end() ? nullptr : &it->second;
  });
}

}  // namespace wb::sdl3

namespace wb::sdl3 {

// No texture is created between acquiring the command buffer and submitting it: textures are
// created by Context::createTexture before render(), and record() only creates buffers and
// pipelines. (SDL_CreateGPUTexture submits an internal command buffer on Vulkan.)
void Renderer::renderOwning(std::span<const FrameOutput> frames) {
  SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(core_->device());
  if (!cmd) return;  // the uploads stay queued for the next frame
  std::map<WindowId, RenderTarget> targets;
  for (const FrameOutput& frame : frames) {
    if (!windows_.contains(frame.window) || targets.contains(frame.window)) continue;
    SDL_GPUTexture* texture = nullptr;
    Uint32 w = 0, h = 0;
    if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd, windows_.at(frame.window), &texture, &w, &h) || !texture)
      continue;  // minimized, or the swapchain is unavailable (SDL_GetError() says why)
    targets[frame.window] = {texture, SDL_GetGPUSwapchainTextureFormat(core_->device(), windows_.at(frame.window)),
                             w, h, true, {0, 0, 0, 1}};
  }
  core_->record(cmd, frames, [&targets](WindowId id) -> const RenderTarget* {
    const auto it = targets.find(id);
    return it == targets.end() ? nullptr : &it->second;
  });
  SDL_SubmitGPUCommandBuffer(cmd);  // on failure SDL_GetError() says why
}

}  // namespace wb::sdl3
