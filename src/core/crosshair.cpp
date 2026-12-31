#include "widgetbox/crosshair.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

#include "widgetbox/painter.hpp"

namespace wb {

namespace {

constexpr std::string_view kCrosshairParts[] = {"hit", "outline"};
constexpr std::size_t kHit = 0, kOutline = 1;
// The hit marker's diagonal strokes run from kHitInner to kHitInner + kHitReach layout units
// along each axis from the centre.
constexpr float kHitInner = 2, kHitReach = 6;
// The outline's width around every shape, in physical pixels.
constexpr float kOutlinePx = 1;

bool validLength(float v) { return std::isfinite(v) && v > 0; }

// A whole number of physical pixels, at least 1.
float wholePx(float layoutUnits, float scale) { return std::max(1.f, std::round(layoutUnits * scale)); }

// The centre of a shape `widthPx` wide, snapped so that its edges (centre -+ widthPx / 2) are whole
// pixels: a pixel centre for an odd width, a pixel edge for an even one.
float snapCentre(float c, float widthPx) {
    return std::fmod(widthPx, 2.f) != 0.f ? std::floor(c) + 0.5f : std::round(c);
}

}  // namespace

Crosshair::Crosshair() {
    setHitTestVisible(false);
    setAccessibilityHidden(true);  // decoration
}

Crosshair& Crosshair::setShape(Shape s) {
    if (s == shape_) return *this;
    shape_ = s;
    invalidatePaint();
    return *this;
}

Crosshair& Crosshair::setArm(float length, float thickness) {
    if (!validLength(length) || !validLength(thickness)) return *this;
    if (length == arm_ && thickness == thickness_) return *this;
    arm_ = length;
    thickness_ = thickness;
    invalidateLayout();
    return *this;
}

Crosshair& Crosshair::setGap(float gap) {
    if (!std::isfinite(gap) || gap < 0 || gap == gap_) return *this;
    gap_ = gap;
    invalidatePaint();
    return *this;
}

Crosshair& Crosshair::setMaxSpreadGap(float gap) {
    if (!std::isfinite(gap) || gap < 0 || gap == maxGap_) return *this;
    maxGap_ = gap;
    invalidateLayout();
    return *this;
}

Crosshair& Crosshair::setSpread(float spread) {
    if (std::isnan(spread)) return *this;
    const float v = std::clamp(spread, 0.f, 1.f);
    if (v == target_) return *this;
    target_ = v;
    // Outside a window nothing would tick: jump.
    if (!context()) {
        spread_.snap(v);
    } else {
        catchUp();
        spread_.retarget(v, kSpreadSeconds);
        startTicking();
    }
    invalidateDrawnPaint();
    return *this;
}

Crosshair& Crosshair::setSpreadImmediate(float spread) {
    if (std::isnan(spread)) return *this;
    target_ = std::clamp(spread, 0.f, 1.f);
    spread_.snap(target_);
    invalidateDrawnPaint();
    return *this;
}

void Crosshair::hitMarker() {
    if (!context()) return;
    catchUp();
    hitLeft_ = kHitMarkerSeconds;
    startTicking();
    invalidateDrawnPaint();
}

Size Crosshair::measure(Size) {
    const float side = 2 * (maxGap_ + arm_) + thickness_;
    return {side, side};
}

std::span<const std::string_view> Crosshair::styleParts() const { return kCrosshairParts; }

void Crosshair::catchUp() {
    const float rest = unseenRest() - ahead_;
    if (!(rest > 0)) return;
    ahead_ += rest;
    easeOn(rest);
}

bool Crosshair::tick(float dt) {
    if (ahead_ > 0) dt = std::max(0.f, dt - std::exchange(ahead_, 0.f));
    return easeOn(dt);
}

bool Crosshair::easeOn(float dt) {
    const bool moving = spread_.advance(dt);
    if (hitLeft_ > 0 && std::isfinite(dt) && dt > 0) hitLeft_ = std::max(0.f, hitLeft_ - dt);
    return moving || hitLeft_ > 0;
}

void Crosshair::paintContent(Painter& p) {
    const float s = p.scale();
    if (!(s > 0)) return;
    const Vec2 centre = bounds().center();
    const Color fg = style().foreground;
    const Color outline = partStyle(kOutline).background;
    const bool arms = shape_ == Shape::Cross || shape_ == Shape::CrossDot;
    const bool dot = shape_ == Shape::Dot || shape_ == Shape::CrossDot;
    const float spreadGap = gap_ + (std::max(maxGap_, gap_) - gap_) * std::clamp(spread_.value(), 0.f, 1.f);

    // Physical pixels throughout; fromPx maps a snapped rect back to layout units.
    auto fromPx = [s](float x0, float y0, float x1, float y1) { return Rect{x0 / s, y0 / s, (x1 - x0) / s, (y1 - y0) / s}; };
    const float t = wholePx(thickness_, s);
    const float cx = snapCentre(centre.x * s, t), cy = snapCentre(centre.y * s, t);
    const float len = wholePx(arm_, s);
    const float h = t * 0.5f;
    // The offset of an arm's inner end from the centre: half a pixel past a whole number for an odd
    // thickness (the centre is a pixel centre), whole for an even one, so every edge is a pixel edge.
    const float off = std::fmod(t, 2.f) != 0.f ? std::floor(spreadGap * s) + 0.5f : std::round(spreadGap * s);

    // The four arms as {x0, y0, x1, y1}: left, right, top, bottom.
    std::array<std::array<float, 4>, 4> armRects{};
    if (arms) {
        armRects = {{{cx - off - len, cy - h, cx - off, cy + h},
                     {cx + off, cy - h, cx + off + len, cy + h},
                     {cx - h, cy - off - len, cx + h, cy - off},
                     {cx - h, cy + off, cx + h, cy + off + len}}};
    }
    const float d = wholePx(thickness_ * 2, s);
    const float dx = snapCentre(centre.x * s, d), dy = snapCentre(centre.y * s, d);
    // The ring: its outer radius in whole pixels, centred on a pixel edge.
    const float ringIn = std::round(spreadGap * s), ringOut = ringIn + t;
    const float rx = std::round(centre.x * s), ry = std::round(centre.y * s);

    // 1. The outline, under everything.
    if (outline.a > 0) {
        const float o = kOutlinePx;
        if (arms)
            for (const auto& r : armRects) p.fillRect(fromPx(r[0] - o, r[1] - o, r[2] + o, r[3] + o), outline);
        if (dot) {
            const float rad = (d + 2 * o) * 0.5f;
            p.fillRoundedRect(fromPx(dx - d * 0.5f - o, dy - d * 0.5f - o, dx + d * 0.5f + o, dy + d * 0.5f + o), rad / s,
                              outline);
        }
        if (shape_ == Shape::Circle) {
            const float e = ringOut + o;
            p.strokeRoundedRect(fromPx(rx - e, ry - e, rx + e, ry + e), e / s, (t + 2 * o) / s, outline);
        }
    }
    // 2. The arms, dot and ring.
    if (fg.a > 0) {
        if (arms)
            for (const auto& r : armRects) p.fillRect(fromPx(r[0], r[1], r[2], r[3]), fg);
        if (dot)
            p.fillRoundedRect(fromPx(dx - d * 0.5f, dy - d * 0.5f, dx + d * 0.5f, dy + d * 0.5f), d * 0.5f / s, fg);
        if (shape_ == Shape::Circle)
            p.strokeRoundedRect(fromPx(rx - ringOut, ry - ringOut, rx + ringOut, ry + ringOut), ringOut / s, t / s, fg);
    }
    // 3. The hit marker: an X of four strokes.
    if (hitLeft_ > 0) {
        const Color hit = partStyle(kHit).foreground;
        if (hit.a > 0) {
            const float a = kHitInner, b = kHitInner + kHitReach;
            for (const Vec2 q : {Vec2{-1, -1}, Vec2{1, -1}, Vec2{1, 1}, Vec2{-1, 1}}) {
                const std::array<Vec2, 2> line{Vec2{centre.x + q.x * a, centre.y + q.y * a},
                                               Vec2{centre.x + q.x * b, centre.y + q.y * b}};
                p.strokePolyline(line, thickness_, hit);
            }
        }
    }
}

}  // namespace wb
