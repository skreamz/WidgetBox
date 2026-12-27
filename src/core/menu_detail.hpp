#pragma once
// Internal helpers shared by Menu and MenuBar (not installed).
#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include "widgetbox/event.hpp"
#include "widgetbox/shortcut.hpp"
#include "widgetbox/strings.hpp"

namespace wb {
class Menu;
class MenuItem;
}  // namespace wb

namespace wb::detail {

// A label's markup ('&' marks the mnemonic, "&&" is a literal '&', a lone trailing '&' is
// dropped), as Command::plainLabel() reads it.
struct MenuMarkup {
    std::string plain;
    std::size_t mnemonicAt = std::string::npos;  // byte offset of the mnemonic in `plain`
    std::size_t mnemonicLen = 0;
    char32_t mnemonic = 0;                       // as written (0 for none)
};
MenuMarkup parseMenuMarkup(std::string_view markup);

// Menu items whose labels are the library's own.
struct OwnMenuItem {
    // Menu::addAction with a text of the library, whose markup gives the mnemonic. The item follows
    // Context::strings, also while its menu is open; in a menu filled before it is in a window, from
    // its opening on. An app cannot change an item's label, so this
    // one never holds the app's text.
    static MenuItem& add(Menu& menu, StringId text, std::function<void()> fn,
                         std::optional<Shortcut> shown = std::nullopt);
};

// ASCII lower case; other characters unchanged.
char32_t lowerAscii(char32_t c);
// The character a letter or digit key types (lower case), else 0.
char32_t keyChar(Key k);
// The letter or digit key typing c (either case), else Key::Unknown.
Key keyForChar(char32_t c);

// The key event Window::routeKeyboard is routing right now (innermost), else null. Raw binding
// handlers cannot see the event, so the MenuBar's F10 handler reads it here to skip repeats.
// Defined in focus.cpp.
const KeyEvent* routedKey();

}  // namespace wb::detail
