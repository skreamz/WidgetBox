#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "text_support.hpp"
#include "widgetbox/widgetbox.hpp"

namespace {
bool wholePx(float v) { return std::abs(v - std::round(v)) < 1e-3f; }
}  // namespace

TEST_CASE("install renders a Label through the atlas in the registry") {
    wb::test::RecordingRenderer r; wb::Context ctx; ctx.setRenderer(&r);
    auto& fs = wb::text::install(ctx);
    auto& w = ctx.createWindow({.size{400,100}});
    auto& l = w.root().add<wb::Label>("Hello");
    ctx.update(0); ctx.render();
    REQUIRE(fs.pageCount() == 1);
    auto page = fs.pages()[0];
    CHECK(r.textures.at(page).desc.format == wb::PixelFormat::R8);
    CHECK(r.textures.at(page).desc.width == 1024);
    auto& dl = r.renderCalls.back()[0].drawList;
    auto it = std::ranges::find_if(dl.commands, [&](auto& c){ return c.texture == page; });
    REQUIRE(it != dl.commands.end());
    CHECK(it->indexCount == 5 * 6);
    CHECK(dl.vertices[dl.indices[it->indexOffset]].color == l.style().foreground.packABGR());
    CHECK(fs.cachedGlyphCount() == 5);  // 14 px pen x 0, 10.41, 18.56, 21.95, 25.34: the two l's fall in buckets 2 and 3
}

TEST_CASE("shape: quads carry coverage, clusters and the ligature") {
    wb::test::RecordingRenderer r; wb::Context ctx; ctx.setRenderer(&r);
    wb::text::FontSystem fs(ctx);
    auto run = fs.shape("H", "Inter", 16, 1, {});
    REQUIRE(run.dst.size() == 1);
    CHECK(wb::test::coverageAt(r, run.pages[0], run.uv[0], 1024) > 0);
    CHECK(fs.shape("->", "Inter", 16, 1, {}).dst.size() == 1);
    CHECK(fs.shape("a b", "Inter", 16, 1, {}).clusters == std::vector<std::uint32_t>{0, 2});  // space: no quad
}

TEST_CASE("RTL glyphs are laid out left to right in visual order") {
    wb::Context ctx; wb::text::FontSystem fs(ctx); fs.addFont("Inter", wb::test::hebrewFont());
    auto run = fs.shape("\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D", "Inter", 16, 1, {});
    CHECK(run.clusters == std::vector<std::uint32_t>{6, 4, 2, 0});
    for (std::size_t i = 1; i < run.dst.size(); ++i) CHECK(run.dst[i].x > run.dst[i - 1].x);
}

TEST_CASE("glyph quads are pixel-snapped at fractional positions and scales") {
    wb::test::RecordingRenderer r; wb::Context ctx; ctx.setRenderer(&r);
    auto& fs = wb::text::install(ctx);
    auto& w = ctx.createWindow({.size{400,100}, .dpiScale = 1.5f});
    auto& cv = w.root().add<wb::Canvas>();
    auto& l = cv.add<wb::Label>("Snap me"); l.layout().offsets = {10.3f, 5.2f, 0, 0};
    ctx.update(0); ctx.render();
    auto& dl = r.renderCalls.back()[0].drawList;
    int checked = 0;
    for (auto& c : dl.commands) if (c.texture == fs.pages()[0])
        for (std::uint32_t i = 0; i < c.indexCount; ++i) {
            auto& p = dl.vertices[dl.indices[c.indexOffset + i]].pos;
            CHECK(wholePx(p.x)); CHECK(wholePx(p.y));  // left/top exact, right/bottom within 1e-3
            ++checked;
        }
    REQUIRE(checked >= 6);
}

TEST_CASE("enormous sizes rasterize small, fit one page and scale the quad") {
    wb::test::RecordingRenderer r; wb::Context ctx; ctx.setRenderer(&r);
    wb::text::FontSystem fs(ctx, {.pageSize = 64});
    auto run = fs.shape("H", "Inter", 200, 1, {});
    REQUIRE(run.dst.size() == 1);
    CHECK(fs.pageCount() == 1);
    CHECK(run.dst[0].h == doctest::Approx(145.5).epsilon(0.03));  // cap height 1490/2048 em
    CHECK(run.dst[0].x == std::round(run.dst[0].x));  // the scaled-up quad stays on whole px
    CHECK(run.dst[0].y == std::round(run.dst[0].y));
    CHECK(run.dst[0].w == std::round(run.dst[0].w));
    CHECK(run.dst[0].h == std::round(run.dst[0].h));
    for (auto& [id, t] : r.textures) CHECK(t.desc.width <= 64);
    CHECK(fs.shape("H", "Inter", std::nanf(""), 1, {}).dst.empty());
    CHECK(fs.shape("", "Inter", 16, 1, {}).lineCount == 1);
}

TEST_CASE("wrapped and elided runs report lines and the ellipsis") {
    wb::Context ctx; wb::text::FontSystem fs(ctx);
    auto e = fs.shape("Hello world", "Inter", 16, 1, {.maxWidth = 60, .elide = true});
    CHECK(e.elided); CHECK(e.dst.size() == 6); CHECK(e.clusters.back() == 5);
    auto w = fs.shape("aaaa bbbb cccc", "Inter", 16, 1, {.maxWidth = 50, .wrap = true});
    CHECK(w.lineCount == 3); CHECK(w.dst.back().y > 40);
}
