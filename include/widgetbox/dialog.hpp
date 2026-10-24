#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "widgetbox/signal.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"

namespace wb {

class Window;

// A modal dialog: an overlay child that fills its window (layout anchors 0 to 1) with a scrim
// (its own background) and draws a centred card (part "card") with a title (part "title") at
// its top. Create it in the overlay: `win.overlay().add<Dialog>("Title")`. typeName "Dialog",
// Role::Dialog, focusable (the dialog itself skips Tab), styleParts {"card", "title"}; its
// inkBounds() are its bounds.
//
// Layout: the user's children are laid out as a Column (spacing 8, through measureCached and
// arrangeCached) inside the card's padding, below the title. addButton() adds to a trailing Row
// tagged "dialog-buttons" (right-aligned, spacing 8), creating it when the last child is not
// one; no pointer to it is kept. The card is as wide as its content, at least 320 when that
// fits and at most 90 % of the dialog's bounds on each axis (the cap wins: below about 356 wide
// the card is 90 % of the window); it is as tall as its content up to that cap, and centred.
// Children are clipped to the card.
//
// Modality: a new Dialog is hidden (as a Popup is), so it neither covers the window nor takes
// input. open() makes the window modal on it (Window::pushModal): pointer input outside the
// dialog and the overlay children above it reaches nothing, focus and Tab stay inside, and
// window and application key bindings (with them a MenuBar's F10 and Alt mnemonics) do not
// fire; widget-scoped bindings fire for scopes inside the dialog (from the dialog outward when
// nothing is focused). Popups anchored inside the dialog (a Dropdown's list) open above it and
// work; a popup opened from code next to a widget outside it is blocked like the rest. A click on
// the scrim or the card's background focuses the dialog itself, unless focus is already inside
// it (then it stays). The dialog draws no focus ring of its own, and is never a Tab or arrow-key
// target: it takes focus only as open()'s fallback or from such a click.
//
// There is no blocking exec(): the result arrives through `finished`.
//
// Keys (bubbling from the focused widget, or sent to the dialog while nothing is focused):
// - Escape or Back (a key-down, not a repeat), and gamepad B, reject, unless
//   setEscapeRejects(false). A popup open above the dialog takes them first (it closes).
// - Enter clicks the first enabled, visible Button tagged "primary" (the default button) only
//   when focus is the dialog itself or a descendant whose role is not Button, Checkbox, Radio,
//   Dropdown or ToolButton; otherwise the focused control activates as usual. A TextField
//   consumes Enter (it emits its own `submitted`), so Enter there submits the field only.
//
// Focus on close: when focus was inside the dialog (or nowhere), it goes to the widget focused
// before open() if that is still inside the next modal down (or there is no modal left) and can
// take focus. Otherwise, with a modal left, focus goes to that modal's first Tab stop (else the
// modal itself). When dialogs close out of order, a dialog above inherits the closing one's
// saved target in place of a target inside it, so the outermost dialog's target is used last.
//
// Lifetime: hiding an open dialog (setVisible(false), or hiding an ancestor), removing it, or
// moving it to another window (it arrives hidden) takes it off the modal stack, returns focus as
// close() does and emits `finished(Rejected)` once; on removal that runs inside the teardown, so
// handlers must not throw. On a move to another window this all happens in the old window,
// before the move: a `finished` handler may re-open the dialog (it stays open in the old window)
// or move it itself, and the outer moveTo then returns false. A focus handler that re-opens it
// while focus returns cancels the rejection (no `finished` for that round). Destroying its
// window, or the Context, emits nothing. Show a dialog with open() only: setVisible(true) shows
// it without making it modal.
class Dialog : public Widget {
public:
    static constexpr int Rejected = 0, Accepted = 1;

    explicit Dialog(std::string title = {});
    ~Dialog() override;

    // Shows the dialog, raises it above the other overlay children, closes every open popup not
    // anchored inside it (their `closed` handlers run, and focus returns from them), records the
    // focused widget, pushes it on the window's modal stack, then focuses the default (primary)
    // button, else the first focusable descendant, else the dialog itself. A no-op while open,
    // and while the dialog is being removed or its window torn down. Throws std::logic_error
    // unless the dialog is a direct child of its window's overlay()
    // ("wb::Dialog: the dialog must be a child of its window's overlay").
    Dialog& open();
    // A no-op unless open. Closes the popups anchored inside the dialog, pops it from the modal
    // stack, hides it, returns focus (when focus was inside the dialog or nowhere) to the widget
    // focused before open() if it can still take it (else focus goes nowhere), then emits
    // `finished(result)`. Runs in a dispatch scope, so a handler may remove the dialog or open
    // it (or another) again.
    void close(int result);
    void accept() { close(Accepted); }
    void reject() { close(Rejected); }
    // Whether the dialog is on its window's modal stack.
    bool isOpen() const;

    Dialog& setTitle(std::string t);
    const std::string& title() const { return title_; }
    // Adds a Button to the trailing "dialog-buttons" row; clicking it closes the dialog with
    // `result` (a no-op once the dialog is destroyed, should the button outlive it). A default button is tagged "primary" (open() focuses it, Enter clicks it).
    Button& addButton(std::string text, int result, bool isDefault = false);
    Dialog& setEscapeRejects(bool on) { escapeRejects_ = on; return *this; }
    bool escapeRejects() const { return escapeRejects_; }
    // The card's rect (window layout units), as last arranged.
    Rect cardRect() const;

    // Connects fn to finished.
    Dialog& onFinished(std::function<void(int)> fn) {
        finished.connect(std::move(fn));
        return *this;
    }

    Size measure(Size available) override;
    void arrange(Rect r) override;
    void paint(Painter& p) override;
    bool handleEvent(const Event& e) override;
    bool focusable() const override { return true; }
    Rect inkBounds() const override { return bounds(); }
    std::string_view typeName() const override { return "Dialog"; }
    Role role() const override { return Role::Dialog; }

    // Emitted by close() with its result, after the dialog is hidden and focus has returned, and
    // with Rejected when an open dialog is hidden, removed or moved away (see Lifetime).
    Signal<int> finished;

protected:
    std::span<const std::string_view> styleParts() const override;
    bool clipsChildren() const override { return true; }
    Rect childClipRect() const override { return cardRect(); }
    bool skipsTab() const override { return true; }
    void windowChanged(Window* old) override;

private:
    friend class Window;  // modalLost
    friend class Widget;  // modalLost (a cross-window moveTo)
    friend Dialog& showMessage(Window&, std::string, std::string, std::vector<std::pair<std::string, int>>,
                               std::function<void(int)>);
    // The title's size (its part padding included), or {0, 0} without a title.
    Size titleSize() const;
    void setReturnFocus(Widget* w);
    // After leaving win's modal stack: hands the saved target to dialogs above whose target was
    // inside this one, then (when focusInside) returns focus as close() documents.
    void returnFocus(Window& win, bool focusInside);
    // The window purged this open dialog from its modal stack (hidden or being removed).
    void modalLost();

    std::string title_;
    bool escapeRejects_ = true;
    Rect card_{};   // relative to bounds()' origin
    float titleH_ = 0;
    Widget* returnFocus_ = nullptr;
    ScopedConnection returnGone_;
    std::uint64_t generation_ = 0;  // counts open() calls (close() detects a nested re-open)
    bool open_ = false;  // opened and not yet closed or lost (finished is owed)
    // Expires with the dialog: the buttons' click handlers hold it weakly.
    std::shared_ptr<Dialog*> alive_ = std::make_shared<Dialog*>(this);
};

// Builds a dialog in w's overlay with `title`, a wrapping Label holding `text` and one button
// per entry of `buttons` (text, result; the last is the default), opens it, and returns it.
// `done`, when set, gets the result; the dialog then removes itself (deferred). When open() is a
// no-op (a hidden overlay, a window being torn down), the dialog is removed on the next update()
// instead: the returned reference stays valid until then.
Dialog& showMessage(Window& w, std::string title, std::string text,
                    std::vector<std::pair<std::string, int>> buttons = {{"OK", Dialog::Accepted}},
                    std::function<void(int)> done = {});

}  // namespace wb
