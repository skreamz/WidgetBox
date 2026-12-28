#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

#include "widgetbox/color.hpp"
#include "widgetbox/draw.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/transform.hpp"

namespace wb {

/// @addtogroup app
/// @{

struct GlyphRun;
class Context;

/// A nine-slice draw (Painter::nineSlice). `regionPx` is the sliced part of the texture and
/// `slicePx` the border sizes inside it, both in texture pixels; an empty region is the whole
/// texture. `density` is texture pixels per layout unit, so the corners measure slicePx / density
/// layout units on the destination (a density that is not finite or not positive counts as 1, and
/// it is capped at 16). `filter` selects the sampler (DrawCmd::filter).
struct NineSliceDraw {
    TextureId texture{TextureId::Invalid};
    Size textureSize{};
    Rect regionPx{};
    Insets slicePx{};
    float density = 1;
    Color tint{255, 255, 255, 255};
    TextureFilter filter = TextureFilter::Linear;
};

/// How the two ends of an open stroke look (Painter::strokePolyline, Painter::strokeArc).
enum class LineCap : std::uint8_t {
    Butt,    ///< the stroke stops at its end point
    Round,   ///< a half circle of the stroke's width around the end point
    Square,  ///< the stroke runs on for half its width
};

/// Two colours running along a line, for Painter's filled shapes. `from` and `to` are points in
/// layout units, under the painter's transform like the shape itself: the colour is `start` at
/// `from` and `end` at `to`, changes linearly between them (each channel of the sRGB-encoded
/// colour and the straight alpha on its own), stays the same across the line, and keeps the end
/// colours beyond both points. The colour is exact everywhere in the shape. A gradient whose two
/// points are equal or not finite draws nothing.
struct LinearGradient {
    Vec2 from{};    ///< where the colour starts to change
    Vec2 to{};      ///< where it has changed
    Color start{};  ///< the colour at `from` and before it
    Color end{};    ///< the colour at `to` and past it
};

namespace detail {
// The Painter's stacks and tessellation scratch (src/core/animation_detail.hpp).
struct PainterScratch;
struct PainterLayer;  // an open beginLayer (src/core/animation_detail.hpp)
struct PainterScratchDeleter {
    void operator()(PainterScratch* s) const noexcept;
};
}  // namespace detail

/// Turns shapes into anti-aliased triangles in physical pixels. All Rect inputs are layout units,
/// multiplied by scale (dpiScale * userScale). Degenerate input (non-positive size) emits nothing.
///
/// Transforms and opacity. pushTransform composes a layout-to-layout matrix M (the pushed one
/// applies first, then the current one, as a child's transform inside its parent's). Primitives
/// are then generated at the raster scale k = baseScale() * rasterStep(M.maxScale()) exactly as
/// without a transform (0.5 px fringes, pixel snapping, glyph origins rounded), and every vertex
/// goes through the residual R(q) = (M_linear / rasterStep) q + baseScale() * M_translation. Up to
/// a transform scale of 16 the residual never magnifies; above it the raster step stays 16 and the
/// residual stretches by s / 16 (bounded atlas and tessellation memory). A residual that is a pure
/// translation is rounded to whole physical pixels; the identity residual changes nothing. Under
/// a rotating residual fillRect (and radius-0 fillRoundedRect) take the anti-aliased polygon path.
/// pushClip intersects with the axis-aligned box of the mapped rect (exact for translation and
/// scale; a rotated clip clips to its bounding box). While a singular transform is pushed
/// (degenerate()), every primitive emits nothing. Singularity is judged per pushed transform,
/// not on their product, so nested tiny scales that are each invertible still draw: the rule
/// widget hit-testing and Widget::mapFromWindow follow, one level at a time. Shadows keep their
/// own frame in `uv` (DrawCmd), so they rotate and scale with the transform.
/// pushOpacity multiplies every vertex alpha (round(a * opacity)); nested opacities multiply.
/// Pops without a matching push are ignored.
///
/// The largest stretch is the transform's largest singular value (Affine2::maxScale), so a
/// sheared or non-uniformly scaled rotation is not magnified either. A transform whose scale or
/// residual is not finite in float counts as singular.
///
/// This constructor allocates the Painter's own stacks; Context::paintWindow reuses a window's,
/// so its frames allocate nothing once warm. A Painter is move-only (it owns those stacks).
class Painter {
public:
    /// `viewport` is the initial clip, in layout units.
    Painter(DrawList& list, float scale, Rect viewport);

    /// Pixel-aligned quad, not anti-aliased by design (use fillRoundedRect for AA edges).
    void fillRect(Rect r, Color c);
    /// A quad like fillRect (not anti-aliased) with one colour per corner. The rasteriser
    /// interpolates the colours linearly across each of the quad's two triangles (split along the
    /// top-left to bottom-right diagonal), not bilinearly: the fill is exact when two adjacent
    /// corners are equal (a horizontal or vertical ramp); otherwise the diagonal can show. Draw
    /// a 2D ramp as layers of 1D ramps (a colour picker's saturation-value area is white to the
    /// hue horizontally, then transparent to black vertically). Straight alpha is interpolated
    /// per channel, so a corner of {0, 0, 0, 0} fades a black ramp in.
    void fillGradient(Rect r, Color topLeft, Color topRight, Color bottomLeft, Color bottomRight);
    /// radius <= 0 behaves like fillRect; radius is clamped to half the smaller side.
    void fillRoundedRect(Rect r, float radius, Color c);
    // The gradient overloads are templates (of nothing the caller sees) so that a braced colour,
    // which could also be read as the start of a LinearGradient, keeps meaning a Color.
    /// fillRoundedRect in a gradient; the pixels covered are the same.
    template <int = 0>
    void fillRoundedRect(Rect r, float radius, const LinearGradient& g);
    /// The stroke lies inside `r` (like a CSS border); the outer edge matches fillRoundedRect.
    void strokeRoundedRect(Rect r, float radius, float width, Color c);
    /// An anti-aliased open polyline through `pts` (layout units), `width` wide, centred on the
    /// path, its two ends finished by `cap`. Joins are mitred, or bevelled where the miter would be longer than
    /// 2 * width (an SVG miter limit of 2). Strokes thinner than one pixel render one pixel wide
    /// with proportional alpha. Fewer than 2 points, a width <= 0 or a non-finite value emit
    /// nothing; repeated points are skipped.
    void strokePolyline(std::span<const Vec2> pts, float width, Color c, LineCap cap = LineCap::Butt);
    /// The most points a concave polygon may have (fillPolygon).
    static constexpr std::size_t kMaxConcavePoints = 4096;
    /// Fills the simple polygon `points` (layout units, either winding, closed for you) with
    /// anti-aliased edges. No pixel of the interior is covered twice, so a translucent fill is
    /// even. A convex polygon may have any number of points; a concave one with more than
    /// kMaxConcavePoints draws nothing. A concave one usually costs a little more than in proportion
    /// to its points and never more than their square (fillArea is cheaper for a chart). A polygon that crosses itself stays within its points' bounds (plus
    /// the fringe), but which parts are filled is not specified. Parts thinner than a pixel are
    /// drawn up to a pixel wide. Fewer than 3 points, points all on one line and non-finite values
    /// draw nothing; repeated points are skipped.
    void fillPolygon(std::span<const Vec2> points, Color c);
    /// fillPolygon in a gradient; the pixels covered are the same.
    template <int = 0>
    void fillPolygon(std::span<const Vec2> points, const LinearGradient& g);
    /// Fills between the line through `points`, which runs left to right, and the horizontal line
    /// y = `baseline`, down (or up) from the first and last points: the area of a chart. The line
    /// may cross the baseline; both sides are filled. The edges are anti-aliased, no interior
    /// pixel is covered twice, and the cost is linear in the number of points. A point left of
    /// the last one used is skipped; points at the same x make a vertical step (of three or more,
    /// the first and the last count). Where a line goes up and down again within a pixel, each column
    /// of pixels fades from the lowest value in it to the highest: a spike in dense data still
    /// shows, and the area is about right. The bars of a step chart keep their exact sides down to
    /// about half a pixel wide. Fewer than 2 usable points and non-finite values draw nothing.
    void fillArea(std::span<const Vec2> points, float baseline, Color c);
    /// fillArea in a gradient; the pixels covered are the same.
    template <int = 0>
    void fillArea(std::span<const Vec2> points, float baseline, const LinearGradient& g);
    /// Fills a circle with an anti-aliased edge. Its outline, like that of every round shape here,
    /// is within 0.1 physical pixels of the true curve at any size up to a radius of about 21000
    /// pixels (at most 1024 segments a turn). A circle under a pixel across is drawn one pixel
    /// wide with proportional alpha. A radius <= 0 or a non-finite value draws nothing.
    void fillCircle(Vec2 centre, float radius, Color c);
    /// fillCircle in a gradient; the pixels covered are the same.
    template <int = 0>
    void fillCircle(Vec2 centre, float radius, const LinearGradient& g);
    /// Strokes a circle, `width` wide and centred on `radius` (strokeRoundedRect's lies inside
    /// instead). A width of twice the radius or more fills it to the centre. Strokes under a pixel
    /// are one pixel wide with proportional alpha. A radius or width <= 0 or a non-finite value
    /// draws nothing.
    void strokeCircle(Vec2 centre, float radius, float width, Color c);
    /// Fills a slice of a pie, or a segment of a ring when `innerRadius` is above 0 (below 0
    /// counts as 0). Angles are degrees clockwise with 0 at the top, as on a clock: 90 points
    /// right. The slice runs from `startDeg` for `sweepDeg`, anticlockwise when that is negative;
    /// 360 or more either way is a closed ring or a full circle with no seam. The edges are
    /// anti-aliased and no interior pixel is covered twice. A slice or ring thinner than a pixel
    /// is drawn about a pixel wide with proportional alpha. A radius <= 0, an innerRadius >=
    /// radius, a sweep of 0 or a non-finite value draws nothing.
    void fillPie(Vec2 centre, float radius, float startDeg, float sweepDeg, Color c, float innerRadius = 0);
    /// fillPie in a gradient; the pixels covered are the same.
    template <int = 0>
    void fillPie(Vec2 centre, float radius, float startDeg, float sweepDeg, const LinearGradient& g, float innerRadius = 0);
    /// Strokes an arc, `width` wide and centred on `radius`, with fillPie's angles, its two ends
    /// finished by `cap`; a closed ring (a sweep of 360 or more) has none. A width of twice the
    /// radius or more fills to the centre. Where the gap between the ends is too small for both
    /// caps, they meet in its middle. Strokes under a pixel are one pixel wide with proportional
    /// alpha. A radius or width <= 0, a sweep of 0 or a non-finite value draws nothing.
    void strokeArc(Vec2 centre, float radius, float startDeg, float sweepDeg, float width, Color c,
                   LineCap cap = LineCap::Butt);
    /// `blur` follows CSS box-shadow semantics (sigma = blur / 2); the quad is expanded by
    /// 1.5 * blur (3 sigma) on every side. The un-expanded rect goes in DrawCmd::shadowRect.
    void shadow(Rect r, float radius, float blur, Vec2 offset, Color c);
    /// `uv` is used as given (no inset). `filter` selects the sampler (DrawCmd::filter).
    void image(TextureId tex, Rect dst, Rect uv, Color tint = {255, 255, 255, 255},
               TextureFilter filter = TextureFilter::Linear);
    /// Draws the convex polygon `points` (layout units, under the current transform, either
    /// winding) with `uvs` (one per point) in `tex`, tinted, as a fan with the same one-pixel
    /// anti-aliased fringe as the painter's filled shapes (a fringe vertex takes its edge
    /// vertex's uv and alpha 0; a solid vertex, inset half a pixel, takes the uv of its own
    /// position from the affine map of its corner (or of the largest fan triangle where the
    /// corner is too thin), so uvs that map the points affinely, as a texture drawn 1:1, sample
    /// exactly in the interior). Mismatched sizes, fewer than 3 or more than 256 points, a
    /// non-finite point and TextureId::Invalid draw nothing. Does not allocate in steady state.
    void imagePolygon(TextureId tex, std::span<const Vec2> points, std::span<const Vec2> uvs,
                      Color tint = {255, 255, 255, 255});
    /// Nine cells: the corners measure d.slicePx / d.density layout units on dst (shrunk
    /// proportionally if dst is smaller than the borders; slices larger than the region are
    /// scaled down to fit it). Grid lines snap to whole pixels, so each border may differ from its
    /// exact size by up to 1 px; neighbouring cells always share their edge exactly, and no cell
    /// is inverted.
    /// The inset rule: a cell edge on the region's outer border that lies inside the texture (an
    /// atlas or sheet neighbour) is inset by half a texel (at most half the region) when that cell
    /// is scaled: its snapped pixel extent on that axis differs from its texel extent, or a
    /// residual other than a pure translation is pushed. Edges on the texture's own border are
    /// never inset (clamp-to-edge already holds), the inner slice lines are never inset, and a
    /// 1:1 cell keeps exact uvs. So with bilinear filtering no sample's footprint leaves the
    /// region at any magnification, or at minification up to 2x; under a rotating residual the
    /// anti-aliased fringe samples the same inset edges. A region that reaches past the texture is
    /// not clamped: its outside edges are not inset.
    void nineSlice(Rect dst, const NineSliceDraw& d);
    /// nineSlice(dst, {tex, textureSize, regionPx, slicePx, density 1, tint}).
    void nineSlice(TextureId tex, Rect dst, Insets slicePx, Size textureSize, Rect regionPx,
                   Color tint = {255, 255, 255, 255});
    /// The whole texture: regionPx = {0, 0, textureSize.w, textureSize.h}.
    void nineSlice(TextureId tex, Rect dst, Insets slicePx, Size textureSize,
                   Color tint = {255, 255, 255, 255});
    /// effect must be Textured or SdfText (anything else falls back to Textured). Each quad's origin
    /// is rounded to whole pixels, its size is kept. SdfText smoothing is derived by the backend from the scale and the atlas.
    void glyphs(TextureId atlas, std::span<const Rect> dst, std::span<const Rect> uv, Color c,
                Effect effect = Effect::Textured);

    /// Draws `run` with its top-left at originLayout. The origin is snapped to whole physical
    /// pixels once, then each glyph is offset by its rounded scaled position. Consecutive glyphs
    /// on the same page (run.pages[i], or run.atlas when pages is empty) share one command.
    /// A colour glyph (run.colorGlyphs) keeps its own colours and takes only the alpha of `c`.
    void glyphRun(const GlyphRun& run, Vec2 originLayout, Color c);
    /// As above with one colour per glyph (glyphColors[i] for run.dst[i]); a glyph whose colour
    /// has alpha 0 is skipped. Draws nothing unless glyphColors.size() == run.dst.size().
    void glyphRun(const GlyphRun& run, Vec2 originLayout, std::span<const Color> glyphColors);

    void pushClip(Rect r);
    void popClip();

    void pushTransform(const Affine2& m);
    void popTransform();
    /// alpha is clamped to [0, 1]; NaN counts as 1.
    void pushOpacity(float alpha);
    void popOpacity();
    /// The composed opacity primitives are drawn at, relative to the innermost open layer
    /// (beginLayer resets it to 1: the layer's own opacity goes to its composite), or to the
    /// window outside any layer.
    float opacity() const { return opacity_; }
    /// The composed layout-to-layout transform (identity when none is pushed).
    const Affine2& transform() const { return transform_; }
    /// The raster scale k: layout units to the pixels primitives are generated at (and the scale
    /// text is shaped at). baseScale() * rasterStep(transform().maxScale()); baseScale() when no
    /// transform is pushed.
    float scale() const { return scale_; }
    /// The constructor's scale (dpiScale * userScale).
    float baseScale() const { return base_; }
    /// True while a singular transform is pushed: every primitive emits nothing.
    bool degenerate() const { return degenerate_; }

    /// Layers (the ordering contract is in draw.hpp). beginLayer starts drawing into an
    /// offscreen layer keyed by `key` (a widget's serial()): the commands that follow are its
    /// content (DrawCmd::layer) until the matching endLayer, which records the DrawLayer and emits
    /// the Effect::Layer composite into the enclosing layer (or the window). `fx` gives the
    /// composite's effects (sanitised on entry; its backdrop slot is ignored: see backdrop());
    /// `logicalBounds` is the widget's rect in layout units, and an empty one makes the layer emit
    /// nothing at all, its content included.
    ///   - Opacity: the opacity in effect at beginLayer (every pushOpacity so far, the widget's own
    ///     included) goes to the composite (LayerFx::opacity and the composite's vertex colour),
    ///     and the content renders at opacity 1 relative to the layer: true group opacity, never
    ///     applied twice. Opacity pushed inside the layer bakes into its content as usual.
    ///   - The rect (DrawLayer::rect) is the device bounds of the content's vertices rounded out
    ///     to whole pixels, intersected with the clip at beginLayer, padded by the spread's reach
    ///     (detail::spreadReach) in pixels, rounded up, and clamped to the viewport padded the same
    ///     way and to kMaxLayerExtent per axis. Content that draws nothing, or a rect that is
    ///     empty, emits nothing: no DrawLayer, no composite, and its commands are dropped.
    ///   - The frame (LayerFx::frame) is `logicalBounds` in device pixels (the bounding box
    ///     under a transform), padded the same way but neither clipped nor clamped.
    ///   - The composite is clipped by the clip at beginLayer. With a deform it is a mesh of
    ///     gridX x gridY cells (at most 64 per axis) over the rect, displaced by
    ///     detail::deformOffset at the paint time (Context::time()) with uv and size taken over
    ///     the frame, so a clip cutting the layer does not move the deform.
    /// Every beginLayer needs its endLayer before the painter is done; an endLayer without one is
    /// ignored. Past 16383 open layers, or 49151 layers and backdrops in one list, a layer draws its
    /// content straight into the enclosing one (plain content) and a backdrop emits nothing.
    void beginLayer(const Effects& fx, Rect logicalBounds, std::uint64_t key);
    void endLayer();
    /// A backdrop blur over the rounded rect `r` (layout units, corner radius `radius`): records a
    /// DrawLayer with fx.backdrop (lengths in pixels) and emits an Effect::Backdrop command whose
    /// quad covers r (through the current transform) with `uv` its window pixel position, clipped
    /// by the current clip; its vertex colour is white times the current opacity. Draw it before
    /// what sits on it. A degenerate rect or transform, or an empty clip, emits nothing.
    void backdrop(const BackdropBlur& b, Rect r, float radius);

    /// The quarter-octave raster ladder: 2^(ceil(4 log2 s) / 4), clamped to [1/16, 16]. A value
    /// within 1e-4 (relative) of a ladder step snaps to it, so 1 is exactly 1. s <= 0 or not
    /// finite gives 0.
    static float rasterStep(float s);

private:
    friend class Context;
    /// Context::paintWindow: paints with a window's reused scratch.
    Painter(DrawList& list, float scale, Rect viewport, detail::PainterScratch& scratch);
    void start(Rect viewport);
    void updateTransform();

    /// The glyphRun loop: every glyph in `c`, or each in glyphColors[i] when it is not empty
    /// (alpha 0 skips the glyph).
    void glyphQuads(const GlyphRun& run, Vec2 originLayout, Color c,
                    std::span<const Color> glyphColors);
    void ensureCmd(TextureId tex, Effect effect, TextureFilter filter = TextureFilter::Linear);
    std::uint32_t addVertex(Vec2 pos, Vec2 uv, std::uint32_t color);
    void addTri(std::uint32_t a, std::uint32_t b, std::uint32_t c);
    void addQuadPx(Rect px, Rect uv, std::uint32_t color);
    /// The convex, clockwise outline `pts` (physical pixels), its solid part inset by insetPx.
    void fillConvexPx(std::span<const Vec2> pts, float insetPx, Color c);
    /// Emits the scratch's mesh (painter_shapes.hpp) in `c`.
    void emitMesh(Color c);
    /// In a gradient: triangles are cut where it starts and ends, so that every piece is linear.
    void emitMesh(const LinearGradient& g);
    /// Under a rotating residual, a transparent ring half a pixel wide outside the axis-aligned
    /// rectangle whose column edges are xs and row edges ys (physical pixels, at least two
    /// each), so its rotated edges are anti-aliased as fillConvexPx's are. us and vs are the
    /// texture coordinates at those edges (the ring samples the edge texels); corners are the
    /// colours at the top-left, top-right, bottom-right and bottom-left, interpolated along the
    /// edges. Uses the current command.
    void edgeFringe(std::span<const float> xs, std::span<const float> ys, std::span<const float> us,
                    std::span<const float> vs, const Color (&corners)[4]);
    Rect clip() const;

    enum class Residual : std::uint8_t { Identity, Translation, Linear };

    /// Pushes a white composite (alpha = opacity) over `rect` for layer `ref`, in the current
    /// layer: a quad, or the deform's mesh, displaced as laid out over `frame` (LayerFx::frame).
    void compositeMesh(const detail::PainterLayer& f, IRect rect, Rect frame, std::uint16_t ref);

    DrawList* list_;
    float base_;
    float scale_;
    float opacity_ = 1;
    /// Context::time() at paint (seconds), for deforms and LayerFx::time; 0 for a Painter of
    /// one's own.
    float time_ = 0;
    /// The layer the next commands belong to: 0 (the window) or an open layer's provisional id,
    /// which endLayer rewrites to the recorded one.
    std::uint16_t layer_ = 0;
    std::uint16_t depth_ = 0;  ///< open layers (passthrough ones not counted)
    /// popOpacity does not pop below this (an open layer's reset marker).
    std::size_t opacityFloor_ = 0;
    bool degenerate_ = false;
    /// The stack depth below the first singular transform pushed (none: SIZE_MAX).
    std::size_t singularAt_ = static_cast<std::size_t>(-1);
    bool rotating_ = false;  ///< the residual has a rotation or shear component
    Residual residualKind_ = Residual::Identity;
    Affine2 transform_{};
    Affine2 residual_{};
    /// Owned by the public constructor; scratch_ points at it or at a window's.
    std::unique_ptr<detail::PainterScratch, detail::PainterScratchDeleter> owned_;
    detail::PainterScratch* scratch_;
};

// The gradient overloads are defined, and instantiated for good, in painter.cpp.
/// @cond WB_INTERNAL
extern template void Painter::fillRoundedRect<0>(Rect, float, const LinearGradient&);
extern template void Painter::fillPolygon<0>(std::span<const Vec2>, const LinearGradient&);
extern template void Painter::fillArea<0>(std::span<const Vec2>, float, const LinearGradient&);
extern template void Painter::fillPie<0>(Vec2, float, float, float, const LinearGradient&, float);
extern template void Painter::fillCircle<0>(Vec2, float, const LinearGradient&);
/// @endcond

/// @}

}  // namespace wb
