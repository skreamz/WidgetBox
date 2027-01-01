#include "widgetbox/shortcut.hpp"

#include <array>
#include <cstddef>

#include "key_names.hpp"
#include "own_text.hpp"
#include "widgetbox/strings.hpp"

namespace wb {
namespace {

// One row per key: the names parse accepts ('|' separated, ASCII, compared case-insensitively;
// the first is canonical, and in files that exist (InputBinding::save): it never changes) and the
// text to show, for a key whose name can be translated; the others show their canonical name. A
// keypad key's text has its symbol in place of {key}. parse must read every English text shown.
struct KeyRow {
    Key key;
    const char* names;
    StringId shown = StringId::Count;
    const char* symbol = nullptr;
};

constexpr KeyRow kKeys[] = {
    {Key::A, "A"}, {Key::B, "B"}, {Key::C, "C"}, {Key::D, "D"},
    {Key::E, "E"}, {Key::F, "F"}, {Key::G, "G"}, {Key::H, "H"},
    {Key::I, "I"}, {Key::J, "J"}, {Key::K, "K"}, {Key::L, "L"},
    {Key::M, "M"}, {Key::N, "N"}, {Key::O, "O"}, {Key::P, "P"},
    {Key::Q, "Q"}, {Key::R, "R"}, {Key::S, "S"}, {Key::T, "T"},
    {Key::U, "U"}, {Key::V, "V"}, {Key::W, "W"}, {Key::X, "X"},
    {Key::Y, "Y"}, {Key::Z, "Z"},
    {Key::Num0, "0"}, {Key::Num1, "1"}, {Key::Num2, "2"}, {Key::Num3, "3"},
    {Key::Num4, "4"}, {Key::Num5, "5"}, {Key::Num6, "6"}, {Key::Num7, "7"},
    {Key::Num8, "8"}, {Key::Num9, "9"},
    {Key::F1, "F1"}, {Key::F2, "F2"}, {Key::F3, "F3"}, {Key::F4, "F4"},
    {Key::F5, "F5"}, {Key::F6, "F6"}, {Key::F7, "F7"}, {Key::F8, "F8"},
    {Key::F9, "F9"}, {Key::F10, "F10"}, {Key::F11, "F11"},
    {Key::F12, "F12"},
    {Key::Enter, "Enter", StringId::KeyEnter}, {Key::Escape, "Escape|Esc", StringId::KeyEscape},
    {Key::Tab, "Tab", StringId::KeyTab}, {Key::Space, "Space", StringId::KeySpace},
    {Key::Backspace, "Backspace", StringId::KeyBackspace}, {Key::Delete, "Delete|Del", StringId::KeyDelete},
    {Key::Insert, "Insert|Ins", StringId::KeyInsert}, {Key::Home, "Home", StringId::KeyHome},
    {Key::End, "End", StringId::KeyEnd}, {Key::PageUp, "PageUp|PgUp", StringId::KeyPageUp},
    {Key::PageDown, "PageDown|PgDn", StringId::KeyPageDown}, {Key::Left, "Left", StringId::KeyLeft},
    {Key::Right, "Right", StringId::KeyRight}, {Key::Up, "Up", StringId::KeyUp},
    {Key::Down, "Down", StringId::KeyDown}, {Key::Menu, "Menu", StringId::KeyMenu},
    {Key::Back, "Back", StringId::KeyBack},
    {Key::Minus, "-"}, {Key::Equals, "="}, {Key::LeftBracket, "["},
    {Key::RightBracket, "]"}, {Key::Backslash, "\\"}, {Key::Semicolon, ";"},
    {Key::Apostrophe, "'"}, {Key::Comma, ","}, {Key::Period, "."},
    {Key::Slash, "/"}, {Key::Grave, "`"},
    {Key::LeftShift, "LeftShift|Left Shift", StringId::KeyLeftShift},
    {Key::RightShift, "RightShift|Right Shift", StringId::KeyRightShift},
    {Key::LeftCtrl, "LeftCtrl|Left Ctrl", StringId::KeyLeftCtrl},
    {Key::RightCtrl, "RightCtrl|Right Ctrl", StringId::KeyRightCtrl},
    {Key::LeftAlt, "LeftAlt|Left Alt", StringId::KeyLeftAlt},
    {Key::RightAlt, "RightAlt|Right Alt", StringId::KeyRightAlt},
    {Key::LeftSuper, "LeftSuper|Left Super", StringId::KeyLeftSuper},
    {Key::RightSuper, "RightSuper|Right Super", StringId::KeyRightSuper},
    {Key::CapsLock, "CapsLock|Caps Lock", StringId::KeyCapsLock},
    {Key::NumLock, "NumLock|Num Lock", StringId::KeyNumLock},
    {Key::NonUsBackslash, "NonUsBackslash|Key Beside Left Shift", StringId::KeyNonUsBackslash},
    {Key::PrintScreen, "PrintScreen|Print Screen", StringId::KeyPrintScreen},
    {Key::ScrollLock, "ScrollLock|Scroll Lock", StringId::KeyScrollLock},
    {Key::Pause, "Pause", StringId::KeyPause},
    {Key::Keypad0, "Keypad0|Keypad 0", StringId::KeyKeypad, "0"},
    {Key::Keypad1, "Keypad1|Keypad 1", StringId::KeyKeypad, "1"},
    {Key::Keypad2, "Keypad2|Keypad 2", StringId::KeyKeypad, "2"},
    {Key::Keypad3, "Keypad3|Keypad 3", StringId::KeyKeypad, "3"},
    {Key::Keypad4, "Keypad4|Keypad 4", StringId::KeyKeypad, "4"},
    {Key::Keypad5, "Keypad5|Keypad 5", StringId::KeyKeypad, "5"},
    {Key::Keypad6, "Keypad6|Keypad 6", StringId::KeyKeypad, "6"},
    {Key::Keypad7, "Keypad7|Keypad 7", StringId::KeyKeypad, "7"},
    {Key::Keypad8, "Keypad8|Keypad 8", StringId::KeyKeypad, "8"},
    {Key::Keypad9, "Keypad9|Keypad 9", StringId::KeyKeypad, "9"},
    {Key::KeypadDecimal, "KeypadDecimal|Keypad Decimal|Keypad .", StringId::KeyKeypad, "."},
    {Key::KeypadDivide, "KeypadDivide|Keypad Divide|Keypad /", StringId::KeyKeypad, "/"},
    {Key::KeypadMultiply, "KeypadMultiply|Keypad Multiply|Keypad *", StringId::KeyKeypad, "*"},
    {Key::KeypadSubtract, "KeypadSubtract|Keypad Subtract|Keypad -", StringId::KeyKeypad, "-"},
    {Key::KeypadAdd, "KeypadAdd|Keypad Add|Keypad +", StringId::KeyKeypad, "+"},
    {Key::F13, "F13"}, {Key::F14, "F14"}, {Key::F15, "F15"}, {Key::F16, "F16"},
    {Key::F17, "F17"}, {Key::F18, "F18"}, {Key::F19, "F19"}, {Key::F20, "F20"},
    {Key::F21, "F21"}, {Key::F22, "F22"}, {Key::F23, "F23"}, {Key::F24, "F24"},
};

char lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

bool rowHasName(const KeyRow& row, std::string_view name) {
    std::string_view names = row.names;
    while (!names.empty()) {
        const auto sp = names.find('|');
        if (detail::equalsNoCase(names.substr(0, sp), name)) return true;
        if (sp == std::string_view::npos) break;
        names.remove_prefix(sp + 1);
    }
    return false;
}

struct Resolved { bool ctrl, alt, shift, super; };

Resolved resolve(const Shortcut& s, bool apple) {
    const bool cmd = primaryIsCmd(apple);
    return {s.ctrl || (s.primary && !cmd), s.alt, s.shift, s.super || (s.primary && cmd)};
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    return s;
}

// The Shortcut flag a modifier name sets, or nullptr for a name that is not a modifier.
bool* modifierFor(Shortcut& out, std::string_view tok) {
    const auto is = [&](std::string_view n) { return detail::equalsNoCase(tok, n); };
    if (is("primary")) return &out.primary;
    if (is("ctrl") || is("control")) return &out.ctrl;
    if (is("alt") || is("option")) return &out.alt;
    if (is("shift")) return &out.shift;
    if (is("super") || is("cmd") || is("meta") || is("win")) return &out.super;
    return nullptr;
}

}  // namespace

bool detail::equalsNoCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (lower(a[i]) != lower(b[i])) return false;
    return true;
}

std::string_view detail::keyName(Key key) {
    for (const KeyRow& row : kKeys)
        if (row.key == key) return std::string_view(row.names).substr(0, std::string_view(row.names).find('|'));
    return {};
}

std::optional<Key> detail::keyFromName(std::string_view name) {
    if (name.empty()) return std::nullopt;
    for (const KeyRow& row : kKeys)
        if (rowHasName(row, name)) return row.key;
    return std::nullopt;
}

void detail::appendKeyText(std::string& out, Key key, const Strings& strings) {
    for (const KeyRow& row : kKeys) {
        if (row.key != key) continue;
        if (row.symbol) out += strings.format(row.shown, {{"key", row.symbol}});
        else out += row.shown == StringId::Count ? std::string_view(row.names) : strings.get(row.shown);
        return;
    }
    out += strings.get(StringId::KeyUnknown);
}

void detail::appendModifierText(std::string& out, const Modifiers& m, bool apple, const Strings& strings) {
    if (apple) {
        if (m.ctrl) out += "\u2303";
        if (m.alt) out += "\u2325";
        if (m.shift) out += "\u21E7";
        if (m.super) out += "\u2318";
        return;
    }
    const auto add = [&](bool on, StringId id) {
        if (on) out.append(strings.get(id)) += '+';
    };
    add(m.ctrl, StringId::KeyCtrl);
    add(m.alt, StringId::KeyAlt);
    add(m.shift, StringId::KeyShift);
    add(m.super, StringId::KeySuper);
}

std::optional<Shortcut> Shortcut::parse(std::string_view text) {
    Shortcut out;
    // A key's own name may hold a '+' ("Keypad +"): what is left is looked up before it is split.
    while (!detail::keyFromName(trim(text))) {
        const auto plus = text.find('+');
        if (plus == std::string_view::npos) break;
        const std::string_view tok = trim(text.substr(0, plus));
        text.remove_prefix(plus + 1);
        bool* flag = modifierFor(out, tok);
        if (!flag || *flag) return std::nullopt;  // unknown or repeated modifier
        *flag = true;
    }
    // Primary already means Ctrl or Cmd, so combining it with either is ambiguous.
    if (out.primary && (out.ctrl || out.super)) return std::nullopt;
    const auto key = detail::keyFromName(trim(text));
    if (!key) return std::nullopt;
    out.key = *key;
    return out;
}

std::string Shortcut::text(bool apple) const { return text(apple, detail::englishStrings()); }

std::string Shortcut::text(bool apple, const Strings& strings) const {
    const Resolved r = resolve(*this, apple);
    std::string s;
    detail::appendModifierText(s, {.shift = r.shift, .ctrl = r.ctrl, .alt = r.alt, .super = r.super}, apple, strings);
    detail::appendKeyText(s, key, strings);
    return s;
}

bool Shortcut::matches(const KeyEvent& e, bool apple) const {
    if (key == Key::Unknown || e.key != key) return false;
    const Resolved r = resolve(*this, apple);
    // A modifier key's own flag says nothing: it is down because the key is.
    const auto same = [this](bool held, bool want, Key left, Key right) {
        return held == want || key == left || key == right;
    };
    return same(e.mods.ctrl, r.ctrl, Key::LeftCtrl, Key::RightCtrl) &&
           same(e.mods.alt, r.alt, Key::LeftAlt, Key::RightAlt) &&
           same(e.mods.shift, r.shift, Key::LeftShift, Key::RightShift) &&
           same(e.mods.super, r.super, Key::LeftSuper, Key::RightSuper);
}

bool Shortcut::hasCommandModifier(bool apple) const {
    const Resolved r = resolve(*this, apple);
    return r.ctrl || r.alt || r.super;
}

}  // namespace wb
