#pragma once
// The names of keys and modifiers (shortcut.cpp), and what the Shortcut, InputBinding and input capture
// code share about them (internal, not installed).
#include <cmath>
#include <optional>
#include <string>
#include <string_view>

#include "widgetbox/event.hpp"
#include "widgetbox/input_capture.hpp"

namespace wb {
class Strings;
}

namespace wb::detail {

bool equalsNoCase(std::string_view a, std::string_view b);  // ASCII

// The key's canonical name ("PageUp", "KeypadAdd", ";"), which files hold (InputBinding::save); empty
// for a key without one.
std::string_view keyName(Key key);
// The key that `name`, canonical or not ("PgUp", "Keypad +"), names in any case.
std::optional<Key> keyFromName(std::string_view name);

// A key's name as it is shown.
void appendKeyText(std::string& out, Key key, const Strings& strings);
// The modifiers as they are shown before a key: "Ctrl+Alt+Shift+Super+", or Apple's symbols.
// Modifiers::primary is not looked at.
void appendModifierText(std::string& out, const Modifiers& m, bool apple, const Strings& strings);

// Sets or clears a modifier key's own flag in m; nothing for another key.
inline void setOwnFlag(Modifiers& m, Key k, bool on) {
    if (k == Key::LeftShift || k == Key::RightShift) m.shift = on;
    else if (k == Key::LeftCtrl || k == Key::RightCtrl) m.ctrl = on;
    else if (k == Key::LeftAlt || k == Key::RightAlt) m.alt = on;
    else if (k == Key::LeftSuper || k == Key::RightSuper) m.super = on;
}

// The way the wheel turns: by its larger axis, up or down when they are equal. nullopt for no turn.
inline std::optional<WheelDirection> wheelDirection(Vec2 delta) {
    if (!(delta.x != 0 || delta.y != 0)) return std::nullopt;
    if (std::fabs(delta.x) > std::fabs(delta.y)) return delta.x < 0 ? WheelDirection::Left : WheelDirection::Right;
    return delta.y < 0 ? WheelDirection::Down : WheelDirection::Up;
}

}  // namespace wb::detail
