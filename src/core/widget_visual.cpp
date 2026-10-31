#include <algorithm>
#include <atomic>
#include <cmath>
#include <optional>
#include <type_traits>
#include <variant>

#include "animation_detail.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

namespace detail {
void WidgetVisualDeleter::operator()(WidgetVisual* v) const noexcept { delete v; }
namespace {
// Relaxed: a count for tests, and Contexts may live on different threads.
std::atomic<std::uint64_t> inversions{0};
}  // namespace

std::optional<Affine2> invertCounted(const Affine2& m) {
    inversions.fetch_add(1, std::memory_order_relaxed);
    return m.inverted();
}

std::uint64_t transformInversions() { return inversions.load(std::memory_order_relaxed); }

bool chainTransformed(const Widget& w) {
    for (const Widget* x = &w; x; x = x->parent())
        if (!x->renderTransform().isIdentity()) return true;
    return false;
}

bool handleInFrame(Widget& w, const Event& e) {
    return std::visit(
        [&](const auto& ev) -> bool {
            using T = std::decay_t<decltype(ev)>;
            if constexpr (std::is_same_v<T, PointerEvent> || std::is_same_v<T, ScrollEvent>) {
                if (!chainTransformed(w)) return w.handleEvent(e);  // bit-identical
                const std::optional<Vec2> p = w.mapFromWindow(ev.pos);
                if (!p) return false;  // nothing reaches a widget through a singular transform
                T local = ev;
                local.pos = *p;
                return w.handleEvent(Event{local});
            } else {
                return w.handleEvent(e);
            }
        },
        e);
}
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

// One level at a time, root first, so that a widget is unreachable exactly when one level of its
// chain is singular: the rule paintTree and hit-testing use. An identity chain returns the point
// untouched.
std::optional<Vec2> Widget::mapFromWindow(Vec2 windowPoint) const {
    struct Walk {
        static bool into(const Widget& w, Vec2& p) {
            if (w.parent_ && !into(*w.parent_, p)) return false;
            if (auto own = ownMatrix(w.visual_.get(), w.bounds_)) {
                const std::optional<Affine2> inv = detail::invertCounted(*own);
                if (!inv) return false;
                p = inv->map(p);
            }
            return true;
        }
    };
    Vec2 p = windowPoint;
    if (!Walk::into(*this, p)) return std::nullopt;
    return p;
}

Vec2 Widget::mapToWindow(Vec2 p) const {
    const Affine2 m = windowTransform();
    return m.isIdentity() ? p : m.map(p);
}

bool Widget::visibleAt(Vec2 windowPoint) const {
    if (window_) {
        const Size s = window_->layoutSize();
        if (!Rect{0, 0, s.w, s.h}.contains(windowPoint)) return false;
    }
    // The point goes down the chain root first; each clipping ancestor tests it in its own frame,
    // so a rotated clip is exact (visibleBounds() only has its bounding box).
    struct Walk {
        static bool into(const Widget& w, Vec2& p) {
            if (!w.visible_) return false;
            if (const Widget* up = w.parent_) {
                if (!into(*up, p)) return false;
                if (up->clipsChildren() && !up->childClipRect().contains(p)) return false;
            }
            if (auto own = ownMatrix(w.visual_.get(), w.bounds_)) {
                const std::optional<Affine2> inv = detail::invertCounted(*own);
                if (!inv) return false;
                p = inv->map(p);
            }
            return true;
        }
    };
    Vec2 p = windowPoint;
    return Walk::into(*this, p) && bounds_.contains(p);
}

// visibleBounds() through a transformed chain (widget.cpp keeps the untransformed path): the
// window's rect and each clipping ancestor's childClipRect(), mapped down level by level as
// bounding boxes into this widget's frame.
Rect Widget::visibleBoundsTransformed() const {
    struct Walk {
        // False when w or an ancestor is hidden or a level is singular. clip: nullopt is unbounded.
        static bool clipIn(const Widget& w, std::optional<Rect>& clip) {
            if (!w.visible_) return false;
            if (const Widget* up = w.parent_) {
                if (!clipIn(*up, clip)) return false;
                if (up->clipsChildren())
                    clip = clip ? clip->intersect(up->childClipRect()) : up->childClipRect();
            } else if (w.window_) {
                const Size s = w.window_->layoutSize();
                clip = Rect{0, 0, s.w, s.h};
            }
            if (auto own = ownMatrix(w.visual_.get(), w.bounds_)) {
                const std::optional<Affine2> inv = detail::invertCounted(*own);
                if (!inv) return false;
                if (clip) clip = inv->mapBounds(*clip);
            }
            return true;
        }
    };
    std::optional<Rect> clip;
    if (!Walk::clipIn(*this, clip)) return {bounds_.x, bounds_.y, 0, 0};
    return clip ? bounds_.intersect(*clip) : bounds_;
}

Rect Widget::mapRectToWindow(Rect r) const {
    const Affine2 m = windowTransform();
    return m.isIdentity() ? r : m.mapBounds(r);
}

}  // namespace wb
