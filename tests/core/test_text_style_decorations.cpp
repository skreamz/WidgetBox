// Text decorations over a provider without glyph variants (MonoTestFont): the shadow is the plain
// glyphs drawn again at its offset, its blur is ignored, and no outline is drawn.
#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/widgetbox.hpp"

namespace {

struct Quad {
    wb::Rect rect;
    std::uint32_t color;
};

// The quads of window 0's last frame drawn from MonoTestFont's atlas (TextureId{1}).
std::vector<Quad> glyphQuads(const wb::test::RecordingRenderer& r) {
    std::vector<Quad> out;
    const auto& dl = r.renderCalls.back()[0].drawList;
    for (const auto& c : dl.commands) {
        if (c.texture != wb::TextureId{1}) continue;
        for (std::uint32_t i = 0; i + 6 <= c.indexCount; i += 6) {
            const auto& a = dl.vertices[dl.indices[c.indexOffset + i]];
            const auto& b = dl.vertices[dl.indices[c.indexOffset + i + 2]];
            out.push_back({{a.pos.x, a.pos.y, b.pos.x - a.pos.x, b.pos.y - a.pos.y}, a.color});
        }
    }
    return out;
}

constexpr wb::Color kRed{255, 0, 0, 255};
constexpr wb::Color kBlue{0, 0, 255, 255};

}  // namespace

TEST_CASE("a provider without variants offers none, and the text cache keeps that answer") {
    wb::MonoTestFont f;
    CHECK_FALSE(f.shapeVariantFor("ab", {"x"}, 10, 1, {}, {1, 2}).has_value());
    wb::TextCache cache;
    CHECK(cache.shapeVariant(f, "ab", {"x"}, 10, 1, {}, {1, 2}) == nullptr);
    const auto misses = cache.misses();
    CHECK(cache.shapeVariant(f, "ab", {"x"}, 10, 1, {}, {1, 2}) == nullptr);
    CHECK(cache.misses() == misses);
    CHECK(cache.hits() >= 1);
    // A different variant is a different entry.
    cache.shapeVariant(f, "ab", {"x"}, 10, 1, {}, {2, 2});
    CHECK(cache.misses() == misses + 1);
}

TEST_CASE("over a provider without variants, a shadow is the plain glyphs at its offset and no outline") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    auto& w = ctx.createWindow({.size{400, 100}});
    auto& l = w.root().add<wb::Canvas>().add<wb::Label>("abc");
    ctx.update(0);
    ctx.render();
    const std::vector<Quad> fill = glyphQuads(r);
    REQUIRE(fill.size() == 3);
    const wb::Rect bounds = l.bounds();

    l.setStylePatch(wb::StylePatch{.textOutline = wb::TextOutline{2, kRed},
                                   .textShadow = wb::TextShadow{{3, 4}, 5, kBlue}});
    ctx.update(0);
    ctx.render();
    const std::vector<Quad> q = glyphQuads(r);
    REQUIRE(q.size() == 6);  // the shadow, then the fill: no outline
    for (std::size_t i = 0; i < 3; ++i) {
        CAPTURE(i);
        CHECK(q[i].color == kBlue.packABGR());
        // The blur is ignored: the plain glyph's size, moved by the offset.
        CHECK(q[i].rect.x == doctest::Approx(fill[i].rect.x + 3));
        CHECK(q[i].rect.y == doctest::Approx(fill[i].rect.y + 4));
        CHECK(q[i].rect.w == doctest::Approx(fill[i].rect.w));
        CHECK(q[i].rect.h == doctest::Approx(fill[i].rect.h));
        CHECK(q[3 + i].rect == fill[i].rect);
        CHECK(q[3 + i].color == fill[i].color);
    }
    CHECK(l.bounds() == bounds);

    // An outline alone draws nothing more.
    l.setStylePatch(wb::StylePatch{.textOutline = wb::TextOutline{2, kRed}});
    ctx.update(0);
    ctx.render();
    CHECK(glyphQuads(r).size() == 3);
}
