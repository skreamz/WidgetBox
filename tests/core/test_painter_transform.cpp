#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

#include "widgetbox/font.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/transform.hpp"

using doctest::Approx;
using wb::Affine2;

namespace {

std::uint8_t alphaOf(const wb::Vertex& v) { return static_cast<std::uint8_t>(v.color >> 24); }

float maxX(const wb::DrawList& dl) {
    float m = -1e30f;
    for (const auto& v : dl.vertices) m = std::max(m, v.pos.x);
    return m;
}

// One of every primitive, including a glyph run shaped by MonoTestFont. `explicitDefaults` draws
// the nine-slice through NineSliceDraw (density 1, Linear) and adds an image with an explicit
// Linear filter; otherwise the image takes the default filter.
void paintScene(wb::Painter& p, bool explicitDefaults = false) {
    const wb::Color c{200, 100, 50, 255};
    p.fillRect({2, 3, 10, 12}, c);
    p.fillRoundedRect({20, 4, 30, 20}, 4, c);
    p.strokeRoundedRect({20, 30, 30, 20}, 4, 2, c);
    p.shadow({60, 10, 20, 20}, 4, 6, {1, 2}, {0, 0, 0, 128});
    if (explicitDefaults) {
        wb::NineSliceDraw d;
        d.texture = wb::TextureId{7};
        d.textureSize = {16, 16};
        d.slicePx = wb::Insets::all(4);
        d.density = 1;
        d.filter = wb::TextureFilter::Linear;
        p.nineSlice({5, 40, 30, 30}, d);
        p.image(wb::TextureId{8}, {40, 40, 12, 9}, {0.1f, 0.2f, 0.5f, 0.5f}, c, wb::TextureFilter::Linear);
    } else {
        p.nineSlice(wb::TextureId{7}, {5, 40, 30, 30}, wb::Insets::all(4), {16, 16});
        p.image(wb::TextureId{8}, {40, 40, 12, 9}, {0.1f, 0.2f, 0.5f, 0.5f}, c);
    }
    p.fillGradient({40, 60, 20, 10}, c, {0, 0, 255, 255}, {0, 255, 0, 255}, {255, 255, 255, 0});
    const wb::Vec2 pts[] = {{0, 80}, {20, 85}, {30, 95}};
    p.strokePolyline(pts, 2, c);
    wb::MonoTestFont font;
    const wb::GlyphRun run = font.shape("Hi there", "", 14, p.scale(), {});
    p.glyphRun(run, {3.3f, 70.7f}, c);
}

bool sameVertex(const wb::Vertex& a, const wb::Vertex& b) {
    return a.pos == b.pos && a.uv == b.uv && a.color == b.color;
}

bool sameCmd(const wb::DrawCmd& a, const wb::DrawCmd& b) {
    return a.texture == b.texture && a.effect == b.effect && a.clip == b.clip &&
           a.indexOffset == b.indexOffset && a.indexCount == b.indexCount &&
           a.shadowParams == b.shadowParams && a.shadowRect == b.shadowRect && a.filter == b.filter;
}

}  // namespace

TEST_CASE("rasterStep snaps up to quarter octaves") {
    using P = wb::Painter;
    CHECK(P::rasterStep(1.f) == 1.f);
    CHECK(P::rasterStep(1.00005f) == 1.f);
    CHECK(P::rasterStep(0.9f) == 1.f);
    CHECK(P::rasterStep(1.1f) == Approx(1.18920712f));
    CHECK(P::rasterStep(0.6f) == Approx(0.70710678f));
    CHECK(P::rasterStep(0.5f) == 0.5f);
    CHECK(P::rasterStep(100.f) == 16.f);
    CHECK(P::rasterStep(0.001f) == 0.0625f);
    CHECK(P::rasterStep(0.f) == 0.f);
    CHECK(P::rasterStep(-1.f) == 0.f);
    CHECK(P::rasterStep(NAN) == 0.f);
    CHECK(P::rasterStep(INFINITY) == 0.f);
}

TEST_CASE("Affine2 composes, inverts and maps bounds") {
    CHECK((Affine2::translation({10, 0}) * Affine2::scaling({2, 2})).map({1, 1}) == wb::Vec2{12, 2});
    const wb::Vec2 r = Affine2::rotation(90).map({10, 0});
    CHECK(std::abs(r.x - 0.f) <= 1e-5f);
    CHECK(std::abs(r.y - 10.f) <= 1e-5f);
    CHECK_FALSE(Affine2::scaling({0, 1}).inverted().has_value());
    CHECK_FALSE(Affine2{NAN, 0, 0, 1, 0, 0}.inverted().has_value());
    const auto inv = (Affine2::translation({5, -3}) * Affine2::rotation(30)).inverted();
    REQUIRE(inv.has_value());
    const wb::Vec2 back = (*inv * Affine2::translation({5, -3}) * Affine2::rotation(30)).map({7, 9});
    CHECK(back.x == Approx(7.f));
    CHECK(back.y == Approx(9.f));
    CHECK(Affine2::rotation(45).mapBounds({0, 0, 10, 10}).w == Approx(14.142136f));
    CHECK(Affine2{}.isIdentity());
    CHECK(Affine2::translation({1, 2}).isTranslation());
    CHECK_FALSE(Affine2::scaling({2, 2}).isTranslation());
    CHECK(Affine2::scaling({2, 3}).maxScale() == 3.f);
}

TEST_CASE("RenderTransform builds its matrix about the origin") {
    wb::RenderTransform t;
    CHECK(t.isIdentity());
    t.origin = {0, 0};
    CHECK(t.isIdentity());
    t.scale = {2, 2};
    CHECK_FALSE(t.isIdentity());
    t.origin = {0.5f, 0.5f};
    // Scaled about the centre of {10, 10, 20, 20}: the centre stays, a corner moves out.
    const Affine2 m = t.matrix({10, 10, 20, 20});
    CHECK(m.map({20, 20}) == wb::Vec2{20, 20});
    CHECK(m.map({10, 10}) == wb::Vec2{0, 0});
    t.translate = {3, 4};
    CHECK(t.matrix({10, 10, 20, 20}).map({20, 20}) == wb::Vec2{23, 24});
}

TEST_CASE("an identity transform and opacity 1 leave the draw list byte-identical") {
    wb::DrawList plain, pushed;
    {
        wb::Painter p(plain, 1.25f, {0, 0, 200, 200});
        paintScene(p);
    }
    {
        wb::Painter p(pushed, 1.25f, {0, 0, 200, 200});
        p.pushTransform(Affine2{});
        p.pushOpacity(1);
        paintScene(p);
        p.popOpacity();
        p.popTransform();
    }
    REQUIRE(plain.vertices.size() == pushed.vertices.size());
    REQUIRE(plain.commands.size() == pushed.commands.size());
    CHECK(plain.indices == pushed.indices);
    for (std::size_t i = 0; i < plain.vertices.size(); ++i)
        CHECK(sameVertex(plain.vertices[i], pushed.vertices[i]));
    for (std::size_t i = 0; i < plain.commands.size(); ++i)
        CHECK(sameCmd(plain.commands[i], pushed.commands[i]));
}

TEST_CASE("a list without filters is byte-identical to before") {
    for (float scale : {1.0f, 1.25f, 1.5f}) {
        CAPTURE(scale);
        wb::DrawList plain, explicitList;
        {
            wb::Painter p(plain, scale, {0, 0, 200, 200});
            paintScene(p);
        }
        {
            wb::Painter p(explicitList, scale, {0, 0, 200, 200});
            paintScene(p, true);
        }
        REQUIRE(plain.vertices.size() == explicitList.vertices.size());
        REQUIRE(plain.commands.size() == explicitList.commands.size());
        CHECK(plain.indices == explicitList.indices);
        for (std::size_t i = 0; i < plain.vertices.size(); ++i)
            CHECK(sameVertex(plain.vertices[i], explicitList.vertices[i]));
        for (std::size_t i = 0; i < plain.commands.size(); ++i) {
            CHECK(sameCmd(plain.commands[i], explicitList.commands[i]));
            CHECK(plain.commands[i].filter == wb::TextureFilter::Linear);
        }
    }
}

TEST_CASE("a translation residual is rounded to whole physical pixels") {
    wb::DrawList dl;
    wb::Painter p(dl, 1.5f, {0, 0, 200, 200});
    p.pushTransform(Affine2::translation({10.2f, 3.3f}));
    CHECK(p.scale() == 1.5f);
    p.fillRect({0, 0, 10, 10}, {255, 255, 255, 255});
    REQUIRE(!dl.vertices.empty());
    CHECK(dl.vertices.front().pos == wb::Vec2{15, 5});
}

TEST_CASE("a scale transform tessellates at the raster step with a half-pixel fringe") {
    const wb::Color c{255, 255, 255, 255};
    {
        wb::DrawList dl;
        wb::Painter p(dl, 1.f, {0, 0, 200, 200});
        p.pushTransform(Affine2::scaling({2, 2}));
        CHECK(p.scale() == 2.f);
        CHECK(p.baseScale() == 1.f);
        p.fillRoundedRect({0, 0, 20, 20}, 4, c);
        CHECK(maxX(dl) == Approx(40.5f));
    }
    {
        wb::DrawList dl;
        wb::Painter p(dl, 1.f, {0, 0, 200, 200});
        p.pushTransform(Affine2::scaling({1.1f, 1.1f}));
        const float k = wb::Painter::rasterStep(1.1f);
        CHECK(p.scale() == k);
        p.fillRoundedRect({0, 0, 20, 20}, 4, c);
        CHECK(maxX(dl) == Approx((20 * k + 0.5f) * (1.1f / k)));
    }
}

TEST_CASE("text is never magnified up to 16x") {
    for (float s : {0.3f, 0.75f, 1.f, 1.05f, 1.5f, 2.3f, 7.f}) {
        CAPTURE(s);
        wb::DrawList dl;
        wb::Painter p(dl, 1.25f, {0, 0, 200, 200});
        p.pushTransform(Affine2::scaling({s, s}));
        CHECK(p.transform().maxScale() * p.baseScale() / p.scale() <= 1 + 1e-6f);
    }
    // A non-uniform parent scale around a rotated child, and a shear: the largest stretch is
    // the largest singular value, not a column's length.
    {
        wb::DrawList dl;
        wb::Painter p(dl, 1.f, {0, 0, 200, 200});
        p.pushTransform(Affine2::scaling({2, 1}));
        p.pushTransform(Affine2::rotation(45));
        CHECK(p.transform().maxScale() == Approx(2.f));
        CHECK(2.f * p.baseScale() / p.scale() <= 1 + 1e-6f);
    }
    {
        wb::DrawList dl;
        wb::Painter p(dl, 1.f, {0, 0, 200, 200});
        p.pushTransform(Affine2{1, 0, 1, 1, 0, 0});
        CHECK(p.transform().maxScale() == Approx(1.6180340f));
        CHECK(1.6180340f * p.baseScale() / p.scale() <= 1 + 1e-6f);
    }
    // The documented stretch: the raster step caps at 16.
    wb::DrawList dl;
    wb::Painter p(dl, 1.f, {0, 0, 200, 200});
    p.pushTransform(Affine2::scaling({32, 32}));
    CHECK(p.scale() == 16.f);
    CHECK(p.transform().maxScale() * p.baseScale() / p.scale() == Approx(2.f));
}

TEST_CASE("a rotation maps vertices, anti-aliases fillRect and clips to the bounding box") {
    {
        wb::DrawList dl;
        wb::Painter p(dl, 1.f, {0, 0, 200, 200});
        p.pushTransform(Affine2::rotation(30));
        p.fillRect({10, 10, 20, 20}, {255, 255, 255, 255});
        CHECK(dl.vertices.size() == 8);
        CHECK(std::ranges::count_if(dl.vertices, [](const wb::Vertex& v) { return alphaOf(v) == 0; }) == 4);
    }
    wb::DrawList dl;
    wb::Painter p(dl, 1.f, {-100, -100, 200, 200});
    p.pushTransform(Affine2::rotation(90));  // x' = -y, y' = x
    p.pushClip({0, 0, 10, 20});
    CHECK(dl.commands.empty());  // a pushClip alone emits no command
    p.fillRect({2, 2, 4, 4}, {255, 255, 255, 255});
    REQUIRE(dl.commands.size() == 1);
    const wb::Rect clip = dl.commands.front().clip;
    CHECK(clip.x == Approx(-20.f));
    CHECK(clip.y == Approx(0.f));
    CHECK(clip.w == Approx(20.f));
    CHECK(clip.h == Approx(10.f));
    // The rect's corners are rotated: (2, 2) lands at (-2, 2).
    bool found = false;
    for (const auto& v : dl.vertices)
        if (alphaOf(v) == 255 && std::abs(v.pos.x + 2.5f) < 1e-3f && std::abs(v.pos.y - 2.5f) < 1e-3f) found = true;
    CHECK(found);  // the AA polygon insets its solid ring by half a pixel
}

TEST_CASE("a shadow keeps its local frame in uv under rotation") {
    const wb::Rect r{40, 30, 40, 10};
    const wb::Vec2 c = r.center();
    wb::DrawList plain, turned;
    {
        wb::Painter p(plain, 1.f, {0, 0, 200, 200});
        p.shadow(r, 2, 4, {}, {0, 0, 0, 255});
    }
    {
        wb::Painter p(turned, 1.f, {0, 0, 200, 200});
        p.pushTransform(Affine2::translation(c) * Affine2::rotation(45) * Affine2::translation({-c.x, -c.y}));
        p.shadow(r, 2, 4, {}, {0, 0, 0, 255});
    }
    REQUIRE(plain.vertices.size() == 4);
    REQUIRE(turned.vertices.size() == 4);
    const Affine2 rot = Affine2::translation(c) * Affine2::rotation(45) * Affine2::translation({-c.x, -c.y});
    for (std::size_t i = 0; i < 4; ++i) {
        CHECK(plain.vertices[i].uv == turned.vertices[i].uv);
        const wb::Vec2 want = rot.map(plain.vertices[i].pos);
        CHECK(turned.vertices[i].pos.x == Approx(want.x).epsilon(1e-4));
        CHECK(turned.vertices[i].pos.y == Approx(want.y).epsilon(1e-4));
    }
    REQUIRE(turned.commands.size() == 1);
    CHECK(turned.commands.front().shadowRect.w == plain.commands.front().shadowRect.w);
    CHECK(turned.commands.front().shadowRect.h == plain.commands.front().shadowRect.h);
    // Positioned where the centre lands (here the pivot, so it stays).
    CHECK(turned.commands.front().shadowRect.center().x == Approx(c.x));
    CHECK(turned.commands.front().shadowRect.center().y == Approx(c.y));
}

TEST_CASE("opacity multiplies vertex alpha and nests") {
    const wb::Color c{10, 20, 30, 200};
    wb::DrawList dl;
    wb::Painter p(dl, 1.f, {0, 0, 100, 100});
    p.pushOpacity(0.5f);
    p.pushOpacity(0.5f);
    CHECK(p.opacity() == 0.25f);
    p.fillRect({0, 0, 10, 10}, c);
    CHECK(alphaOf(dl.vertices.back()) == 50);
    CHECK((dl.vertices.back().color & 0x00FFFFFFu) == (c.packABGR() & 0x00FFFFFFu));
    p.popOpacity();
    p.fillRect({0, 0, 10, 10}, c);
    CHECK(alphaOf(dl.vertices.back()) == 100);
    p.popOpacity();
    p.pushOpacity(2.f);
    CHECK(p.opacity() == 1.f);
    p.fillRect({0, 0, 10, 10}, c);
    CHECK(alphaOf(dl.vertices.back()) == 200);
    p.popOpacity();
    p.pushOpacity(NAN);
    CHECK(p.opacity() == 1.f);
    p.fillRect({0, 0, 10, 10}, c);
    CHECK(alphaOf(dl.vertices.back()) == 200);
    p.popOpacity();
    p.pushOpacity(-1.f);
    CHECK(p.opacity() == 0.f);
}

TEST_CASE("a singular transform draws nothing") {
    wb::DrawList dl;
    wb::Painter p(dl, 1.f, {0, 0, 200, 200});
    p.pushTransform(Affine2::scaling({0, 1}));
    CHECK(p.degenerate());
    paintScene(p);
    p.pushClip({0, 0, 10, 10});
    p.fillRect({0, 0, 5, 5}, {255, 255, 255, 255});
    p.popClip();
    CHECK(dl.vertices.empty());
    CHECK(dl.indices.empty());
    CHECK(dl.commands.empty());
    p.popTransform();
    CHECK_FALSE(p.degenerate());
    p.fillRect({0, 0, 10, 10}, {255, 255, 255, 255});
    CHECK(dl.vertices.size() == 4);
    REQUIRE(dl.commands.size() == 1);
    CHECK(dl.commands.front().clip == wb::Rect{0, 0, 200, 200});
}

TEST_CASE("a transform whose scale overflows float draws nothing") {
    wb::DrawList dl;
    wb::Painter p(dl, 1.f, {0, 0, 200, 200});
    p.pushTransform(Affine2{3e38f, 3e38f, -3e38f, 3e38f, 0, 0});
    CHECK(p.degenerate());
    CHECK(p.scale() == 1.f);
    p.pushClip({0, 0, 10, 10});
    p.fillRect({0, 0, 5, 5}, {255, 255, 255, 255});
    p.popClip();
    CHECK(dl.vertices.empty());
    CHECK(dl.commands.empty());
    p.popTransform();
    CHECK_FALSE(p.degenerate());
}

TEST_CASE("pops without a push are ignored") {
    wb::DrawList dl;
    wb::Painter p(dl, 2.f, {0, 0, 100, 100});
    p.popTransform();
    p.popOpacity();
    p.popClip();
    CHECK(p.transform().isIdentity());
    CHECK(p.opacity() == 1.f);
    CHECK(p.scale() == 2.f);
    CHECK_FALSE(p.degenerate());
    p.pushTransform(Affine2::scaling({2, 2}));
    p.popTransform();
    p.popTransform();
    CHECK(p.scale() == 2.f);
    p.fillRect({1, 1, 2, 2}, {255, 255, 255, 255});
    REQUIRE(dl.vertices.size() == 4);
    CHECK(dl.vertices.front().pos == wb::Vec2{2, 2});
    CHECK(dl.commands.front().clip == wb::Rect{0, 0, 200, 200});
}

TEST_CASE("nested transforms compose in layout units") {
    wb::DrawList dl;
    wb::Painter p(dl, 1.f, {0, 0, 200, 200});
    p.pushTransform(Affine2::translation({10, 0}));
    p.pushTransform(Affine2::scaling({2, 2}));
    CHECK(p.transform().map({1, 1}) == wb::Vec2{12, 2});
    p.fillRect({1, 1, 2, 2}, {255, 255, 255, 255});
    REQUIRE(!dl.vertices.empty());
    CHECK(dl.vertices.front().pos == wb::Vec2{12, 2});
    p.popTransform();
    CHECK(p.transform() == Affine2::translation({10, 0}));
}

TEST_CASE("rotated gradients, images and nine-slices get an anti-aliased fringe") {
    const wb::Color c{200, 100, 50, 255};
    auto count = [&](bool rotate, auto draw) {
        wb::DrawList dl;
        wb::Painter p(dl, 1.f, {0, 0, 200, 200});
        if (rotate) p.pushTransform(Affine2::rotation(30));
        draw(p);
        const auto clear = std::ranges::count_if(dl.vertices, [](const wb::Vertex& v) { return alphaOf(v) == 0; });
        return std::pair{dl.vertices.size(), static_cast<std::size_t>(clear)};
    };
    auto gradient = [&](wb::Painter& p) { p.fillGradient({40, 60, 20, 10}, c, c, c, c); };
    auto image = [&](wb::Painter& p) { p.image(wb::TextureId{7}, {10, 10, 20, 20}, {0, 0, 1, 1}, c); };
    auto nine = [&](wb::Painter& p) { p.nineSlice(wb::TextureId{7}, {5, 40, 30, 30}, wb::Insets::all(4), {16, 16}, c); };
    // Unrotated: the plain quads, untouched.
    CHECK(count(false, gradient) == std::pair<std::size_t, std::size_t>{4, 0});
    CHECK(count(false, image) == std::pair<std::size_t, std::size_t>{4, 0});
    CHECK(count(false, nine) == std::pair<std::size_t, std::size_t>{36, 0});
    // Rotated: a transparent ring around the outer edge.
    for (auto r : {count(true, gradient), count(true, image), count(true, nine)}) {
        CHECK(r.second > 0);
        CHECK(r.first > r.second);
    }
    // The fringe of a textured quad samples its edge texels: its uvs stay inside the quad's.
    wb::DrawList dl;
    wb::Painter p(dl, 1.f, {0, 0, 200, 200});
    p.pushTransform(Affine2::rotation(30));
    p.image(wb::TextureId{7}, {10, 10, 20, 20}, {0.25f, 0.25f, 0.5f, 0.5f}, c);
    for (const auto& v : dl.vertices) {
        CHECK(v.uv.x >= 0.25f);
        CHECK(v.uv.x <= 0.75f);
        CHECK(v.uv.y >= 0.25f);
        CHECK(v.uv.y <= 0.75f);
    }
}
