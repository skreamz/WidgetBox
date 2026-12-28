#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "widgetbox/effects.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/texture_id.hpp"

namespace wb {

/// @addtogroup app
/// @{

/// Textured with an R8 texture: the texel is coverage. Backends sample it as (1, 1, 1, r) * vertex
/// color (tinting is via the vertex color). Atlases of plain glyphs are R8. The backend chooses coverage or
/// RGBA sampling from the texture's registered format (PixelFormat), so there is no separate
/// Effect for coverage.
/// Layer and Backdrop are composites: Layer draws the layer DrawList::layers[ref - 1]
/// with its effects, Backdrop draws the blurred window behind it (see the ordering contract on
/// DrawList). A renderer that knows no layers skips both kinds.
enum class Effect : std::uint8_t { Solid, Textured, SdfText, Shadow, Layer, Backdrop };

/// Positions are physical pixels. `color` is Color::packABGR().
struct Vertex {
    Vec2 pos;
    Vec2 uv;
    std::uint32_t color{};
};

/// `clip` is in physical pixels. It may be fractional; backends round it outward to whole pixels
/// when using it as a scissor rect.
/// Effect::Shadow only: `shadowRect` is the un-expanded shadow rect (offset already applied) and
/// `shadowParams` = {corner radius, blur}, all in the shadow's own frame: physical pixels before
/// any Painter transform. `blur` has CSS box-shadow semantics (Gaussian sigma = blur / 2); the quad
/// is expanded by 1.5 * blur (3 sigma) on every side. Each Shadow vertex carries in `uv` its offset
/// from the shadow rect's centre in that same frame. Backends evaluate the blurred rounded rect at
/// the interpolated `uv` against a rect of shadowRect's size centred at 0 (never from vertex
/// positions), so a transform that moves, scales or rotates the quad's positions moves, scales or
/// rotates the shadow with it. shadowRect's position is where its centre lands (for an
/// untransformed shadow, the rect itself in physical pixels). Every Shadow draw is its own DrawCmd
/// (they never merge).
/// `layer` is the layer whose content this command is: 0 is the window, otherwise
/// DrawList::layers[layer - 1]. `ref` is, for Layer and Backdrop commands, the index into
/// DrawList::layers plus 1 (0 for every other command).
/// `filter` is how a Textured or SdfText command samples its texture (Linear by default); the
/// Painter never merges commands across it. Commands that sample no texture keep Linear.
///
/// Effect::Layer geometry: a quad over the layer's rect with `uv` 0..1 across the layer texture, or,
/// with a deform, a gridX x gridY mesh (row-major from the top-left, (gridX + 1) * (gridY + 1)
/// vertices) whose positions are already displaced (detail::deformOffset) while its `uv` stay on
/// the undeformed grid. Its vertex colour is white times the layer's opacity (LayerFx::opacity).
/// Effect::Backdrop geometry: a quad over the backdrop's rect, its `uv` the vertex position in
/// window pixels; the rounded rect (LayerFx::backdropRect, backdropRadiusPx) clips it.
struct DrawCmd {
    TextureId texture{TextureId::Invalid};
    Effect effect{Effect::Solid};
    Rect clip{};
    std::uint32_t indexOffset{}, indexCount{};
    Vec2 shadowParams{};
    Rect shadowRect{};
    std::uint16_t layer = 0;
    std::uint16_t ref = 0;
    TextureFilter filter = TextureFilter::Linear;
};

/// A whole-pixel rect in window pixels.
struct IRect {
    int x = 0, y = 0, w = 0, h = 0;
    friend bool operator==(const IRect&, const IRect&) = default;
};

/// The largest layer texture per axis, in pixels: a layer rect is clamped to it.
inline constexpr int kMaxLayerExtent = 8192;

/// How a layer is composited (or, for a Backdrop entry, how the backdrop is drawn). A kind field
/// is 0xff when that slot is unset, and otherwise the slot's kind (SpreadKind, ColorEffectKind,
/// DeformKind) as a number. Lengths are converted to physical pixels at paint by `scale` (the
/// Painter's raster scale): spreadFx.radius and offset, colorFx.width, and the backdrop fields.
/// The deform itself is already applied to the composite's mesh. `time` is Context::time() at
/// paint, in seconds. `opacity` is the opacity in effect where the layer began (ancestors times
/// the widget's own): group opacity, also in the composite's vertex colour. The backdrop fields
/// are used only by Backdrop commands: `backdrop` (radius and cornerRadius in pixels),
/// `backdropRect` (window pixels) and `backdropRadiusPx` (the rect's corner radius).
/// `frame` (a layer's only) is the widget's unclipped frame in window pixels: its bounds mapped to
/// the device (the bounding box under a transform), padded by the spread's reach in whole pixels
/// as DrawLayer::rect is, but neither clipped nor clamped. Effect patterns are anchored to it, not
/// to the clipped rect: the deform's uv and size, Dissolve's cells, Shine's band and a custom
/// shader's `rect`, so they stay put while a clip or the window edge cuts the layer.
struct LayerFx {
    std::uint8_t spread = 0xff, color = 0xff, deform = 0xff;
    SpreadEffect spreadFx{};
    ColorEffect colorFx{};
    ShaderId shader = ShaderId::Invalid;
    std::array<float, 16> shaderParams{};
    std::array<TextureId, 2> shaderTextures{};
    float opacity = 1;
    float time = 0;
    float scale = 1;
    BackdropBlur backdrop{};
    Rect backdropRect{};
    float backdropRadiusPx = 0;
    Rect frame{};
    friend bool operator==(const LayerFx&, const LayerFx&) = default;
};

/// An offscreen layer (or a backdrop) of a DrawList.
/// - `key` is the widget's stable serial (Widget::serial()), never an address; 0 for a backdrop.
/// - `contentHash` is a 64-bit FNV-1a over the layer's content (its vertices, indices and
///   commands, rebased to the rect's origin, and the hashes of the layers composited inside it),
///   so a pure whole-pixel move keeps it. 0 for a backdrop.
/// - `rect` is the layer texture's pixel rect in window pixels: the content's device bounds
///   rounded out, intersected with the clip, padded by the spread's reach in pixels, then clamped
///   to the viewport padded the same way and to kMaxLayerExtent per axis. For a backdrop, the
///   backdrop's rect rounded out and intersected with the clip.
/// - `parent` is the layer this one is composited into (0: the window; otherwise index + 1), and
///   `depth` the number of layers enclosing it (0: composited into the window).
struct DrawLayer {
    std::uint64_t key = 0;
    std::uint64_t contentHash = 0;
    IRect rect{};
    std::uint16_t parent = 0;
    std::uint16_t depth = 0;
    LayerFx fx{};
};

/// Ordering contract:
/// - A layer's content commands are contiguous and come before its Layer command.
/// - The Layer command belongs to the parent layer (its `layer` is the DrawLayer's `parent`).
/// - Nested layers nest their ranges, and `layers` records them deepest first (a layer is added
///   when it ends).
/// - A Backdrop command and its entry belong to the layer being drawn when it was emitted, and
///   come before the widget's own drawing.
/// Drawing every command except Layer and Backdrop in order is the plain content, so a renderer
/// that knows no layers only skips those two kinds. A list without effects has no layers and
/// every command's `layer` and `ref` are 0.
struct DrawList {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<DrawCmd> commands;
    std::vector<DrawLayer> layers;

    void clear() {
        vertices.clear();
        indices.clear();
        commands.clear();
        layers.clear();
    }
};

/// @}

}  // namespace wb
