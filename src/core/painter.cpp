#include "widgetbox/painter.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <memory>
#include <numbers>
#include <vector>

#include "animation_detail.hpp"
#include "widgetbox/font.hpp"

namespace wb {

namespace {

constexpr float kFringe = 0.5f;

Rect scaled(Rect r, float s) { return {r.x * s, r.y * s, r.w * s, r.h * s}; }

bool validRect(Rect r) { return std::isfinite(r.x) && std::isfinite(r.y) && r.w > 0.f && r.h > 0.f && std::isfinite(r.w) && std::isfinite(r.h); }

bool sameRect(Rect a, Rect b) { return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h; }

std::uint32_t transparent(std::uint32_t abgr) { return abgr & 0x00FFFFFFu; }

// Clockwise (y-down) outline of a rounded rect, with duplicate points removed, into `out`
// (`pts` is scratch).
void roundedOutline(Rect r, float radius, std::vector<Vec2>& pts, std::vector<Vec2>& out) {
    pts.clear();
    out.clear();
    radius = std::min(radius, std::min(r.w, r.h) * 0.5f);
    if (radius <= 0.f) {
        out.insert(out.end(), {{r.x, r.y}, {r.x + r.w, r.y}, {r.x + r.w, r.y + r.h}, {r.x, r.y + r.h}});
        return;
    }
    int seg = std::clamp(static_cast<int>(std::ceil(radius / 2.f)), 2, 16);
    const Vec2 centers[4] = {{r.x + radius, r.y + radius},
                             {r.x + r.w - radius, r.y + radius},
                             {r.x + r.w - radius, r.y + r.h - radius},
                             {r.x + radius, r.y + r.h - radius}};
    const float startAngle[4] = {std::numbers::pi_v<float>, 1.5f * std::numbers::pi_v<float>, 0.f,
                                 0.5f * std::numbers::pi_v<float>};
    for (int c = 0; c < 4; ++c) {
        for (int i = 0; i <= seg; ++i) {
            float a = startAngle[c] + (std::numbers::pi_v<float> * 0.5f) * float(i) / float(seg);
            pts.push_back({centers[c].x + std::cos(a) * radius, centers[c].y + std::sin(a) * radius});
        }
    }
    for (Vec2 p : pts) {
        if (out.empty() || (p - out.back()).x * (p - out.back()).x + (p - out.back()).y * (p - out.back()).y > 1e-6f)
            out.push_back(p);
    }
    while (out.size() > 1) {
        Vec2 d = out.back() - out.front();
        if (d.x * d.x + d.y * d.y > 1e-6f) break;
        out.pop_back();
    }
}

// Per-point offset vector such that moving a point by `normal * d` moves the outline
// by d perpendicular to its edges (miter, bounded), into `out` (`edgeN` is scratch).
void outwardNormals(std::span<const Vec2> pts, std::vector<Vec2>& edgeN, std::vector<Vec2>& out) {
    const std::size_t n = pts.size();
    edgeN.resize(n);  // normal of edge i -> i+1
    for (std::size_t i = 0; i < n; ++i) {
        Vec2 d = pts[(i + 1) % n] - pts[i];
        float len = std::sqrt(d.x * d.x + d.y * d.y);
        edgeN[i] = len > 0.f ? Vec2{d.y / len, -d.x / len} : Vec2{};
    }
    out.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        Vec2 a = edgeN[(i + n - 1) % n], b = edgeN[i];
        Vec2 m = (a + b) * 0.5f;
        float l2 = m.x * m.x + m.y * m.y;
        float k = l2 > 1e-6f ? std::min(1.f / l2, 4.f) : 1.f;
        out[i] = m * k;
    }
}

}  // namespace

void detail::PainterScratchDeleter::operator()(PainterScratch* s) const noexcept { delete s; }

std::unique_ptr<detail::PainterScratch, detail::PainterScratchDeleter> detail::makePainterScratch() {
    return std::unique_ptr<PainterScratch, PainterScratchDeleter>(new PainterScratch());
}

Painter::Painter(DrawList& list, float scale, Rect viewport)
    : list_(&list), base_(scale), scale_(scale), owned_(detail::makePainterScratch()),
      scratch_(owned_.get()) {
    start(viewport);
}

Painter::Painter(DrawList& list, float scale, Rect viewport, detail::PainterScratch& scratch)
    : list_(&list), base_(scale), scale_(scale), scratch_(&scratch) {
    start(viewport);
}

void Painter::start(Rect viewport) {
    scratch_->clips.clear();
    scratch_->transforms.clear();
    singularAt_ = static_cast<std::size_t>(-1);
    scratch_->opacities.clear();
    scratch_->clips.push_back(scaled(viewport, base_));
}

float Painter::rasterStep(float s) {
    if (!(s > 0.f) || !std::isfinite(s)) return 0.f;
    const double l = 4.0 * std::log2(static_cast<double>(s));
    const double nearest = std::round(l), at = std::exp2(nearest / 4.0);
    double e = std::abs(static_cast<double>(s) - at) <= 1e-4 * at ? nearest : std::ceil(l);
    e = std::clamp(e, -16.0, 16.0);
    return static_cast<float>(std::exp2(e / 4.0));
}

void Painter::pushTransform(const Affine2& m) {
    if (singularAt_ == static_cast<std::size_t>(-1) && !m.inverted())
        singularAt_ = scratch_->transforms.size();
    scratch_->transforms.push_back(transform_ * m);
    updateTransform();
}

void Painter::popTransform() {
    if (scratch_->transforms.empty()) return;
    scratch_->transforms.pop_back();
    if (scratch_->transforms.size() <= singularAt_) singularAt_ = static_cast<std::size_t>(-1);
    updateTransform();
}

void Painter::updateTransform() {
    transform_ = scratch_->transforms.empty() ? Affine2{} : scratch_->transforms.back();
    // A singular pushed transform (judged per level, as hit-testing does), or a product whose
    // scale or residual is not finite in float, draws nothing; the raster scale is left as it was.
    degenerate_ = singularAt_ != static_cast<std::size_t>(-1);
    if (degenerate_) return;
    const float step = rasterStep(transform_.maxScale());
    const Affine2& m = transform_;
    const Affine2 residual{m.a / step, m.b / step, m.c / step, m.d / step, base_ * m.tx, base_ * m.ty};
    const bool finite = std::isfinite(residual.a) && std::isfinite(residual.b) && std::isfinite(residual.c) &&
                        std::isfinite(residual.d) && std::isfinite(residual.tx) && std::isfinite(residual.ty);
    degenerate_ = !(step > 0.f) || !std::isfinite(base_ * step) || !finite;
    if (degenerate_) return;
    scale_ = base_ * step;
    residual_ = residual;
    rotating_ = residual_.b != 0.f || residual_.c != 0.f;
    if (residual_.isTranslation()) {
        // A slide stays pixel-aligned.
        residual_.tx = std::round(residual_.tx);
        residual_.ty = std::round(residual_.ty);
        residualKind_ = residual_.isIdentity() ? Residual::Identity : Residual::Translation;
    } else {
        residualKind_ = Residual::Linear;
    }
}

void Painter::pushOpacity(float alpha) {
    const float a = std::isnan(alpha) ? 1.f : std::clamp(alpha, 0.f, 1.f);
    scratch_->opacities.push_back(opacity_ * a);
    opacity_ = scratch_->opacities.back();
}

void Painter::popOpacity() {
    if (scratch_->opacities.empty()) return;
    scratch_->opacities.pop_back();
    opacity_ = scratch_->opacities.empty() ? 1.f : scratch_->opacities.back();
}

Rect Painter::clip() const { return scratch_->clips.back(); }

void Painter::ensureCmd(TextureId tex, Effect effect) {
    const Rect c = clip();
    if (!list_->commands.empty()) {
        const DrawCmd& last = list_->commands.back();
        if (last.texture == tex && last.effect == effect && effect != Effect::Shadow &&
            sameRect(last.clip, c))
            return;
    }
    list_->commands.push_back(
        {tex, effect, c, static_cast<std::uint32_t>(list_->indices.size()), 0, {}, {}});
}

// The residual and the opacity are applied here, so every primitive is generated exactly as
// without a transform.
std::uint32_t Painter::addVertex(Vec2 pos, Vec2 uv, std::uint32_t color) {
    if (residualKind_ != Residual::Identity) pos = residual_.map(pos);
    if (opacity_ < 1.f) {
        const auto a = static_cast<std::uint32_t>(std::lround(static_cast<float>(color >> 24) * opacity_));
        color = (color & 0x00FFFFFFu) | (a << 24);
    }
    list_->vertices.push_back({pos, uv, color});
    return static_cast<std::uint32_t>(list_->vertices.size() - 1);
}

void Painter::addTri(std::uint32_t a, std::uint32_t b, std::uint32_t c) {
    list_->indices.insert(list_->indices.end(), {a, b, c});
    list_->commands.back().indexCount += 3;
}

void Painter::addQuadPx(Rect px, Rect uv, std::uint32_t color) {
    auto a = addVertex({px.x, px.y}, {uv.x, uv.y}, color);
    auto b = addVertex({px.x + px.w, px.y}, {uv.x + uv.w, uv.y}, color);
    auto c = addVertex({px.x + px.w, px.y + px.h}, {uv.x + uv.w, uv.y + uv.h}, color);
    auto d = addVertex({px.x, px.y + px.h}, {uv.x, uv.y + uv.h}, color);
    addTri(a, b, c);
    addTri(a, c, d);
}

void Painter::fillRect(Rect r, Color c) {
    if (degenerate_) return;
    Rect px = scaled(r, scale_);
    if (!validRect(px)) return;
    if (rotating_) {
        // Rotated edges are anti-aliased.
        auto& pts = scratch_->outline;
        pts.clear();
        pts.insert(pts.end(), {{px.x, px.y}, {px.x + px.w, px.y}, {px.x + px.w, px.y + px.h}, {px.x, px.y + px.h}});
        fillPolygon(pts, std::min(kFringe, std::min(px.w, px.h) * 0.5f), c);
        return;
    }
    ensureCmd(TextureId::Invalid, Effect::Solid);
    addQuadPx(px, {}, c.packABGR());
}

void Painter::fillPolygon(std::span<const Vec2> pts, float insetPx, Color c) {
    const std::size_t n = pts.size();
    if (n < 3) return;
    const std::uint32_t solid = c.packABGR(), clear = transparent(solid);
    outwardNormals(pts, scratch_->edges, scratch_->normals);
    const auto& normals = scratch_->normals;
    ensureCmd(TextureId::Invalid, Effect::Solid);
    const std::uint32_t base = static_cast<std::uint32_t>(list_->vertices.size());
    for (std::size_t i = 0; i < n; ++i) addVertex(pts[i] - normals[i] * insetPx, {}, solid);
    for (std::size_t i = 0; i < n; ++i) addVertex(pts[i] + normals[i] * kFringe, {}, clear);
    for (std::uint32_t i = 1; i + 1 < n; ++i) addTri(base, base + i, base + i + 1);
    for (std::uint32_t i = 0; i < n; ++i) {
        std::uint32_t j = static_cast<std::uint32_t>((i + 1) % n);
        addTri(base + i, base + j, base + static_cast<std::uint32_t>(n) + j);
        addTri(base + i, base + static_cast<std::uint32_t>(n) + j, base + static_cast<std::uint32_t>(n) + i);
    }
}

void Painter::edgeFringe(std::span<const float> xs, std::span<const float> ys, std::span<const float> us,
                         std::span<const float> vs, const Color (&corners)[4]) {
    const std::size_t nx = xs.size(), ny = ys.size();
    if (nx < 2 || ny < 2) return;
    const float x0 = xs.front(), x1 = xs.back(), y0 = ys.front(), y1 = ys.back();
    const bool uniform = corners[0] == corners[1] && corners[0] == corners[2] && corners[0] == corners[3];
    // The colour at an edge point, bilinear between the corners.
    auto colorAt = [&](float x, float y) {
        if (uniform) return corners[0].packABGR();
        const float fx = x1 > x0 ? (x - x0) / (x1 - x0) : 0.f, fy = y1 > y0 ? (y - y0) / (y1 - y0) : 0.f;
        return lerp(lerp(corners[0], corners[1], fx), lerp(corners[3], corners[2], fx), fy).packABGR();
    };
    // One quad from the inner edge a-b (uv ua-ub) outwards by `out`.
    auto side = [&](Vec2 a, Vec2 b, Vec2 ua, Vec2 ub, Vec2 out) {
        if (a == b) return;
        const std::uint32_t ca = colorAt(a.x, a.y), cb = colorAt(b.x, b.y);
        const auto ia = addVertex(a, ua, ca), ib = addVertex(b, ub, cb);
        const auto ob = addVertex(b + out, ub, transparent(cb)), oa = addVertex(a + out, ua, transparent(ca));
        addTri(ia, ib, ob);
        addTri(ia, ob, oa);
    };
    // A corner square from the corner p outwards along dx and dy.
    auto corner = [&](Vec2 p, Vec2 uv, Vec2 dx, Vec2 dy) {
        const std::uint32_t c = colorAt(p.x, p.y), clear = transparent(c);
        const auto i = addVertex(p, uv, c), a = addVertex(p + dx, uv, clear), b = addVertex(p + dx + dy, uv, clear),
                   d = addVertex(p + dy, uv, clear);
        addTri(i, a, b);
        addTri(i, b, d);
    };
    const float f = kFringe;
    for (std::size_t i = 0; i + 1 < nx; ++i) {
        side({xs[i], y0}, {xs[i + 1], y0}, {us[i], vs.front()}, {us[i + 1], vs.front()}, {0, -f});
        side({xs[i], y1}, {xs[i + 1], y1}, {us[i], vs.back()}, {us[i + 1], vs.back()}, {0, f});
    }
    for (std::size_t j = 0; j + 1 < ny; ++j) {
        side({x0, ys[j]}, {x0, ys[j + 1]}, {us.front(), vs[j]}, {us.front(), vs[j + 1]}, {-f, 0});
        side({x1, ys[j]}, {x1, ys[j + 1]}, {us.back(), vs[j]}, {us.back(), vs[j + 1]}, {f, 0});
    }
    corner({x0, y0}, {us.front(), vs.front()}, {-f, 0}, {0, -f});
    corner({x1, y0}, {us.back(), vs.front()}, {f, 0}, {0, -f});
    corner({x1, y1}, {us.back(), vs.back()}, {f, 0}, {0, f});
    corner({x0, y1}, {us.front(), vs.back()}, {-f, 0}, {0, f});
}

void Painter::fillGradient(Rect r, Color topLeft, Color topRight, Color bottomLeft, Color bottomRight) {
    if (degenerate_) return;
    const Rect px = scaled(r, scale_);
    if (!validRect(px)) return;
    ensureCmd(TextureId::Invalid, Effect::Solid);
    auto a = addVertex({px.x, px.y}, {}, topLeft.packABGR());
    auto b = addVertex({px.x + px.w, px.y}, {}, topRight.packABGR());
    auto c = addVertex({px.x + px.w, px.y + px.h}, {}, bottomRight.packABGR());
    auto d = addVertex({px.x, px.y + px.h}, {}, bottomLeft.packABGR());
    addTri(a, b, c);
    addTri(a, c, d);
    if (rotating_) {  // rotated edges are anti-aliased
        const float xs[2] = {px.x, px.x + px.w}, ys[2] = {px.y, px.y + px.h}, zero[2] = {0, 0};
        const Color corners[4] = {topLeft, topRight, bottomRight, bottomLeft};
        edgeFringe(xs, ys, zero, zero, corners);
    }
}

void Painter::fillRoundedRect(Rect r, float radius, Color c) {
    if (degenerate_) return;
    Rect px = scaled(r, scale_);
    if (!validRect(px)) return;
    float rad = std::isfinite(radius) ? radius * scale_ : 0.f;
    if (rad <= 0.f) return fillRect(r, c);
    roundedOutline(px, rad, scratch_->arc, scratch_->outline);
    fillPolygon(scratch_->outline, std::min(kFringe, std::min(px.w, px.h) * 0.5f), c);
}

void Painter::strokeRoundedRect(Rect r, float radius, float width, Color c) {
    if (degenerate_) return;
    Rect px = scaled(r, scale_);
    if (!validRect(px) || !(width > 0.f) || !std::isfinite(width)) return;
    float wpx = width * scale_;
    // Strokes thinner than one pixel render as a one-pixel line with proportional alpha.
    if (wpx < 1.f) c.a = static_cast<std::uint8_t>(std::lround(float(c.a) * wpx));
    const float hw = std::max(wpx, 1.f) * 0.5f;
    Rect path = px.inset(Insets::all(hw));
    if (path.w <= 0.f || path.h <= 0.f) return fillRoundedRect(r, radius, c);
    float rad = std::isfinite(radius) ? std::max(radius * scale_ - hw, 0.f) : 0.f;
    // The inner fringe ring has radius rad - (hw + 0.5); if that is <= 0 the inner arcs would
    // invert, so use sharp corners.
    if (rad - (hw + kFringe) <= 0.f) rad = 0.f;
    roundedOutline(path, rad, scratch_->arc, scratch_->outline);
    const auto& pts = scratch_->outline;
    const std::size_t n = pts.size();
    if (n < 3) return;
    outwardNormals(pts, scratch_->edges, scratch_->normals);
    const auto& normals = scratch_->normals;
    const std::uint32_t solid = c.packABGR(), clear = transparent(solid);
    const float offs[4] = {-(hw + kFringe), -(hw - kFringe), hw - kFringe, hw + kFringe};
    const std::uint32_t cols[4] = {clear, solid, solid, clear};
    ensureCmd(TextureId::Invalid, Effect::Solid);
    const std::uint32_t base = static_cast<std::uint32_t>(list_->vertices.size());
    const std::uint32_t N = static_cast<std::uint32_t>(n);
    for (int ring = 0; ring < 4; ++ring)
        for (std::size_t i = 0; i < n; ++i)
            addVertex(pts[i] + normals[i] * offs[ring], {}, cols[ring]);
    for (std::uint32_t ring = 0; ring < 3; ++ring) {
        const std::uint32_t a = base + ring * N, b = base + (ring + 1) * N;
        for (std::uint32_t i = 0; i < N; ++i) {
            std::uint32_t j = (i + 1) % N;
            addTri(a + i, a + j, b + j);
            addTri(a + i, b + j, b + i);
        }
    }
}

void Painter::strokePolyline(std::span<const Vec2> pts, float width, Color c) {
    if (degenerate_ || pts.size() < 2 || !(width > 0.f) || !std::isfinite(width)) return;
    auto len2 = [](Vec2 v) { return v.x * v.x + v.y * v.y; };
    auto& p = scratch_->polyline;  // physical pixels, repeated points dropped
    p.clear();
    for (Vec2 v : pts) {
        if (!std::isfinite(v.x) || !std::isfinite(v.y)) return;
        const Vec2 q = v * scale_;
        if (!std::isfinite(q.x) || !std::isfinite(q.y)) return;
        if (p.empty() || len2(q - p.back()) > 1e-6f) p.push_back(q);
    }
    if (p.size() < 2) return;
    const float wpx = width * scale_;
    if (!std::isfinite(wpx)) return;
    // Strokes thinner than one pixel render as a one-pixel line with proportional alpha.
    if (wpx < 1.f) c.a = static_cast<std::uint8_t>(std::lround(float(c.a) * wpx));
    const float hw = std::max(wpx, 1.f) * 0.5f;
    const float offs[4] = {-(hw + kFringe), -(hw - kFringe), hw - kFringe, hw + kFringe};
    const std::uint32_t solid = c.packABGR(), clear = transparent(solid);
    const std::uint32_t cols[4] = {clear, solid, solid, clear};
    // Unit normal of segment i (p[i] -> p[i + 1]).
    auto& n = scratch_->segments;
    n.resize(p.size() - 1);
    for (std::size_t i = 0; i + 1 < p.size(); ++i) {
        const Vec2 d = p[i + 1] - p[i];
        const float len = std::sqrt(len2(d));
        n[i] = {-d.y / len, d.x / len};
    }
    ensureCmd(TextureId::Invalid, Effect::Solid);
    // A row is 4 vertices across the stroke at `at`, along `dir` (scaled by each offset).
    auto row = [&](Vec2 at, Vec2 dir) {
        const auto base = static_cast<std::uint32_t>(list_->vertices.size());
        for (int k = 0; k < 4; ++k) addVertex(at + dir * offs[k], {}, cols[k]);
        return base;
    };
    auto strip = [&](std::uint32_t a, std::uint32_t b) {
        for (std::uint32_t k = 0; k < 3; ++k) {
            addTri(a + k, a + k + 1, b + k + 1);
            addTri(a + k, b + k + 1, b + k);
        }
    };
    std::uint32_t prev = row(p[0], n[0]);
    for (std::size_t i = 1; i + 1 < p.size(); ++i) {
        const Vec2 a = n[i - 1], b = n[i];
        // The miter vector m satisfies m . a = m . b = 1; |m| is the miter length over the width.
        const float cosTurn = a.x * b.x + a.y * b.y;
        const Vec2 m = (a + b) * (1.f / std::max(1.f + cosTurn, 1e-6f));
        if (1.f + cosTurn > 1e-6f && len2(m) <= 4.f) {
            const std::uint32_t cur = row(p[i], m);
            strip(prev, cur);
            prev = cur;
            continue;
        }
        // Bevel: end this segment and start the next along their own normals, then fill the
        // wedge on the outer side of the turn (the side the next segment turns away from).
        const std::uint32_t end = row(p[i], a);
        strip(prev, end);
        const std::uint32_t start = row(p[i], b);
        const Vec2 d2 = p[i + 1] - p[i];
        const bool outerPositive = d2.x * a.x + d2.y * a.y <= 0.f;
        const std::uint32_t in = outerPositive ? 2 : 1, out = outerPositive ? 3 : 0;
        const std::uint32_t centre = addVertex(p[i], {}, solid);
        addTri(centre, end + in, start + in);
        addTri(end + in, start + in, start + out);
        addTri(end + in, start + out, end + out);
        prev = start;
    }
    strip(prev, row(p.back(), n.back()));
}

void Painter::shadow(Rect r, float radius, float blur, Vec2 offset, Color c) {
    if (degenerate_) return;
    Rect px = scaled({r.x + offset.x, r.y + offset.y, r.w, r.h}, scale_);
    if (!validRect(px) || !std::isfinite(radius) || !std::isfinite(blur)) return;
    const float radiusPx = std::max(radius, 0.f) * scale_, blurPx = std::max(blur, 0.f) * scale_;
    ensureCmd(TextureId::Invalid, Effect::Shadow);
    list_->commands.back().shadowParams = {radiusPx, blurPx};
    const Vec2 ctr = px.center();
    // The uv carry each vertex's offset from the centre in the shadow's own (untransformed)
    // frame, so the residual moves positions only and the shadow turns with them. shadowRect
    // keeps that frame's size, centred where the centre lands.
    if (residualKind_ == Residual::Identity) {
        list_->commands.back().shadowRect = px;
    } else {
        const Vec2 at = residual_.map(ctr);
        list_->commands.back().shadowRect = {at.x - px.w * 0.5f, at.y - px.h * 0.5f, px.w, px.h};
    }
    const float e = 1.5f * blurPx;  // 3 sigma, sigma = blur / 2
    const Rect q{px.x - e, px.y - e, px.w + 2 * e, px.h + 2 * e};
    addQuadPx(q, {q.x - ctr.x, q.y - ctr.y, q.w, q.h}, c.packABGR());
}

void Painter::image(TextureId tex, Rect dst, Rect uv, Color tint) {
    if (degenerate_) return;
    Rect px = scaled(dst, scale_);
    if (!validRect(px)) return;
    ensureCmd(tex, Effect::Textured);
    addQuadPx(px, uv, tint.packABGR());
    if (rotating_) {  // rotated edges are anti-aliased
        const float xs[2] = {px.x, px.x + px.w}, ys[2] = {px.y, px.y + px.h};
        const float us[2] = {uv.x, uv.x + uv.w}, vs[2] = {uv.y, uv.y + uv.h};
        const Color corners[4] = {tint, tint, tint, tint};
        edgeFringe(xs, ys, us, vs, corners);
    }
}

void Painter::nineSlice(TextureId tex, Rect dst, Insets s, Size ts, Color tint) {
    nineSlice(tex, dst, s, ts, {0.f, 0.f, ts.w, ts.h}, tint);
}

void Painter::nineSlice(TextureId tex, Rect dst, Insets s, Size ts, Rect region, Color tint) {
    if (degenerate_) return;
    Rect px = scaled(dst, scale_);
    if (!validRect(px) || !(ts.w > 0.f) || !(ts.h > 0.f) || !std::isfinite(ts.w) || !std::isfinite(ts.h)) return;
    if (!validRect(region)) region = {0.f, 0.f, ts.w, ts.h};
    s = {std::max(s.left, 0.f), std::max(s.top, 0.f), std::max(s.right, 0.f), std::max(s.bottom, 0.f)};
    // Destination borders in pixels, shrunk proportionally if they don't fit.
    float fx = (s.left + s.right) * scale_, fy = (s.top + s.bottom) * scale_;
    float kx = fx > px.w ? px.w / fx : 1.f, ky = fy > px.h ? px.h / fy : 1.f;
    const float xs[4] = {std::round(px.x), std::round(px.x + s.left * scale_ * kx),
                         std::round(px.x + px.w - s.right * scale_ * kx), std::round(px.x + px.w)};
    const float ys[4] = {std::round(px.y), std::round(px.y + s.top * scale_ * ky),
                         std::round(px.y + px.h - s.bottom * scale_ * ky), std::round(px.y + px.h)};
    const float us[4] = {region.x / ts.w, (region.x + s.left) / ts.w, (region.x + region.w - s.right) / ts.w,
                         (region.x + region.w) / ts.w};
    const float vs[4] = {region.y / ts.h, (region.y + s.top) / ts.h, (region.y + region.h - s.bottom) / ts.h,
                         (region.y + region.h) / ts.h};
    ensureCmd(tex, Effect::Textured);
    const std::uint32_t col = tint.packABGR();
    for (int j = 0; j < 3; ++j)
        for (int i = 0; i < 3; ++i)
            addQuadPx({xs[i], ys[j], xs[i + 1] - xs[i], ys[j + 1] - ys[j]},
                      {us[i], vs[j], us[i + 1] - us[i], vs[j + 1] - vs[j]}, col);
    if (rotating_) {  // rotated edges are anti-aliased, each slice's edge texels sampled
        const Color corners[4] = {tint, tint, tint, tint};
        edgeFringe(xs, ys, us, vs, corners);
    }
}

void Painter::glyphs(TextureId atlas, std::span<const Rect> dst, std::span<const Rect> uv, Color c,
                     Effect effect) {
    assert(effect == Effect::Textured || effect == Effect::SdfText);
    if (effect != Effect::SdfText) effect = Effect::Textured;
    const std::size_t n = std::min(dst.size(), uv.size());
    if (n == 0 || degenerate_) return;
    ensureCmd(atlas, effect);
    for (std::size_t i = 0; i < n; ++i) {
        Rect px = scaled(dst[i], scale_);
        px.x = std::round(px.x);
        px.y = std::round(px.y);
        addQuadPx(px, uv[i], c.packABGR());
    }
}

void Painter::glyphRun(const GlyphRun& run, Vec2 originLayout, Color c) {
    glyphQuads(run, originLayout, c, {});
}

void Painter::glyphRun(const GlyphRun& run, Vec2 originLayout, std::span<const Color> glyphColors) {
    if (glyphColors.size() != run.dst.size()) return;
    glyphQuads(run, originLayout, {}, glyphColors);
}

void Painter::glyphQuads(const GlyphRun& run, Vec2 originLayout, Color c,
                         std::span<const Color> glyphColors) {
    const std::size_t n = std::min(run.dst.size(), run.uv.size());
    if (n == 0 || degenerate_ || !std::isfinite(originLayout.x) || !std::isfinite(originLayout.y)) return;
    const Effect effect = run.effect == Effect::SdfText ? Effect::SdfText : Effect::Textured;
    const float ox = std::round(originLayout.x * scale_), oy = std::round(originLayout.y * scale_);
    const std::uint32_t single = c.packABGR();
    for (std::size_t i = 0; i < n; ++i) {
        if (!glyphColors.empty() && glyphColors[i].a == 0) continue;
        const Rect& d = run.dst[i];
        const Rect px{ox + std::round(d.x * scale_), oy + std::round(d.y * scale_), d.w * scale_,
                      d.h * scale_};
        if (!validRect(px)) continue;
        ensureCmd(i < run.pages.size() ? run.pages[i] : run.atlas, effect);
        addQuadPx(px, run.uv[i], glyphColors.empty() ? single : glyphColors[i].packABGR());
    }
}

// Under a residual the clip is the axis-aligned box of the mapped rect. Under a singular
// transform it is empty (nothing is drawn there anyway).
void Painter::pushClip(Rect r) {
    auto& clips = scratch_->clips;
    if (degenerate_) {
        clips.push_back({clip().x, clip().y, 0.f, 0.f});
        return;
    }
    Rect px = scaled(r, scale_);
    if (residualKind_ != Residual::Identity) px = residual_.mapBounds(px);
    clips.push_back(clip().intersect(px));
}

void Painter::popClip() {
    if (scratch_->clips.size() > 1) scratch_->clips.pop_back();
}

}  // namespace wb
