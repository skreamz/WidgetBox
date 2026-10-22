#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "glyph_atlas.hpp"
#include "glyph_cache.hpp"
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

TEST_CASE("every printable ASCII glyph gets a quad at any size, page size and raster cap") {
    struct Config { int pageSize; float maxRasterPx; };
    std::string drops;
    for (const Config cfg : {Config{32, 256}, Config{64, 1024}, Config{100, 1024}}) {
        wb::Context ctx;
        wb::text::FontSystem fs(ctx, {.pageSize = cfg.pageSize, .maxRasterPx = cfg.maxRasterPx});
        for (float size : {20.0f, 132.0f, 500.0f, 2000.0f, 8192.0f})
            for (char c = '!'; c <= '~'; ++c)
                if (fs.shape(std::string(1, c), "Inter", size, 1, {}).dst.size() != 1)
                    drops += std::string(1, c) + "@" + std::to_string(cfg.pageSize) + "/" +
                             std::to_string(static_cast<int>(cfg.maxRasterPx)) + "/" +
                             std::to_string(static_cast<int>(size)) + " ";
    }
    INFO("dropped glyph@pageSize/maxRasterPx/size: " << drops);
    CHECK(drops.empty());
}

TEST_CASE("installing after the first layout re-measures Labels with Inter") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{400,100}});
    auto& l = w.root().add<wb::Row>().add<wb::Label>("Hello");
    ctx.update(0);
    const float mono = l.bounds().w;
    REQUIRE(mono == doctest::Approx(0.6f * 14 * 5));
    auto& fs = wb::text::install(ctx);
    ctx.update(0);
    const float inter = fs.measure("Hello", ctx.theme().tokens().fontFamily, l.style().fontSize, 1, {}).w;
    CHECK(inter != doctest::Approx(mono));
    CHECK(l.bounds().w == doctest::Approx(inter));
}

TEST_CASE("installing twice replaces the font system and frees the old pages") {
    wb::test::RecordingRenderer r; wb::Context ctx; ctx.setRenderer(&r);
    const wb::TextureId oldPage = wb::text::install(ctx).pages()[0];
    REQUIRE(r.textures.contains(oldPage));
    auto& fs = wb::text::install(ctx);
    CHECK(&ctx.fonts() == &fs);
    CHECK_FALSE(r.textures.contains(oldPage));
    REQUIRE(fs.pageCount() == 1);
    CHECK(fs.pages()[0] != oldPage);
    auto& w = ctx.createWindow({.size{400,100}});
    w.root().add<wb::Label>("Hi");
    ctx.update(0); ctx.render();
    CHECK(wb::test::glyphQuadHeight(r, fs) > 0);
}

TEST_CASE("a run spanning several atlas pages names each glyph's own page") {
    wb::test::RecordingRenderer r; wb::Context ctx; ctx.setRenderer(&r);
    wb::text::FontSystem fs(ctx, {.pageSize = 64, .maxPages = 1});
    auto run = fs.shape("ABCDEFGH", "Inter", 40, 1, {});
    REQUIRE(run.dst.size() == 8);
    REQUIRE(run.pages.size() == 8);
    CHECK(fs.pageCount() > 1);
    CHECK(run.atlas == run.pages.front());
    CHECK(run.pages.front() != run.pages.back());
    for (std::size_t i = 0; i < run.pages.size(); ++i) {
        CHECK(std::ranges::find(fs.pages(), run.pages[i]) != fs.pages().end());
        CHECK(wb::test::coverageAt(r, run.pages[i], run.uv[i], 64) > 0);
    }
}

TEST_CASE("glyph cache keys separate size, face and subpixel bucket") {
    wb::Context ctx;
    FT_Library lib = nullptr;
    REQUIRE(FT_Init_FreeType(&lib) == 0);
    {
        auto regular = wb::text::detail::Face::load(lib, wb::text::interRegular());
        auto bold = wb::text::detail::Face::load(lib, wb::text::interSemiBold());
        REQUIRE(regular);
        REQUIRE(bold);
        wb::text::detail::GlyphAtlas atlas(ctx, 1024);
        wb::text::detail::GlyphCache cache(atlas);
        const auto g = FT_Get_Char_Index(regular->ft(), 'H');
        const auto& a = cache.get(*regular, 0, g, 16, 0, 256);
        CHECK(cache.size() == 1);
        CHECK(&cache.get(*regular, 0, g, 16, 0, 256) == &a);  // a hit
        CHECK(cache.size() == 1);
        cache.get(*regular, 0, g, 17, 0, 256);
        CHECK(cache.size() == 2);
        cache.get(*bold, 1, FT_Get_Char_Index(bold->ft(), 'H'), 16, 0, 256);
        CHECK(cache.size() == 3);
        cache.get(*regular, 0, g, 16, 2, 256);
        CHECK(cache.size() == 4);
        // Above maxRasterPx the bitmap is scaled up, so every bucket shares one entry.
        const auto& big = cache.get(*regular, 0, g, 300, 0, 256);
        CHECK(&cache.get(*regular, 0, g, 300, 3, 256) == &big);
        CHECK(cache.size() == 5);
        cache.clear();
        CHECK(cache.size() == 0);
    }
    FT_Done_FreeType(lib);
}
