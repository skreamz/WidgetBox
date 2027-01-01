#pragma once
// The editing context menu of TextEdit and TextField (not installed): its lifetime in the window's
// overlay, and its items.
#include <cstdint>
#include <functional>

#include "widgetbox/signal.hpp"

namespace wb {
class Context;
class Menu;
class Widget;
class Window;
}  // namespace wb

namespace wb::detail {

enum class EditCommand : std::uint8_t { Undo, Redo, Cut, Copy, Paste, SelectAll };

// What the menu offers now. Not editable leaves out Undo, Redo, Cut and Paste.
struct EditMenuState {
    bool editable = true;
    bool undo = false, redo = false, cut = false, copy = false, paste = false, selectAll = false;
};

// Appends Undo, Redo, a separator, Cut, Copy, Paste, a separator and Select All, in the library's
// words, showing (not binding) their keys. `run` must stay callable as long as the items live.
void addEditItems(Menu& m, const EditMenuState& state, const std::function<void(EditCommand)>& run);

// Whether the clipboard has text, without reading it (iOS would ask the user).
bool clipboardHasText(const Context* c);

// A text widget's own Menu. It lives in the overlay of the widget's window, and goes with the widget.
class EditMenu {
public:
    EditMenu() = default;
    EditMenu(const EditMenu&) = delete;
    EditMenu& operator=(const EditMenu&) = delete;
    ~EditMenu() { remove(); }

    // Null until built, and again once the menu is destroyed.
    Menu* get() const { return menu_; }
    // Builds the menu in win's overlay. `fill` runs each time it is about to open, with its target.
    Menu& build(Window& win, std::function<void(Widget&)> fill);
    // The widget is in `win` now: the menu follows it there.
    void moveTo(Window* win);
    // Removes the menu. An open one is closed first with `close`, so the focus returns from it
    // (user code runs).
    void remove(bool close = false);

private:
    Menu* menu_ = nullptr;
    ScopedConnection gone_, fill_;
};

}  // namespace wb::detail
