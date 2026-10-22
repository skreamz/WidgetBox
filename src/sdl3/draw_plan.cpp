#include "draw_plan.hpp"

#include <algorithm>
#include <cmath>

namespace wb::sdl3::detail {

namespace {
int clampToInt(float v, int hi) { return static_cast<int>(std::clamp(v, 0.f, static_cast<float>(hi))); }
}  // namespace

std::optional<Scissor> scissorFor(Rect r, int targetW, int targetH) {
  if (targetW <= 0 || targetH <= 0) return std::nullopt;
  const float right = r.x + r.w, bottom = r.y + r.h;
  if (std::isnan(r.x) || std::isnan(r.y) || std::isnan(r.w) || std::isnan(r.h) || std::isnan(right) ||
      std::isnan(bottom) || !(r.w > 0.f) || !(r.h > 0.f))
    return std::nullopt;
  // Clamp as floats first so huge or infinite values never hit a float-to-int conversion.
  const int x0 = clampToInt(std::floor(r.x), targetW), y0 = clampToInt(std::floor(r.y), targetH);
  const int x1 = clampToInt(std::ceil(right), targetW), y1 = clampToInt(std::ceil(bottom), targetH);
  if (x1 <= x0 || y1 <= y0) return std::nullopt;
  return Scissor{x0, y0, x1 - x0, y1 - y0};
}

std::vector<PlannedDraw> planDraws(const DrawList& list, int targetW, int targetH, bool outputLinear,
                                   const std::function<std::optional<PixelFormat>(TextureId)>& formatOf) {
  std::vector<PlannedDraw> out;
  out.reserve(list.commands.size());
  const std::uint64_t indexCount = list.indices.size();
  for (const DrawCmd& c : list.commands) {
    if (c.indexCount == 0) continue;
    if (std::uint64_t{c.indexOffset} + c.indexCount > indexCount) continue;
    const auto sc = scissorFor(c.clip, targetW, targetH);
    if (!sc) continue;

    PlannedDraw d{};
    d.texture = kWhiteTexture;
    d.scissor = *sc;
    d.indexOffset = c.indexOffset;
    d.indexCount = c.indexCount;
    d.uniforms.outputLinear = outputLinear ? 1 : 0;

    std::optional<PixelFormat> fmt;
    if (c.effect == Effect::Textured || c.effect == Effect::SdfText) {
      // Unknown or Invalid textures skip the draw; only an explicit white texture id is the
      // built-in RGBA texture.
      if (c.texture == kWhiteTexture) fmt = formatOf(c.texture).value_or(PixelFormat::RGBA8);
      else if (c.texture != TextureId::Invalid) fmt = formatOf(c.texture);
      if (!fmt) continue;
      d.texture = c.texture;
    }
    switch (c.effect) {
      case Effect::Solid: d.uniforms.mode = static_cast<std::int32_t>(FragMode::Solid); break;
      case Effect::Textured:
        d.uniforms.mode = static_cast<std::int32_t>(
            fmt && *fmt == PixelFormat::R8 ? FragMode::TextureCoverage : FragMode::TextureRGBA);
        break;
      case Effect::SdfText: d.uniforms.mode = static_cast<std::int32_t>(FragMode::Sdf); break;
      case Effect::Shadow: {
        d.uniforms.mode = static_cast<std::int32_t>(FragMode::Shadow);
        const Rect& s = c.shadowRect;
        d.uniforms.shadowRect[0] = s.x;
        d.uniforms.shadowRect[1] = s.y;
        d.uniforms.shadowRect[2] = s.x + s.w;
        d.uniforms.shadowRect[3] = s.y + s.h;
        const float radius = c.shadowParams.x, blur = c.shadowParams.y;
        d.uniforms.params[0] = radius > 0.f ? radius : 0.f;  // also maps NaN to 0
        d.uniforms.params[1] = blur > 0.f ? blur * 0.5f : 0.f;
        break;
      }
    }
    out.push_back(d);
  }
  return out;
}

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

void premultiplyRgba8(std::span<std::byte> rgba) {
  for (std::size_t i = 0; i + 3 < rgba.size(); i += 4) {
    const unsigned a = std::to_integer<unsigned>(rgba[i + 3]);
    for (std::size_t k = 0; k < 3; ++k) {
      const unsigned c = std::to_integer<unsigned>(rgba[i + k]);
      rgba[i + k] = static_cast<std::byte>((c * a + 127) / 255);
    }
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
