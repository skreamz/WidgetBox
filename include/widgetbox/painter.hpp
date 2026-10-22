#pragma once

#include <span>
#include <vector>

#include "widgetbox/color.hpp"
#include "widgetbox/draw.hpp"
#include "widgetbox/geometry.hpp"

namespace wb {

struct GlyphRun;

// Turns shapes into anti-aliased triangles in physical pixels. All Rect inputs are layout units,
// multiplied by scale (dpiScale * userScale). Degenerate input (non-positive size) emits nothing.
class Painter {
public:
    // `viewport` is the initial clip, in layout units.
    Painter(DrawList& list, float scale, Rect viewport);

    // Pixel-aligned quad, not anti-aliased by design (use fillRoundedRect for AA edges).
    void fillRect(Rect r, Color c);
    // radius <= 0 behaves like fillRect; radius is clamped to half the smaller side.
    void fillRoundedRect(Rect r, float radius, Color c);
    // The stroke lies inside `r` (like a CSS border); the outer edge matches fillRoundedRect.
    void strokeRoundedRect(Rect r, float radius, float width, Color c);
    // `blur` follows CSS box-shadow semantics (sigma = blur / 2); the quad is expanded by
    // 1.5 * blur (3 sigma) on every side. The un-expanded rect goes in DrawCmd::shadowRect.
    void shadow(Rect r, float radius, float blur, Vec2 offset, Color c);
    void image(TextureId tex, Rect dst, Rect uv, Color tint = {255, 255, 255, 255});
    // slicePx: border sizes in texture pixels; also used as the corner sizes on dst in layout units
    // (shrunk proportionally if dst is smaller than the borders). Grid lines snap to whole pixels.
    void nineSlice(TextureId tex, Rect dst, Insets slicePx, Size textureSize,
                   Color tint = {255, 255, 255, 255});
    // effect must be Textured or SdfText (anything else falls back to Textured). Each quad's origin
    // is rounded to whole pixels, its size is kept. SdfText smoothing is derived by the backend from the scale and the atlas.
    void glyphs(TextureId atlas, std::span<const Rect> dst, std::span<const Rect> uv, Color c,
                Effect effect = Effect::Textured);

    // Draws `run` with its top-left at originLayout. The origin is snapped to whole physical
    // pixels once, then each glyph is offset by its rounded scaled position. Consecutive glyphs
    // on the same page (run.pages[i], or run.atlas when pages is empty) share one command.
    void glyphRun(const GlyphRun& run, Vec2 originLayout, Color c);

    void pushClip(Rect r);
    void popClip();
    float scale() const { return scale_; }

private:
    void ensureCmd(TextureId tex, Effect effect);
    std::uint32_t addVertex(Vec2 pos, Vec2 uv, std::uint32_t color);
    void addTri(std::uint32_t a, std::uint32_t b, std::uint32_t c);
    void addQuadPx(Rect px, Rect uv, std::uint32_t color);
    void fillPolygon(const std::vector<Vec2>& pts, float insetPx, Color c);

    DrawList* list_;
    float scale_;
    std::vector<Rect> clips_;  // physical pixels; never empty
};

}  // namespace wb
