#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "widgetbox/signal.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"

namespace wb {

/// @addtogroup editor
/// @{

class Window;

/// A modal dialog: an overlay child that fills its window (layout anchors 0 to 1) with a scrim
/// (its own background) and draws a centred card (part "card") with a title (part "title") at
/// its top. Create it in the overlay: `win.overlay().add<Dialog>("Title")`. typeName "Dialog",
/// Role::Dialog, focusable (the dialog itself skips Tab), styleParts {"card", "title", "grip"};
/// its inkBounds() are its bounds and its scrim bleed (backgroundRect()).
///
/// Layout: the user's children are laid out as a Column (spacing 8, through measureCached and
/// arrangeCached) inside the card's padding, below the title. addButton() adds to a trailing Row
/// tagged "dialog-buttons" (right-aligned, spacing 8), creating it when the last child is not
/// one; no pointer to it is kept. The card is as wide as its content, at least 320 when that
/// fits and at most 90 % of the dialog's bounds on each axis (the cap wins: below about 356 wide
/// the card is 90 % of the window); it is as tall as its content up to that cap, and centred.
/// An explicit size (setCardSize, or a resize by the user) replaces the content size: it is
/// kept at least kMinCardSize and the title's size (the card's padding included) and at most
/// 90 % of the bounds on each axis (the cap wins), and the children are laid out in it. A card
/// the user moved or resized keeps its top-left corner (relative to the dialog's bounds) in
/// place of the centring, across close() and open(), until resetPlacement(). When the dialog's
/// bounds shrink on an axis (the window is made smaller), a placed card is moved fully inside
/// them on that axis from afterLayout() (laid out again in the same update), never from
/// arrange; growth leaves it where it is. Children are clipped to the card.
///
/// Moving and resizing (both off by default).
/// - setMovable(true): a mouse, pen or touch press (button 0) on the title band (the card from
///   its top edge to the top of the content below the title) that moves more than
///   kDragThreshold (drag_drop.hpp) moves the card with the pointer; the cursor over the band
///   and during the move is Cursor::Move. The card is kept so that kKeepVisible of its title
///   band stays inside the dialog's bounds on each axis.
/// - setResizable(true): a press within kResizeZone (kTouchResizeZone for touch) of the card's
///   edges resizes it from that edge or corner (the dialog claims those points over its
///   children). Outside the card the zone is full; inside it reaches no further than that
///   side's padding (of the part "card"), so it never covers the children. The cursors are
///   ResizeH, ResizeV, ResizeNWSE and ResizeNESW. A dragged edge stays inside the bounds (a
///   right or bottom edge at least kKeepVisible from the left or top), and the size follows the
///   explicit size's limits above. A grip (part "grip": three
///   diagonal lines in its foreground) marks the bottom-right corner, whose zone covers it (up
///   to 10 units in from each edge, at most that side's padding).
/// - Escape (a key-down, not a repeat) during a move or resize restores the placement and size
///   from before the press, is consumed (the dialog stays open) and ignores the rest of the
///   gesture. A dropped capture (the dialog hidden, removed or a modal pushed above it) or a
///   Cancel keeps the rect reached. Moving and resizing run no user code and emit no signal.
///
/// Modality: a new Dialog is hidden (as a Popup is), so it neither covers the window nor takes
/// input. open() makes the window modal on it (Window::pushModal): pointer input outside the
/// dialog and the overlay children above it reaches nothing, focus and Tab stay inside, and
/// window and application key bindings (with them a MenuBar's F10 and Alt mnemonics) do not
/// fire; widget-scoped bindings fire for scopes inside the dialog (from the dialog outward when
/// nothing is focused). Popups anchored inside the dialog (a Dropdown's list) open above it and
/// work; a popup opened from code next to a widget outside it is blocked like the rest. A click on
/// the scrim or the card's background focuses the dialog itself, unless focus is already inside
/// it (then it stays). The dialog draws no focus ring of its own, and is never a Tab or arrow-key
/// target: it takes focus only as open()'s fallback or from such a click.
///
/// There is no blocking exec(): the result arrives through `finished`.
///
/// Keys (bubbling from the focused widget, or sent to the dialog while nothing is focused):
/// - Escape or Back (a key-down, not a repeat), and gamepad B, reject, unless
///   setEscapeRejects(false). A popup open above the dialog takes them first (it closes).
/// - Enter clicks the first enabled, visible Button tagged "primary" (the default button) only
///   when focus is the dialog itself or a descendant whose role is not Button, Checkbox, Radio,
///   Dropdown or ToolButton; otherwise the focused control activates as usual. A TextField
///   consumes Enter (it emits its own `submitted`), so Enter there submits the field only.
///
/// Focus on close: when focus was inside the dialog (or nowhere), it goes to the widget focused
/// before open() if that is still inside the next modal down (or there is no modal left) and can
/// take focus. Otherwise, with a modal left, focus goes to that modal's first Tab stop (else the
/// modal itself). When dialogs close out of order, a dialog above inherits the closing one's
/// saved target in place of a target inside it, so the outermost dialog's target is used last.
///
/// Lifetime: hiding an open dialog (setVisible(false), or hiding an ancestor), removing it, or
/// moving it to another window (it arrives hidden) takes it off the modal stack, returns focus as
/// close() does and emits `finished(Rejected)` once; on removal that runs inside the teardown, so
/// handlers must not throw. On a move to another window this all happens in the old window,
/// before the move: a `finished` handler may re-open the dialog (it stays open in the old window)
/// or move it itself, and the outer moveTo then returns false. A focus handler that re-opens it
/// while focus returns cancels the rejection (no `finished` for that round). Destroying its
/// window, or the Context, emits nothing. Show a dialog with open() only: setVisible(true) shows
/// it without making it modal.
class Dialog : public Widget {
public:
    static constexpr int Rejected = 0, Accepted = 1;

    explicit Dialog(std::string title = {});
    ~Dialog() override;

    /// Shows the dialog, raises it above the other overlay children, closes every open popup not
    /// anchored inside it (their `closed` handlers run, and focus returns from them), records the
    /// focused widget, pushes it on the window's modal stack, then focuses the default (primary)
    /// button, else the first focusable descendant, else the dialog itself. A no-op while open,
    /// and while the dialog is being removed or its window torn down. Throws std::logic_error
    /// unless the dialog is a direct child of its window's overlay()
    /// ("wb::Dialog: the dialog must be a child of its window's overlay").
    Dialog& open();
    /// A no-op unless open. Closes the popups anchored inside the dialog, pops it from the modal
    /// stack, hides it, returns focus (when focus was inside the dialog or nowhere) to the widget
    /// focused before open() if it can still take it (else focus goes nowhere), then emits
    /// `finished(result)`. Runs in a dispatch scope, so a handler may remove the dialog or open
    /// it (or another) again.
    void close(int result);
    void accept() { close(Accepted); }
    void reject() { close(Rejected); }
    /// Whether the dialog is on its window's modal stack.
    bool isOpen() const;

    /// The text in the title band; it is also the dialog's label() (its accessible name).
    ///@{
    Dialog& setTitle(std::string t);
    const std::string& title() const { return title_; }
    ///@}
    /// Adds a Button to the trailing "dialog-buttons" row; clicking it closes the dialog with
    /// `result` (a no-op once the dialog is destroyed, should the button outlive it). A default button is tagged "primary" (open() focuses it, Enter clicks it).
    Button& addButton(std::string text, int result, bool isDefault = false);
    /// Whether Escape, Back and gamepad B reject the dialog (default true).
    ///@{
    Dialog& setEscapeRejects(bool on) { escapeRejects_ = on; return *this; }
    bool escapeRejects() const { return escapeRejects_; }
    ///@}
    /// The card's rect (window layout units), as last arranged.
    Rect cardRect() const;

    /// How far the pointer may be from the card's edge, on either side, to resize it (layout
    /// units): a mouse or pen, and touch.
    static constexpr float kResizeZone = 6, kTouchResizeZone = 12;
    /// How much of the title band stays inside the dialog's bounds on each axis while moving.
    static constexpr float kKeepVisible = 32;
    /// The smallest explicit card size (the 90 % cap wins in a smaller window).
    static constexpr Size kMinCardSize{240, 160};

    /// Whether a drag on the title band moves the card (default false). See "Moving and resizing".
    Dialog& setMovable(bool on);
    bool movable() const { return movable_; }
    /// Whether dragging the card's edges and corners resizes it (default false); shows the grip.
    Dialog& setResizable(bool on);
    bool resizable() const { return resizable_; }
    /// Sets the card's explicit size (nullopt: sized by its content, the default), clamped when
    /// laid out as Layout describes. A resize by the user sets it too.
    Dialog& setCardSize(std::optional<Size> size);
    std::optional<Size> cardSize() const { return size_; }
    /// Centres the card again (forgets where the user moved it); keeps the explicit size
    /// (setCardSize(std::nullopt) returns to sizing by content).
    void resetPlacement();

    /// Connects fn to finished.
    Dialog& onFinished(std::function<void(int)> fn) {
        finished.connect(std::move(fn));
        return *this;
    }

    Size measure(Size available) override;
    void arrange(Rect r) override;
    void paint(Painter& p) override;
    bool handleEvent(const Event& e) override;
    PlatformBackend::Cursor cursor() const override;
    bool focusable() const override { return true; }
    Rect inkBounds() const override;
    std::string_view typeName() const override { return "Dialog"; }
    Role role() const override { return Role::Dialog; }

    /// Emitted by close() with its result, after the dialog is hidden and focus has returned, and
    /// with Rejected when an open dialog is hidden, removed or moved away (see Lifetime).
    Signal<int> finished;

protected:
    /// Accessibility: named by title() (unless it has a label), modal while open. Dismiss, while
    /// open, enabled and escapeRejects(), is Escape: reject().
    void describeAccessibility(AccessInfo& out) const override;
    bool performAccessibilityAction(AccessAction action, const AccessArgs& args) override;
    std::span<const std::string_view> styleParts() const override;
    bool clipsChildren() const override { return true; }
    Rect childClipRect() const override { return cardRect(); }
    bool skipsTab() const override { return true; }
    void windowChanged(Window* old) override;
    bool claimsPointerAt(Vec2 p, PointerType type) const override;
    bool cancelPointerGesture() override;
    void captureDropped(PointerType type, std::uint64_t pointerId) override;
    void afterLayout() override;

private:
    friend class Window;  // modalLost
    friend class Widget;  // modalLost (a cross-window moveTo)
    friend Dialog& showMessage(Window&, std::string, std::string, std::vector<std::pair<std::string, int>>,
                               std::function<void(int)>);
    /// The title's size (its part padding included), or {0, 0} without a title.
    Size titleSize() const;
    void setReturnFocus(Widget* w);
    /// After leaving win's modal stack: hands the saved target to dialogs above whose target was
    /// inside this one, then (when focusInside) returns focus as close() documents.
    void returnFocus(Window& win, bool focusInside);
    /// The window purged this open dialog from its modal stack (hidden or being removed).
    void modalLost();

    /// Edges of the card a resize moves (bit set); 0 is a move.
    enum Edge : unsigned { kLeft = 1, kTop = 2, kRight = 4, kBottom = 8 };
    /// The edges under p (window layout units) for a pointer of this type, 0 for none.
    unsigned edgesAt(Vec2 p, PointerType type) const;
    /// Whether p lies on the title band.
    bool onTitleBand(Vec2 p) const;
    /// The cursor a press at p would show (Arrow when it would neither move nor resize).
    PlatformBackend::Cursor cursorAt(Vec2 p, PointerType type) const;
    /// The title band's height: the card's top padding plus the title's.
    float titleBandHeight() const;
    /// The smallest and largest card size in the current bounds.
    Size minCardSize() const;
    Size maxCardSize() const;
    /// Applies the pointer's offset from the press to the move or resize.
    void dragTo(Vec2 pos);

    struct Gesture {
        PointerType type;
        std::uint64_t id;
        Vec2 start;            ///< the press (window layout units)
        Rect startCard;        ///< card_ at the press
        unsigned edges;        ///< 0: a move
        std::optional<Vec2> savedPos;   ///< the placement and size before the press (Escape)
        std::optional<Size> savedSize;
        bool active = false;   ///< a move passed kDragThreshold (a resize is active at once)
        bool cancelled = false;  ///< Escape: the rest of the gesture is ignored
    };

    bool movable_ = false, resizable_ = false;
    std::optional<Size> size_;   ///< the explicit card size
    std::optional<Vec2> pos_;    ///< the placed card's top-left, relative to bounds()' origin
    Size placedIn_{};            ///< the bounds' size pos_ was last clamped in
    std::optional<Gesture> gesture_;
    PlatformBackend::Cursor hoverCursor_ = PlatformBackend::Cursor::Arrow;

    std::string title_;
    bool escapeRejects_ = true;
    Rect card_{};   ///< relative to bounds()' origin
    float titleH_ = 0;
    Widget* returnFocus_ = nullptr;
    ScopedConnection returnGone_;
    std::uint64_t generation_ = 0;  ///< counts open() calls (close() detects a nested re-open)
    bool open_ = false;  ///< opened and not yet closed or lost (finished is owed)
    /// Expires with the dialog: the buttons' click handlers hold it weakly.
    std::shared_ptr<Dialog*> alive_ = std::make_shared<Dialog*>(this);
};

/// Builds a dialog in w's overlay with `title`, a wrapping Label holding `text` and one button
/// per entry of `buttons` (text, result; the last is the default), opens it, and returns it.
/// `done`, when set, gets the result; the dialog then removes itself (deferred). When open() is a
/// no-op (a hidden overlay, a window being torn down), the dialog is removed on the next update()
/// instead: the returned reference stays valid until then.
Dialog& showMessage(Window& w, std::string title, std::string text,
                    std::vector<std::pair<std::string, int>> buttons = {{"OK", Dialog::Accepted}},
                    std::function<void(int)> done = {});

/// @}

}  // namespace wb
