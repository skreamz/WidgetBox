#pragma once
// Type-ahead: letters and digits typed on a list go to the entry that starts with them (ItemView,
// Dropdown). Not installed.

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>

#include "widgetbox/event.hpp"

namespace wb::detail {

// The lowercase ASCII character a letter or digit key types (0 for other keys).
constexpr char typeAheadChar(Key k) {
    switch (k) {
    case Key::A: return 'a'; case Key::B: return 'b'; case Key::C: return 'c'; case Key::D: return 'd';
    case Key::E: return 'e'; case Key::F: return 'f'; case Key::G: return 'g'; case Key::H: return 'h';
    case Key::I: return 'i'; case Key::J: return 'j'; case Key::K: return 'k'; case Key::L: return 'l';
    case Key::M: return 'm'; case Key::N: return 'n'; case Key::O: return 'o'; case Key::P: return 'p';
    case Key::Q: return 'q'; case Key::R: return 'r'; case Key::S: return 's'; case Key::T: return 't';
    case Key::U: return 'u'; case Key::V: return 'v'; case Key::W: return 'w'; case Key::X: return 'x';
    case Key::Y: return 'y'; case Key::Z: return 'z';
    case Key::Num0: return '0'; case Key::Num1: return '1'; case Key::Num2: return '2'; case Key::Num3: return '3';
    case Key::Num4: return '4'; case Key::Num5: return '5'; case Key::Num6: return '6'; case Key::Num7: return '7';
    case Key::Num8: return '8'; case Key::Num9: return '9';
    default: return 0;
    }
}

// What a key event adds to the prefix: 0 for a release, another key, or with Ctrl, Alt or Super (a
// shortcut's or a mnemonic's).
constexpr char typeAheadChar(const KeyEvent& k) {
    return !k.down || k.mods.ctrl || k.mods.alt || k.mods.super ? char{0} : typeAheadChar(k.key);
}

// Whether text starts with prefix (lowercase ASCII), ASCII case-insensitively.
constexpr bool typeAheadMatches(std::string_view text, std::string_view prefix) {
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
    if (text.size() < prefix.size()) return false;
    for (std::size_t i = 0; i < prefix.size(); ++i)
        if (lower(text[i]) != prefix[i]) return false;
    return true;
}

// Where to look for what: the entries from `start` on, wrapping once round.
struct TypeAheadSearch {
    std::string prefix;
    std::size_t start = 0;
};

// Adds c, typed at `now`, to what was typed (`typed`, last at `typedAt`), which is forgotten after
// `seconds`. One letter repeated cycles through its matches, from the entry after the current one; a
// longer prefix may match the current one itself. `current` at or past `count`: none, from the first.
inline TypeAheadSearch typeAhead(std::string& typed, double& typedAt, char c, double now, double seconds,
                                 std::size_t current, std::size_t count) {
    constexpr std::size_t kMaxTyped = 64;  // the prefix stops growing here
    if (now - typedAt > seconds) typed.clear();
    typedAt = now;
    if (typed.size() < kMaxTyped) typed += c;
    const bool cycle = std::all_of(typed.begin(), typed.end(), [&](char x) { return x == typed[0]; });
    return {cycle ? typed.substr(0, 1) : typed, current < count ? (cycle ? current + 1 : current) : 0};
}

}  // namespace wb::detail
