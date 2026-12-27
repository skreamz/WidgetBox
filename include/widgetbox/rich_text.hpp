#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "widgetbox/color.hpp"
#include "widgetbox/event.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/shortcut.hpp"

namespace wb {

/// @addtogroup text
/// @{

/// A run of rich text in one style. Each unset field takes the Label's style (Label::setRichText).
struct RichSpan {
    std::string text{};                 ///< the text (may hold line breaks)
    std::optional<Color> color{};       ///< the fill colour; the outline and shadow stay the style's
    std::optional<int> weight{};        ///< 100 to 900 (clamped): 400 regular, 700 bold
    std::optional<bool> italic{};       ///< italic
    std::optional<float> size{};        ///< the font size in layout units, clamped to [1, 512]
    std::optional<std::string> family{};  ///< the font family
    bool underline = false;             ///< underlined, in the span's colour
    /// Equal when every field is.
    friend bool operator==(const RichSpan&, const RichSpan&) = default;
};

/// An input prompt in the line: what a ButtonPrompt for the same button or key shows (the theme's
/// icon, the built-in glyph or a keycap), following the input family as ButtonPrompt does. A
/// gamepad button follows Context::inputFamily(): in KeyboardMouse it shows `key` when set (as
/// ButtonPrompt::setKey does), else nothing. A Shortcut as `input` always shows its key, as
/// ButtonPrompt(Shortcut) does, and `key` is not used.
struct InlinePrompt {
    std::variant<GamepadButton, Shortcut> input{};  ///< the button or key shown
    /// The key shown in KeyboardMouse in place of a gamepad button `input`.
    std::optional<Shortcut> key{};
    /// Equal when both fields are.
    friend bool operator==(const InlinePrompt&, const InlinePrompt&) = default;
};

/// An image in the line, sitting on the baseline. `texture` is a texture name, resolved through
/// Context::textureName and Context::lookupTexture (the host's texture resolver, as a skin's
/// named images are); while the name is unresolved nothing is drawn but the box keeps its size.
struct InlineImage {
    std::string texture{};  ///< the texture name
    Size size{};          ///< its box in layout units
    /// Equal when both fields are.
    friend bool operator==(const InlineImage&, const InlineImage&) = default;
};

/// Styled text with inline prompts and images, for Label::setRichText.
///
/// parse() reads a small BBCode markup:
/// - `[b]`, `[i]`, `[u]` (bold, italic, underline), `[color=#rgb]`, `[color=#rrggbb]`,
///   `[color=#rrggbbaa]`, `[size=N]` (layout units, clamped to [1, 512]) and `[font=family]` (a
///   name of at most 256 bytes),
///   each closed by its `[/tag]`. They nest; the innermost colour, size and font win.
/// - `[prompt=X]`, where X is any name parseGamepadButton accepts ("A", "dpad-up") or else a
///   Shortcut ("Ctrl+S"); `[prompt=A|E]`, a gamepad button then the Shortcut shown for it in
///   KeyboardMouse (InlinePrompt::key; both halves must be valid); and `[img=name w h]` (a texture
///   name and its size in layout units).
/// - `[[` is a literal `[`.
/// Anything else in brackets is shown as the text it is: an unknown tag, a bad value (a colour
/// that is not hex, a size that is not a number, an unknown prompt name), a close tag without
/// its open tag, or an open tag that is never closed (when tags overlap, as in `[b][i]x[/b][/i]`,
/// the inner open tag closed out of order is shown as text). parse never throws and never drops
/// a character of text, and its time is linear in the length of the markup, however hostile.
struct RichText {
    /// One piece of the document.
    using Item = std::variant<RichSpan, InlinePrompt, InlineImage>;
    std::vector<Item> items{};  ///< the pieces, in reading order

    /// The document `markup` describes (see the class doc).
    static RichText parse(std::string_view markup);
    /// What a screen reader reads (Label::text() while rich text is set): the spans' text, with
    /// each prompt read as its name in the generic gamepad family ("A", "LB", "D-pad Up"; a
    /// Shortcut as its display text off Apple, "Ctrl+S"). Images read as nothing. The names are
    /// English here; a Label and a tooltip read them from Context::strings.
    std::string plainText() const;
    /// Equal when the items are.
    friend bool operator==(const RichText&, const RichText&) = default;
};

/// @}

}  // namespace wb
