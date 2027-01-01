#pragma once
// Focus that went from an editor into a popup anchored in it (not installed).

#include <functional>

#include "widgetbox/signal.hpp"

namespace wb {
class Popup;
class Widget;
}  // namespace wb

namespace wb::detail {

// The popup nearest `editor` on the way from its window's focused widget to `editor` through
// parents and popup anchors; null when the focus is not in a popup anchored at or in it. While
// there is one, the user is still at the editor: a commit its lost focus owes waits for the
// popup's `closed` (focus returning to the editor drops it).
Popup* popupHoldingFocus(const Widget& editor);

// Whether such a popup holds the focus: what the editor owes for losing it then waits, and `again`
// runs when the popup has closed or is destroyed. The caller keeps the connections.
bool waitsForPopup(const Widget& editor, ScopedConnection& closed, ScopedConnection& gone,
                   const std::function<void()>& again);

}  // namespace wb::detail
