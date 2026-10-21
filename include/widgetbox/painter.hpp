#pragma once

#include <span>
#include <vector>

#include "widgetbox/color.hpp"
#include "widgetbox/draw.hpp"
#include "widgetbox/geometry.hpp"

namespace wb {

// Turns shapes into anti-aliased triangles in physical pixels. All Rect inputs are logical
// and are multiplied by the scale. Degenerate input (non-positive size) emits nothing.
class Painter {
public:
    Painter(DrawList& list, float scale, Rect viewportLogical);

    void fillRect(Rect r, Color c);
    // radius <= 0 behaves like fillRect; radius is clamped to half the smaller side.
    void fillRoundedRect(Rect r, float radius, Color c);
    // The stroke lies inside `r` (like a CSS border); the outer edge matches fillRoundedRect.
    void strokeRoundedRect(Rect r, float radius, float width, Color c);
    // Quad expanded by `blur` on every side. Vertex uv = pixel offset from the shadow rect's center.
    void shadow(Rect r, float radius, float blur, Vec2 offset, Color c);
    void image(TextureId tex, Rect dst, Rect uv, Color tint = {255, 255, 255, 255});
    // slicePx: border sizes in texture pixels; also used as the logical corner sizes on dst
    // (shrunk proportionally if dst is smaller than the borders).
    void nineSlice(TextureId tex, Rect dst, Insets slicePx, Size textureSize,
                   Color tint = {255, 255, 255, 255});
    void glyphs(TextureId atlas, std::span<const Rect> dst, std::span<const Rect> uv, Color c,
                Effect effect = Effect::Textured);

    void pushClip(Rect r);
    void popClip();
    float scale() const { return scale_; }

private:
    void ensureCmd(TextureId tex, Effect effect, Vec2 shadowParams);
    std::uint32_t addVertex(Vec2 pos, Vec2 uv, std::uint32_t color);
    void addTri(std::uint32_t a, std::uint32_t b, std::uint32_t c);
    void addQuadPx(Rect px, Rect uv, std::uint32_t color);
    void fillPolygon(const std::vector<Vec2>& pts, float insetPx, Color c);

    DrawList* list_;
    float scale_;
    std::vector<Rect> clips_;  // physical pixels; never empty
};

}  // namespace wb
