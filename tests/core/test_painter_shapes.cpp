#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

#include "shape_raster.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/transform.hpp"

using doctest::Approx;
using wb::LineCap;
using wb::Vec2;
using wb::test::insidePolygon;
using wb::test::polygonArea;
using wb::test::ShapeRaster;

namespace {

using Points = std::vector<Vec2>;

constexpr wb::Color kHalf{200, 100, 50, 128};
constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
constexpr float kInf = std::numeric_limits<float>::infinity();

template <class Draw>
wb::DrawList drawn(float scale, Draw&& draw) {
    wb::DrawList dl;
    wb::Painter p(dl, scale, {0, 0, 1000, 1000});
    draw(p);
    return dl;
}

Points star(Vec2 c, float outer, float inner, int tips) {
    Points out;
    for (int i = 0; i < tips * 2; ++i) {
        const float a = static_cast<float>(i) * std::numbers::pi_v<float> / static_cast<float>(tips) + 0.1f;
        const float r = i % 2 == 0 ? outer : inner;
        out.push_back({c.x + r * std::sin(a), c.y - r * std::cos(a)});
    }
    return out;
}

// A band `width` wide wound round `c`.
Points spiral(Vec2 c, float width, float turns, int steps) {
    Points out;
    const auto at = [&](int i, float off) {
        const float a = turns * 2 * std::numbers::pi_v<float> * static_cast<float>(i) / static_cast<float>(steps);
        const float r = 6 + a * width * 2 / (2 * std::numbers::pi_v<float>) + off;
        return Vec2{c.x + r * std::cos(a), c.y + r * std::sin(a)};
    };
    for (int i = 0; i <= steps; ++i) out.push_back(at(i, 0));
    for (int i = steps; i >= 0; --i) out.push_back(at(i, width));
    return out;
}

Points circlePoints(Vec2 c, float r, int n) {
    Points out;
    for (int i = 0; i < n; ++i) {
        const float a = 2 * std::numbers::pi_v<float> * static_cast<float>(i) / static_cast<float>(n);
        out.push_back({c.x + r * std::cos(a), c.y + r * std::sin(a)});
    }
    return out;
}

bool allFinite(const wb::DrawList& dl) {
    return std::ranges::all_of(dl.vertices, [](const wb::Vertex& v) { return std::isfinite(v.pos.x) && std::isfinite(v.pos.y); });
}

// Every vertex lies within `by` of the box of `pts` (pixels).
bool within(const wb::DrawList& dl, const Points& pts, float by) {
    float x0 = kInf, y0 = kInf, x1 = -kInf, y1 = -kInf;
    for (Vec2 v : pts) {
        x0 = std::min(x0, v.x);
        y0 = std::min(y0, v.y);
        x1 = std::max(x1, v.x);
        y1 = std::max(y1, v.y);
    }
    return std::ranges::all_of(dl.vertices, [&](const wb::Vertex& v) {
        return v.pos.x >= x0 - by && v.pos.x <= x1 + by && v.pos.y >= y0 - by && v.pos.y <= y1 + by;
    });
}

// No interior overlap, no fringes adding up, and every pixel close to its true coverage.
void checkEven(const ShapeRaster& r) {
    CHECK(r.mostSolids() == 1);
    CHECK(r.mostCoverage() < 1.02);
}

}  // namespace

TEST_CASE("fillPolygon covers the polygon once, convex or concave, in both windings and at any scale") {
    const std::vector<std::pair<std::string, Points>> shapes{
        {"square", {{5, 5}, {35, 5}, {35, 35}, {5, 35}}},
        {"turned square", {{20.3f, 3.1f}, {37, 20}, {20, 36.7f}, {3.3f, 20.2f}}},
        {"triangle", {{4, 6}, {36, 13}, {15, 37}}},
        {"L", {{5, 5}, {15, 5}, {15, 25}, {35, 25}, {35, 35}, {5, 35}}},
        {"U", {{5, 5}, {12, 5}, {12, 28}, {26, 28}, {26, 5}, {35, 5}, {35, 35}, {5, 35}}},
        {"plus", {{15, 5}, {25, 5}, {25, 15}, {35, 15}, {35, 25}, {25, 25}, {25, 35}, {15, 35}, {15, 25}, {5, 25}, {5, 15}, {15, 15}}},
        {"star", star({20, 20}, 17, 7, 5)},
        {"spiral", spiral({20, 20}, 3, 2.2f, 60)},
        {"collinear points", {{5, 5}, {15, 5}, {35, 5}, {35, 20}, {20, 20}, {20, 25}, {20, 35}, {5, 35}, {5, 30}}},
    };
    for (const auto& [name, pts] : shapes) {
        CAPTURE(name);
        for (const float scale : {1.f, 1.5f, 3.f}) {
            CAPTURE(scale);
            for (const bool reversed : {false, true}) {
                CAPTURE(reversed);
                Points ring = pts;
                if (reversed) std::ranges::reverse(ring);
                const auto dl = drawn(scale, [&](wb::Painter& p) { p.fillPolygon(ring, kHalf); });
                CHECK(dl.commands.size() == 1);
                const int size = static_cast<int>(42 * scale);
                const ShapeRaster r(dl, size, size, 128);
                checkEven(r);
                const double s = static_cast<double>(scale);
                CHECK(r.area() == Approx(polygonArea(ring) * s * s).epsilon(0.03));
                CHECK(r.worstError([&](double x, double y) { return insidePolygon(ring, s, x, y); }) < 0.4);  // at sharp corners
            }
        }
    }
}

TEST_CASE("fillPolygon's colour is the given one, solid inside and clear outside") {
    const auto dl = drawn(1, [](wb::Painter& p) { p.fillPolygon(Points{{5, 5}, {15, 5}, {15, 25}, {35, 25}, {35, 35}, {5, 35}}, kHalf); });
    const ShapeRaster r(dl, 42, 42, 128);
    CHECK(r.at(8, 8).coverage == Approx(1));
    CHECK(r.at(8, 8).r == Approx(200));
    CHECK(r.at(8, 8).g == Approx(100));
    CHECK(r.at(8, 8).b == Approx(50));
    CHECK(r.at(25, 15).layers == 0);  // the notch
    CHECK(r.at(2, 8).layers == 0);
}

TEST_CASE("fillPolygon has no point limit for convex polygons and 4096 for concave ones") {
    const Points round = circlePoints({110, 110}, 100, 5000);
    const auto dl = drawn(1, [&](wb::Painter& p) { p.fillPolygon(round, kHalf); });
    const ShapeRaster r(dl, 220, 220, 128);
    checkEven(r);
    CHECK(r.area() == Approx(polygonArea(round)).epsilon(0.005));
    Points dented = round;
    dented[7] = {110, 110};
    CHECK(drawn(1, [&](wb::Painter& p) { p.fillPolygon(dented, kHalf); }).vertices.empty());
    // At the limit it draws, and evenly.
    const Points most = star({110, 110}, 100, 90, 2048);
    REQUIRE(most.size() == wb::Painter::kMaxConcavePoints);
    const ShapeRaster m(drawn(4, [&](wb::Painter& p) { p.fillPolygon(most, kHalf); }), 880, 880, 128);
    CHECK(m.mostSolids() == 1);
    CHECK(m.area() == Approx(polygonArea(most) * 16).epsilon(0.05));
}

TEST_CASE("fillPolygon of shapes thinner than a pixel, repeated and collinear points has no spikes") {
    const std::vector<std::pair<std::string, Points>> shapes{
        {"thin bar", {{5, 10.1f}, {35, 10.1f}, {35, 10.4f}, {5, 10.4f}}},
        {"needle", {{5, 20}, {35, 20.2f}, {5, 20.4f}}},
        {"small", {{10, 10}, {10.3f, 10}, {10.3f, 10.3f}, {10, 10.3f}}},
        {"thin L", {{5, 5}, {5.3f, 5}, {5.3f, 30}, {30, 30}, {30, 30.3f}, {5, 30.3f}}},
        {"dumbbell", {{5, 5}, {15, 5}, {15, 9.8f}, {25, 9.8f}, {25, 5}, {35, 5}, {35, 15}, {25, 15}, {25, 10.2f}, {15, 10.2f}, {15, 15}, {5, 15}}},
        {"narrow notch", {{5, 5}, {19.8f, 5}, {20, 30}, {20.2f, 5}, {35, 5}, {35, 35}, {5, 35}}},
        {"slot", {{5, 5}, {19.8f, 5}, {19.8f, 30}, {20.2f, 30}, {20.2f, 5}, {35, 5}, {35, 35}, {5, 35}}},
        {"sharp star", star({20, 20}, 17, 1.2f, 9)},
        {"spike of no width", {{5, 20}, {20, 20}, {20, 5}, {20, 20}, {35, 20}, {35, 35}, {5, 35}}},
        {"repeated points", {{5, 5}, {5, 5}, {35, 5}, {35, 5}, {20, 20}, {20, 20}, {35, 35}, {5, 35}, {5, 5}}},
        {"thin spiral", spiral({20, 20}, 0.6f, 4, 120)},
    };
    for (const auto& [name, pts] : shapes) {
        CAPTURE(name);
        for (const bool reversed : {false, true}) {
            CAPTURE(reversed);
            Points ring = pts;
            if (reversed) std::ranges::reverse(ring);
            const auto dl = drawn(1, [&](wb::Painter& p) { p.fillPolygon(ring, kHalf); });
            CHECK_FALSE(dl.vertices.empty());
            CHECK(allFinite(dl));
            CHECK(within(dl, ring, 1.01f));
            const ShapeRaster r(dl, 42, 42, 128);
            CHECK(r.mostSolids() <= 1);
            CHECK(r.mostCoverage() < 1.4);
            // A pixel off the shape by more than the fringe stays clear.
            double stray = 0;
            for (int y = 0; y < 42; ++y)
                for (int x = 0; x < 42; ++x) {
                    bool near = false;
                    for (int j = -8; j <= 8 && !near; ++j)
                        for (int i = -8; i <= 8 && !near; ++i)
                            near = insidePolygon(ring, 1, x + 0.5 + i * 0.15, y + 0.5 + j * 0.15);
                    if (!near) stray = std::max(stray, r.at(x, y).coverage);
                }
            CHECK(stray < 0.35);
            CHECK(std::fabs(r.area() - polygonArea(ring)) < 0.02 * polygonArea(ring) + 0.4 * static_cast<double>([&] {
                float len = 0;
                for (std::size_t i = 0; i < ring.size(); ++i) {
                    const Vec2 d = ring[(i + 1) % ring.size()] - ring[i];
                    len += std::hypot(d.x, d.y);
                }
                return len;
            }()));
        }
    }
}

TEST_CASE("fillPolygon of a finely drawn thin shape keeps its size") {
    for (const float ry : {0.4f, 3.f}) {
        CAPTURE(ry);
        Points oval = circlePoints({0, 0}, 1, 2000);
        for (Vec2& v : oval) v = {100 + 90 * v.x, 20.3f + ry * v.y};
        const ShapeRaster r(drawn(1, [&](wb::Painter& p) { p.fillPolygon(oval, kHalf); }), 200, 42, 128);
        CHECK(r.mostSolids() <= 1);
        CHECK(std::fabs(r.area() - polygonArea(oval)) < (ry < 1 ? 60 : 12));
    }
}

TEST_CASE("fillPolygon ignores bad input and bounds a polygon that crosses itself") {
    const auto empty = [](const Points& pts, float scale = 1) {
        return drawn(scale, [&](wb::Painter& p) { p.fillPolygon(pts, kHalf); }).vertices.empty();
    };
    CHECK(empty({}));
    CHECK(empty({{1, 1}, {5, 5}}));
    CHECK(empty({{1, 1}, {5, 5}, {9, 9}, {3, 3}}));
    CHECK(empty({{4, 4}, {4, 4}, {4, 4}, {4, 4}}));
    CHECK(empty({{1, 1}, {9, kNaN}, {9, 9}}));
    CHECK(empty({{1, 1}, {kInf, 1}, {9, 9}}));
    CHECK(empty({{1, 1}, {1e30f, 1}, {9, 9}}, 1e10f));
    CHECK(empty({{1, 1}, {9, 1}, {9, 9}}, 0));
    CHECK_FALSE(empty({{1, 1}, {9, 1}, {9, 9}}));
    const Points crossing[] = {
        {{5, 5}, {35, 35}, {35, 5}, {5, 35}},                       // a bow tie, no net area
        {{20, 3}, {30, 35}, {4, 14}, {36, 14}, {10, 35}},           // a pentagram: all turns one way
        {{5, 5}, {30, 30}, {30, 8}, {8, 33}, {20, 2}, {25, 38}},
    };
    for (const Points& pts : crossing) {
        const auto dl = drawn(1, [&](wb::Painter& p) { p.fillPolygon(pts, kHalf); });
        CHECK_FALSE(dl.vertices.empty());
        CHECK(allFinite(dl));
        CHECK(within(dl, pts, 33));
        CHECK(ShapeRaster(dl, 80, 80, 128).area() < 1400);
    }
}

TEST_CASE("fillArea covers what lies between the line and the baseline, once") {
    // The outline each area should fill, as polygons.
    struct Case {
        std::string name;
        Points line;
        float base;
        std::vector<Points> filled;
    };
    const Case cases[] = {
        {"flat", {{5, 10}, {35, 10}}, 30, {{{5, 10}, {35, 10}, {35, 30}, {5, 30}}}},
        {"zigzag",
         {{3, 20}, {10, 6}, {17, 22}, {24, 9}, {38, 18}},
         33,
         {{{3, 20}, {10, 6}, {17, 22}, {24, 9}, {38, 18}, {38, 33}, {3, 33}}}},
        {"below", {{5, 30}, {20, 36}, {35, 25}}, 10, {{{5, 30}, {20, 36}, {35, 25}, {35, 10}, {5, 10}}}},
        {"crossing", {{5, 10}, {35, 30}}, 20, {{{5, 10}, {20, 20}, {5, 20}}, {{20, 20}, {35, 30}, {35, 20}}}},
        {"two crossings",
         {{4, 30}, {14, 10}, {26, 10}, {38, 34}},
         20,
         {{{4, 30}, {9, 20}, {4, 20}}, {{9, 20}, {14, 10}, {26, 10}, {31, 20}}, {{31, 20}, {38, 34}, {38, 20}}}},
        {"steps",
         {{5, 20}, {15, 20}, {15, 8}, {25, 8}, {25, 27}, {35, 27}},
         33,
         {{{5, 20}, {15, 20}, {15, 8}, {25, 8}, {25, 27}, {35, 27}, {35, 33}, {5, 33}}}},
        {"a step across the baseline",
         {{5, 10}, {20, 10}, {20, 32}, {35, 32}},
         21,
         {{{5, 10}, {20, 10}, {20, 21}, {5, 21}}, {{20, 21}, {20, 32}, {35, 32}, {35, 21}}}},
        {"touching the baseline",
         {{5, 10}, {20, 30}, {35, 10}},
         30,
         {{{5, 10}, {20, 30}, {5, 30}}, {{20, 30}, {35, 10}, {35, 30}}}},
        {"along the baseline",
         {{4, 30}, {12, 30}, {20, 12}, {28, 30}, {36, 30}},
         30,
         {{{12, 30}, {20, 12}, {28, 30}}}},
    };
    for (const Case& c : cases) {
        CAPTURE(c.name);
        for (const float scale : {1.f, 1.5f, 3.f}) {
            CAPTURE(scale);
            const double s = static_cast<double>(scale);
            const int size = static_cast<int>(42 * scale);
            const auto dl = drawn(scale, [&](wb::Painter& p) { p.fillArea(c.line, c.base, kHalf); });
            const ShapeRaster r(dl, size, size, 128);
            checkEven(r);
            double area = 0;
            for (const Points& f : c.filled) area += polygonArea(f) * s * s;
            CHECK(r.area() == Approx(area).epsilon(0.025));
            CHECK(r.worstError([&](double x, double y) {
                return std::ranges::any_of(c.filled, [&](const Points& f) { return insidePolygon(f, s, x, y); });
            }) < 0.35);
        }
    }
}

TEST_CASE("fillArea of points out of order, thin areas and noise stays between the line and the baseline") {
    // Points left of the last one are skipped, so this is the line 5 -> 20 -> 35.
    const Points back{{5, 10}, {20, 14}, {12, 2}, {19, 39}, {35, 10}}, kept{{5, 10}, {20, 14}, {35, 10}};
    const auto a = drawn(1, [&](wb::Painter& p) { p.fillArea(back, 30, kHalf); });
    const auto b = drawn(1, [&](wb::Painter& p) { p.fillArea(kept, 30, kHalf); });
    REQUIRE(a.vertices.size() == b.vertices.size());
    CHECK(std::ranges::equal(a.vertices, b.vertices, {}, &wb::Vertex::pos, &wb::Vertex::pos));
    // Right to left: one usable point.
    CHECK(drawn(1, [](wb::Painter& p) { p.fillArea(Points{{35, 10}, {20, 12}, {5, 10}}, 30, kHalf); }).vertices.empty());
    // Three points at one x: the middle one encloses nothing.
    const auto c = drawn(1, [](wb::Painter& p) { p.fillArea(Points{{5, 10}, {20, 10}, {20, 2}, {20, 14}, {35, 14}}, 30, kHalf); });
    CHECK(ShapeRaster(c, 42, 42, 128).at(20, 6).layers == 0);

    std::uint32_t seed = 7;
    const auto random = [&seed] {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<float>(seed >> 16) / 65536.f;
    };
    std::vector<std::pair<std::string, Points>> lines{
        {"narrow", {{20.1f, 5}, {20.4f, 5}}},
        {"thin", {{5, 19.8f}, {35, 19.9f}}},
        {"spikes", {{5, 19}, {19.9f, 19}, {20, 3}, {20.1f, 19}, {35, 19}}},
        {"a small step beside a long edge", {{5, 18}, {5, 27}, {13, 1}, {13, 1.4f}, {35, 5}}},
        {"steps at both ends", {{5, 2}, {5, 38}, {30, 5}, {30, 38}}},
        {"a wedge by the wall", {{5, 20.2f}, {35, 14}}},
        {"crossings a pixel apart", {{5, 5}, {14.5f, 5}, {15.3f, 35}, {16, 5}, {35, 5}}},
        {"dips", {{5, 5}, {19.9f, 5}, {20, 19.9f}, {20.1f, 5}, {35, 5}}},
    };
    Points noise;
    for (int i = 0; i <= 600; ++i) noise.push_back({3 + static_cast<float>(i) * 0.06f, 5 + 30 * random()});
    lines.push_back({"noise", noise});
    for (const auto& [name, line] : lines) {
        CAPTURE(name);
        const auto dl = drawn(1, [&](wb::Painter& p) { p.fillArea(line, 20, kHalf); });
        CHECK_FALSE(dl.vertices.empty());
        CHECK(allFinite(dl));
        Points box = line;
        box.push_back({line.front().x, 20});
        CHECK(within(dl, box, 1.01f));
        const ShapeRaster r(dl, 42, 42, 128);
        CHECK(r.mostSolids() <= 1);
        if (name != "noise") CHECK(r.mostCoverage() < 1.4);
    }
}

TEST_CASE("fillArea of data finer than a pixel shows its mean, on both sides of the baseline") {
    // 40 samples a pixel swinging 30 px: over a baseline it stays on one side of, and around one.
    Points wave;
    for (int i = 0; i <= 4000; ++i) wave.push_back({10 + static_cast<float>(i) * 0.025f, i % 2 == 0 ? 20.f : 50.f});
    const ShapeRaster one(drawn(1, [&](wb::Painter& p) { p.fillArea(wave, 60, kHalf); }), 120, 80, 128);
    CHECK(one.mostSolids() == 1);
    CHECK(one.area() == Approx(25 * 100).epsilon(0.03));
    CHECK(one.at(60, 38).coverage == Approx(1));
    CHECK(one.at(60, 30).layers == 0);
    const ShapeRaster both(drawn(1, [&](wb::Painter& p) { p.fillArea(wave, 35, kHalf); }), 120, 80, 128);
    CHECK(both.mostSolids() == 1);
    CHECK(both.area() == Approx(2 * 3.75 * 100).epsilon(0.03));
    CHECK(both.at(60, 32).coverage == Approx(1));
    CHECK(both.at(60, 37).coverage == Approx(1));
    CHECK(both.at(60, 25).layers == 0);
    CHECK(both.at(60, 44).layers == 0);
}

TEST_CASE("fillArea ignores bad input and grows linearly") {
    const auto empty = [](const Points& pts, float base) {
        return drawn(1, [&](wb::Painter& p) { p.fillArea(pts, base, kHalf); }).vertices.empty();
    };
    CHECK(empty({}, 5));
    CHECK(empty({{1, 1}}, 5));
    CHECK(empty({{1, 1}, {9, 1}}, kNaN));
    CHECK(empty({{1, 1}, {9, kInf}}, 5));
    CHECK(empty({{1, 5}, {9, 5}}, 5));   // on the baseline
    CHECK(empty({{1, 1}, {1, 9}}, 5));   // no width
    CHECK(empty({{1, 1}, {1, 9}, {1, 3}}, 5));
    CHECK_FALSE(empty({{1, 1}, {9, 1}}, 5));
    Points wave;
    for (int i = 0; i < 20000; ++i)
        wave.push_back({static_cast<float>(i) * 0.05f, 300 + 200 * std::sin(static_cast<float>(i) * 0.01f)});
    const auto dl = drawn(1, [&](wb::Painter& p) { p.fillArea(wave, 300, kHalf); });
    CHECK(dl.vertices.size() < 5 * wave.size());
    const ShapeRaster r(dl, 1000, 520, 128);
    checkEven(r);
    double area = 0;  // the line's own integral
    for (Vec2 v : wave) area += std::fabs(static_cast<double>(v.y) - 300) * 0.05;
    CHECK(r.area() == Approx(area).epsilon(0.01));
}

TEST_CASE("line caps extend a stroke by nothing or half its width without covering its body again") {
    const Points line{{10, 20}, {30, 20}};
    for (const float scale : {1.f, 3.f}) {
        CAPTURE(scale);
        const double s = static_cast<double>(scale);
        for (const LineCap cap : {LineCap::Butt, LineCap::Round, LineCap::Square}) {
            CAPTURE(static_cast<int>(cap));
            const auto dl = drawn(scale, [&](wb::Painter& p) { p.strokePolyline(line, 8, kHalf, cap); });
            const int size = static_cast<int>(42 * scale);
            const ShapeRaster r(dl, size, size, 128);
            checkEven(r);
            CHECK(r.worstError([&](double x, double y) {
                x /= s;
                y /= s;
                const double out = std::max({10 - x, x - 30, 0.0}), off = std::fabs(y - 20);
                if (cap == LineCap::Butt) return out <= 0 && off < 4;
                if (cap == LineCap::Square) return out < 4 && off < 4;
                return std::hypot(out, off) < 4;
            }) < 0.3);
        }
    }
    // The default is butt, vertex for vertex.
    const auto plain = drawn(1, [&](wb::Painter& p) { p.strokePolyline(line, 8, kHalf); });
    const auto butt = drawn(1, [&](wb::Painter& p) { p.strokePolyline(line, 8, kHalf, LineCap::Butt); });
    CHECK(plain.vertices.size() == 8);
    CHECK(std::ranges::equal(plain.vertices, butt.vertices, {}, &wb::Vertex::pos, &wb::Vertex::pos));
    CHECK(plain.indices == butt.indices);
    // On a slanted, bent line both ends point away from the line.
    const Points bent{{10, 10}, {30, 20}, {15, 34}};
    const ShapeRaster r(drawn(1, [&](wb::Painter& p) { p.strokePolyline(bent, 6, kHalf, LineCap::Round); }), 42, 42, 128);
    CHECK(r.mostSolids() == 1);
    CHECK(r.at(8, 9).coverage > 0.9);
    CHECK(r.at(13, 35).coverage > 0.9);
}

TEST_CASE("shapes go through the transform, the clip and the opacity") {
    const Points ell{{5, 5}, {15, 5}, {15, 25}, {35, 25}, {35, 35}, {5, 35}};
    const auto dl = drawn(1, [&](wb::Painter& p) {
        p.pushClip({0, 0, 60, 30});
        p.pushTransform(wb::Affine2::translation({40, 0}) * wb::Affine2::rotation(90));  // (x, y) -> (40 - y, x)
        p.pushOpacity(0.5f);
        p.fillPolygon(ell, {10, 20, 30, 200});
    });
    const ShapeRaster r(dl, 60, 60, 100);
    CHECK(r.mostSolids() == 1);
    CHECK(r.at(30, 10).coverage == Approx(1));  // (10, 9.5)
    CHECK(r.at(10, 28).coverage == Approx(1));
    CHECK(r.at(20, 20).layers == 0);            // the notch
    CHECK(r.at(10, 31).layers == 0);            // clipped
    CHECK(r.at(30, 10).b == Approx(30));
    const auto none = drawn(1, [&](wb::Painter& p) {
        p.pushTransform(wb::Affine2::scaling({0, 1}));
        p.fillPolygon(ell, kHalf);
        p.fillArea(ell, 40, kHalf);
        p.strokePolyline(ell, 2, kHalf, LineCap::Round);
    });
    CHECK(none.vertices.empty());
}
