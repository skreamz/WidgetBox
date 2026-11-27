#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

#include "convex.hpp"
#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/draw.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"
#include "widgetbox/world_anchor.hpp"

using doctest::Approx;

namespace {

constexpr auto kTex = static_cast<wb::TextureId>(7);

std::vector<wb::Vec2> squareAt(float x, float y, float s) { return {{x, y}, {x + s, y}, {x + s, y + s}, {x, y + s}}; }

// Whether `got` is `want` up to rotation of the start.
bool sameRing(const std::vector<wb::Vec2>& got, const std::vector<wb::Vec2>& want) {
    if (got.size() != want.size()) return false;
    for (std::size_t s = 0; s < got.size(); ++s) {
        bool ok = true;
        for (std::size_t i = 0; i < got.size() && ok; ++i) {
            const wb::Vec2 a = got[(s + i) % got.size()], b = want[i];
            ok = std::fabs(a.x - b.x) < 1e-4f && std::fabs(a.y - b.y) < 1e-4f;
        }
        if (ok) return true;
    }
    return false;
}

}  // namespace

TEST_CASE("imagePolygon of a square draws its texture with uvs at the corners") {
    wb::DrawList dl;
    wb::Painter p(dl, 1, {0, 0, 100, 100});
    const auto pts = squareAt(5, 5, 10);
    const std::vector<wb::Vec2> uvs{{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    p.imagePolygon(kTex, pts, uvs);
    REQUIRE(dl.commands.size() == 1);
    CHECK(dl.commands[0].texture == kTex);
    CHECK(dl.commands[0].effect == wb::Effect::Textured);
    REQUIRE(dl.vertices.size() == 8);
    for (std::size_t i = 0; i < 4; ++i) {
        // The solid vertex is inset half a pixel: its uv is the uv of its own position (the
        // square maps 10 units to 1), so the texture is not squeezed by the fringe.
        const wb::Vec2 at = dl.vertices[i].pos;
        CHECK(dl.vertices[i].uv.x == Approx((at.x - 5) / 10));
        CHECK(dl.vertices[i].uv.y == Approx((at.y - 5) / 10));
        CHECK((dl.vertices[i].color >> 24) == 255);
        // The fringe vertex takes its edge vertex's uv and alpha 0.
        CHECK(dl.vertices[i + 4].uv.x == Approx(uvs[i].x));
        CHECK(dl.vertices[i + 4].uv.y == Approx(uvs[i].y));
        CHECK((dl.vertices[i + 4].color >> 24) == 0);
    }
}

// Task 8's crispness case found it: the solid vertices are inset half a pixel for the fringe, and
// keeping their edge uv squeezed the texture by one pixel across the polygon, so a map drawn 1:1
// sampled between texels away from the centre.
TEST_CASE("imagePolygon samples 1:1: every solid vertex takes the uv of its own position") {
    // A turned square (a diamond) at scale 2 and an irregular clipped hexagon, both with uvs
    // from one affine map: uv = (x / 64 + y / 128, y / 32 - x / 256) in layout units.
    const auto uvAt = [](wb::Vec2 layout) {
        return wb::Vec2{layout.x / 64 + layout.y / 128, layout.y / 32 - layout.x / 256};
    };
    const std::vector<std::vector<wb::Vec2>> shapes{
        {{20, 4}, {36, 20}, {20, 36}, {4, 20}},
        {{10.25f, 8}, {30, 6.5f}, {41, 18}, {38.5f, 33}, {22, 40.75f}, {9, 28}},
        // A vertex on an edge's midpoint (clipConvex emits one where a clip edge crosses): in
        // line with its neighbours, so its uv comes from the largest triangle of the fan.
        {{4, 4}, {20, 4}, {36, 4}, {36, 36}, {4, 36}},
        // A near-duplicate point (a clip edge passing a corner): the triangles at both are
        // too thin to map from.
        {{4, 4}, {36, 4}, {36.00001f, 4.00001f}, {36, 36}, {4, 36}},
    };
    for (const auto& pts : shapes) {
        CAPTURE(pts.size());
        for (const bool reversed : {false, true}) {
            CAPTURE(reversed);
            std::vector<wb::Vec2> ring = pts;
            if (reversed) std::reverse(ring.begin(), ring.end());
            std::vector<wb::Vec2> uvs;
            for (const wb::Vec2 v : ring) uvs.push_back(uvAt(v));
            wb::DrawList dl;
            wb::Painter p(dl, 2, {0, 0, 100, 100});
            p.imagePolygon(kTex, ring, uvs);
            REQUIRE(dl.vertices.size() == 2 * ring.size());
            for (std::size_t i = 0; i < ring.size(); ++i) {
                const wb::Vertex& v = dl.vertices[i];  // solid, pixels
                const wb::Vec2 want = uvAt(v.pos * 0.5f);
                CHECK(v.uv.x == Approx(want.x).epsilon(1e-5));
                CHECK(v.uv.y == Approx(want.y).epsilon(1e-5));
                // The fringe vertex keeps its edge point's uv.
                const wb::Vertex& f = dl.vertices[i + ring.size()];
                CHECK(f.uv.x == Approx(uvs[i].x));
                CHECK(f.uv.y == Approx(uvs[i].y));
            }
        }
    }
}

TEST_CASE("imagePolygon rejects bad input") {
    wb::DrawList dl;
    wb::Painter p(dl, 1, {0, 0, 1000, 1000});
    const auto pts = squareAt(5, 5, 10);
    const std::vector<wb::Vec2> uvs{{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    const std::vector<wb::Vec2> three{{0, 0}, {1, 0}, {1, 1}};
    p.imagePolygon(kTex, pts, three);  // mismatched
    CHECK(dl.vertices.empty());
    p.imagePolygon(kTex, std::span<const wb::Vec2>(pts).first(2), std::span<const wb::Vec2>(uvs).first(2));
    CHECK(dl.vertices.empty());
    std::vector<wb::Vec2> big(257), bigUv(257);
    for (std::size_t i = 0; i < big.size(); ++i) {
        const float a = static_cast<float>(i) * 6.2831853f / 257.f;
        big[i] = {500 + 100 * std::cos(a), 500 + 100 * std::sin(a)};
    }
    p.imagePolygon(kTex, big, bigUv);
    CHECK(dl.vertices.empty());
    auto nan = pts;
    nan[2].x = std::numeric_limits<float>::quiet_NaN();
    p.imagePolygon(kTex, nan, uvs);
    CHECK(dl.vertices.empty());
    p.imagePolygon(wb::TextureId::Invalid, pts, uvs);
    CHECK(dl.vertices.empty());
    p.imagePolygon(kTex, pts, uvs);  // control: the same input, valid
    CHECK(dl.vertices.size() == 8);
}

TEST_CASE("clipConvex of overlapping squares is their intersection") {
    std::vector<wb::Vec2> out;
    wb::detail::clipConvex(squareAt(0, 0, 10), squareAt(5, 5, 10), out);
    CHECK(sameRing(out, squareAt(5, 5, 5)));
    wb::detail::clipConvex(squareAt(0, 0, 10), squareAt(20, 20, 5), out);
    CHECK(out.empty());
    wb::detail::clipConvex(squareAt(2, 2, 3), squareAt(0, 0, 10), out);
    CHECK(sameRing(out, squareAt(2, 2, 3)));
    // The clip's winding does not matter.
    auto rev = squareAt(5, 5, 10);
    std::reverse(rev.begin(), rev.end());
    wb::detail::clipConvex(squareAt(0, 0, 10), rev, out);
    CHECK(sameRing(out, squareAt(5, 5, 5)));
}

TEST_CASE("clipConvex of touching shapes, a triangle clip and bad clips") {
    std::vector<wb::Vec2> out;
    wb::detail::clipConvex(squareAt(0, 0, 10), squareAt(10, 0, 10), out);  // share an edge
    CHECK(out.empty());
    wb::detail::clipConvex(squareAt(0, 0, 10), squareAt(10, 10, 5), out);  // share a corner
    CHECK(out.empty());
    const std::vector<wb::Vec2> tri{{0, 0}, {10, 0}, {0, 10}};
    wb::detail::clipConvex(squareAt(0, 0, 10), tri, out);
    CHECK(sameRing(out, tri));
    const std::vector<wb::Vec2> line{{0, 0}, {5, 5}, {10, 10}};
    wb::detail::clipConvex(squareAt(0, 0, 10), line, out);
    CHECK(out.empty());
    auto nan = squareAt(5, 5, 10);
    nan[1].y = std::numeric_limits<float>::quiet_NaN();
    wb::detail::clipConvex(squareAt(0, 0, 10), nan, out);
    CHECK(out.empty());
}

TEST_CASE("imagePolygon fringes lie outside in both windings and collinear points draw nothing") {
    const std::vector<wb::Vec2> uvs{{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    auto ccw = squareAt(5, 5, 10);
    std::reverse(ccw.begin(), ccw.end());
    auto ccwUv = uvs;
    std::reverse(ccwUv.begin(), ccwUv.end());
    for (int rev = 0; rev < 2; ++rev) {
        wb::DrawList dl;
        wb::Painter p(dl, 1, {0, 0, 100, 100});
        p.imagePolygon(kTex, rev ? ccw : squareAt(5, 5, 10), rev ? ccwUv : uvs);
        REQUIRE(dl.vertices.size() == 8);
        for (std::size_t i = 0; i < 4; ++i) {
            const auto dist = [](wb::Vec2 v) { return std::hypot(v.x - 10.f, v.y - 10.f); };
            CHECK(dist(dl.vertices[i + 4].pos) > dist(dl.vertices[i].pos));
            CHECK(dist(dl.vertices[i].pos) < std::hypot(5.f, 5.f));  // inset
            CHECK(dist(dl.vertices[i + 4].pos) > std::hypot(5.f, 5.f));
        }
    }
    wb::DrawList dl;
    wb::Painter p(dl, 1, {0, 0, 100, 100});
    const std::vector<wb::Vec2> line{{0, 0}, {5, 5}, {10, 10}}, luv{{0, 0}, {0, 0}, {1, 1}};
    p.imagePolygon(kTex, line, luv);
    CHECK(dl.vertices.empty());
}

TEST_CASE("clipConvex keeps capacity") {
    std::vector<wb::Vec2> out;
    wb::detail::clipConvex(squareAt(0, 0, 10), squareAt(5, 5, 10), out);
    const std::size_t cap = out.capacity();
    const wb::Vec2* data = out.data();
    wb::detail::clipConvex(squareAt(0, 0, 10), squareAt(5, 5, 10), out);
    CHECK(out.capacity() == cap);
    CHECK(out.data() == data);
    wb::detail::clipConvex(squareAt(0, 0, 10), squareAt(50, 5, 10), out);
    CHECK(out.empty());
    CHECK(out.capacity() == cap);
}

TEST_CASE("measureCalls counts measure misses only") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size = {400, 300}});
    auto& leaf = win.root().add<wb::test::CountingLeaf>();
    const std::uint64_t before = wb::test::measureCalls();
    leaf.measureCached({100, 100});
    CHECK(wb::test::measureCalls() == before + 1);
    leaf.measureCached({100, 100});
    CHECK(wb::test::measureCalls() == before + 1);
    leaf.measureCached({120, 100});
    CHECK(wb::test::measureCalls() == before + 2);
}

TEST_CASE("a safe-area canvas anchors inside the safe rect") {
    auto run = [](bool safe) {
        wb::Context ctx;
        auto& win = ctx.createWindow({.size = {400, 300}});
        win.setRespectSafeArea(false);
        win.setSafeInsets({40, 0, 0, 30});
        auto& canvas = win.root().add<wb::Canvas>();
        CHECK(canvas.safeArea() == false);
        canvas.setSafeArea(safe);
        CHECK(canvas.safeArea() == safe);
        canvas.layout().anchors = {0, 0, 1, 1};
        auto& child = canvas.add<wb::test::CountingLeaf>();
        child.layout().anchors = {1, 1, 1, 1};
        child.layout().offsets = {-50, -20, 0, 0};
        ctx.update(0);
        return child.bounds();
    };
    const wb::Rect on = run(true), off = run(false);
    CHECK(on.x == Approx(350));
    CHECK(on.y == Approx(250));
    CHECK(on.w == Approx(50));
    CHECK(on.h == Approx(20));
    CHECK(off.x == Approx(350));
    CHECK(off.y == Approx(280));
    CHECK(off.w == Approx(50));
    CHECK(off.h == Approx(20));
}

TEST_CASE("layer content hashes are unchanged by the Fnv move") {
    wb::DrawList dl;
    wb::Painter p(dl, 1, {0, 0, 200, 200});
    p.beginLayer(wb::Effects{.isolate = true}, {20, 20, 80, 60}, 1);
    p.fillRoundedRect({20, 20, 80, 60}, 8, {200, 120, 40, 255});
    p.image(kTex, {30, 30, 20, 20}, {0, 0, 1, 1}, {255, 255, 255, 200});
    p.endLayer();
    REQUIRE(dl.layers.size() == 1);
    CHECK(dl.layers[0].contentHash == 14419934923071910937ull);
}
