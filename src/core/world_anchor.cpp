#include "widgetbox/world_anchor.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <optional>
#include <utility>

#include "layout_detail.hpp"
#include "skin_paint.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/detail/render_plan.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/transform.hpp"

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
    // While the content's exit ghost plays it keeps its last size, so the slot is not culled.
    if (c && !c->visible() && c->exiting()) return {c->bounds().w, c->bounds().h};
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
        if (!c) continue;
        if (!c->visible()) {  // not projected; its slot hides (once any exit has ended)
            place(*s, true);  // hiding may run blurred handlers
            if (!*alive) return;
            continue;
        }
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

namespace {

// Coordinates beyond this are clamped (they then clamp to the edge): it keeps the ray math
// finite in double and in float.
constexpr float kHuge = 1e30f;
float clampHuge(float v) { return std::clamp(v, -kHuge, kHuge); }

bool contains(Rect r, Vec2 p) { return p.x >= r.x && p.x <= r.x + r.w && p.y >= r.y && p.y <= r.y + r.h; }

// Where an edge indicator goes: the slot's centre on the clamp rect's boundary, the arrow's
// centre on the boundary inflated by `arrowOut`, and the direction (Decisions "Edge indicators").
struct EdgePlace {
    Vec2 centre, arrow;
    float angle = 0;
};

EdgePlace edgePlace(Vec2 target, bool behind, Rect clamp, float arrowOut) {
    const double cx = static_cast<double>(clamp.x) + static_cast<double>(clamp.w) * 0.5;
    const double cy = static_cast<double>(clamp.y) + static_cast<double>(clamp.h) * 0.5;
    const double hw = static_cast<double>(clamp.w) * 0.5, hh = static_cast<double>(clamp.h) * 0.5;
    double dx = static_cast<double>(target.x) - cx, dy = static_cast<double>(target.y) - cy;
    // Behind the camera: turn around, so the ray points down, keeping its side.
    if (behind) dy = std::fabs(dy) + static_cast<double>(clamp.h);
    if (std::hypot(dx, dy) < 1e-4) {
        dx = 0;
        dy = 1;
    }
    auto along = [&](double ex, double ey) {
        double t = std::numeric_limits<double>::infinity();
        if (dx != 0) t = std::min(t, ex / std::fabs(dx));
        if (dy != 0) t = std::min(t, ey / std::fabs(dy));
        return Vec2{static_cast<float>(cx + dx * t), static_cast<float>(cy + dy * t)};
    };
    const double out = static_cast<double>(arrowOut);
    return {along(hw, hh), along(hw + out, hh + out),
            static_cast<float>(std::atan2(dy, dx) * 180.0 / std::numbers::pi)};
}

// `c` moved so [c - half, c + half] lies in [lo, hi]; the middle when it cannot.
float fitInside(float c, float half, float lo, float hi) {
    if (hi - lo < 2.f * half) return (lo + hi) * 0.5f;
    return std::clamp(c, lo + half, hi - half);
}

}  // namespace

Rect WorldAnchorLayer::clampRect() const {
    const Rect r = bounds();
    Rect area = r;
    if (const Window* win = window()) {
        // The safe rect is in window layout units; the slots are placed in this frame.
        const Rect safe = win->safeRect();
        const auto tl = mapFromWindow({safe.x, safe.y});
        const auto br = mapFromWindow({safe.x + safe.w, safe.y + safe.h});
        if (tl && br && finite(*tl) && finite(*br)) {
            const Rect cut = r.intersect({std::min(tl->x, br->x), std::min(tl->y, br->y), std::fabs(br->x - tl->x),
                                          std::fabs(br->y - tl->y)});
            area = cut.empty() ? Rect{r.x, r.y, 0.f, 0.f} : cut;
        }
    }
    // Inset, keeping the centre when the inset is larger than the area.
    const float e = edgeInset_;
    auto axis = [e](float& pos, float& len) {
        if (len >= 2.f * e) {
            pos += e;
            len -= 2.f * e;
        } else {
            pos += len * 0.5f;
            len = 0.f;
        }
    };
    axis(area.x, area.w);
    axis(area.y, area.h);
    return area;
}

void WorldAnchorLayer::place(detail::AnchorSlot& s, bool mayToggle) {
    const WorldAnchor& a = s.anchor;
    const Window* win = window();
    const Widget* content = s.content();
    std::optional<Vec2> target;      // on screen: the target point in this frame
    std::optional<EdgePlace> edge;   // at the edge
    Rect edgeClamp{};                // the clamp rect, computed once for an Edge anchor
    float d = 0;
    if (content && !content->visible() && content->exiting()) {
        // The user's animated hide: the slot stays where it is so the exit ghost paints there
        // through its animation, but the anchor is neither on screen nor at the edge (its arrow
        // goes now). The slot hides once the exit has ended, at the next placement.
        if (s.placedAtEdge) invalidatePaint();
        s.placedOnScreen = false;
        s.placedAtEdge = false;
        s.edgeAngle = std::numeric_limits<float>::quiet_NaN();
        return;
    }
    // A hidden anchored widget is not placed: no edge arrow stays behind it.
    if (s.projection && win && content && content->visible()) {
        const Projection& p = *s.projection;
        d = p.distance;
        const bool valid = !std::isnan(p.viewport.x) && !std::isnan(p.viewport.y) && !std::isnan(d);
        if (valid && !(d > a.maxDistance)) {
            const Size ls = win->layoutSize();
            const Vec2 wp{clampHuge(p.viewport.x * ls.w), clampHuge(p.viewport.y * ls.h)};
            const std::optional<Vec2> t = mapFromWindow(wp);
            if (a.offscreen == Offscreen::Edge) {
                if (t && !std::isnan(t->x) && !std::isnan(t->y)) {
                    const Vec2 tc{clampHuge(t->x), clampHuge(t->y)};
                    edgeClamp = clampRect();
                    if (!p.behind && contains(edgeClamp, tc))
                        target = tc;
                    else
                        edge = edgePlace(tc, p.behind, edgeClamp, edgeInset_ * 0.5f);
                }
            } else if (!p.behind && t && finite(*t) && contains(bounds(), *t)) {
                target = t;
            }
        }
    }
    const bool wasAtEdge = s.placedAtEdge;
    const Vec2 oldArrow = s.arrowAt;
    const float oldAngle = s.edgeAngle;
    auto hide = [&] {
        s.placedOnScreen = false;
        s.placedAtEdge = false;
        s.edgeAngle = std::numeric_limits<float>::quiet_NaN();
        if (wasAtEdge) invalidatePaint();  // the arrow goes
        if (!s.visible()) return;
        if (mayToggle) {
            s.setVisible(false, Transition::Immediate);  // may run blurred handlers
        } else {
            togglePending_ = true;
            requestAfterLayout();
        }
    };
    if (!target && !edge) {
        hide();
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
    const Rect b = s.bounds();
    Vec2 translate, origin;
    if (edge) {
        // Centred on the edge point (pivot and offset ignored), the scaled box kept inside.
        const Rect clamp = edgeClamp;
        const Vec2 c{fitInside(edge->centre.x, b.w * scale * 0.5f, clamp.x, clamp.x + clamp.w),
                     fitInside(edge->centre.y, b.h * scale * 0.5f, clamp.y, clamp.y + clamp.h)};
        origin = {0.5f, 0.5f};
        translate = c - Vec2{b.w * 0.5f, b.h * 0.5f} - Vec2{b.x, b.y};
    } else {
        origin = {finiteOr(a.pivot.x, 0.f), finiteOr(a.pivot.y, 0.f)};
        const Vec2 offset{finiteOr(a.offset.x, 0.f), finiteOr(a.offset.y, 0.f)};
        translate = *target + offset - Vec2{origin.x * b.w, origin.y * b.h} - Vec2{b.x, b.y};
    }
    if (!finite(translate)) {  // a huge offset: nothing sensible to draw
        hide();
        return;
    }
    s.placedOnScreen = !edge;
    s.placedAtEdge = edge.has_value();
    if (edge) {
        s.edgeAngle = edge->angle;
        s.arrowAt = edge->arrow;
        // The arrow is this layer's paint: a move the slot's transform does not show repaints.
        if (!wasAtEdge || !(oldArrow == s.arrowAt) || !(oldAngle == s.edgeAngle)) invalidatePaint();
    } else {
        s.edgeAngle = std::numeric_limits<float>::quiet_NaN();
        if (wasAtEdge) invalidatePaint();
    }
    s.setRenderTransform({.translate = translate, .scale{scale, scale}, .rotate = 0, .origin = origin});
    s.setOpacity(alpha);
    // Faded out it stays shown, but takes no pointer and no focus (runs no user code).
    s.setInputExcluded(!(alpha > 0.f));
}

WorldAnchorLayer& WorldAnchorLayer::setEdgeInset(float units) {
    if (!std::isfinite(units) || units < 0 || units == edgeInset_) return *this;
    edgeInset_ = units;
    invalidateLayout();
    return *this;
}

bool WorldAnchorLayer::onScreen(const Widget& w) const {
    const detail::AnchorSlot* s = slotOf(w);
    return s && s->visible() && s->placedOnScreen && s->content()->visible();
}

bool WorldAnchorLayer::atEdge(const Widget& w) const {
    const detail::AnchorSlot* s = slotOf(w);
    return s && s->visible() && s->placedAtEdge && s->content()->visible();
}

float WorldAnchorLayer::edgeAngle(const Widget& w) const {
    return atEdge(w) ? slotOf(w)->edgeAngle : std::numeric_limits<float>::quiet_NaN();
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

void WorldAnchorLayer::paintContent(Painter& p) {
    // Under the slots: paintContent runs before the children.
    const Style* arrowStyle = nullptr;
    for (const auto& c : children()) {
        const auto* s = dynamic_cast<const detail::AnchorSlot*>(c.get());
        if (!s || !s->visible() || !s->placedAtEdge) continue;
        if (const Widget* w = s->content(); !w || !w->visible()) continue;
        const float alpha = s->opacity();
        if (!(alpha > 0.f)) continue;
        if (!arrowStyle) arrowStyle = &partStyle(0);
        const Vec2 at = s->arrowAt;
        const Rect box{at.x - kArrowSize * 0.5f, at.y - kArrowSize * 0.5f, kArrowSize, kArrowSize};
        p.pushTransform(Affine2::translation(at) * Affine2::rotation(s->edgeAngle) *
                        Affine2::translation({-at.x, -at.y}));
        if (alpha < 1.f) p.pushOpacity(alpha);
        // The default look: a triangle pointing along +x, its centroid on the arrow's centre.
        auto triangle = [&p, at, arrowStyle] {
            const float h = kArrowSize * 0.5f;
            const Vec2 pts[] = {{at.x + h, at.y}, {at.x - h * 0.5f, at.y + h}, {at.x - h * 0.5f, at.y - h}};
            const Vec2 uvs[] = {{0.5f, 0.5f}, {0.5f, 0.5f}, {0.5f, 0.5f}};
            p.imagePolygon(detail::kWhiteTexture, pts, uvs, arrowStyle->background);
        };
        detail::paintSkinOr(p, *this, 1, box, *arrowStyle, arrowStyle->background.a > 0, triangle);
        if (alpha < 1.f) p.popOpacity();
        p.popTransform();
    }
}

}  // namespace wb
