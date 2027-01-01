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
// there is one, the user is still at the editor: a commit its lost focus owes waits (PopupWait;
// focus returning to the editor drops it).
Popup* popupHoldingFocus(const Widget& editor);

// What an editor owes for losing the focus waits while such a popup has it. The editor owns this, and
// asks from its afterLayout().
class PopupWait {
public:
    PopupWait() = default;
    PopupWait(const PopupWait&) = delete;
    PopupWait& operator=(const PopupWait&) = delete;

    // Whether such a popup holds the focus. Then `again` runs once, at the next change that may end
    // that: the window's focus moves, an open popup of it is opened at another widget, or the popup
    // closes or is destroyed. The editor asks again there (the focus may have gone to another popup of
    // its own). Asking twice connects nothing new.
    bool waits(const Widget& editor, const std::function<void()>& again);
    void stop();
    bool waiting() const { return popup_ != nullptr; }

private:
    const Popup* popup_ = nullptr;  // while connected
    ScopedConnection moved_, closed_, gone_, anchored_;
};

}  // namespace wb::detail
