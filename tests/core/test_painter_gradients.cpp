#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

#include "shape_raster.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/transform.hpp"

using doctest::Approx;
using wb::Color;
using wb::LinearGradient;
using wb::Vec2;
using wb::test::ShapeRaster;

namespace {

const std::vector<Vec2> kEll{{5, 5}, {25, 5}, {25, 25}, {55, 25}, {55, 55}, {5, 55}};
const std::vector<Vec2> kLine{{4, 10}, {20, 40}, {33, 8}, {56, 50}};

// Every shape that takes a gradient, in a Color or a LinearGradient.
template <class Fill>
std::vector<std::pair<std::string, std::function<void(wb::Painter&)>>> shapes(Fill fill) {
    return {
        {"polygon", [fill](wb::Painter& p) { p.fillPolygon(kEll, fill); }},
        {"area", [fill](wb::Painter& p) { p.fillArea(kLine, 30, fill); }},
        {"rounded rect", [fill](wb::Painter& p) { p.fillRoundedRect({5, 5, 50, 45}, 8, fill); }},
        {"square rect", [fill](wb::Painter& p) { p.fillRoundedRect({5, 5, 50, 45}, 0, fill); }},
        {"circle", [fill](wb::Painter& p) { p.fillCircle({30, 30}, 25, fill); }},
        {"pie", [fill](wb::Painter& p) { p.fillPie({30, 30}, 25, 40, 250, fill); }},
        {"ring segment", [fill](wb::Painter& p) { p.fillPie({30, 30}, 25, 40, 250, fill, 12); }},
    };
}

wb::DrawList drawn(float scale, const std::function<void(wb::Painter&)>& draw) {
    wb::DrawList dl;
    wb::Painter p(dl, scale, {0, 0, 1000, 1000});
    draw(p);
    return dl;
}

// Channel c (0 red to 3 alpha) of the gradient at a point in layout units, unrounded.
double formula(const LinearGradient& g, double x, double y, int c) {
    const auto wide = [](float v) { return static_cast<double>(v); };
    const double dx = wide(g.to.x) - wide(g.from.x), dy = wide(g.to.y) - wide(g.from.y);
    const double t = std::clamp(((x - wide(g.from.x)) * dx + (y - wide(g.from.y)) * dy) / (dx * dx + dy * dy), 0.0, 1.0);
    const auto channel = [c](Color k) { return static_cast<double>(c == 0 ? k.r : c == 1 ? k.g : c == 2 ? k.b : k.a); };
    return channel(g.start) + (channel(g.end) - channel(g.start)) * t;
}

}  // namespace

TEST_CASE("gradients match the formula in every shape, inside and past both ends") {
    const Color red{250, 10, 40, 255}, blue{20, 200, 240, 90};
    const LinearGradient gradients[] = {
        {{15, 0}, {45, 0}, red, blue},     // across, past both ends
        {{0, 45}, {0, 20}, red, blue},     // upwards
        {{20, 15}, {42, 44}, red, blue},   // slanted
        {{0, 0}, {60, 60}, red, blue},     // the shape lies between the ends
        {{29, 30}, {31, 30.5f}, red, blue},  // steep
        {{200, 0}, {300, 0}, red, blue},   // all before the start
    };
    for (const LinearGradient& g : gradients) {
        CAPTURE(g.from.x);
        CAPTURE(g.from.y);
        for (const auto& [name, draw] : shapes(g)) {
            CAPTURE(name);
            for (const float scale : {1.f, 2.f}) {
                CAPTURE(scale);
                const int size = static_cast<int>(60 * scale);
                const ShapeRaster r(drawn(scale, draw), size, size, 0);
                // The same shape in white tells which pixels are solid.
                const auto white = shapes(Color{255, 255, 255, 255});
                const auto same = std::ranges::find(white, name, [](const auto& s) { return s.first; });
                const ShapeRaster mask(drawn(scale, same->second), size, size);
                double worst = 0;
                int solid = 0;
                for (int y = 0; y < size; ++y)
                    for (int x = 0; x < size; ++x) {
                        if (mask.at(x, y).solids != 1) continue;
                        ++solid;
                        const auto& px = r.at(x, y);
                        if (px.layers != 1) worst = 1000;
                        const double lx = (x + 0.5) / static_cast<double>(scale), ly = (y + 0.5) / static_cast<double>(scale);
                        worst = std::max({worst, std::fabs(px.r - formula(g, lx, ly, 0)), std::fabs(px.g - formula(g, lx, ly, 1)),
                                          std::fabs(px.b - formula(g, lx, ly, 2)),
                                          std::fabs(px.coverage * 255 - formula(g, lx, ly, 3))});
                    }
                CHECK(solid > 300);
                CHECK(worst <= 1.0);
            }
        }
    }
}

TEST_CASE("a gradient of one colour covers what the plain colour does") {
    const Color c{200, 100, 50, 128};
    const auto plain = shapes(c);
    const auto graded = shapes(LinearGradient{{12, 7}, {31, 44}, c, c});
    for (std::size_t i = 0; i < plain.size(); ++i) {
        CAPTURE(plain[i].first);
        for (const bool turned : {false, true}) {
            CAPTURE(turned);
            const auto raster = [&](const std::function<void(wb::Painter&)>& draw) {
                return ShapeRaster(drawn(1, [&](wb::Painter& p) {
                                       if (turned) p.pushTransform(wb::Affine2::translation({30, -10}) * wb::Affine2::rotation(30));
                                       draw(p);
                                   }),
                                   90, 90, 128);
            };
            const ShapeRaster a = raster(plain[i].second), b = raster(graded[i].second);
            double worst = 0;
            for (std::size_t k = 0; k < a.px.size(); ++k)
                worst = std::max(worst, std::fabs(a.px[k].coverage - b.px[k].coverage));
            CHECK(a.area() > 300);
            CHECK(worst < 0.02);
            CHECK(b.mostSolids() == 1);
        }
    }
}

TEST_CASE("gradients fade to nothing, take the opacity and move with the transform") {
    const LinearGradient g{{10, 0}, {50, 0}, {255, 255, 255, 200}, {255, 255, 255, 0}};
    const ShapeRaster r(drawn(1, [&](wb::Painter& p) {
                            p.pushOpacity(0.5f);
                            p.fillRoundedRect({5, 5, 50, 20}, 4, g);
                        }),
                        60, 60, 0);
    CHECK(r.at(7, 15).coverage * 255 == Approx(100).epsilon(0.01));
    CHECK(r.at(29, 15).coverage * 255 == Approx(100 * (1 - 19.5 / 40)).epsilon(0.02));
    CHECK(r.at(52, 15).coverage == Approx(0));
    // Turned a quarter, the gradient that ran right runs down: (x, y) -> (60 - y, x).
    const LinearGradient ramp{{10, 0}, {50, 0}, {0, 0, 0, 255}, {200, 0, 0, 255}};
    const ShapeRaster t(drawn(1, [&](wb::Painter& p) {
                            p.pushTransform(wb::Affine2::translation({60, 0}) * wb::Affine2::rotation(90));
                            p.fillCircle({30, 30}, 25, ramp);
                        }),
                        60, 60, 255);
    CHECK(t.at(30, 7).r == Approx(0));
    CHECK(t.at(30, 29).r == Approx(200 * 19.5 / 40).epsilon(0.02));
    CHECK(t.at(20, 29).r == Approx(200 * 19.5 / 40).epsilon(0.02));
    CHECK(t.at(30, 52).r == Approx(200));
}

TEST_CASE("a gradient without a direction or with a bad point draws nothing") {
    constexpr float kNaN = std::numeric_limits<float>::quiet_NaN(), kInf = std::numeric_limits<float>::infinity();
    const Color a{255, 0, 0, 255}, b{0, 0, 255, 255};
    const std::pair<Vec2, Vec2> bad[] = {{{5, 5}, {5, 5}}, {{kNaN, 5}, {9, 5}}, {{5, 5}, {5, kInf}}, {{-kInf, 5}, {9, 5}}};
    for (const auto& [from, to] : bad)
        for (const auto& [name, draw] : shapes(LinearGradient{from, to, a, b})) {
            CAPTURE(name);
            const auto dl = drawn(1, draw);
            CHECK(dl.vertices.empty());
            CHECK(dl.commands.empty());
        }
    CHECK(drawn(1, [&](wb::Painter& p) {
              p.fillRoundedRect({5, 5, 0, 5}, 2, LinearGradient{{0, 0}, {9, 0}, a, b});
              p.pushTransform(wb::Affine2::scaling({1, 0}));
              p.fillRoundedRect({5, 5, 9, 5}, 2, LinearGradient{{0, 0}, {9, 0}, a, b});
          }).vertices.empty());
}

TEST_CASE("a braced colour is still a colour and a braced gradient a gradient") {
    const auto colour = drawn(1, [](wb::Painter& p) { p.fillCircle({30, 30}, 20, {10, 20, 30, 255}); });
    REQUIRE_FALSE(colour.vertices.empty());
    CHECK(colour.vertices[0].color == (Color{10, 20, 30, 255}).packABGR());
    const auto gradient = drawn(1, [](wb::Painter& p) {
        p.fillCircle({30, 30}, 20, {.from = {10, 0}, .to = {50, 0}, .start = {0, 0, 0, 255}, .end = {200, 0, 0, 255}});
    });
    CHECK(ShapeRaster(gradient, 60, 60).at(30, 30).r == Approx(100).epsilon(0.05));
}
