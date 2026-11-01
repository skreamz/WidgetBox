#pragma once
// GPU-free translation of a DrawList into draws, shared by the GPU renderers (wb::sdl3 and
// wb::vulkan) and the UI shader in src/shaders/. Plain data: nothing here touches a GPU API.
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <vector>

#include "widgetbox/backend.hpp"
#include "widgetbox/draw.hpp"
#include "widgetbox/geometry.hpp"

namespace wb::detail {

struct Scissor {
    int x, y, w, h;
};

/// Rounds the clip outward to whole pixels, then clamps to the target. nullopt when the result is
/// empty or any input is NaN.
std::optional<Scissor> scissorFor(Rect clipPx, int targetW, int targetH);

/// Matches `flags.x` in src/shaders/ui.frag.
enum class FragMode : std::int32_t { Solid = 0, TextureRGBA = 1, TextureCoverage = 2, Sdf = 3, Shadow = 4 };

/// How the shader writes colour to the target. Matches `flags.y` in src/shaders/ui.frag.
enum class OutputMode : std::int32_t {
    Encoded = 0,       // UNORM targets: the sRGB-encoded colour is stored as is
    Linear = 1,        // _SRGB targets: converted to linear, the target re-encodes on store
    LinearScaled = 2,  // float targets: linear light (scRGB-style), SDR white mapped to params[2]
};

/// Matches the std140 FragmentUniforms block in src/shaders/ui.frag.
struct FragmentUniforms {
    float shadowRect[4];  // x0, y0, x1, y1 in px
    float params[4];      // x: corner radius, y: sigma, z: SDR white scale
    std::int32_t mode, output, pad0, pad1;  // FragMode, OutputMode
};
static_assert(sizeof(FragmentUniforms) == 48);

struct PlannedDraw {
    TextureId texture;
    Scissor scissor;
    std::uint32_t indexOffset, indexCount;
    FragmentUniforms uniforms;
};

/// The built-in 1x1 white texture the renderers register under this id.
inline constexpr TextureId kWhiteTexture{1};

/// Straight to premultiplied alpha in place: c = (c * a + 127) / 255.
void premultiplyRgba8(std::span<std::byte> rgba);

/// Clears `out` (keeping its capacity) and appends one PlannedDraw per drawable command, in
/// order. Empty, clipped-away and out-of-range commands are skipped, as are Textured and SdfText
/// commands whose texture is Invalid or unknown (formatOf returns nullopt). Only an explicit
/// kWhiteTexture id draws the white texture. Every draw carries `output` and, in params[2],
/// `sdrWhiteScale` (what SDR white maps to on a LinearScaled target; a non-finite or
/// non-positive scale is 1).
void planDraws(const DrawList& list, int targetW, int targetH, OutputMode output, float sdrWhiteScale,
               const std::function<std::optional<PixelFormat>(TextureId)>& formatOf,
               std::vector<PlannedDraw>& out);

}  // namespace wb::detail
