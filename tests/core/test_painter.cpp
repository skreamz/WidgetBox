#include <algorithm>
#include <cmath>
#include <iterator>
#include <ranges>
#include <span>
#include <vector>

#include <doctest/doctest.h>

#include "widgetbox/painter.hpp"

TEST_CASE("fillRect emits one quad scaled to pixels") {
    wb::DrawList dl; wb::Painter p(dl, 2.0f, {0,0,100,100});
    p.fillRect({5, 5, 10, 10}, {255,0,0,255});
    REQUIRE(dl.commands.size() == 1);
    CHECK(dl.indices.size() == 6);
    auto [minX, maxX] = std::ranges::minmax(dl.vertices | std::views::transform([](auto& v){ return v.pos.x; }));
    CHECK(minX == doctest::Approx(10)); CHECK(maxX == doctest::Approx(30));
}
TEST_CASE("fillRoundedRect has an anti-aliased fringe") {
    wb::DrawList dl; wb::Painter p(dl, 1.0f, {0,0,100,100});
    p.fillRoundedRect({10,10,40,20}, 6, {255,255,255,255});
    bool hasTransparent = std::ranges::any_of(dl.vertices, [](auto& v){ return (v.color >> 24) == 0; });
    CHECK(hasTransparent);          // outer fringe ring with alpha 0
    CHECK(dl.vertices.size() > 8);  // corners tessellated
}
TEST_CASE("fringe vertices keep the RGB and zero the alpha") {
    wb::DrawList dl; wb::Painter p(dl, 1.0f, {0,0,100,100});
    p.fillRoundedRect({10,10,40,20}, 6, {10,20,30,200});
    for (auto& v : dl.vertices) {
        if ((v.color >> 24) == 0) CHECK(v.color == (wb::Color{10,20,30,0}).packABGR());
        else CHECK(v.color == (wb::Color{10,20,30,200}).packABGR());
    }
}
TEST_CASE("radius is clamped to half the smaller side") {
    wb::DrawList dl; wb::Painter p(dl, 1.0f, {0,0,100,100});
    p.fillRoundedRect({0,0,10,4}, 50, {255,255,255,255});
    REQUIRE(!dl.vertices.empty());
    for (auto& v : dl.vertices) { CHECK(v.pos.y >= -1.0f); CHECK(v.pos.y <= 5.0f); }
}
TEST_CASE("strokeRoundedRect is anti-aliased on both edges and stays in bounds") {
    wb::DrawList dl; wb::Painter p(dl, 1.0f, {0,0,100,100});
    p.strokeRoundedRect({10,10,40,20}, 6, 2, {255,255,255,255});
    auto clear = std::ranges::count_if(dl.vertices, [](auto& v){ return (v.color >> 24) == 0; });
    auto solid = std::ranges::count_if(dl.vertices, [](auto& v){ return (v.color >> 24) == 255; });
    CHECK(clear > 0); CHECK(clear == solid);   // two fringe rings, two solid rings
    CHECK(clear + solid == (std::ptrdiff_t)dl.vertices.size());
    for (auto& v : dl.vertices) {
        CHECK(v.pos.x >= 9.4f); CHECK(v.pos.x <= 50.6f);
        CHECK(v.pos.y >= 9.4f); CHECK(v.pos.y <= 30.6f);
    }
}
TEST_CASE("degenerate input emits nothing and never produces NaN") {
    wb::DrawList dl; wb::Painter p(dl, 1.0f, {0,0,100,100});
    const wb::Color c{255,255,255,255};
    p.fillRect({0,0,0,10}, c); p.fillRect({0,0,10,-5}, c);
    p.fillRoundedRect({0,0,0,0}, 4, c); p.fillRoundedRect({0,0,-3,10}, 4, c);
    p.strokeRoundedRect({0,0,0,10}, 4, 2, c); p.strokeRoundedRect({0,0,10,10}, 4, 0, c);
    p.shadow({0,0,0,10}, 4, 4, {}, c);
    p.image(wb::TextureId{1}, {0,0,0,0}, {0,0,1,1});
    p.nineSlice(wb::TextureId{1}, {0,0,10,10}, wb::Insets::all(2), {0,0});
    CHECK(dl.vertices.empty()); CHECK(dl.indices.empty()); CHECK(dl.commands.empty());
}
TEST_CASE("non-positive radius is a sharp corner, tiny shapes have finite vertices") {
    wb::DrawList dl; wb::Painter p(dl, 1.0f, {0,0,100,100});
    p.fillRoundedRect({0,0,10,10}, 0, {255,255,255,255});
    p.fillRoundedRect({0,0,10,10}, -3, {255,255,255,255});
    CHECK(dl.vertices.size() == 8);
    CHECK(dl.indices.size() == 12);
    p.fillRoundedRect({0,0,0.3f,0.3f}, 5, {255,255,255,255});
    p.strokeRoundedRect({0,0,3,3}, 5, 4, {255,255,255,255});
    p.strokeRoundedRect({0,0,20,20}, 5, 0.25f, {255,255,255,255});
    for (auto& v : dl.vertices) { CHECK(std::isfinite(v.pos.x)); CHECK(std::isfinite(v.pos.y)); }
    for (auto i : dl.indices) CHECK(i < dl.vertices.size());
}
TEST_CASE("clip changes split commands and clips intersect") {
    wb::DrawList dl; wb::Painter p(dl, 1.0f, {0,0,100,100});
    p.fillRect({0,0,10,10}, {});
    p.pushClip({0,0,50,50}); p.pushClip({25,25,50,50});
    p.fillRect({0,0,10,10}, {});
    p.popClip(); p.popClip();
    p.fillRect({0,0,10,10}, {});
    REQUIRE(dl.commands.size() == 3);
    CHECK(dl.commands[1].clip.x == 25); CHECK(dl.commands[1].clip.w == 25);
    CHECK(dl.commands[2].clip.w == 100);
}
TEST_CASE("clips are in physical pixels and popClip never underflows") {
    wb::DrawList dl; wb::Painter p(dl, 2.0f, {0,0,100,100});
    p.popClip();
    p.pushClip({10,10,20,20});
    p.fillRect({0,0,5,5}, {});
    p.popClip();
    p.fillRect({0,0,5,5}, {});
    REQUIRE(dl.commands.size() == 2);
    CHECK(dl.commands[0].clip.x == doctest::Approx(20)); CHECK(dl.commands[0].clip.w == doctest::Approx(40));
    CHECK(dl.commands[1].clip.w == doctest::Approx(200));
}
TEST_CASE("same-state draws merge into one command") {
    wb::DrawList dl; wb::Painter p(dl, 1.0f, {0,0,100,100});
    p.fillRect({0,0,1,1}, {}); p.fillRect({2,2,1,1}, {});
    CHECK(dl.commands.size() == 1); CHECK(dl.commands[0].indexCount == 12);
}
TEST_CASE("texture or effect changes split commands with correct offsets") {
    wb::DrawList dl; wb::Painter p(dl, 1.0f, {0,0,100,100});
    p.fillRect({0,0,1,1}, {});
    p.image(wb::TextureId{3}, {0,0,4,4}, {0,0,1,1});
    p.image(wb::TextureId{4}, {0,0,4,4}, {0,0,1,1});
    REQUIRE(dl.commands.size() == 3);
    CHECK(dl.commands[1].indexOffset == 6); CHECK(dl.commands[2].indexOffset == 12);
    CHECK(dl.commands[1].effect == wb::Effect::Textured);
}
TEST_CASE("nineSlice emits 9 quads with corner uvs from slice insets") {
    wb::DrawList dl; wb::Painter p(dl, 1.0f, {0,0,200,200});
    p.nineSlice(wb::TextureId{7}, {0,0,100,50}, wb::Insets::all(8), {32,32});
    CHECK(dl.indices.size() == 9 * 6);
    CHECK(dl.commands[0].texture == wb::TextureId{7});
    CHECK(std::ranges::any_of(dl.vertices, [](auto& v){ return v.uv.x == doctest::Approx(0.25f); }));
}
TEST_CASE("nineSlice shrinks borders when dst is smaller than the slices") {
    wb::DrawList dl; wb::Painter p(dl, 1.0f, {0,0,200,200});
    p.nineSlice(wb::TextureId{7}, {0,0,8,8}, wb::Insets::all(8), {32,32});
    for (auto& v : dl.vertices) { CHECK(v.pos.x >= 0); CHECK(v.pos.x <= 8); CHECK(v.pos.y >= 0); CHECK(v.pos.y <= 8); }
    // 10x10 with 8-unit slices: the corners shrink to 5 units. Snapping the grid lines to whole
    // pixels moves each border by less than 1 px from its exact size.
    for (float scale : {1.0f, 1.25f, 1.5f}) {
        CAPTURE(scale);
        wb::DrawList d2; wb::Painter p2(d2, scale, {0,0,200,200});
        p2.nineSlice(wb::TextureId{7}, {0.3f, 0.3f, 10, 10}, wb::Insets::all(8), {32,32});
        REQUIRE(d2.vertices.size() == 9 * 4);
        const float exact = 5 * scale;
        // Cell (i, j) is quad j * 3 + i; its vertices are top-left, top-right, bottom-right, bottom-left.
        auto cellW = [&](int i) { auto& q = d2.vertices; return q[std::size_t(i) * 4 + 1].pos.x - q[std::size_t(i) * 4].pos.x; };
        auto cellH = [&](int j) { auto& q = d2.vertices; return q[std::size_t(j) * 12 + 3].pos.y - q[std::size_t(j) * 12].pos.y; };
        CHECK(std::abs(cellW(0) - exact) < 1); CHECK(std::abs(cellW(2) - exact) < 1);
        CHECK(std::abs(cellH(0) - exact) < 1); CHECK(std::abs(cellH(2) - exact) < 1);
    }
}
TEST_CASE("glyphs emit one quad per rect with the given effect") {
    wb::DrawList dl; wb::Painter p(dl, 1.0f, {0,0,100,100});
    wb::Rect d[2] = {{0,0,5,5}, {6,0,5,5}}, u[2] = {{0,0,.1f,.1f}, {.1f,0,.1f,.1f}};
    p.glyphs(wb::TextureId{2}, d, u, {}, wb::Effect::SdfText);
    CHECK(dl.indices.size() == 12);
    CHECK(dl.commands[0].effect == wb::Effect::SdfText);
}
TEST_CASE("shadow uses Shadow effect with pixel params") {
    wb::DrawList dl; wb::Painter p(dl, 2.0f, {0,0,100,100});
    p.shadow({10,10,20,20}, 4, 8, {0,2}, {0,0,0,128});
    CHECK(dl.commands[0].effect == wb::Effect::Shadow);
    CHECK(dl.commands[0].shadowParams.x == doctest::Approx(8));   // radius * scale
    CHECK(dl.commands[0].shadowParams.y == doctest::Approx(16));  // blur * scale
}
TEST_CASE("shadow quad is expanded by blur on every side and offset") {
    wb::DrawList dl; wb::Painter p(dl, 1.0f, {0,0,100,100});
    p.shadow({10,10,20,20}, 4, 8, {0,2}, {0,0,0,128});
    auto [minX, maxX] = std::ranges::minmax(dl.vertices | std::views::transform([](auto& v){ return v.pos.x; }));
    auto [minY, maxY] = std::ranges::minmax(dl.vertices | std::views::transform([](auto& v){ return v.pos.y; }));
    CHECK(minX == doctest::Approx(-2)); CHECK(maxX == doctest::Approx(42));   // 1.5 * blur
    CHECK(minY == doctest::Approx(0)); CHECK(maxY == doctest::Approx(44));
}
TEST_CASE("each shadow is its own command carrying its pixel shadowRect") {
    wb::DrawList dl; wb::Painter p(dl, 2.0f, {0,0,100,100});
    p.shadow({10,10,20,20}, 4, 8, {0,2}, {0,0,0,128});
    p.shadow({0,0,5,6}, 4, 8, {1,1}, {0,0,0,128});
    REQUIRE(dl.commands.size() == 2);
    CHECK(dl.commands[0].shadowRect.x == doctest::Approx(20)); CHECK(dl.commands[0].shadowRect.y == doctest::Approx(24));
    CHECK(dl.commands[0].shadowRect.w == doctest::Approx(40)); CHECK(dl.commands[0].shadowRect.h == doctest::Approx(40));
    CHECK(dl.commands[1].shadowRect.x == doctest::Approx(2)); CHECK(dl.commands[1].shadowRect.w == doctest::Approx(10));
    CHECK(dl.commands[1].shadowRect.h == doctest::Approx(12));
}
TEST_CASE("stroke with a radius smaller than the width stays valid") {
    wb::DrawList dl; wb::Painter p(dl, 1.0f, {0,0,100,100});
    p.strokeRoundedRect({0,0,30,30}, 2, 3, {255,255,255,255});
    REQUIRE(!dl.vertices.empty());
    for (auto& v : dl.vertices) { CHECK(std::isfinite(v.pos.x)); CHECK(std::isfinite(v.pos.y)); }
    for (auto i : dl.indices) CHECK(i < dl.vertices.size());
}

#include "widgetbox/font.hpp"

TEST_CASE("glyphs snap quad origins to physical pixels") {
    wb::DrawList dl; wb::Painter p(dl, 1.5f, {0,0,100,100});
    wb::Rect d[1] = {{10.3f, 5.1f, 4, 4}}, u[1] = {{0,0,1,1}};
    p.glyphs(wb::TextureId{2}, d, u, {});
    float minX = 1e9f, minY = 1e9f, maxX = 0;
    for (auto& v : dl.vertices) { minX = std::min(minX, v.pos.x); minY = std::min(minY, v.pos.y); maxX = std::max(maxX, v.pos.x); }
    CHECK(minX == 15); CHECK(minY == 8); CHECK(maxX == 21);  // round(15.45), round(7.65), 15 + 6
}
TEST_CASE("glyphRun snaps the origin once and batches by page") {
    wb::DrawList dl; wb::Painter p(dl, 1.5f, {0,0,100,100});
    wb::GlyphRun run;
    run.dst = {{0,0,4,4}, {4,0,4,4}, {8,0,4,4}}; run.uv = {{0,0,1,1}, {0,0,1,1}, {0,0,1,1}};
    run.pages = {wb::TextureId{2}, wb::TextureId{2}, wb::TextureId{3}};
    p.glyphRun(run, {10.3f, 5.1f}, {255,255,255,255});
    REQUIRE(dl.commands.size() == 2);
    CHECK(dl.commands[0].texture == wb::TextureId{2}); CHECK(dl.commands[0].indexCount == 12);
    CHECK(dl.commands[1].texture == wb::TextureId{3});
    for (auto& v : dl.vertices) { CHECK(v.pos.x == std::round(v.pos.x)); CHECK(v.pos.y == std::round(v.pos.y)); }
    float q2 = 1e9f; for (int i = 4; i < 8; ++i) q2 = std::min(q2, dl.vertices[i].pos.x);
    CHECK(q2 == 21);  // second quad starts at 15 + round(6)
}
TEST_CASE("nineSlice grid lines land on whole pixels") {
    for (float scale : {1.25f, 1.5f}) {
        CAPTURE(scale);
        wb::DrawList dl; wb::Painter p(dl, scale, {0,0,200,200});
        p.nineSlice(wb::TextureId{7}, {0.3f, 0.3f, 33.3f, 20.1f}, wb::Insets::all(3), {32,32});
        REQUIRE(dl.vertices.size() == 9 * 4);
        for (auto& v : dl.vertices) { CHECK(v.pos.x == std::round(v.pos.x)); CHECK(v.pos.y == std::round(v.pos.y)); }
        // Neighbouring cells share their edge exactly: no gap, no overlap.
        auto& q = dl.vertices;
        for (std::size_t j = 0; j < 3; ++j)
            for (std::size_t i = 0; i + 1 < 3; ++i)
                CHECK(q[(j * 3 + i) * 4 + 1].pos.x == q[(j * 3 + i + 1) * 4].pos.x);
        for (std::size_t j = 0; j + 1 < 3; ++j)
            for (std::size_t i = 0; i < 3; ++i)
                CHECK(q[(j * 3 + i) * 4 + 3].pos.y == q[((j + 1) * 3 + i) * 4].pos.y);
    }
}

TEST_CASE("glyphRun with per-glyph colours colours each glyph and skips transparent ones") {
    wb::DrawList dl; wb::Painter p(dl, 1.0f, {0,0,100,100});
    wb::GlyphRun run;
    run.dst = {{0,0,4,4}, {4,0,4,4}, {8,0,4,4}}; run.uv = {{0,0,1,1}, {0,0,1,1}, {0,0,1,1}};
    const wb::Color red{255,0,0,255}, blue{0,0,255,255};
    const wb::Color colors[] = {red, {9,9,9,0}, blue};
    p.glyphRun(run, {0, 0}, std::span<const wb::Color>(colors));
    REQUIRE(dl.vertices.size() == 8);
    CHECK(dl.indices.size() == 12);
    for (int i = 0; i < 4; ++i) CHECK(dl.vertices[static_cast<std::size_t>(i)].color == red.packABGR());
    for (int i = 4; i < 8; ++i) CHECK(dl.vertices[static_cast<std::size_t>(i)].color == blue.packABGR());
    CHECK(dl.vertices[4].pos.x == 8);  // the third glyph's quad
    // A colour count that differs from the glyph count draws nothing.
    wb::DrawList dl2; wb::Painter p2(dl2, 1.0f, {0,0,100,100});
    const wb::Color two[] = {red, blue};
    p2.glyphRun(run, {0, 0}, std::span<const wb::Color>(two));
    CHECK(dl2.vertices.empty());
}

TEST_CASE("glyphRun with pages A, B, A makes three commands") {
    wb::DrawList dl; wb::Painter p(dl, 1.0f, {0,0,100,100});
    wb::GlyphRun run;
    run.dst = {{0,0,4,4}, {4,0,4,4}, {8,0,4,4}}; run.uv = {{0,0,1,1}, {0,0,1,1}, {0,0,1,1}};
    run.pages = {wb::TextureId{2}, wb::TextureId{3}, wb::TextureId{2}};
    p.glyphRun(run, {0, 0}, {255,255,255,255});
    REQUIRE(dl.commands.size() == 3);
    CHECK(dl.commands[0].texture == wb::TextureId{2});
    CHECK(dl.commands[1].texture == wb::TextureId{3});
    CHECK(dl.commands[2].texture == wb::TextureId{2});
    for (auto& c : dl.commands) CHECK(c.indexCount == 6);
}

TEST_CASE("glyphRun with a short pages array uses the atlas for the rest") {
    wb::DrawList dl; wb::Painter p(dl, 1.0f, {0,0,100,100});
    wb::GlyphRun run;
    run.atlas = wb::TextureId{9};
    run.dst = {{0,0,4,4}, {4,0,4,4}, {8,0,4,4}}; run.uv = {{0,0,1,1}, {0,0,1,1}, {0,0,1,1}};
    run.pages = {wb::TextureId{2}};
    p.glyphRun(run, {0, 0}, {255,255,255,255});
    REQUIRE(dl.commands.size() == 2);
    CHECK(dl.commands[0].texture == wb::TextureId{2}); CHECK(dl.commands[0].indexCount == 6);
    CHECK(dl.commands[1].texture == wb::TextureId{9}); CHECK(dl.commands[1].indexCount == 12);
}

TEST_CASE("nineSlice samples a texture sub-region") {
    wb::DrawList dl; wb::Painter p(dl, 1.0f, {0,0,200,200});
    p.nineSlice(wb::TextureId{7}, {0,0,100,50}, wb::Insets::all(8), {64,64}, wb::Rect{32, 0, 32, 32});
    REQUIRE(dl.vertices.size() == 9 * 4);
    for (auto& v : dl.vertices) {
        CHECK(v.uv.x >= 0.5f); CHECK(v.uv.x <= 1.0f);
        CHECK(v.uv.y >= 0.0f); CHECK(v.uv.y <= 0.5f);
    }
    // The first inner u: the region's left edge plus the left slice.
    CHECK(dl.vertices[1].uv.x == 40.f / 64);
    CHECK(dl.vertices[0].uv.x == 0.5f);
    // The first quad's other corners: the inner v is the region's top plus the top slice.
    CHECK(dl.vertices[2].uv.x == 40.f / 64);
    CHECK(dl.vertices[2].uv.y == 8.f / 64);
    CHECK(dl.vertices[3].uv.x == 0.5f);
    CHECK(dl.vertices[3].uv.y == 8.f / 64);
    // The last quad (bottom-right) ends at the region's right and bottom edges.
    CHECK(dl.vertices[8 * 4 + 2].uv.x == 1.0f);
    CHECK(dl.vertices[8 * 4 + 2].uv.y == 0.5f);
    // An empty region is the whole texture, as in the old overload.
    wb::DrawList whole, empty;
    wb::Painter pw(whole, 1.0f, {0,0,200,200}), pe(empty, 1.0f, {0,0,200,200});
    pw.nineSlice(wb::TextureId{7}, {0,0,100,50}, wb::Insets::all(8), {64,64});
    pe.nineSlice(wb::TextureId{7}, {0,0,100,50}, wb::Insets::all(8), {64,64}, wb::Rect{});
    REQUIRE(whole.vertices.size() == empty.vertices.size());
    for (std::size_t i = 0; i < whole.vertices.size(); ++i) {
        CHECK(whole.vertices[i].uv.x == empty.vertices[i].uv.x);
        CHECK(whole.vertices[i].uv.y == empty.vertices[i].uv.y);
    }
}

namespace {
float distToSegment(wb::Vec2 p, wb::Vec2 a, wb::Vec2 b) {
    wb::Vec2 d = b - a, ap = p - a;
    float l2 = d.x * d.x + d.y * d.y;
    float t = l2 > 0 ? std::clamp((ap.x * d.x + ap.y * d.y) / l2, 0.f, 1.f) : 0.f;
    wb::Vec2 q = a + d * t - p;
    return std::sqrt(q.x * q.x + q.y * q.y);
}
}  // namespace

TEST_CASE("strokePolyline stays within half the width plus one px of the path") {
    // A gentle mitred bend, then a hairpin that is bevelled.
    const wb::Vec2 path[] = {{10, 10}, {40, 14}, {70, 10}, {20, 20}};
    constexpr float width = 4, scale = 2;
    wb::DrawList dl; wb::Painter p(dl, scale, {0,0,200,200});
    p.strokePolyline(path, width, {255,255,255,255});
    REQUIRE_FALSE(dl.vertices.empty());
    REQUIRE(dl.commands.size() == 1);
    CHECK(dl.commands[0].effect == wb::Effect::Solid);
    for (auto i : dl.indices) CHECK(i < dl.vertices.size());
    bool fringe = false;
    for (auto& v : dl.vertices) {
        float best = 1e9f;
        for (std::size_t i = 0; i + 1 < std::size(path); ++i)
            best = std::min(best, distToSegment(v.pos, path[i] * scale, path[i + 1] * scale));
        CHECK(best <= width * scale * 0.5f + 1);
        fringe = fringe || (v.color >> 24) == 0;
    }
    CHECK(fringe);  // anti-aliased
    // Fewer than 2 points, or a non-positive width, emit nothing.
    wb::DrawList none; wb::Painter pn(none, 1.0f, {0,0,200,200});
    pn.strokePolyline(std::span(path, 1), width, {255,255,255,255});
    pn.strokePolyline({}, width, {255,255,255,255});
    pn.strokePolyline(path, 0, {255,255,255,255});
    pn.strokePolyline(path, -1, {255,255,255,255});
    CHECK(none.vertices.empty());
    CHECK(none.commands.empty());
}

namespace {
bool hasVertex(const wb::DrawList& dl, wb::Vec2 at, bool solid) {
    for (const auto& v : dl.vertices)
        if (std::abs(v.pos.x - at.x) < 1e-4f && std::abs(v.pos.y - at.y) < 1e-4f && ((v.color >> 24) != 0) == solid)
            return true;
    return false;
}
// A path from (10, 50) to (60, 50), then back at `deg` degrees to the first segment.
std::vector<wb::Vec2> turn(float deg) {
    const float r = deg * 3.14159265f / 180.f;
    return {{10, 50}, {60, 50}, {60 - 40 * std::cos(r), 50 + 40 * std::sin(r)}};
}
}  // namespace

TEST_CASE("strokePolyline mitres a right angle exactly") {
    const wb::Vec2 path[] = {{10, 10}, {50, 10}, {50, 50}};
    wb::DrawList dl; wb::Painter p(dl, 1.0f, {0,0,200,200});
    p.strokePolyline(path, 4, {255,255,255,255});
    CHECK(dl.vertices.size() == 3 * 4);  // three rows, no bevel wedge
    // The joint row lies along the miter (1, -1) * offset: solid at +-1.5, clear at +-2.5.
    CHECK(hasVertex(dl, {51.5f, 8.5f}, true));
    CHECK(hasVertex(dl, {48.5f, 11.5f}, true));
    CHECK(hasVertex(dl, {52.5f, 7.5f}, false));
    CHECK(hasVertex(dl, {47.5f, 12.5f}, false));
}

TEST_CASE("strokePolyline bevels just past the miter limit and mitres just inside it") {
    // The miter is 1 / sin(angle / 2) widths long: 2 at 60 degrees.
    wb::DrawList inside, past;
    wb::Painter pi(inside, 1.0f, {0,0,200,200}), pp(past, 1.0f, {0,0,200,200});
    const auto a = turn(61), b = turn(59);
    pi.strokePolyline(a, 4, {255,255,255,255});
    pp.strokePolyline(b, 4, {255,255,255,255});
    CHECK(inside.vertices.size() == 3 * 4);
    CHECK_FALSE(hasVertex(inside, {60, 50}, true));
    CHECK(past.vertices.size() == 4 * 4 + 1);  // the joint ends one row and starts another
    CHECK(hasVertex(past, {60, 50}, true));     // the bevel wedge's centre
    for (auto i : past.indices) CHECK(i < past.vertices.size());
}

TEST_CASE("fillGradient emits one quad with a colour per corner") {
    wb::DrawList dl; wb::Painter p(dl, 2.0f, {0,0,100,100});
    const wb::Color tl{255, 0, 0, 255}, tr{0, 255, 0, 255}, bl{0, 0, 255, 255}, br{10, 20, 30, 0};
    p.fillGradient({5, 5, 10, 20}, tl, tr, bl, br);
    REQUIRE(dl.commands.size() == 1);
    CHECK(dl.commands[0].effect == wb::Effect::Solid);
    CHECK(dl.indices.size() == 6);
    REQUIRE(dl.vertices.size() == 4);
    // Top-left, top-right, bottom-right, bottom-left (fillRect's order), in pixels.
    CHECK(dl.vertices[0].color == tl.packABGR());
    CHECK(dl.vertices[1].color == tr.packABGR());
    CHECK(dl.vertices[2].color == br.packABGR());
    CHECK(dl.vertices[3].color == bl.packABGR());
    CHECK(dl.vertices[0].pos.x == doctest::Approx(10)); CHECK(dl.vertices[0].pos.y == doctest::Approx(10));
    CHECK(dl.vertices[2].pos.x == doctest::Approx(30)); CHECK(dl.vertices[2].pos.y == doctest::Approx(50));
    // A degenerate rect emits nothing.
    wb::DrawList empty; wb::Painter q(empty, 1.0f, {0,0,100,100});
    q.fillGradient({5, 5, 0, 10}, tl, tr, bl, br);
    q.fillGradient({5, 5, 10, -1}, tl, tr, bl, br);
    CHECK(empty.vertices.empty());
    CHECK(empty.commands.empty());
}

// Layer 3d: filters, density and the half-texel inset rule.
namespace {
// Cell (i, j) of a nine-slice is quad j * 3 + i; its vertices are top-left, top-right,
// bottom-right, bottom-left.
const wb::Vertex& cellVertex(const wb::DrawList& dl, int i, int j, int corner) {
    return dl.vertices[static_cast<std::size_t>((j * 3 + i) * 4 + corner)];
}
}  // namespace

TEST_CASE("a nine-slice at density 2 draws corners at half their texel size") {
    wb::NineSliceDraw d;
    d.texture = wb::TextureId{7};
    d.textureSize = {32, 32};
    d.slicePx = wb::Insets::all(8);
    d.density = 2;
    {
        wb::DrawList dl; wb::Painter p(dl, 1.0f, {0,0,200,200});
        p.nineSlice({0, 0, 40, 40}, d);
        REQUIRE(dl.vertices.size() == 9 * 4);
        for (int k : {0, 2}) {
            CHECK(cellVertex(dl, k, k, 1).pos.x - cellVertex(dl, k, k, 0).pos.x == 4);
            CHECK(cellVertex(dl, k, k, 3).pos.y - cellVertex(dl, k, k, 0).pos.y == 4);
        }
    }
    {
        wb::DrawList dl; wb::Painter p(dl, 2.0f, {0,0,200,200});
        p.nineSlice({0, 0, 40, 40}, d);
        REQUIRE(dl.vertices.size() == 9 * 4);
        for (int k : {0, 2}) {
            CHECK(cellVertex(dl, k, k, 1).pos.x - cellVertex(dl, k, k, 0).pos.x == 8);
            CHECK(cellVertex(dl, k, k, 3).pos.y - cellVertex(dl, k, k, 0).pos.y == 8);
            CHECK((cellVertex(dl, k, k, 1).uv.x - cellVertex(dl, k, k, 0).uv.x) * 32 == 8);
            CHECK((cellVertex(dl, k, k, 3).uv.y - cellVertex(dl, k, k, 0).uv.y) * 32 == 8);
        }
    }
}

TEST_CASE("a scaled cell inside an atlas is inset by half a texel and a 1:1 cell is exact") {
    wb::NineSliceDraw d;
    d.texture = wb::TextureId{7};
    d.textureSize = {64, 64};
    d.regionPx = {10, 10, 20, 20};
    {
        wb::DrawList dl; wb::Painter p(dl, 1.0f, {0,0,200,200});
        p.nineSlice({0, 0, 20, 20}, d);
        REQUIRE(dl.vertices.size() == 9 * 4);
        for (const auto& v : dl.vertices) {
            CHECK((v.uv.x == 10.f / 64 || v.uv.x == 30.f / 64));
            CHECK((v.uv.y == 10.f / 64 || v.uv.y == 30.f / 64));
        }
        CHECK(cellVertex(dl, 1, 1, 0).uv == wb::Vec2{10.f / 64, 10.f / 64});
        CHECK(cellVertex(dl, 1, 1, 2).uv == wb::Vec2{30.f / 64, 30.f / 64});
    }
    {
        wb::DrawList dl; wb::Painter p(dl, 1.0f, {0,0,200,200});
        p.nineSlice({0, 0, 30, 30}, d);
        REQUIRE(dl.vertices.size() == 9 * 4);
        // Only the centre cell has an extent: it is scaled, so its outer edges are inset.
        CHECK(cellVertex(dl, 1, 1, 0).uv == wb::Vec2{10.5f / 64, 10.5f / 64});
        CHECK(cellVertex(dl, 1, 1, 2).uv == wb::Vec2{29.5f / 64, 29.5f / 64});
    }
}

TEST_CASE("an edge on the texture border is never inset") {
    wb::NineSliceDraw d;
    d.texture = wb::TextureId{7};
    d.textureSize = {64, 64};
    d.regionPx = {0, 0, 20, 20};
    wb::DrawList dl; wb::Painter p(dl, 1.0f, {0,0,200,200});
    p.nineSlice({0, 0, 30, 30}, d);
    REQUIRE(dl.vertices.size() == 9 * 4);
    CHECK(cellVertex(dl, 1, 1, 0).uv == wb::Vec2{0, 0});
    CHECK(cellVertex(dl, 1, 1, 2).uv == wb::Vec2{19.5f / 64, 19.5f / 64});
}

TEST_CASE("a rotated nine-slice insets every edge inside the texture") {
    wb::NineSliceDraw d;
    d.texture = wb::TextureId{7};
    d.textureSize = {64, 64};
    d.regionPx = {10, 10, 20, 20};
    d.slicePx = wb::Insets::all(4);
    wb::DrawList dl; wb::Painter p(dl, 1.0f, {0,0,200,200});
    p.pushTransform(wb::Affine2::rotation(0.3f));
    p.nineSlice({0, 0, 20, 20}, d);
    REQUIRE(dl.vertices.size() > 9 * 4);  // the cells and the anti-aliased fringe
    for (const auto& v : dl.vertices) {
        CHECK(v.uv.x >= 10.5f / 64); CHECK(v.uv.x <= 29.5f / 64);
        CHECK(v.uv.y >= 10.5f / 64); CHECK(v.uv.y <= 29.5f / 64);
    }
    CHECK(cellVertex(dl, 0, 0, 0).uv == wb::Vec2{10.5f / 64, 10.5f / 64});
    CHECK(cellVertex(dl, 2, 2, 2).uv == wb::Vec2{29.5f / 64, 29.5f / 64});
    // The inner slice lines are shared by neighbouring cells, never inset.
    CHECK(cellVertex(dl, 0, 0, 2).uv == wb::Vec2{14.f / 64, 14.f / 64});
}

TEST_CASE("a destination smaller than its corners shrinks them and emits no inverted quad") {
    wb::NineSliceDraw d;
    d.texture = wb::TextureId{7};
    d.textureSize = {32, 32};
    d.slicePx = wb::Insets::all(8);
    for (float scale : {1.0f, 1.25f, 1.5f}) {
        CAPTURE(scale);
        wb::DrawList dl; wb::Painter p(dl, scale, {0,0,200,200});
        p.nineSlice({0.3f, 0.3f, 6, 6}, d);
        REQUIRE(dl.vertices.size() == 9 * 4);
        for (std::size_t q = 0; q < 9; ++q) {
            const auto& v0 = dl.vertices[q * 4];
            const auto& v2 = dl.vertices[q * 4 + 2];
            CHECK(v2.pos.x >= v0.pos.x); CHECK(v2.pos.y >= v0.pos.y);
            CHECK(v2.uv.x >= v0.uv.x); CHECK(v2.uv.y >= v0.uv.y);
        }
    }
}

TEST_CASE("the destination snaps to whole pixels at scale 1.5") {
    wb::NineSliceDraw d;
    d.texture = wb::TextureId{7};
    d.textureSize = {32, 32};
    d.slicePx = wb::Insets::all(8);
    wb::DrawList dl; wb::Painter p(dl, 1.5f, {0,0,200,200});
    p.nineSlice({10.3f, 7.7f, 33, 21}, d);
    REQUIRE(dl.vertices.size() == 9 * 4);
    for (const auto& v : dl.vertices) { CHECK(v.pos.x == std::round(v.pos.x)); CHECK(v.pos.y == std::round(v.pos.y)); }
    for (int j = 0; j < 3; ++j)
        for (int i = 0; i + 1 < 3; ++i) CHECK(cellVertex(dl, i, j, 1).pos.x == cellVertex(dl, i + 1, j, 0).pos.x);
    for (int j = 0; j + 1 < 3; ++j)
        for (int i = 0; i < 3; ++i) CHECK(cellVertex(dl, i, j, 3).pos.y == cellVertex(dl, i, j + 1, 0).pos.y);
}

TEST_CASE("nearest and linear draws never share a command") {
    {
        wb::DrawList dl; wb::Painter p(dl, 1.0f, {0,0,100,100});
        p.image(wb::TextureId{3}, {0,0,4,4}, {0,0,1,1}, {255,255,255,255}, wb::TextureFilter::Nearest);
        p.image(wb::TextureId{3}, {4,0,4,4}, {0,0,1,1}, {255,255,255,255}, wb::TextureFilter::Linear);
        REQUIRE(dl.commands.size() == 2);
        CHECK(dl.commands[0].filter == wb::TextureFilter::Nearest);
        CHECK(dl.commands[1].filter == wb::TextureFilter::Linear);
        CHECK(dl.commands[1].indexOffset == 6);
    }
    {
        wb::DrawList dl; wb::Painter p(dl, 1.0f, {0,0,100,100});
        p.image(wb::TextureId{3}, {0,0,4,4}, {0,0,1,1}, {255,255,255,255}, wb::TextureFilter::Nearest);
        p.image(wb::TextureId{3}, {4,0,4,4}, {0,0,1,1}, {255,255,255,255}, wb::TextureFilter::Nearest);
        REQUIRE(dl.commands.size() == 1);
        CHECK(dl.commands[0].filter == wb::TextureFilter::Nearest);
    }
    {
        wb::NineSliceDraw d;
        d.texture = wb::TextureId{3};
        d.textureSize = {16, 16};
        d.filter = wb::TextureFilter::Nearest;
        wb::DrawList dl; wb::Painter p(dl, 1.0f, {0,0,100,100});
        p.nineSlice({0, 0, 16, 16}, d);
        p.image(wb::TextureId{3}, {0,0,4,4}, {0,0,1,1});
        REQUIRE(dl.commands.size() == 2);
        CHECK(dl.commands[0].filter == wb::TextureFilter::Nearest);
        CHECK(dl.commands[1].filter == wb::TextureFilter::Linear);
    }
}
