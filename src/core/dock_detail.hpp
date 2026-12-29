#pragma once
// Internal docking helpers (not installed): the drop overlay of a dock drag.
#include <cmath>
#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "widgetbox/context.hpp"
#include "widgetbox/dock.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

// A drop scan of a DockArea (dock_drag.cpp): the spot, the markers to show and the sides of the
// screen they stand for, the one under the pointer, and the tab bar showing its insert caret.
struct DockArea::DropScan {
    std::optional<DockDropSpot> spot;
    std::vector<Rect> markers;
    std::vector<DockSide> sides;
    std::optional<std::size_t> hot;
    TabBar* bar = nullptr;
    std::optional<std::size_t> insert;
};

}  // namespace wb

namespace wb::detail {

// Between the side the user sees and the side the layout stores, either way: in a DockLayout Left
// means before and Right after, which right to left (`on`) are seen at the right and at the left. The
// only place where the dock turns a side.
inline DockSide turnedSide(DockSide s, bool on) {
    if (!on) return s;
    return s == DockSide::Left ? DockSide::Right : s == DockSide::Right ? DockSide::Left : s;
}

// The drag session's internal end-of-drag notification (Context::dragEnded_): every path that
// ends a drag (drop, release over nothing, cancel, the window closing), not the Context's
// teardown. Slots must run no user code.
struct DragEndHook {
    static Signal<>& of(Context& c) { return c.dragEnded_; }
};

// Context::setPlatform's internal notification (Context::platformChanged_), before the platform
// changes (the old one still current, its windows still there): each DockSpace reads its OS
// floats' windows into its layout (where the user moved and resized them) and reconciles at its
// next afterLayout, so its OS floats follow the new platform (frames without multiple windows,
// OS windows with). Slots must run no user code.
struct PlatformChangeHook {
    static Signal<>& of(Context& c) { return c.platformChanged_; }
};

// Context::destroyWindow's internal notification (Context::windowGoing_) for each window it
// destroys (not during ~Context): the window is out of the Context's list but whole, before its
// platform window and its widgets go. A DockSpace parks the panels of its OS float in it as
// closed, so they survive. Slots may move widgets (a cross-window moveTo runs the blurred and
// popup handlers of the leaving window); errors are deferred.
struct WindowGoingHook {
    static Signal<Window&>& of(Context& c) { return c.windowGoing_; }
};

// A window's content origin in the desktop space (nullopt: unknown; a throw or a non-finite
// answer reads as unknown) and its desktop units per platform logical unit (1 when unusable).
inline std::optional<Vec2> originOf(PlatformBackend& p, WindowId id) {
    try {
        const std::optional<Vec2> o = p.windowOrigin(id);
        if (o && std::isfinite(o->x) && std::isfinite(o->y)) return o;
    } catch (...) {
    }
    return std::nullopt;
}

inline float scaleOf(PlatformBackend& p, WindowId id) {
    try {
        const float k = p.windowScale(id);
        if (std::isfinite(k) && k > 0) return k;
    } catch (...) {
    }
    return 1;
}

// The topmost widget at a window point with `skip`'s subtree treated as absent (Window's own
// hit-test, modal region included): the dock area under a moving DockFrame. No user code.
struct DockHitTest {
    static Widget* at(Window& w, Vec2 p, PointerType type, const Widget* skip) { return w.hitTest(p, type, skip); }
};

// input.cpp's Down path (P24): raises the DockFrame holding `target` (if any) among its window's
// frames, before the press is dispatched, since a Down a child consumes never reaches the frame.
// No user code.
void raiseDockFrameOf(Widget& target);

// The feedback of a dock drag in one window: the preview rectangle (part "preview") and the
// markers (part "marker", the one in use "markerHot"), painted over the window's content. A child
// of the window's overlay, filling it, never hit-test visible, typeName "DockDropOverlay".
//
// One per window per drag (P21): created at the first dock dragOver of an area of its DockSpace
// in that window (accepted or not), placed after the floating frames and before every other
// overlay child; emptied (no preview, no markers) while no area of the window accepts the drag
// (DockArea::dragLeave, a refused position, the drop); removed from its own afterLayout() at the
// end of the drag (DragEndHook), when its window changes, or by the DockSpace's teardown. So a
// drag creates and destroys nothing after it starts, whatever it crosses. The tab bar under the
// pointer shows its insert caret through the overlay, which clears it when the feedback changes
// or goes.
class DockDropOverlay final : public Widget {
public:
    DockDropOverlay();
    ~DockDropOverlay() override;

    std::string_view typeName() const override { return "DockDropOverlay"; }

    // The area whose feedback shows (null: none).
    DockArea* area() const { return area_; }
    // The preview rect (empty: none), the markers' rects and the one in use, in area()'s own
    // frame (window units unless a render transform maps it); painted through that frame.
    Rect preview() const { return preview_; }
    std::span<const Rect> markers() const { return markers_; }
    std::optional<std::size_t> hot() const { return hot_; }

    // Shows `area`'s feedback (a marker per rect, sides[i] its glyph's side on the screen); `bar` (may be null) shows
    // its insert caret at `insert`. No user code.
    void show(DockArea& area, Rect preview, std::vector<Rect> markers, std::vector<DockSide> sides,
              std::optional<std::size_t> hot, TabBar* bar, std::optional<std::size_t> insert);
    // Empties it when `area` (null: any) is the one shown. No user code.
    void clear(const DockArea* area = nullptr);
    // A frame move's own overlay (its markers): created at the move's start after the frames,
    // owned by that move alone (never returned by of(), never ended by a drag, one per moving
    // frame), removed by the frame at the move's end, or from its afterLayout once the frame is
    // gone. No user code.
    static DockDropOverlay& createForMove(Window& w, Widget& frame);
    // A move overlay whose frame's move ended without removing it inline (a dropped capture):
    // emptied now, removed from its afterLayout. No user code.
    void releaseMover();
    bool forMove() const { return forMove_; }

    // The window's overlay for the running dock drag; with `space`, created (after the frames)
    // when there is none, for a drag of that space (removed when the space is destroyed).
    static DockDropOverlay* of(Window& w, DockSpace* space = nullptr);

protected:
    std::span<const std::string_view> styleParts() const override;
    void paintContent(Painter& p) override;
    void afterLayout() override;
    void paintFeedback(Painter& p);  // paintContent's drawing, in the area's frame
    void windowChanged(Window* old) override;

private:
    void setBar(TabBar* bar, std::optional<std::size_t> insert);

    DockArea* area_ = nullptr;
    ScopedConnection areaGone_;
    TabBar* bar_ = nullptr;
    ScopedConnection barGone_;
    Rect preview_{};
    std::vector<Rect> markers_;
    std::vector<DockSide> sides_;
    std::optional<std::size_t> hot_;
    ScopedConnection dragEnd_, spaceGone_;
    Widget* mover_ = nullptr;  // the moving DockFrame owning it (createForMove)
    ScopedConnection moverGone_;
    bool forMove_ = false;
    bool ended_ = false;  // its drag ended: never reused, removed at afterLayout
};

}  // namespace wb::detail
