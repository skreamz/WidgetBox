// ScrollArea: clipping viewport, wheel chaining, touch pan, overlay scrollbars, reveal.
#include "widgetbox/scroll_area.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

#include "widgetbox/context.hpp"
#include "widgetbox/painter.hpp"
#include "layout_detail.hpp"
#include "skin_paint.hpp"

namespace wb {

namespace {

constexpr float kInf = std::numeric_limits<float>::infinity();
// "track" was appended in 3d: the indices of the earlier parts never change.
constexpr std::array<std::string_view, 2> kParts{"thumb", "track"};
constexpr std::size_t kMaxTouches = 16;

float finiteOr0(float v) { return std::isfinite(v) ? v : 0.f; }
float axisOf(Vec2 v, int axis) { return axis ? v.y : v.x; }
void setAxis(Vec2& v, int axis, float x) { (axis ? v.y : v.x) = x; }

// A requested offset: NaN, infinite and negative values count as 0.
Vec2 cleanOffset(Vec2 v) {
    auto clean = [](float x) { return std::isfinite(x) && x > 0 ? x : 0.f; };
    return {clean(v.x), clean(v.y)};
}

}  // namespace

ScrollArea& ScrollArea::setDirections(bool horizontal, bool vertical) {
    horizontal_ = horizontal;
    vertical_ = vertical;
    offset_ = clampOffset(offset_);
    invalidateLayout();
    return *this;
}

ScrollArea::~ScrollArea() { stopFling(); }

void ScrollArea::stopFling() {
    if (flingCtx_ && flingActive_) flingCtx_->cancelTimer(flingTimer_);
    flingTimer_ = TimerId{};
    flingActive_ = false;
    flingVelocity_ = {};
}

void ScrollArea::armFling() {
    flingTimer_ = flingCtx_->addTimer(kFlingFrame, [this] { flingStep(); });
}

void ScrollArea::startFling(Vec2 v) {
    Context* ctx = context();
    if (!ctx) return;
    stopFling();
    flingCtx_ = ctx;
    flingVelocity_ = v;
    flingLast_ = ctx->time();
    flingActive_ = true;
    armFling();
    if (static_cast<std::uint64_t>(flingTimer_) == 0) stopFling();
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
    // An axis that hit the content edge stops there.
    if (clamped.x != target.x) flingVelocity_.x = 0;
    if (clamped.y != target.y) flingVelocity_.y = 0;
    const float keep = static_cast<float>(decay);
    flingVelocity_ = {flingVelocity_.x * keep, flingVelocity_.y * keep};
    applyOffset(clamped);
    // A handler of an earlier signal may have stopped (or restarted) the fling meanwhile.
    if (!flingActive_ || static_cast<std::uint64_t>(flingTimer_) != 0) return;
    if (std::hypot(flingVelocity_.x, flingVelocity_.y) < kFlingStopSpeed) {
        stopFling();
        return;
    }
    armFling();
    if (static_cast<std::uint64_t>(flingTimer_) == 0) stopFling();
}

ScrollArea& ScrollArea::setScrollOffset(Vec2 offset) {
    offsetRequested();
    stopFling();
    clearRequest();
    pendingOffset_ = cleanOffset(offset);
    applyOffset(*pendingOffset_);  // clamped against the last layout until the next one
    invalidateLayout();            // which applies the request against the content it finds
    return *this;
}

void ScrollArea::setArrangeOffset(Vec2 offset) {
    pendingOffset_ = cleanOffset(offset);
}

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
        if (c->focusable() || hasFocusableDescendant(*c)) return true;
    }
    return false;
}

std::span<const std::string_view> ScrollArea::styleParts() const { return kParts; }

Vec2 ScrollArea::clampOffset(Vec2 v) const {
    const Rect b = bounds();
    auto one = [&](bool scrolls, float x, float content, float view) {
        if (!scrolls || !(x > 0)) return 0.f;  // NaN too
        if (!arranged_) return std::isfinite(x) ? x : 0.f;  // clamped by the first arrange
        return std::min(x, std::max(0.f, content - view));
    };
    return {one(horizontal_, v.x, content_.w, b.w), one(vertical_, v.y, content_.h, b.h)};
}

bool ScrollArea::applyOffset(Vec2 v) {
    const Vec2 next = clampOffset(v);
    if (next == offset_) return false;
    const Vec2 delta = offset_ - next;
    offset_ = next;
    requestAfterLayout();  // the scrolled signal
    // Laid out: the children move at once (an outer reveal() sees them where they now are),
    // shifted by the delta without measuring anything, and hover follows after the update.
    // An open popup anchored inside needs the layout pass to follow its anchor.
    if (arranged_ && translatesOnScroll() && translateChildren(delta)) return true;
    if (arranged_) placeChildren();
    // Content that does not translate is placed again at once; a zero translation then marks
    // the hover and the redraw, and reports an open popup anchored inside (false), which still
    // needs the layout pass.
    if (arranged_ && !translatesOnScroll() && translateChildren({})) return true;
    invalidateLayout();  // the next layout settles it, and hover follows the content
    return true;
}

bool ScrollArea::autoScroll(Vec2 p, float dt) {
    if (!arranged_ || !(dt > 0) || !std::isfinite(dt) || !std::isfinite(p.x) || !std::isfinite(p.y)) return false;
    const Rect b = bounds();
    // The signed step along one axis: negative toward the start edge.
    auto step = [&](float pos, float start, float len) {
        constexpr float m = kAutoScrollMargin;
        const float toStart = std::clamp(m - (pos - start), 0.f, m);
        const float toEnd = std::clamp(m - (start + len - pos), 0.f, m);
        if (toStart == toEnd) return 0.f;
        const float depth = std::max(toStart, toEnd);
        const float d = kAutoScrollMaxSpeed * dt * std::min(1.f, depth / m);
        return toStart > toEnd ? -d : d;
    };
    Vec2 next = offset_;
    if (horizontal_) next.x += step(p.x, b.x, b.w);
    if (vertical_) next.y += step(p.y, b.y, b.h);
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
    const Size m = measureContent({horizontal_ ? kInf : available.w, vertical_ ? kInf : available.h});
    // std::min keeps m when available is NaN.
    return {std::min(m.w, available.w), std::min(m.h, available.h)};
}

void ScrollArea::placeChildren() {
    const Rect v = bounds();
    placeContent({v.x - offset_.x, v.y - offset_.y, content_.w, content_.h});
    Widget::arrange(v);  // BoxLayout::arrange (the default placeContent) set the bounds to the content box
}

void ScrollArea::arrange(Rect r) {
    r = {finiteOr0(r.x), finiteOr0(r.y), std::max(finiteOr0(r.w), 0.f), std::max(finiteOr0(r.h), 0.f)};
    const Size m = measureContent({horizontal_ ? kInf : r.w, vertical_ ? kInf : r.h});
    content_ = {horizontal_ ? std::max(m.w, r.w) : r.w, vertical_ ? std::max(m.h, r.h) : r.h};
    Widget::arrange(r);
    arranged_ = true;
    offset_ = clampOffset(pendingOffset_ ? *pendingOffset_ : offset_);
    pendingOffset_.reset();
    placeChildren();
    overflows_ = (horizontal_ && content_.w > r.w) || (vertical_ && content_.h > r.h);
    // A scrollToChild request: revealed with the children already placed, then placed again,
    // all inside this arrange.
    if (request_) {
        Widget* target = request_;
        clearRequest();
        if (contains(*target)) {
            const Vec2 next = revealOffset(target->bounds());
            if (next != offset_) {
                offset_ = next;
                placeChildren();
            }
        }
    }
    // No user code here: scrolled is emitted after the layout pass.
    if (offset_ != emitted_) requestAfterLayout();
}

void ScrollArea::afterLayout() {
    if (offset_ == emitted_) return;
    emitted_ = offset_;
    scrolled.emit(offset_);
}

Vec2 ScrollArea::revealOffset(Rect r) const {
    if (!std::isfinite(r.x) || !std::isfinite(r.y) || !std::isfinite(r.w) || !std::isfinite(r.h))
        return offset_;
    const Rect v = bounds();
    Vec2 o = offset_;
    if (horizontal_) o.x = detail::revealAxis(r.x, r.w, v.x, v.w, o.x);
    if (vertical_) o.y = detail::revealAxis(r.y, r.h, v.y, v.h, o.y);
    return clampOffset(o);
}

bool ScrollArea::reveal(Rect windowRect) {
    if (!arranged_) return false;
    return userScroll(revealOffset(windowRect));
}

ScrollArea& ScrollArea::scrollToChild(Widget& descendant) {
    if (&descendant == this || !contains(descendant)) return *this;
    stopFling();
    pendingOffset_.reset();
    request_ = &descendant;
    requestGone_ = descendant.destroyed.connect([this] { request_ = nullptr; });
    const Rect b = descendant.bounds();
    if (arranged_ && (b.w > 0 || b.h > 0)) applyOffset(revealOffset(b));
    invalidateLayout();  // the request is consumed by the next arrange
    return *this;
}

bool ScrollArea::bar(int axis, Bar& out) const {
    const Rect v = bounds();
    const bool scrolls = axis ? vertical_ : horizontal_;
    const float content = axis ? content_.h : content_.w;
    const float view = axis ? v.h : v.w;
    if (!scrolls || !(content > view) || !(view > 0)) return false;
    const bool other = axis ? horizontal_ && content_.w > v.w : vertical_ && content_.h > v.h;
    const float trackLen = view - 2 * kBarInset - (other ? kBarThickness + kBarInset : 0.f);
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
    return true;
}

// The bars are mouse and pen controls; for touch they only indicate.
bool ScrollArea::claimsPointerAt(Vec2 p, PointerType type) const {
    if (type == PointerType::Touch) return flinging();
    Bar b;
    return (bar(1, b) && b.track.contains(p)) || (bar(0, b) && b.track.contains(p));
}

// The tracks (part "track", looked up by name: a subclass lists its own parts, "thumb" first),
// then the thumbs over them, of the bars that show.
void ScrollArea::paintOverChildren(Painter& p) {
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
    if (auto* p = std::get_if<PointerEvent>(&e)) return handlePointer(*p);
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
        Vec2 next = offset_;
        // +y scrolls the content up (toward its start), +x to the right.
        if (horizontal_) next.x += s->delta.x * kWheelStep;
        if (vertical_) next.y -= s->delta.y * kWheelStep;
        return userScroll(next);
    }
    return false;
}

bool ScrollArea::lineScroll(Key key, bool plain) {
    if (!plain || !hasFocus()) return false;  // from a focused descendant: spatial navigation's
    Vec2 next = offset_;
    switch (key) {
    case Key::Up: if (!vertical_) return false; next.y -= kLineStep; break;
    case Key::Down: if (!vertical_) return false; next.y += kLineStep; break;
    case Key::Left: if (!horizontal_) return false; next.x -= kLineStep; break;
    case Key::Right: if (!horizontal_) return false; next.x += kLineStep; break;
    default: return false;
    }
    return userScroll(next);
}

bool ScrollArea::handleKey(const KeyEvent& k) {
    if (!k.down) return false;
    if (lineScroll(k.key, !k.mods.shift && !k.mods.ctrl && !k.mods.alt && !k.mods.super)) return true;
    const int axis = vertical_ ? 1 : horizontal_ ? 0 : -1;
    if (axis < 0) return false;
    const float page = pageAmount(axis);
    Vec2 next = offset_;
    const float now = axisOf(offset_, axis);
    switch (k.key) {
    case Key::PageDown: setAxis(next, axis, now + page); break;
    case Key::PageUp: setAxis(next, axis, now - page); break;
    case Key::Home: setAxis(next, axis, 0); break;
    case Key::End: setAxis(next, axis, axis ? content_.h : content_.w); break;
    default: return false;
    }
    return userScroll(next);
}

float ScrollArea::pageAmount(int axis) const {
    const float view = axis ? bounds().h : bounds().w;
    return std::max(view - kPageMargin, view * 0.5f);
}

void ScrollArea::forgetTouch(PointerType type, std::uint64_t id) {
    std::erase_if(touches_, [&](const Touch& t) { return t.type == type && t.id == id; });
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
    const bool alongX = horizontal_ && content_.w > bounds().w && std::abs(d.x) > slop;
    const bool alongY = vertical_ && content_.h > bounds().h && std::abs(d.y) > slop;
    return alongX || alongY;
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
            stopFling();
            if (!panning_) samples_.clear();
            if (!panning_ && context()) samples_.push_back({context()->time(), p.pos});
            if (track != touches_.end()) touches_.erase(track);
            if (samePan()) panning_ = false;  // a stale pan whose capture was dropped
            // Bounded: a track whose Up never bubbled here goes when 16 newer ones exist.
            if (touches_.size() >= kMaxTouches) touches_.erase(touches_.begin());
            touches_.push_back({p.type, p.pointerId, p.pos, offset_});
            return false;  // the bars do not take touch
        }
        stopFling();  // delivered all the same
        if (p.button != 0) return false;
        // A Down that bubbled here unconsumed focuses the viewport (unless focus is already inside).
        if (focusable()) {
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
                dragStart_ = at;
                dragStartOffset_ = axisOf(offset_, axis);
            } else {
                const float page = pageAmount(axis);
                const float thumbStart = axis ? b.thumb.y : b.thumb.x;
                Vec2 next = offset_;
                setAxis(next, axis, axisOf(offset_, axis) + (at < thumbStart ? -page : page));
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
            Bar b;
            if (!bar(dragAxis_, b)) return true;
            const float travel = dragAxis_ ? b.track.h - b.thumb.h : b.track.w - b.thumb.w;
            if (!(travel > 0)) return true;
            Vec2 next = offset_;
            setAxis(next, dragAxis_, dragStartOffset_ + (axisOf(p.pos, dragAxis_) - dragStart_) * b.range / travel);
            userScroll(next);
            return true;
        }
        if (track == touches_.end()) return false;
        if (samePan()) {
            if (!holdsCapture(p)) {
                panning_ = false;
                return false;
            }
        } else {
            if (panning_) return false;  // one finger pans at a time
            // A Move that bubbled here: start panning once it leaves the slop along an axis
            // that can scroll.
            if (!panWouldStart(p)) return false;
            if (!capturePointer(p)) return false;
            panning_ = true;
            panType_ = p.type;
            panId_ = p.pointerId;
        }
        if (context()) {
            samples_.push_back({context()->time(), p.pos});
            if (samples_.size() > 64) samples_.erase(samples_.begin());
        }
        userScroll(track->startOffset + (track->start - p.pos));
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
            if (p.action == PointerAction::Up && context()) {
                // Velocity of the content: opposite to the finger's, over the last window.
                const double now = context()->time();
                std::size_t first = samples_.size();
                for (std::size_t i = 0; i < samples_.size(); ++i)
                    if (samples_[i].t >= now - kFlingSampleWindow - 1e-9) { first = i; break; }
                if (samples_.size() - first >= 2) {
                    const Sample& a = samples_[first];
                    const Sample& z = samples_.back();
                    // A rest before lifting slows the fling; the first frame of it is the
                    // Up's own delivery delay, so it does not count.
                    const double span = z.t - a.t + std::max(0.0, now - z.t - kFlingFrame);
                    if (span > 0) {
                        Vec2 v{horizontal_ ? static_cast<float>((a.pos.x - z.pos.x) / span) : 0.f,
                               vertical_ ? static_cast<float>((a.pos.y - z.pos.y) / span) : 0.f};
                        const float speed = std::hypot(v.x, v.y);
                        if (speed >= kFlingMinSpeed) {
                            const float k = std::min(1.f, kFlingMaxSpeed / speed);
                            startFling({v.x * k, v.y * k});
                        }
                    }
                }
            }
            samples_.clear();
            // The Up stops here, so the enclosing ScrollAreas would keep this finger's track.
            for (Widget* a = parent(); a; a = a->parent())
                if (auto* outer = dynamic_cast<ScrollArea*>(a)) outer->forgetTouch(p.type, p.pointerId);
            return true;
        }
        return false;
    }
    case PointerAction::Leave: return false;
    }
    return false;
}

}  // namespace wb
