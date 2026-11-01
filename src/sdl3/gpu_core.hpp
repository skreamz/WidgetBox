#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <vector>

#include <SDL3/SDL_gpu.h>

#include "draw_plan.hpp"
#include "widgetbox/backend.hpp"
#include "widgetbox/sdl3.hpp"

namespace wb::sdl3::detail {

// The device-level half of the renderer, shared by the owning and borrowing front-ends: GPU
// textures, the staged uploads, the vertex/index/transfer buffers, the pipelines (one per
// target format) and the recording of a frame into a caller's command buffer.
class GpuCore {
public:
  // Null (with SDL_SetError) if the device is null, supports no embedded shader format, or a
  // shader or the sampler cannot be created.
  static std::unique_ptr<GpuCore> create(SDL_GPUDevice* device);
  ~GpuCore();
  GpuCore(const GpuCore&) = delete;
  GpuCore& operator=(const GpuCore&) = delete;

  SDL_GPUDevice* device() const { return device_; }

  // Mirror RendererBackend. Uploads are staged and land in the next record().
  void createTexture(TextureId, const TextureDesc&, std::span<const std::byte> pixels);
  void updateTexture(TextureId, int x, int y, int w, int h, std::span<const std::byte> pixels);
  void destroyTexture(TextureId);
  std::size_t textureCount() const { return textures_.size(); }
  bool hasTexture(TextureId id) const { return textures_.contains(id); }
  // Binds a host texture under `id` (never released here), replacing and releasing a texture
  // this core created under `id` and dropping its queued uploads. Null unbinds. destroyTexture
  // and createTexture on the id unbind it too.
  void setExternal(TextureId id, SDL_GPUTexture* texture);
  bool hasExternal(TextureId id) const { return externals_.contains(id); }
  // Successful SDL_CreateGPUTexture calls made by createTexture (not the fallback white texture).
  std::uint64_t texturesCreated() const { return texturesCreated_; }

  // Records the staged uploads and every frame that has a target into `cmd`: one copy pass,
  // then one render pass per frame. Frames whose target is null or has no texture are skipped.
  // A clearing target is always cleared, even when its geometry cannot be recorded (zero size,
  // no pipeline, buffer or vertex-count failure). No pass may be open on `cmd`.
  void record(SDL_GPUCommandBuffer* cmd, std::span<const FrameOutput> frames,
              const std::function<const RenderTarget*(WindowId)>& targetOf);

private:
  struct Texture {
    TextureDesc desc;
    SDL_GPUTexture* gpu;
  };
  struct Buffer {
    SDL_GPUBuffer* buffer = nullptr;
    std::uint32_t capacity = 0;
  };

  explicit GpuCore(SDL_GPUDevice* device) : device_(device) {}
  void clearOnly(SDL_GPUCommandBuffer*, std::span<const FrameOutput>,
                 const std::function<const RenderTarget*(WindowId)>&);
  SDL_GPUGraphicsPipeline* pipelineFor(SDL_GPUTextureFormat);
  bool reserve(Buffer&, SDL_GPUBufferUsageFlags, std::uint64_t bytes);
  bool reserveTransfer(std::uint64_t bytes);
  SDL_GPUTexture* textureFor(TextureId) const;

  SDL_GPUDevice* device_;
  SDL_GPUShader* vertexShader_ = nullptr;
  SDL_GPUShader* fragmentShader_ = nullptr;
  SDL_GPUSampler* sampler_ = nullptr;
  // Bound when a draw names kWhiteTexture and the host never registered it.
  SDL_GPUTexture* fallbackWhite_ = nullptr;
  bool fallbackUploaded_ = false;
  std::map<SDL_GPUTextureFormat, SDL_GPUGraphicsPipeline*> pipelines_;
  std::map<TextureId, Texture> textures_;
  std::map<TextureId, SDL_GPUTexture*> externals_;  // host textures, sampled as RGBA8, never released
  UploadQueue uploads_;
  // One plan per render pass of record(), reused frame to frame so planning does not allocate
  // once the vectors have grown. Inner vectors move with their buffers when this one grows.
  std::vector<std::vector<PlannedDraw>> plans_;
  Buffer vertices_, indices_;
  SDL_GPUTransferBuffer* transfer_ = nullptr;
  std::uint32_t transferCapacity_ = 0;
  std::uint64_t texturesCreated_ = 0;
};

}  // namespace wb::sdl3::detail
