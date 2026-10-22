#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <vector>

#include <SDL3/SDL_gpu.h>

#include "widgetbox/backend.hpp"
#include "widgetbox/draw.hpp"
#include "widgetbox/geometry.hpp"

// GPU-free translation of a DrawList into batches, and the staged texture upload queue. The SDL_GPU
// renderer consumes both; nothing here touches SDL_GPU objects.
namespace wb::sdl3::detail {

struct Scissor {
  int x, y, w, h;
};

// Rounds the clip outward to whole pixels, then clamps to the target. nullopt when the result is
// empty or any input is NaN.
std::optional<Scissor> scissorFor(Rect clipPx, int targetW, int targetH);

// Matches `flags.x` in shaders/ui.frag.
enum class FragMode : std::int32_t { Solid = 0, TextureRGBA = 1, TextureCoverage = 2, Sdf = 3, Shadow = 4 };

// Matches the std140 FragmentUniforms block in shaders/ui.frag.
struct FragmentUniforms {
  float shadowRect[4];  // x0, y0, x1, y1 in px
  float params[4];      // x: corner radius, y: sigma
  std::int32_t mode, outputLinear, pad0, pad1;
};
static_assert(sizeof(FragmentUniforms) == 48);

struct PlannedDraw {
  TextureId texture;
  Scissor scissor;
  std::uint32_t indexOffset, indexCount;
  FragmentUniforms uniforms;
};

// The built-in 1x1 white texture the renderer registers under this id.
inline constexpr TextureId kWhiteTexture{1};

// One PlannedDraw per drawable command, in order. Empty, clipped-away and out-of-range commands
// are skipped, as are Textured and SdfText commands whose texture is Invalid or unknown (formatOf
// returns nullopt). Only an explicit kWhiteTexture id draws the white texture.
std::vector<PlannedDraw> planDraws(const DrawList&, int targetW, int targetH, bool outputLinear,
                                   const std::function<std::optional<PixelFormat>(TextureId)>& formatOf);

bool isSrgbFormat(SDL_GPUTextureFormat);

// Straight to premultiplied alpha in place: c = (c * a + 127) / 255.
void premultiplyRgba8(std::span<std::byte> rgba);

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
