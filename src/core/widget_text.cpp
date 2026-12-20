#include "widget_text.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <memory>
#include <optional>
#include <vector>

#include "widgetbox/context.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/text_cache.hpp"

namespace wb::detail {

std::string_view fontFamilyOf(const Widget& w) {
    const std::string& f = w.style().fontFamily;
    return f.empty() ? std::string_view{w.theme().tokens().fontFamily} : std::string_view{f};
}

FontKey fontKeyOf(const Widget& w, const Style& font) {
    const std::string_view family = font.fontFamily.empty() ? std::string_view{w.theme().tokens().fontFamily}
                                                            : std::string_view{font.fontFamily};
    return FontKey{family, std::clamp(font.fontWeight, 100, 900), font.fontItalic};
}

FontKey fontKeyOf(const Widget& w) { return fontKeyOf(w, w.style()); }

TextOptions styledOptions(const Style& font, TextOptions o) {
    o.letterSpacing = font.letterSpacing;
    return o;
}

TextOptions multiLineOptions(const Style& font, TextOptions o) {
    o.lineHeight = font.lineHeight;
    return o;
}

namespace {

// Which of lineCount equal bands of `lineH` holds the centre of quad `d`.
std::size_t lineOfQuad(const Rect& d, float lineH, std::size_t lines) {
    const float band = lineH > 0 ? std::floor((d.y + d.h * 0.5f) / lineH) : 0.0f;
    return std::isfinite(band) && band > 0 ? std::min(lines - 1, static_cast<std::size_t>(band)) : std::size_t{0};
}

// For a multi-line `run`: how far each line's quads move so that the line's extent (its leftmost
// quad's left to its rightmost quad's right) sits at `f` (0.5 centre, 1 end) of `boxW`. A glyph
// belongs to the line whose band (lineCount equal bands of size.h) holds its quad's centre, so
// glyphs of one line that sit at different heights (descenders, marks) stay together. A line
// with no quads moves by 0.
std::vector<float> lineShifts(const GlyphRun& run, float boxW, float f) {
    const std::size_t lines = static_cast<std::size_t>(run.lineCount);
    const float lineH = run.size.h / static_cast<float>(run.lineCount);
    std::vector<float> lo(lines, std::numeric_limits<float>::infinity());
    std::vector<float> hi(lines, -std::numeric_limits<float>::infinity());
    for (const Rect& d : run.dst) {
        const std::size_t li = lineOfQuad(d, lineH, lines);
        lo[li] = std::min(lo[li], d.x);
        hi[li] = std::max(hi[li], d.x + d.w);
    }
    std::vector<float> out(lines, 0.0f);
    for (std::size_t li = 0; li < lines; ++li)
        if (lo[li] <= hi[li]) out[li] = (boxW - (hi[li] - lo[li])) * f - lo[li];
    return out;
}

// A copy of `run` (laid out as the run `shifts` came from: the same size and lineCount) with each
// quad moved by its line's shift.
GlyphRun shifted(const GlyphRun& run, std::span<const float> shifts) {
    GlyphRun out = run;
    const float lineH = run.size.h / static_cast<float>(run.lineCount);
    for (Rect& d : out.dst) d.x += shifts[lineOfQuad(d, lineH, shifts.size())];
    return out;
}

bool outlineShows(const Style& s) { return s.textOutline && s.textOutline->width > 0 && s.textOutline->color.a > 0; }
bool shadowShows(const Style& s) {
    return s.textShadow && s.textShadow->color.a > 0 && std::isfinite(s.textShadow->offset.x) &&
           std::isfinite(s.textShadow->offset.y);
}

void paintRun(Painter& p, const Widget& w, const Style& style, std::string_view text, Rect box, Color c,
              const TextOptions& o, Align h, Rect overflowClip) {
    Context* ctx = w.context();
    if (!ctx || text.empty() || !drawsText(style, c)) return;
    const TextShape shape{text, fontKeyOf(w, style), style.fontSize, styledOptions(style, o)};
    const std::shared_ptr<const GlyphRun> shaped =
        ctx->textCache().shape(ctx->fonts(), text, shape.font, shape.size, p.scale(), shape.opts);
    const GlyphRun& run = *shaped;
    const float f = h == Align::Center ? 0.5f : h == Align::End ? 1.0f : 0.0f;
    const bool perLine = f > 0 && run.lineCount > 1;
    // One line moves as a whole; several lines are aligned one by one, in a copy of the cached run.
    const float x = perLine ? box.x : box.x + (box.w - run.size.w) * f;
    const Vec2 origin{x, box.y + (box.h - run.size.h) * 0.5f};
    constexpr float kEps = 1e-3f;
    const bool overflow = run.size.w > box.w + kEps || run.size.h > box.h + kEps;
    if (overflow) p.pushClip(overflowClip);
    std::vector<float> shifts;
    if (perLine) shifts = lineShifts(run, box.w, f);
    drawDecoratedRun(p, *ctx, style, shape, run, origin, c, shifts);
    if (overflow) p.popClip();
}
}  // namespace

bool drawsText(const Style& deco, Color fill) { return fill.a > 0 || outlineShows(deco) || shadowShows(deco); }

namespace {

// The shadow, then the outline, of `deco` under `run` at `origin`: `variant` gives a GlyphVariant's
// glyphs (null: the provider has none) and `draw` draws a run in one colour.
template <class VariantFn, class DrawFn>
void drawShadowAndOutline(const Style& deco, const GlyphRun& run, Vec2 origin, float decoScale, VariantFn&& variant,
                          DrawFn&& draw) {
    const bool outline = outlineShows(deco);
    if (shadowShows(deco)) {
        // The outline glyph when there is an outline (its width even when its colour is
        // transparent, so fading the outline does not reshape the shadow); blurred when
        // blur > 0. A provider without variants draws the plain glyphs (the blur is ignored).
        const TextShadow& sh = *deco.textShadow;
        const float width = deco.textOutline && deco.textOutline->width > 0 ? deco.textOutline->width : 0.0f;
        const GlyphVariant v{width * decoScale, sh.blur > 0 ? sh.blur * decoScale : 0.0f};
        std::shared_ptr<const GlyphRun> decorated;
        if (v != GlyphVariant{}) decorated = variant(v);
        draw(decorated ? *decorated : run, Vec2{origin.x + sh.offset.x * decoScale, origin.y + sh.offset.y * decoScale},
             sh.color);
    }
    if (outline) {
        if (const auto stroked = variant(GlyphVariant{deco.textOutline->width * decoScale, 0}))
            draw(*stroked, origin, deco.textOutline->color);
    }
}

}  // namespace

void drawDecoratedRun(Painter& p, Context& ctx, const Style& deco, const TextShape& shape, const GlyphRun& run,
                      Vec2 origin, Color fill, std::span<const float> shifts, float decoScale) {
    const auto draw = [&](const GlyphRun& r, Vec2 at, Color col) {
        if (!shifts.empty()) p.glyphRun(shifted(r, shifts), at, col);
        else p.glyphRun(r, at, col);
    };
    if (shadowShows(deco) || outlineShows(deco)) {
        TextCache& cache = ctx.textCache();
        FontProvider& fonts = ctx.fonts();
        const auto variant = [&](GlyphVariant v) {
            return cache.shapeVariant(fonts, shape.text, shape.font, shape.size, p.scale(), shape.opts, v);
        };
        drawShadowAndOutline(deco, run, origin, decoScale, variant, draw);
    }
    if (fill.a > 0) draw(run, origin, fill);
}

void drawDecoratedRuns(Painter& p, Context& ctx, const Style& deco, std::span<const TextRun> runs,
                       const TextOptions& opts, const GlyphRun& run, Vec2 origin, Color fill,
                       std::vector<Color>& colorScratch) {
    if (shadowShows(deco) || outlineShows(deco)) {
        TextCache& cache = ctx.textCache();
        FontProvider& fonts = ctx.fonts();
        const auto variant = [&](GlyphVariant v) { return cache.shapeRunsVariant(fonts, runs, p.scale(), opts, v); };
        const auto draw = [&](const GlyphRun& r, Vec2 at, Color col) { p.glyphRun(r, at, col); };
        drawShadowAndOutline(deco, run, origin, 1.0f, variant, draw);
    }
    if (run.colors.size() == run.dst.size() && !run.colors.empty()) {
        colorScratch.resize(run.colors.size());
        for (std::size_t i = 0; i < run.colors.size(); ++i) colorScratch[i] = run.colors[i].value_or(fill);
        p.glyphRun(run, origin, std::span<const Color>(colorScratch));
    } else if (fill.a > 0) {
        p.glyphRun(run, origin, fill);
    }
}

Size measureText(const Widget& w, std::string_view text, const TextOptions& o) {
    return measureText(w, w.style(), text, o);
}

Size measureText(const Widget& w, const Style& font, std::string_view text, const TextOptions& o) {
    Context* ctx = w.context();
    if (!ctx) return {0, 0};
    const float scale = ctx->userScale() * (w.window() ? w.window()->dpiScale() : 1.0f);
    return ctx->textCache().measure(ctx->fonts(), text, fontKeyOf(w, font), font.fontSize, scale,
                                    styledOptions(font, o));
}

void paintText(Painter& p, const Widget& w, const Style& font, std::string_view text, Rect box, Color c,
               const TextOptions& o, Align h) {
    paintRun(p, w, font, text, box, c, o, h, box);
}

void paintText(Painter& p, const Widget& w, std::string_view text, Rect box, Color c, const TextOptions& o,
               Align h) {
    paintText(p, w, text, box, c, o, h, box);
}

void paintText(Painter& p, const Widget& w, std::string_view text, Rect box, Color c, const TextOptions& o,
               Align h, Rect overflowClip) {
    paintRun(p, w, w.style(), text, box, c, o, h, overflowClip);
}

}  // namespace wb::detail
