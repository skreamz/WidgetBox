#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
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

namespace {
struct NaturalLabel {
    bool elided = false;
    int lineCount = 0;
    bool clipped = false;
    bool taller = false;  // measures taller than one line at its own width, i.e. the layout wraps it
};

// A Label laid out at its natural width in a padded Row, then shaped again at its content width.
NaturalLabel layoutNatural(wb::Context& ctx, wb::Window& w, wb::text::FontSystem& fs,
                           wb::test::RecordingRenderer& r, wb::Label& l, bool wrap) {
    if (wrap) l.setWrap(true); else l.setElide(true);
    ctx.update(0); ctx.render();
    NaturalLabel out;
    const wb::Rect content = l.bounds().inset(l.style().padding);
    const float scale = ctx.userScale() * w.dpiScale();
    const auto& family = l.theme().tokens().fontFamily;
    const auto run = fs.shape(l.text(), family, l.style().fontSize, scale,
                              {.maxWidth = content.w, .wrap = wrap, .elide = !wrap});
    out.elided = run.elided;
    out.lineCount = run.lineCount;
    const float oneLine = fs.metrics(family, l.style().fontSize, scale).lineHeight;
    const auto& pad = l.style().padding;
    out.taller = l.measure({l.bounds().w, HUGE_VALF}).h > oneLine + pad.top + pad.bottom + 1e-3f;
    // A clipped Label pushes a clip no wider than its own bounds onto its glyph commands.
    const auto& dl = r.renderCalls.back()[0].drawList;
    for (const auto& c : dl.commands)
        if (std::ranges::find(fs.pages(), c.texture) != fs.pages().end() &&
            c.clip.w <= l.bounds().w * scale + 1)
            out.clipped = true;
    return out;
}
}  // namespace

TEST_CASE("a padded Label at its natural width neither elides nor wraps at dpi 1.1") {
    for (bool wrap : {false, true}) {
        CAPTURE(wrap);
        wb::test::RecordingRenderer r; wb::Context ctx; ctx.setRenderer(&r);
        auto th = std::make_shared<wb::Theme>(ctx.theme());
        th->rule({"Label"}, {.padding = wb::Insets::all(4), .fontSize = 15});
        ctx.setTheme(th);
        auto& fs = wb::text::install(ctx);
        auto& w = ctx.createWindow({.size{600, 200}, .dpiScale = 1.1f});
        auto& row = w.root().add<wb::Row>();
        row.setPadding(wb::Insets::all(4));
        auto& l = row.add<wb::Label>("About WidgetBox");
        const auto n = layoutNatural(ctx, w, fs, r, l, wrap);
        CHECK_FALSE(n.elided);
        CHECK(n.lineCount == 1);
        CHECK_FALSE(n.clipped);
        CHECK_FALSE(n.taller);
    }
}

TEST_CASE("natural-width Labels never elide or wrap at fractional scales") {
    static constexpr const char* kWords[] = {"About", "WidgetBox", "File", "Edit", "View", "Help", "Open",
        "recent", "Save", "as", "Export", "selection", "Reset", "Apply", "changes", "Preferences", "Window",
        "Cancel", "Quit", "now", "Tools", "Zoom", "in", "out", "Find", "Replace", "Settings", "Layers", "AV",
        "To", "Wavy", "fjord", "Typography", "1.25x", "(beta)", "Hello,", "world!", "Delete...", "Next", "#42"};
    std::vector<std::string> strings;
    std::uint32_t seed = 12345;
    auto next = [&](std::uint32_t n) { seed = seed * 1664525u + 1013904223u; return (seed >> 8) % n; };
    while (strings.size() < 100) {
        if (strings.size() == 9) {  // theme 9 is size 15, padding 4: the known dpi 1.1 failure
            strings.emplace_back("About WidgetBox");
            continue;
        }
        std::string s;
        for (std::uint32_t k = 0, n = 1 + next(4); k < n; ++k)
            s += (k ? " " : "") + std::string(kWords[next(std::size(kWords))]);
        strings.push_back(s);
    }
    static constexpr float kSizes[] = {12, 13, 14, 15, 16, 18};
    static constexpr float kPads[] = {4, 6.5f, 3.3f};
    std::vector<std::shared_ptr<const wb::Theme>> themes;
    for (float size : kSizes)
        for (float pad : kPads) {
            auto th = std::make_shared<wb::Theme>(*wb::themes::dark());
            th->rule({"Label"}, {.padding = wb::Insets::all(pad), .fontSize = size});
            themes.push_back(th);
        }
    int bad = 0, total = 0;
    for (float dpi : {1.1f, 1.25f, 1.333f, 1.5f, 1.75f}) {
        wb::test::RecordingRenderer r; wb::Context ctx; ctx.setRenderer(&r);
        auto& fs = wb::text::install(ctx);
        auto& w = ctx.createWindow({.size{900, 200}, .dpiScale = dpi});
        for (std::size_t i = 0; i < strings.size(); ++i)
            for (bool wrap : {false, true}) {
                auto& row = w.root().add<wb::Row>();
                row.setTheme(themes[i % themes.size()]);
                row.setPadding(wb::Insets::all(4));
                auto& l = row.add<wb::Label>(strings[i]);
                const auto n = layoutNatural(ctx, w, fs, r, l, wrap);
                row.remove();
                ++total;
                if ((n.elided || n.lineCount != 1 || n.clipped || n.taller) && ++bad <= 8) {
                    const std::string msg = "'" + strings[i] + "' dpi " + std::to_string(dpi) +
                                            (wrap ? " wrap" : " elide") + ": elided " + std::to_string(n.elided) +
                                            ", lines " + std::to_string(n.lineCount) + ", clipped " +
                                            std::to_string(n.clipped) + ", taller " + std::to_string(n.taller);
                    MESSAGE(msg);
                }
            }
    }
    CHECK(total == 1000);
    CHECK(bad == 0);
}

TEST_CASE("a tab advances to the next four-space stop and control characters draw nothing") {
    wb::Context ctx; wb::text::FontSystem fs(ctx);
    auto adv = [&](std::string_view s) {
        float w = 0;
        for (const auto& g : fs.shapeLine(s, "Inter", 16, 1)) w += g.advance;
        return w;
    };
    const float a = adv("a"), b = adv("b"), space = adv(" ");
    REQUIRE(space > 0);
    REQUIRE(a < 4 * space);
    auto tab = fs.shape("a\tb", "Inter", 16, 1, {});
    CHECK(tab.dst.size() == 2);
    CHECK(adv("a\tb") == doctest::Approx(4 * space + b));
    CHECK(tab.size.w == std::ceil(4 * space + b));
    auto cr = fs.shape("a\rb", "Inter", 16, 1, {});
    CHECK(cr.dst.size() == 2);
    CHECK(adv("a\rb") == doctest::Approx(a + b));
    auto c1 = fs.shape("a\x01\x7F\xC2\x85" "b", "Inter", 16, 1, {});  // SOH, DEL, NEL (C1)
    CHECK(c1.dst.size() == 2);
    CHECK(adv("a\x01\x7F\xC2\x85" "b") == doctest::Approx(a + b));
    for (const auto& g : fs.shapeLine("\t", "Inter", 16, 1)) CHECK(g.glyph != 0);  // never .notdef
    // A tab is a break opportunity like a space, and hangs at the end of a wrapped line.
    CHECK(fs.shape("aaaa\tbbbb", "Inter", 16, 1, {.maxWidth = 40, .wrap = true}).lineCount == 2);
}

TEST_CASE("above maxRasterPx a glyph's pen x rounds to the nearest whole px") {
    wb::Context ctx; wb::text::FontSystem fs(ctx, {.maxRasterPx = 64});
    int roundedUp = 0;
    for (const char* pair : {"AV", "Hi", "ab", "To", "xy", "Wa", "fj", "Te"}) {
        const auto line = fs.shapeLine(pair, "Inter", 300, 1);
        REQUIRE(line.size() == 2);
        const float pen = line[0].advance + line[1].dx;
        const auto alone = fs.shape(std::string(1, pair[1]), "Inter", 300, 1, {});
        const auto run = fs.shape(pair, "Inter", 300, 1, {});
        REQUIRE(alone.dst.size() == 1);
        REQUIRE(run.dst.size() == 2);
        const std::string text = pair;
        CAPTURE(text);
        CAPTURE(pen);
        CHECK(run.dst[1].x == std::round(pen) + alone.dst[0].x);
        if (pen - std::floor(pen) >= 0.5f) ++roundedUp;
    }
    REQUIRE(roundedUp > 0);  // at least one pen x where round and floor differ
}
