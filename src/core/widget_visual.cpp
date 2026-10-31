#include <algorithm>
#include <cmath>
#include <optional>

#include "animation_detail.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

namespace detail {
void WidgetVisualDeleter::operator()(WidgetVisual* v) const noexcept { delete v; }
}  // namespace detail

namespace {

bool finite(Vec2 v) { return std::isfinite(v.x) && std::isfinite(v.y); }

// The widget's own matrix, or nullopt when it has no transform (the identity).
std::optional<Affine2> ownMatrix(const detail::WidgetVisual* v, Rect bounds) {
    if (!v || v->transform.isIdentity()) return std::nullopt;
    return v->transform.matrix(bounds);
}

}  // namespace

detail::WidgetVisual& Widget::visual() {
    if (!visual_) visual_.reset(new detail::WidgetVisual);
    return *visual_;
}

void Widget::setRenderTransform(const RenderTransform& t) {
    if (!finite(t.translate) || !finite(t.scale) || !std::isfinite(t.rotate) || !finite(t.origin))
        return;
    if (visual_ ? visual_->transform == t : t == RenderTransform{}) return;
    visual().transform = t;
    invalidatePaint();
    if (window_) window_->hoverDirty_ = true;  // what is under a resting pointer may change
}

RenderTransform Widget::renderTransform() const { return visual_ ? visual_->transform : RenderTransform{}; }

void Widget::setOpacity(float alpha) {
    if (std::isnan(alpha)) return;
    const float a = std::clamp(alpha, 0.f, 1.f);
    if (a == opacity()) return;
    visual().opacity = a;
    invalidatePaint();  // opacity does not change hit-testing: the hover stays
}

float Widget::opacity() const { return visual_ ? visual_->opacity : 1.f; }

float Widget::effectiveOpacity() const {
    float o = 1;
    for (const Widget* w = this; w; w = w->parent_) o *= w->opacity();
    return o;
}

Affine2 Widget::windowTransform() const {
    Affine2 m{};
    for (const Widget* w = this; w; w = w->parent_)
        if (auto own = ownMatrix(w->visual_.get(), w->bounds_)) m = *own * m;
    return m;
}

std::optional<Vec2> Widget::mapFromWindow(Vec2 windowPoint) const {
    const Affine2 m = windowTransform();
    if (m.isIdentity()) return windowPoint;
    const auto inv = m.inverted();
    if (!inv) return std::nullopt;
    return inv->map(windowPoint);
}

Vec2 Widget::mapToWindow(Vec2 p) const {
    const Affine2 m = windowTransform();
    return m.isIdentity() ? p : m.map(p);
}

Rect Widget::mapRectToWindow(Rect r) const {
    const Affine2 m = windowTransform();
    return m.isIdentity() ? r : m.mapBounds(r);
}

}  // namespace wb
