#pragma once
// Internal: menu items whose labels are the library's own. Used by core and by widgetbox::code, whose
// sources include only what is installed.
#include <functional>
#include <optional>

#include "widgetbox/shortcut.hpp"
#include "widgetbox/strings.hpp"

namespace wb {
class Menu;
class MenuItem;
}  // namespace wb

namespace wb::detail {

/// @cond WB_INTERNAL
struct OwnMenuItem {
    // Menu::addAction with a text of the library, whose markup gives the mnemonic. The item follows
    // Context::strings, also while its menu is open; in a menu filled before it is in a window, from
    // its opening on. An app cannot change an item's label, so this one never holds the app's text.
    static MenuItem& add(Menu& menu, StringId text, std::function<void()> fn,
                         std::optional<Shortcut> shown = std::nullopt);
};
/// @endcond

}  // namespace wb::detail
