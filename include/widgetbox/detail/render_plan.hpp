#pragma once
// GPU-free translation of a DrawList into draws, shared by the GPU renderers (wb::sdl3 and
// wb::vulkan) and the UI shader in src/shaders/. Plain data: nothing here touches a GPU API.
#include <cmath>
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

/// Matches `flags.x` in src/shaders/ui.frag. Layer and Backdrop (3c) are not ui.frag modes: the
/// renderer draws those composites with src/shaders/layer.frag and LayerUniforms.
enum class FragMode : std::int32_t {
    Solid = 0,
    TextureRGBA = 1,
    TextureCoverage = 2,
    Sdf = 3,
    Shadow = 4,
    Layer = 5,
    Backdrop = 6,
};

/// How the shader writes colour to the target. Matches `flags.y` in src/shaders/ui.frag.
enum class OutputMode : std::int32_t {
    Encoded = 0,       // UNORM targets: the sRGB-encoded colour is stored as is
    Linear = 1,        // _SRGB targets: converted to linear, the target re-encodes on store
    LinearScaled = 2,  // float targets: linear light (scRGB-style), SDR white mapped to params[2]
};

/// What white is written as on a LinearScaled target: `sdrWhiteScale`, or 1 for one that is not finite
/// or not above 0.
inline float usableWhiteScale(float sdrWhiteScale) {
    return std::isfinite(sdrWhiteScale) && sdrWhiteScale > 0.f ? sdrWhiteScale : 1.f;
}

/// Matches the std140 VertexUniforms block in src/shaders/ui.vert.
struct VertexUniforms {
    float viewport[4];          // the target's size in px, then its origin in window px
    float turn[4]{1, 0, 0, 1};  // column-major 2x2 on clip-space xy (a pre-rotated target's turn)
};
static_assert(sizeof(VertexUniforms) == 32);

/// Matches the std140 FragmentUniforms block in src/shaders/ui.frag.
struct FragmentUniforms {
    float shadowRect[4];  // x0, y0, x1, y1 in px
    float params[4];      // x: corner radius, y: sigma, z: SDR white scale
    std::int32_t mode, output, pad0, pad1;  // FragMode, OutputMode
};
static_assert(sizeof(FragmentUniforms) == 48);

/// `owner` is the command's DrawCmd::layer (0: the window, otherwise DrawList::layers[owner - 1]):
/// the pass that draws it. `layer` is, for a Layer or Backdrop composite, the index into
/// DrawList::layers (DrawCmd::ref - 1), and 0 otherwise. A composite's `texture` is Invalid: the
/// renderer binds the layer's own textures. `command` is the index of the DrawCmd it was planned
/// from (a backdrop's capture replays draws by command index, detail::captureCommands). `filter`
/// is the command's DrawCmd::filter: the sampler the draw binds.
struct PlannedDraw {
    TextureId texture;
    Scissor scissor;
    std::uint32_t indexOffset, indexCount;
    FragmentUniforms uniforms;
    std::uint16_t owner = 0;
    std::uint16_t layer = 0;
    std::uint32_t command = 0;
    TextureFilter filter = TextureFilter::Linear;
};

/// The built-in 1x1 white texture the renderers register under this id.
inline constexpr TextureId kWhiteTexture{1};

/// Straight to premultiplied alpha in place: c = (c * a + 127) / 255.
void premultiplyRgba8(std::span<std::byte> rgba);

/// Clears `out` (keeping its capacity) and appends one PlannedDraw per drawable command, in
/// order (never merging two commands, so never across a filter). Empty, clipped-away and
/// out-of-range commands are skipped, as are Textured and SdfText commands whose texture is
/// Invalid or unknown (formatOf returns nullopt). Only an explicit kWhiteTexture id draws the
/// white texture. Every draw carries `output` and, in params[2],
/// `sdrWhiteScale` (what SDR white maps to on a LinearScaled target; a non-finite or
/// non-positive scale is 1).
/// Layer and Backdrop commands are skipped unless `effects` is true (which draws the plain content,
/// see DrawList). Then each emits a draw with mode FragMode::Layer or FragMode::Backdrop and the
/// entry's index in PlannedDraw::layer; one whose `ref` names no entry, or an entry of the other
/// kind (detail::isBackdrop), is skipped.
void planDraws(const DrawList& list, int targetW, int targetH, OutputMode output, float sdrWhiteScale,
               const std::function<std::optional<PixelFormat>(TextureId)>& formatOf,
               std::vector<PlannedDraw>& out, bool effects = false);

}  // namespace wb::detail
