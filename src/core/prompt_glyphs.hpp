#pragma once
// The built-in button prompt glyphs (internal): what a gamepad button looks like in each input
// family when the theme has no icon for it. Vector only: text through the widget's font, shapes
// through the Painter.
#include <string_view>

#include "widgetbox/color.hpp"
#include "widgetbox/event.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/theme.hpp"

namespace wb::detail {

struct PromptGlyph {
    // Text and Dpad draw as their name says; the rest are the PlayStation face shapes.
    enum class Kind { Text, Cross, Circle, Square, Triangle, Dpad } kind = Kind::Text;
    std::string_view text{};  // for Text
    // Whether the glyph sits in a pill (wider than tall) rather than a circle.
    bool pill = false;
    GamepadButton button = GamepadButton::A;  // for Dpad: the arm that is filled
};

// The glyph for `button` in a gamepad family (KeyboardMouse and Touch count as Gamepad).
PromptGlyph promptGlyph(InputFamily family, GamepadButton button);

// Draws the glyph's plate (circle or pill) and rim, and its content, in `box`.
// `text` is called for a Text glyph with the content box and the text colour.
template <class DrawText>
void paintPromptGlyph(Painter& p, const ThemeTokens& tk, Rect box, const PromptGlyph& g, DrawText&& drawText);

// The shape part of a glyph (every kind but Text) inside `box`.
void paintPromptShape(Painter& p, const ThemeTokens& tk, Rect box, const PromptGlyph& g);
// The plate: a circle or pill with a rim.
void paintPromptPlate(Painter& p, const ThemeTokens& tk, Rect box);

template <class DrawText>
void paintPromptGlyph(Painter& p, const ThemeTokens& tk, Rect box, const PromptGlyph& g, DrawText&& drawText) {
    paintPromptPlate(p, tk, box);
    if (g.kind == PromptGlyph::Kind::Text) drawText(box, tk.palette.text);
    else paintPromptShape(p, tk, box, g);
}

}  // namespace wb::detail
