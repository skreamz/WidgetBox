#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <SDL3/SDL_gpu.h>

#include "widgetbox/backend.hpp"
#include "widgetbox/detail/render_plan.hpp"

// The staged texture upload queue and the SDL_GPU target-format query. The draw planner itself is
// shared with the other renderers (widgetbox/detail/render_plan.hpp); nothing here touches
// SDL_GPU objects.
namespace wb::sdl3::detail {

// The shared planner (widgetbox/detail/render_plan.hpp), under the names this renderer uses.
using wb::detail::FragmentUniforms;
using wb::detail::FragMode;
using wb::detail::kWhiteTexture;
using wb::detail::OutputMode;
using wb::detail::PlannedDraw;
using wb::detail::planDraws;
using wb::detail::premultiplyRgba8;
using wb::detail::Scissor;
using wb::detail::scissorFor;

bool isSrgbFormat(SDL_GPUTextureFormat);
// What the shaders write into a target of this format, as wb::vulkan::detail::outputModeFor has it:
// Linear for the sRGB formats, LinearScaled for the float formats with three or four channels, and
// Encoded for every other one. That includes the float formats with fewer channels, which
// wb::vulkan refuses.
OutputMode outputModeOf(SDL_GPUTextureFormat f);

struct PendingUpload {
  TextureId id;
  int x, y, w, h;
  std::vector<std::byte> pixels;
  bool cycle;  // covers the whole texture: the GPU copy may be cycled
};

class UploadQueue {
public:
  // Copies the pixels (premultiplying RGBA8). A region exactly covering the whole texture drops
  // earlier entries for `id` and sets `cycle`. Returns false and stores nothing when the region is
  // empty, negative or outside the texture, or px.size() != w * h * bytesPerPixel(format).
  bool add(TextureId, const TextureDesc&, int x, int y, int w, int h, std::span<const std::byte> px);
  void forget(TextureId);
  std::span<const PendingUpload> pending() const { return items_; }
  std::size_t totalBytes() const { return bytes_; }
  void clear();

private:
  std::vector<PendingUpload> items_;
  std::size_t bytes_ = 0;
};

}  // namespace wb::sdl3::detail
