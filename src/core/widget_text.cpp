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

// A copy of `run` (laid out as the run `shifts` came from, which has the same size and lineCount)
// with each quad moved by its line's shift.
GlyphRun shifted(const GlyphRun& run, const std::vector<float>& shifts) {
    GlyphRun out = run;
    const float lineH = run.size.h / static_cast<float>(run.lineCount);
    for (Rect& d : out.dst) d.x += shifts[lineOfQuad(d, lineH, shifts.size())];
    return out;
}

// Whether a decoration in `c` would show.
bool visible(Color c) { return c.a > 0; }

void paintRun(Painter& p, const Widget& w, const Style& style, std::string_view text, Rect box, Color c,
              const TextOptions& o, Align h, Rect overflowClip) {
    Context* ctx = w.context();
    if (!ctx || text.empty() || c.a == 0) return;
    TextCache& cache = ctx->textCache();
    FontProvider& fonts = ctx->fonts();
    const FontKey font = fontKeyOf(w, style);
    const TextOptions opts = styledOptions(style, o);
    const std::shared_ptr<const GlyphRun> shaped = cache.shape(fonts, text, font, style.fontSize, p.scale(), opts);
    const GlyphRun& run = *shaped;
    const float f = h == Align::Center ? 0.5f : h == Align::End ? 1.0f : 0.0f;
    const bool perLine = f > 0 && run.lineCount > 1;
    // One line moves as a whole; several lines are aligned one by one, in a copy of the cached run.
    const float x = perLine ? box.x : box.x + (box.w - run.size.w) * f;
    const Vec2 origin{x, box.y + (box.h - run.size.h) * 0.5f};
    constexpr float kEps = 1e-3f;
    const bool overflow = run.size.w > box.w + kEps || run.size.h > box.h + kEps;
    if (overflow) p.pushClip(overflowClip);

    // The decorations, under the fill: the shadow, then the outline. Each is a run of the same
    // layout drawn from the provider's stroked or blurred glyphs (FontProvider::shapeVariantFor),
    // aligned line by line with the fill's shifts. Without decorations nothing here runs.
    const std::optional<TextOutline>& ol = style.textOutline;
    const std::optional<TextShadow>& sh = style.textShadow;
    const bool outline = ol && ol->width > 0 && visible(ol->color);  // false for NaN
    const bool shadow = sh && visible(sh->color) && std::isfinite(sh->offset.x) && std::isfinite(sh->offset.y);
    std::vector<float> shifts;
    if (perLine) shifts = lineShifts(run, box.w, f);
    const auto draw = [&](const GlyphRun& r, Vec2 at, Color col) {
        if (perLine) p.glyphRun(shifted(r, shifts), at, col);
        else p.glyphRun(r, at, col);
    };
    if (shadow) {
        // Built from the outline glyph when there is an outline; blurred when blur > 0. A provider
        // without variants draws the plain glyphs (its blur is ignored).
        const GlyphVariant v{ol && ol->width > 0 ? ol->width : 0.0f, sh->blur > 0 ? sh->blur : 0.0f};
        std::shared_ptr<const GlyphRun> decorated;
        if (v != GlyphVariant{}) decorated = cache.shapeVariant(fonts, text, font, style.fontSize, p.scale(), opts, v);
        draw(decorated ? *decorated : run, {origin.x + sh->offset.x, origin.y + sh->offset.y}, sh->color);
    }
    if (outline) {
        // A provider without variants draws no outline.
        const auto stroked =
            cache.shapeVariant(fonts, text, font, style.fontSize, p.scale(), opts, GlyphVariant{ol->width, 0});
        if (stroked) draw(*stroked, origin, ol->color);
    }
    draw(run, origin, c);
    if (overflow) p.popClip();
}
}  // namespace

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
