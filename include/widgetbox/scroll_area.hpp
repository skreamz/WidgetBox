#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "widgetbox/event.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

class Context;
enum class TimerId : std::uint64_t;
namespace detail {
class GestureArena;
}

// When a ScrollArea is a keyboard-focusable viewport.
enum class KeyboardScroll { Auto, Always, Never };

// A scrolling viewport. Its children are laid out as a Column (setSpacing) in a content box as
// wide and tall as their measure on each scrollable axis (at least the viewport), and as the
// viewport on the others. They are offset by -scrollOffset() and clipped to the bounds. Its
// measure is the content's, clamped to the available size, so it shrinks or stretches like any
// child. It is hit-test visible. typeName "ScrollArea", parts "thumb" and
// "track" (the bar's track, drawn under the thumb while the bar shows; transparent by default).
//
// Input (only along the scrollable axes, see setDirections):
// - Wheel: kWheelStep units per notch. The event is consumed only when the offset changed, so a
//   wheel at the limit bubbles to an outer ScrollArea.
// - Touch: a touch Down that bubbles here starts tracking. A Move that bubbles here (no child
//   consumed it) and lies more than kTouchSlop from that Down along a scrollable axis takes the
//   pointer's capture: the child that had it gets Cancel and never clicks. From then on the
//   content follows the finger 1:1 from the Down position. A child that consumes the Down or the
//   Moves (a Slider dragging) keeps its gesture: nothing pans. When a pan ends, the enclosing
//   ScrollAreas forget that finger too.
// - Mouse and pen never drag the content. The scrollbars are drawn over the content on each
//   overflowing axis (6 thick, inset 2, the thumb at least 24 long and
//   max(24, viewport * viewport / content)). For the mouse and pen they are controls: a press
//   there belongs to the ScrollArea, even over a child. Pressing the thumb drags it, moving the
//   content proportionally; pressing the track beside it pages toward the press. For touch they
//   are indicators only: a finger there reaches the child underneath, and pans as anywhere else.
// - A page is the viewport minus 16, or half the viewport when that is more.
// - Keys that bubble here unhandled: PageUp/PageDown move by a page, Home/End
//   jump to the ends (the vertical axis when it scrolls, else the horizontal one). Consumed
//   only when the offset changed.
// - Focus moved by keyboard or gamepad calls Widget::scrollIntoView, which reveals the focused
//   widget here: the least scroll that brings its rect inside the viewport, aligning its top
//   (left) edge when it is larger than the viewport.
//
// - Keyboard scrolling (setKeyboardScroll): under Auto a ScrollArea is focusable, so a Tab stop
//   and focused by a mouse or pen press that reaches it, when at its last arrange a scrolling
//   axis overflowed (as of the last arrange) and no visible, enabled descendant is focusable
//   (checked when focus is asked, so enabling a Button takes the area out of the Tab order at
//   once; a nested ScrollArea that is itself focusable counts as a focusable descendant). While it is itself the focused widget, the
//   arrows and the gamepad D-pad scroll by kLineStep along the scrolling axes, consumed only when
//   the offset changed. Arrows bubbling from a focused descendant are left to spatial
//   navigation. Only unmodified keys scroll. A ScrollArea that stops qualifying keeps focus until focus moves elsewhere.
// - Kinetic scrolling: a touch pan released faster than kFlingMinSpeed keeps scrolling, its
//   velocity (units/s) taken from the pan's Moves in the last kFlingSampleWindow seconds and
//   clamped to kFlingMaxSpeed, decaying as v0 * e^(-t / kFlingTimeConstant) (so it travels about
//   v0 * kFlingTimeConstant). A Context timer steps it every kFlingFrame, integrating over the
//   real elapsed time(), until the speed drops below kFlingStopSpeed or the content edge is
//   reached. A touch Down that reaches this ScrollArea, a wheel, a key, setScrollOffset,
//   scrollToChild, a reveal, hiding (the next step finds the area not visible) and destruction
//   stop it (so do disabling and a mouse or pen Down). While flinging, touch is claimed (claimsPointerAt) so the tap that stops a fling
//   reaches no child. Each step emits scrolled like any scroll.
//
// Hover follows content moved by any scroll at the next update (as for any layout change).
//
// Cost: once laid out, a scroll by input, a reveal or scrollToChild moves the children by the
// offset change (Widget::translateChildren) without measuring or arranging them, and the window
// is not laid out again. An open popup anchored inside makes it lay out instead, so the popup
// follows its anchor. A subclass whose translatesOnScroll() is false has its content placed
// again at once (placeContent) on every offset change instead, still without a layout pass.
//
// Subclasses with virtual content (an item view) override the protected content hooks:
// measureContent sizes the content, placeContent places it in the content box, and
// translatesOnScroll chooses between moving the placed children and placing them again.
class ScrollArea : public BoxLayout {
public:
    static constexpr float kWheelStep = 48;
    static constexpr float kTouchSlop = 8;
    static constexpr float kBarThickness = 6;
    static constexpr float kBarInset = 2;
    static constexpr float kMinThumb = 24;
    static constexpr float kPageMargin = 16;
    static constexpr float kLineStep = 40;
    static constexpr float kFlingMinSpeed = 120, kFlingStopSpeed = 10, kFlingMaxSpeed = 8000;
    static constexpr double kFlingTimeConstant = 0.325, kFlingFrame = 1.0 / 60,
                            kFlingSampleWindow = 0.1;
    static constexpr float kAutoScrollMargin = 24, kAutoScrollMaxSpeed = 1200;
    // The auto-scroll steps' timer period, and the most time one step integrates (seconds).
    static constexpr double kAutoScrollFrame = 1.0 / 60, kAutoScrollMaxStep = 0.1;

    ScrollArea() : BoxLayout(true) {}
    ~ScrollArea() override;

    // Whether a kinetic fling is running. stopFling ends it, keeping the offset.
    bool flinging() const { return flingActive_; }
    void stopFling();

    // Scrolls toward a window point near the viewport's edge, for a drag held there (a marquee,
    // drag and drop), called once per frame with the elapsed time. Along each scrolling axis,
    // a point within kAutoScrollMargin of an edge (or past it) scrolls toward that edge by
    // kAutoScrollMaxSpeed * dtSeconds * min(1, depth / kAutoScrollMargin), where depth is
    // kAutoScrollMargin minus the point's distance inside that edge (kAutoScrollMargin past the
    // edge). When both edges are that near (a viewport under twice the margin), the deeper one
    // wins. Returns whether the offset changed (clamped to the content as of the last layout);
    // a change is a user scroll: it stops a fling and drops pending setScrollOffset and
    // scrollToChild requests. Non-finite input, a dt <= 0 or an area never laid out do nothing.
    // Runs no user code (scrolled follows after the layout pass).
    bool autoScroll(Vec2 windowPoint, float dtSeconds);
    // Whether a window point is within kAutoScrollMargin of the viewport's edge, or past it,
    // along an axis this area scrolls (where autoScroll would move, short of the content's end).
    bool nearAutoScrollEdge(Vec2 windowPoint) const;

    // Auto (default): focusable when it overflows with nothing focusable inside (as of the last
    // arrange). Always / Never override.
    ScrollArea& setKeyboardScroll(KeyboardScroll mode);
    KeyboardScroll keyboardScroll() const { return keyboardScroll_; }
    bool focusable() const override;

    // Which axes scroll (default: vertical only).
    ScrollArea& setDirections(bool horizontal, bool vertical);
    ScrollArea& setSpacing(float s) { spacing_ = s; invalidateLayout(); return *this; }
    bool scrollsHorizontally() const { return horizontal_; }
    bool scrollsVertically() const { return vertical_; }

    // Layout units, inside [0, content - viewport] per axis (0 on an axis that does not scroll).
    Vec2 scrollOffset() const { return offset_; }
    // Applied at the next layout, clamped against the content as it is then (so content added
    // in the same frame counts). Until then scrollOffset() shows it clamped against the last
    // layout. NaN and negative values count as 0. A later scroll by input, a reveal or
    // scrollToChild replaces the request.
    ScrollArea& setScrollOffset(Vec2 offset);
    // As of the last layout.
    Size contentSize() const { return content_; }
    Size viewportSize() const { return Size{bounds().w, bounds().h}; }

    // Reveals `descendant` (as scrollIntoView, in this ScrollArea only): at once when it has been
    // laid out, and again inside the next arrange of this ScrollArea, after the children are
    // placed, so that a child never laid out yet (a list in a popup about to open) shows in the
    // same layout pass. Any other scroll before that arrange cancels the request, and so does
    // the descendant's destruction. Ignored when `descendant` is not inside this ScrollArea.
    ScrollArea& scrollToChild(Widget& descendant);

    Size measure(Size available) override;
    void arrange(Rect r) override;
    bool handleEvent(const Event& e) override;
    // Widget::setTooltip, returning this type for fluent chains.
    ScrollArea& setTooltip(std::string text) { Widget::setTooltip(std::move(text)); return *this; }
    std::string_view typeName() const override { return "ScrollArea"; }
    Role role() const override { return Role::ScrollArea; }

    // Connects fn to scrolled.
    ScrollArea& onScrolled(std::function<void(Vec2)> fn) {
        scrolled.connect(std::move(fn));
        return *this;
    }

    // Emitted with the new offset after the layout pass that applies a change, whatever made it
    // (input, setScrollOffset, a reveal, or a re-clamp when the content shrinks). Never emitted
    // in the middle of an arrange.
    Signal<Vec2> scrolled;

protected:
    bool clipsChildren() const override { return true; }
    std::span<const std::string_view> styleParts() const override;
    void paintOverChildren(Painter& p) override;
    bool claimsPointerAt(Vec2 p, PointerType type) const override;
    bool reveal(Rect windowRect) override;
    void afterLayout() override;
    // The content's size for `available` (infinite along the scrolling axes). measure and
    // arrange use it; the content box is at least the viewport. Default: the Column's measure.
    // It runs inside measure and arrange, so it must run no user code.
    virtual Size measureContent(Size available) { return BoxLayout::measure(available); }
    // Places the content in contentBox (window layout units: the viewport's top-left minus the
    // offset, contentSize() large). Default: the Column's arrange. The viewport bounds are
    // restored after it. It runs inside arrange and on scrolls, so it must run no user code.
    virtual void placeContent(Rect contentBox) { BoxLayout::arrange(contentBox); }
    // True (default): an offset change moves the placed children (translateChildren). False:
    // every offset change, whatever made it (wheel, keys, a fling, a thumb drag, a reveal,
    // setScrollOffset's layout), places the content again at once with placeContent.
    virtual bool translatesOnScroll() const { return true; }
    // The offset the next arrange starts from: a pending setScrollOffset request, else
    // scrollOffset().
    Vec2 pendingScrollOffset() const { return pendingOffset_ ? *pendingOffset_ : offset_; }
    // For a subclass's arrange, before it calls ScrollArea::arrange: the offset that arrange
    // applies (clamped there against the content it measures), as a setScrollOffset request
    // would, but placing nothing now. A scrollToChild request still wins inside the arrange.
    void setArrangeOffset(Vec2 offset);
    // Called by every user scroll (wheel, keys, a touch pan, a thumb drag or track click, a
    // reveal, autoScroll) as it drops this area's pending requests, before the offset moves: a
    // subclass drops its own pending scroll requests (an item view's scrollToIndex). It must run
    // no user code.
    virtual void userScrolled() {}
    // Called by setScrollOffset (through any reference) before it stores its request: a subclass
    // drops state the explicit offset replaces (TextEdit's scroll anchor). It must run no user
    // code.
    virtual void offsetRequested() {}
    // A scroll by input or a reveal: stops a fling, drops pending setScrollOffset and
    // scrollToChild requests (userScrolled), then moves to v (clamped). Returns whether the
    // offset changed. Runs no user code (scrolled follows after the layout pass).
    bool userScroll(Vec2 v);

private:
    // The gesture arena: rule 6's forgetTouch (gesture.hpp) and the built-in pan's turn.
    friend class detail::GestureArena;
    struct Bar {
        Rect track, thumb;
        float range = 0;  // content - viewport
    };
    struct Touch {
        PointerType type;
        std::uint64_t id;
        Vec2 start;        // the Down position
        Vec2 startOffset;  // the offset at the Down
    };
    // The bar of one axis (0 horizontal, 1 vertical); false when that axis does not overflow.
    bool bar(int axis, Bar& out) const;
    Vec2 clampOffset(Vec2 v) const;
    // Sets the offset (clamped), moves the children when laid out (translating them, or placing
    // them again and asking for layout), and asks for the scrolled signal. Returns whether it
    // changed.
    bool applyOffset(Vec2 v);
    // Lays the children out in the content box at the current offset; bounds stay the viewport.
    void placeChildren();
    // The offset that reveals r (window layout units) in the viewport.
    Vec2 revealOffset(Rect r) const;
    bool contains(const Widget& w) const;
    bool handlePointer(const PointerEvent& p);
    bool handleKey(const KeyEvent& k);
    // Arrows and the D-pad while this widget is the focused one.
    bool lineScroll(Key key, bool plain);
    static bool hasFocusableDescendant(const Widget& w);
    // The PageUp/PageDown and track-click step along an axis.
    float pageAmount(int axis) const;
    // Drops a touch track (a pan by a nested ScrollArea ended).
    void forgetTouch(PointerType type, std::uint64_t id);
    // Whether this Move (p in this widget's frame) starts a touch pan: a tracked touch, no pan
    // or thumb drag running, past touchSlop along an axis that can scroll. No side effect: the
    // pan's own test (handlePointer), and the gesture arena's turn for it (gesture.hpp, rule 7).
    bool panWouldStart(const PointerEvent& p) const;
    void clearRequest();
    void startFling(Vec2 velocity);
    void flingStep();
    void armFling();

    bool horizontal_ = false, vertical_ = true;
    Vec2 offset_{};
    Vec2 emitted_{};      // the offset scrolled last reported
    Size content_{};
    bool arranged_ = false;
    KeyboardScroll keyboardScroll_ = KeyboardScroll::Auto;
    bool overflows_ = false;  // computed in arrange
    std::optional<Vec2> pendingOffset_;  // setScrollOffset's request, unclamped
    Widget* request_ = nullptr;  // scrollToChild's pending descendant
    ScopedConnection requestGone_;
    std::vector<Touch> touches_;
    // The touch pointer panning, if any.
    bool panning_ = false;
    PointerType panType_ = PointerType::Touch;
    std::uint64_t panId_ = 0;
    // The pointer dragging a thumb, if any.
    int dragAxis_ = -1;
    PointerType dragType_ = PointerType::Mouse;
    std::uint64_t dragId_ = 0;
    float dragStart_ = 0, dragStartOffset_ = 0;
    // Kinetic scrolling: finger samples of the current touch, the fling's state.
    struct Sample {
        double t;
        Vec2 pos;
    };
    std::vector<Sample> samples_;
    TimerId flingTimer_{};
    bool flingActive_ = false;
    Context* flingCtx_ = nullptr;
    Vec2 flingVelocity_{};
    double flingLast_ = 0;
};

}  // namespace wb
