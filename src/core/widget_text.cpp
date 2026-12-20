#include "widget_text.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <memory>
#include <vector>

#include "widgetbox/context.hpp"
#include "widgetbox/painter.hpp"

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

// A copy of the multi-line `run` with each line's quads moved so that the line's extent (its
// leftmost quad's left to its rightmost quad's right) sits at `f` (0.5 centre, 1 end) of `boxW`.
// A glyph belongs to the line whose band (lineCount equal bands of size.h) holds its quad's
// centre, so glyphs of one line that sit at different heights (descenders, marks) stay together.
GlyphRun alignLines(const GlyphRun& run, float boxW, float f) {
    GlyphRun out = run;
    const std::size_t lines = static_cast<std::size_t>(run.lineCount);
    const float lineH = run.size.h / static_cast<float>(run.lineCount);
    std::vector<std::size_t> lineOf(run.dst.size(), 0);
    std::vector<float> lo(lines, std::numeric_limits<float>::infinity());
    std::vector<float> hi(lines, -std::numeric_limits<float>::infinity());
    for (std::size_t i = 0; i < run.dst.size(); ++i) {
        const Rect& d = run.dst[i];
        const float band = lineH > 0 ? std::floor((d.y + d.h * 0.5f) / lineH) : 0.0f;
        const std::size_t li =
            std::isfinite(band) && band > 0 ? std::min(lines - 1, static_cast<std::size_t>(band)) : std::size_t{0};
        lineOf[i] = li;
        lo[li] = std::min(lo[li], d.x);
        hi[li] = std::max(hi[li], d.x + d.w);
    }
    for (std::size_t i = 0; i < out.dst.size(); ++i) {
        const std::size_t li = lineOf[i];
        out.dst[i].x += (boxW - (hi[li] - lo[li])) * f - lo[li];
    }
    return out;
}

void paintRun(Painter& p, const Widget& w, const Style& style, std::string_view text, Rect box, Color c,
              const TextOptions& o, Align h, Rect overflowClip) {
    Context* ctx = w.context();
    if (!ctx || text.empty() || c.a == 0) return;
    const std::shared_ptr<const GlyphRun> shaped = ctx->textCache().shape(
        ctx->fonts(), text, fontKeyOf(w, style), style.fontSize, p.scale(), styledOptions(style, o));
    const GlyphRun& run = *shaped;
    const float f = h == Align::Center ? 0.5f : h == Align::End ? 1.0f : 0.0f;
    const bool perLine = f > 0 && run.lineCount > 1;
    // One line moves as a whole; several lines are aligned one by one, in a copy of the cached run.
    const float x = perLine ? box.x : box.x + (box.w - run.size.w) * f;
    const Vec2 origin{x, box.y + (box.h - run.size.h) * 0.5f};
    constexpr float kEps = 1e-3f;
    const bool overflow = run.size.w > box.w + kEps || run.size.h > box.h + kEps;
    if (overflow) p.pushClip(overflowClip);
    if (perLine) p.glyphRun(alignLines(run, box.w, f), origin, c);
    else p.glyphRun(run, origin, c);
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
