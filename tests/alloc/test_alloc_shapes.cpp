#include <cstddef>
#include <vector>

#include <doctest/doctest.h>

#include "alloc_counter.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/widget.hpp"

namespace {

// Draws every shape of Painter's custom-drawing calls.
struct Shapes : wb::Widget {
    std::vector<wb::Vec2> star{{20, 0}, {25, 15}, {40, 20}, {25, 25}, {20, 40}, {15, 25}, {0, 20}, {15, 15}};
    std::vector<wb::Vec2> line{{0, 60}, {20, 90}, {40, 50}, {60, 95}, {80, 70}};
    std::vector<wb::Vec2> dense;  // several points a pixel, over and under the baseline
    Shapes() {
        for (int i = 0; i < 400; ++i) dense.push_back({static_cast<float>(i) * 0.25f, i % 3 == 0 ? 120.f : i % 3 == 1 ? 180.f : 140.f});
    }
    wb::Size measure(wb::Size) override { return {200, 200}; }
    void paint(wb::Painter& p) override {
        const wb::Color c{200, 100, 50, 128};
        p.fillPolygon(star, c);
        p.fillArea(line, 75, c);
        p.fillArea(dense, 150, c);
        p.strokePolyline(line, 4, c, wb::LineCap::Round);
        p.fillCircle({150, 50}, 30, c);
        p.strokeCircle({150, 50}, 35, 3, c);
        p.fillPie({150, 130}, 30, 20, 250, c, 12);
        p.fillPie({150, 130}, 30, 270, 60, c);
        p.strokeArc({60, 150}, 30, 220, 280, 12, c, wb::LineCap::Round);
        const wb::LinearGradient g{{10, 60}, {70, 90}, {255, 0, 0, 255}, {0, 0, 255, 0}};
        p.fillPolygon(star, g);
        p.fillArea(line, 75, g);
        p.fillRoundedRect({0, 50, 100, 60}, 8, g);
        p.fillCircle({50, 75}, 30, g);
        p.fillPie({50, 75}, 30, 20, 250, g, 12);
    }
};

}  // namespace

TEST_CASE("custom-drawn shapes allocate nothing once warm") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    win.root().add<Shapes>();
    for (int i = 0; i < 3; ++i) {
        ctx.update(1.0 / 60);
        ctx.paintWindow(win);
    }
    const std::size_t before = wb::test::allocations();
    std::size_t vertices = 0;
    for (int i = 0; i < 50; ++i) {
        ctx.update(1.0 / 60);
        vertices += ctx.paintWindow(win).vertices.size();
    }
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(vertices > 50 * 100);
}
