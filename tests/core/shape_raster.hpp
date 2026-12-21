#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <vector>

#include "widgetbox/draw.hpp"
#include "widgetbox/geometry.hpp"

namespace wb::test {

// Samples a DrawList's untextured triangles at pixel centres, as a GPU does (top-left rule, the
// command's clip as a scissor), without blending: every triangle over a pixel adds its colour, so
// an overlap shows as too much coverage.
struct ShapeRaster {
    struct Pixel {
        double r = 0, g = 0, b = 0;  // the last triangle's colour, 0..255
        double coverage = 0;         // the sum of the alphas, over `fullAlpha`
        int solids = 0;              // triangles whose three corners have the full alpha
        int layers = 0;              // triangles
    };
    int w, h;
    std::vector<Pixel> px;

    // `fullAlpha` 0: solids are not counted and coverage is over 255.
    ShapeRaster(const DrawList& dl, int width, int height, int fullAlpha = 255)
        : w(width), h(height), px(static_cast<std::size_t>(width) * static_cast<std::size_t>(height)) {
        for (const DrawCmd& c : dl.commands)
            for (std::uint32_t i = 0; i + 2 < c.indexCount; i += 3) {
                const std::uint32_t* const at = dl.indices.data() + c.indexOffset + i;
                triangle(dl.vertices[at[0]], dl.vertices[at[1]], dl.vertices[at[2]], c.clip, fullAlpha);
            }
    }

    const Pixel& at(int x, int y) const {
        return px[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)];
    }
    double area() const {
        double sum = 0;
        for (const Pixel& p : px) sum += p.coverage;
        return sum;
    }
    int mostSolids() const {
        int most = 0;
        for (const Pixel& p : px) most = std::max(most, p.solids);
        return most;
    }
    double mostCoverage() const {
        double most = 0;
        for (const Pixel& p : px) most = std::max(most, p.coverage);
        return most;
    }
    // The largest difference between a pixel's coverage and the part of it that is `inside`
    // (pixel coordinates), over 4 x 4 samples a pixel.
    double worstError(const std::function<bool(double, double)>& inside) const {
        double worst = 0;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                int in = 0;
                for (int j = 0; j < 4; ++j)
                    for (int i = 0; i < 4; ++i) in += inside(x + (i + 0.5) / 4, y + (j + 0.5) / 4) ? 1 : 0;
                worst = std::max(worst, std::fabs(in / 16.0 - at(x, y).coverage));
            }
        return worst;
    }

private:
    void triangle(const Vertex& va, const Vertex& vb, const Vertex& vc, Rect clip, int fullAlpha) {
        struct P {
            double x, y;
        };
        const auto pos = [](const Vertex& v) { return P{static_cast<double>(v.pos.x), static_cast<double>(v.pos.y)}; };
        const auto edge = [](P a, P b, P p) { return (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x); };
        std::array<const Vertex*, 3> v{&va, &vb, &vc};
        double area2 = edge(pos(*v[0]), pos(*v[1]), pos(*v[2]));
        if (area2 == 0 || !std::isfinite(area2)) return;
        if (area2 < 0) {
            std::swap(v[1], v[2]);
            area2 = -area2;
        }
        const std::array<P, 3> p{pos(*v[0]), pos(*v[1]), pos(*v[2])};
        // Clockwise on screen: a top edge runs right, a left edge runs up.
        const auto covers = [&](P a, P b, double e) {
            return e > 0 || (e == 0 && ((a.y == b.y && b.x > a.x) || b.y < a.y));
        };
        const auto lo = [](double a, double b, double c, double least) { return std::max(std::floor(std::min({a, b, c})), least); };
        const auto hi = [](double a, double b, double c, double most) { return std::min(std::ceil(std::max({a, b, c})), most); };
        const int x0 = static_cast<int>(lo(p[0].x, p[1].x, p[2].x, std::max(0.0, std::floor(static_cast<double>(clip.x)))));
        const int y0 = static_cast<int>(lo(p[0].y, p[1].y, p[2].y, std::max(0.0, std::floor(static_cast<double>(clip.y)))));
        const int x1 = static_cast<int>(hi(p[0].x, p[1].x, p[2].x, std::min<double>(w, std::ceil(static_cast<double>(clip.x + clip.w)))));
        const int y1 = static_cast<int>(hi(p[0].y, p[1].y, p[2].y, std::min<double>(h, std::ceil(static_cast<double>(clip.y + clip.h)))));
        const auto channel = [&](int shift, const std::array<double, 3>& k) {
            double sum = 0;
            for (std::size_t i = 0; i < 3; ++i) sum += k[i] * static_cast<double>((v[i]->color >> shift) & 0xffu);
            return sum;
        };
        const bool solid = fullAlpha > 0 && std::ranges::all_of(v, [&](const Vertex* q) {
            return static_cast<int>(q->color >> 24) == fullAlpha;
        });
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x) {
                const P c{x + 0.5, y + 0.5};
                const double e0 = edge(p[1], p[2], c), e1 = edge(p[2], p[0], c), e2 = edge(p[0], p[1], c);
                if (!covers(p[1], p[2], e0) || !covers(p[2], p[0], e1) || !covers(p[0], p[1], e2)) continue;
                const std::array<double, 3> k{e0 / area2, e1 / area2, e2 / area2};
                Pixel& out = px[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)];
                out.r = channel(0, k);
                out.g = channel(8, k);
                out.b = channel(16, k);
                out.coverage += channel(24, k) / (fullAlpha > 0 ? fullAlpha : 255);
                out.solids += solid ? 1 : 0;
                ++out.layers;
            }
    }
};

// Even-odd test of a point against the polygon `pts` times `scale`.
inline bool insidePolygon(std::span<const Vec2> pts, double scale, double x, double y) {
    bool in = false;
    for (std::size_t i = 0, j = pts.size() - 1; i < pts.size(); j = i++) {
        const double ax = static_cast<double>(pts[i].x) * scale, ay = static_cast<double>(pts[i].y) * scale;
        const double bx = static_cast<double>(pts[j].x) * scale, by = static_cast<double>(pts[j].y) * scale;
        if ((ay > y) != (by > y) && x < (bx - ax) * (y - ay) / (by - ay) + ax) in = !in;
    }
    return in;
}

// The shoelace area, positive for either winding.
inline double polygonArea(std::span<const Vec2> pts) {
    double sum = 0;
    for (std::size_t i = 0; i < pts.size(); ++i) {
        const Vec2 a = pts[i], b = pts[(i + 1) % pts.size()];
        sum += static_cast<double>(a.x) * static_cast<double>(b.y) - static_cast<double>(b.x) * static_cast<double>(a.y);
    }
    return std::fabs(sum) / 2;
}

}  // namespace wb::test
