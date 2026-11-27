#include "widgetbox/world_anchor.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

#include "layout_detail.hpp"
#include "widgetbox/context.hpp"

namespace wb {

namespace {

constexpr float kInf = std::numeric_limits<float>::infinity();
// Anchored widgets are measured unbounded: their natural size, never the layer's.
constexpr Size kUnbounded{kInf, kInf};

bool finite(Vec2 v) { return std::isfinite(v.x) && std::isfinite(v.y); }
float finiteOr(float v, float fallback) { return std::isfinite(v) ? v : fallback; }

// 0 at <= nearD, 1 at >= farD; 0 for a pair that is off (not finite, or near not below far).
float ramp(float d, float nearD, float farD) {
    if (!(std::isfinite(nearD) && std::isfinite(farD) && nearD < farD)) return 0.f;
    return std::clamp((d - nearD) / (farD - nearD), 0.f, 1.f);
}

}  // namespace

namespace detail {

AnchorSlot::AnchorSlot(WorldAnchorLayer& l, const WorldAnchor& a) : anchor(a), layer(&l) {
    setHitTestVisible(false);
    setVisible(false, Transition::Immediate);  // shown once projected
}

AnchorSlot::~AnchorSlot() {
    if (layer) layer->forget(*this);
}

Size AnchorSlot::measure(Size available) {
    Widget* c = content();
    if (!c || !c->visible()) return {0, 0};
    return detail::preferredSize(*c, available);
}

void AnchorSlot::arrange(Rect r) {
    Widget::arrange(r);
    if (Widget* c = content(); c && c->visible()) c->arrangeCached(r);
}

void AnchorSlot::childDetached(Widget&) {
    // Runs no user code: the removal waits for afterLayout.
    requestAfterLayout();
}

void AnchorSlot::afterLayout() {
    if (!content() && parent()) remove(Transition::Immediate);
}

}  // namespace detail

WorldAnchorLayer::WorldAnchorLayer() { setHitTestVisible(false); }

WorldAnchorLayer::~WorldAnchorLayer() {
    if (alive_) *alive_ = false;
    // Destroyed without teardown, the slots outlive this body: they must not call back.
    for (const auto& c : children())
        if (auto* s = dynamic_cast<detail::AnchorSlot*>(c.get())) s->layer = nullptr;
}

WorldAnchorLayer& WorldAnchorLayer::setProjector(WorldProjector p) {
    // A running reproject() holds its own reference, so replacing the projector from inside it
    // destroys nothing that is executing.
    projector_ = p ? std::make_shared<const WorldProjector>(std::move(p)) : nullptr;
    return *this;
}

detail::AnchorSlot* WorldAnchorLayer::slotOf(const Widget& w) const {
    auto* s = dynamic_cast<detail::AnchorSlot*>(w.parent());
    return s && s->parent() == this && s->layer == this && s->content() == &w ? s : nullptr;
}

bool WorldAnchorLayer::setAnchor(const Widget& w, const WorldAnchor& a) {
    detail::AnchorSlot* s = slotOf(w);
    if (!s) return false;
    s->anchor = a;
    place(*s, true);
    return true;
}

bool WorldAnchorLayer::setAnchorPosition(const Widget& w, Vec3 p) {
    detail::AnchorSlot* s = slotOf(w);
    if (!s) return false;
    s->anchor.position = p;
    return true;
}

const WorldAnchor* WorldAnchorLayer::anchorOf(const Widget& w) const {
    const detail::AnchorSlot* s = slotOf(w);
    return s ? &s->anchor : nullptr;
}

std::size_t WorldAnchorLayer::anchorCount() const {
    std::size_t n = 0;
    for (const auto& c : children())
        if (auto* s = dynamic_cast<const detail::AnchorSlot*>(c.get()); s && s->content()) ++n;
    return n;
}

void WorldAnchorLayer::forget(detail::AnchorSlot& s) {
    for (auto*& p : scratch_)
        if (p == &s) p = nullptr;
}

void WorldAnchorLayer::childDetached(Widget& child) {
    if (auto* s = dynamic_cast<detail::AnchorSlot*>(&child)) {
        forget(*s);
        s->layer = nullptr;
    }
}

void WorldAnchorLayer::reproject() {
    if (reprojecting_) return;  // from inside the projector: the running pass covers it
    if (!alive_) alive_ = std::make_shared<bool>(true);
    const std::shared_ptr<bool> alive = alive_;
    reprojecting_ = true;
    struct Reset {
        WorldAnchorLayer* layer;
        const bool& alive;
        ~Reset() {
            if (alive) layer->reprojecting_ = false;
        }
    } reset{this, *alive};
    scratch_.clear();  // keeps its capacity
    for (const auto& c : children())
        if (auto* s = dynamic_cast<detail::AnchorSlot*>(c.get())) scratch_.push_back(s);
    // Kept alive through the calls, whatever the projector does to this layer.
    const std::shared_ptr<const WorldProjector> projector = projector_;
    for (std::size_t i = 0; i < scratch_.size(); ++i) {
        detail::AnchorSlot* s = scratch_[i];
        if (!s) continue;
        const Widget* c = s->content();
        if (!c || !c->visible()) continue;
        if (projector) {
            const Vec3 at = s->anchor.position;
            std::optional<Projection> p = (*projector)(at);  // user code
            if (!*alive) return;
            s = scratch_[i];  // null if the projector destroyed it
            if (!s) continue;
            s->projection = p;
        } else {
            s->projection.reset();
        }
        place(*s, true);  // hiding may run blurred handlers
        if (!*alive) return;
    }
}

void WorldAnchorLayer::place(detail::AnchorSlot& s, bool mayToggle) {
    const WorldAnchor& a = s.anchor;
    const Window* win = window();
    const Widget* content = s.content();
    std::optional<Vec2> target;
    float d = 0;
    if (s.projection && win && content) {
        const Projection& p = *s.projection;
        d = p.distance;
        const bool valid = !std::isnan(p.viewport.x) && !std::isnan(p.viewport.y) && !std::isnan(d);
        if (valid && !(d > a.maxDistance) && !p.behind) {
            // Edge mode behaves as Hide until edge indicators exist.
            const Size ls = win->layoutSize();
            const std::optional<Vec2> t = mapFromWindow({p.viewport.x * ls.w, p.viewport.y * ls.h});
            const Rect b = bounds();
            if (t && finite(*t) && t->x >= b.x && t->x <= b.x + b.w && t->y >= b.y && t->y <= b.y + b.h)
                target = t;
        }
    }
    if (!target) {
        s.placedOnScreen = false;
        if (!s.visible()) return;
        if (mayToggle) {
            s.setVisible(false, Transition::Immediate);  // may run blurred handlers
        } else {
            togglePending_ = true;
            requestAfterLayout();
        }
        return;
    }
    if (!s.visible()) {
        if (!mayToggle) {
            togglePending_ = true;
            requestAfterLayout();
            return;
        }
        s.setVisible(true, Transition::Immediate);
        // Laid out now so this frame draws it at its size; the next layout pass hits the caches.
        const Size sz = s.measureCached(kUnbounded);
        s.arrangeCached({0, 0, sz.w, sz.h});
    }
    const float minScale = std::isfinite(a.minScale) && a.minScale >= 0 ? a.minScale : 1.f;
    const float scale = 1.f + (minScale - 1.f) * ramp(d, a.scaleNear, a.scaleFar);
    const float alpha = 1.f - ramp(d, a.fadeNear, a.fadeFar);
    const Vec2 pivot{finiteOr(a.pivot.x, 0.f), finiteOr(a.pivot.y, 0.f)};
    const Vec2 offset{finiteOr(a.offset.x, 0.f), finiteOr(a.offset.y, 0.f)};
    const Rect b = s.bounds();
    const Vec2 translate = *target + offset - Vec2{pivot.x * b.w, pivot.y * b.h} - Vec2{b.x, b.y};
    if (!finite(translate)) {  // a huge offset: nothing sensible to draw
        s.placedOnScreen = false;
        if (mayToggle) {
            s.setVisible(false, Transition::Immediate);
        } else {
            togglePending_ = true;
            requestAfterLayout();
        }
        return;
    }
    s.placedOnScreen = true;
    s.setRenderTransform({.translate = translate, .scale{scale, scale}, .rotate = 0, .origin = pivot});
    s.setOpacity(alpha);
}

WorldAnchorLayer& WorldAnchorLayer::setEdgeInset(float units) {
    if (!std::isfinite(units) || units < 0 || units == edgeInset_) return *this;
    edgeInset_ = units;
    invalidateLayout();
    return *this;
}

bool WorldAnchorLayer::onScreen(const Widget& w) const {
    const detail::AnchorSlot* s = slotOf(w);
    return s && s->visible() && s->placedOnScreen;
}

bool WorldAnchorLayer::atEdge(const Widget&) const {
    return false;  // edge indicators: Task 3
}

float WorldAnchorLayer::edgeAngle(const Widget&) const {
    return std::numeric_limits<float>::quiet_NaN();  // edge indicators: Task 3
}

Size WorldAnchorLayer::measure(Size available) {
    auto axis = [](float v) { return std::isfinite(v) && v > 0 ? v : 0.f; };
    return {axis(available.w), axis(available.h)};
}

void WorldAnchorLayer::arrange(Rect r) {
    Widget::arrange(r);
    for (const auto& c : children()) {
        auto* s = dynamic_cast<detail::AnchorSlot*>(c.get());
        if (!s) {  // a plain child fills the layer
            if (c->visible()) c->arrangeCached(r);
            continue;
        }
        if (s->visible()) {
            const Size sz = s->measureCached(kUnbounded);
            s->arrangeCached({0, 0, sz.w, sz.h});
        }
        place(*s, false);  // from the cached projection: never projects
    }
}

void WorldAnchorLayer::afterLayout() {
    if (!std::exchange(togglePending_, false)) return;
    if (reprojecting_) return;  // the running reproject() places every slot
    // Inside the layout's dispatch scope removals are deferred; an index keeps a handler's
    // moveTo from invalidating the walk.
    for (std::size_t i = 0; i < children().size(); ++i)
        if (auto* s = dynamic_cast<detail::AnchorSlot*>(children()[i].get())) place(*s, true);
}

std::span<const std::string_view> WorldAnchorLayer::styleParts() const {
    static constexpr std::string_view kParts[] = {"arrow"};
    return kParts;
}

void WorldAnchorLayer::paintContent(Painter&) {
    // The edge arrows (part "arrow") are drawn here once edge indicators exist (Task 3).
}

}  // namespace wb
