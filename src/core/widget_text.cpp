#include "widget_text.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include "caret_moves.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/detail/text_layout.hpp"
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

// What aligning several lines one by one needs, kept between calls so that a steady frame
// allocates nothing (painting runs no user code that could re-enter it).
struct LineScratch {
    std::vector<float> lo, hi, shifts;
    GlyphRun run;
};
LineScratch& lineScratch() {
    thread_local LineScratch s;
    return s;
}

// For a multi-line `run`: how far each line's quads move so that the line's extent (its leftmost
// quad's left to its rightmost quad's right) sits at `f` (0.5 centre, 1 end) of `boxW`. A glyph
// belongs to the line whose band (lineCount equal bands of size.h) holds its quad's centre, so
// glyphs of one line that sit at different heights (descenders, marks) stay together. A line
// with no quads moves by 0. The result is valid until the next call.
std::span<const float> lineShifts(const GlyphRun& run, float boxW, float f) {
    const std::size_t lines = static_cast<std::size_t>(run.lineCount);
    const float lineH = run.size.h / static_cast<float>(run.lineCount);
    auto& [lo, hi, out, unused] = lineScratch();
    lo.assign(lines, std::numeric_limits<float>::infinity());
    hi.assign(lines, -std::numeric_limits<float>::infinity());
    for (const Rect& d : run.dst) {
        const std::size_t li = lineOfQuad(d, lineH, lines);
        lo[li] = std::min(lo[li], d.x);
        hi[li] = std::max(hi[li], d.x + d.w);
    }
    out.assign(lines, 0.0f);
    for (std::size_t li = 0; li < lines; ++li)
        if (lo[li] <= hi[li]) out[li] = (boxW - (hi[li] - lo[li])) * f - lo[li];
    return out;
}

// A copy of `run` (laid out as the run `shifts` came from: the same size and lineCount) with each
// quad moved by its line's shift. Valid until the next call.
const GlyphRun& shifted(const GlyphRun& run, std::span<const float> shifts) {
    GlyphRun& out = lineScratch().run;
    out = run;
    const float lineH = run.size.h / static_cast<float>(run.lineCount);
    for (Rect& d : out.dst) d.x += shifts[lineOfQuad(d, lineH, shifts.size())];
    return out;
}

bool outlineShows(const Style& s) { return s.textOutline && s.textOutline->width > 0 && s.textOutline->color.a > 0; }
bool shadowShows(const Style& s) {
    return s.textShadow && s.textShadow->color.a > 0 && std::isfinite(s.textShadow->offset.x) &&
           std::isfinite(s.textShadow->offset.y);
}

// The fraction of the free room before the text.
float alignFraction(Align a) { return a == Align::Center ? 0.5f : a == Align::End ? 1.0f : 0.0f; }

// Shapes `shape` and draws it in `box` (an empty one at a point works too: the text then hangs off
// it by the fractions), in `c` with the decorations of `deco`; clipped to `overflowClip`, if any,
// when it is bigger than `box`. Returns the text's box.
Rect paintShape(Painter& p, Context& ctx, const Style& deco, const TextShape& shape, Color c, Rect box, float fx,
                float fy, const Rect* overflowClip) {
    const std::shared_ptr<const GlyphRun> shaped =
        ctx.textCache().shape(ctx.fonts(), shape.text, shape.font, shape.size, p.scale(), shape.opts);
    const GlyphRun& run = *shaped;
    const Rect placed{box.x + (box.w - run.size.w) * fx, box.y + (box.h - run.size.h) * fy, run.size.w, run.size.h};
    if (shape.text.empty() || !drawsText(deco, c)) return placed;
    const bool perLine = fx > 0 && run.lineCount > 1;
    // One line moves as a whole; several lines are aligned one by one, in a copy of the cached run.
    const Vec2 origin{perLine ? box.x : placed.x, placed.y};
    constexpr float kEps = 1e-3f;
    const bool clip = overflowClip && (run.size.w > box.w + kEps || run.size.h > box.h + kEps);
    if (clip) p.pushClip(*overflowClip);
    std::span<const float> shifts;
    if (perLine) shifts = lineShifts(run, box.w, fx);
    drawDecoratedRun(p, ctx, deco, shape, run, origin, c, shifts);
    if (clip) p.popClip();
    return placed;
}

void paintRun(Painter& p, const Widget& w, const Style& style, std::string_view text, Rect box, Color c,
              const TextOptions& o, Align h, Rect overflowClip) {
    Context* ctx = w.context();
    if (!ctx || text.empty() || !drawsText(style, c)) return;
    paintShape(p, *ctx, style, {text, fontKeyOf(w, style), style.fontSize, styledOptions(style, o)}, c, box,
               alignFraction(h), 0.5f, &overflowClip);
}

const Style& styleOf(const Widget& w, const TextSpec& spec) { return spec.style ? *spec.style : w.style(); }

// How the public text calls shape `text`, measuring and drawing alike; `boxWidth` stands in for an
// unset maxWidth. The width is passed on only where it matters, as Label does, so the
// two share cache entries.
TextShape shapeOf(const Widget& w, std::string_view text, const TextSpec& spec, float boxWidth) {
    const Style& style = styleOf(w, spec);
    TextShape s{text, fontKeyOf(w, style), style.fontSize, multiLineOptions(style, styledOptions(style, spec.options))};
    if (spec.fontWeight) s.font.weight = std::clamp(*spec.fontWeight, 100, 900);
    if (spec.fontSize && std::isfinite(*spec.fontSize) && *spec.fontSize > 0) s.size = *spec.fontSize * w.fontFactor();
    if (spec.options.letterSpacing != 0) s.opts.letterSpacing = spec.options.letterSpacing;
    if (spec.options.lineHeight != 0) s.opts.lineHeight = spec.options.lineHeight;
    constexpr float kUnbounded = std::numeric_limits<float>::infinity();
    if (std::isnan(s.opts.maxWidth) || s.opts.maxWidth == kUnbounded) s.opts.maxWidth = boxWidth;
    if (!s.opts.wrap && !s.opts.elide && s.opts.maxLines <= 0) s.opts.maxWidth = kUnbounded;
    if (s.opts.wrap) s.opts.elide = false;
    return s;
}

Rect drawSpec(Painter& p, const Widget& w, std::string_view text, Rect box, const TextSpec& spec, float boxWidth,
              const Rect* overflowClip) {
    Context* ctx = w.context();
    if (!ctx || !std::isfinite(box.x) || !std::isfinite(box.y) || !std::isfinite(box.w) || !std::isfinite(box.h))
        return {};
    const Style& style = styleOf(w, spec);
    return paintShape(p, *ctx, style, shapeOf(w, text, spec, boxWidth), spec.color.value_or(style.foreground), box,
                      alignFraction(spec.align), alignFraction(spec.verticalAlign), overflowClip);
}

// The scale a widget's text is measured at: its window's, with no transform.
float textScaleOf(const Widget& w, const Context& ctx) {
    return ctx.userScale() * (w.window() ? w.window()->dpiScale() : 1.0f);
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
        // A picture casts the shadow of its shape, which takes a variant even without either.
        const TextShadow& sh = *deco.textShadow;
        const float width = deco.textOutline && deco.textOutline->width > 0 ? deco.textOutline->width : 0.0f;
        const GlyphVariant v{width * decoScale, sh.blur > 0 ? sh.blur * decoScale : 0.0f,
                             !run.colorGlyphs.empty()};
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
    return ctx->textCache().measure(ctx->fonts(), text, fontKeyOf(w, font), font.fontSize, textScaleOf(w, *ctx),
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

std::string singleLineText(std::string_view in) {
    std::string out;
    out.reserve(in.size());
    for (std::size_t i = 0; i < in.size();) {
        const std::size_t start = i;
        const char32_t cp = decodeUtf8(in, i);
        if (cp == U'\r' || cp == U'\n' || cp == U'\t') out += ' ';
        else if (cp < 0x20 || (cp >= 0x7F && cp <= 0x9F)) continue;
        else if (cp == 0xFFFD && i - start == 1) out += "\xEF\xBF\xBD";
        else out.append(in.substr(start, i - start));
    }
    return out;
}

namespace {

// The left and right edge of the room of the character at byte `at`, from the left edge of the text's
// glyphs, without letter spacing.
std::pair<float, float> characterEdges(FontProvider& fonts, std::string_view text, std::size_t at, const FontKey& font,
                                       float size, float scale, TextOptions o) {
    const std::vector<CaretStop> stops = fonts.caretStopsFor(text, font, size, scale, o);
    const auto after = std::ranges::upper_bound(stops, at, {}, [](const CaretStop& s) { return std::size_t{s.byte}; });
    if (after == stops.begin() || after == stops.end()) return {0.f, 0.f};
    // The box of cluster i goes from its stop to where the next stop says it ends.
    const auto boxOf = [&](std::size_t i) -> std::pair<float, float> {
        const float end = std::isnan(stops[i + 1].before) ? stops[i + 1].x : stops[i + 1].before;
        return std::minmax({stops[i].x, end});
    };
    const auto i = static_cast<std::size_t>(after - stops.begin()) - 1;
    auto [left, right] = boxOf(i);
    float spacing = std::isfinite(o.letterSpacing) ? std::clamp(o.letterSpacing, -kMaxLetterSpacing, kMaxLetterSpacing) : 0.f;
    if (spacing != 0) {
        // Some providers ignore it.
        o.letterSpacing = 0;
        if (rowWidth(fonts.caretStopsFor(text, font, size, scale, o)) == rowWidth(stops)) spacing = 0;
        else o.letterSpacing = spacing;
    }
    if (spacing != 0) {
        // The room between two clusters belongs to the one that is read first: of two that read in
        // different directions, the one the paragraph's direction puts first.
        const bool rtlLine = readingOrder(text, o.direction, o.singleRun).base == 1;
        const auto touch = [](float a, float b) { return std::fabs(a - b) < 1e-2f; };
        bool before = false, behind = false;
        for (std::size_t k = 0; k + 1 < stops.size(); ++k) {
            const auto [l, r] = boxOf(k);
            if (k == i || touch(l, r)) continue;
            const bool rtl = stops[k].rtl == stops[i].rtl ? stops[i].rtl : rtlLine;
            before = before || (rtl && touch(r, left));
            behind = behind || (!rtl && touch(l, right));
        }
        if (before) left += spacing;
        if (behind) right -= spacing;
    }
    const float room = trailingBlankRoom(text, stops, o);
    return {left - room, right - room};
}

}  // namespace

void paintMnemonicLine(Painter& p, const Widget& w, std::string_view text, std::size_t at, Rect box, Color c) {
    Context* ctx = w.context();
    if (!ctx) return;
    const Style& st = w.style();
    const FontKey font = fontKeyOf(w);
    const auto [from, to] = characterEdges(ctx->fonts(), text, at, font, st.fontSize, p.scale(), styledOptions(st, {}));
    const float left = std::max(from, 0.f), right = std::min(to, box.w);
    if (!(right > left)) return;
    const float top = box.y + (box.h - measureText(w, text, {}).h) * 0.5f;
    const float ascent = ctx->fonts().metricsFor(font, st.fontSize, p.scale()).ascent;
    p.fillRect({box.x + left, top + ascent + 1, right - left, 1}, c);
}

}  // namespace wb::detail

namespace wb {

Size Widget::measureText(std::string_view text, const TextSpec& spec) const {
    Context* ctx = context();
    if (!ctx) return {0, 0};
    const detail::TextShape s = detail::shapeOf(*this, text, spec, std::numeric_limits<float>::infinity());
    return ctx->textCache().measure(ctx->fonts(), s.text, s.font, s.size, detail::textScaleOf(*this, *ctx), s.opts);
}

Rect Widget::drawText(Painter& p, std::string_view text, Rect box, const TextSpec& spec) const {
    return detail::drawSpec(p, *this, text, box, spec, std::max(0.0f, box.w), &box);
}

Rect Widget::drawTextAt(Painter& p, std::string_view text, Vec2 point, const TextSpec& spec) const {
    return detail::drawSpec(p, *this, text, {point.x, point.y, 0, 0}, spec, std::numeric_limits<float>::infinity(),
                            nullptr);
}

}  // namespace wb
