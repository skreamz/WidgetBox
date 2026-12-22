#include "widgetbox/shortcut.hpp"

#include <array>
#include <cstddef>

namespace wb {
namespace {

// One row per key: the names parse accepts (space separated, ASCII, compared case-insensitively;
// the first is canonical) and the display name.
struct KeyRow {
    Key key;
    const char* names;
    const char* display;
};

constexpr KeyRow kKeys[] = {
    {Key::A, "A", "A"}, {Key::B, "B", "B"}, {Key::C, "C", "C"}, {Key::D, "D", "D"},
    {Key::E, "E", "E"}, {Key::F, "F", "F"}, {Key::G, "G", "G"}, {Key::H, "H", "H"},
    {Key::I, "I", "I"}, {Key::J, "J", "J"}, {Key::K, "K", "K"}, {Key::L, "L", "L"},
    {Key::M, "M", "M"}, {Key::N, "N", "N"}, {Key::O, "O", "O"}, {Key::P, "P", "P"},
    {Key::Q, "Q", "Q"}, {Key::R, "R", "R"}, {Key::S, "S", "S"}, {Key::T, "T", "T"},
    {Key::U, "U", "U"}, {Key::V, "V", "V"}, {Key::W, "W", "W"}, {Key::X, "X", "X"},
    {Key::Y, "Y", "Y"}, {Key::Z, "Z", "Z"},
    {Key::Num0, "0", "0"}, {Key::Num1, "1", "1"}, {Key::Num2, "2", "2"}, {Key::Num3, "3", "3"},
    {Key::Num4, "4", "4"}, {Key::Num5, "5", "5"}, {Key::Num6, "6", "6"}, {Key::Num7, "7", "7"},
    {Key::Num8, "8", "8"}, {Key::Num9, "9", "9"},
    {Key::F1, "F1", "F1"}, {Key::F2, "F2", "F2"}, {Key::F3, "F3", "F3"}, {Key::F4, "F4", "F4"},
    {Key::F5, "F5", "F5"}, {Key::F6, "F6", "F6"}, {Key::F7, "F7", "F7"}, {Key::F8, "F8", "F8"},
    {Key::F9, "F9", "F9"}, {Key::F10, "F10", "F10"}, {Key::F11, "F11", "F11"},
    {Key::F12, "F12", "F12"},
    {Key::Enter, "Enter", "Enter"}, {Key::Escape, "Escape Esc", "Esc"}, {Key::Tab, "Tab", "Tab"},
    {Key::Space, "Space", "Space"}, {Key::Backspace, "Backspace", "Backspace"},
    {Key::Delete, "Delete Del", "Del"}, {Key::Insert, "Insert Ins", "Ins"},
    {Key::Home, "Home", "Home"}, {Key::End, "End", "End"},
    {Key::PageUp, "PageUp PgUp", "PgUp"}, {Key::PageDown, "PageDown PgDn", "PgDn"},
    {Key::Left, "Left", "Left"}, {Key::Right, "Right", "Right"}, {Key::Up, "Up", "Up"},
    {Key::Down, "Down", "Down"}, {Key::Menu, "Menu", "Menu"}, {Key::Back, "Back", "Back"},
    {Key::Minus, "-", "-"}, {Key::Equals, "=", "="}, {Key::LeftBracket, "[", "["},
    {Key::RightBracket, "]", "]"}, {Key::Backslash, "\\", "\\"}, {Key::Semicolon, ";", ";"},
    {Key::Apostrophe, "'", "'"}, {Key::Comma, ",", ","}, {Key::Period, ".", "."},
    {Key::Slash, "/", "/"}, {Key::Grave, "`", "`"},
};

char lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

bool equalsNoCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (lower(a[i]) != lower(b[i])) return false;
    return true;
}

bool rowHasName(const KeyRow& row, std::string_view name) {
    std::string_view names = row.names;
    while (!names.empty()) {
        const auto sp = names.find(' ');
        if (equalsNoCase(names.substr(0, sp), name)) return true;
        if (sp == std::string_view::npos) break;
        names.remove_prefix(sp + 1);
    }
    return false;
}

std::optional<Key> keyFromName(std::string_view name) {
    if (name.empty()) return std::nullopt;
    for (const KeyRow& row : kKeys)
        if (rowHasName(row, name)) return row.key;
    return std::nullopt;
}

const char* displayName(Key key) {
    for (const KeyRow& row : kKeys)
        if (row.key == key) return row.display;
    return "Unknown";
}

struct Resolved { bool ctrl, alt, shift, super; };

Resolved resolve(const Shortcut& s, bool apple) {
    // Primary is whichever of Ctrl and Cmd primaryModifier picks.
    const bool cmd = primaryModifier(Modifiers{.super = true}, apple);
    return {s.ctrl || (s.primary && !cmd), s.alt, s.shift, s.super || (s.primary && cmd)};
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    return s;
}

// The Shortcut flag a modifier name sets, or nullptr for a name that is not a modifier.
bool* modifierFor(Shortcut& out, std::string_view tok) {
    const auto is = [&](std::string_view n) { return equalsNoCase(tok, n); };
    if (is("primary")) return &out.primary;
    if (is("ctrl") || is("control")) return &out.ctrl;
    if (is("alt") || is("option")) return &out.alt;
    if (is("shift")) return &out.shift;
    if (is("super") || is("cmd") || is("meta") || is("win")) return &out.super;
    return nullptr;
}

}  // namespace

std::optional<Shortcut> Shortcut::parse(std::string_view text) {
    Shortcut out;
    while (true) {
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
    const auto key = keyFromName(trim(text));
    if (!key) return std::nullopt;
    out.key = *key;
    return out;
}

std::string Shortcut::text(bool apple) const {
    const Resolved r = resolve(*this, apple);
    std::string s;
    if (apple) {
        if (r.ctrl) s += "\u2303";
        if (r.alt) s += "\u2325";
        if (r.shift) s += "\u21E7";
        if (r.super) s += "\u2318";
    } else {
        if (r.ctrl) s += "Ctrl+";
        if (r.alt) s += "Alt+";
        if (r.shift) s += "Shift+";
        if (r.super) s += "Super+";
    }
    s += displayName(key);
    return s;
}

bool Shortcut::matches(const KeyEvent& e, bool apple) const {
    if (key == Key::Unknown || e.key != key) return false;
    const Resolved r = resolve(*this, apple);
    return e.mods.ctrl == r.ctrl && e.mods.alt == r.alt && e.mods.shift == r.shift &&
           e.mods.super == r.super;
}

bool Shortcut::hasCommandModifier(bool apple) const {
    const Resolved r = resolve(*this, apple);
    return r.ctrl || r.alt || r.super;
}

}  // namespace wb
