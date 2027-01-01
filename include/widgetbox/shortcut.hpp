#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "widgetbox/event.hpp"

namespace wb {

class Strings;

/// @addtogroup input
/// @{

/// A key plus modifiers, as written in menus and key bindings.
///
/// Text grammar: "Mod+Mod+Key", case-insensitive. Modifiers: Primary, Ctrl (Control), Alt
/// (Option), Shift, Super (Cmd, Meta, Win). Keys: A-Z, 0-9, F1-F24, Enter, Escape (Esc), Tab,
/// Space, Backspace, Delete (Del), Insert (Ins), Home, End, PageUp (PgUp), PageDown (PgDn), Left,
/// Right, Up, Down, Menu, - = [ ] \ ; ' , . / \`, the modifier keys themselves (LeftShift,
/// RightShift, LeftCtrl, RightCtrl, LeftAlt, RightAlt, LeftSuper, RightSuper), CapsLock, NumLock,
/// NonUsBackslash, PrintScreen, ScrollLock, Pause (each also as text() shows it: "Left Shift",
/// "Caps Lock", "Print Screen", and "Key Beside Left Shift" for NonUsBackslash), and the keypad's
/// Keypad0 to Keypad9 (also "Keypad 5"), KeypadDecimal, KeypadDivide, KeypadMultiply, KeypadSubtract
/// and KeypadAdd (also "Keypad ." and so on, "Keypad +"). A repeated modifier, an unknown name or a
/// missing key is invalid, as is Primary combined with Ctrl or Super (ambiguous across platforms).
/// Whitespace around each token is ignored (" Ctrl + S" is Ctrl+S). Key::Unknown never parses;
/// Key::Back parses and displays as "Back".
///
/// Primary is Ctrl, or Cmd (the super modifier) when apple is true (Context::appleModifiers()).
/// Matching is exact on all four modifiers after resolving Primary.
struct Shortcut {
    Key key = Key::Unknown;
    bool primary = false, ctrl = false, alt = false, shift = false, super = false;

    friend bool operator==(const Shortcut&, const Shortcut&) = default;

    static std::optional<Shortcut> parse(std::string_view text);

    /// Display text. Off Apple: "Ctrl+Alt+Shift+Super+Key". On Apple: the symbols for Ctrl,
    /// Option, Shift and Cmd in that order, then the key, with no separators. Always English, and
    /// off Apple parse() reads it back.
    std::string text(bool apple) const;
    /// The same with the names of the modifiers and keys from strings (such as "Strg+S"), as menus,
    /// tooltips and prompts show it. Letters, digits, F1 to F24, punctuation and Apple's symbols stay
    /// as they are. To be shown only: parse() does not read it.
    std::string text(bool apple, const Strings& strings) const;

    /// True when the event's key and modifiers match exactly. For a modifier key, that key's own
    /// modifier flag is ignored, so Shortcut{Key::LeftShift} matches a press of it. The caller
    /// checks e.down.
    bool matches(const KeyEvent& e, bool apple) const;

    /// True when Ctrl, Alt or Super is set after resolving Primary.
    bool hasCommandModifier(bool apple) const;
};

/// @}

}  // namespace wb
