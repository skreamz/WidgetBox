#pragma once
// Internal text helpers shared by the text-drawing widgets (not installed).
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "widgetbox/font.hpp"
#include "widgetbox/widget.hpp"

namespace wb::detail {

// The widget's font family: style().fontFamily, else the theme's token family.
std::string_view fontFamilyOf(const Widget& w);

// The font `font` asks for: its family (else the theme's token family), its weight clamped to
// [100, 900] and its italic. The family views `font` or the widget's theme, so both must outlive
// the key. Every library call that measures or shapes text with a Style builds its key here.
FontKey fontKeyOf(const Widget& w, const Style& font);
// fontKeyOf(w, w.style()).
FontKey fontKeyOf(const Widget& w);

// `o` with the letter spacing of `font` (the rest as given). Every library call that measures or
// shapes text with a Style passes its options through here. The line height is not copied: only
// a widget that lays out multi-line text (Label, a wrapping toggle, the tooltip, Toast) sets o.lineHeight from its
// style (multiLineOptions); single-line text ignores Style::lineHeight.
TextOptions styledOptions(const Style& font, TextOptions o);
// `o` with the line height of `font`: for the widgets whose text can run to several lines.
TextOptions multiLineOptions(const Style& font, TextOptions o);
// `o` with the settings of `ctx` that say where text wraps (Context::keepKoreanWords), when it does wrap. The
// calls below that take a widget do it themselves; one that shapes through the text cache passes its options
// through here.
TextOptions wrappingOptions(const Context& ctx, TextOptions o);

// How a run was shaped (through the context's text cache, at the painter's scale), so that its
// decorations can be shaped the same way. `opts` are the options as passed to the cache (after
// styledOptions). `font` and `text` are views that must outlive the call.
struct TextShape {
    std::string_view text;
    FontKey font;
    float size = 0;
    TextOptions opts;
};

// Whether drawing text in `fill` with the decorations of `deco` draws anything: the fill is
// visible, or a decoration (Style::textShadow, Style::textOutline) is. A widget skips its text
// only when this is false, so outline-only and shadow-only (hollow) text still draws.
bool drawsText(const Style& deco, Color fill);

// `in` as a one-line field holds it: CR, LF and tab become spaces, the other control characters (Cc:
// U+0000..U+001F and U+007F..U+009F) are dropped, and every byte that does not start a valid
// sequence becomes U+FFFD.
std::string singleLineText(std::string_view in);

// The one place text decorations are drawn. Draws `run` (shaped as `shape` says) at `origin`:
// first the shadow of `deco` (at its offset; the blurred and/or outline glyph variant when the
// provider has them, else the plain glyphs), then its outline (the stroked variant; none when the
// provider has no variants), then the fill in `fill` (skipped when transparent). `shifts`, when
// not empty, moves the quads of each line across, the same for every layer.
// Colours take the painter's opacity. Without decorations it is exactly p.glyphRun(run, ...).
// `decoScale` (positive) multiplies the outline width and the shadow offset and blur, for text
// drawn at a multiple of its style's font size (a TransientLayer kind's fontScale).
void drawDecoratedRun(Painter& p, Context& ctx, const Style& deco, const TextShape& shape, const GlyphRun& run,
                      Vec2 origin, Color fill, std::span<const float> shifts = {}, float decoScale = 1);

// drawDecoratedRun for rich text: `run` is the cached shapeRuns of `runs` with `opts` at the
// painter's scale, and its decorations are shapeRunsVariant of the same. Glyphs take their
// GlyphRun::colors entry, else `fill` (`colorScratch` holds the resolved colours). The shadow and
// outline keep the colours of `deco`. `shifts` are placeRich's.
void drawDecoratedRuns(Painter& p, Context& ctx, const Style& deco, std::span<const TextRun> runs,
                       const TextOptions& opts, const GlyphRun& run, Vec2 origin, Color fill,
                       std::vector<Color>& colorScratch, std::span<const float> shifts = {});

// Where rich text goes across in `box`: the run at `x` from the box's left edge, and each line of
// it (GlyphRun::lines), its underlines and inline boxes too, `shifts` further (empty: none moves).
struct RichPlace {
    float x = 0;
    std::span<const float> shifts;  // into the vector given to placeRich
};
// `run` is `runs` shaped at `scale` with `o`, whose align is `h` turned by the direction of `w`. With Start (or
// Fill) a line that `clip` would cut at a side shows the start of its paragraph. When the provider tells no
// lines, the whole text moves, by its first paragraph.
RichPlace placeRich(const Widget& w, const GlyphRun& run, std::span<const TextRun> runs, const TextOptions& o,
                    Rect box, Rect clip, float scale, Align h, std::vector<float>& shifts);

// The text's size in layout units through the context's FontProvider, using the widget's font
// (fontKeyOf), style().fontSize, its letter spacing (styledOptions) and its
// window's scale (user scale times dpi). {0, 0} outside a context. The paintText calls shape
// the same way.
Size measureText(const Widget& w, std::string_view text, const TextOptions& o);

// As above, with the font (family, else the theme's token family, and size) of `font`
// instead of the widget's style (a part's style: a table header's sections).
Size measureText(const Widget& w, const Style& font, std::string_view text, const TextOptions& o);

// Shapes and draws `text` in `box`, vertically centred and aligned horizontally by `h` (Fill
// draws like Start). A one-line run is aligned by its size. A run of several lines (wrapped, or
// with line breaks) aligns each line on its own by its glyph quads' extent, so spaces at a
// line's ends do not count. When the run overflows `box`, the glyphs are clipped to `box`.
//
// Right to left the work is split. These helpers turn `h` round by the direction of `w`: Start is the
// right side of `box` then, so a caller passes its alignment as it is. The caller reflects `box`, once, as
// every other part it draws.
//
// With Start (or Fill) a line whose glyphs would be cut at a side shows the start of its paragraph, in both
// layouts: a left-to-right one loses its right end, and a right-to-left one its left end. Center and End
// keep their place, and are cut where they do not fit.
void paintText(Painter& p, const Widget& w, const Style& font, std::string_view text, Rect box, Color c,
               const TextOptions& o, Align h = Align::Start);
void paintText(Painter& p, const Widget& w, std::string_view text, Rect box, Color c, const TextOptions& o,
               Align h = Align::Start);

// As above, but an overflowing run is clipped to `overflowClip` instead of `box` (Label clips
// to its bounds, not its content box).
void paintText(Painter& p, const Widget& w, std::string_view text, Rect box, Color c, const TextOptions& o,
               Align h, Rect overflowClip);
void paintText(Painter& p, const Widget& w, const Style& font, std::string_view text, Rect box, Color c,
               const TextOptions& o, Align h, Rect overflowClip);

// As the last paintText, but the text at font size `size` (layout units) instead of the style's.
void paintTextAt(Painter& p, const Widget& w, float size, std::string_view text, Rect box, Color c,
                 const TextOptions& o, Align h, Rect overflowClip);
// measureText at font size `size` instead of the style's.
Size measureTextAt(const Widget& w, float size, std::string_view text, const TextOptions& o);

// The scale a widget's text is measured at: its window's, with no transform.
float textScaleOf(const Widget& w, const Context& ctx);

// The state of a widget whose text shrinks to fit (Label and Button, setShrinkToFit): the least size, and
// the size found last with all that it was found from.
struct TextFit {
    float least = 0;            // as set, before the font factor
    std::optional<Size> room;   // Button: what arrange() left for the text
    float size = 0;             // the size found for `key`
    std::string key, next;      // `next` is scratch
    std::vector<TextRun> runs;  // scratch
};
// Sets the least size (0, a negative value or NaN: none, and `fit` is null). False when it was so already.
bool setLeastSize(std::unique_ptr<TextFit>& fit, float least);

// The font size to draw `text` at in `room`: the style's when it fits, else the largest one that does, in
// steps of 0.5 down to the least size, which is the answer too when nothing fits. `o` are the options that
// paintText gets. Without wrap a text fits when its lines are within the width; with it, when they are
// within the height and o.maxLines and no unbreakable piece is wider than the room. Widths are those that
// measureText gives, which a provider may round up to whole pixels.
//
// It depends on nothing but what it is given, the widget's style and the Context's fonts and settings: never
// on the size found before. `fit` only saves finding it again. Finding takes about log2 of the number of steps
// in layouts, and as many again for wrapped text. They are made at the scale that measureText uses, so that one
// that doesn't wrap always fits a box of its measured size; so does wrapped text, unless o.maxLines cuts it or
// it has a piece wider than the box.
float fittedSize(TextFit& fit, const Widget& w, std::string_view text, const TextOptions& o, Size room);
// The same for rich text at its full size, built at textScaleOf: what to multiply every size of `runs` by,
// 1 or less.
float fittedFactor(TextFit& fit, const Widget& w, std::span<const TextRun> runs, const TextOptions& o, Size room);

// Draws the line under a mnemonic: the character at byte `at` of `text`, one line that paintText drew
// in `box` with no options. It is as wide as the character without its letter spacing, wherever the
// text's reading order puts that, and ends at the box's edge.
void paintMnemonicLine(Painter& p, const Widget& w, std::string_view text, std::size_t at, Rect box, Color c);

}  // namespace wb::detail
