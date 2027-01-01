#include "draw_plan.hpp"

#include <algorithm>

namespace wb::sdl3::detail {

bool isSrgbFormat(SDL_GPUTextureFormat f) {
  switch (f) {
    case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB:
    case SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB:
    case SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM_SRGB:
    case SDL_GPU_TEXTUREFORMAT_BC2_RGBA_UNORM_SRGB:
    case SDL_GPU_TEXTUREFORMAT_BC3_RGBA_UNORM_SRGB:
    case SDL_GPU_TEXTUREFORMAT_BC7_RGBA_UNORM_SRGB:
    case SDL_GPU_TEXTUREFORMAT_ASTC_4x4_UNORM_SRGB:
    case SDL_GPU_TEXTUREFORMAT_ASTC_5x4_UNORM_SRGB:
    case SDL_GPU_TEXTUREFORMAT_ASTC_5x5_UNORM_SRGB:
    case SDL_GPU_TEXTUREFORMAT_ASTC_6x5_UNORM_SRGB:
    case SDL_GPU_TEXTUREFORMAT_ASTC_6x6_UNORM_SRGB:
    case SDL_GPU_TEXTUREFORMAT_ASTC_8x5_UNORM_SRGB:
    case SDL_GPU_TEXTUREFORMAT_ASTC_8x6_UNORM_SRGB:
    case SDL_GPU_TEXTUREFORMAT_ASTC_8x8_UNORM_SRGB:
    case SDL_GPU_TEXTUREFORMAT_ASTC_10x5_UNORM_SRGB:
    case SDL_GPU_TEXTUREFORMAT_ASTC_10x6_UNORM_SRGB:
    case SDL_GPU_TEXTUREFORMAT_ASTC_10x8_UNORM_SRGB:
    case SDL_GPU_TEXTUREFORMAT_ASTC_10x10_UNORM_SRGB:
    case SDL_GPU_TEXTUREFORMAT_ASTC_12x10_UNORM_SRGB:
    case SDL_GPU_TEXTUREFORMAT_ASTC_12x12_UNORM_SRGB: return true;
    default: return false;
  }
}

OutputMode outputModeOf(SDL_GPUTextureFormat f) {
  switch (f) {
    case SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT:
    case SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT:
    case SDL_GPU_TEXTUREFORMAT_R11G11B10_UFLOAT: return OutputMode::LinearScaled;
    default: return isSrgbFormat(f) ? OutputMode::Linear : OutputMode::Encoded;
  }
}

bool UploadQueue::add(TextureId id, const TextureDesc& desc, int x, int y, int w, int h,
                      std::span<const std::byte> px) {
  if (w <= 0 || h <= 0 || x < 0 || y < 0) return false;
  if (static_cast<long long>(x) + w > desc.width || static_cast<long long>(y) + h > desc.height) return false;
  if (px.size() != static_cast<std::size_t>(w) * static_cast<std::size_t>(h) *
                       static_cast<std::size_t>(bytesPerPixel(desc.format)))
    return false;
  const bool full = x == 0 && y == 0 && w == desc.width && h == desc.height;
  if (full) forget(id);
  PendingUpload u{id, x, y, w, h, std::vector<std::byte>(px.begin(), px.end()), full};
  if (desc.format == PixelFormat::RGBA8) premultiplyRgba8(u.pixels);
  bytes_ += u.pixels.size();
  items_.push_back(std::move(u));
  return true;
}

void UploadQueue::forget(TextureId id) {
  std::erase_if(items_, [&](const PendingUpload& u) {
    if (u.id != id) return false;
    bytes_ -= u.pixels.size();
    return true;
  });
}

void UploadQueue::clear() {
  items_.clear();
  bytes_ = 0;
}

}  // namespace wb::sdl3::detail
