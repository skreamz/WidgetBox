#pragma once

#include <cstdint>
#include <vector>

#include "widgetbox/geometry.hpp"

namespace wb {

// `Invalid` (not `None`): X11 defines a `None` macro.
enum class TextureId : std::uint32_t { Invalid = 0 };

// Textured with an R8 texture: the texel is coverage. Backends sample it as (1, 1, 1, r) * vertex
// color (tinting is via the vertex color). Glyph atlases are R8. The backend chooses coverage or
// RGBA sampling from the texture's registered format (PixelFormat), so there is no separate
// Effect for coverage.
enum class Effect : std::uint8_t { Solid, Textured, SdfText, Shadow };

// Positions are physical pixels. `color` is Color::packABGR().
struct Vertex {
    Vec2 pos;
    Vec2 uv;
    std::uint32_t color{};
};

// `clip` is in physical pixels. It may be fractional; backends round it outward to whole pixels
// when using it as a scissor rect.
// Effect::Shadow only: `shadowRect` is the un-expanded shadow rect (offset already applied) and
// `shadowParams` = {corner radius, blur}, all in the shadow's own frame: physical pixels before
// any Painter transform. `blur` has CSS box-shadow semantics (Gaussian sigma = blur / 2); the quad
// is expanded by 1.5 * blur (3 sigma) on every side. Each Shadow vertex carries in `uv` its offset
// from the shadow rect's centre in that same frame. Backends evaluate the blurred rounded rect at
// the interpolated `uv` against a rect of shadowRect's size centred at 0 (never from vertex
// positions), so a transform that moves, scales or rotates the quad's positions moves, scales or
// rotates the shadow with it. shadowRect's position is where its centre lands (for an
// untransformed shadow, the rect itself in physical pixels). Every Shadow draw is its own DrawCmd
// (they never merge).
struct DrawCmd {
    TextureId texture{TextureId::Invalid};
    Effect effect{Effect::Solid};
    Rect clip{};
    std::uint32_t indexOffset{}, indexCount{};
    Vec2 shadowParams{};
    Rect shadowRect{};
};

struct DrawList {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<DrawCmd> commands;

    void clear() {
        vertices.clear();
        indices.clear();
        commands.clear();
    }
};

}  // namespace wb
