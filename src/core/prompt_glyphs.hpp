#pragma once
// The built-in button prompt glyphs (internal): what a gamepad button looks like in each input
// family when the theme has no icon for it. Vector only: text through the widget's font, shapes
// through the Painter.
#include <optional>
#include <string>
#include <string_view>

#include "widgetbox/color.hpp"
#include "widgetbox/event.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/rich_text.hpp"
#include "widgetbox/shortcut.hpp"
#include "widgetbox/strings.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widget.hpp"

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
// Its text is from `strings` where it is a word ("Menu"), and good as long as that table is; what
// is a sign printed on the button ("LB", "R2", "PS", "+") is the same in every language.
PromptGlyph promptGlyph(const Strings& strings, InputFamily family, GamepadButton button);

// Draws the glyph's plate (circle or pill) and rim, and its content, in `box`.
// `text` is called for a Text glyph with the content box and the text colour.
template <class DrawText>
void paintPromptGlyph(Painter& p, const ThemeTokens& tk, Rect box, const PromptGlyph& g, DrawText&& drawText);

// The shape part of a glyph (every kind but Text) inside `box`.
void paintPromptShape(Painter& p, const ThemeTokens& tk, Rect box, const PromptGlyph& g);
// The plate: a circle or pill with a rim.
void paintPromptPlate(Painter& p, const ThemeTokens& tk, Rect box);

// What a prompt for `button` (pad and touch families) and `key` (KeyboardMouse) shows in `family`
// under `theme`: ButtonPrompt's rules (its class doc), shared with Label's inline prompts.
struct PromptShown {
    enum class Kind { Nothing, ThemeIcon, Glyph, Keycap } kind = Kind::Nothing;
    const NineSlice* icon = nullptr;  // ThemeIcon
    PromptGlyph glyph{};              // Glyph
    InputFamily family = InputFamily::Gamepad;
};
// The glyph's text is from `strings` (see promptGlyph): resolve it again for each use.
PromptShown resolvePrompt(const Theme& theme, const Strings& strings, InputFamily family,
                          const std::optional<GamepadButton>& button, const std::optional<Shortcut>& key);

// The icon's width at height `h`: h for a theme icon or a round glyph; a pill glyph or a keycap
// (whose text is `keyText`) fits its text in `font` plus padding, at least h. 0 for Nothing.
float promptIconWidth(const Widget& w, const Style& font, const PromptShown& s, std::string_view keyText, float h);

// Draws the icon in `box` (its text in `font`): the theme icon (a mark, tinted by font.markTint),
// the plate and glyph, or the keycap with `keyText`.
void paintPromptIcon(Painter& p, const Widget& w, const Style& font, const PromptShown& s, std::string_view keyText,
                     Rect box);

// The name of `button` as `family` shows it ("A", "Cross", "D-pad Up"); KeyboardMouse and Touch
// name it as the generic gamepad does. In the language of `strings`. Assigned to `out` (which keeps its capacity).
void promptButtonName(const Strings& strings, InputFamily family, GamepadButton button, std::string& out);

// RichText::plainText with the prompts' names from `strings`.
std::string plainText(const RichText& text, const Strings& strings);

template <class DrawText>
void paintPromptGlyph(Painter& p, const ThemeTokens& tk, Rect box, const PromptGlyph& g, DrawText&& drawText) {
    paintPromptPlate(p, tk, box);
    if (g.kind == PromptGlyph::Kind::Text) drawText(box, tk.palette.text);
    else paintPromptShape(p, tk, box, g);
}

}  // namespace wb::detail
