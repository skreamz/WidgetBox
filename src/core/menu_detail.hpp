#pragma once
// Internal helpers shared by Menu and MenuBar (not installed).
#include <cstddef>
#include <string>
#include <string_view>

#include "widgetbox/detail/own_menu_item.hpp"
#include "widgetbox/event.hpp"

namespace wb::detail {

// A label's markup ('&' marks the mnemonic, "&&" is a literal '&', a lone trailing '&' is
// dropped), as Command::plainLabel() reads it.
struct MenuMarkup {
    std::string plain;
    std::size_t mnemonicAt = std::string::npos;  // byte offset of the mnemonic in `plain`
    char32_t mnemonic = 0;                       // as written (0 for none)
};
MenuMarkup parseMenuMarkup(std::string_view markup);

// ASCII lower case; other characters unchanged.
char32_t lowerAscii(char32_t c);
// The character a letter or digit key types (lower case), else 0.
char32_t keyChar(Key k);
// The letter or digit key typing c (either case), else Key::Unknown.
Key keyForChar(char32_t c);

// The Menu key (with no Ctrl, Alt or Super) or Shift+F10.
inline bool isContextMenuKey(const KeyEvent& k) {
    const Modifiers& m = k.mods;
    return !m.ctrl && !m.alt && !m.super && (k.key == Key::Menu || (k.key == Key::F10 && m.shift));
}

// The key event Window::routeKeyboard is routing right now (innermost), else null. Raw binding
// handlers cannot see the event, so the MenuBar's F10 handler reads it here to skip repeats.
// Defined in focus.cpp.
const KeyEvent* routedKey();

}  // namespace wb::detail
