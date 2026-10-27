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
    // A quad like fillRect (not anti-aliased) with one colour per corner. The rasteriser
    // interpolates the colours linearly across each of the quad's two triangles (split along the
    // top-left to bottom-right diagonal), not bilinearly: the fill is exact when two adjacent
    // corners are equal (a horizontal or vertical ramp); otherwise the diagonal can show. Draw
    // a 2D ramp as layers of 1D ramps (a colour picker's saturation-value area is white to the
    // hue horizontally, then transparent to black vertically). Straight alpha is interpolated
    // per channel, so a corner of {0, 0, 0, 0} fades a black ramp in.
    void fillGradient(Rect r, Color topLeft, Color topRight, Color bottomLeft, Color bottomRight);
    // radius <= 0 behaves like fillRect; radius is clamped to half the smaller side.
    void fillRoundedRect(Rect r, float radius, Color c);
    // The stroke lies inside `r` (like a CSS border); the outer edge matches fillRoundedRect.
    void strokeRoundedRect(Rect r, float radius, float width, Color c);
    // An anti-aliased open polyline through `pts` (layout units), `width` wide, centred on the
    // path, with butt ends. Joins are mitred, or bevelled where the miter would be longer than
    // 2 * width (an SVG miter limit of 2). Strokes thinner than one pixel render one pixel wide
    // with proportional alpha. Fewer than 2 points, a width <= 0 or a non-finite value emit
    // nothing; repeated points are skipped.
    void strokePolyline(std::span<const Vec2> pts, float width, Color c);
    // `blur` follows CSS box-shadow semantics (sigma = blur / 2); the quad is expanded by
    // 1.5 * blur (3 sigma) on every side. The un-expanded rect goes in DrawCmd::shadowRect.
    void shadow(Rect r, float radius, float blur, Vec2 offset, Color c);
    void image(TextureId tex, Rect dst, Rect uv, Color tint = {255, 255, 255, 255});
    // slicePx: border sizes in texture pixels; also used as the corner sizes on dst in layout units
    // (shrunk proportionally if dst is smaller than the borders). Grid lines snap to whole pixels,
    // so each border may differ from its exact size by up to 1 px; neighbouring cells always
    // share their edge exactly. regionPx is the sliced part of the texture, in texture pixels;
    // the slices are measured inside it. An empty region is the whole texture. The uvs reach the
    // region's edges exactly (no half-texel inset), so with linear filtering an atlas entry can
    // pick up its neighbours' edge texels: leave at least 1 px of padding (or a duplicated edge)
    // around each entry in an atlas.
    void nineSlice(TextureId tex, Rect dst, Insets slicePx, Size textureSize, Rect regionPx,
                   Color tint = {255, 255, 255, 255});
    // The whole texture: regionPx = {0, 0, textureSize.w, textureSize.h}.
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
    // As above with one colour per glyph (glyphColors[i] for run.dst[i]); a glyph whose colour
    // has alpha 0 is skipped. Draws nothing unless glyphColors.size() == run.dst.size().
    void glyphRun(const GlyphRun& run, Vec2 originLayout, std::span<const Color> glyphColors);

    void pushClip(Rect r);
    void popClip();
    float scale() const { return scale_; }

private:
    // The glyphRun loop: every glyph in `c`, or each in glyphColors[i] when it is not empty
    // (alpha 0 skips the glyph).
    void glyphQuads(const GlyphRun& run, Vec2 originLayout, Color c,
                    std::span<const Color> glyphColors);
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
