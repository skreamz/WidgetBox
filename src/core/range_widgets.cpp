#include <algorithm>
#include <array>
#include <cmath>

#include "widgetbox/painter.hpp"
#include "widgetbox/widgets.hpp"

namespace wb {

namespace {
constexpr float kThumb = 16;
constexpr float kTrackH = 4;

constexpr std::array<std::string_view, 3> kSliderParts{"track", "fill", "thumb"};
constexpr std::array<std::string_view, 1> kBarParts{"fill"};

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

void Slider::userSet(float v) {
    const float before = value_;
    setValue(v);
    if (value_ != before) changed.emit(value_);
}

float Slider::keyStep() const { return step_ > 0 ? step_ : (max_ - min_) / 100.f; }

void Slider::setFromX(float x) {
    const Rect c = bounds().inset(style().padding);
    const float span = c.w - kThumb;
    float t = span > 0 ? (x - (c.x + kThumb * 0.5f)) / span : 0.f;
    t = std::isfinite(t) ? std::clamp(t, 0.f, 1.f) : 0.f;
    userSet(min_ + t * (max_ - min_));
}

Size Slider::measure(Size) {
    const Insets pad = style().padding;
    return {160 + pad.left + pad.right, 20 + pad.top + pad.bottom};
}

bool Slider::handleEvent(const Event& e) {
    if (auto* p = std::get_if<PointerEvent>(&e)) {
        switch (p->action) {
        case PointerAction::Down:
            if (p->button != 0) return false;
            capturePointer(*p);
            dragging_ = true;
            setFromX(p->pos.x);
            return true;
        case PointerAction::Move:
            if (!dragging_) return false;
            setFromX(p->pos.x);
            return true;
        case PointerAction::Up:
            if (p->button != 0 || !dragging_) return false;
            dragging_ = false;
            return true;
        case PointerAction::Cancel:
            dragging_ = false;
            return true;
        default: return false;
        }
    }
    int dir = 0;      // -1 / +1 steps
    float mult = 1;
    int jump = 0;     // -1 min, +1 max
    if (auto* k = std::get_if<KeyEvent>(&e)) {
        if (!k->down) return false;
        switch (k->key) {
        case Key::Left: dir = -1; break;
        case Key::Right: dir = 1; break;
        case Key::PageDown: dir = -1; mult = 10; break;
        case Key::PageUp: dir = 1; mult = 10; break;
        case Key::Home: jump = -1; break;
        case Key::End: jump = 1; break;
        default: return false;
        }
    } else if (auto* g = std::get_if<GamepadEvent>(&e)) {
        if (!g->down) return false;
        if (g->button == GamepadButton::DPadLeft) dir = -1;
        else if (g->button == GamepadButton::DPadRight) dir = 1;
        else return false;
    } else {
        return false;
    }
    if (jump) userSet(jump < 0 ? min_ : max_);
    else userSet(value_ + static_cast<float>(dir) * mult * keyStep());
    return true;
}

Rect Slider::inkBounds() const {
    Rect r = Widget::inkBounds();
    const Style& s = partStyle(2);
    if (s.shadow && s.shadow->color.a > 0 && std::isfinite(s.shadow->blur) && std::isfinite(s.shadow->offset.x) &&
        std::isfinite(s.shadow->offset.y)) {
        const float o = 1.5f * std::max(s.shadow->blur, 0.f) + std::max(std::abs(s.shadow->offset.x), std::abs(s.shadow->offset.y));
        const Rect b = bounds();
        const float x0 = std::min(r.x, b.x - kThumb * 0.5f - o), x1 = std::max(r.x + r.w, b.x + b.w + kThumb * 0.5f + o);
        const float y0 = std::min(r.y, b.y + (b.h - kThumb) * 0.5f - o);
        const float y1 = std::max(r.y + r.h, b.y + (b.h + kThumb) * 0.5f + o);
        r = {x0, y0, x1 - x0, y1 - y0};
    }
    return r;
}

std::span<const std::string_view> Slider::styleParts() const { return kSliderParts; }

void Slider::paintContent(Painter& p) {
    const Rect c = bounds().inset(style().padding);
    const float span = max_ - min_;
    const float t = span > 0 ? std::clamp((value_ - min_) / span, 0.f, 1.f) : 0.f;
    const float cx = c.x + kThumb * 0.5f + t * std::max(0.f, c.w - kThumb);
    const float cy = c.y + c.h * 0.5f;
    const Rect track{c.x, cy - kTrackH * 0.5f, c.w, kTrackH};
    const Style& ts = partStyle(0);
    if (ts.background.a > 0) p.fillRoundedRect(track, ts.radius, ts.background);
    const Style& fs = partStyle(1);
    const Rect fill{c.x, track.y, std::max(0.f, cx - c.x), kTrackH};
    if (fs.background.a > 0 && fill.w > 0) p.fillRoundedRect(fill, fs.radius, fs.background);
    const Style& th = partStyle(2);
    const Rect thumb{cx - kThumb * 0.5f, cy - kThumb * 0.5f, kThumb, kThumb};
    if (th.shadow && th.shadow->color.a > 0 && std::isfinite(th.shadow->blur))
        p.shadow(thumb, th.radius, th.shadow->blur, th.shadow->offset, th.shadow->color);
    if (th.background.a > 0) p.fillRoundedRect(thumb, th.radius, th.background);
    if (th.border.a > 0 && th.borderWidth > 0) p.strokeRoundedRect(thumb, th.radius, th.borderWidth, th.border);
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
    const Rect c = bounds().inset(style().padding);
    const Style& fs = partStyle(0);
    const float w = c.w * value_;
    if (fs.background.a > 0 && w > 0) p.fillRoundedRect({c.x, c.y, w, c.h}, fs.radius, fs.background);
}

}  // namespace wb
