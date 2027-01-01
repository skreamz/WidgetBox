// ScrollArea: clipping viewport, wheel chaining, touch pan, scrollbars and their gutter, reveal.
#include "widgetbox/scroll_area.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/transform.hpp"
#include "layout_detail.hpp"
#include "mirror.hpp"
#include "scroll_motion_hook.hpp"
#include "skin_paint.hpp"
#include "velocity.hpp"

namespace wb {

namespace {

constexpr float kInf = std::numeric_limits<float>::infinity();
// "track" was appended in 3d, "refresh" in batch 9: the indices of the earlier parts never
// change.
constexpr std::array<std::string_view, 3> kParts{"thumb", "track", "refresh"};
constexpr std::size_t kMaxTouches = 16;
constexpr float kGutterRoom = ScrollArea::kGutterSize;

float finiteOr0(float v) { return std::isfinite(v) ? v : 0.f; }
float axisOf(Vec2 v, int axis) { return axis ? v.y : v.x; }
void setAxis(Vec2& v, int axis, float x) { (axis ? v.y : v.x) = x; }

// The rubber band (UIKit's): the displacement for a finger excess x >= 0 past the edge of an
// axis of extent d > 0, and its inverse for 0 <= o < d.
float rubberBand(float x, float d) { return (1 - 1 / (x * ScrollArea::kOverscrollResistance / d + 1)) * d; }
float rubberBandInverse(float o, float d) { return o / (ScrollArea::kOverscrollResistance * (1 - o / d)); }

// A requested offset: NaN, infinite and negative values count as 0.
Vec2 cleanOffset(Vec2 v) {
    auto clean = [](float x) { return std::isfinite(x) && x > 0 ? x : 0.f; };
    return {clean(v.x), clean(v.y)};
}

// Whether w and every ancestor are visible, in a window.
bool visibleInWindow(const Widget& w) {
    if (!w.window()) return false;
    for (const Widget* x = &w; x; x = x->parent())
        if (!x->visible()) return false;
    return true;
}

}  // namespace

ScrollArea& ScrollArea::setDirections(bool horizontal, bool vertical) {
    horizontal_ = horizontal;
    vertical_ = vertical;
    offset_ = clampOffset(offset_);
    invalidateLayout();
    return *this;
}

ScrollArea& ScrollArea::setScrollbarGutter(ScrollbarGutter gutter) {
    if (gutter_ == gutter) return *this;
    gutter_ = gutter;
    invalidateLayout();
    return *this;
}

Size ScrollArea::contentViewportSize() const {
    const Rect b = bounds();
    return {std::max(b.w - room_.x, 0.f), std::max(b.h - room_.y, 0.f)};
}

Rect ScrollArea::contentViewport() const {
    const Rect b = bounds();
    const Size cv = contentViewportSize();
    // The last arrange's leading room (half the room under StableBothEdges), with its room.
    return detail::mirrorIf(fromRight(), b, {b.x + lead_.x, b.y + lead_.y, cv.w, cv.h});
}

bool ScrollArea::fromRight() const { return arranged_ ? fromRight_ : detail::rtl(*this); }

Vec2 ScrollArea::turned(Vec2 move) const { return fromRight() ? Vec2{-move.x, move.y} : move; }

Rect ScrollArea::contentViewportIn(Rect r) {
    const Size cv = contentViewportFor({r.w, r.h});
    const float w = std::max(finiteOr0(r.w), 0.f), h = std::max(finiteOr0(r.h), 0.f);
    const bool both = gutter_ == ScrollbarGutter::StableBothEdges;
    const float x = finiteOr0(r.x), y = finiteOr0(r.y);
    return detail::mirrorIf(detail::rtl(*this), {x, y, w, h},
                            {x + (both ? (w - cv.w) * 0.5f : 0.f), y + (both ? (h - cv.h) * 0.5f : 0.f), cv.w, cv.h});
}

// The viewport less the room (NaN and infinity kept: the measure's available size).
ScrollArea::Fit ScrollArea::fit(Size view) {
    auto measureWith = [&](Vec2 room) {
        auto less = [](float len, float r) { return r > 0 ? std::max(len - r, 0.f) : len; };
        return measureContent({horizontal_ ? kInf : less(view.w, room.x), vertical_ ? kInf : less(view.h, room.y)});
    };
    const Vec2 room = stableRoom();
    const Size m = measureWith(room);
    if (gutter_ != ScrollbarGutter::Auto) return {room, m};
    // Auto: room on each axis that overflows the full viewport, or that overflows once the other
    // axis's room is taken. The second pass, with that room, stands.
    bool v = vertical_ && (m.h > view.h || keepsGutterRoom(view)), h = horizontal_ && m.w > view.w;
    if (h && !v) v = vertical_ && m.h > view.h - kGutterRoom;
    else if (v && !h) h = horizontal_ && m.w > view.w - kGutterRoom;
    if (!v && !h) return {room, m};
    const Vec2 grown{v ? kGutterRoom : 0.f, h ? kGutterRoom : 0.f};
    return {grown, measureWith(grown)};
}

Vec2 ScrollArea::stableRoom() const {
    const float k = gutter_ == ScrollbarGutter::Stable ? kGutterRoom : gutter_ == ScrollbarGutter::StableBothEdges ? 2 * kGutterRoom : 0.f;
    return {vertical_ ? k : 0.f, horizontal_ ? k : 0.f};
}

Size ScrollArea::contentViewportFor(Size viewport) {
    const Size v{std::max(finiteOr0(viewport.w), 0.f), std::max(finiteOr0(viewport.h), 0.f)};
    const Vec2 room = gutter_ == ScrollbarGutter::Auto ? fit(v).room : stableRoom();
    return {std::max(v.w - room.x, 0.f), std::max(v.h - room.y, 0.f)};
}

ScrollArea::ScrollArea() : BoxLayout(true), samples_(std::make_unique<detail::VelocityTracker>()) {}

ScrollArea::~ScrollArea() { stopMotion(); }

void ScrollArea::stopMotion() {
    if (flingCtx_ && flingActive_) flingCtx_->cancelTimer(flingTimer_);
    flingTimer_ = TimerId{};
    flingActive_ = false;
    flingVelocity_ = {};
    springVelocity_ = {};
    pullVelocity_ = 0;
    anim_.reset();  // one motion owns the offset: whatever stops a fling stops a scrollTo
}

// --- Animated scrolling ----------------------------------------------------------------------

bool ScrollArea::mayAnimate() const {
    const Context* c = context();
    return c && !c->reducedMotion() && arranged_;
}

ScrollArea& ScrollArea::setSmoothScrolling(bool on) {
    smooth_ = on;
    return *this;
}

ScrollArea& ScrollArea::scrollTo(Vec2 offset, ScrollAnimation anim) {
    if (!(anim.seconds > 0) || !std::isfinite(anim.seconds) || !mayAnimate()) return setScrollOffset(offset);
    // setScrollOffset's drops, then the animation in place of the request.
    const Vec2 from = scrolledTo();
    offsetRequested();
    stopFling();  // a fling, a spring and a running animation; an overscroll snaps
    clearRequest();
    pendingOffset_.reset();
    dropPendingReveals();
    animateTo(offset, anim, from);
    return *this;
}

// Where the running animation is by now: the part of a slow update's time that came before this
// moment is its own. Only a place to start from: the offset moves, and scrolled is emitted, in the
// tick, once a frame, and not inside the setter that asks.
Vec2 ScrollArea::scrolledTo() {
    const float rest = takeRest();
    turnSpinner(rest);
    if (!anim_) return offset_;
    Anim& a = *anim_;
    a.elapsed += rest;
    return clampOffset(a.from + (clampOffset(a.to) - a.from) * a.ease(a.elapsed / a.seconds));
}

bool ScrollArea::animateTo(Vec2 target, ScrollAnimation anim, Vec2 from) {
    const Vec2 to = cleanOffset(target);
    if (anim_ && anim_->to == to) return clampOffset(to) != offset_;  // already heading there
    anim_.reset();
    if (clampOffset(to) == offset_) return false;
    anim_ = Anim{from, to, anim.seconds, 0.f, anim.ease};
    startTicking();  // the next update's animation step takes the first frame
    return true;
}

bool ScrollArea::userAnimate(Vec2 target) {
    const Vec2 from = scrolledTo();
    stopFling();
    clearRequest();
    pendingOffset_.reset();
    userScrolled();
    return animateTo(target, ScrollAnimation{}, from);
}

bool ScrollArea::ticksWhenHidden() const { return anim_.has_value() || hasTickHandler(); }

// The refresh spinner turns while its room shows (one turn a second), not under reduced motion.
bool ScrollArea::turnSpinner(float dt) {
    const Context* c = context();
    if (!refreshing_ || !(pull_ > 0) || !c || c->reducedMotion()) return false;
    if (std::isfinite(dt) && dt > 0) spin_ = std::fmod(spin_ + dt, 1.f);
    return true;
}

bool ScrollArea::tick(float dt) {
    const float due = dueOf(dt);
    turnSpinner(due);
    if (anim_) {
        Anim& a = *anim_;
        const Vec2 to = clampOffset(a.to);  // against the content as it is now
        const Context* c = context();
        // Hidden, or reduced motion turned on meanwhile: it lands at once.
        bool done = !c || c->reducedMotion() || !visibleInWindow(*this);
        if (!done) {
            if (std::isfinite(due) && due > 0) a.elapsed += due;
            done = !(a.elapsed < a.seconds);
        }
        if (done) {
            anim_.reset();
            applyOffset(to);
            scrollAnimationRanOut();
        } else {
            const float e = a.ease(a.elapsed / a.seconds);
            applyOffset(a.from + (to - a.from) * e);
        }
    }
    const bool more = Widget::tick(dt);  // the onTick handler (it may start another scrollTo)
    return anim_.has_value() || turnSpinner(0) || more;
}

void ScrollArea::stopFling() {
    stopMotion();
    if (overscroll_ != Vec2{}) moveOffset(offset_, {});
    settlePull();  // a room springing lands where it was heading
    noteMotion();
}

// --- Pull to refresh -------------------------------------------------------------------------

ScrollArea& ScrollArea::setPullToRefresh(bool on) {
    if (on == pullToRefresh_) return *this;
    pullToRefresh_ = on;
    notifyAccessibilityChanged();  // the Refresh action comes or goes
    if (!on) {
        // A refresh ends without a signal, and the room closes at once.
        refreshing_ = false;
        pullExcess_ = 0;
        pullVelocity_ = 0;
        if (pull_ != 0) moveContent(offset_, overscroll_, 0);
    }
    return *this;
}

void ScrollArea::endRefresh() {
    if (!refreshing_) return;
    refreshing_ = false;
    notifyAccessibilityChanged();  // Refresh is offered again
    releaseOverscroll();  // a finger still holding the room keeps it until it lets go
}

void ScrollArea::startRefresh() {
    refreshing_ = true;
    pullClosed_ = false;
    notifyAccessibilityChanged();  // Refresh is not offered while refreshing
    startTicking();  // the spinner
}

void ScrollArea::settlePull() {
    pullVelocity_ = 0;
    if (pull_ != pullTarget()) moveContent(offset_, overscroll_, pullTarget());
}

float ScrollArea::pullFor(float excess) const {
    if (!(excess > 0)) return 0;
    if (excess <= kRefreshPull) return excess;
    const float d = bounds().h;
    if (overscrollStyle() == Overscroll::Off || !(d > 0)) return kRefreshPull;
    return kRefreshPull + std::min(rubberBand(excess - kRefreshPull, d), kOverscrollMaxFraction * d);
}

float ScrollArea::excessFor(float pull) const {
    if (!(pull > 0)) return 0;
    if (pull <= kRefreshPull) return pull;
    const float d = bounds().h;
    if (overscrollStyle() == Overscroll::Off || !(d > 0)) return kRefreshPull;
    return kRefreshPull + rubberBandInverse(std::min(pull - kRefreshPull, kOverscrollMaxFraction * d), d);
}

void ScrollArea::noteMotion() {
    const bool now = detail::ScrollMotionHook::moving(*this);
    if (now == motionNoted_) return;
    motionNoted_ = now;
    if (Context* c = context()) detail::ScrollMotionHook::notify(*c, *this, now);
}

void detail::ScrollMotionHook::notifyScrolled(Context& c, ScrollArea& area) {
    auto& list = c.scrollObservers_;
    for (std::size_t i = 0; i < list.size(); ++i) list[i]->scrollMoved(area);
}

void detail::ScrollMotionHook::notify(Context& c, ScrollArea& area, bool moving) {
    // An observer may not change the list (scroll_motion_hook.hpp); the bound is only a guard.
    auto& list = c.scrollObservers_;
    for (std::size_t i = 0; i < list.size(); ++i) list[i]->scrollMotionChanged(area, moving);
}

void detail::ScrollMotionHook::add(Context& c, ScrollMotionObserver& o) {
    if (std::find(c.scrollObservers_.begin(), c.scrollObservers_.end(), &o) == c.scrollObservers_.end())
        c.scrollObservers_.push_back(&o);
}

void detail::ScrollMotionHook::remove(Context& c, ScrollMotionObserver& o) { std::erase(c.scrollObservers_, &o); }

bool detail::ScrollMotionHook::moving(const ScrollArea& a) { return (a.panning_ && !a.panDropped_) || a.flingActive_; }

bool detail::ScrollMotionHook::panningWith(const ScrollArea& a, PointerType type, std::uint64_t id) {
    return a.panning_ && !a.panDropped_ && a.panType_ == type && a.panId_ == id;
}

void detail::ScrollMotionHook::trackTouch(ScrollArea& a, const PointerEvent& e) {
    const std::optional<Vec2> local = a.mapFromWindow(e.pos);
    if (!local) return;
    PointerEvent here = e;
    here.pos = *local;
    a.handlePointer(here);
    a.noteMotion();
}

bool detail::ScrollMotionHook::keepsFingerFrom(const ScrollArea& area, const Widget& inside) {
    return area.keepsFingerFrom(inside);
}

bool detail::ScrollMotionHook::panWouldStart(const ScrollArea& a, const PointerEvent& e) {
    const std::optional<Vec2> local = a.mapFromWindow(e.pos);
    if (!local) return false;
    PointerEvent here = e;
    here.pos = *local;
    return a.panWouldStart(here);
}

Overscroll ScrollArea::overscrollStyle() const {
    if (context() && context()->reducedMotion()) return Overscroll::Off;
    Overscroll s = style().overscroll;
    if (s == Overscroll::Platform) s = context() ? context()->gestureSettings().overscroll : Overscroll::Off;
    return s == Overscroll::Platform ? Overscroll::Off : s;
}

bool ScrollArea::overscrolls(int axis) const {
    const Size cv = contentViewportSize();
    const float view = axis ? cv.h : cv.w;
    const float content = axis ? content_.h : content_.w;
    return arranged_ && (axis ? vertical_ : horizontal_) && view > 0 && content > view;
}

Vec2 ScrollArea::sanitizeOverscroll(Vec2 o) const {
    if (o == Vec2{}) return o;
    if (overscrollStyle() == Overscroll::Off) return {};
    for (int axis : {0, 1}) {
        const float x = axisOf(o, axis);
        const float cap = kOverscrollMaxFraction * (axis ? bounds().h : bounds().w);
        setAxis(o, axis, !std::isfinite(x) || !overscrolls(axis) ? 0.f : std::clamp(x, -cap, cap));
    }
    return o;
}

Vec2 ScrollArea::placementOffset() const {
    Vec2 o = offset_;
    if (overscroll_ != Vec2{} && overscrollStyle() == Overscroll::Bounce) o = o + overscroll_;
    o.y -= pull_;  // the pull-to-refresh room above the content
    return o;
}

Rect ScrollArea::contentBox() const {
    const Rect cv = contentViewport();
    const Vec2 at = placementOffset();
    // From the right it hangs by its right edge, where its start is.
    return {fromRight() ? cv.x + cv.w - content_.w + at.x : cv.x - at.x, cv.y - at.y, content_.w, content_.h};
}

std::optional<Affine2> ScrollArea::childrenPaintTransform() const {
    if (overscroll_ == Vec2{} || overscrollStyle() != Overscroll::Stretch) return std::nullopt;
    const Rect b = bounds();
    Affine2 m{};
    // A scale about the pulled edge: x' = edge + s * (x - edge).
    if (overscroll_.x != 0 && b.w > 0) {
        m.a = 1 + kStretchRatio * std::abs(overscroll_.x) / b.w;
        m.tx = ((overscroll_.x < 0) != fromRight() ? b.x : b.x + b.w) * (1 - m.a);
    }
    if (overscroll_.y != 0 && b.h > 0) {
        m.d = 1 + kStretchRatio * std::abs(overscroll_.y) / b.h;
        m.ty = (overscroll_.y < 0 ? b.y : b.y + b.h) * (1 - m.d);
    }
    if (m.isIdentity()) return std::nullopt;
    return m;
}

void ScrollArea::releaseOverscroll() {
    const bool pullRests = pull_ == pullTarget() && pullVelocity_ == 0;
    if ((overscroll_ == Vec2{} && pullRests) || flingActive_ || panning_) return;
    // Where the overscroll is Off the room jumps (it has no spring there).
    if (overscrollStyle() == Overscroll::Off) {
        settlePull();
        if (overscroll_ == Vec2{}) return;
    }
    startFling({});
}

void ScrollArea::armFling() {
    flingTimer_ = flingCtx_->addTimer(kFlingFrame, [this] {
        flingStep();
        noteMotion();  // the fling ended (or a handler stopped it)
    });
}

// Also the spring of a held overscroll (v may be {} then).
void ScrollArea::startFling(Vec2 v) {
    Context* ctx = context();
    if (!ctx) {
        stopFling();
        return;
    }
    stopMotion();
    flingCtx_ = ctx;
    flingVelocity_ = v;
    flingLast_ = ctx->comingTime();
    flingActive_ = true;
    armFling();
    if (static_cast<std::uint64_t>(flingTimer_) == 0) stopFling();
    noteMotion();
}

void ScrollArea::flingStep() {
    flingTimer_ = TimerId{};  // fired; flinging() stays true until the fling ends
    const double now = flingCtx_->time();
    const Rect vis = visibleBounds();
    if (!window() || !enabled() || !(vis.w > 0) || !(vis.h > 0)) {
        stopFling();
        return;
    }
    const double dt = std::max(0.0, now - flingLast_);
    flingLast_ = now;
    const double decay = std::exp(-dt / kFlingTimeConstant);
    const float travel = static_cast<float>(kFlingTimeConstant * (1.0 - decay));
    const Vec2 target = offset_ + Vec2{flingVelocity_.x * travel, flingVelocity_.y * travel};
    const Vec2 clamped = clampOffset(target);
    const float keep = static_cast<float>(decay);
    const bool bounces = overscrollStyle() != Overscroll::Off;
    // The spring, per axis: the closed form over dt from (o0, v0), so any dt is exact.
    const double w = kOverscrollSpring;
    const double damp = std::exp(-w * dt);
    Vec2 over = overscroll_;
    for (int axis : {0, 1}) {
        const float o0 = axisOf(over, axis), v0 = axisOf(springVelocity_, axis);
        if (o0 != 0 || v0 != 0) {
            const double a = static_cast<double>(v0) + w * o0;
            float o1 = static_cast<float>((o0 + a * dt) * damp);
            float v1 = static_cast<float>((v0 - w * a * dt) * damp);
            const float cap = kOverscrollMaxFraction * (axis ? bounds().h : bounds().w);
            if (std::abs(o1) > cap) {
                o1 = std::copysign(cap, o1);
                v1 = 0;
            }
            const float sign = o0 != 0 ? o0 : v0;
            if (!bounces || !overscrolls(axis) || !std::isfinite(o1) || !std::isfinite(v1) || o1 * sign < 0 ||
                (std::abs(o1) < kOverscrollRest && std::abs(v1) < kFlingStopSpeed)) {
                o1 = 0;
                v1 = 0;
            }
            setAxis(over, axis, o1);
            setAxis(springVelocity_, axis, v1);
        }
        // An axis that hit the content edge stops there; with overscroll on, its velocity goes
        // on as the spring's (from o = 0).
        if (axisOf(clamped, axis) != axisOf(target, axis)) {
            const float v = axisOf(flingVelocity_, axis) * keep;
            if (bounces && overscrolls(axis) && axisOf(over, axis) == 0 && std::isfinite(v)) setAxis(springVelocity_, axis, v);
            setAxis(flingVelocity_, axis, 0);
        }
    }
    flingVelocity_ = {flingVelocity_.x * keep, flingVelocity_.y * keep};
    if (std::hypot(flingVelocity_.x, flingVelocity_.y) < kFlingStopSpeed) flingVelocity_ = {};
    // The pull-to-refresh room: the same spring toward its target (the hold, or closed); a jump
    // where the overscroll is Off.
    float pull = pull_;
    const float rest = pullTarget();
    if (pull != rest || pullVelocity_ != 0) {
        const double e0 = static_cast<double>(pull) - rest, pv0 = pullVelocity_;
        const double a = pv0 + w * e0;
        double e1 = (e0 + a * dt) * damp, v1 = (pv0 - w * a * dt) * damp;
        const double sign = e0 != 0 ? e0 : pv0;
        if (!bounces || !std::isfinite(e1) || !std::isfinite(v1) || e1 * sign < 0 ||
            (std::abs(e1) < kOverscrollRest && std::abs(v1) < kFlingStopSpeed)) {
            e1 = 0;
            v1 = 0;
        }
        pull = std::max(0.f, rest + static_cast<float>(e1));
        pullVelocity_ = static_cast<float>(v1);
    }
    moveContent(clamped, over, pull);
    // A handler of an earlier signal may have stopped (or restarted) the fling meanwhile.
    if (!flingActive_ || static_cast<std::uint64_t>(flingTimer_) != 0) return;
    if (flingVelocity_ == Vec2{} && overscroll_ == Vec2{} && springVelocity_ == Vec2{} && pull_ == pullTarget() &&
        pullVelocity_ == 0) {
        stopMotion();
        return;
    }
    armFling();
    if (static_cast<std::uint64_t>(flingTimer_) == 0) stopFling();
}

ScrollArea& ScrollArea::setScrollOffset(Vec2 offset) {
    requestOffset(offset);
    dropPendingReveals();  // the app's explicit offset wins over them
    return *this;
}

void ScrollArea::requestOffset(Vec2 offset) {
    offsetRequested();
    stopFling();
    clearRequest();
    pendingOffset_ = cleanOffset(offset);
    applyOffset(*pendingOffset_);  // clamped against the last layout until the next one
    invalidateLayout();            // which applies the request against the content it finds
}

void ScrollArea::setArrangeOffset(Vec2 offset) {
    const Vec2 next = cleanOffset(offset);
    if (anim_) {
        // A reflow keeping the first visible row: the animation heads for the same content.
        const Vec2 d = next - pendingScrollOffset();
        anim_->from = anim_->from + d;
        anim_->to = cleanOffset(anim_->to + d);
    }
    pendingOffset_ = next;
}

void ScrollArea::shiftArrangeOffset(Vec2 offset, Vec2 by) {
    setArrangeOffset(offset);
    for (Touch& t : touches_) t.startOffset = t.startOffset + by;
    if (dragAxis_ >= 0) dragStartOffset_ += axisOf(by, dragAxis_);
}

void ScrollArea::rebaseThumbDrag(bool changed) {
    Bar b;
    if (dragAxis_ != 1 || !bar(1, b) || (!changed && b.range == dragRange_)) return;
    // A pointer past an end of the track scrolls again once it is back over it.
    const float first = b.track.y + dragBefore_, last = std::max(first, b.track.y + b.track.h - dragAfter_);
    dragStart_ = std::clamp(dragAt_, first, last);
    dragStartOffset_ = offset_.y;
    dragRange_ = b.range;
    dragRebased_ = true;
}

float ScrollArea::rebasedDragOffset(float at, const Bar& b) const {
    const float first = b.track.y + dragBefore_, last = b.track.y + b.track.h - dragAfter_;
    if (at <= first) return 0;
    if (at >= last) return b.range;
    if (at >= dragStart_) return dragStartOffset_ + (at - dragStart_) / (last - dragStart_) * (b.range - dragStartOffset_);
    return dragStartOffset_ - (dragStart_ - at) / (dragStart_ - first) * dragStartOffset_;
}

int ScrollArea::thumbDragEnd() const {
    Bar b;
    if (dragAxis_ != 1 || !bar(1, b)) return 0;
    if (dragAt_ <= b.track.y + dragBefore_) return -1;
    return dragAt_ >= b.track.y + b.track.h - dragAfter_ ? 1 : 0;
}

void ScrollArea::bendScrollAnimation(Vec2 target) {
    if (!anim_) return;
    Anim& a = *anim_;
    const Vec2 to = cleanOffset(target);
    if (a.to == to) return;
    // The start that puts the animation, on its way to the new end, where it is now.
    const float e = a.elapsed > 0 ? a.ease(a.elapsed / a.seconds) : 0.f;
    const Vec2 now = pendingScrollOffset();
    a.to = to;
    a.from = e < 0.99f ? (now - to * e) * (1 / (1 - e)) : now;
}

void ScrollArea::setArrangeReveal(Vec2 offset) { arrangeReveal_ = cleanOffset(offset); }

ScrollArea& ScrollArea::setKeyboardScroll(KeyboardScroll mode) {
    keyboardScroll_ = mode;
    return *this;
}

bool ScrollArea::focusable() const {
    switch (keyboardScroll_) {
    case KeyboardScroll::Always: return true;
    case KeyboardScroll::Never: return false;
    case KeyboardScroll::Auto: break;
    }
    return overflows_ && !hasFocusableDescendant(*this);
}

bool ScrollArea::hasFocusableDescendant(const Widget& w) {
    for (const auto& c : w.children()) {
        if (!c->visible() || !c->enabled()) continue;
        if (c->isFocusable() || hasFocusableDescendant(*c)) return true;
    }
    return false;
}

std::span<const std::string_view> ScrollArea::styleParts() const { return kParts; }

Vec2 ScrollArea::clampOffset(Vec2 v) const {
    const Size b = contentViewportSize();
    auto one = [&](bool scrolls, float x, float content, float view) {
        if (!scrolls || !(x > 0)) return 0.f;  // NaN too
        if (!arranged_) return std::isfinite(x) ? x : 0.f;  // clamped by the first arrange
        return std::min(x, std::max(0.f, content - view));
    };
    return {one(horizontal_, v.x, content_.w, b.w), one(vertical_, v.y, content_.h, b.h)};
}

bool ScrollArea::applyOffset(Vec2 v) { return moveOffset(v, {}); }

bool ScrollArea::moveOffset(Vec2 v, Vec2 over) { return moveContent(v, over, pull_); }

bool ScrollArea::moveContent(Vec2 v, Vec2 over, float pull) {
    const Vec2 next = clampOffset(v);
    over = sanitizeOverscroll(over);
    if (!pullToRefresh_ || !vertical_ || !std::isfinite(pull) || pull < 0) pull = 0;
    // The room exists only at the top: an offset moved into the content closes it (a refresh
    // running then stays closed until a pull opens it again).
    if (next.y > 0) {
        if (pull_ > 0 || pull > 0) {
            pullClosed_ = true;
            pullVelocity_ = 0;
        }
        pull = 0;
    }
    if (next == offset_ && over == overscroll_ && pull == pull_) return false;
    const Vec2 before = placementOffset();
    const bool offsetMoved = next != offset_;
    offset_ = next;
    overscroll_ = over;
    pull_ = pull;
    if (refreshing_ && pull_ > 0) startTicking();  // the spinner turns while it shows
    if (offsetMoved) requestAfterLayout();  // the scrolled signal
    const Vec2 delta = turned(before - placementOffset());  // as contentBox() moved
    if (delta == Vec2{}) {
        // The content stays where it is (a stretch's overscroll changed, or a bounce traded
        // offset for overscroll): only the paint changes.
        if (Context* ctx = context()) ctx->requestRedraw();
        if (!offsetMoved) return false;
        if (arranged_ && translatesOnScroll()) return true;
    }
    // Laid out: the children move at once (an outer reveal() sees them where they now are),
    // shifted by the delta without measuring anything, and hover follows after the update.
    // An open popup anchored inside needs the layout pass to follow its anchor.
    if (arranged_ && translatesOnScroll() && translateChildren(delta)) return offsetMoved;
    if (arranged_) placeChildren();
    // Content that does not translate is placed again at once; a zero translation then marks
    // the hover and the redraw, and reports an open popup anchored inside (false), which still
    // needs the layout pass.
    if (arranged_ && !translatesOnScroll() && translateChildren({})) return offsetMoved;
    invalidateLayout();  // the next layout settles it, and hover follows the content
    return offsetMoved;
}

bool ScrollArea::autoScroll(Vec2 p, float dt) {
    if (!arranged_ || !(dt > 0) || !std::isfinite(dt) || !std::isfinite(p.x) || !std::isfinite(p.y)) return false;
    const Rect b = bounds();
    // The signed step along one axis: negative toward the left or top edge.
    auto step = [&](float pos, float edge, float len) {
        constexpr float m = kAutoScrollMargin;
        const float before = std::clamp(m - (pos - edge), 0.f, m);
        const float after = std::clamp(m - (edge + len - pos), 0.f, m);
        if (before == after) return 0.f;
        const float depth = std::max(before, after);
        const float d = kAutoScrollMaxSpeed * dt * std::min(1.f, depth / m);
        return before > after ? -d : d;
    };
    const Vec2 next = offset_ + turned({horizontal_ ? step(p.x, b.x, b.w) : 0.f, vertical_ ? step(p.y, b.y, b.h) : 0.f});
    if (clampOffset(next) == offset_) return false;
    return userScroll(next);
}

bool ScrollArea::nearAutoScrollEdge(Vec2 p) const {
    const Rect b = bounds();
    constexpr float m = kAutoScrollMargin;
    return (vertical_ && (p.y < b.y + m || p.y > b.y + b.h - m)) ||
           (horizontal_ && (p.x < b.x + m || p.x > b.x + b.w - m));
}

bool ScrollArea::userScroll(Vec2 v) {
    stopFling();
    clearRequest();
    pendingOffset_.reset();
    userScrolled();
    return applyOffset(v);
}

void ScrollArea::clearRequest() {
    request_ = nullptr;
    requestGone_.disconnect();
}

bool ScrollArea::contains(const Widget& w) const {
    for (const Widget* x = &w; x; x = x->parent())
        if (x == this) return true;
    return false;
}

Size ScrollArea::measure(Size available) {
    const auto [room, m] = fit(available);
    // std::min keeps m when available is NaN.
    return {std::min(m.w + room.x, available.w), std::min(m.h + room.y, available.h)};
}

void ScrollArea::placeChildren() {
    const Rect v = bounds();
    placeContent(contentBox());
    Widget::arrange(v);  // BoxLayout::arrange (the default placeContent) set the bounds to the content box
}

void ScrollArea::arrange(Rect r) {
    const bool smooth = smoothNow();  // as laid out before this arrange
    const Rect before = contentViewport();
    r = {finiteOr0(r.x), finiteOr0(r.y), std::max(finiteOr0(r.w), 0.f), std::max(finiteOr0(r.h), 0.f)};
    const auto [room, m] = fit({r.w, r.h});
    room_ = room;
    // Under StableBothEdges half the room is on the leading edge.
    lead_ = gutter_ == ScrollbarGutter::StableBothEdges ? Vec2{room.x * 0.5f, room.y * 0.5f} : Vec2{};
    // The content box: the content viewport, grown to the content along the scrolling axes.
    const Size cv{std::max(r.w - room.x, 0.f), std::max(r.h - room.y, 0.f)};
    content_ = {horizontal_ ? std::max(m.w, cv.w) : cv.w, vertical_ ? std::max(m.h, cv.h) : cv.h};
    Widget::arrange(r);
    if (const bool right = detail::rtl(*this); right != fromRight_) {
        if (arranged_) turnGestures();
        fromRight_ = right;
    } else if (arranged_) {
        // The content went along with the right edge: a finger goes on from what it holds.
        const float moved = detail::startMoved(right, before, contentViewport());
        for (Touch& t : touches_) t.startOffset.x -= moved;
    }
    arranged_ = true;
    offset_ = clampOffset(pendingOffset_ ? *pendingOffset_ : offset_);
    pendingOffset_.reset();
    // A subclass's reveal (setArrangeReveal): animated from here, or applied at once.
    if (arrangeReveal_) {
        const Vec2 target = *arrangeReveal_;
        arrangeReveal_.reset();
        if (smooth) {
            animateTo(target, ScrollAnimation{}, scrolledTo());
        } else {
            anim_.reset();
            offset_ = clampOffset(target);
        }
    }
    // An overscroll left where the content no longer overflows (or capped by a smaller viewport).
    overscroll_ = sanitizeOverscroll(overscroll_);
    if (overscroll_.x == 0) springVelocity_.x = 0;
    if (overscroll_.y == 0) springVelocity_.y = 0;
    // The pull-to-refresh room shows only at the top of an area that scrolls vertically.
    if (pull_ > 0 && (!vertical_ || offset_.y > 0)) {
        pull_ = 0;
        pullVelocity_ = 0;
        pullClosed_ = true;
    }
    placeChildren();
    overflows_ = (horizontal_ && content_.w > cv.w) || (vertical_ && content_.h > cv.h);
    // A scrollToChild request: revealed with the children already placed, then placed again,
    // all inside this arrange. An empty viewport cannot place it: the request waits for an
    // arrange that can.
    if (request_ && viewportUsable()) {
        Widget* target = request_;
        clearRequest();
        if (contains(*target)) {
            const Vec2 next = revealOffset(target->bounds(), requestAlign_);
            if (requestAnimated_ && smooth) {
                animateTo(next, ScrollAnimation{}, scrolledTo());  // retargets the one scrollToChild started
            } else if (next != offset_ || overscroll_ != Vec2{}) {
                anim_.reset();
                offset_ = next;
                overscroll_ = {};  // a reveal snaps a live overscroll
                springVelocity_ = {};
                placeChildren();
            }
        }
    }
    // No user code here: scrolled is emitted after the layout pass.
    if (offset_ != emitted_) requestAfterLayout();
}

// What a finger or the pointer does from here counts from where it is now, the other way in x. A
// fling, a spring and an animation hold offsets and their speeds: they go on as they are.
void ScrollArea::turnGestures() {
    if (dragAxis_ == 0) {
        dragStart_ = dragAt_;
        dragStartOffset_ = offset_.x;
    }
    if (!panning_) return;
    for (Touch& t : touches_) {
        if (t.type != panType_ || t.id != panId_) continue;
        t.startOffset = t.startOffset + turned(t.start - panAt_);
        t.start = panAt_;
    }
}

void ScrollArea::afterLayout() {
    if (offset_ == emitted_) return;
    emitted_ = offset_;
    // The overlays that follow content inside (scroll_motion_hook.hpp) first: no user code.
    if (Context* c = context()) detail::ScrollMotionHook::notifyScrolled(*c, *this);
    scrolled.emit(offset_);
}

Vec2 ScrollArea::revealOffset(Rect r, RevealAlign align) const {
    if (!std::isfinite(r.x) || !std::isfinite(r.y) || !std::isfinite(r.w) || !std::isfinite(r.h))
        return offset_;
    const Rect v = contentViewport();
    r = detail::mirrorIf(fromRight(), v, r);  // as far from the left as it is from the right
    Vec2 o = offset_;
    if (horizontal_) o.x = detail::revealAxis(o.x, v.x, v.w, r.x, r.w, align);
    if (vertical_) o.y = detail::revealAxis(o.y, v.y, v.h, r.y, r.h, align);
    return clampOffset(o);
}

bool ScrollArea::viewportUsable() const {
    const Size v = contentViewportSize();
    return (!horizontal_ || v.w > 0) && (!vertical_ || v.h > 0);
}

bool ScrollArea::reveal(Rect windowRect) { return revealAt(windowRect, RevealAlign::Nearest); }

// Nearest through the virtual reveal(), so an override of reveal() alone keeps working.
bool ScrollArea::revealRect(Rect windowRect, RevealAlign align) {
    return align == RevealAlign::Nearest ? reveal(windowRect) : revealAt(windowRect, align);
}

bool ScrollArea::revealAt(Rect windowRect, RevealAlign align) {
    if (!arranged_) return false;
    const Vec2 next = revealOffset(windowRect, align);
    // The app's own Widget::scrollIntoView animates under smooth scrolling; the toolkit's
    // (focus moves, keyboard avoidance) stays instant.
    if (detail::revealAnimates() && smoothNow()) return userAnimate(next);
    return userScroll(next);
}

ScrollArea& ScrollArea::scrollToChild(Widget& descendant, RevealAlign align) {
    if (&descendant == this || !contains(descendant)) return *this;
    const Vec2 from = scrolledTo();
    stopFling();
    pendingOffset_.reset();
    request_ = &descendant;
    requestAlign_ = align;
    requestAnimated_ = smooth_;
    requestGone_ = descendant.destroyed.connect([this] { request_ = nullptr; });
    const Rect b = descendant.bounds();
    if (arranged_ && viewportUsable() && (b.w > 0 || b.h > 0)) {
        if (smoothNow()) animateTo(revealOffset(b, align), ScrollAnimation{}, from);
        else applyOffset(revealOffset(b, align));
    }
    invalidateLayout();  // the request is consumed by the next arrange that can place it
    return *this;
}

bool ScrollArea::bar(int axis, Bar& out) const {
    // The track along the whole viewport (over the gutter's room, if any); the range and the
    // thumb from the content viewport.
    const Rect v = bounds();
    const Size cv = contentViewportSize();
    const bool scrolls = axis ? vertical_ : horizontal_;
    const float content = axis ? content_.h : content_.w;
    const float view = axis ? cv.h : cv.w;
    if (!scrolls || !(content > view) || !(view > 0)) return false;
    const bool other = axis ? horizontal_ && content_.w > cv.w : vertical_ && content_.h > cv.h;
    const float trackLen = (axis ? v.h : v.w) - 2 * kBarInset - (other ? kBarThickness + kBarInset : 0.f);
    if (!(trackLen > 0)) return false;
    const float thumbLen = std::min(trackLen, std::max(kMinThumb, view * view / content));
    out.range = content - view;
    const float t = std::clamp(axisOf(offset_, axis) / out.range, 0.f, 1.f);
    const float pos = (trackLen - thumbLen) * t;
    if (axis) {
        out.track = {v.x + v.w - kBarInset - kBarThickness, v.y + kBarInset, kBarThickness, trackLen};
        out.thumb = {out.track.x, out.track.y + pos, kBarThickness, thumbLen};
    } else {
        out.track = {v.x + kBarInset, v.y + v.h - kBarInset - kBarThickness, trackLen, kBarThickness};
        out.thumb = {out.track.x + pos, out.track.y, thumbLen, kBarThickness};
    }
    out.track = detail::mirrorIf(fromRight(), v, out.track);
    out.thumb = detail::mirrorIf(fromRight(), v, out.thumb);
    return true;
}

// The bars are mouse and pen controls; for touch they only indicate.
bool ScrollArea::claimsPointerAt(Vec2 p, PointerType type) const {
    if (type == PointerType::Touch) return flinging();
    Bar b;
    return (bar(1, b) && b.track.contains(p)) || (bar(0, b) && b.track.contains(p));
}

// The pull-to-refresh indicator, centred kRefreshPull / 2 above the content's top edge: its box,
// then its spinner (or its mark image), turned while refreshing. Clipped to the bounds.
void ScrollArea::paintRefresh(Painter& p) {
    if (!(pull_ > 0)) return;
    const auto names = styleParts();
    std::size_t index = names.size();
    for (std::size_t i = 0; i < names.size(); ++i)
        if (names[i] == "refresh") index = i;
    if (index == names.size()) return;  // a subclass that does not list the part
    const auto slot = static_cast<detail::PartSlot>(index + 1);
    const Style& s = partStyle(index);
    const Rect b = bounds(), cv = contentViewport();
    constexpr float half = kRefreshIndicatorSize * 0.5f;
    const Vec2 c{cv.x + cv.w * 0.5f, b.y + pull_ - kRefreshPull * 0.5f};
    const Rect box{c.x - half, c.y - half, kRefreshIndicatorSize, kRefreshIndicatorSize};
    p.pushClip(b);
    {
        detail::PartEffects fx(p, *this, slot, box, s);
        detail::paintSkinOrFill(p, *this, slot, box, s, s.radius);
        constexpr float inset = kRefreshIndicatorSize * 0.2f;
        const Rect mark{box.x + inset, box.y + inset, box.w - 2 * inset, box.h - 2 * inset};
        const bool spinning = refreshing_ && spin_ != 0;
        if (spinning) {
            p.pushTransform(Affine2::translation(c) * Affine2::rotation(spin_ * 360.f) *
                            Affine2::translation(Vec2{-c.x, -c.y}));
        }
        // The arc grows with the pull (to 300 degrees), and is 270 degrees while refreshing.
        const float sweep = refreshing_ ? 270.f : 300.f * std::min(1.f, pull_ / kRefreshPull);
        detail::paintMark(p, *this, slot, mark, s, [&] {
            const float width = s.borderWidth > 0 ? s.borderWidth : 2.5f;
            p.strokeArc(c, mark.w * 0.5f - width * 0.5f, 0.f, sweep, width, s.foreground, LineCap::Round);
        });
        if (spinning) p.popTransform();
    }
    p.popClip();
}

// The refresh indicator, then the tracks (part "track", looked up by name: a subclass lists its
// own parts, "thumb" first), then the thumbs over them, of the bars that show.
void ScrollArea::paintOverChildren(Painter& p) {
    paintRefresh(p);  // under the bars
    const auto names = styleParts();
    std::size_t track = names.size();
    for (std::size_t i = 0; i < names.size(); ++i)
        if (names[i] == "track") track = i;
    if (track < names.size()) {
        const auto slot = static_cast<detail::PartSlot>(track + 1);
        const Style& ts = partStyle(track);
        for (int axis : {1, 0}) {
            Bar b;
            if (!bar(axis, b)) continue;
            detail::PartEffects fx(p, *this, slot, b.track, ts);
            detail::paintSkinOrFill(p, *this, slot, b.track, ts, ts.radius);
        }
    }
    const Style& s = partStyle(0);
    for (int axis : {1, 0}) {
        Bar b;
        if (!bar(axis, b)) continue;
        detail::PartEffects fx(p, *this, 1, b.thumb, s);
        detail::paintSkinOrFill(p, *this, 1, b.thumb, s, s.radius);
    }
}

bool ScrollArea::handleEvent(const Event& e) {
    if (auto* p = std::get_if<PointerEvent>(&e)) {
        const bool consumed = handlePointer(*p);
        noteMotion();  // a pan started or ended (into a fling or to rest)
        return consumed;
    }
    if (auto* k = std::get_if<KeyEvent>(&e)) return handleKey(*k);
    if (auto* g = std::get_if<GamepadEvent>(&e)) {
        if (!g->down) return false;
        switch (g->button) {
        case GamepadButton::DPadUp: return lineScroll(Key::Up, true);
        case GamepadButton::DPadDown: return lineScroll(Key::Down, true);
        case GamepadButton::DPadLeft: return lineScroll(Key::Left, true);
        case GamepadButton::DPadRight: return lineScroll(Key::Right, true);
        default: return false;
        }
    }
    if (auto* s = std::get_if<ScrollEvent>(&e)) {
        if (!std::isfinite(s->delta.x) || !std::isfinite(s->delta.y)) return false;
        // +y scrolls the content up (toward its start), +x to the right.
        return userScroll(offset_ + turned({horizontal_ ? s->delta.x * kWheelStep : 0.f,
                                            vertical_ ? -s->delta.y * kWheelStep : 0.f}));
    }
    return false;
}

bool ScrollArea::lineScroll(Key key, bool plain) {
    if (!plain || !hasInputFocus()) return false;  // from a focused descendant: spatial navigation's
    Vec2 next = offset_;
    switch (detail::sided(key, fromRight())) {
    case Key::Up: if (!vertical_) return false; next.y -= kLineStep; break;
    case Key::Down: if (!vertical_) return false; next.y += kLineStep; break;
    case Key::Left: if (!horizontal_) return false; next.x -= kLineStep; break;
    case Key::Right: if (!horizontal_) return false; next.x += kLineStep; break;
    default: return false;
    }
    return userScroll(next);
}

Vec2 ScrollArea::pageOffset(int dir) const {
    const int axis = pageAxis();
    Vec2 next = offset_;
    setAxis(next, axis, axisOf(offset_, axis) + static_cast<float>(dir) * pageAmount(axis));
    return next;
}

bool ScrollArea::handleKey(const KeyEvent& k) {
    if (!k.down) return false;
    if (lineScroll(k.key, !k.mods.shift && !k.mods.ctrl && !k.mods.alt && !k.mods.super)) return true;
    const int axis = pageAxis();
    if (axis < 0) return false;
    // Under smooth scrolling a page goes from a running animation's target, so presses add up.
    const bool smooth = smoothNow();
    const Vec2 base = smooth && anim_ ? clampOffset(anim_->to) : offset_;
    Vec2 next = base;
    switch (k.key) {
    case Key::PageDown: setAxis(next, axis, axisOf(base, axis) + pageAmount(axis)); break;
    case Key::PageUp: setAxis(next, axis, axisOf(base, axis) - pageAmount(axis)); break;
    case Key::Home: setAxis(next, axis, 0); break;
    case Key::End: setAxis(next, axis, axis ? content_.h : content_.w); break;
    default: return false;
    }
    return smooth ? userAnimate(next) : userScroll(next);
}

float ScrollArea::pageAmount(int axis) const {
    const float view = axis ? contentViewportSize().h : contentViewportSize().w;
    return std::max(view - kPageMargin, view * 0.5f);
}

void ScrollArea::forgetTouch(PointerType type, std::uint64_t id) {
    std::erase_if(touches_, [&](const Touch& t) { return t.type == type && t.id == id; });
    releaseOverscroll();
    noteMotion();
}

void ScrollArea::captureDropped(PointerType type, std::uint64_t pointerId) {
    // A pan that held an overscroll lets it spring back (without one, the pan's next event
    // finds the capture gone, as before; it no longer moves meanwhile).
    if (!panning_ || panType_ != type || panId_ != pointerId) return;
    pullExcess_ = 0;  // a pull whose capture went never refreshes
    if (overscroll_ == Vec2{} && pull_ == 0) {
        panDropped_ = true;
        noteMotion();
        return;
    }
    panning_ = false;
    releaseOverscroll();
    noteMotion();
}

bool ScrollArea::panWouldStart(const PointerEvent& p) const {
    if (p.action != PointerAction::Move || panning_) return false;
    if (dragAxis_ >= 0 && dragType_ == p.type && dragId_ == p.pointerId) return false;  // a thumb drag
    const auto track = std::find_if(touches_.begin(), touches_.end(), [&](const Touch& t) {
        return t.type == p.type && t.id == p.pointerId;
    });
    if (track == touches_.end()) return false;
    const Vec2 d = p.pos - track->start;
    const float slop = context() ? context()->gestureSettings().touchSlop : kTouchSlop;
    const Size cv = contentViewportSize();
    const bool alongX = horizontal_ && content_.w > cv.w && std::abs(d.x) > slop;
    const bool alongY = vertical_ && content_.h > cv.h && std::abs(d.y) > slop;
    // Pull to refresh pans at the top even when the content fits: down to open the room, and
    // either way while it is open.
    const bool alongPull = pullToRefresh_ && vertical_ && offset_.y <= 0 && (d.y > slop || (pull_ > 0 && std::abs(d.y) > slop));
    return alongX || alongY || alongPull;
}

bool ScrollArea::handlePointer(const PointerEvent& p) {
    const bool touch = p.type == PointerType::Touch;
    auto sameDrag = [&] { return dragAxis_ >= 0 && dragType_ == p.type && dragId_ == p.pointerId; };
    auto samePan = [&] { return panning_ && panType_ == p.type && panId_ == p.pointerId; };
    auto track = std::find_if(touches_.begin(), touches_.end(), [&](const Touch& t) {
        return t.type == p.type && t.id == p.pointerId;
    });

    switch (p.action) {
    case PointerAction::Down: {
        if (touch) {
            stopMotion();  // a live overscroll is caught where it is
            if (!panning_) samples_->reset();
            if (!panning_ && context()) samples_->add(context()->time(), p.pos);
            if (track != touches_.end()) touches_.erase(track);
            if (samePan()) panning_ = false;  // a stale pan whose capture was dropped
            // Bounded: a track whose Up never bubbled here goes when 16 newer ones exist.
            if (touches_.size() >= kMaxTouches) touches_.erase(touches_.begin());
            // A pan from here continues from the finger excess that gives the overscroll.
            Vec2 start = offset_;
            for (int axis : {0, 1}) {
                const float o = axisOf(overscroll_, axis), d = axis ? bounds().h : bounds().w;
                if (o != 0 && d > 0) setAxis(start, axis, axisOf(start, axis) + std::copysign(rubberBandInverse(std::abs(o), d), o));
            }
            // The pull-to-refresh room (or a bounce at the top, which a pull then takes over).
            if (pullToRefresh_ && vertical_) {
                if (pull_ > 0) start.y = offset_.y - excessFor(pull_);
                else if (overscroll_.y < 0) start.y = offset_.y - excessFor(-overscroll_.y);
            }
            touches_.push_back({p.type, p.pointerId, p.pos, start});
            return false;  // the bars do not take touch
        }
        stopFling();  // delivered all the same
        if (p.button != 0) return false;
        // A Down that bubbled here unconsumed focuses the viewport (unless focus is already inside).
        if (isFocusable()) {
            Window* w = window();
            Widget* f = w ? w->focusedWidget() : nullptr;
            if (!f || !contains(*f)) focus();
        }
        for (int axis : {1, 0}) {
            Bar b;
            if (!bar(axis, b) || !b.track.contains(p.pos)) continue;
            // Only a press aimed at this ScrollArea lands on its bar (claimsPointerAt). Another
            // pointer never takes over a live thumb drag.
            if (dragAxis_ >= 0 && !sameDrag()) {
                PointerEvent first = p;
                first.type = dragType_;
                first.pointerId = dragId_;
                if (holdsCapture(first)) return true;
            }
            const float at = axisOf(p.pos, axis);
            if (b.thumb.contains(p.pos)) {
                dragAxis_ = axis;
                dragType_ = p.type;
                dragId_ = p.pointerId;
                dragStart_ = dragAt_ = at;
                dragStartOffset_ = axisOf(offset_, axis);
                dragBefore_ = at - axisOf({b.thumb.x, b.thumb.y}, axis);
                dragAfter_ = (axis ? b.thumb.h : b.thumb.w) - dragBefore_;
                dragRange_ = b.range;
                dragRebased_ = false;
            } else {
                const float page = pageAmount(axis);
                const float thumbStart = axis ? b.thumb.y : b.thumb.x;
                Vec2 next = offset_;
                const bool toStart = (at < thumbStart) != (axis == 0 && fromRight());
                setAxis(next, axis, axisOf(offset_, axis) + (toStart ? -page : page));
                userScroll(next);
            }
            return true;
        }
        return false;
    }
    case PointerAction::Move: {
        if (sameDrag()) {
            if (!holdsCapture(p)) {
                dragAxis_ = -1;
                return false;
            }
            dragAt_ = axisOf(p.pos, dragAxis_);
            Bar b;
            if (!bar(dragAxis_, b)) return true;
            const float travel = dragAxis_ ? b.track.h - b.thumb.h : b.track.w - b.thumb.w;
            if (!(travel > 0)) return true;
            Vec2 next = offset_;
            if (dragRebased_) {
                next.y = rebasedDragOffset(p.pos.y, b);
            } else {
                const float moved = axisOf(p.pos, dragAxis_) - dragStart_;
                setAxis(next, dragAxis_, dragStartOffset_ + (dragAxis_ == 0 && fromRight() ? -moved : moved) * b.range / travel);
            }
            userScroll(next);
            return true;
        }
        if (track == touches_.end()) return false;
        if (samePan()) {
            if (!holdsCapture(p)) {
                panning_ = false;
                pullExcess_ = 0;
                releaseOverscroll();
                return false;
            }
        } else {
            if (panning_) return false;  // one finger pans at a time
            // A Move that bubbled here: start panning once it leaves the slop along an axis
            // that can scroll.
            if (!panWouldStart(p)) return false;
            if (!capturePointer(p)) return false;
            panning_ = true;
            panDropped_ = false;
            panType_ = p.type;
            panId_ = p.pointerId;
        }
        if (context()) samples_->add(context()->time(), p.pos);
        panAt_ = p.pos;
        // The offset follows the finger, clamped; past an edge the excess feeds the rubber band.
        const Vec2 wanted = track->startOffset + turned(track->start - p.pos);
        const Vec2 next = clampOffset(wanted);
        Vec2 over{};
        if (overscrollStyle() != Overscroll::Off) {
            for (int axis : {0, 1}) {
                const float x = axisOf(wanted, axis) - axisOf(next, axis), d = axis ? bounds().h : bounds().w;
                if (x != 0 && std::isfinite(x) && d > 0 && overscrolls(axis))
                    setAxis(over, axis, std::copysign(rubberBand(std::abs(x), d), x));
            }
        }
        // Past the top with pull to refresh on: the room opens instead of an overscroll there.
        float pull = 0;
        pullExcess_ = 0;
        if (pullToRefresh_ && vertical_ && wanted.y < 0 && std::isfinite(wanted.y)) {
            over.y = 0;
            pullExcess_ = -wanted.y;
            pull = pullFor(pullExcess_);
            pullClosed_ = false;
        }
        stopMotion();
        clearRequest();
        pendingOffset_.reset();
        userScrolled();
        moveContent(next, over, pull);
        return true;
    }
    case PointerAction::Up:
    case PointerAction::Cancel: {
        if (track != touches_.end()) touches_.erase(track);
        if (sameDrag()) {
            dragAxis_ = -1;
            return true;
        }
        if (samePan()) {
            panning_ = false;
            // A release kRefreshPull or more past the top starts a refresh (none while one runs).
            const bool refresh = p.action == PointerAction::Up && pullToRefresh_ && !refreshing_ &&
                                 pullExcess_ >= kRefreshPull;
            pullExcess_ = 0;
            if (refresh) startRefresh();
            if (p.action == PointerAction::Up && context()) {
                // Velocity of the content: opposite to the finger's, over the last window (a rest
                // before lifting slows it; see VelocityTracker). An overscrolled axis springs back
                // from rest instead.
                const Vec2 finger = turned(samples_->velocity(context()->time()));
                Vec2 v{horizontal_ && overscroll_.x == 0 ? -finger.x : 0.f,
                       vertical_ && overscroll_.y == 0 && pull_ == 0 ? -finger.y : 0.f};
                const float speed = std::hypot(v.x, v.y);
                if (speed >= kFlingMinSpeed) {
                    const float k = std::min(1.f, kFlingMaxSpeed / speed);
                    startFling({v.x * k, v.y * k});
                }
            }
            samples_->reset();
            releaseOverscroll();
            // The Up stops here, so the enclosing ScrollAreas would keep this finger's track.
            for (Widget* a = parent(); a; a = a->parent())
                if (auto* outer = dynamic_cast<ScrollArea*>(a)) outer->forgetTouch(p.type, p.pointerId);
            // Last: a slot may destroy this area (its removal is deferred to the dispatch's end).
            if (refresh) refreshRequested.emit();
            return true;
        }
        if (touch) releaseOverscroll();  // a tap that caught a bounce
        return false;
    }
    case PointerAction::Leave: return false;
    }
    return false;
}

// --- Accessibility ---------------------------------------------------------------------------

void ScrollArea::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    out.actions.remove(AccessAction::Activate);  // activate() does nothing
    if (pullToRefresh_ && !refreshing_ && enabled()) out.actions.add(AccessAction::Refresh);
    if (pageAxis() < 0 || !enabled()) return;
    out.scrollsFromRight = pageAxis() == 0 && fromRight();
    // Whether a page that way would move the offset (clamped to the content as last laid out).
    if (clampOffset(pageOffset(1)) != offset_) out.actions.add(AccessAction::ScrollForward);
    if (clampOffset(pageOffset(-1)) != offset_) out.actions.add(AccessAction::ScrollBackward);
}

// A page through userScroll, as PageDown and PageUp do (scrolled follows after the layout).
bool ScrollArea::performAccessibilityAction(AccessAction action, const AccessArgs& args) {
    if (action == AccessAction::Refresh) {
        if (!pullToRefresh_ || refreshing_ || !enabled()) return false;
        // As a release past kRefreshPull: the room opens to its hold (at the top only).
        startRefresh();
        if (vertical_ && offset_.y <= 0) releaseOverscroll();
        else pullClosed_ = true;
        refreshRequested.emit();  // last: a slot may destroy this area
        return true;
    }
    if (action != AccessAction::ScrollForward && action != AccessAction::ScrollBackward)
        return Widget::performAccessibilityAction(action, args);
    if (pageAxis() < 0 || !enabled()) return false;
    return userScroll(pageOffset(action == AccessAction::ScrollForward ? 1 : -1));
}

}  // namespace wb
