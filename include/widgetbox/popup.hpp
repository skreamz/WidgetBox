#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>
#include <utility>

#include "widgetbox/signal.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"

namespace wb {

/// @addtogroup widgets
/// @{

namespace detail {
class Overlay;
}
class TabBar;
class Toolbar;

/// Which side of its anchor a popup opens on. Right and Left are the screen's. Start and End are the
/// sides where the anchor's layout starts and ends (Widget::layoutDirection): left and right, or right
/// and left in a right-to-left layout.
enum class Placement { Below, Above, Right, Left, Start, End };

/// A Panel that floats in its window's overlay layer (Window::overlay()), placed next to an
/// anchor widget of the same window. It starts hidden; open() shows it. Always show it with
/// open(), never setVisible(true): a popup made visible that way is not on the popup stack, so it
/// is never dismissed, and it is placed only while it has an anchor.
///
/// Placement (every layout pass, after the root is laid out, so it follows the anchor and the
/// window size): Below opens at anchor.y + anchor.h + gap. When the popup's measured height does
/// not fit below and there is more room above, it flips to Above (and Above flips to Below the
/// same way). The height is clamped to the room on the chosen side, and the popup is clamped
/// into the overlay rect (Window::contentRect()). Right and Left are the same with the axes
/// swapped, and Start and End are one or the other. align() positions it along the anchor's edge:
/// Start (the top edges line up, or the edges where the layout starts: the left ones), Center or
/// End; Fill behaves as Start. A popup never leaves its window. Where the layout starts and ends goes
/// by the anchor's Widget::layoutDirection(), not by one set on the popup, which turns its content only.
///
/// Opening at a point: openAt() puts the popup's top-left at a point (window layout units) instead
/// of next to the anchor. When it does not fit to the right of (below) the point and there is more
/// room on the other side, it flips so its right (bottom) edge is at the point; then it is clamped
/// into the overlay rect. In a right-to-left layout it is the same with left and right exchanged:
/// its top-right is at the point. The point stays fixed while the popup is open, even when the
/// anchor moves; the anchor still supplies the theme, focus return and auto-close. gap(), align()
/// and matchAnchorWidth() do not apply there.
///
/// Chains: setOwner() makes this popup part of its owner's chain (a submenu of a menu). Closing a
/// popup first closes every open popup it owns, in turn (also through a closed owner between
/// them), deepest first, each emitting `closed`, dismissible or not. Only the popup close() was
/// called on returns focus. Destroying the owner closes the popups it owns and clears their
/// owner(). Hiding an open owner (setVisible(false)) closes every open popup it owns, in turn,
/// right after the next update's layout, as an auto-close (an open() before then cancels it).
///
/// Closing: close(), or a light dismiss of a dismissible() popup (the default). A pointer Down
/// outside the chain of the topmost open dismissible popup closes that chain's root, and so the
/// chain below it, and neither the Down nor the rest of that gesture (Moves, the Up) is delivered
/// to anything (as with native menus), except that a secondary-button (button 2) mouse or pen
/// Down that closed a Menu chain is then routed as usual, so it can open the next context menu
/// at once (Widget::setContextMenu). The root is the outermost open dismissible popup reached
/// through owner(): a closed owner is skipped, and a non-dismissible open owner ends the chain,
/// so light dismiss never closes a non-dismissible popup. A Down counts as inside the chain when
/// it is inside any open popup of the chain, inside a hit-test visible open popup stacked above
/// the topmost dismissible one, or when the topmost widget under the pointer is a chain member's
/// passThrough() widget or inside it; a Down on a pass-through widget is delivered as usual. A
/// key-down of Escape or Back (not a repeat), or a gamepad-down of B, is consumed before the
/// focused widget sees it and calls dismissByKey() on the topmost open dismissible popup, which
/// by default closes it (and the popups it owns). A subclass can tell that key dismissal from a
/// light dismiss (which calls close()) by overriding dismissByKey().
/// It also closes by itself when its anchor is destroyed (at once) or when the anchor's
/// visibleBounds() is empty at layout (hidden, clipped or scrolled away, or past the window
/// edge), or the anchor lies in a subtree that takes no input (a ScreenStack screen under a
/// translucent top or exiting, a WorldAnchorLayer slot faded out): then it closes right after the update's last layout round, never in the middle of a
/// layout, and only if the anchor is still out of view then. So a `resized` handler or an
/// afterLayout() hook that brings the anchor back (a compact layout chosen at the new size)
/// keeps the popup open, placed in the same update. What its `closed` handler changes (a popup it
/// opens, a widget it adds) is laid out in the same update too, before the paint. Tooltips and
/// openNear() follow the same rule.
///
/// Exit animation (opt-in): every close above is immediate unless the popup has an on-disappear
/// of its own (Style::triggers.disappear from a theme rule naming its type, "Popup" or a
/// subclass's typeName such as "Menu", or a tag it carries, or from its code style; a rule for
/// every widget does not count, and the built-in themes have none). Then the close still takes
/// effect at once (isOpen() false, off the popup stack, no input or hit tests, focus returned,
/// `closed` emitted) and only the picture lingers: the popup is painted as a ghost (exiting())
/// at its last bounds until the exit ends, at most Animator::kMaxExitSeconds later. Opening it
/// again meanwhile drops the ghost and opens it fresh; removing it removes it at once.
///
/// Styling: theme() continues from the anchor instead of the overlay, so a popup and its
/// children use the anchor's scoped theme. Its style comes from "Popup" rules.
///
/// Lifetime: removing an open popup (directly or deferred), hiding it or one of its ancestors
/// (the overlay) with setVisible(false), or destroying its window takes it off the window's
/// popup stack and closes it without emitting `closed` (unless its anchor is destroyed first,
/// which closes it normally). A popup closed by hiding the overlay stays hidden when the overlay
/// is shown again. isOpen() is true exactly while the popup is on the stack. Disabling it does
/// not: a disabled open popup stays on the stack and still closes as above.
class Popup : public Panel {
public:
    Popup();

    /// Shows the popup next to `anchor` and raises it above every other overlay child (and to the
    /// top of the window's popup stack). Opening an open popup again re-anchors and raises it.
    /// A no-op (the popup stays as it was) while the window is being torn down, when the anchor,
    /// the popup or one of their ancestors is being destroyed, or while an ancestor of the popup
    /// (the overlay) is hidden.
    /// Throws std::logic_error when:
    /// - anchor.window() != window() ("wb::Popup: the anchor must be in the popup's window");
    /// - the popup is not a direct child of its window's overlay();
    /// - the anchor is the popup or inside it, or inside another popup anchored (in turn) inside
    ///   this one, since the theme lookup would never end.
    Popup& open(Widget& anchor, Placement p = Placement::Below);
    /// Like open(), with the same refusals and throws, but places the popup's top-left (right to
    /// left its top-right) at `windowPoint` (window layout units), flipping and clamping as
    /// described above. A later open() goes back to placing the popup next to its anchor.
    Popup& openAt(Widget& anchor, Vec2 windowPoint);
    /// Like open(), with the same refusals, throws, raise, auto-close (when the anchor's
    /// visibleBounds() is empty), flip and clamp, but placed against `windowRect` (window layout
    /// units) instead of the anchor's bounds: gap(), align() and matchAnchorWidth() apply to the
    /// rect. The rect stays fixed while the popup is open, even when the anchor moves (as
    /// openAt()'s point); the anchor still supplies the theme, focus return and auto-close. A
    /// later open() or openAt() drops it. The tooltip uses it for Widget::tooltipAt spots.
    Popup& openNear(Widget& anchor, Rect windowRect, Placement p = Placement::Below);
    /// Replaces the rect of a popup open through openNear() (a no-op unless open and placed by
    /// openNear()), sanitised as openNear() does: it is placed against `windowRect` from the next
    /// layout, with the placement,
    /// gap, align and matchAnchorWidth() it has. Unlike openNear(), it does not raise the popup,
    /// leaves the window's popup stack as it is and emits nothing, so a popup that follows a moving
    /// position (TextEdit::openPopupAt) stays below a menu opened after it.
    Popup& moveNear(Rect windowRect);
    /// A no-op unless open. Records whether focus is inside the popup or a popup it owns, closes
    /// the open popups it owns (deepest first, moving no focus), hides it, emits `closed`, then
    /// focuses focusReturnTarget() (by default the anchor) when focus was inside. If a handler
    /// re-opens the popup while its owned popups close or while it is being hidden, close() stops
    /// there and does not emit `closed` (when the handler also closes it again, that inner close()
    /// emits it, once). Runs in a dispatch scope, so a `closed` handler may remove the popup or its
    /// anchor (the removal waits for close() to return). With an on-disappear of its own (see Exit
    /// animation) the hide plays it as a ghost; every state above changes at once all the same.
    void close();
    bool isOpen() const { return open_ && visible(); }
    /// The anchor of the last open(), until that anchor is destroyed (then null). Closing keeps it.
    Widget* anchor() const { return anchor_; }

    /// Whether a press outside and the dismiss keys close the popup (see Closing in the class
    /// description; default true).
    ///@{
    Popup& setDismissible(bool d) { dismissible_ = d; return *this; }
    bool dismissible() const { return dismissible_; }
    ///@}
    /// The space between the anchor and the popup (default 4). NaN and negative values mean 0.
    Popup& setGap(float g);
    float gap() const { return gap_; }
    /// Where the popup sits along the anchor's edge (default Start).
    Popup& setAlign(Align a);
    Align align() const { return align_; }
    /// When true, the popup is exactly as wide as its anchor (still clamped into the window).
    Popup& setMatchAnchorWidth(bool m);
    bool matchAnchorWidth() const { return matchAnchorWidth_; }
    /// The placement asked for by the last open() or openNear() (before any flip; Start and End as
    /// they are). openAt() leaves it as it was.
    Placement placement() const { return placement_; }

    /// Makes this popup part of `owner`'s chain (null clears). Throws std::logic_error when
    /// `owner` is this popup or owned by it (in turn), or is in another window
    /// ("wb::Popup: an owner must not be owned by this popup",
    /// "wb::Popup: the owner must be in the popup's window"). The link is cleared when the owner
    /// is destroyed.
    Popup& setOwner(Popup* owner);
    Popup* owner() const { return owner_; }
    /// A widget (usually outside every popup, such as a menu bar) where a pointer Down neither
    /// dismisses this popup's chain nor is consumed: it is delivered as usual. Null clears; the
    /// link is cleared when the widget is destroyed.
    Popup& setPassThrough(Widget* w);
    Widget* passThrough() const { return passThrough_; }

    /// Connects fn to closed.
    Popup& onClosed(std::function<void()> fn) {
        closed.connect(std::move(fn));
        return *this;
    }

    std::string_view typeName() const override { return "Popup"; }
    Role role() const override { return Role::Popup; }

    /// Emitted by close() (and so by every dismissal and auto-close) after the popup is hidden.
    /// When the anchor is destroyed it runs inside that teardown, so it must not throw.
    Signal<> closed;

protected:
    /// Accessibility: Widget's description plus Dismiss while open and dismissible(), which runs
    /// dismissByKey(), as Escape does (a non-dismissible popup, such as the tooltip, has none).
    /// Unnamed (no label or accessible name), it takes its anchor()'s accessible name: a
    /// Dropdown's list is named as the Dropdown. That name is the anchor's setAccessibleName,
    /// else its label(), else the name of its full description (into a reused scratch, so a
    /// re-describe allocates nothing once warm; name a popup anchored to a large TextEdit
    /// yourself, as the code editor's popups are).
    void describeAccessibility(AccessInfo& out) const override;
    bool performAccessibilityAction(AccessAction action, const AccessArgs& args) override;
    const Widget* themeSource() const override { return anchor_; }
    /// Where close() sends focus when focus was inside the popup (or a popup it owns). Null
    /// leaves focus nowhere. Default: the anchor.
    virtual Widget* focusReturnTarget() const { return anchor_; }
    /// Called right after isOpen() may have changed: when open() or openAt() opens it, when it
    /// closes, and when it leaves the popup stack by hiding or removal (not on the destructor
    /// path). It must run no user code and must not throw.
    virtual void openChanged() {}
    /// The window's Escape, Back or gamepad-B dismissal of this popup, the topmost open
    /// dismissible one (a light dismiss by a press outside calls close() instead). Default:
    /// close(). It runs in the window's dispatch scope, so it may run user code and remove the
    /// popup (the removal waits). The window emits UiFeedback::Back for the key before calling
    /// it, so an override that keeps the popup open still follows a Back.
    virtual void dismissByKey() { close(); }

private:
    /// @cond WB_INTERNAL
    friend class detail::Overlay;
    /// @endcond
    friend class Menu;     // focusAtOpen_
    friend class Window;   // the purge in onSubtreeUnavailable closes it
    friend class TabBar;   // movePoint, for their overflow menus
    friend class Toolbar;
    /// moveNear() for a popup open at a point (openAt): from the next layout it is placed at
    /// `windowPoint`. It is not raised, so its submenus and popups opened after it stay over it, and
    /// nothing is emitted or focused. A no-op unless open at a point.
    void movePoint(Vec2 windowPoint);
    /// Called by the overlay's arrange with the overlay rect.
    void place(Rect area);
    /// close(): only the popup close() was called on returns focus, not those in its cascade.
    void closeChain(bool returnFocus);
    /// open(), openAt() and openNear(): `point` is the openAt() point and `rect` the openNear()
    /// rect (at most one is set; neither for open()).
    Popup& openWith(Widget& anchor, Placement p, std::optional<Vec2> point, std::optional<Rect> rect);
    /// Places the popup at point_, flipped and clamped into `area`.
    void placeAtPoint(Rect area);

    Widget* anchor_ = nullptr;
    Placement placement_ = Placement::Below;
    Align align_ = Align::Start;
    float gap_ = 4;
    bool dismissible_ = true;
    bool matchAnchorWidth_ = false;
    bool open_ = false;
    std::uint64_t focusAtOpen_ = 0;  ///< serial() of the widget that had the focus when it opened; 0: none
    std::uint64_t openGeneration_ = 0;  ///< counts open() calls (close() detects a nested re-open)
    ScopedConnection anchorGone_;  ///< anchor_->destroyed: close and forget the anchor
    std::optional<Vec2> point_;    ///< set by openAt(), cleared by open() and openNear()
    std::optional<Rect> nearRect_; ///< set by openNear(), cleared by open() and openAt()
    Popup* owner_ = nullptr;
    ScopedConnection ownerGone_;   ///< owner_->destroyed: close and forget the owner
    Widget* passThrough_ = nullptr;
    ScopedConnection passGone_;    ///< passThrough_->destroyed: forget it
};

/// @}

}  // namespace wb
