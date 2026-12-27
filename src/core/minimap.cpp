#include "widgetbox/accessibility.hpp"
#include "access_format.hpp"
#include "widgetbox/minimap.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <string>

#include "convex.hpp"
#include "own_text.hpp"
#include "skin_paint.hpp"
#include "widgetbox/detail/render_plan.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/transform.hpp"

namespace wb {

namespace {

constexpr std::string_view kMinimapParts[] = {"player", "marker"};
constexpr detail::PartSlot kPlayerSlot = 1, kMarkerSlot = 2;
// The default player arrow, in layout units.
constexpr float kPlayerW = 12, kPlayerH = 14;

bool finite(Vec2 v) { return std::isfinite(v.x) && std::isfinite(v.y); }

std::uint8_t mulChannel(std::uint8_t a, std::uint8_t b) {
    return static_cast<std::uint8_t>((static_cast<unsigned>(a) * b + 127u) / 255u);
}
Color multiply(Color a, Color b) {
    return {mulChannel(a.r, b.r), mulChannel(a.g, b.g), mulChannel(a.b, b.b), mulChannel(a.a, b.a)};
}

// A rotation of `degrees` about `at` (clockwise on screen, as Affine2::rotation).
Affine2 rotationAbout(Vec2 at, float degrees) {
    return Affine2::translation(at) * Affine2::rotation(degrees) * Affine2::translation({-at.x, -at.y});
}

}  // namespace

Minimap& Minimap::setMap(TextureId tex, Rect worldBounds) {
    const bool good = std::isfinite(worldBounds.x) && std::isfinite(worldBounds.y) &&
                      std::isfinite(worldBounds.w) && std::isfinite(worldBounds.h) && worldBounds.w > 0 &&
                      worldBounds.h > 0;
    mapTex_ = good ? tex : TextureId::Invalid;
    mapBounds_ = good ? worldBounds : Rect{};
    invalidatePaint();
    return *this;
}

Minimap& Minimap::setView(Vec2 center, float headingDegrees) {
    bool changed = false;
    if (finite(center) && !(center == center_)) {
        center_ = center;
        changed = true;
    }
    if (std::isfinite(headingDegrees) && headingDegrees != heading_) {
        heading_ = headingDegrees;
        changed = true;
    }
    if (changed) invalidatePaint();
    return *this;
}

Minimap& Minimap::setRange(float worldRadius) {
    if (!std::isfinite(worldRadius) || !(worldRadius > 0) || worldRadius == range_) return *this;
    range_ = worldRadius;
    invalidatePaint();
    return *this;
}

Minimap& Minimap::setRotateWithHeading(bool on) {
    if (on == rotate_) return *this;
    rotate_ = on;
    invalidatePaint();
    return *this;
}

Minimap& Minimap::setShape(MinimapShape s) {
    if (s == shape_) return *this;
    shape_ = s;
    invalidatePaint();
    return *this;
}

Minimap::Entry* Minimap::find(MarkerId id) {
    auto it = std::ranges::lower_bound(markers_, id, {}, &Entry::id);
    return it != markers_.end() && it->id == id ? &*it : nullptr;
}

const Minimap::Entry* Minimap::find(MarkerId id) const { return const_cast<Minimap*>(this)->find(id); }

MarkerId Minimap::addMarker(const MinimapMarker& m) {
    const MarkerId id{nextId_++};
    markers_.push_back({id, m});
    invalidatePaint();
    return id;
}

bool Minimap::setMarker(MarkerId id, const MinimapMarker& m) {
    Entry* e = find(id);
    if (!e) return false;
    e->m = m;
    invalidatePaint();
    return true;
}

bool Minimap::moveMarker(MarkerId id, Vec2 world) {
    Entry* e = find(id);
    if (!e) return false;
    if (!(e->m.world == world)) {
        e->m.world = world;
        invalidatePaint();
    }
    return true;
}

bool Minimap::removeMarker(MarkerId id) {
    Entry* e = find(id);
    if (!e) return false;
    markers_.erase(markers_.begin() + (e - markers_.data()));
    invalidatePaint();
    return true;
}

void Minimap::clearMarkers() {
    if (markers_.empty()) return;
    markers_.clear();
    invalidatePaint();
}

const MinimapMarker* Minimap::marker(MarkerId id) const {
    const Entry* e = find(id);
    return e ? &e->m : nullptr;
}

Minimap::Frame Minimap::frame() const {
    Frame f;
    f.content = bounds().inset(style().padding);
    f.c = f.content.center();
    if (!(f.content.w > 0) || !(f.content.h > 0)) return f;  // radius 0: nothing but the background
    f.radius = std::min(f.content.w, f.content.h) * 0.5f;
    f.k = static_cast<double>(f.radius) / static_cast<double>(range_);
    if (rotate_) {
        const double a = static_cast<double>(heading_) * std::numbers::pi / 180.0;
        f.cosA = std::cos(a);
        f.sinA = std::sin(a);
    }
    return f;
}

Minimap::DVec Minimap::toLocal(const Frame& f, Vec2 world) const {
    // Turning by -heading brings the heading's direction (sin h, -cos h) to up (0, -1).
    const double dx = static_cast<double>(world.x) - static_cast<double>(center_.x);
    const double dy = static_cast<double>(world.y) - static_cast<double>(center_.y);
    const double rx = dx * f.cosA + dy * f.sinA, ry = -dx * f.sinA + dy * f.cosA;
    return {static_cast<double>(f.c.x) + f.k * rx, static_cast<double>(f.c.y) + f.k * ry};
}

Vec2 Minimap::toWorld(const Frame& f, Vec2 local) const {
    // Only called with a radius (so k > 0).
    const double lx = (static_cast<double>(local.x) - static_cast<double>(f.c.x)) / f.k;
    const double ly = (static_cast<double>(local.y) - static_cast<double>(f.c.y)) / f.k;
    return {static_cast<float>(static_cast<double>(center_.x) + lx * f.cosA - ly * f.sinA),
            static_cast<float>(static_cast<double>(center_.y) + lx * f.sinA + ly * f.cosA)};
}

Vec2 Minimap::worldToLocal(Vec2 world) const {
    const Frame f = frame();
    if (!(f.radius > 0)) return f.c;
    const DVec d = toLocal(f, world);
    return {static_cast<float>(d.x), static_cast<float>(d.y)};
}

Size Minimap::measure(Size) {
    const Insets pad = style().padding;
    return {160 + pad.left + pad.right, 160 + pad.top + pad.bottom};
}

std::span<const std::string_view> Minimap::styleParts() const { return kMinimapParts; }

void Minimap::paint(Painter& p) {
    if (shape_ == MinimapShape::Rect) return Widget::paint(p);  // the box, with the style radius
    // Circle: the background, border and shadow are a disc centred in the bounds, as wide as
    // their smaller side, whatever the style radius. A focus ring, when shown, follows the disc.
    const Style& s = style();
    const Rect b = bounds();
    const float d = std::max(std::min(b.w, b.h), 0.f);
    const Rect r{b.x + (b.w - d) * 0.5f, b.y + (b.h - d) * 0.5f, d, d};
    const float radius = d * 0.5f;
    if (s.shadow && s.shadow->color.a > 0 && std::isfinite(s.shadow->blur) && std::isfinite(s.shadow->offset.x) &&
        std::isfinite(s.shadow->offset.y))
        p.shadow(r, radius, s.shadow->blur, s.shadow->offset, s.shadow->color);
    detail::paintSkinOrFill(p, *this, 0, r, s, radius);
    if (s.borderWidth > 0 && s.border.a > 0) p.strokeRoundedRect(r, radius, s.borderWidth, s.border);
    paintContent(p);
    if (focusRingShows()) detail::paintFocusRing(p, *this, 0, r, radius, s);
}

void Minimap::paintContent(Painter& p) {
    const Frame f = frame();
    if (!(f.radius > 0)) return;
    const Vec2 c = f.c;
    // 1. The shape.
    shapePts_.clear();
    if (shape_ == MinimapShape::Circle) {
        const double rpx = static_cast<double>(f.radius) * static_cast<double>(p.scale());
        const double want = std::ceil(2.0 * std::numbers::pi * rpx / 6.0);
        const int n = static_cast<int>(std::clamp(std::isfinite(want) ? want : 24.0, 24.0, 128.0));
        for (int i = 0; i < n; ++i) {
            // From the top, clockwise on screen.
            const double a = 2.0 * std::numbers::pi * i / n - std::numbers::pi * 0.5;
            shapePts_.push_back({static_cast<float>(c.x + f.radius * std::cos(a)),
                                 static_cast<float>(c.y + f.radius * std::sin(a))});
        }
    } else {
        const Rect r = f.content;
        shapePts_.insert(shapePts_.end(), {{r.x, r.y}, {r.x + r.w, r.y}, {r.x + r.w, r.y + r.h}, {r.x, r.y + r.h}});
    }
    // 2. The map: the shape clipped to the map's world rect in this frame.
    if (mapTex_ != TextureId::Invalid) {
        const Rect b = mapBounds_;
        // The map's world rect cut to a box around the view twice the distance to the content's
        // corners, so a huge map stays in float range (and its quad keeps a finite area).
        const double reach = std::hypot(static_cast<double>(f.content.w), static_cast<double>(f.content.h)) / f.k;
        const double cx = center_.x, cy = center_.y;
        const double x0 = std::max(static_cast<double>(b.x), cx - reach);
        const double y0 = std::max(static_cast<double>(b.y), cy - reach);
        const double x1 = std::min(static_cast<double>(b.x) + static_cast<double>(b.w), cx + reach);
        const double y1 = std::min(static_cast<double>(b.y) + static_cast<double>(b.h), cy + reach);
        const auto fx0 = static_cast<float>(x0), fy0 = static_cast<float>(y0);
        const auto fx1 = static_cast<float>(x1), fy1 = static_cast<float>(y1);
        const Vec2 corners[] = {{fx0, fy0}, {fx1, fy0}, {fx1, fy1}, {fx0, fy1}};
        Vec2 quad[4];
        bool ok = x1 > x0 && y1 > y0;
        for (int i = 0; i < 4; ++i) {
            const DVec d = toLocal(f, corners[i]);
            quad[i] = {static_cast<float>(d.x), static_cast<float>(d.y)};
            ok = ok && finite(quad[i]);
        }
        // The shape as the subject: wholly inside the map, it comes back as it is.
        if (ok) detail::clipConvex(shapePts_, quad, clipped_);
        if (ok && clipped_.size() >= 3) {
            uvs_.clear();
            for (const Vec2 v : clipped_) {
                const Vec2 w = toWorld(f, v);
                uvs_.push_back({static_cast<float>((static_cast<double>(w.x) - b.x) / b.w),
                                static_cast<float>((static_cast<double>(w.y) - b.y) / b.h)});
            }
            p.imagePolygon(mapTex_, clipped_, uvs_);
        }
    }
    // 3. The markers, in insertion order.
    const float viewTurn = rotate_ ? heading_ : 0.f;
    const Style* markerStyle = nullptr;
    for (const Entry& e : markers_) {
        const MinimapMarker& m = e.m;
        const Size sz = m.size;
        if (!finite(m.world) || !std::isfinite(sz.w) || !std::isfinite(sz.h) || !(sz.w > 0) || !(sz.h > 0)) continue;
        DVec at = toLocal(f, m.world);
        const double dx = at.x - static_cast<double>(c.x), dy = at.y - static_cast<double>(c.y);
        const double hw = static_cast<double>(sz.w) * 0.5, hh = static_cast<double>(sz.h) * 0.5;
        double t = 1;  // the fraction of (dx, dy) kept
        if (shape_ == MinimapShape::Circle) {
            const double dist = std::hypot(dx, dy);
            const double r = static_cast<double>(f.radius);
            if (dist > r && !m.clampToEdge) continue;
            const double lim = std::max(r - std::max(hw, hh), 0.0);
            if (m.clampToEdge && dist > lim) t = lim / dist;
        } else {
            const double ex = static_cast<double>(f.content.w) * 0.5, ey = static_cast<double>(f.content.h) * 0.5;
            const bool outside = std::fabs(dx) > ex || std::fabs(dy) > ey;
            if (outside && !m.clampToEdge) continue;
            if (m.clampToEdge) {
                const double lx = std::max(ex - hw, 0.0), ly = std::max(ey - hh, 0.0);
                if (std::fabs(dx) > lx) t = std::min(t, lx / std::fabs(dx));
                if (std::fabs(dy) > ly) t = std::min(t, ly / std::fabs(dy));
            }
        }
        at = {static_cast<double>(c.x) + dx * t, static_cast<double>(c.y) + dy * t};
        const Vec2 pos{static_cast<float>(at.x), static_cast<float>(at.y)};
        if (!finite(pos)) continue;
        const Rect box{pos.x - sz.w * 0.5f, pos.y - sz.h * 0.5f, sz.w, sz.h};
        const bool turned = std::isfinite(m.heading);
        if (turned) p.pushTransform(rotationAbout(pos, m.heading - viewTurn));
        if (m.icon != TextureId::Invalid) {
            p.image(m.icon, box, m.uv, m.tint);
        } else {
            if (!markerStyle) markerStyle = &partStyle(kMarkerSlot - 1);
            const Color dot = multiply(markerStyle->background, m.tint);
            detail::paintSkinOr(p, *this, kMarkerSlot, box, *markerStyle, dot.a > 0,
                                [&p, box, dot] { p.fillRoundedRect(box, std::min(box.w, box.h) * 0.5f, dot); });
        }
        if (turned) p.popTransform();
    }
    // 4. The player at the centre: up when the map turns, else turned to the heading.
    const Style& ps = partStyle(kPlayerSlot - 1);
    const Rect box{c.x - kPlayerW * 0.5f, c.y - kPlayerH * 0.5f, kPlayerW, kPlayerH};
    const float turn = rotate_ ? 0.f : heading_;
    if (turn != 0) p.pushTransform(rotationAbout(c, turn));
    {
        const detail::PartEffects fx(p, *this, kPlayerSlot, box, ps);
        auto triangle = [&p, &box, &ps] {
            const Vec2 pts[] = {{box.x + box.w * 0.5f, box.y}, {box.x + box.w, box.y + box.h}, {box.x, box.y + box.h}};
            const Vec2 uvs[] = {{0.5f, 0.5f}, {0.5f, 0.5f}, {0.5f, 0.5f}};
            p.imagePolygon(detail::kWhiteTexture, pts, uvs, ps.background);
        };
        detail::paintSkinOr(p, *this, kPlayerSlot, box, ps, ps.background.a > 0, triangle);
    }
    if (turn != 0) p.popTransform();
}

// --- Accessibility ---------------------------------------------------------------------------

void Minimap::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    if (out.name.empty()) out.name = detail::stringsOf(*this).get(StringId::MapName);
    detail::headingText(out.value, detail::stringsOf(*this), heading_);
}

}  // namespace wb
