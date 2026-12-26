#pragma once
// Focus that went from an editor into a popup anchored in it (not installed).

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

}  // namespace wb::detail
