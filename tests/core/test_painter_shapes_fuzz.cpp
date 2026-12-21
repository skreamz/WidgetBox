// Random shapes from fixed seeds: what the hand-made ones in test_painter_shapes.cpp don't reach.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <random>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

#include "animation_detail.hpp"
#include "painter_shapes.hpp"
#include "shape_raster.hpp"
#include "widgetbox/painter.hpp"

using wb::Vec2;
using wb::test::ShapeRaster;

namespace {

using Points = std::vector<Vec2>;

constexpr wb::Color kHalf{200, 100, 50, 128};
constexpr float kTurn = 2 * std::numbers::pi_v<float>;

// The same numbers on every platform (the standard's distributions differ).
struct Random {
    std::mt19937 bits;
    explicit Random(std::uint32_t seed) : bits(seed) {}
    float in(float lo, float hi) { return lo + (hi - lo) * static_cast<float>(bits() >> 8) / 16777216.f; }
    int count(int lo, int hi) { return lo + static_cast<int>(bits() % static_cast<std::uint32_t>(hi - lo + 1)); }
};

wb::DrawList area(const Points& line, float base, float scale = 1) {
    wb::DrawList dl;
    wb::Painter p(dl, scale, {0, 0, 1000, 1000});
    p.fillArea(line, base, kHalf);
    return dl;
}

// A line across x 4 to 196 with points `step` apart and random heights between lo and hi.
Points noise(Random& r, float step, float lo, float hi) {
    Points out;
    for (float x = 4; x <= 196; x += step) out.push_back({x, r.in(lo, hi)});
    return out;
}

int pixelsOver(const ShapeRaster& r, double coverage) {
    return static_cast<int>(std::ranges::count_if(r.px, [&](const auto& p) { return p.coverage > coverage; }));
}

// A step line of bars `width` wide from x on, their tops up to `top` and back down to `low`.
Points histogram(float x, float width, int bars, float top, float low) {
    Points out;
    for (int i = 0; i < bars; ++i) {
        const float y = i % 2 == 0 ? low : top + static_cast<float>(i % 3) * 3;
        out.push_back({x + static_cast<float>(i) * width, y});
        out.push_back({x + static_cast<float>(i + 1) * width, y});
    }
    return out;
}

// The part of each pixel of a w x h image that the bars of a step line (pixels) cover.
std::vector<double> stepCoverage(const Points& line, float base, int w, int h) {
    std::vector<double> out(static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
    const auto overlap = [](double a, double b, int at) { return std::max(0.0, std::min(b, at + 1.0) - std::max(a, static_cast<double>(at))); };
    for (std::size_t i = 0; i + 1 < line.size(); i += 2) {
        const double x0 = static_cast<double>(line[i].x), x1 = static_cast<double>(line[i + 1].x);
        const double y0 = static_cast<double>(std::min(line[i].y, base)), y1 = static_cast<double>(std::max(line[i].y, base));
        for (int y = static_cast<int>(y0); y < h && y < y1; ++y)
            for (int x = static_cast<int>(x0); x < w && x < x1; ++x)
                out[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)] += overlap(x0, x1, x) * overlap(y0, y1, y);
    }
    return out;
}

Points scaledBy(Points p, float s) {
    for (Vec2& v : p) v = v * s;
    return p;
}

}  // namespace

TEST_CASE("fillArea of a histogram keeps its bars' sides smooth at any position") {
    for (const float width : {1.5f, 2.f, 3.f, 10.f})  // pixels
        for (const float scale : {1.f, 1.5f, 2.f})
            for (const float base : {70.f, 40.3f}) {  // under the bars, and across them
                CAPTURE(width);
                CAPTURE(scale);
                CAPTURE(base);
                double worst = 0, most = 0;
                std::vector<double> before, exactBefore;
                double jump = 0;
                int solids = 0;
                for (int tenth = 0; tenth < 10; ++tenth) {
                    const Points line = histogram(4 + static_cast<float>(tenth) * 0.1f, width, 9, 12.4f, 55.7f);
                    const ShapeRaster r(area(scaledBy(line, 1 / scale), base / scale, scale), 100, 80, 128);
                    const std::vector<double> exact = stepCoverage(line, base, 100, 80);
                    std::vector<double> now;
                    for (const auto& p : r.px) now.push_back(p.coverage);
                    for (std::size_t i = 0; i < now.size(); ++i) {
                        worst = std::max(worst, std::fabs(now[i] - exact[i]));
                        if (!before.empty()) jump = std::max(jump, std::fabs(now[i] - before[i] - (exact[i] - exactBefore[i])));
                    }
                    most = std::max(most, r.mostCoverage());
                    solids = std::max(solids, r.mostSolids());
                    before = now;
                    exactBefore = exact;
                }
                CHECK(worst < 0.35);  // at the corners; along the sides it is exact
                CHECK(jump < 0.15);   // a scroll of 0.1 px
                CHECK(most < 1.05);
                CHECK(solids <= 1);
            }
    // Thin bars and gaps, alone between wide ones or in a row.
    for (const auto& [bar, gap] : {std::pair{8.f, 0.9f}, std::pair{0.9f, 3.f}, std::pair{0.9f, 0.9f}, std::pair{3.f, 0.7f}}) {
        CAPTURE(bar);
        CAPTURE(gap);
        double worst = 0;
        for (int tenth = 0; tenth < 10; ++tenth) {
            Points line;
            float x = 4 + static_cast<float>(tenth) * 0.1f;
            for (int i = 0; x < 80; ++i) {
                const float width = i % 2 == 0 ? bar : gap, y = i % 2 == 0 ? 12.f : 55.f;
                line.push_back({x, y});
                line.push_back({x += width, y});
            }
            const ShapeRaster r(area(line, 70), 100, 80, 128);
            const std::vector<double> exact = stepCoverage(line, 70, 100, 80);
            for (std::size_t i = 0; i < exact.size(); ++i) worst = std::max(worst, std::fabs(r.px[i].coverage - exact[i]));
        }
        CHECK(worst < 0.3);
    }
    // The middle of the sides, exactly.
    for (const float offset : {0.25f, 0.5f, 0.75f}) {
        CAPTURE(offset);
        const Points line = histogram(4 + offset, 10, 8, 12, 55);
        const ShapeRaster r(area(line, 70), 100, 80, 128);
        const std::vector<double> exact = stepCoverage(line, 70, 100, 80);
        for (int x = 0; x < 100; ++x) CHECK(r.at(x, 35).coverage == doctest::Approx(exact[35 * 100 + static_cast<std::size_t>(x)]).epsilon(0.01));
    }
}

TEST_CASE("fillArea of noisy data is even above and below the baseline alike") {
    Random random(11);
    for (const float step : {0.05f, 0.25f, 0.4f, 0.5f, 0.6f, 0.75f, 0.9f, 1.2f, 2.f, 5.f}) {
        CAPTURE(step);
        int over = 0, unlike = 0, solids = 0;
        for (int i = 0; i < 6; ++i) {
            const Points line = noise(random, step, 10, 190);
            Points mirror = line;
            for (Vec2& v : mirror) v.y = 200 - v.y;
            const ShapeRaster a(area(line, 100), 200, 200, 128), b(area(mirror, 100), 200, 200, 128);
            over += pixelsOver(a, 1.3);
            solids = std::max(solids, a.mostSolids());
            for (int y = 0; y < 200; ++y)
                for (int x = 0; x < 200; ++x)
                    if (std::fabs(a.at(x, y).coverage - b.at(x, 199 - y).coverage) > 0.02) ++unlike;
        }
        CHECK(solids <= 1);
        CHECK(unlike == 0);
        CHECK(over == 0);
    }
}

TEST_CASE("a translucent sound wave with points half a pixel apart is even at 2x") {
    // Three tones, over and under the baseline; a point every quarter unit.
    Points wave;
    for (int i = 0; i <= 760; ++i) {
        const float t = static_cast<float>(i), x = 5.26f + t * 0.25f;
        const float tones = std::sin(t * 2.810885f) * 0.6f + std::sin(t * 1.079026f) * 0.3f + std::sin(t * 1.7f) * 0.1f;
        wave.push_back({x, 100 + tones * (0.3f + 0.7f * std::fabs(std::sin(x * 0.03f))) * 95});
    }
    const ShapeRaster r(area(wave, 100, 2), 400, 400, 128);
    CHECK(r.mostSolids() <= 1);
    CHECK(pixelsOver(r, 1.15) == 0);
    CHECK(r.area() > 10000);
}

TEST_CASE("fillArea stays within its data") {
    // Nearly parallel steep edges, whose offset sides meet far away.
    const Points steep{{5.0120f, 8.1724f}, {5.4221f, 24.2325f}, {5.8322f, 33.1432f},
                       {6.2423f, 27.0932f}, {6.6524f, 34.2243f}, {7.0625f, 28.1550f}};
    const auto beyond = [](const Points& line, float base) {
        float top = base, bottom = base;
        for (Vec2 v : line) {
            top = std::min(top, v.y);
            bottom = std::max(bottom, v.y);
        }
        float most = 0;
        for (const wb::Vertex& v : area(line, base).vertices) {
            // Solid within the data and the baseline, the fringe at most a pixel further.
            const float room = (v.color >> 24) == 0 ? 1.01f : 0.01f;
            most = std::max({most, top - room - v.pos.y, v.pos.y - bottom - room, line.front().x - room - v.pos.x,
                             v.pos.x - line.back().x - room});
        }
        return most;
    };
    CHECK(beyond(steep, 20) <= 0);
    Random random(23);
    float most = 0;
    for (int i = 0; i < 600; ++i) {
        const float step = random.in(0.1f, 4);
        const bool oneSided = i % 2 == 0;
        most = std::max(most, beyond(noise(random, step, 6, oneSided ? 98.f : 194.f), 100));
    }
    CHECK(most <= 0);
}

TEST_CASE("fillArea of unevenly spaced points keeps its bounds in order") {
    // The first line gave std::clamp a lower bound above the upper one, which aborts where the
    // standard library checks its arguments (libstdc++ does in unoptimised builds, as in this one).
    CHECK_FALSE(area({{5, 58}, {7.75f, 31}, {8, 36}, {10, 11}, {10.5f, 44}}, 62).indices.empty());
    Random random(41);
    for (int i = 0; i < 4000; ++i) {
        Points line{{5, random.in(5, 60)}};
        for (int n = random.count(3, 12); n > 0; --n)
            line.push_back({line.back().x + random.in(0.1f, 3), random.in(5, 60)});
        CHECK_FALSE(area(line, random.in(20, 70)).indices.empty());
    }
}

TEST_CASE("fillPolygon of thin convex slivers with uneven points stays even") {
    const auto raster = [](const Points& p) {
        wb::DrawList dl;
        wb::Painter painter(dl, 1, {0, 0, 64, 64});
        painter.fillPolygon(p, kHalf);
        return ShapeRaster(dl, 64, 64, 128);
    };
    const ShapeRaster known = raster({{30.49f, 34.6f}, {26.72f, 37.08f}, {22.79f, 39.59f}, {37.96f, 29.48f}, {33.29f, 32.71f}});
    CHECK(known.mostSolids() <= 1);
    CHECK(known.mostCoverage() < 1.1);
    Random random(5);
    int solids = 0;
    double most = 0;
    for (int i = 0; i < 6000; ++i) {
        std::vector<float> angles(static_cast<std::size_t>(random.count(5, 30)));
        for (float& a : angles) a = random.in(0, kTurn);
        std::ranges::sort(angles);
        const float rx = random.in(3, 25), ry = std::exp(random.in(-3, 1)), turned = random.in(0, kTurn / 2);
        Points p;
        for (const float a : angles) {
            const float x = rx * std::cos(a), y = ry * std::sin(a);
            p.push_back({32 + x * std::cos(turned) - y * std::sin(turned), 32 + x * std::sin(turned) + y * std::cos(turned)});
        }
        const ShapeRaster r = raster(p);
        solids = std::max(solids, r.mostSolids());
        most = std::max(most, r.mostCoverage());
    }
    CHECK(solids <= 1);
    CHECK(most < 1.1);
}

TEST_CASE("fillPolygon's work on concave shapes stays far under the square of the points") {
    const auto scratch = wb::detail::makePainterScratch();
    const auto steps = [&](const Points& p) {
        scratch->steps = 0;
        REQUIRE(wb::detail::tessellatePolygon(*scratch, p, 1, wb::Painter::kMaxConcavePoints));
        return scratch->steps;
    };
    Random random(3);
    for (const int n : {1024, 2048, 4096}) {
        CAPTURE(n);
        Points spiral, star, tangle;
        for (int side = 0; side < 2; ++side)
            for (int k = 0; k < n / 2; ++k) {
                const float a = static_cast<float>(side == 0 ? k : n / 2 - 1 - k) * 0.05f, r = (side == 0 ? 5.f : 7.f) + a * 4;
                spiral.push_back({500 + r * std::cos(a), 500 + r * std::sin(a)});
            }
        for (int k = 0; k < n; ++k) {
            const float a = static_cast<float>(k) * kTurn / static_cast<float>(n), r = k % 2 == 0 ? 400.f : 200.f;
            star.push_back({500 + r * std::cos(a), 500 + r * std::sin(a)});
            tangle.push_back({random.in(0, 1000), random.in(0, 1000)});
        }
        // About 13, 27 and 42 a point; the square is 1024 to 4096 a point.
        const std::size_t most = static_cast<std::size_t>(n) * 100;
        CHECK(steps(spiral) < most);
        CHECK(steps(star) < most);
        CHECK(steps(tangle) < most);
    }
}

TEST_CASE("fillPolygon finishes every simple polygon, whatever its work") {
    const auto scratch = wb::detail::makePainterScratch();
    // A band `band` wide coiled round (9000, 9000), a step of `turn` radians a point and `pitch` further out.
    const auto coil = [](int half, float turn, float pitch, float from, float band, float squash) {
        Points out;
        for (int side = 0; side < 2; ++side)
            for (int k = 0; k < half; ++k) {
                const int i = side == 0 ? k : half - 1 - k;
                const float a = static_cast<float>(i) * turn, r = from + static_cast<float>(i) * pitch + (side == 0 ? 0.f : band);
                out.push_back({9000 + r * std::cos(a), 9000 + squash * r * std::sin(a)});
            }
        return out;
    };
    // The interior's triangles tile the outline: as many as it needs, and none beside or over another.
    const auto whole = [&](const Points& p, std::size_t limit) {
        scratch->steps = 0;
        scratch->stepLimit = limit;
        const bool drawn = wb::detail::tessellatePolygon(*scratch, p, 1, wb::Painter::kMaxConcavePoints);
        scratch->stepLimit = 0;
        const auto& mesh = scratch->mesh;
        const std::size_t n = scratch->solid.size();
        double triangles = 0, outline = 0;
        const auto cross = [](Vec2 o, Vec2 a, Vec2 b) {
            return (static_cast<double>(a.x) - static_cast<double>(o.x)) * (static_cast<double>(b.y) - static_cast<double>(o.y)) -
                   (static_cast<double>(a.y) - static_cast<double>(o.y)) * (static_cast<double>(b.x) - static_cast<double>(o.x));
        };
        for (std::size_t i = 0; i + 2 < scratch->triangles.size(); i += 3)
            triangles += std::fabs(cross(mesh[scratch->triangles[i]].pos, mesh[scratch->triangles[i + 1]].pos, mesh[scratch->triangles[i + 2]].pos));
        for (std::size_t i = 0; i < n; ++i) outline += cross(mesh[0].pos, mesh[i].pos, mesh[(i + 1) % n].pos);
        return drawn && scratch->triangles.size() == 3 * (n - 2) && std::fabs(triangles - std::fabs(outline)) < 1e-3 * std::fabs(outline) + 1;
    };
    // The most costly ones known: coils near three points a turn, the second under a pixel wide.
    const Points costly[] = {coil(70, 2.095f, 3.41f * 2.095f / kTurn, 303, 3.41f * 0.23f, 0.93f),
                             coil(200, 2.0944f, 4 * 2.0944f / kTurn, 3000, 1.5f, 1), coil(200, 2.0944f, 4 * 0.6f * 2.0944f / kTurn, 3000, 0.9f, 1)};
    for (const Points& p : costly) {
        CAPTURE(p.size());
        CHECK(whole(p, 0));
        CHECK(scratch->steps < p.size() * p.size());
        // The same when the limit comes at once: it is only for outlines that cross themselves.
        CHECK(whole(p, 10));
    }
    CHECK(whole(coil(2048, 2.0944f, 4 * 0.6f * 2.0944f / kTurn, 3000, 0.9f, 1), 0));
    CHECK(whole(coil(2048, 0.05f, 0.2f, 5, 2, 1), 10));
    Random random(3);
    Points tangle;
    for (int k = 0; k < 4096; ++k) tangle.push_back({random.in(0, 1000), random.in(0, 1000)});
    scratch->steps = 0;
    scratch->stepLimit = 5000;
    CHECK(wb::detail::tessellatePolygon(*scratch, tangle, 1, wb::Painter::kMaxConcavePoints));
    CHECK(scratch->steps < 50000);
}
