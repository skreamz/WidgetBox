#pragma once
// Internal text helpers shared by the text-drawing widgets (not installed).
#include <string_view>

#include "widgetbox/font.hpp"
#include "widgetbox/widget.hpp"

namespace wb::detail {

// The widget's font family: style().fontFamily, else the theme's token family.
std::string_view fontFamilyOf(const Widget& w);

// The text's size in layout units through the context's FontProvider, using the widget's font
// family, style().fontSize and its window's scale (user scale times dpi). {0, 0} outside a
// context.
Size measureText(const Widget& w, std::string_view text, const TextOptions& o);

// As above, with the font (family, else the theme's token family, and size) of `font`
// instead of the widget's style (a part's style: a table header's sections).
Size measureText(const Widget& w, const Style& font, std::string_view text, const TextOptions& o);
void paintText(Painter& p, const Widget& w, const Style& font, std::string_view text, Rect box, Color c,
               const TextOptions& o, Align h = Align::Start);

// Shapes and draws `text` in `box`, vertically centred and aligned horizontally by `h` (Fill
// draws like Start). A one-line run is aligned by its size. A run of several lines (wrapped, or
// with line breaks) aligns each line on its own by its glyph quads' extent, so spaces at a
// line's ends do not count. When the run overflows `box`, the glyphs are clipped to `box`.
void paintText(Painter& p, const Widget& w, std::string_view text, Rect box, Color c, const TextOptions& o,
               Align h = Align::Start);

// As above, but an overflowing run is clipped to `overflowClip` instead of `box` (Label clips
// to its bounds, not its content box). With `elidedAtStart`, an elided run draws like Start
// whatever `h` is: it fills the box, short of a glyph's slack.
void paintText(Painter& p, const Widget& w, std::string_view text, Rect box, Color c, const TextOptions& o,
               Align h, Rect overflowClip, bool elidedAtStart = false);

}  // namespace wb::detail
