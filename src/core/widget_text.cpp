#include "widget_text.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "caret_moves.hpp"
#include "mirror.hpp"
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

TextOptions wrappingOptions(const Context& ctx, TextOptions o) {
    if (o.wrap && ctx.keepKoreanWords()) o.keepKoreanWords = true;
    return o;
}

namespace {

// Calls fn(i, line) for each quad of `run`, a plain text of `lines` lines (at least one). The run's own lines
// say which one a quad is in, as a mark may reach far into the next. Of a provider that tells no lines, it is
// the one of `lines` equal bands that holds the quad's centre.
template <class Fn>
void eachQuad(const GlyphRun& run, std::size_t lines, Fn&& fn) {
    const std::size_t n = run.dst.size();
    if (tellsLines(run, lines)) {
        std::size_t i = 0;
        for (std::size_t li = 0; li < lines; ++li)
            for (const std::size_t end = std::min<std::size_t>(run.lines[li].glyphEnd, n); i < end; ++i) fn(i, li);
        return;
    }
    const float lineH = run.size.h / static_cast<float>(lines);
    for (std::size_t i = 0; i < n; ++i) {
        const Rect& d = run.dst[i];
        const float band = lineH > 0 ? std::floor((d.y + d.h * 0.5f) / lineH) : 0.0f;
        fn(i, std::isfinite(band) && band > 0 ? std::min(lines - 1, static_cast<std::size_t>(band)) : std::size_t{0});
    }
}

// What aligning several lines one by one needs, kept between calls so that a steady frame
// allocates nothing (painting runs no user code that could re-enter it).
struct LineScratch {
    std::vector<float> lo, hi, shifts;
    std::vector<std::uint32_t> byte;  // of a glyph on each line
    GlyphRun run;
};
LineScratch& lineScratch() {
    thread_local LineScratch s;
    return s;
}

constexpr float kEps = 1e-3f;  // a text this much wider than its box still fits

// Which paragraphs of a text read right to left. It remembers the last one it was asked about, so asking
// for each line in turn reads the text once.
class ParagraphDirections {
public:
    ParagraphDirections(std::string_view text, const TextOptions& o) : text_(text), options_(o) {}
    // The paragraph that holds byte `at`; a line break belongs to the one before it.
    bool rightToLeft(std::size_t at) {
        if (options_.singleRun || options_.direction != TextDirection::Auto)
            return options_.direction == TextDirection::RightToLeft;
        at = std::min(at, text_.size());
        if (!known_ || at < begin_ || at > end_) {
            const std::size_t before = at > 0 ? text_.rfind('\n', at - 1) : std::string_view::npos;
            begin_ = before == std::string_view::npos ? 0 : before + 1;
            end_ = std::min(text_.find('\n', at), text_.size());
            rtl_ = readsRightToLeft(text_.substr(begin_, end_ - begin_), TextDirection::Auto);
            known_ = true;
        }
        return rtl_;
    }

private:
    std::string_view text_;
    const TextOptions& options_;
    std::size_t begin_ = 0, end_ = 0;
    bool known_ = false, rtl_ = false;
};

// Where a text goes across in its box: `at` is the fraction of the free room before it, from the left of the
// screen. One that `starts` (Align::Start and Fill) shows the start of its paragraph when it is cut.
struct Across {
    float at = 0;
    bool starts = false;
};

// What the clip shows, from the box's left edge.
struct Room {
    float left = 0, right = 0;
    float pixel = 0;

    Room(Rect box, Rect clip, float scale)
        : left(clip.x - box.x), right(clip.x + clip.w - box.x), pixel(scale > 0 ? 1 / scale : 0.0f) {}
    // Whether the glyphs from `lo` to `hi` are cut at a side: by more than a pixel, as a glyph's quad is
    // rounded to whole ones.
    bool cuts(float lo, float hi) const { return lo < left - pixel || hi > right + pixel; }
};

// From where to where glyphs and pictures reach across. An advance is wider: it has the blank room of its glyph.
struct Ink {
    float lo = std::numeric_limits<float>::infinity(), hi = -std::numeric_limits<float>::infinity();

    void add(std::span<const Rect> quads) {
        for (const Rect& d : quads)
            if (d.w > 0) add(d);
    }
    void add(const Rect& d) {
        lo = std::min(lo, d.x);
        hi = std::max(hi, d.x + d.w);
    }
};

// The fraction of the free room before a line of text that shows the start of its paragraph.
float startFraction(bool rightToLeft) { return rightToLeft ? 1.0f : 0.0f; }

// The fraction for the one line of `run`, which is `text` shaped with `o`. The glyphs are looked at only when
// the advance is too wide and the text reads against the side it stands at.
float lineFraction(const GlyphRun& run, std::string_view text, const TextOptions& o, float boxW, const Room& room,
                   Across across) {
    if (!across.starts || !(run.size.w > boxW + kEps)) return across.at;
    const float start = startFraction(ParagraphDirections(text, o).rightToLeft(0));
    if (start == across.at) return across.at;
    Ink ink;
    ink.add(run.dst);
    const float x = (boxW - run.size.w) * across.at;
    return room.cuts(x + ink.lo, x + ink.hi) ? start : across.at;
}

// How the lines of a run of several move, and the room that they take in the box and beside it.
struct LinePlaces {
    std::span<const float> shifts;         // empty: no line moves
    bool cut = false;                      // a line shows its paragraph's start and not its alignment
    bool atLeft = false, atRight = false;  // a line wider than the box stands at this side of it
    float left = 0, right = 0;
};

// For a multi-line `run` of `text`: how far each line's quads move so that the line's extent (its leftmost
// quad's left to its rightmost quad's right) sits at `across` (0.5 centre, 1 end) of `boxW`. At 0 a line stays
// where the run has it. With `keepStart` a line that `room` would cut shows its paragraph's start. A glyph
// belongs to the line that the run says (eachQuad), so a mark that reaches into another line neither moves with
// that one nor widens it. A line with no quads moves by 0. The shifts are valid until the next call.
LinePlaces placeLines(const GlyphRun& run, std::string_view text, const TextOptions& o, float boxW,
                      const Room& room, float across, bool keepStart) {
    LinePlaces places;
    const std::size_t lines = static_cast<std::size_t>(run.lineCount);
    auto& [lo, hi, out, byte, unused] = lineScratch();
    lo.assign(lines, std::numeric_limits<float>::infinity());
    hi.assign(lines, -std::numeric_limits<float>::infinity());
    byte.assign(lines, 0);
    eachQuad(run, lines, [&](std::size_t i, std::size_t li) {
        const Rect& d = run.dst[i];
        if (i < run.clusters.size()) byte[li] = run.clusters[i];
        lo[li] = std::min(lo[li], d.x);
        hi[li] = std::max(hi[li], d.x + d.w);
    });
    out.assign(lines, 0.0f);
    ParagraphDirections directions(text, o);
    bool moves = false;
    for (std::size_t li = 0; li < lines; ++li) {
        if (!(lo[li] <= hi[li])) continue;
        const float width = hi[li] - lo[li];
        const auto shiftAt = [&](float f) { return f > 0 ? (boxW - width) * f - lo[li] : 0.0f; };
        float at = across;
        if (keepStart && hi[li] > boxW + kEps) {
            const float start = startFraction(directions.rightToLeft(byte[li]));
            if (start != at && room.cuts(lo[li] + shiftAt(at), hi[li] + shiftAt(at))) {
                at = start;
                places.cut = true;
            }
            (at > 0 ? places.atRight : places.atLeft) = true;
        }
        out[li] = shiftAt(at);
        moves = moves || out[li] != 0;
        places.left = std::min(places.left, lo[li] + out[li]);
        places.right = std::max(places.right, hi[li] + out[li]);
    }
    if (moves) places.shifts = out;
    return places;
}

// A copy of `run` (laid out as the run `shifts` came from: the same size and lineCount) with each
// quad moved by its line's shift. Valid until the next call.
const GlyphRun& shifted(const GlyphRun& run, std::span<const float> shifts) {
    GlyphRun& out = lineScratch().run;
    out = run;
    eachQuad(run, shifts.size(), [&](std::size_t i, std::size_t li) { out.dst[i].x += shifts[li]; });
    return out;
}

// As shifted, for rich text, whose lines have heights of their own: without GlyphRun::lines none moves.
const GlyphRun& richShifted(const GlyphRun& run, std::span<const float> shifts) {
    if (shifts.empty()) return run;
    GlyphRun& out = lineScratch().run;
    out = run;
    std::size_t i = 0;
    for (std::size_t li = 0; li < std::min(shifts.size(), run.lines.size()); ++li)
        for (; i < std::min<std::size_t>(run.lines[li].glyphEnd, out.dst.size()); ++i) out.dst[i].x += shifts[li];
    return out;
}

bool outlineShows(const Style& s) { return s.textOutline && s.textOutline->width > 0 && s.textOutline->color.a > 0; }
bool shadowShows(const Style& s) {
    return s.textShadow && s.textShadow->color.a > 0 && std::isfinite(s.textShadow->offset.x) &&
           std::isfinite(s.textShadow->offset.y);
}

// The fraction of the free room before the text.
float alignFraction(Align a) { return a == Align::Center ? 0.5f : a == Align::End ? 1.0f : 0.0f; }
// Where `a` puts a text in `w`: Start is at the right in a right-to-left layout.
Across acrossIn(const Widget& w, Align a) {
    const bool starts = a == Align::Start || a == Align::Fill;
    return {alignFraction(sided(starts ? Align::Start : a, rtl(w))), starts};
}

// Shapes `shape` and draws it in `box` (an empty one at a point works too: the text then hangs off
// it by the fractions), in `c` with the decorations of `deco`. With an `overflowClip`, a text bigger than
// `box` is clipped to it, and a line that starts and would be cut at a side shows the start of its paragraph.
// Returns the text's box.
Rect paintShape(Painter& p, Context& ctx, const Style& deco, const TextShape& shape, Color c, Rect box, Across across,
                float fy, const Rect* overflowClip) {
    const std::shared_ptr<const GlyphRun> shaped =
        ctx.textCache().shape(ctx.fonts(), shape.text, shape.font, shape.size, p.scale(), shape.opts);
    const GlyphRun& run = *shaped;
    const bool tooWide = overflowClip && run.size.w > box.w + kEps;
    const bool several = run.lineCount > 1;
    const bool keepStart = tooWide && across.starts;
    const Room room(box, overflowClip ? *overflowClip : box, p.scale());
    const float fx = keepStart && !several ? lineFraction(run, shape.text, shape.opts, box.w, room, across) : across.at;
    const bool perLine = several && (fx > 0 || keepStart);
    LinePlaces places;
    if (perLine) places = placeLines(run, shape.text, shape.opts, box.w, room, fx, keepStart);
    Rect placed{box.x + (box.w - run.size.w) * fx, box.y + (box.h - run.size.h) * fy, run.size.w, run.size.h};
    if (places.cut && places.atLeft && places.atRight) {
        placed.x = box.x + places.left;
        placed.w = places.right - places.left;
    } else if (places.cut) {
        placed.x = places.atLeft ? box.x : box.x + box.w - run.size.w;
    }
    if (shape.text.empty() || !drawsText(deco, c)) return placed;
    // One line moves as a whole; several lines are aligned one by one, in a copy of the cached run.
    const Vec2 origin{perLine ? box.x : placed.x, placed.y};
    const bool clip = tooWide || (overflowClip && run.size.h > box.h + kEps);
    if (clip) p.pushClip(*overflowClip);
    drawDecoratedRun(p, ctx, deco, shape, run, origin, c, places.shifts);
    if (clip) p.popClip();
    return placed;
}

void paintRun(Painter& p, const Widget& w, const Style& style, float size, std::string_view text, Rect box, Color c,
              const TextOptions& o, Align h, Rect overflowClip) {
    Context* ctx = w.context();
    if (!ctx || text.empty() || !drawsText(style, c)) return;
    paintShape(p, *ctx, style, {text, fontKeyOf(w, style), size, wrappingOptions(*ctx, styledOptions(style, o))}, c, box,
               acrossIn(w, h), 0.5f, &overflowClip);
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
    if (const Context* ctx = w.context()) s.opts = wrappingOptions(*ctx, s.opts);
    return s;
}

Rect drawSpec(Painter& p, const Widget& w, std::string_view text, Rect box, const TextSpec& spec, float boxWidth,
              const Rect* overflowClip) {
    Context* ctx = w.context();
    if (!ctx || !std::isfinite(box.x) || !std::isfinite(box.y) || !std::isfinite(box.w) || !std::isfinite(box.h))
        return {};
    const Style& style = styleOf(w, spec);
    return paintShape(p, *ctx, style, shapeOf(w, text, spec, boxWidth), spec.color.value_or(style.foreground), box,
                      acrossIn(w, spec.align), alignFraction(spec.verticalAlign), overflowClip);
}

}  // namespace

float textScaleOf(const Widget& w, const Context& ctx) {
    return ctx.userScale() * (w.window() ? w.window()->dpiScale() : 1.0f);
}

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
                       std::vector<Color>& colorScratch, std::span<const float> shifts) {
    if (shadowShows(deco) || outlineShows(deco)) {
        TextCache& cache = ctx.textCache();
        FontProvider& fonts = ctx.fonts();
        const auto variant = [&](GlyphVariant v) { return cache.shapeRunsVariant(fonts, runs, p.scale(), opts, v); };
        const auto draw = [&](const GlyphRun& r, Vec2 at, Color col) { p.glyphRun(richShifted(r, shifts), at, col); };
        drawShadowAndOutline(deco, run, origin, 1.0f, variant, draw);
    }
    const GlyphRun& shown = richShifted(run, shifts);
    if (run.colors.size() == run.dst.size() && !run.colors.empty()) {
        colorScratch.resize(run.colors.size());
        for (std::size_t i = 0; i < run.colors.size(); ++i) colorScratch[i] = run.colors[i].value_or(fill);
        p.glyphRun(shown, origin, std::span<const Color>(colorScratch));
    } else if (fill.a > 0) {
        p.glyphRun(shown, origin, fill);
    }
}

namespace {

// Whether the first paragraph of rich text reads right to left. It may go through several runs.
bool firstParagraphRightToLeft(std::span<const TextRun> runs, const TextOptions& o) {
    if (o.singleRun || o.direction != TextDirection::Auto) return o.direction == TextDirection::RightToLeft;
    std::size_t isolates = 0;
    for (const TextRun& r : runs) {
        const std::size_t end = r.utf8.find('\n');
        if (const auto rtl = firstLetterRightToLeft(r.utf8.substr(0, end), isolates)) return *rtl;
        if (end != std::string_view::npos) break;
    }
    return false;
}

}  // namespace

RichPlace placeRich(const Widget& w, const GlyphRun& run, std::span<const TextRun> runs, const TextOptions& o,
                    Rect box, Rect clip, float scale, Align h, std::vector<float>& shifts) {
    const Across across = acrossIn(w, h);
    RichPlace place{(box.w - run.size.w) * across.at, {}};
    if (!across.starts || !(run.size.w > box.w + kEps)) return place;
    const Room room(box, clip, scale);
    const auto cut = [&](const Ink& ink) { return room.cuts(place.x + ink.lo, place.x + ink.hi); };
    if (run.lines.empty()) {
        const float start = startFraction(firstParagraphRightToLeft(runs, o));
        if (start == across.at) return place;
        Ink ink;
        ink.add(run.dst);
        for (const InlineBox& b : run.inlineBoxes) ink.add(b.rect);
        if (cut(ink)) place.x = (box.w - run.size.w) * start;
        return place;
    }
    shifts.assign(run.lines.size(), 0.0f);
    std::size_t first = 0;  // the line's first glyph
    for (std::size_t li = 0; li < run.lines.size(); ++li) {
        const RichLine& l = run.lines[li];
        const std::size_t begin = std::exchange(first, std::clamp<std::size_t>(l.glyphEnd, first, run.dst.size()));
        const float start = startFraction(l.rightToLeft);
        if (start == across.at || !(l.width > box.w + kEps)) continue;
        Ink ink;
        ink.add(std::span<const Rect>(run.dst).subspan(begin, first - begin));
        for (const InlineBox& b : run.inlineBoxes)
            if (b.line == li) ink.add(b.rect);
        if (!cut(ink)) continue;
        shifts[li] = (box.w - l.width) * (start - across.at);
        place.shifts = shifts;
    }
    return place;
}

Size measureText(const Widget& w, std::string_view text, const TextOptions& o) {
    return measureText(w, w.style(), text, o);
}

Size measureText(const Widget& w, const Style& font, std::string_view text, const TextOptions& o) {
    Context* ctx = w.context();
    if (!ctx) return {0, 0};
    return ctx->textCache().measure(ctx->fonts(), text, fontKeyOf(w, font), font.fontSize, textScaleOf(w, *ctx),
                                    wrappingOptions(*ctx, styledOptions(font, o)));
}

Size measureTextAt(const Widget& w, float size, std::string_view text, const TextOptions& o) {
    Context* ctx = w.context();
    if (!ctx) return {0, 0};
    return ctx->textCache().measure(ctx->fonts(), text, fontKeyOf(w), size, textScaleOf(w, *ctx),
                                    wrappingOptions(*ctx, styledOptions(w.style(), o)));
}

void paintText(Painter& p, const Widget& w, const Style& font, std::string_view text, Rect box, Color c,
               const TextOptions& o, Align h) {
    paintRun(p, w, font, font.fontSize, text, box, c, o, h, box);
}

void paintText(Painter& p, const Widget& w, std::string_view text, Rect box, Color c, const TextOptions& o,
               Align h) {
    paintText(p, w, text, box, c, o, h, box);
}

void paintText(Painter& p, const Widget& w, std::string_view text, Rect box, Color c, const TextOptions& o,
               Align h, Rect overflowClip) {
    paintRun(p, w, w.style(), w.style().fontSize, text, box, c, o, h, overflowClip);
}

void paintTextAt(Painter& p, const Widget& w, float size, std::string_view text, Rect box, Color c,
                 const TextOptions& o, Align h, Rect overflowClip) {
    paintRun(p, w, w.style(), size, text, box, c, o, h, overflowClip);
}

void paintText(Painter& p, const Widget& w, const Style& font, std::string_view text, Rect box, Color c,
               const TextOptions& o, Align h, Rect overflowClip) {
    paintRun(p, w, font, font.fontSize, text, box, c, o, h, overflowClip);
}

namespace {

constexpr float kFitStep = 0.5f;  // between two font sizes that are tried
constexpr int kFitLayouts = 8;    // the most layouts that finding a size may take

// A text laid out at one size. `lines` is filled only for wrapped text with a line limit.
struct Laid {
    Size size;
    int lines = 0;
};

struct FitTask {
    float full = 0, least = 0;  // full > least
    Size room;                  // with the tolerance
    bool wrap = false;
    int maxLines = 0;
    int layouts = kFitLayouts;
};

// The largest size from `full` down to `least` that fits, or `least`, which is not tried. `across(size)` is
// how wide the text at `size` must have it (wrapped: its widest piece) and `down(size)` the wrapped text in
// the room; each call is a layout. Widths grow with the size in a straight line, near enough, so that two
// of them nearly tell the size that fits. Heights go in jumps, and are searched by halves.
template <class Across, class Down>
float largestFitting(const FitTask& t, Across&& across, Down&& down) {
    const auto sizeAt = [&](int step) { return std::max(t.full - kFitStep * static_cast<float>(step), t.least); };
    const float steps = std::ceil((t.full - t.least) / kFitStep - 1e-3f);
    int fits = static_cast<int>(std::clamp(steps, 1.0f, 1.0e6f)), tooBig = -1;
    // The first step that is no bigger than `size`, and at least `low` and at most `high`.
    const auto stepOf = [&](float size, int low, int high) {
        return static_cast<int>(std::clamp(std::ceil((t.full - size) / kFitStep - 1e-3f), static_cast<float>(low),
                                           static_cast<float>(high)));
    };
    int narrowEnough = fits;  // the first step whose width is known to fit
    struct Sample {
        float size = 0, width = 0;
    } narrow, wide;
    bool tooWide = false;  // why `tooBig` is
    float highSize = 0, ratio = 1;  // the last size that was too high, and what it had of the height it needs
    int left = t.layouts, guesses = 0;
    for (int step = 0;;) {
        const float size = sizeAt(step);
        const bool measures = !t.wrap || step < narrowEnough;
        if (left < (measures ? 1 : 0) + (t.wrap ? 1 : 0)) return sizeAt(fits);
        bool ok = true;
        if (measures) {
            --left;
            const float width = across(size);
            ok = width <= t.room.w;
            (ok ? narrow : wide) = {size, width};
            if (ok) narrowEnough = step;
            else tooWide = true;
        }
        if (ok && t.wrap) {
            --left;
            const Laid laid = down(size);
            const bool many = t.maxLines > 0 && laid.lines > t.maxLines;
            ok = laid.size.h <= t.room.h && !many;
            if (!ok) {
                tooWide = false;
                highSize = size;
                ratio = t.room.h / laid.size.h;
                if (many) ratio = std::min(ratio, static_cast<float>(t.maxLines) / static_cast<float>(laid.lines));
            } else if (const float most = size * t.room.h / laid.size.h; step > 0 && std::isfinite(most)) {
                // A bigger text has as many lines or more, each higher: none above `most` fits. Three steps less
                // for line heights that are rounded to whole pixels.
                tooBig = std::max(tooBig, stepOf(most, 0, step) - 3);
            }
        }
        (ok ? fits : tooBig) = step;
        if (fits - tooBig <= 1) return sizeAt(fits);

        const int middle = tooBig + (fits - tooBig) / 2;
        float guess = std::numeric_limits<float>::quiet_NaN();
        if (tooWide && guesses++ < 4)
            guess = narrow.size + (t.room.w - narrow.width) * (wide.size - narrow.size) / (wide.width - narrow.width);
        else if (!tooWide && fits - tooBig - 1 >= 1 << left)
            // Too many for halves alone. Lines get fewer and lower, so the height goes with the square.
            guess = highSize * std::sqrt(ratio);
        step = std::isfinite(guess) ? stepOf(guess, tooBig + 1, fits - 1) : middle;
        if (!tooWide && step == fits - 1) step = middle;
    }
}

template <class T>
void appendRaw(std::string& s, const T& v) {
    static_assert(std::is_arithmetic_v<T> || std::is_enum_v<T>);
    s.append(reinterpret_cast<const char*>(&v), sizeof v);
}
void appendText(std::string& s, std::string_view v) {
    appendRaw(s, v.size());
    s.append(v);
}

// Everything that the size depends on, into `key`.
void fitKey(std::string& key, const Widget& w, FontProvider& fonts, std::span<const TextRun> runs, bool rich,
            const TextOptions& o, float full, float least, float scale, Size room) {
    key.clear();
    // The layout epoch tells of another provider, which could have the address and generations of this one.
    appendRaw(key, w.window() ? w.window()->layoutEpoch() : std::uint64_t{0});
    appendRaw(key, fonts.fontsGeneration());
    appendRaw(key, fonts.wordBreakerGeneration());
    for (const float f : {full, least, scale, room.w, room.h, o.letterSpacing, o.lineHeight}) appendRaw(key, f);
    appendRaw(key, o.maxLines);
    appendRaw(key, o.direction);
    for (const bool b : {rich, o.wrap, o.keepKoreanWords}) appendRaw(key, b);
    for (const TextRun& r : runs) {
        for (const float f : {r.size, r.inlineBox.w, r.inlineBox.h}) appendRaw(key, f);
        appendRaw(key, r.font.weight);
        appendRaw(key, r.font.italic);
        appendText(key, r.font.family);
        appendText(key, r.utf8);
    }
}

// fittedSize of `runs`: one that is the whole text when it is not `rich`.
float findFit(TextFit& fit, const Widget& w, Context& ctx, std::span<const TextRun> runs, bool rich, TextOptions o,
              Size room) {
    const Style& style = w.style();
    const float full = style.fontSize, least = fit.least * w.fontFactor();
    if (!(least < full) || !std::isfinite(full)) return full;
    o = wrappingOptions(ctx, styledOptions(style, o));
    const float scale = textScaleOf(w, ctx);
    FontProvider& fonts = ctx.fonts();
    fitKey(fit.next, w, fonts, runs, rich, o, full, least, scale, room);
    if (fit.next == fit.key) return fit.size;

    TextCache& cache = ctx.textCache();
    const auto lay = [&](float size, const TextOptions& opts) -> Laid {
        if (!rich) return {cache.measure(fonts, runs[0].utf8, runs[0].font, size, scale, opts)};
        fit.runs.assign(runs.begin(), runs.end());
        const float k = size / full;
        for (TextRun& r : fit.runs) {
            r.size *= k;
            r.inlineBox = {r.inlineBox.w * k, r.inlineBox.h * k};
        }
        const auto run = cache.shapeRuns(fonts, fit.runs, scale, opts);
        return {run->size, run->lineCount};
    };
    // The width that the text must have: that of its lines, or of its widest piece when it wraps.
    TextOptions acrossOptions = o;
    acrossOptions.elide = false;
    acrossOptions.maxWidth = o.wrap ? 0.0f : std::numeric_limits<float>::infinity();
    if (o.wrap) acrossOptions.maxLines = 0;
    // All of its lines, to see whether the limit cuts some.
    TextOptions downOptions = o;
    downOptions.elide = false;
    downOptions.maxLines = 0;

    // What eliding allows (1/128 px, and at most the slack of fitsWidth): a box of the measured size that went
    // through layout units may be a float ulp short.
    const auto withSlack = [&](float v) { return v + std::min(1.0f / 128 / scale, 1e-3f * std::max(1.0f, v)); };
    FitTask task{.full = full, .least = least, .room = {withSlack(room.w), withSlack(room.h)}, .wrap = o.wrap,
                 .maxLines = std::max(o.maxLines, 0)};

    const bool countsLines = !rich && task.wrap && task.maxLines > 0;
    bool scaledLines = false;  // whether the provider knows TextOptions::lineHeight
    const auto pitchAt = [&](float size, bool scaled) {
        const float line = fonts.metricsFor(runs[0].font, size, scale).lineHeight;
        if (!scaled) return line;
        return static_cast<float>(
                   std::lround(std::clamp(std::round(line * scale) * o.lineHeight, 1.0f, 1048576.0f))) / scale;
    };
    if (countsLines && o.lineHeight > 0 && std::isfinite(o.lineHeight)) {
        TextOptions single = downOptions;
        single.wrap = false;
        const float one = cache.measure(fonts, " ", runs[0].font, full, scale, single).h;
        --task.layouts;
        scaledLines = std::fabs(one - pitchAt(full, true)) < std::fabs(one - pitchAt(full, false));
    }
    const auto across = [&](float size) { return lay(size, acrossOptions).size.w; };
    const auto down = [&](float size) {
        Laid laid = lay(size, downOptions);
        if (countsLines) laid.lines = static_cast<int>(std::lround(laid.size.h / pitchAt(size, scaledLines)));
        return laid;
    };
    const bool noRoom = !(room.w > 0) || (o.wrap && !(room.h > 0));
    const float size = noRoom ? least : largestFitting(task, across, down);
    fit.runs.clear();
    std::swap(fit.key, fit.next);
    fit.size = size;
    return size;
}

}  // namespace

bool setLeastSize(std::unique_ptr<TextFit>& fit, float least) {
    if (!(least > 0)) least = 0;
    if (least == (fit ? fit->least : 0.0f)) return false;
    if (least == 0) {
        fit.reset();
        return true;
    }
    if (!fit) fit = std::make_unique<TextFit>();
    fit->least = least;
    return true;
}

float fittedSize(TextFit& fit, const Widget& w, std::string_view text, const TextOptions& o, Size room) {
    Context* ctx = w.context();
    const float full = w.style().fontSize;
    if (!ctx || text.empty()) return full;
    const TextRun whole{.utf8 = text, .font = fontKeyOf(w), .size = full};
    return findFit(fit, w, *ctx, {&whole, 1}, false, o, room);
}

float fittedFactor(TextFit& fit, const Widget& w, std::span<const TextRun> runs, const TextOptions& o, Size room) {
    Context* ctx = w.context();
    const float full = w.style().fontSize;
    if (!ctx || runs.empty() || !(full > 0)) return 1;
    return findFit(fit, w, *ctx, runs, true, o, room) / full;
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
    const TextOptions o = styledOptions(st, {});
    const auto [from, to] = characterEdges(ctx->fonts(), text, at, font, st.fontSize, p.scale(), o);
    // Where paintText puts the text.
    const std::shared_ptr<const GlyphRun> run =
        ctx->textCache().shape(ctx->fonts(), text, font, st.fontSize, p.scale(), o);
    const float f = lineFraction(*run, text, o, box.w, Room(box, box, p.scale()), acrossIn(w, Align::Start));
    const float start = (box.w - run->size.w) * f;
    const float left = std::max(from + start, 0.f), right = std::min(to + start, box.w);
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
