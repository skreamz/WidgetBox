#include <utility>

#include "gpu_core.hpp"
#include "widgetbox/sdl3.hpp"

namespace wb::sdl3 {

Renderer::Renderer(std::unique_ptr<detail::GpuCore> core) : core_(std::move(core)) {}

Renderer::~Renderer() = default;

std::unique_ptr<Renderer> Renderer::createBorrowing(SDL_GPUDevice* device) {
  auto core = detail::GpuCore::create(device);
  if (!core) return nullptr;
  return std::unique_ptr<Renderer>(new Renderer(std::move(core)));
}

SDL_GPUDevice* Renderer::device() const { return core_->device(); }

void Renderer::beginFrame(SDL_GPUCommandBuffer* cmd) { cmd_ = cmd; }

void Renderer::setTarget(WindowId window, const RenderTarget& target) { targets_[window] = target; }

std::size_t Renderer::textureCount() const { return core_->textureCount(); }

bool Renderer::hasTexture(TextureId id) const { return core_->hasTexture(id); }

void Renderer::createTexture(TextureId id, const TextureDesc& desc, std::span<const std::byte> pixels) {
  core_->createTexture(id, desc, pixels);
}

void Renderer::updateTexture(TextureId id, int x, int y, int w, int h, std::span<const std::byte> pixels) {
  core_->updateTexture(id, x, y, w, h, pixels);
}

void Renderer::destroyTexture(TextureId id) { core_->destroyTexture(id); }

void Renderer::render(std::span<const FrameOutput> frames) {
  // Both are consumed by this call, whether or not anything is recorded.
  SDL_GPUCommandBuffer* cmd = std::exchange(cmd_, nullptr);
  const auto targets = std::exchange(targets_, {});
  if (!cmd) return;  // no beginFrame: the uploads stay queued for the next frame
  core_->record(cmd, frames, [&targets](WindowId id) -> const RenderTarget* {
    const auto it = targets.find(id);
    return it == targets.end() ? nullptr : &it->second;
  });
}

}  // namespace wb::sdl3
