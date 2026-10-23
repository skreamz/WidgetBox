#pragma once

#include <cstdint>
#include <functional>
#include <string_view>
#include <utility>

#include "widgetbox/signal.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"

namespace wb {

namespace detail {
class Overlay;
}

// Which side of its anchor a popup opens on.
enum class Placement { Below, Above, Right, Left };

// A Panel that floats in its window's overlay layer (Window::overlay()), placed next to an
// anchor widget of the same window. It starts hidden; open() shows it. Always show it with
// open(), never setVisible(true): a popup made visible that way is not on the popup stack, so it
// is never dismissed, and it is placed only while it has an anchor.
//
// Placement (every layout pass, after the root is laid out, so it follows the anchor and the
// window size): Below opens at anchor.y + anchor.h + gap. When the popup's measured height does
// not fit below and there is more room above, it flips to Above (and Above flips to Below the
// same way). The height is clamped to the room on the chosen side, and the popup is clamped
// into the overlay rect (Window::contentRect()). Right and Left are the same with the axes
// swapped. align() positions it along the anchor's edge: Start (left or top edges line up),
// Center or End; Fill behaves as Start. A popup never leaves its window.
//
// Closing: close(), or a light dismiss of a dismissible() popup (the default). A pointer Down
// outside the topmost open dismissible popup closes it, and neither it nor the rest of that
// gesture (Moves, the Up) is delivered to anything (as with native menus). A Down inside a
// hit-test visible open popup stacked above it counts as inside. A key-down of Escape or Back
// (not a repeat), or a gamepad-down of B, closes the topmost open dismissible popup and is
// consumed before the focused widget sees it.
// It also closes by itself when its anchor is destroyed (at once) or when the anchor's
// visibleBounds() is empty at layout (hidden, clipped or scrolled away, or past the window
// edge): then it closes right after that layout pass, never in the middle of it.
//
// Styling: theme() continues from the anchor instead of the overlay, so a popup and its
// children use the anchor's scoped theme. Its style comes from "Popup" rules.
//
// Lifetime: removing an open popup (directly or deferred), hiding it or one of its ancestors
// (the overlay) with setVisible(false), or destroying its window takes it off the window's
// popup stack and closes it without emitting `closed` (unless its anchor is destroyed first,
// which closes it normally). A popup closed by hiding the overlay stays hidden when the overlay
// is shown again. isOpen() is true exactly while the popup is on the stack. Disabling it does
// not: a disabled open popup stays on the stack and still closes as above.
class Popup : public Panel {
public:
    Popup();

    // Shows the popup next to `anchor` and raises it above every other overlay child (and to the
    // top of the window's popup stack). Opening an open popup again re-anchors and raises it.
    // A no-op (the popup stays as it was) while the window is being torn down, when the anchor,
    // the popup or one of their ancestors is being destroyed, or while an ancestor of the popup
    // (the overlay) is hidden.
    // Throws std::logic_error when:
    // - anchor.window() != window() ("wb::Popup: the anchor must be in the popup's window");
    // - the popup is not a direct child of its window's overlay();
    // - the anchor is the popup or inside it, or inside another popup anchored (in turn) inside
    //   this one, since the theme lookup would never end.
    Popup& open(Widget& anchor, Placement p = Placement::Below);
    // A no-op unless open. Records whether focus is inside the popup, hides it, emits `closed`,
    // then focuses the anchor when focus was inside. If a blurred handler re-opens the popup
    // while it is being hidden, close() stops there and does not emit `closed` (when the handler
    // also closes it again, that inner close() emits it, once). Runs in a dispatch scope, so a
    // `closed` handler may remove the popup or its anchor (the removal waits for close() to
    // return).
    void close();
    bool isOpen() const { return open_ && visible(); }
    // The anchor of the last open(), until that anchor is destroyed (then null). Closing keeps it.
    Widget* anchor() const { return anchor_; }

    Popup& setDismissible(bool d) { dismissible_ = d; return *this; }
    bool dismissible() const { return dismissible_; }
    // The space between the anchor and the popup (default 4). NaN and negative values mean 0.
    Popup& setGap(float g);
    float gap() const { return gap_; }
    // Where the popup sits along the anchor's edge (default Start).
    Popup& setAlign(Align a);
    Align align() const { return align_; }
    // When true, the popup is exactly as wide as its anchor (still clamped into the window).
    Popup& setMatchAnchorWidth(bool m);
    bool matchAnchorWidth() const { return matchAnchorWidth_; }
    // The placement asked for by the last open() (before any flip).
    Placement placement() const { return placement_; }

    // Connects fn to closed.
    Popup& onClosed(std::function<void()> fn) {
        closed.connect(std::move(fn));
        return *this;
    }

    std::string_view typeName() const override { return "Popup"; }
    Role role() const override { return Role::Popup; }

    // Emitted by close() (and so by every dismissal and auto-close) after the popup is hidden.
    // When the anchor is destroyed it runs inside that teardown, so it must not throw.
    Signal<> closed;

protected:
    const Widget* themeSource() const override { return anchor_; }

private:
    friend class detail::Overlay;
    friend class Window;  // the purge in onSubtreeUnavailable closes it
    // Called by the overlay's arrange with the overlay rect.
    void place(Rect area);

    Widget* anchor_ = nullptr;
    Placement placement_ = Placement::Below;
    Align align_ = Align::Start;
    float gap_ = 4;
    bool dismissible_ = true;
    bool matchAnchorWidth_ = false;
    bool open_ = false;
    std::uint64_t openGeneration_ = 0;  // counts open() calls (close() detects a nested re-open)
    ScopedConnection anchorGone_;  // anchor_->destroyed: close and forget the anchor
};

}  // namespace wb
