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

#include "widgetbox/easing.hpp"
#include "widgetbox/event.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/gesture_settings.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

/// @addtogroup widgets
/// @{

class Context;
enum class TimerId : std::uint64_t;
namespace detail {
class GestureArena;
struct ScrollMotionHook;
struct VelocityTracker;
}

/// When a ScrollArea is a keyboard-focusable viewport.
enum class KeyboardScroll { Auto, Always, Never };

/// Whether a ScrollArea keeps room beside its content for the scrollbars (ScrollArea::
/// setScrollbarGutter). The room is ScrollArea::kGutterSize (10 layout units) off the content's
/// width for the vertical bar, and off its height for the horizontal one.
enum class ScrollbarGutter : std::uint8_t {
    Overlay,  ///< no room: the bars are drawn over the content (the default)
    Auto,     ///< room on a scrolling axis only while its content overflows
    /// room on every scrolling axis, always, so nothing shifts when content starts to overflow
    Stable,
    /// as Stable, and the same room on the opposite edge too (the side where the layout starts for the
    /// vertical bar, the top for the horizontal one), so the content stays centred: CSS's
    /// `scrollbar-gutter: stable both-edges`. The bar sits in the trailing room.
    StableBothEdges,
};

/// How ScrollArea::scrollTo, and the reveals and keys that smooth scrolling animates
/// (ScrollArea::setSmoothScrolling), move to their offset: over `seconds` of the area's animation
/// time (Widget::effectiveTimeScale), eased by `ease`. A `seconds` that is not positive and
/// finite jumps at once.
struct ScrollAnimation {
    /// The duration in seconds of animation time (default 0.25).
    float seconds = 0.25f;
    /// The curve (default Ease::OutCubic).
    Easing ease = Ease::OutCubic;
};

/// A scrolling viewport. Its children are laid out as a Column (setSpacing) in a content box as
/// wide and tall as their measure on each scrollable axis (at least the viewport), and as the
/// viewport on the others; "viewport" there is contentViewportSize(), less any scrollbar gutter.
/// They are moved by scrollOffset() toward the start and clipped to the bounds. Its measure is the content's
/// (plus a gutter's room), clamped to the available size, so it shrinks or stretches like any
/// child. It is hit-test visible. A refresh spinner turning in an area that is not drawn asks for no
/// frame and does not wake the app (ticksWhenHidden). typeName "ScrollArea", parts "thumb",
/// "track" (the bar's track, drawn under the thumb while the bar shows; transparent by default)
/// and "refresh" (the pull-to-refresh indicator, below).
///
/// Across, everything counts from the side where the layout starts (Widget::layoutDirection): the
/// left, or the right in a right-to-left layout. scrollOffset().x == 0 shows the content's start
/// there, a growing offset shows what follows, and overscroll() is negative past the start. In a
/// right-to-left layout the vertical bar, with its gutter, is at the left and the horizontal bar's
/// thumb starts at the right. Wheel, fingers, bars, arrow keys and D-pad go the way they point in
/// both layouts. A resize and a change of the direction keep the offset, and so the start edge.
///
/// Input (only along the scrollable axes, see setDirections):
/// - Wheel: kWheelStep units per notch. The event is consumed only when the offset changed, so a
///   wheel at the limit bubbles to an outer ScrollArea.
/// - Touch: a touch Down that bubbles here starts tracking. A Move that bubbles here (no child
///   consumed it) and lies more than kTouchSlop from that Down along a scrollable axis takes the
///   pointer's capture: the child that had it gets Cancel and never clicks. From then on the
///   content follows the finger 1:1 from the Down position. A child that consumes the Down or the
///   Moves (a Slider dragging) keeps its gesture: nothing pans. When a pan ends, the enclosing
///   ScrollAreas forget that finger too. A finger that comes down on a disabled widget pans too
///   (and the wheel over one scrolls), and nothing else hears of it until it lifts: a subclass's
///   handleEvent gets that finger's events only from the Move that starts the pan, and none when no
///   pan starts.
/// - Mouse and pen never drag the content. The scrollbars are drawn over the content on each
///   overflowing axis (6 thick, inset 2, the thumb at least 24 long and
///   max(24, viewport * viewport / content)), or in the room a gutter keeps beside it
///   (setScrollbarGutter; "viewport" there is contentViewportSize()). For the mouse and pen they
///   are controls: a press there belongs to the ScrollArea, even over a child. Pressing the thumb
///   drags it, moving the content proportionally; pressing the track beside it pages toward the
///   press. For touch they are indicators only: a finger there reaches the child underneath, and
///   pans as anywhere else.
/// - A page is the (content) viewport minus 16, or half of it when that is more.
/// - Keys that bubble here unhandled: PageUp/PageDown move by a page, Home/End
///   jump to the ends (the vertical axis when it scrolls, else the horizontal one). Consumed
///   only when the offset changed.
/// - Focus moved by keyboard or gamepad calls Widget::scrollIntoView, which reveals the focused
///   widget here: the least scroll that brings its rect inside the viewport, aligning its top
///   (starting) edge when it is larger than the viewport.
///
/// - Keyboard scrolling (setKeyboardScroll): under Auto a ScrollArea is focusable, so a Tab stop
///   and focused by a mouse or pen press that reaches it, when at its last arrange a scrolling
///   axis overflowed (as of the last arrange) and no visible, enabled descendant is focusable
///   (checked when focus is asked, so enabling a Button takes the area out of the Tab order at
///   once; a nested ScrollArea that is itself focusable counts as a focusable descendant). While it is itself the focused widget, the
///   arrows and the gamepad D-pad scroll by kLineStep along the scrolling axes, consumed only when
///   the offset changed. Arrows bubbling from a focused descendant are left to spatial
///   navigation. Only unmodified keys scroll. A ScrollArea that stops qualifying keeps focus until focus moves elsewhere.
/// - Overscroll (overscrollStyle(): the style's overscroll, Platform reading
///   GestureSettings::overscroll; a bare Context's is Off): only a touch pan, and a fling reaching
///   an edge, go past the content's end, and only along an axis that scrolls and overflows. The
///   offset stays clamped; the excess is overscroll(), in signed layout units (negative past the
///   start, positive past the end). A finger excess x past the edge on an axis of viewport extent
///   d gives o = (1 - 1 / (x * kOverscrollResistance / d + 1)) * d (UIKit's rubber band), |o| at
///   most kOverscrollMaxFraction * d. Released, o springs back to 0 on the fling's timer, critically
///   damped: o(t) = (o0 + (v0 + w * o0) * t) * e^(-w * t), w = kOverscrollSpring; a release
///   starts it from rest (v0 = 0: an overscrolled axis does not fling), a fling reaching the edge
///   hands it its velocity (from o0 = 0). It ends (o = 0) once |o| < kOverscrollRest and the
///   speed is below kFlingStopSpeed. A touch Down that reaches the area catches it where it is,
///   and a pan then continues from the excess that gives it. Bounce places the content shifted by
///   overscroll() (so hit-testing follows); Stretch leaves the bounds alone and scales the
///   children's paint along the axis about the pulled edge by 1 + kStretchRatio * |o| / d
///   (childrenPaintTransform; hit-testing ignores it). Wheel, keys, thumb drags, autoScroll,
///   reveals, scrollToChild, setScrollOffset and stopFling never overscroll and snap a live
///   overscroll to 0. An overscroll alone never emits scrolled (the offset did not change).
/// - Kinetic scrolling: a touch pan released faster than kFlingMinSpeed keeps scrolling, its
///   velocity (units/s) taken from the pan's Moves in the last kFlingSampleWindow seconds and
///   clamped to kFlingMaxSpeed, decaying as v0 * e^(-t / kFlingTimeConstant) (so it travels about
///   v0 * kFlingTimeConstant). A Context timer steps it every kFlingFrame, integrating over the
///   real elapsed time(), until the speed drops below kFlingStopSpeed or the content edge is
///   reached. A touch Down that reaches this ScrollArea, a wheel, a key, setScrollOffset,
///   scrollToChild, a reveal, hiding (the next step finds the area not visible) and destruction
///   stop it (so do disabling and a mouse or pen Down). While flinging, touch is claimed (claimsPointerAt) so the tap that stops a fling
///   reaches no child. Each step emits scrolled like any scroll.
/// - Animated scrolling (scrollTo, setSmoothScrolling): one motion owns the offset at a time. A
///   scrollTo animation, a fling and the overscroll spring each stop the others when they start,
///   and the same things that stop a fling stop the animation (it keeps the offset it reached).
/// - Pull to refresh (setPullToRefresh, off by default): on an area that scrolls vertically, a
///   touch pan down at the top (content shorter than the viewport included) opens the room above
///   the content instead of overscrolling there: the content follows the finger 1:1 up to
///   kRefreshPull layout units, then past it on the rubber band (under Overscroll::Off it stops
///   at kRefreshPull). Letting go with the finger kRefreshPull or more past the top emits
///   refreshRequested once (none while refreshing()) and holds the room kRefreshPull tall, the
///   content shifted down by it, until endRefresh(); a shorter pull closes. Opening to the hold
///   and closing spring as an overscroll does (on the fling's timer, the same spring), and are
///   instant where the overscroll would be Off (the style, reduced motion, no Context). The room
///   shows part "refresh": a box kRefreshIndicatorSize square, centred across the content
///   viewport and kRefreshPull / 2 above the content's top edge (so it slides in with the pull),
///   its background or skin drawn as the part's box and a spinner (an arc in its foreground, as
///   wide as its borderWidth or 2.5 when that is 0) as its mark; the arc grows with the pull
///   and turns while refreshing on the area's animation time. Wheel, mouse and pen never pull. A
///   scroll that moves the offset (wheel, keys, setScrollOffset, a reveal, a pan going on into
///   the content) closes the room at once; refreshing() stays true until endRefresh().
///
/// Hover follows content moved by any scroll at the next update (as for any layout change).
///
/// Cost: once laid out, a scroll by input, a reveal or scrollToChild moves the children by the
/// offset change (Widget::translateChildren) without measuring or arranging them, and the window
/// is not laid out again. An open popup anchored inside makes it lay out instead, so the popup
/// follows its anchor. A subclass whose translatesOnScroll() is false has its content placed
/// again at once (placeContent) on every offset change instead, still without a layout pass.
///
/// Subclasses with virtual content (an item view) override the protected content hooks:
/// measureContent sizes the content, placeContent places it in the content box, and
/// translatesOnScroll chooses between moving the placed children and placing them again.
class ScrollArea : public BoxLayout {
public:
    static constexpr float kWheelStep = 48;
    static constexpr float kTouchSlop = 8;
    static constexpr float kBarThickness = 6;
    static constexpr float kBarInset = 2;
    /// The room a scrollbar gutter keeps for one bar (ScrollbarGutter): the bar and its inset on
    /// both sides, 10 layout units.
    static constexpr float kGutterSize = kBarThickness + 2 * kBarInset;
    static constexpr float kMinThumb = 24;
    static constexpr float kPageMargin = 16;
    static constexpr float kLineStep = 40;
    static constexpr float kFlingMinSpeed = 120, kFlingStopSpeed = 10, kFlingMaxSpeed = 8000;
    static constexpr double kFlingTimeConstant = 0.325, kFlingFrame = 1.0 / 60,
                            kFlingSampleWindow = 0.1;
    static constexpr float kAutoScrollMargin = 24, kAutoScrollMaxSpeed = 1200;
    /// The auto-scroll steps' timer period, and the most time one step integrates (seconds).
    static constexpr double kAutoScrollFrame = 1.0 / 60, kAutoScrollMaxStep = 0.1;
    /// Overscroll (see above): the rubber band's resistance, the stretch's scale per extent, the
    /// rest threshold (layout units) and the largest |overscroll| per extent.
    static constexpr float kOverscrollResistance = 0.55f, kStretchRatio = 0.25f, kOverscrollRest = 0.5f,
                           kOverscrollMaxFraction = 0.5f;
    /// The spring's rate (per second, critically damped).
    static constexpr double kOverscrollSpring = 12;
    /// Pull to refresh (see above): how far past the top, in layout units, the finger must pull
    /// for a refresh, and the height of the room held open while refreshing.
    static constexpr float kRefreshPull = 64.f;
    /// The side of the "refresh" part's square, in layout units.
    static constexpr float kRefreshIndicatorSize = 32.f;

    ScrollArea();
    ~ScrollArea() override;

    /// Whether a kinetic fling, or an overscroll springing back, is running. stopFling ends it,
    /// keeping the offset (an overscroll snaps to 0); it ends a scrollTo animation too.
    bool flinging() const { return flingActive_; }
    void stopFling();

    /// Scrolls to `offset` (NaN and negative values count as 0) over anim.seconds of this area's
    /// animation time (its ticks, so Widget::setTimeScale scales it and 0 holds it), eased by
    /// anim.ease, from the offset it has now. The target is clamped against the content again on
    /// every frame, so content that shrinks or grows meanwhile is followed, and the last frame
    /// lands exactly on it. Each frame emits scrolled. A new scrollTo or animated reveal retargets
    /// it from where it is (by now, in an update that took long); setScrollOffset, a wheel, a key, a touch Down, a drag, a fling, a
    /// thumb drag, an instant reveal and stopFling stop it where it is. Hiding the area lands it
    /// on the target at once. It is instant (as setScrollOffset) when anim.seconds is not positive
    /// and finite, under Context::reducedMotion(), outside a Context and before the first layout.
    /// Like setScrollOffset it stops a fling, snaps an overscroll and drops pending reveals.
    /// A subclass that overrides tick() must call ScrollArea::tick for the animation to run.
    ScrollArea& scrollTo(Vec2 offset, ScrollAnimation anim);
    /// Whether a scrollTo animation, or one smooth scrolling started, is running.
    bool scrollAnimating() const { return anim_.has_value(); }
    /// Off by default. On: the app's reveals (scrollToChild, Widget::scrollIntoView,
    /// TextEdit::revealPosition, ItemView::scrollToIndex) and the PageUp, PageDown, Home and End
    /// keys animate with the default ScrollAnimation, as scrollTo does (and are instant where it
    /// would be). A page key pressed while one runs goes a page from its target. The reveals the
    /// toolkit makes on its own stay instant: a caret move, focus following Tab or the arrows, a
    /// selection moved by the arrow keys, a track click, keyboard avoidance and the
    /// accessibility scroll actions.
    ScrollArea& setSmoothScrolling(bool on);
    /// Whether setSmoothScrolling is on.
    bool smoothScrolling() const { return smooth_; }

    /// Off by default. On: a touch pull down at the top refreshes (see "Pull to refresh" above)
    /// and the accessibility action AccessAction::Refresh is offered while not refreshing().
    /// Turning it off closes the room at once and ends a refresh without emitting anything.
    ScrollArea& setPullToRefresh(bool on);
    /// Whether setPullToRefresh is on.
    bool pullToRefresh() const { return pullToRefresh_; }
    /// Whether a refresh is running: from the release (or accessibility action) that emitted
    /// refreshRequested until endRefresh() or setPullToRefresh(false).
    bool refreshing() const { return refreshing_; }
    /// Ends a refresh: refreshing() turns false and the held room springs closed (at once where
    /// the overscroll would be Off; a finger still pulling keeps it until it lets go). Does
    /// nothing when no refresh runs.
    void endRefresh();

    /// The overscroll past the content's ends, in signed layout units per axis: negative past the
    /// start, positive past the end; {0, 0} at rest. Never part of scrollOffset().
    Vec2 overscroll() const { return overscroll_; }
    /// The overscroll this area shows: style().overscroll, Platform resolved through the
    /// Context's GestureSettings (Off outside a Context, or when the settings say Platform).
    /// Off under Context::reducedMotion(), whatever the style says: a showing overscroll then
    /// settles in the fling's next step.
    Overscroll overscrollStyle() const;

    /// Scrolls toward a window point near the viewport's edge, for a drag held there (a marquee,
    /// drag and drop), called once per frame with the elapsed time. Along each scrolling axis,
    /// a point within kAutoScrollMargin of an edge (or past it) scrolls toward that edge by
    /// kAutoScrollMaxSpeed * dtSeconds * min(1, depth / kAutoScrollMargin), where depth is
    /// kAutoScrollMargin minus the point's distance inside that edge (kAutoScrollMargin past the
    /// edge). When both edges are that near (a viewport under twice the margin), the deeper one
    /// wins. Returns whether the offset changed (clamped to the content as of the last layout);
    /// a change is a user scroll: it stops a fling and drops pending setScrollOffset and
    /// scrollToChild requests. Non-finite input, a dt <= 0 or an area never laid out do nothing.
    /// Runs no user code (scrolled follows after the layout pass).
    bool autoScroll(Vec2 windowPoint, float dtSeconds);
    /// Whether a window point is within kAutoScrollMargin of the viewport's edge, or past it,
    /// along an axis this area scrolls (where autoScroll would move, short of the content's end).
    bool nearAutoScrollEdge(Vec2 windowPoint) const;

    /// Auto (default): focusable when it overflows with nothing focusable inside (as of the last
    /// arrange). Always / Never override.
    ScrollArea& setKeyboardScroll(KeyboardScroll mode);
    KeyboardScroll keyboardScroll() const { return keyboardScroll_; }
    bool focusable() const override;

    /// Which axes scroll (default: vertical only).
    ScrollArea& setDirections(bool horizontal, bool vertical);
    /// The gap between the children of its Column, in layout units.
    ScrollArea& setSpacing(float s) { spacing_ = s; invalidateLayout(); return *this; }
    bool scrollsHorizontally() const { return horizontal_; }
    bool scrollsVertically() const { return vertical_; }

    /// Layout units, inside [0, content - viewport] per axis (0 on an axis that does not scroll). x
    /// counts from the side where the layout starts: the left, or the right in a right-to-left layout.
    Vec2 scrollOffset() const { return offset_; }
    /// Applied at the next layout, clamped against the content as it is then (so content added
    /// in the same frame counts). Until then scrollOffset() shows it clamped against the last
    /// layout. NaN and negative values count as 0. A later scroll by input, a reveal or
    /// scrollToChild replaces the request.
    ScrollArea& setScrollOffset(Vec2 offset);
    /// As of the last layout.
    Size contentSize() const { return content_; }
    Size viewportSize() const { return Size{bounds().w, bounds().h}; }
    /// The viewport minus the room the gutter keeps for the scrollbars, as of the last layout
    /// (viewportSize() under ScrollbarGutter::Overlay). The content is laid out in it: its width
    /// (height) is the content box's on an axis that does not scroll, and its minimum on one that
    /// does; the scroll range is contentSize() minus it, and reveals place their target inside it.
    Size contentViewportSize() const;
    /// The content viewport as a rect in window layout units, as of the last layout: the bounds
    /// without the room of a gutter, contentViewportSize() large. The vertical bar's room is at the
    /// right, or at the left in a right-to-left layout, and under StableBothEdges at both sides. The
    /// content is placed from its top and from the side where the layout starts.
    Rect contentViewport() const;

    /// Room for the scrollbars beside the content (default Overlay: none, the bars are drawn over
    /// it). Auto decides once per layout: when the content overflows at the full viewport, it is
    /// measured and laid out again with room on each overflowing axis (an axis that fits only
    /// once the other bar's room is taken counts too), and that second pass stands, so the room
    /// never flips back within a layout. Lays out again.
    ScrollArea& setScrollbarGutter(ScrollbarGutter gutter);
    /// The gutter setScrollbarGutter set (default Overlay).
    ScrollbarGutter scrollbarGutter() const { return gutter_; }

    /// Reveals `descendant` (as scrollIntoView, in this ScrollArea only; animated under
    /// setSmoothScrolling, the request below then retargeting the animation): at once when it has been
    /// laid out, and again inside the next arrange of this ScrollArea, after the children are
    /// placed, so that a child never laid out yet (a list in a popup about to open) shows in the
    /// same layout pass. Any other scroll before that arrange cancels the request, and so does
    /// the descendant's destruction. Ignored when `descendant` is not inside this ScrollArea.
    /// `align` places it (RevealAlign). An arrange that leaves the viewport empty along an axis
    /// that scrolls keeps the request for the next arrange, so a reveal asked for before the
    /// window has a size is carried out once it has one.
    ScrollArea& scrollToChild(Widget& descendant, RevealAlign align = RevealAlign::Nearest);

    Size measure(Size available) override;
    void arrange(Rect r) override;
    bool handleEvent(const Event& e) override;
    /// Widget::setTooltip, returning this type for fluent chains.
    ScrollArea& setTooltip(std::string text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    ScrollArea& setTooltip(RichText text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    ScrollArea& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }
    std::string_view typeName() const override { return "ScrollArea"; }
    Role role() const override { return Role::ScrollArea; }

    /// Connects fn to scrolled.
    ScrollArea& onScrolled(std::function<void(Vec2)> fn) {
        scrolled.connect(std::move(fn));
        return *this;
    }

    /// Emitted with the new offset after the layout pass that applies a change, whatever made it
    /// (input, setScrollOffset, a reveal, or a re-clamp when the content shrinks). Never emitted
    /// in the middle of an arrange.
    Signal<Vec2> scrolled;
    /// Emitted once per refresh, from the touch release past kRefreshPull or the accessibility
    /// action Refresh that starts it (refreshing() already true), never while one runs. Call
    /// endRefresh() when the refreshed content is in place. A slot may destroy the area.
    Signal<> refreshRequested;

protected:
    bool clipsChildren() const override { return true; }
    /// The overscroll stretch (Overscroll::Stretch while overscroll() is not {0, 0}).
    std::optional<Affine2> childrenPaintTransform() const override;
    /// The offset the content is placed at: scrollOffset(), plus overscroll() under
    /// Overscroll::Bounce, less the pull-to-refresh room's height on y. Its x counts from the right in a
    /// right-to-left layout, so a subclass that places its content (translatesOnScroll() false) or maps
    /// points to it takes the place from contentBox(), which is right in both.
    Vec2 placementOffset() const;
    /// Where the content stands now, in window layout units, contentSize() large: the content viewport
    /// (contentViewport) moved by placementOffset(), overscroll and the pull-to-refresh room included.
    /// Left to right its left edge is the content viewport's less placementOffset().x; in a
    /// right-to-left layout its right edge is the content viewport's plus placementOffset().x. A
    /// subclass places its content, and turns points into places in it, by this box.
    Rect contentBox() const;
    /// Whether the last arrange laid the content out from the right. Input that comes between a change
    /// of the direction and the next layout still goes by what shows.
    bool fromRight() const;
    std::span<const std::string_view> styleParts() const override;
    void paintOverChildren(Painter& p) override;
    bool claimsPointerAt(Vec2 p, PointerType type) const override;
    /// Scrolls the least that shows windowRect, as a user scroll (userScroll). Does nothing
    /// before the first arrange.
    bool reveal(Rect windowRect) override;
    /// Scrolls so that windowRect shows, placed by `align`, as a user scroll. Nearest goes through
    /// reveal(), so a subclass that overrides only reveal() still gets every Nearest reveal
    /// (scrollIntoView, focus moves); the other aligns are placed here.
    bool revealRect(Rect windowRect, RevealAlign align) override;
    void afterLayout() override;
    /// Steps a scrollTo animation and turns the refresh spinner, then runs Widget::tick (the
    /// onTick handler). A subclass that overrides tick() calls this one.
    bool tick(float dt) override;
    /// False while there is only the refresh spinner to turn; true while a scrollTo runs (it lands at
    /// once when the area is hidden) and while an onTick handler is set. A subclass whose tick()
    /// has work of its own that must go on while the area is not drawn overrides it.
    bool ticksWhenHidden() const override;
    void captureDropped(PointerType type, std::uint64_t pointerId) override;
    /// Widget's description (its role() mapped, so subclasses keep theirs), without Activate,
    /// plus ScrollForward and ScrollBackward while it can scroll that way along its main axis
    /// (vertical when it scrolls vertically). They scroll one page, as PageDown and PageUp do.
    /// Plus Refresh while pullToRefresh() is on, not refreshing() and enabled: it starts a
    /// refresh as a release past kRefreshPull does (refreshRequested; the room opens to its
    /// hold when the area is at its top).
    void describeAccessibility(AccessInfo& out) const override;
    bool performAccessibilityAction(AccessAction action, const AccessArgs& args) override;
    /// The content's size for `available` (infinite along the scrolling axes). measure and
    /// arrange use it; the content box is at least the viewport. Default: the Column's measure.
    /// It runs inside measure and arrange, so it must run no user code.
    virtual Size measureContent(Size available) { return BoxLayout::measure(available); }
    /// Places the content in contentBox (window layout units: contentBox() now). A right-to-left
    /// layout is worked out inside that box: the box itself has its place already. Default: the
    /// Column's arrange. The viewport bounds are restored after it. It runs inside arrange and on
    /// scrolls, so it must run no user code.
    virtual void placeContent(Rect contentBox) { BoxLayout::arrange(contentBox); }
    /// True (default): an offset change moves the placed children (translateChildren). False:
    /// every offset change, whatever made it (wheel, keys, a fling, a thumb drag, a reveal,
    /// setScrollOffset's layout), places the content again at once with placeContent.
    virtual bool translatesOnScroll() const { return true; }
    /// The offset the next arrange starts from: a pending setScrollOffset request, else
    /// scrollOffset().
    Vec2 pendingScrollOffset() const { return pendingOffset_ ? *pendingOffset_ : offset_; }
    /// The content viewport (contentViewportSize) an arrange at `viewport` would decide, for a
    /// subclass's arrange that needs it before calling ScrollArea::arrange. Only under Auto does
    /// it measure the content (measureContent, once or twice); it runs no user code of its own
    /// (a subclass's measureContent may: GridView's runs its minimum-width and height functions).
    Size contentViewportFor(Size viewport);
    /// The content viewport rect (contentViewport) an arrange at `r` would decide, as
    /// contentViewportFor does for its size.
    Rect contentViewportIn(Rect r);
    /// The room Stable or StableBothEdges keeps on each scrolling axis (x: beside the content for
    /// the vertical bar; y: below it for the horizontal one; both edges' together); none under
    /// Overlay or Auto, whose room depends on the content.
    Vec2 stableRoom() const;
    /// For a subclass's arrange, before it calls ScrollArea::arrange: the offset that arrange
    /// applies (clamped there against the content it measures), as a setScrollOffset request
    /// would, but placing nothing now. A scrollToChild request still wins inside the arrange.
    /// A running scroll animation is moved by the same change, so it keeps heading for the same
    /// content (a reflow that keeps the first visible row).
    void setArrangeOffset(Vec2 offset);
    /// setArrangeOffset for content that moved by `by` under the viewport (rows above the first
    /// visible one grew): a touch pan and a thumb drag in progress go on from there too.
    void shiftArrangeOffset(Vec2 offset, Vec2 by);
    /// Whether a setScrollOffset (or setArrangeOffset) waits for the next arrange.
    bool offsetPending() const { return pendingOffset_.has_value(); }
    /// For a subclass's arrange that places a reveal, before it calls ScrollArea::arrange: the
    /// reveal's offset. That arrange animates to it (retargeting a running animation) when smooth
    /// scrolling is on and an animation may run (as scrollTo, with the default ScrollAnimation;
    /// the area laid out before), and else applies it as setArrangeOffset does. Runs no user code.
    void setArrangeReveal(Vec2 offset);
    /// Stops a scroll animation where it is, for a subclass's instant reveal (a caret move) that
    /// must win over it. Runs no user code.
    void stopScrollAnimation() { anim_.reset(); }
    /// Called by every user scroll (wheel, keys, a touch pan, a thumb drag or track click, a
    /// reveal, autoScroll) as it drops this area's pending requests, before the offset moves: a
    /// subclass drops its own pending scroll requests (an item view's scrollToIndex). It must run
    /// no user code.
    virtual void userScrolled() {}
    /// Called by setScrollOffset (through any reference) before it stores its request: a subclass
    /// drops state the explicit offset replaces (TextEdit's scroll anchor). It must run no user
    /// code.
    virtual void offsetRequested() {}
    /// Called by setScrollOffset (through any reference), after offsetRequested(): a subclass
    /// drops its pending reveals, which the app's explicit offset replaces (an item view's
    /// scrollToIndex, TextEdit::revealPosition). requestOffset() does not call it. It must run no
    /// user code.
    virtual void dropPendingReveals() {}
    /// setScrollOffset for the library's own scrolls (following a log's tail, putting back an
    /// offset after the on-screen keyboard closes): the same request, except that pending reveals
    /// are kept (dropPendingReveals is not called).
    void requestOffset(Vec2 offset);
    /// A scroll by input or a reveal: stops a fling, drops pending setScrollOffset and
    /// scrollToChild requests (userScrolled), then moves to v (clamped). Returns whether the
    /// offset changed. Runs no user code (scrolled follows after the layout pass).
    bool userScroll(Vec2 v);

private:
    // The gesture arena: rule 6's forgetTouch (gesture.hpp) and the built-in pan's turn.
    /// @cond WB_INTERNAL
    friend class detail::GestureArena;
    friend struct detail::ScrollMotionHook;  // whether it moves, and the pan's finger
    friend class ItemView;  // rows measured while something scrolls (the three below)
    /// @endcond
    friend class Window;  // keyboard avoidance reveals the focused input area through reveal()
    /// Whether an Auto gutter keeps the vertical bar's room at this viewport size although the
    /// content fits without it: content that gets shorter in the narrower room would otherwise
    /// give the room up and take it again in turn. Runs no user code.
    virtual bool keepsGutterRoom(Size /*viewport*/) const { return false; }
    /// That pointer's press is over, or another's now: nothing may come of it any more (an item
    /// view's tap or row drag, a text editor's drag). Runs no user code.
    virtual void forgetPress(PointerType /*type*/, std::uint64_t /*id*/) {}
    /// Whether a part that lies over the content keeps a finger on `inside`, a descendant, from
    /// scrolling this area and those around it (a text editor's find bar). Runs no user code.
    virtual bool keepsFingerFrom(const Widget& /*inside*/) const { return false; }
    /// After an arrange, for content whose length changes as it scrolls: when it did (or
    /// `changed`), a drag of the vertical thumb goes on from the offset now. What is left to
    /// scroll each way is spread over what is left of the track, so that a pointer at rest scrolls
    /// nothing and one at either end of the track is at that end of the content.
    void rebaseThumbDrag(bool changed);
    struct Bar;
    /// The offset for a vertical thumb drag's pointer at `at`, after a rebaseThumbDrag.
    float rebasedDragOffset(float at, const Bar& b) const;
    /// The end a live drag of the vertical thumb has reached: -1 the start, 1 the end, else 0.
    int thumbDragEnd() const;
    /// Called when a scroll animation has run out (not when something stopped it). Runs no user
    /// code.
    virtual void scrollAnimationRanOut() {}
    /// Bends a running scroll animation toward `target`: it goes on from where it is now, and
    /// lands there at the time it would have.
    void bendScrollAnimation(Vec2 target);
    /// A movement in the window as a change of the offset's direction, or the other way round: x
    /// negated when fromRight().
    Vec2 turned(Vec2 move) const;
    /// In an arrange that changes fromRight(), before it does: a pan and a drag of the horizontal
    /// thumb go on from the offset and the pointer's place now.
    void turnGestures();
    struct Bar {
        Rect track, thumb;
        float range = 0;  ///< content - viewport
    };
    struct Touch {
        PointerType type;
        std::uint64_t id;
        Vec2 start;        ///< the Down position
        Vec2 startOffset;  ///< the offset at the Down, plus the finger excess of a caught overscroll
    };
    /// The room kept for the bars at a viewport size, and the content measured with it.
    struct Fit {
        /// x: the width kept for the vertical bar; y: the height kept for the horizontal one
        Vec2 room;
        Size content;  ///< measureContent in the viewport minus the room
    };
    Fit fit(Size viewport);
    /// The bar of one axis (0 horizontal, 1 vertical); false when that axis does not overflow.
    bool bar(int axis, Bar& out) const;
    Vec2 clampOffset(Vec2 v) const;
    /// Sets the offset (clamped), snapping a live overscroll to 0, moves the children when laid
    /// out (translating them, or placing them again and asking for layout), and asks for the
    /// scrolled signal. Returns whether the offset changed.
    bool applyOffset(Vec2 v);
    /// As applyOffset, with the overscroll set to `over` (sanitised: 0 on an axis that cannot
    /// overscroll, capped). The children move by the change of placementOffset(); a change of the
    /// overscroll alone asks for a redraw, not for scrolled.
    bool moveOffset(Vec2 v, Vec2 over);
    /// Whether this axis (0 horizontal, 1 vertical) scrolls and overflows, laid out.
    bool overscrolls(int axis) const;
    /// An overscroll made valid for the current content: finite, 0 where the axis cannot
    /// overscroll or the style is Off, capped at kOverscrollMaxFraction of the extent.
    Vec2 sanitizeOverscroll(Vec2 o) const;
    /// Releases a held overscroll: the spring starts from rest, unless a fling or spring runs or
    /// a pan holds it.
    void releaseOverscroll();
    /// Lays the children out in the content box at the current offset; bounds stay the viewport.
    void placeChildren();
    /// The offset that reveals r (window layout units) in the viewport, placed by `align`.
    Vec2 revealOffset(Rect r, RevealAlign align) const;
    /// Whether the viewport has a length along every axis that scrolls (a reveal can be placed).
    bool viewportUsable() const;
    /// Scrolls so that windowRect shows, placed by `align`, as a user scroll (reveal and
    /// revealRect).
    bool revealAt(Rect windowRect, RevealAlign align);
    bool contains(const Widget& w) const;
    bool handlePointer(const PointerEvent& p);
    bool handleKey(const KeyEvent& k);
    /// Arrows and the D-pad while this widget is the focused one.
    bool lineScroll(Key key, bool plain);
    static bool hasFocusableDescendant(const Widget& w);
    /// The PageUp/PageDown and track-click step along an axis.
    float pageAmount(int axis) const;
    /// The axis PageUp/PageDown scroll (1 vertical, 0 horizontal, -1 none).
    int pageAxis() const { return vertical_ ? 1 : horizontal_ ? 0 : -1; }
    /// The offset one page forward (dir 1) or back (-1) along pageAxis() (which must be >= 0).
    Vec2 pageOffset(int dir) const;
    /// Drops a touch track (a pan by a nested ScrollArea ended).
    void forgetTouch(PointerType type, std::uint64_t id);
    /// Whether this Move (p in this widget's frame) starts a touch pan: a tracked touch, no pan
    /// or thumb drag running, past touchSlop along an axis that can scroll. No side effect: the
    /// pan's own test (handlePointer), and the gesture arena's turn for it (gesture.hpp, rule 7).
    bool panWouldStart(const PointerEvent& p) const;
    void clearRequest();
    /// Whether an animation may run now: in a Context without reduced motion, laid out.
    bool mayAnimate() const;
    /// Whether this reveal or key animates: smoothScrolling() and mayAnimate().
    bool smoothNow() const { return smooth_ && mayAnimate(); }
    /// Starts (or retargets) the animation toward `target` (cleaned, clamped every frame) from
    /// `from` (scrolledTo(), read before the old animation is dropped); a running one already heading
    /// there keeps going. Returns whether the offset will change. No user code.
    bool animateTo(Vec2 target, ScrollAnimation anim, Vec2 from);
    /// Where a running animation is by now, in an update that took long; else the offset. No user code.
    Vec2 scrolledTo();
    /// A user scroll's drops (userScroll's, without moving), then animateTo with the default
    /// ScrollAnimation.
    bool userAnimate(Vec2 target);
    void startFling(Vec2 velocity);
    void flingStep();
    void armFling();
    /// Cancels the fling's timer and its velocities, keeping the offset and the overscroll.
    void stopMotion();
    /// As moveOffset, with the pull-to-refresh room set to `pull` (>= 0, 0 when pull-to-refresh
    /// is off); the children move by the change of placementOffset().
    bool moveContent(Vec2 v, Vec2 over, float pull);
    /// The content's shift for a finger `excess` (>= 0) past the top: 1:1 up to kRefreshPull,
    /// then the rubber band (capped as an overscroll), or kRefreshPull under Overscroll::Off.
    float pullFor(float excess) const;
    /// pullFor's inverse: the finger excess that gives the room `pull`.
    float excessFor(float pull) const;
    /// Where the room settles: kRefreshPull while refreshing (unless a scroll closed it), else 0.
    float pullTarget() const { return refreshing_ && !pullClosed_ ? kRefreshPull : 0.f; }
    /// Starts a refresh (refreshing, the room opening to its hold). No user code: the caller
    /// emits refreshRequested afterwards.
    void startRefresh();
    /// Turns the refresh spinner by `dt` seconds. Returns whether it turns.
    bool turnSpinner(float dt);
    /// The room jumps to pullTarget() (no spring).
    void settlePull();
    /// Paints part "refresh" in the room, when it is open.
    void paintRefresh(Painter& p);
    /// Tells the scroll-motion observers (scroll_motion_hook.hpp) when moving() changed since it
    /// was last told. Called after each step that can start or end a pan or a fling (never in
    /// the middle of one, so a pan handing over to its fling is no stop). No user code.
    void noteMotion();

    bool horizontal_ = false, vertical_ = true;
    Vec2 offset_{};
    Vec2 emitted_{};      ///< the offset scrolled last reported
    Size content_{};
    ScrollbarGutter gutter_ = ScrollbarGutter::Overlay;
    Vec2 room_{};  ///< the last arrange's Fit::room (both edges' under StableBothEdges)
    Vec2 lead_{};  ///< the last arrange's room on the leading edges (StableBothEdges: half of room_)
    bool fromRight_ = false;  ///< the last arrange's direction (fromRight())
    bool arranged_ = false;
    KeyboardScroll keyboardScroll_ = KeyboardScroll::Auto;
    bool overflows_ = false;  ///< computed in arrange
    std::optional<Vec2> pendingOffset_;  ///< setScrollOffset's request, unclamped
    Widget* request_ = nullptr;  ///< scrollToChild's pending descendant
    RevealAlign requestAlign_ = RevealAlign::Nearest;  ///< and where it goes
    bool requestAnimated_ = false;  ///< and whether it animates (smooth scrolling)
    std::optional<Vec2> arrangeReveal_;  ///< setArrangeReveal's offset, for the next arrange
    ScopedConnection requestGone_;
    std::vector<Touch> touches_;
    /// The touch pointer panning, if any.
    bool panning_ = false;
    /// The pan's capture was dropped (it ends at the finger's next event): no longer moving.
    bool panDropped_ = false;
    /// What the scroll-motion observers were last told (noteMotion).
    bool motionNoted_ = false;
    PointerType panType_ = PointerType::Touch;
    std::uint64_t panId_ = 0;
    Vec2 panAt_{};  ///< where the panning finger was last
    /// The pointer dragging a thumb, if any.
    int dragAxis_ = -1;
    PointerType dragType_ = PointerType::Mouse;
    std::uint64_t dragId_ = 0;
    float dragStart_ = 0, dragStartOffset_ = 0;
    float dragAt_ = 0;  ///< where the pointer was last
    /// The thumb's lengths before and after the pointer at the Down: that far from the track's
    /// ends the pointer has the thumb at them.
    float dragBefore_ = 0, dragAfter_ = 0;
    float dragRange_ = 0;       ///< what the content scrolled by as of the last rebaseThumbDrag
    bool dragRebased_ = false;  ///< the drag goes by rebasedDragOffset
    /// Kinetic scrolling: finger samples of the current touch, the fling's state (the timer
    /// steps the fling and the overscroll's spring alike).
    std::unique_ptr<detail::VelocityTracker> samples_;
    TimerId flingTimer_{};
    bool flingActive_ = false;
    Context* flingCtx_ = nullptr;
    Vec2 flingVelocity_{};
    double flingLast_ = 0;
    Vec2 overscroll_{};
    Vec2 springVelocity_{};  ///< d overscroll / dt, layout units per second
    /// The scrollTo animation: from the offset it started at to `to` (unclamped), `elapsed` of
    /// `seconds` animation time so far.
    struct Anim {
        Vec2 from, to;
        float seconds = 0, elapsed = 0;
        Easing ease;
    };
    std::optional<Anim> anim_;
    bool smooth_ = false;
    /// Pull to refresh: on, a refresh running, the room's height above the content, its spring's
    /// speed (layout units per second), the finger excess of the pan holding it (0 when none) and
    /// the spinner's turn (seconds of animation time). pullClosed_: a scroll into the content
    /// closed the room during this refresh, so it settles closed until a pull opens it again.
    bool pullToRefresh_ = false, refreshing_ = false, pullClosed_ = false;
    float pull_ = 0, pullVelocity_ = 0, pullExcess_ = 0;
    float spin_ = 0;
};

/// @}

}  // namespace wb
