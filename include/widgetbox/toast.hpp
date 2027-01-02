#pragma once

#include <functional>
#include <span>
#include <string>
#include <string_view>

#include "widgetbox/context.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

/// @addtogroup editor
/// @{

class Window;

/// The kind of a toast: its tag ("info", "success", "warning", "error"), which colours the accent
/// bar (Toast::accent, Toast.success::accent, ...).
enum class ToastKind { Info, Success, Warning, Error };

/// How notify() shows a toast: its kind, how long it stays, an optional action and the close x.
struct ToastOptions {
    ToastKind kind = ToastKind::Info;
    /// How long the toast shows before it closes by itself. A value that is not positive and
    /// finite (0, negative, NaN, infinity) keeps it until it is closed.
    double seconds = 4;
    /// With both set, an action button (tagged "toast-action") shows this text and runs `action`,
    /// then closes the toast.
    std::string actionText{};
    std::function<void()> action{};
    /// Whether the close part (an x, at the top of the end side) shows and closes the toast.
    bool closable = true;
};

/// A notification posted by notify(). Toasts live in their window's toast stack: an internal
/// overlay child (typeName "ToastStack") that fills the overlay inset by the window's
/// ToastPlacement::inset (16 by default), is not hit-test visible (input passes through it,
/// except over a toast) and is raised above the other overlay children on every notify, and again
/// by Dialog::open, so toasts show above an open dialog and stay clickable (a modal leaves the
/// toast stack in its region for pointer input only: nothing in it can take focus, be a Tab stop
/// or a key-binding scope while the modal is up).
///
/// Layout: the window's ToastPlacement (setToastPlacement) anchors the stack; by default it is
/// the bottom corner at the end side (the right one, and the left one right to left:
/// Widget::layoutDirection) with an inset of 16. Toasts are 360 wide (the inset area's width, by
/// default the window's width minus 32, when narrower), 8 apart, at the start, centre or end of
/// the inset area. Anchored at the bottom they stack upward, newest at the bottom; at the top they
/// stack downward, newest at the top; centred vertically they form one centred block, newest at
/// its bottom. At most 4 show; the others wait, hidden, in order, and show as shown ones close or
/// are removed (a toast the application hides keeps its place).
///
/// Look: typeName "Toast", Role::Toast, tags "info" (the default), "success", "warning" and
/// "error". The part "accent" is a 3-unit bar inside the starting side's padding, full content
/// height; the part "close" is an x, 16 square, at the top of the end side inside the padding (drawn
/// in its foreground), when closable. The text wraps between them, before the action button. Right
/// to left all of it is reflected in the toast, its padding too. The parts are resolved with the
/// toast's own state, so `Toast::close:hover` applies while the toast itself is the hovered
/// widget: over the x, and also over its text, accent and padding (not only over the x), but not
/// while the pointer is over the action button (the button is then the hovered widget).
///
/// Timer: the toast closes itself after ToastOptions::seconds, counted while it shows. A mouse,
/// pen or touch hover over it or its action button (a finger hovers while it is down) pauses the
/// count, which resumes with the time left when the pointer leaves; hiding the toast (or an
/// ancestor) in its stack pauses it too, until it shows again. A waiting toast starts counting
/// when it is shown. Removing or destroying the toast, or its window, cancels the count.
///
/// Input: a toast never takes focus, and neither does its action button (a non-focusable Button,
/// typeName "Button", tag "toast-action"), so they are no Tab stops; there is no keyboard access
/// to them. A click on the close part closes the toast; other pointer input on it is consumed.
/// A pointer Down on a toast while a menu or another light-dismiss popup is open closes that popup
/// and is consumed (the toast is not a popup), as a Down anywhere outside the popup is.
class Toast : public Widget {
public:
    /// Only notify() builds toasts.
    class Passkey {
        Passkey() = default;
        friend Toast& notify(Window&, std::string, ToastOptions);
    };
    Toast(Passkey, std::string text, ToastOptions o);
    ~Toast() override;

    const std::string& text() const { return text_; }
    /// Emits `closed` once (a later call, also from a handler, is a no-op), then removes the toast
    /// (deferred while dispatching: the toast stays valid until the dispatch scope ends) and shows
    /// the next waiting toast. With an on-disappear of its own (a theme rule naming "Toast" or one
    /// of its tags, or its code style; a rule for every widget does not count, and the built-in
    /// themes have none) the toast is hidden at once instead (the stack restacks without it, and
    /// it takes no input) and painted as a ghost (exiting()) until the exit ends, at most
    /// Animator::kMaxExitSeconds later; then it is removed.
    void close();

    Size measure(Size available) override;
    void arrange(Rect r) override;
    bool handleEvent(const Event& e) override;
    std::string_view typeName() const override { return "Toast"; }
    Role role() const override { return Role::Toast; }

    /// Emitted by close(): by the timer, the close part, the action button, or a close() call.
    /// Not emitted when the toast or its window is destroyed without closing.
    Signal<> closed;
    /// Connects fn to closed.
    Toast& onClosed(std::function<void()> fn) {
        closed.connect(std::move(fn));
        return *this;
    }

protected:
    /// Accessibility: a Status named by text(), live Polite (announced when it shows). Dismiss,
    /// while closable, enabled and not closed, is the close part's click: close(). The action
    /// button is a Button whose Activate is its click (not focusable, it adds Activate itself).
    void describeAccessibility(AccessInfo& out) const override;
    bool performAccessibilityAction(AccessAction action, const AccessArgs& args) override;
    std::span<const std::string_view> styleParts() const override;
    void paintContent(Painter& p) override;
    void hoverWithinChanged(bool inside) override;
    void captureDropped(PointerType type, std::uint64_t pointerId) override;

private:
    friend class ToastAccess;  // toast.cpp: the stack and the action button

    /// Starts the count (with the time left) unless it runs, the toast is closed, waiting,
    /// hovered, not showing, or keeps forever. Runs no user code.
    void startTimer();
    /// Stops the count, keeping the time left. Runs no user code.
    void pauseTimer();
    void runAction();
    /// The close part's rect (window layout units) as last arranged; empty when not closable.
    Rect closeRect() const;

    std::string text_;
    std::function<void()> action_;
    bool closable_ = true;
    bool closed_ = false;
    bool waiting_ = false;   ///< held back by the stack (more than 4)
    bool hovered_ = false;   ///< the hover is on the toast or inside it
    bool pressClose_ = false;  ///< a primary press began on the close part
    PointerType pressType_ = PointerType::Mouse;  ///< the pointer of the last primary press
    std::uint64_t pressId_ = 0;
    double left_ = 0;        ///< seconds left (infinity: until closed)
    double due_ = 0;         ///< Context::time() when the running count ends
    TimerId timer_ = TimerId::Invalid;
    Rect accent_{}, textBox_{}, close_{};  ///< relative to bounds()' origin
};

/// Where a window's toasts show: the stack's anchor on each axis and its inset in the window.
struct ToastPlacement {
    /// Start, Center or End of the inset area: Start is its left side, and its right side in a
    /// window laid out right to left. Fill counts as End.
    Align horizontal = Align::End;
    /// Start (top: toasts stack downward, newest at the top), Center (one centred block, newest
    /// at its bottom) or End (bottom: toasts stack upward, newest at the bottom). Fill counts as
    /// End.
    Align vertical = Align::End;
    /// The stack's distance in from each edge of the window, for example to keep toasts off touch
    /// controls: left is the window's own left in both directions. Values that are negative or not finite count as 0.
    Insets inset{16, 16, 16, 16};
};

/// Sets where w's toasts show (creating w's toast stack when it has none). Toasts already showing
/// move on the next layout; their order, timers and waiting are unchanged.
void setToastPlacement(Window& w, ToastPlacement p);

/// w's toast placement, as last set (the default ToastPlacement when never set).
ToastPlacement toastPlacement(const Window& w);

/// Posts a toast with `text` to w's toast stack (creating the stack in w's overlay the first time),
/// raises the stack above the other overlay children, and returns the toast. It shows at once,
/// or waits while 4 others show.
Toast& notify(Window& w, std::string text, ToastOptions o = {});

/// @}

}  // namespace wb
