#include "widgetbox/painter.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <cstdint>
#include <limits>
#include <cmath>
#include <memory>
#include <numbers>
#include <vector>

#include "animation_detail.hpp"
#include "fnv.hpp"
#include "painter_shapes.hpp"
#include "widgetbox/font.hpp"

namespace wb {

using detail::Fnv;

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
    scratch_->layers.clear();
    layer_ = 0;
    depth_ = 0;
    opacityFloor_ = 0;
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
    if (scratch_->opacities.size() <= opacityFloor_) return;
    scratch_->opacities.pop_back();
    opacity_ = scratch_->opacities.empty() ? 1.f : scratch_->opacities.back();
}

Rect Painter::clip() const { return scratch_->clips.back(); }

void Painter::ensureCmd(TextureId tex, Effect effect, TextureFilter filter) {
    const Rect c = clip();
    if (!list_->commands.empty()) {
        const DrawCmd& last = list_->commands.back();
        if (last.texture == tex && last.effect == effect && effect != Effect::Shadow &&
            sameRect(last.clip, c) && last.layer == layer_ && last.filter == filter)
            return;
    }
    list_->commands.push_back(
        {tex, effect, c, static_cast<std::uint32_t>(list_->indices.size()), 0, {}, {}, layer_, 0, filter});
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
        fillConvexPx(pts, std::min(kFringe, std::min(px.w, px.h) * 0.5f), c);
        return;
    }
    ensureCmd(TextureId::Invalid, Effect::Solid);
    addQuadPx(px, {}, c.packABGR());
}

void Painter::fillConvexPx(std::span<const Vec2> pts, float insetPx, Color c) {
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
    fillConvexPx(scratch_->outline, std::min(kFringe, std::min(px.w, px.h) * 0.5f), c);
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

void Painter::emitMesh(Color c) {
    const auto& mesh = scratch_->mesh;
    ensureCmd(TextureId::Invalid, Effect::Solid);
    const auto base = static_cast<std::uint32_t>(list_->vertices.size());
    const std::uint32_t rgb = transparent(c.packABGR());
    for (const detail::MeshVertex& v : mesh) {
        const auto a = static_cast<std::uint32_t>(std::lround(static_cast<float>(c.a) * v.coverage));
        addVertex(v.pos, {}, rgb | (a << 24));
    }
    const auto& idx = scratch_->meshIndices;
    for (std::size_t i = 0; i + 2 < idx.size(); i += 3) addTri(base + idx[i], base + idx[i + 1], base + idx[i + 2]);
}

void Painter::emitMesh(const LinearGradient& g) {
    const auto wide = [](float v) { return static_cast<double>(v); };
    const double dx = (wide(g.to.x) - wide(g.from.x)) * wide(scale_), dy = (wide(g.to.y) - wide(g.from.y)) * wide(scale_);
    const double fx = wide(g.from.x) * wide(scale_), fy = wide(g.from.y) * wide(scale_);
    const double len2 = dx * dx + dy * dy;
    if (!(len2 > 0) || !std::isfinite(len2) || !std::isfinite(fx) || !std::isfinite(fy)) return;
    ensureCmd(TextureId::Invalid, Effect::Solid);
    const auto base = static_cast<std::uint32_t>(list_->vertices.size());
    const auto add = [&](Vec2 pos, float coverage, double along) {
        Color c = lerp(g.start, g.end, static_cast<float>(std::clamp(along, 0.0, 1.0)));
        c.a = static_cast<std::uint8_t>(std::lround(static_cast<float>(c.a) * coverage));
        return addVertex(pos, {}, c.packABGR());
    };
    const auto& mesh = scratch_->mesh;
    auto& along = scratch_->meshAlong;
    along.clear();
    for (const detail::MeshVertex& v : mesh) {
        along.push_back(((wide(v.pos.x) - fx) * dx + (wide(v.pos.y) - fy) * dy) / len2);
        add(v.pos, v.coverage, along.back());
    }
    const auto& idx = scratch_->meshIndices;
    for (std::size_t i = 0; i + 2 < idx.size(); i += 3) {
        const std::uint32_t corner[3] = {idx[i], idx[i + 1], idx[i + 2]};
        const double t[3] = {along[corner[0]], along[corner[1]], along[corner[2]]};
        const auto [low, high] = std::minmax({t[0], t[1], t[2]});
        if (high <= 0 || low >= 1 || (low >= 0 && high <= 1)) {
            addTri(base + corner[0], base + corner[1], base + corner[2]);
            continue;
        }
        // Where each edge crosses the gradient's start (0) and end (1). Its lower vertex counts
        // as the first, so the two triangles at an edge get the same points.
        std::uint32_t cut[3][2]{};
        bool crosses[3][2]{};
        for (std::size_t e = 0; e < 3; ++e) {
            std::size_t a = e, b = (e + 1) % 3;
            if (corner[b] < corner[a]) std::swap(a, b);
            for (std::size_t end = 0; end < 2; ++end) {
                const double at = static_cast<double>(end);
                crosses[e][end] = (t[a] < at && t[b] > at) || (t[a] > at && t[b] < at);
                if (!crosses[e][end]) continue;
                const auto k = static_cast<float>((at - t[a]) / (t[b] - t[a]));
                const detail::MeshVertex &p = mesh[corner[a]], &q = mesh[corner[b]];
                cut[e][end] = add(p.pos + (q.pos - p.pos) * k, p.coverage + (q.coverage - p.coverage) * k, at);
            }
        }
        // The part before the start, the part between and the part past the end.
        for (int zone = 0; zone < 3; ++zone) {
            std::array<std::uint32_t, 7> part{};
            std::size_t count = 0;
            for (std::size_t e = 0; e < 3; ++e) {
                const double a = t[e], b = t[(e + 1) % 3];
                if (zone == 0 ? a <= 0 : zone == 1 ? a >= 0 && a <= 1 : a >= 1) part[count++] = base + corner[e];
                for (const std::size_t end : {b > a ? std::size_t{0} : std::size_t{1}, b > a ? std::size_t{1} : std::size_t{0}}) {
                    const bool mine = end == 0 ? zone <= 1 : zone >= 1;
                    if (mine && crosses[e][end]) part[count++] = cut[e][end];
                }
            }
            for (std::size_t k = 2; k < count; ++k) addTri(part[0], part[k - 1], part[k]);
        }
    }
}

template <int>
void Painter::fillRoundedRect(Rect r, float radius, const LinearGradient& g) {
    if (degenerate_) return;
    const Rect px = scaled(r, scale_);
    if (!validRect(px)) return;
    const float rad = std::isfinite(radius) ? std::max(radius * scale_, 0.f) : 0.f;
    roundedOutline(px, rad, scratch_->arc, scratch_->outline);
    const auto& pts = scratch_->outline;
    auto& mesh = scratch_->mesh;
    auto& idx = scratch_->meshIndices;
    mesh.clear();
    idx.clear();
    // As the Color overload: fillRect's plain quad, or fillConvexPx's inset fan and fringe.
    const bool fringe = rad > 0.f || rotating_;
    const float inset = fringe ? std::min(kFringe, std::min(px.w, px.h) * 0.5f) : 0.f;
    outwardNormals(pts, scratch_->edges, scratch_->normals);
    const auto& normals = scratch_->normals;
    const auto n = static_cast<std::uint32_t>(pts.size());
    if (n < 3) return;
    for (std::uint32_t i = 0; i < n; ++i) mesh.push_back({pts[i] - normals[i] * inset, 1.f});
    for (std::uint32_t i = 1; i + 1 < n; ++i) idx.insert(idx.end(), {0u, i, i + 1});
    if (fringe) {
        for (std::uint32_t i = 0; i < n; ++i) mesh.push_back({pts[i] + normals[i] * kFringe, 0.f});
        for (std::uint32_t i = 0; i < n; ++i) {
            const std::uint32_t j = (i + 1) % n;
            idx.insert(idx.end(), {i, j, n + j, i, n + j, n + i});
        }
    }
    emitMesh(g);
}

template <int>
void Painter::fillPolygon(std::span<const Vec2> points, const LinearGradient& g) {
    if (!degenerate_ && detail::tessellatePolygon(*scratch_, points, scale_, kMaxConcavePoints)) emitMesh(g);
}

template <int>
void Painter::fillArea(std::span<const Vec2> points, float baseline, const LinearGradient& g) {
    if (!degenerate_ && detail::tessellateArea(*scratch_, points, baseline, scale_)) emitMesh(g);
}

template <int>
void Painter::fillPie(Vec2 centre, float radius, float startDeg, float sweepDeg, const LinearGradient& g, float innerRadius) {
    if (!degenerate_ && detail::tessellateSector(*scratch_, centre, innerRadius, radius, startDeg, sweepDeg, scale_)) emitMesh(g);
}

template <int>
void Painter::fillCircle(Vec2 centre, float radius, const LinearGradient& g) {
    if (!degenerate_ && detail::tessellateSector(*scratch_, centre, 0.f, radius, 0.f, 360.f, scale_)) emitMesh(g);
}

template void Painter::fillRoundedRect<0>(Rect, float, const LinearGradient&);
template void Painter::fillPolygon<0>(std::span<const Vec2>, const LinearGradient&);
template void Painter::fillArea<0>(std::span<const Vec2>, float, const LinearGradient&);
template void Painter::fillPie<0>(Vec2, float, float, float, const LinearGradient&, float);
template void Painter::fillCircle<0>(Vec2, float, const LinearGradient&);

void Painter::fillPolygon(std::span<const Vec2> points, Color c) {
    if (!degenerate_ && detail::tessellatePolygon(*scratch_, points, scale_, kMaxConcavePoints)) emitMesh(c);
}

void Painter::fillArea(std::span<const Vec2> points, float baseline, Color c) {
    if (!degenerate_ && detail::tessellateArea(*scratch_, points, baseline, scale_)) emitMesh(c);
}

void Painter::fillCircle(Vec2 centre, float radius, Color c) { fillPie(centre, radius, 0.f, 360.f, c); }

void Painter::strokeCircle(Vec2 centre, float radius, float width, Color c) {
    strokeArc(centre, radius, 0.f, 360.f, width, c);
}

void Painter::fillPie(Vec2 centre, float radius, float startDeg, float sweepDeg, Color c, float innerRadius) {
    if (!degenerate_ && detail::tessellateSector(*scratch_, centre, innerRadius, radius, startDeg, sweepDeg, scale_)) emitMesh(c);
}

void Painter::strokeArc(Vec2 centre, float radius, float startDeg, float sweepDeg, float width, Color c, LineCap cap) {
    if (!degenerate_ && detail::tessellateArc(*scratch_, centre, radius, startDeg, sweepDeg, width, cap, scale_)) emitMesh(c);
}

void Painter::strokePolyline(std::span<const Vec2> pts, float width, Color c, LineCap cap) {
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
    const std::uint32_t first = row(p[0], n[0]);
    std::uint32_t prev = first;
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
    const std::uint32_t last = row(p.back(), n.back());
    strip(prev, last);
    if (cap == LineCap::Butt) return;
    auto addCap = [&](std::uint32_t end, Vec2 at, Vec2 across, Vec2 away) {
        const std::uint32_t ends[4] = {end, end + 1, end + 2, end + 3};
        detail::emitCap(
            cap, ends, at, across, away, hw, [&](Vec2 v, float coverage) { return addVertex(v, {}, coverage > 0.f ? solid : clear); },
            [&](std::uint32_t i, std::uint32_t j, std::uint32_t k) { addTri(i, j, k); });
    };
    // A segment runs along {n.y, -n.x}.
    addCap(first, p.front(), n.front(), {-n.front().y, n.front().x});
    addCap(last, p.back(), n.back(), {n.back().y, -n.back().x});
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

void Painter::image(TextureId tex, Rect dst, Rect uv, Color tint, TextureFilter filter) {
    if (degenerate_) return;
    Rect px = scaled(dst, scale_);
    if (!validRect(px)) return;
    ensureCmd(tex, Effect::Textured, filter);
    addQuadPx(px, uv, tint.packABGR());
    if (rotating_) {  // rotated edges are anti-aliased
        const float xs[2] = {px.x, px.x + px.w}, ys[2] = {px.y, px.y + px.h};
        const float us[2] = {uv.x, uv.x + uv.w}, vs[2] = {uv.y, uv.y + uv.h};
        const Color corners[4] = {tint, tint, tint, tint};
        edgeFringe(xs, ys, us, vs, corners);
    }
}

void Painter::imagePolygon(TextureId tex, std::span<const Vec2> points, std::span<const Vec2> uvs, Color tint) {
    const std::size_t n = points.size();
    if (degenerate_ || tex == TextureId::Invalid || n < 3 || n > 256 || uvs.size() != n) return;
    auto& px = scratch_->outline;
    px.clear();
    float area = 0.f;
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2 p = points[i] * scale_;
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(uvs[i].x) || !std::isfinite(uvs[i].y)) return;
        px.push_back(p);
    }
    float minX = px[0].x, maxX = minX, minY = px[0].y, maxY = minY;
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2 a = px[i], b = px[(i + 1) % n];
        area += a.x * b.y - b.x * a.y;
        minX = std::min(minX, a.x);
        maxX = std::max(maxX, a.x);
        minY = std::min(minY, a.y);
        maxY = std::max(maxY, a.y);
    }
    if (!(std::fabs(area) > 1e-6f)) return;  // a line or a point (or overflow)
    // outwardNormals expects a clockwise (y-down) outline; the other winding flips them.
    outwardNormals(px, scratch_->edges, scratch_->normals);
    const float side = area > 0.f ? 1.f : -1.f;
    const float inset = std::min(kFringe, std::min(maxX - minX, maxY - minY) * 0.5f);
    const std::uint32_t solid = tint.packABGR(), clear = transparent(solid);
    ensureCmd(tex, Effect::Textured);
    const std::uint32_t base = static_cast<std::uint32_t>(list_->vertices.size());
    // A solid vertex moves inwards by `inset` pixels: its uv is the uv of where it lands, from the
    // affine map of the triangle it forms with its neighbours (exact when the uvs are one affine
    // map of the points, as a texture drawn 1:1), so the fringe does not squeeze the texture. A
    // corner too thin to map from (a vertex in line with its neighbours, a near-duplicate point,
    // or the many shallow corners of a fine circle: its triangle under 1/1000 of the polygon's
    // doubled area) uses the largest triangle of the fan instead.
    const auto cross = [](Vec2 a, Vec2 b) { return a.x * b.y - a.y * b.x; };
    std::size_t fanK = 0;  // the fan triangle (0, fanK, fanK + 1) of largest area, found once
    const auto uvAt = [&](std::size_t o, std::size_t a, std::size_t b, Vec2 q) {
        const Vec2 e1 = px[a] - px[o], e2 = px[b] - px[o], d = q - px[o];
        const float det = cross(e1, e2);
        const float s = cross(d, e2) / det, t = cross(e1, d) / det;
        return uvs[o] + (uvs[a] - uvs[o]) * s + (uvs[b] - uvs[o]) * t;
    };
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2 q = px[i] - scratch_->normals[i] * (inset * side);
        const std::size_t prev = (i + n - 1) % n, next = (i + 1) % n;
        const Vec2 e1 = px[prev] - px[i], e2 = px[next] - px[i];
        Vec2 uv = uvs[i];
        if (std::fabs(cross(e1, e2)) > 1e-3f * std::fabs(area)) {
            uv = uvAt(i, prev, next, q);
        } else {
            if (fanK == 0) {
                float best = -1.f;
                for (std::size_t k = 1; k + 1 < n; ++k) {
                    const float a = std::fabs(cross(px[k] - px[0], px[k + 1] - px[0]));
                    if (a > best) {
                        best = a;
                        fanK = k;
                    }
                }
            }
            uv = uvAt(0, fanK, fanK + 1, q);
        }
        if (!std::isfinite(uv.x) || !std::isfinite(uv.y)) uv = uvs[i];
        addVertex(q, uv, solid);
    }
    for (std::size_t i = 0; i < n; ++i) addVertex(px[i] + scratch_->normals[i] * (kFringe * side), uvs[i], clear);
    const std::uint32_t cnt = static_cast<std::uint32_t>(n);
    for (std::uint32_t i = 1; i + 1 < cnt; ++i) addTri(base, base + i, base + i + 1);
    for (std::uint32_t i = 0; i < cnt; ++i) {
        const std::uint32_t j = (i + 1) % cnt;
        addTri(base + i, base + j, base + cnt + j);
        addTri(base + i, base + cnt + j, base + cnt + i);
    }
}

void Painter::nineSlice(TextureId tex, Rect dst, Insets s, Size ts, Color tint) {
    nineSlice(dst, NineSliceDraw{tex, ts, {0.f, 0.f, ts.w, ts.h}, s, 1.f, tint});
}

void Painter::nineSlice(TextureId tex, Rect dst, Insets s, Size ts, Rect region, Color tint) {
    nineSlice(dst, NineSliceDraw{tex, ts, region, s, 1.f, tint});
}

void Painter::nineSlice(Rect dst, const NineSliceDraw& d) {
    if (degenerate_) return;
    const Rect px = scaled(dst, scale_);
    const Size ts = d.textureSize;
    if (!validRect(px) || !(ts.w > 0.f) || !(ts.h > 0.f) || !std::isfinite(ts.w) || !std::isfinite(ts.h)) return;
    const Rect region = validRect(d.regionPx) ? d.regionPx : Rect{0.f, 0.f, ts.w, ts.h};
    const float density = std::isfinite(d.density) && d.density > 0.f ? std::min(d.density, 16.f) : 1.f;
    // Slices in texels: negatives give 0 (NaN too), and each pair is scaled down to fit the region.
    auto texelPair = [](float a, float b, float extent, float& outA, float& outB) {
        outA = a > 0.f && std::isfinite(a) ? a : 0.f;
        outB = b > 0.f && std::isfinite(b) ? b : 0.f;
        if (outA + outB > extent) {
            const float fit = extent / (outA + outB);
            outA *= fit;
            outB *= fit;
        }
    };
    Insets s{};
    texelPair(d.slicePx.left, d.slicePx.right, region.w, s.left, s.right);
    texelPair(d.slicePx.top, d.slicePx.bottom, region.h, s.top, s.bottom);
    // Destination borders in pixels (slice / density layout units), shrunk proportionally if
    // they don't fit, then snapped to whole pixels and kept in order.
    const float k = scale_ / density;
    const float fx = (s.left + s.right) * k, fy = (s.top + s.bottom) * k;
    const float kx = fx > px.w ? px.w / fx : 1.f, ky = fy > px.h ? px.h / fy : 1.f;
    float xs[4] = {std::round(px.x), std::round(px.x + s.left * k * kx), std::round(px.x + px.w - s.right * k * kx),
                   std::round(px.x + px.w)};
    float ys[4] = {std::round(px.y), std::round(px.y + s.top * k * ky), std::round(px.y + px.h - s.bottom * k * ky),
                   std::round(px.y + px.h)};
    xs[1] = std::clamp(xs[1], xs[0], xs[3]);
    xs[2] = std::clamp(xs[2], xs[1], xs[3]);
    ys[1] = std::clamp(ys[1], ys[0], ys[3]);
    ys[2] = std::clamp(ys[2], ys[1], ys[3]);
    // Grid lines in texels.
    const float tx[4] = {region.x, region.x + s.left, region.x + region.w - s.right, region.x + region.w};
    const float ty[4] = {region.y, region.y + s.top, region.y + region.h - s.bottom, region.y + region.h};
    // The inset rule (painter.hpp): grid line `at` of cell `cell`, in texels. On the region's outer
    // border and inside the texture, it moves half a texel (at most half the region) inwards when
    // the cell is scaled.
    const bool linearResidual = residualKind_ == Residual::Linear;
    auto edge = [linearResidual](const float (&t)[4], const float (&p)[4], int cell, int at, float textureExtent) {
        const bool scaledCell = linearResidual || p[cell + 1] - p[cell] != t[cell + 1] - t[cell];
        float v = t[at];
        if (!scaledCell) return v;
        const float h = std::min(0.5f, (t[3] - t[0]) * 0.5f);
        if (v == t[0] && t[0] > 0.f) v += h;
        else if (v == t[3] && t[3] < textureExtent) v -= h;
        return v;
    };
    ensureCmd(d.texture, Effect::Textured, d.filter);
    const std::uint32_t col = d.tint.packABGR();
    for (int j = 0; j < 3; ++j) {
        const float v0 = edge(ty, ys, j, j, ts.h) / ts.h, v1 = edge(ty, ys, j, j + 1, ts.h) / ts.h;
        for (int i = 0; i < 3; ++i) {
            const float u0 = edge(tx, xs, i, i, ts.w) / ts.w, u1 = edge(tx, xs, i, i + 1, ts.w) / ts.w;
            addQuadPx({xs[i], ys[j], xs[i + 1] - xs[i], ys[j + 1] - ys[j]}, {u0, v0, u1 - u0, v1 - v0}, col);
        }
    }
    if (rotating_) {  // rotated edges are anti-aliased, each slice's edge texels sampled
        // A rotating residual scales every cell, so every border edge inside the texture is inset.
        float us[4], vs[4];
        for (int i = 0; i < 4; ++i) {
            us[i] = edge(tx, xs, i < 3 ? i : 2, i, ts.w) / ts.w;
            vs[i] = edge(ty, ys, i < 3 ? i : 2, i, ts.h) / ts.h;
        }
        const Color corners[4] = {d.tint, d.tint, d.tint, d.tint};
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
        // A picture keeps its colours: it is drawn in white, with the alpha the glyph would have.
        const bool picture = i < run.colorGlyphs.size() && run.colorGlyphs[i] != 0;
        ensureCmd(i < run.pages.size() ? run.pages[i] : run.atlas, picture ? Effect::Textured : effect);
        const std::uint32_t own = glyphColors.empty() ? single : glyphColors[i].packABGR();
        addQuadPx(px, run.uv[i], picture ? own | 0x00FFFFFFu : own);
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

// ---- Layers (3c) ----

namespace {

// Provisional layer ids count down from 0xffff, one per open layer; recorded ids (index + 1)
// stay below them.
constexpr std::uint16_t kProvisionalTop = 0xffff;
constexpr std::size_t kMaxOpenLayers = 0x3fff;
constexpr std::size_t kMaxRecordedLayers = 0xffff - kMaxOpenLayers - 1;

// Float to int, saturating at +-2^29 (and NaN to 0), so no conversion is undefined and the rect
// arithmetic on the results (a width x1 - x0 up to 2^30, a far edge x + w, a pad by at most
// kMaxLayerExtent) stays inside int.
int toInt(float v) {
    constexpr float lim = 1 << 29;
    return std::isnan(v) ? 0 : static_cast<int>(std::clamp(v, -lim, lim));
}

IRect roundOut(Rect r) {
    const int x0 = toInt(std::floor(r.x)), y0 = toInt(std::floor(r.y));
    const int x1 = toInt(std::ceil(r.x + r.w)), y1 = toInt(std::ceil(r.y + r.h));
    return {x0, y0, std::max(x1 - x0, 0), std::max(y1 - y0, 0)};
}

IRect intersect(IRect a, IRect b) {
    const int x0 = std::max(a.x, b.x), y0 = std::max(a.y, b.y);
    const int x1 = std::min(a.x + a.w, b.x + b.w), y1 = std::min(a.y + a.h, b.y + b.h);
    return {x0, y0, std::max(x1 - x0, 0), std::max(y1 - y0, 0)};
}

IRect pad(IRect r, int by) { return {r.x - by, r.y - by, r.w + 2 * by, r.h + 2 * by}; }

bool emptyRect(IRect r) { return r.w <= 0 || r.h <= 0; }

std::uint32_t whiteTimes(float opacity) {
    const auto a = static_cast<std::uint32_t>(std::lround(255.f * std::clamp(opacity, 0.f, 1.f)));
    return 0x00FFFFFFu | (a << 24);
}

// Whether a composite's look changes with time on its own.
bool timeDriven(const LayerFx& fx) {
    return fx.deform != 0xff || fx.shader != ShaderId::Invalid ||
           (fx.color == static_cast<std::uint8_t>(ColorEffectKind::Shine) && fx.colorFx.speed != 0);
}

}  // namespace

// What a nested layer's (or backdrop's) composite looks like, for the enclosing layer's hash.
void detail::hashLayerFx(Fnv& f, const LayerFx& fx, float ox, float oy) {
    f.byte(fx.spread);
    f.byte(fx.color);
    f.byte(fx.deform);
    if (fx.spread != 0xff) {
        f.byte(static_cast<std::uint8_t>(fx.spreadFx.kind));
        f.color(fx.spreadFx.color);
        f.f32(fx.spreadFx.radius);
        f.f32(fx.spreadFx.offset.x);
        f.f32(fx.spreadFx.offset.y);
        f.f32(fx.spreadFx.strength);
    }
    if (fx.color != 0xff) {
        f.byte(static_cast<std::uint8_t>(fx.colorFx.kind));
        f.color(fx.colorFx.color);
        f.f32(fx.colorFx.amount);
        f.f32(fx.colorFx.angle);
        f.f32(fx.colorFx.width);
        f.f32(fx.colorFx.speed);
        f.u32(fx.colorFx.seed);
    }
    f.u32(static_cast<std::uint32_t>(fx.shader));
    if (fx.shader != ShaderId::Invalid) {
        for (float v : fx.shaderParams) f.f32(v);
        for (TextureId t : fx.shaderTextures) f.u32(static_cast<std::uint32_t>(t));
    }
    f.f32(fx.opacity);
    f.f32(fx.scale);
    if (timeDriven(fx)) f.f32(fx.time);
    f.f32(fx.backdrop.radius);
    f.color(fx.backdrop.tint);
    f.f32(fx.backdrop.cornerRadius);
    f.rect({fx.backdropRect.x - ox, fx.backdropRect.y - oy, fx.backdropRect.w, fx.backdropRect.h});
    f.f32(fx.backdropRadiusPx);
    f.rect({fx.frame.x - ox, fx.frame.y - oy, fx.frame.w, fx.frame.h});
}

void Painter::beginLayer(const Effects& fx, Rect logicalBounds, std::uint64_t key) {
    auto& stack = scratch_->layers;
    detail::PainterLayer& f = stack.emplace_back();
    // Every open layer records one entry when it ends, so ids never reach the provisional ones.
    f.passthrough = depth_ >= kMaxOpenLayers || list_->layers.size() + depth_ >= kMaxRecordedLayers;
    if (f.passthrough) return;
    f.fx = fx;
    detail::sanitize(f.fx);
    f.logical = logicalBounds;
    const Rect px = scaled(logicalBounds, scale_);
    f.frame = residualKind_ == Residual::Identity ? px : residual_.mapBounds(px);
    f.key = key;
    f.firstCmd = list_->commands.size();
    f.firstVertex = list_->vertices.size();
    f.firstIndex = list_->indices.size();
    f.firstLayer = list_->layers.size();
    f.parentClip = clip();
    f.opacity = opacity_;
    f.scale = scale_;
    f.parentLayer = layer_;
    // The content renders at opacity 1 relative to the layer: a 1 on the stack resets it, and
    // popOpacity never pops below it.
    f.opacityDepth = scratch_->opacities.size();
    f.prevOpacityFloor = opacityFloor_;
    scratch_->opacities.push_back(1.f);
    opacity_ = 1.f;
    opacityFloor_ = scratch_->opacities.size();
    // A new layer id forces a command boundary: ensureCmd merges only within a layer.
    layer_ = static_cast<std::uint16_t>(kProvisionalTop - depth_);
    ++depth_;
}

void Painter::endLayer() {
    auto& stack = scratch_->layers;
    if (stack.empty()) return;
    const detail::PainterLayer& f = stack.back();
    if (f.passthrough) {
        stack.pop_back();
        return;
    }
    const std::uint16_t provisional = layer_;
    // Back in the parent: its layer id, opacity and pop floor.
    --depth_;
    layer_ = f.parentLayer;
    scratch_->opacities.resize(f.opacityDepth);
    opacity_ = scratch_->opacities.empty() ? 1.f : scratch_->opacities.back();
    opacityFloor_ = f.prevOpacityFloor;

    DrawList& dl = *list_;
    auto dropContent = [&] {
        dl.commands.resize(f.firstCmd);
        dl.vertices.resize(f.firstVertex);
        dl.indices.resize(f.firstIndex);
        dl.layers.resize(f.firstLayer);
        stack.pop_back();
    };
    if (!validRect(f.logical) || dl.indices.size() == f.firstIndex) return dropContent();

    // The content's device bounds, rounded out.
    float x0 = std::numeric_limits<float>::max(), y0 = x0;
    float x1 = std::numeric_limits<float>::lowest(), y1 = x1;
    for (std::size_t i = f.firstVertex; i < dl.vertices.size(); ++i) {
        const Vec2 p = dl.vertices[i].pos;
        if (!std::isfinite(p.x) || !std::isfinite(p.y)) continue;
        x0 = std::min(x0, p.x);
        y0 = std::min(y0, p.y);
        x1 = std::max(x1, p.x);
        y1 = std::max(y1, p.y);
    }
    if (!(x1 >= x0) || !(y1 >= y0)) return dropContent();
    const IRect content = roundOut({x0, y0, x1 - x0, y1 - y0});
    IRect rect = intersect(content, roundOut(f.parentClip));
    if (emptyRect(rect)) return dropContent();
    // Padded by the spread's reach, then clamped to the padded viewport and the largest extent.
    const float reach = f.fx.spread ? detail::spreadReach(*f.fx.spread) * f.scale : 0.f;
    const int by = toInt(std::ceil(std::min(reach, static_cast<float>(kMaxLayerExtent))));
    rect = intersect(pad(rect, by), pad(roundOut(scratch_->clips.front()), by));
    rect.w = std::min(rect.w, kMaxLayerExtent);
    rect.h = std::min(rect.h, kMaxLayerExtent);
    if (emptyRect(rect)) return dropContent();

    // The content hash, rebased to the rect's origin (a whole-pixel move keeps it). A clip only
    // matters where there is content, so it is hashed as it cuts the content's bounds.
    const float ox = static_cast<float>(rect.x), oy = static_cast<float>(rect.y);
    const Rect frame{static_cast<float>(content.x), static_cast<float>(content.y), static_cast<float>(content.w),
                     static_cast<float>(content.h)};
    Fnv h;
    for (std::size_t i = f.firstVertex; i < dl.vertices.size(); ++i) {
        const Vertex& v = dl.vertices[i];
        h.f32(v.pos.x - ox);
        h.f32(v.pos.y - oy);
        h.f32(v.uv.x);
        h.f32(v.uv.y);
        h.u32(v.color);
    }
    const auto firstVertex = static_cast<std::uint32_t>(f.firstVertex);
    for (std::size_t i = f.firstIndex; i < dl.indices.size(); ++i) h.u32(dl.indices[i] - firstVertex);
    for (std::size_t i = f.firstCmd; i < dl.commands.size(); ++i) {
        const DrawCmd& c = dl.commands[i];
        h.u32(static_cast<std::uint32_t>(c.texture));
        h.byte(static_cast<std::uint8_t>(c.effect));
        h.byte(static_cast<std::uint8_t>(c.filter));  // a cached layer re-renders when its sampling changes
        const Rect cl = c.clip.intersect(frame);
        h.rect({cl.x - ox, cl.y - oy, cl.w, cl.h});
        h.u32(c.indexOffset - static_cast<std::uint32_t>(f.firstIndex));
        h.u32(c.indexCount);
        if (c.effect == Effect::Shadow) {
            h.f32(c.shadowParams.x);
            h.f32(c.shadowParams.y);
            h.rect({c.shadowRect.x - ox, c.shadowRect.y - oy, c.shadowRect.w, c.shadowRect.h});
        }
        if ((c.effect == Effect::Layer || c.effect == Effect::Backdrop) && c.ref >= 1 && c.ref <= dl.layers.size()) {
            const DrawLayer& sub = dl.layers[c.ref - 1u];
            h.u64(sub.contentHash);
            detail::hashLayerFx(h, sub.fx, ox, oy);
        }
    }

    // Record the layer (deepest first: nested ones ended earlier) and give its content, and the
    // layers drawn into it, their final id.
    const auto id = static_cast<std::uint16_t>(dl.layers.size() + 1);
    for (std::size_t i = f.firstCmd; i < dl.commands.size(); ++i)
        if (dl.commands[i].layer == provisional) dl.commands[i].layer = id;
    for (std::size_t i = f.firstLayer; i < dl.layers.size(); ++i)
        if (dl.layers[i].parent == provisional) dl.layers[i].parent = id;
    LayerFx fx{};
    if (f.fx.spread) {
        fx.spread = static_cast<std::uint8_t>(f.fx.spread->kind);
        fx.spreadFx = *f.fx.spread;
        fx.spreadFx.radius *= f.scale;
        fx.spreadFx.offset = fx.spreadFx.offset * f.scale;
    }
    if (f.fx.color) {
        fx.color = static_cast<std::uint8_t>(f.fx.color->kind);
        fx.colorFx = *f.fx.color;
        fx.colorFx.width *= f.scale;
    }
    if (f.fx.deform) fx.deform = static_cast<std::uint8_t>(f.fx.deform->kind);
    if (f.fx.shader) {
        fx.shader = f.fx.shader->id;
        fx.shaderParams = f.fx.shader->params;
        fx.shaderTextures = f.fx.shader->textures;
    }
    fx.opacity = f.opacity;
    fx.time = time_;
    fx.scale = f.scale;
    const float byPx = static_cast<float>(by);
    fx.frame = {f.frame.x - byPx, f.frame.y - byPx, f.frame.w + 2 * byPx, f.frame.h + 2 * byPx};
    dl.layers.push_back({f.key, h.h, rect, layer_, depth_, fx});
    compositeMesh(f, rect, fx.frame, id);
    stack.pop_back();
}

void Painter::compositeMesh(const detail::PainterLayer& f, IRect rect, Rect frame, std::uint16_t ref) {
    DrawList& dl = *list_;
    const auto base = static_cast<std::uint32_t>(dl.vertices.size());
    dl.commands.push_back({TextureId::Invalid, Effect::Layer, f.parentClip,
                           static_cast<std::uint32_t>(dl.indices.size()), 0, {}, {}, layer_, ref});
    const std::uint32_t color = whiteTimes(f.opacity);
    const Size size{static_cast<float>(rect.w), static_cast<float>(rect.h)};
    const int gx = f.fx.deform ? std::clamp(f.fx.deform->gridX, 1, 64) : 1;
    const int gy = f.fx.deform ? std::clamp(f.fx.deform->gridY, 1, 64) : 1;
    // The deform is laid out over the unclipped frame, so a clip cutting the layer does not move it.
    const bool framed = std::isfinite(frame.x) && std::isfinite(frame.y) && frame.w > 0.f && frame.h > 0.f &&
                        std::isfinite(frame.w) && std::isfinite(frame.h);
    const Rect over = framed ? frame : Rect{static_cast<float>(rect.x), static_cast<float>(rect.y), size.w, size.h};
    // Row-major from the top-left; uv on the undeformed grid, positions displaced.
    for (int j = 0; j <= gy; ++j) {
        for (int i = 0; i <= gx; ++i) {
            const Vec2 uv{static_cast<float>(i) / static_cast<float>(gx), static_cast<float>(j) / static_cast<float>(gy)};
            Vec2 pos{static_cast<float>(rect.x) + uv.x * size.w, static_cast<float>(rect.y) + uv.y * size.h};
            if (f.fx.deform) {
                const Vec2 at{(pos.x - over.x) / over.w, (pos.y - over.y) / over.h};
                pos = pos + detail::deformOffset(*f.fx.deform, at, Size{over.w, over.h}, time_, f.scale);
            }
            dl.vertices.push_back({pos, uv, color});
        }
    }
    const auto row = static_cast<std::uint32_t>(gx + 1);
    for (std::uint32_t j = 0; j < static_cast<std::uint32_t>(gy); ++j) {
        for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(gx); ++i) {
            const std::uint32_t a = base + j * row + i, b = a + 1, c = a + row + 1, d = a + row;
            addTri(a, b, c);
            addTri(a, c, d);
        }
    }
}

void Painter::backdrop(const BackdropBlur& b, Rect r, float radius) {
    if (degenerate_) return;
    const Rect px = scaled(r, scale_);
    if (!validRect(px)) return;
    const Rect dev = residualKind_ == Residual::Identity ? px : residual_.mapBounds(px);
    const IRect rect = intersect(roundOut(dev), roundOut(clip()));
    if (emptyRect(rect) || list_->layers.size() + depth_ >= kMaxRecordedLayers) return;
    Effects clean{.backdrop = b};
    detail::sanitize(clean);
    LayerFx fx{};
    fx.backdrop = *clean.backdrop;
    fx.backdrop.radius *= scale_;
    fx.backdropRadiusPx = std::isfinite(radius) ? std::max(radius, 0.f) * scale_ : 0.f;
    fx.backdrop.cornerRadius = fx.backdropRadiusPx;
    fx.backdropRect = dev;
    fx.opacity = opacity_;
    fx.time = time_;
    fx.scale = scale_;
    list_->layers.push_back({0, 0, rect, layer_, depth_, fx});
    const auto ref = static_cast<std::uint16_t>(list_->layers.size());
    list_->commands.push_back({TextureId::Invalid, Effect::Backdrop, clip(),
                               static_cast<std::uint32_t>(list_->indices.size()), 0, {}, {}, layer_, ref});
    const std::uint32_t color = whiteTimes(opacity_);
    const Vec2 corners[4] = {{px.x, px.y}, {px.x + px.w, px.y}, {px.x + px.w, px.y + px.h}, {px.x, px.y + px.h}};
    const auto base = static_cast<std::uint32_t>(list_->vertices.size());
    for (Vec2 c : corners) {
        const Vec2 at = residualKind_ == Residual::Identity ? c : residual_.map(c);
        list_->vertices.push_back({at, at, color});
    }
    addTri(base, base + 1, base + 2);
    addTri(base, base + 2, base + 3);
}

}  // namespace wb
