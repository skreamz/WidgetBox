#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <string>
#include <utility>

#include "access_format.hpp"
#include "hold_hook.hpp"
#include "mirror.hpp"
#include "number_detail.hpp"
#include "own_text.hpp"
#include "skin_paint.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/widgets.hpp"

namespace wb {

namespace {
constexpr float kThumb = 16;
constexpr float kTrackH = 4;
constexpr float kSliderLength = 160, kSliderBreadth = 20;
constexpr double kSweepFrame = 1.0 / 60;  // the indeterminate ProgressBar's repaint period
constexpr float kSweepFraction = 0.3f;    // its segment's width, as a fraction of the track

constexpr std::array<std::string_view, 3> kSliderParts{"track", "fill", "thumb"};
constexpr std::array<std::string_view, 1> kBarParts{"fill"};

// Whether a part's shadow draws (shared by paint and inkBounds).
bool showsShadow(const Style& s) {
    return s.shadow && s.shadow->color.a > 0 && std::isfinite(s.shadow->blur) &&
           std::isfinite(s.shadow->offset.x) && std::isfinite(s.shadow->offset.y);
}

bool finiteSpan(float a, float b) { return std::isfinite(a) && std::isfinite(b) && std::isfinite(b - a); }
}  // namespace

Slider::Slider(float min, float max, float value) {
    if (!finiteSpan(std::min(min, max), std::max(min, max))) { min = 0; max = 1; }
    min_ = std::min(min, max);
    max_ = std::max(min, max);
    value_ = clampSnap(std::isfinite(value) ? value : min_);
}

float Slider::clampSnap(float v) const {
    v = std::clamp(v, min_, max_);
    if (step_ > 0) {
        const float n = std::round((v - min_) / step_);
        v = min_ + n * step_;
        if (!std::isfinite(v)) v = min_;
        v = std::clamp(v, min_, max_);
    }
    return v;
}

Slider& Slider::setRange(float min, float max) {
    const float lo = std::min(min, max), hi = std::max(min, max);
    if (!finiteSpan(lo, hi)) return *this;  // also catches NaN (std::min/max are unreliable there)
    min_ = lo;
    max_ = hi;
    const float v = clampSnap(value_);
    if (v != value_) value_ = v;
    invalidatePaint();
    return *this;
}

Slider& Slider::setValue(float v) {
    if (std::isnan(v)) return *this;
    v = clampSnap(v);
    if (v != value_) { value_ = v; invalidatePaint(); }
    return *this;
}

Slider& Slider::setStep(float step) {
    step_ = (std::isfinite(step) && step > 0) ? step : 0;
    const float v = clampSnap(value_);
    if (v != value_) { value_ = v; invalidatePaint(); }
    return *this;
}

void Slider::userSet(float v, bool tell) {
    const float before = value_;
    setValue(v);
    if (value_ == before) return;
    // Step before user code: once per key press or increment, and during a drag only for a
    // stepped slider (each landing on another step; an unstepped drag moves continuously).
    std::optional<Context::DispatchGuard> guard;  // a handler's removal waits for `changed`
    if (Context* c = context(); c && tell) {
        guard.emplace(*c);
        c->emitFeedback(UiFeedback::Step, this);
    }
    changed.emit(value_);
}

// --- Slider edits: one from editBegun to editEnded ---

void Slider::beginEdit() {
    editing_ = true;
    editStart_ = value_;
    editBegun.emit();
}

void Slider::finishEdit(bool commit) {
    endOwed_.reset();
    if (!std::exchange(editing_, false) || removalPendingFor(*this)) return;
    editEnded.emit(commit);
}

void Slider::oweEnd(bool commit) {
    if (!editing_) return;
    endOwed_ = commit;
    requestAfterLayout();
}

void Slider::afterLayout() {
    if (endOwed_) finishEdit(*endOwed_);
}

bool Slider::settleEnd() {
    if (!endOwed_) return true;
    // A handler's removal waits until the slider has been looked at (a host may send the key itself).
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    finishEdit(*endOwed_);
    return !removalPendingFor(*this) && enabled();
}

template <class F>
void Slider::wholeEdit(F change) {
    std::optional<Context::DispatchGuard> guard;  // a handler's removal waits for the end
    if (Context* c = context()) guard.emplace(*c);
    try {
        beginEdit();
        if (!removalPendingFor(*this)) change();
    } catch (...) {
        oweEnd(true);
        throw;
    }
    finishEdit(true);
}

void Slider::stepTo(float v) {
    if (clampSnap(v) == value_) return;
    // During a drag, or from a handler of another step: part of that edit.
    if (editing_) userSet(v, !dragging_ || cancelled_ || step_ > 0);
    else wholeEdit([&] { userSet(v, true); });
}

bool Slider::cancelPointerGesture() {
    if (!dragging_ || cancelled_) return false;
    cancelled_ = true;
    const float before = value_;
    setValue(editStart_);
    try {
        if (value_ != before) changed.emit(value_);
    } catch (...) {
        oweEnd(false);
        throw;
    }
    finishEdit(false);
    return true;
}

void Slider::captureDropped(PointerType type, std::uint64_t pointerId) {
    if (!dragging_ || type != dragType_ || pointerId != dragId_) return;
    dragging_ = cancelled_ = false;
    if (!endOwed_) oweEnd(true);  // no user code here: editEnded(true) follows in afterLayout()
}

Slider& Slider::setValueText(std::function<std::string(float)> text) {
    valueText_ = std::move(text);
    notifyAccessibilityChanged();
    return *this;
}

float Slider::keyStep() const { return step_ > 0 ? step_ : (max_ - min_) / 100.f; }

Slider& Slider::setOrientation(Orientation o) {
    if (o == orientation_) return *this;
    orientation_ = o;
    invalidateLayout();
    invalidatePaint();
    return *this;
}

void Slider::setFromPoint(Vec2 pos) {
    pos.x = mirrored({pos.x, pos.y, 0, 0}).x;  // the point left to right, as c is
    const Rect c = bounds().inset(style().padding);
    float t = 0;
    if (vertical()) {  // the minimum is at the bottom
        const float span = c.h - kThumb;
        t = span > 0 ? (c.y + c.h - kThumb * 0.5f - pos.y) / span : 0.f;
    } else {
        const float span = c.w - kThumb;
        t = span > 0 ? (pos.x - (c.x + kThumb * 0.5f)) / span : 0.f;
    }
    t = std::isfinite(t) ? std::clamp(t, 0.f, 1.f) : 0.f;
    userSet(min_ + t * (max_ - min_), step_ > 0);
}

// A touch drag of a stepped slider ticks Selection each time it lands on another step.
void Slider::setFromPointTick(const PointerEvent& p) {
    const float before = value_;
    setFromPoint(p.pos);
    if (p.type == PointerType::Touch && step_ > 0 && value_ != before)
        if (Context* c = context()) c->haptic(HapticFeedback::Selection);
}

Size Slider::measure(Size) {
    const Insets pad = style().padding;
    const Size content = vertical() ? Size{kSliderBreadth, kSliderLength} : Size{kSliderLength, kSliderBreadth};
    return {content.w + pad.left + pad.right, content.h + pad.top + pad.bottom};
}

bool Slider::handleEvent(const Event& e) {
    if (auto* p = std::get_if<PointerEvent>(&e)) {
        switch (p->action) {
        case PointerAction::Down:
            if (p->button != 0) return false;
            // Another pointer than the dragging one is consumed without taking over, unless the
            // drag lost its capture (disabled or hidden meanwhile).
            if (dragging_ && (dragType_ != p->type || dragId_ != p->pointerId)) {
                PointerEvent first = *p;
                first.type = dragType_;
                first.pointerId = dragId_;
                if (holdsCapture(first)) return true;
            }
            dragging_ = cancelled_ = false;
            finishEdit(endOwed_.value_or(true));  // one whose end has not come yet
            // Its handler may have hidden, disabled or removed the slider (the capture is gone).
            if (removalPendingFor(*this)) return true;
            if (!capturePointer(*p)) {
                // A parent's own press, handed on: nothing of it can be followed, so it is a whole
                // edit now.
                if (enabled() && drawn()) wholeEdit([&] { setFromPointTick(*p); });
                return true;
            }
            detail::HoldHook::continuousDrag(*this);  // held still then dragged, it keeps dragging
            dragging_ = true;
            dragType_ = p->type;
            dragId_ = p->pointerId;
            beginEdit();
            if (removalPendingFor(*this) || !holdsCapture(*p)) return true;  // as above
            setFromPointTick(*p);
            return true;
        case PointerAction::Move:
            if (!dragging_) return false;
            if (dragType_ != p->type || dragId_ != p->pointerId) return false;
            if (!holdsCapture(*p)) {
                dragging_ = cancelled_ = false;
                finishEdit(endOwed_.value_or(true));
                return false;
            }
            if (!cancelled_) setFromPointTick(*p);
            return true;
        case PointerAction::Up:
        case PointerAction::Cancel:
            if (!dragging_ || dragType_ != p->type || dragId_ != p->pointerId) return false;
            dragging_ = cancelled_ = false;
            finishEdit(endOwed_.value_or(true));
            return true;
        default: return false;
        }
    }
    int dir = 0;      // -1 / +1 steps
    float mult = 1;
    int jump = 0;     // -1 min, +1 max
    if (auto* k = std::get_if<KeyEvent>(&e)) {
        if (!k->down) return false;
        switch (detail::sided(k->key, detail::rtl(*this))) {  // they go the way they point
        case Key::Left: if (vertical()) return false; dir = -1; break;
        case Key::Right: if (vertical()) return false; dir = 1; break;
        case Key::Up: if (!vertical()) return false; dir = 1; break;
        case Key::Down: if (!vertical()) return false; dir = -1; break;
        case Key::PageDown: dir = -1; mult = 10; break;
        case Key::PageUp: dir = 1; mult = 10; break;
        case Key::Home: jump = -1; break;
        case Key::End: jump = 1; break;
        default: return false;
        }
    } else if (auto* g = std::get_if<GamepadEvent>(&e)) {
        if (!g->down) return false;
        const bool v = vertical();
        const GamepadButton button = detail::sided(g->button, detail::rtl(*this));
        if (button == (v ? GamepadButton::DPadDown : GamepadButton::DPadLeft)) dir = -1;
        else if (button == (v ? GamepadButton::DPadUp : GamepadButton::DPadRight)) dir = 1;
        else return false;
    } else {
        return false;
    }
    if (!settleEnd()) return true;
    if (jump) stepTo(jump < 0 ? min_ : max_);
    else stepTo(value_ + static_cast<float>(dir) * mult * keyStep());
    return true;
}

Rect Slider::inkBounds() const {
    Rect r = Widget::inkBounds();
    const Style& s = partStyle(2);
    if (!showsShadow(s)) return r;
    // The thumb's shadow at either end of its travel: the offset quad grown by 1.5 * blur.
    const Rect c = detail::paddedBox(*this, style().padding);
    const float g = 1.5f * std::max(s.shadow->blur, 0.f);
    const Rect t = vertical()
                       ? Rect{c.x + (c.w - kThumb) * 0.5f + s.shadow->offset.x, c.y + s.shadow->offset.y, kThumb, c.h}
                       : Rect{c.x + s.shadow->offset.x, c.y + (c.h - kThumb) * 0.5f + s.shadow->offset.y, c.w, kThumb};
    const float x0 = std::min(r.x, t.x - g), y0 = std::min(r.y, t.y - g);
    const float x1 = std::max(r.x + r.w, t.x + t.w + g), y1 = std::max(r.y + r.h, t.y + t.h + g);
    return {x0, y0, x1 - x0, y1 - y0};
}

std::span<const std::string_view> Slider::styleParts() const { return kSliderParts; }

void Slider::paintContent(Painter& p) {
    const Rect c = bounds().inset(style().padding);
    // Worked out left to right, and each of the three parts reflected before it is drawn.
    const float span = max_ - min_;
    const float t = span > 0 ? std::clamp((value_ - min_) / span, 0.f, 1.f) : 0.f;
    const bool v = vertical();
    // The thumb's centre, and the track with the fill from the minimum's end to it.
    const float cx = v ? c.x + c.w * 0.5f : c.x + kThumb * 0.5f + t * std::max(0.f, c.w - kThumb);
    const float cy = v ? c.y + c.h - kThumb * 0.5f - t * std::max(0.f, c.h - kThumb) : c.y + c.h * 0.5f;
    const Rect track = mirrored(v ? Rect{cx - kTrackH * 0.5f, c.y, kTrackH, c.h}
                                  : Rect{c.x, cy - kTrackH * 0.5f, c.w, kTrackH});
    const Style& ts = partStyle(0);
    {
        detail::PartEffects fx(p, *this, 1, track, ts);
        detail::paintSkinOrFill(p, *this, 1, track, ts, ts.radius);
    }
    // The fill: its box is the track, its span the filled part.
    const Style& fs = partStyle(1);
    const Rect fill = mirrored(v ? Rect{cx - kTrackH * 0.5f, cy, kTrackH, std::max(0.f, c.y + c.h - cy)}
                                 : Rect{c.x, track.y, std::max(0.f, cx - c.x), kTrackH});
    if (fill.w > 0 && fill.h > 0) {
        detail::PartEffects fx(p, *this, 2, track, fs);
        detail::paintSkinOrFill(p, *this, 2, track, fs, fs.radius, fill);
    }
    const Style& th = partStyle(2);
    const Rect thumb = mirrored({cx - kThumb * 0.5f, cy - kThumb * 0.5f, kThumb, kThumb});
    detail::PartEffects fx(p, *this, 3, thumb, th);
    if (showsShadow(th))
        p.shadow(thumb, th.radius, th.shadow->blur, th.shadow->offset, th.shadow->color);
    detail::paintSkinOrFill(p, *this, 3, thumb, th, th.radius);
    if (th.border.a > 0 && th.borderWidth > 0) p.strokeRoundedRect(thumb, th.radius, th.borderWidth, th.border);
}

ProgressBar::~ProgressBar() { stopSweep(); }

ProgressBar& ProgressBar::setIndeterminate(bool on) {
    if (on == indeterminate_) return *this;
    indeterminate_ = on;
    if (!on) awaitingShow_ = false;
    invalidatePaint();
    syncSweep();
    return *this;
}

void ProgressBar::stopSweep() {
    if (Context* c = context()) c->cancelTimer(sweepTimer_);
    sweepTimer_ = TimerId::Invalid;
}

void ProgressBar::syncSweep() {
    Context* ctx = context();
    if (!indeterminate_ || !ctx || !drawn()) {
        stopSweep();
        // Hidden in a window: mark the layout stale once. Containers skip hidden children, so
        // the stale mark lasts until the first arrange after the show, which requests
        // afterLayout() and restarts the timer. Nothing runs per update meanwhile.
        if (indeterminate_ && window() && !awaitingShow_) {
            awaitingShow_ = true;
            invalidateLayout();
        }
        return;
    }
    awaitingShow_ = false;
    if (sweepTimer_ != TimerId::Invalid) return;
    // Cancelled by stopSweep (turning it off, hiding at the next tick, the destructor), so
    // `this` is alive whenever it fires.
    struct Tick {
        ProgressBar* self;
        void operator()() const {
            self->sweepTimer_ = TimerId::Invalid;
            self->invalidatePaint();
            self->syncSweep();
        }
    };
    sweepTimer_ = ctx->addTimer(kSweepFrame, Tick{this});
}

void ProgressBar::afterLayout() { syncSweep(); }

void ProgressBar::windowChanged(Window*) { syncSweep(); }

void ProgressBar::arrange(Rect r) {
    Widget::arrange(r);
    // A bar laid out (added, shown, resized) with no timer asks afterLayout() to start it.
    if (indeterminate_ && sweepTimer_ == TimerId::Invalid) requestAfterLayout();
}

ProgressBar& ProgressBar::setValue(float fraction) {
    if (std::isnan(fraction)) return *this;
    fraction = std::clamp(fraction, 0.f, 1.f);
    if (fraction != value_) { value_ = fraction; invalidatePaint(); }
    return *this;
}

Size ProgressBar::measure(Size) {
    const Insets pad = style().padding;
    return {160 + pad.left + pad.right, 6 + pad.top + pad.bottom};
}

std::span<const std::string_view> ProgressBar::styleParts() const { return kBarParts; }

void ProgressBar::paintContent(Painter& p) {
    // Spans are worked out left to right in `inner` and reflected; c is where the content box is.
    const Rect inner = bounds().inset(style().padding);
    const Rect c = mirrored(inner);
    const Style& fs = partStyle(0);
    if (indeterminate_) {
        syncSweep();  // scaled up from nothing: no layout tells it
        // The segment enters at the start and leaves at the end once per kSweepSeconds: left to
        // right its left edge travels from -0.3 to 1 of the track, clipped to the track.
        const Context* ctx = context();
        const double now = ctx ? ctx->time() : 0.0;
        const auto phase = static_cast<float>(std::fmod(now, kSweepSeconds) / kSweepSeconds);
        const float seg = c.w * kSweepFraction;
        const float left = inner.x - seg + phase * (c.w + seg);
        const float x0 = std::max(inner.x, left), x1 = std::min(inner.x + c.w, left + seg);
        if (x1 > x0 && c.h > 0) {
            detail::PartEffects fx(p, *this, 1, c, fs);
            detail::paintSkinOrFill(p, *this, 1, c, fs, fs.radius, mirrored({x0, c.y, x1 - x0, c.h}));
        }
        return;
    }
    // The fill: its box is the content, its span the value.
    const float w = c.w * value_;
    if (w > 0 && c.h > 0) {
        detail::PartEffects fx(p, *this, 1, c, fs);
        detail::paintSkinOrFill(p, *this, 1, c, fs, fs.radius, mirrored({inner.x, c.y, w, c.h}));
    }
}

// --- Accessibility ---------------------------------------------------------------------------

void Slider::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    out.actions.remove(AccessAction::Activate);  // activate() does nothing
    out.range = AccessRange{min_, max_, value_, step_};
    // The slider draws no text: the app's, else the value as a NumberField shows it by default.
    if (valueText_) out.value = valueText_(value_);
    else out.value = detail::showDecimal(static_cast<double>(value_), 3, detail::regionOf(*this).decimalSeparator);
    if (enabled()) {
        out.actions.add(AccessAction::Increment);
        out.actions.add(AccessAction::Decrement);
    }
}

// One key step through stepTo, as Right and Left (Up and Down when vertical) do: one edit when the
// value moves.
bool Slider::performAccessibilityAction(AccessAction action, const AccessArgs& args) {
    if (action != AccessAction::Increment && action != AccessAction::Decrement)
        return Widget::performAccessibilityAction(action, args);
    if (!enabled()) return false;
    if (!settleEnd()) return true;
    const float dir = action == AccessAction::Increment ? 1.f : -1.f;
    stepTo(value_ + dir * keyStep());
    return true;
}

void ProgressBar::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    if (indeterminate_) {
        out.value = detail::stringsOf(*this).get(StringId::ProgressBusy);
        return;
    }
    out.range = AccessRange{0, 1, value_, 0};
    detail::percentText(out.value, detail::stringsOf(*this), static_cast<int>(std::lround(value_ * 100.f)));
}

}  // namespace wb
