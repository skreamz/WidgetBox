#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/crosshair.hpp"
#include "widgetbox/draw.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/theme.hpp"

using doctest::Approx;
using wb::Crosshair;

namespace {

constexpr wb::Color kFg{200, 10, 10, 255};
constexpr wb::Color kHit{10, 200, 10, 255};
constexpr wb::Color kOutline{10, 10, 200, 255};
constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
constexpr wb::Size kWindow{61, 61};  // an odd size: the centre falls between pixels at most scales

// A crosshair filling a 61x61 window, with distinct part colours.
struct Fixture {
    wb::Context ctx;
    wb::Window& win;
    wb::Crosshair& ch;
    float scale;

    explicit Fixture(float dpi = 1)
        : win(makeWindow(ctx, dpi)), ch(win.root().add<wb::Canvas>().add<wb::Crosshair>()), scale(dpi) {
        ch.layout().anchors = {0, 0, 1, 1};
        ctx.update(0);
    }
    static wb::Window& makeWindow(wb::Context& c, float dpi) {
        auto t = std::make_shared<wb::Theme>(*wb::themes::dark());
        t->rule({"Crosshair"}, {.foreground = kFg});
        t->rule({"Crosshair", "", {}, "hit"}, {.foreground = kHit});
        t->rule({"Crosshair", "", {}, "outline"}, {.background = kOutline});
        c.setTheme(t);
        return c.createWindow({.size = kWindow, .dpiScale = dpi});
    }
    const wb::DrawList& paint() {
        ctx.update(0);
        return ctx.paintWindow(win);
    }
    // The widget's centre in physical pixels.
    wb::Vec2 centre() const { return {kWindow.w * 0.5f * scale, kWindow.h * 0.5f * scale}; }
};

// The axis-aligned quads (4 consecutive vertices of one colour) painted in `c`.
std::vector<wb::Rect> quads(const wb::DrawList& dl, wb::Color c) {
    std::vector<wb::Rect> out;
    const std::uint32_t want = c.packABGR();
    for (std::size_t i = 0; i + 3 < dl.vertices.size();) {
        if (dl.vertices[i].color != want) {
            ++i;
            continue;
        }
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
        for (std::size_t j = i; j < i + 4; ++j) {
            x0 = std::min(x0, dl.vertices[j].pos.x);
            x1 = std::max(x1, dl.vertices[j].pos.x);
            y0 = std::min(y0, dl.vertices[j].pos.y);
            y1 = std::max(y1, dl.vertices[j].pos.y);
        }
        out.push_back({x0, y0, x1 - x0, y1 - y0});
        i += 4;
    }
    return out;
}

// The vertices of colour `c`.
std::vector<wb::Vec2> vertices(const wb::DrawList& dl, wb::Color c) {
    std::vector<wb::Vec2> out;
    for (const wb::Vertex& v : dl.vertices)
        if (v.color == c.packABGR()) out.push_back(v.pos);
    return out;
}

bool whole(float v) { return std::fabs(v - std::round(v)) < 1e-3f; }

// The largest and smallest distance of `pts` from `c`.
std::pair<float, float> reach(const std::vector<wb::Vec2>& pts, wb::Vec2 c) {
    float lo = 1e9f, hi = 0;
    for (wb::Vec2 p : pts) {
        const float d = std::hypot(p.x - c.x, p.y - c.y);
        lo = std::min(lo, d);
        hi = std::max(hi, d);
    }
    return {lo, hi};
}

}  // namespace

TEST_CASE("arms are pixel-snapped at every scale") {
    for (float thickness : {2.f, 3.f})
        for (float scale : {1.f, 1.5f, 2.f, 3.f}) {
            CAPTURE(thickness);
            CAPTURE(scale);
            Fixture f(scale);
            f.ch.setArm(8, thickness);
            const wb::DrawList& dl = f.paint();
            const std::vector<wb::Rect> arms = quads(dl, kFg);
            REQUIRE(arms.size() == 4);
            for (const wb::Rect& r : arms) {
                CHECK(whole(r.x));
                CHECK(whole(r.y));
                CHECK(whole(r.x + r.w));
                CHECK(whole(r.y + r.h));
            }
            // fillRect order: left, right, top, bottom.
            const wb::Rect &l = arms[0], &r = arms[1], &t = arms[2], &b = arms[3];
            const float px = std::max(1.f, std::round(thickness * scale));
            CHECK(t.w == Approx(px));
            CHECK(l.h == Approx(px));
            // The thickness is centred on a pixel centre when odd (a pixel edge when even) of the
            // widget's centre.
            const wb::Vec2 c = f.centre();
            const float wantX = std::fmod(px, 2.f) != 0 ? std::floor(c.x) + 0.5f : std::round(c.x);
            const float wantY = std::fmod(px, 2.f) != 0 ? std::floor(c.y) + 0.5f : std::round(c.y);
            CHECK(t.x + t.w * 0.5f == Approx(wantX));
            CHECK(l.y + l.h * 0.5f == Approx(wantY));
            // Symmetric to within 0 px.
            CHECK(l.x + l.w + r.x == Approx(2 * wantX));
            CHECK(l.w == Approx(r.w));
            CHECK(t.y + t.h + b.y == Approx(2 * wantY));
            CHECK(t.h == Approx(b.h));
            CHECK(l.w == Approx(t.h));
            // The outline grows each arm by one physical pixel.
            CHECK(quads(dl, kOutline).size() == 4);
        }
}

TEST_CASE("spread eases toward its target and setSpreadImmediate jumps") {
    Fixture f;
    auto gapPx = [&] {
        const auto arms = quads(f.paint(), kFg);
        return arms.at(1).x - arms.at(0).x - arms.at(0).w;  // the clear span between the side arms
    };
    const float closed = gapPx();
    f.ch.setSpread(1);
    f.ctx.update(Crosshair::kSpreadSeconds / 2);
    CHECK(f.ch.displayedSpread() > 0);
    CHECK(f.ch.displayedSpread() < 1);
    f.ctx.update(Crosshair::kSpreadSeconds);
    CHECK(f.ch.displayedSpread() == 1);
    // The default maxSpreadGap is 16, so the span between the arms is 32 (33 for an odd thickness).
    CHECK(gapPx() == Approx(32).epsilon(0.04));
    CHECK(gapPx() > closed);
    f.ch.setSpreadImmediate(0);
    CHECK(f.ch.displayedSpread() == 0);
    CHECK(gapPx() == Approx(closed));
    f.ch.setMaxSpreadGap(10);
    f.ch.setSpreadImmediate(1);
    CHECK(gapPx() == Approx(20).epsilon(0.06));
}

TEST_CASE("the hit marker shows then expires") {
    Fixture f;
    CHECK_FALSE(f.ch.hitMarkerVisible());
    CHECK(vertices(f.paint(), kHit).empty());
    f.ch.hitMarker();
    CHECK(f.ch.hitMarkerVisible());
    const wb::DrawList& dl = f.paint();
    const std::vector<wb::Vec2> solid = vertices(dl, kHit);
    // Four strokes of one quad (4 solid vertices) each, each running along a diagonal.
    REQUIRE(solid.size() == 16);
    for (std::size_t k = 0; k < 16; k += 4) {
        float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
        for (std::size_t j = k; j < k + 4; ++j) {
            x0 = std::min(x0, solid[j].x);
            x1 = std::max(x1, solid[j].x);
            y0 = std::min(y0, solid[j].y);
            y1 = std::max(y1, solid[j].y);
        }
        CHECK(x1 - x0 > 2);  // a diagonal spans both axes
        CHECK(y1 - y0 > 2);
        const wb::Vec2 mid{(x0 + x1) * 0.5f, (y0 + y1) * 0.5f};
        const wb::Vec2 c = f.centre();
        CHECK(std::fabs(std::fabs(mid.x - c.x) - std::fabs(mid.y - c.y)) < 1.f);
    }
    f.ctx.update(Crosshair::kHitMarkerSeconds + 0.01f);
    CHECK_FALSE(f.ch.hitMarkerVisible());
    CHECK(vertices(f.paint(), kHit).empty());
}

TEST_CASE("a NaN or out-of-range spread is clamped") {
    Fixture f;
    f.ch.setSpreadImmediate(0.5f);
    f.ch.setSpreadImmediate(kNaN);
    CHECK(f.ch.displayedSpread() == 0.5f);
    f.ch.setSpread(kNaN);
    f.ctx.update(1);
    CHECK(f.ch.displayedSpread() == 0.5f);
    f.ch.setSpreadImmediate(-1);
    CHECK(f.ch.displayedSpread() == 0);
    f.ch.setSpreadImmediate(2);
    CHECK(f.ch.displayedSpread() == 1);
    f.ch.setSpreadImmediate(0);
    f.ch.setSpread(2);
    f.ctx.update(1);
    CHECK(f.ch.displayedSpread() == 1);
    f.ch.setSpread(-5);
    f.ctx.update(1);
    CHECK(f.ch.displayedSpread() == 0);
}

TEST_CASE("an idle crosshair does not tick") {
    Fixture f;
    f.ctx.update(0.1);
    wb::test::clearRedraw(f.ctx);
    f.ctx.update(0.1);
    CHECK_FALSE(f.ctx.needsRedraw());
    f.ch.setSpread(1);
    f.ctx.update(0.01);
    CHECK(f.ctx.needsRedraw());
    f.ctx.update(1);  // settled
    wb::test::clearRedraw(f.ctx);
    f.ctx.update(0.1);
    CHECK_FALSE(f.ctx.needsRedraw());
    f.ch.hitMarker();
    f.ctx.update(0.01);
    CHECK(f.ctx.needsRedraw());
    f.ctx.update(1);  // expired
    wb::test::clearRedraw(f.ctx);
    f.ctx.update(0.1);
    CHECK_FALSE(f.ctx.needsRedraw());
}

TEST_CASE("each shape paints its parts") {
    Fixture f;
    const wb::Vec2 c = f.centre();
    SUBCASE("Cross is four arms and no dot") {
        f.ch.setShape(Crosshair::Shape::Cross);
        const wb::DrawList& dl = f.paint();
        CHECK(quads(dl, kFg).size() == 4);
        CHECK(reach(vertices(dl, kFg), c).first > 3);  // nothing at the centre
    }
    SUBCASE("Dot is a single filled circle") {
        f.ch.setShape(Crosshair::Shape::Dot);
        const wb::DrawList& dl = f.paint();
        const auto pts = vertices(dl, kFg);
        REQUIRE_FALSE(pts.empty());
        const auto [lo, hi] = reach(pts, c);
        CHECK(hi <= 2.5f);  // the dot is twice the thickness (4 px) across
        CHECK(vertices(dl, kOutline).size() > 0);
        // Round: more than a quad's four solid vertices.
        CHECK(pts.size() > 4);
    }
    SUBCASE("Circle is a ring") {
        f.ch.setShape(Crosshair::Shape::Circle);
        const wb::DrawList& dl = f.paint();
        const auto [lo, hi] = reach(vertices(dl, kFg), c);
        CHECK(lo > 2.5f);  // hollow
        CHECK(lo < 5.f);   // the gap (4) ...
        CHECK(hi < 8.f);   // ... plus the thickness (2)
        CHECK(vertices(dl, kFg).size() > 16);  // a round stroke, not four quads
    }
    SUBCASE("CrossDot is four arms plus a dot") {
        f.ch.setShape(Crosshair::Shape::CrossDot);
        const wb::DrawList& dl = f.paint();
        const auto [lo, hi] = reach(vertices(dl, kFg), c);
        CHECK(lo < 2.5f);   // the dot
        CHECK(hi > 11.f);   // the arms reach gap + arm
        // The four arms are the only axis-aligned quads of 4 vertices past the dot.
        int far = 0;
        for (const wb::Rect& r : quads(dl, kFg))
            if (std::hypot(r.x + r.w * 0.5f - c.x, r.y + r.h * 0.5f - c.y) > 5) ++far;
        CHECK(far >= 4);
    }
}

TEST_CASE("measure is square and covers the widest spread") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{200, 200}});
    auto& ch = win.root().add<wb::Crosshair>();
    CHECK(ch.measure({1000, 1000}).w == 2 * (16 + 8) + 2);
    CHECK(ch.measure({1000, 1000}).h == 2 * (16 + 8) + 2);
    ch.setArm(10, 3).setMaxSpreadGap(20);
    CHECK(ch.measure({1000, 1000}).w == 2 * (20 + 10) + 3);
    CHECK_FALSE(ch.hitTestVisible());
}
