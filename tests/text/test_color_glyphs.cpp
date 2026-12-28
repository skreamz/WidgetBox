// Colour glyphs (COLR, sbix, CBDT) with the real FontSystem: how they look, how they live in the
// atlas, how text is painted with them, and what broken colour data does. The fonts are in
// tests/fonts.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(__GLIBC__)
#include <malloc.h>
#endif

#include "color_fonts.hpp"
#include "color_glyph.hpp"
#include "text_support.hpp"
#include "widgetbox/widgetbox.hpp"

namespace {

using namespace wb::test;
using wb::text::detail::ColorGlyphs;
using wb::text::detail::GlyphKind;

using Rgba = std::array<int, 4>;

// What a glyph's quad shows: its texels, straight RGBA, or coverage in the last channel for R8.
struct Picture {
    wb::Rect dst;
    int w = 0, h = 0;
    bool color = false;
    std::vector<Rgba> px;
    Rgba at(int x, int y) const {
        if (x < 0 || y < 0 || x >= w || y >= h) return {};
        return px[static_cast<std::size_t>(y * w + x)];
    }
};

bool operator==(const Picture& a, const Picture& b) {
    return a.w == b.w && a.h == b.h && a.color == b.color && a.px == b.px;
}

// A FontSystem of the given fonts, as one family, and what it draws.
struct Fonts {
    RecordingRenderer r;
    wb::Context ctx;
    std::unique_ptr<wb::text::FontSystem> own;
    wb::text::FontSystem& fs;

    explicit Fonts(const std::vector<std::vector<std::byte>>& files, wb::text::FontSystemOptions o = {.pageSize = 512})
        : own(make(o)), fs(*own) {
        for (const auto& f : files) REQUIRE(fs.addFont("F", f) >= 0);
    }
    explicit Fonts(const char* name) : Fonts(std::vector<std::vector<std::byte>>{colorFont(name)}) {}

    std::unique_ptr<wb::text::FontSystem> make(wb::text::FontSystemOptions o) {
        ctx.setRenderer(&r);
        o.embeddedInter = false;
        return std::make_unique<wb::text::FontSystem>(ctx, o);
    }

    Picture picture(const wb::GlyphRun& run, std::size_t i) const {
        REQUIRE(i < run.dst.size());
        const RecordingRenderer::Texture& page = r.textures.at(run.pages[i]);
        const int bpp = wb::bytesPerPixel(page.desc.format), side = page.desc.width;
        const auto whole = [&](float v) { return static_cast<int>(std::lround(v * static_cast<float>(side))); };
        const int x0 = whole(run.uv[i].x), y0 = whole(run.uv[i].y);
        Picture p{run.dst[i], whole(run.uv[i].w), whole(run.uv[i].h), page.desc.format == wb::PixelFormat::RGBA8, {}};
        for (int y = 0; y < p.h; ++y)
            for (int x = 0; x < p.w; ++x) {
                const auto at = static_cast<std::size_t>(((y0 + y) * side + x0 + x) * bpp);
                Rgba c{};
                for (int k = 0; k < bpp; ++k)
                    c[static_cast<std::size_t>(4 - bpp + k)] =
                        std::to_integer<int>(page.pixels[at + static_cast<std::size_t>(k)]);
                p.px.push_back(c);
            }
        return p;
    }
    // The only glyph of `text` at `px`.
    Picture draw(std::string_view text, float px) {
        const wb::GlyphRun run = fs.shapeFor(text, {"F"}, px, 1, {});
        REQUIRE(run.dst.size() == 1);
        const Picture p = picture(run, 0);
        CHECK(p.color == (run.colorGlyphs == std::vector<std::uint8_t>{1}));
        return p;
    }
    // The texel of `p`, a glyph at `px`, over the point (x, y) of the font's 1024 units per em.
    Rgba at(const Picture& p, float px, float x, float y) {
        const float baseline = fs.metricsFor({"F"}, px, 1).ascent;
        return p.at(static_cast<int>(std::floor(x * px / 1024 - p.dst.x)),
                    static_cast<int>(std::floor(baseline - y * px / 1024 - p.dst.y)));
    }
};

bool near(const Rgba& a, const Rgba& b, int by = 3) {
    for (std::size_t i = 0; i < 4; ++i)
        if (std::abs(a[i] - b[i]) > by) return false;
    return true;
}
#define CHECK_COLOR(got, want)                                                                             \
    do {                                                                                                   \
        const Rgba wbGot = (got), wbWant = (want);                                                         \
        CHECK_MESSAGE(near(wbGot, wbWant), "got ", wbGot[0], " ", wbGot[1], " ", wbGot[2], " ", wbGot[3], \
                      ", want ", wbWant[0], " ", wbWant[1], " ", wbWant[2], " ", wbWant[3]);               \
    } while (false)

// Entry `i` of palette 0.
Rgba paletteColor(std::span<const std::byte> font, std::size_t i) {
    const std::size_t cpal = fontTable(font, "CPAL")->begin;
    const std::size_t at = cpal + be(font, cpal + 8, 4) + (be(font, cpal + 12, 2) + i) * 4;  // blue, green, red, alpha
    return {static_cast<int>(be(font, at + 2, 1)), static_cast<int>(be(font, at + 1, 1)),
            static_cast<int>(be(font, at, 1)), static_cast<int>(be(font, at + 3, 1))};
}

void checkExtents(const Fonts& f, const Picture& p, float px, float x0, float y0, float x1, float y1) {
    const float baseline = const_cast<Fonts&>(f).fs.metricsFor({"F"}, px, 1).ascent, k = px / 1024;
    CHECK(std::abs(p.dst.x - x0 * k) <= 1);
    CHECK(std::abs(p.dst.y - (baseline - y1 * k)) <= 1);
    CHECK(std::abs(p.dst.x + p.dst.w - x1 * k) <= 1);
    CHECK(std::abs(p.dst.y + p.dst.h - (baseline - y0 * k)) <= 1);
}

// `img` averaged over the part under pixel (x, y) of its picture at w x h.
Rgba averaged(const wb::DecodedImage& img, int w, int h, int x, int y) {
    const double sx = static_cast<double>(img.width) / w, sy = static_cast<double>(img.height) / h;
    std::array<double, 4> sum{};
    double area = 0;
    for (int v = 0; v < img.height; ++v)
        for (int u = 0; u < img.width; ++u) {
            const double cw = std::min(u + 1.0, (x + 1) * sx) - std::max(static_cast<double>(u), x * sx);
            const double ch = std::min(v + 1.0, (y + 1) * sy) - std::max(static_cast<double>(v), y * sy);
            if (cw <= 0 || ch <= 0) continue;
            const std::size_t at = static_cast<std::size_t>(v * img.width + u) * 4;
            const double a = std::to_integer<int>(img.rgba[at + 3]) * cw * ch;
            for (std::size_t c = 0; c < 3; ++c) sum[c] += std::to_integer<int>(img.rgba[at + c]) * a;
            sum[3] += a;
            area += cw * ch;
        }
    if (sum[3] == 0) return {};
    return {static_cast<int>(std::lround(sum[0] / sum[3])), static_cast<int>(std::lround(sum[1] / sum[3])),
            static_cast<int>(std::lround(sum[2] / sum[3])), static_cast<int>(std::lround(sum[3] / area))};
}

// Whether the build draws COLR glyphs (HarfBuzz's raster library). The cases that need it stop here.
bool vectors() {
    if (!ColorGlyphs::kVectors) MESSAGE("HarfBuzz has no raster library: COLR glyphs were not checked");
    return ColorGlyphs::kVectors;
}

// A Label over the font's hand between two letters of Inter.
struct Scene {
    RecordingRenderer r;
    wb::Context ctx;
    wb::text::FontSystem* fs = nullptr;
    wb::Label* label = nullptr;
    wb::Window* window = nullptr;
    explicit Scene(std::string_view text) {
        ctx.setRenderer(&r);
        fs = &wb::text::install(ctx);
        REQUIRE(fs->addFont("Inter", colorFont(kSbix)) >= 0);
        window = &ctx.createWindow({.size{600, 200}});
        label = &window->root().add<wb::Canvas>().add<wb::Label>(std::string(text));
        frame();
    }
    void frame() {
        ctx.update(0);
        ctx.render();
    }
    struct Quad {
        std::uint32_t color;
        bool picture;
        wb::Rect rect;
    };
    // The glyph quads of the last frame, in draw order.
    std::vector<Quad> quads() const {
        std::vector<Quad> out;
        const wb::DrawList& dl = r.renderCalls.back()[0].drawList;
        for (const wb::DrawCmd& c : dl.commands) {
            if (std::ranges::find(fs->pages(), c.texture) == fs->pages().end()) continue;
            CHECK(c.effect == wb::Effect::Textured);
            for (std::uint32_t i = 0; i + 6 <= c.indexCount; i += 6) {
                const auto& a = dl.vertices[dl.indices[c.indexOffset + i]];
                const auto& b = dl.vertices[dl.indices[c.indexOffset + i + 2]];
                out.push_back({a.color, r.textures.at(c.texture).desc.format == wb::PixelFormat::RGBA8,
                               {a.pos.x, a.pos.y, b.pos.x - a.pos.x, b.pos.y - a.pos.y}});
            }
        }
        return out;
    }
    std::vector<Quad> pictures() const {
        auto q = quads();
        std::erase_if(q, [](const Quad& x) { return !x.picture; });
        return q;
    }
};

constexpr std::uint32_t kWhite = 0xFFFFFFFFu;

// A provider with the four family calls alone, so that the library's defaults make the rest from them.
struct FamilyOnly final : wb::FontProvider {
    explicit FamilyOnly(wb::text::FontSystem& f) : fs(f) {}
    wb::FontMetrics metrics(std::string_view family, float size, float scale) override {
        return fs.metrics(family, size, scale);
    }
    wb::Size measure(std::string_view text, std::string_view family, float size, float scale,
                     const wb::TextOptions& o) override {
        return fs.measure(text, family, size, scale, o);
    }
    wb::GlyphRun shape(std::string_view text, std::string_view family, float size, float scale,
                       const wb::TextOptions& o) override {
        return fs.shape(text, family, size, scale, o);
    }
    std::vector<wb::CaretStop> caretStops(std::string_view text, std::string_view family, float size,
                                          float scale) override {
        return fs.caretStops(text, family, size, scale);
    }
    wb::text::FontSystem& fs;
};

}  // namespace

TEST_CASE("each kind of colour font draws") {
    SUBCASE("COLR version 0") {
        if (!vectors()) return;
        const auto font = colorFont(kColr0);
        Fonts f(kColr0);
        for (const float px : {16.0f, 32.0f, 100.0f}) {
            CAPTURE(px);
            const Picture p = f.draw(kHand, px);
            CHECK(p.color);
            CHECK_COLOR(f.at(p, px, 652, 187), paletteColor(font, 31));  // the hand
            CHECK_COLOR(f.at(p, px, 940, 187), paletteColor(font, 31));
            if (px > 16) CHECK_COLOR(f.at(p, px, 576, 648), paletteColor(font, 5));  // the pen
            CHECK_COLOR(f.at(p, px, 1000, 800), Rgba{});
            checkExtents(f, p, px, 73, -216, 1200, 916);
        }
    }
    SUBCASE("COLR version 1") {
        if (!vectors()) return;
        const auto font = colorFont(kColr1);
        Fonts f(kColr1);
        for (const float px : {16.0f, 32.0f, 100.0f}) {
            CAPTURE(px);
            const Picture p = f.draw(kHand, px);
            CHECK(p.color);
            // The ends of the hand's gradient, from the middle out.
            CHECK_COLOR(f.at(p, px, 652, 187), paletteColor(font, 31));
            CHECK_COLOR(f.at(p, px, 1070, 100), paletteColor(font, 30));
            // The pen's gradient, from palette entry 5 to 1: its line runs from (669, 776) at a right
            // angle to the one to (-212, 1265), as far as the point (180, -106) reaches along it.
            if (px > 16) {
                const double nx = -(1265.0 - 776.0), ny = -212.0 - 669.0;
                const double end = (180.0 - 669.0) * nx + (-106.0 - 776.0) * ny;
                const double t = ((576.0 - 669.0) * nx + (648.0 - 776.0) * ny) / end;
                const Rgba a = paletteColor(font, 5), b = paletteColor(font, 1);
                Rgba want{};
                for (std::size_t c = 0; c < 4; ++c) want[c] = static_cast<int>(std::lround(a[c] + (b[c] - a[c]) * t));
                CHECK_COLOR(f.at(p, px, 576, 648), want);
            }
            CHECK_COLOR(f.at(p, px, 1000, 800), Rgba{});
            checkExtents(f, p, px, 64, -224, 1216, 928);
        }
    }
    // Both hold the same PNG of 128 x 128 for 109 px per em, 4 px right of the pen and 27 px down.
    for (const char* name : {kSbix, kCbdt}) {
        const std::string sub = std::string("bitmaps of ") + name;
        SUBCASE(sub.c_str()) {
            auto sbix = colorFont(kSbix);
            const auto img = wb::decodeImage(handPng(sbix));
            REQUIRE(img);
            Fonts f(name);
            for (const float px : {16.0f, 32.0f, 100.0f}) {
                CAPTURE(px);
                const Picture p = f.draw(kHand, px);
                CHECK(p.color);
                const float u = 1024.0f / 109;
                checkExtents(f, p, px, 4 * u, -27 * u, 132 * u, 101 * u);
                int off = 0;
                for (int y = 0; y < p.h; ++y)
                    for (int x = 0; x < p.w; ++x) {
                        const Rgba want = averaged(*img, p.w, p.h, x, y), got = p.at(x, y);
                        // The colour of an almost clear pixel is rounded from few levels.
                        if (std::abs(got[3] - want[3]) > 3 || (want[3] > 32 && !near(got, want))) ++off;
                    }
                CHECK(off == 0);
            }
        }
    }
    SUBCASE("a picture is averaged when it shrinks") {
        Fonts f(kCbdt);
        // One black and one white pixel in turn: every other size mixes them evenly.
        for (const float px : {16.0f, 32.0f, 54.5f}) {
            CAPTURE(px);
            const Picture p = f.draw(kChecks, px);
            for (const Rgba& c : p.px) CHECK(near(c, {128, 128, 128, 255}, 40));
        }
        const Picture half = f.draw(kChecks, 54.5f);
        CHECK(half.w == 64);
        for (const Rgba& c : half.px) CHECK(near(c, {128, 128, 128, 255}, 1));
    }
    SUBCASE("the strike is the nearest one that is not smaller, or the largest") {
        Fonts f(kCbdt);
        const Rgba blue{30, 136, 229, 255}, red{229, 57, 53, 255};
        for (const auto& [px, want] :
             {std::pair{16.0f, blue}, {40.0f, blue}, {41.0f, red}, {109.0f, red}, {200.0f, red}}) {
            CAPTURE(px);
            const Picture p = f.draw(kSquare, px);
            CHECK_COLOR(p.at(p.w / 2, p.h / 2), want);
            const float side = px == 16 || px == 40 ? px : px * 108 / 109;
            CHECK(std::abs(p.dst.w - side) <= 1);
            CHECK(std::abs(p.dst.h - side) <= 1);
        }
        // Only the large strike has this one.
        CHECK(f.draw(kHand, 32).color);
    }
    SUBCASE("the advance is the font's") {
        for (const char* name : {kColr1, kSbix, kCbdt}) {
            if (std::string_view(name) == kColr1 && !vectors()) continue;
            Fonts f(name);
            for (const float px : {16.0f, 100.0f}) {
                const auto line = f.fs.shapeLine(kHand, "F", px, 1);
                REQUIRE(line.size() == 1);
                CHECK(line[0].advance == doctest::Approx(1275 * px / 1024).epsilon(0.002));
                // A bolder text has no bolder pictures, so they take no more room.
                const std::string two = std::string(kHand) + std::string(kHand);
                CHECK(f.fs.measureFor(two, {"F", 700}, px, 1, {}) == f.fs.measureFor(two, {"F", 400}, px, 1, {}));
            }
        }
    }
    SUBCASE("the palette entry of the text's colour is mid grey") {
        if (!vectors()) return;
        Fonts f({greyHand()});
        const Picture p = f.draw(kHand, 32);
        CHECK(p.color);
        CHECK_COLOR(f.at(p, 32, 652, 187), (Rgba{0x80, 0x80, 0x80, 0xFF}));
    }
    SUBCASE("a glyph without colour in a colour font is plain") {
        Fonts f(kColr0);
        const Picture p = f.draw("A", 32);
        CHECK_FALSE(p.color);
        CHECK(f.fs.pages().size() == 1);
    }
    SUBCASE("clear texels beside the picture have its colour") {
        for (const char* name : {kColr1, kSbix, kCbdt}) {
            if (std::string_view(name) == kColr1 && !vectors()) continue;
            Fonts f(name);
            const wb::GlyphRun run = f.fs.shapeFor(kHand, {"F"}, 32, 1, {});
            // With the texel that the atlas puts around it.
            wb::GlyphRun wide = run;
            const wb::Rect uv = run.uv[0];
            wide.uv[0] = {uv.x - 1 / 512.f, uv.y - 1 / 512.f, uv.w + 2 / 512.f, uv.h + 2 / 512.f};
            const Picture p = f.picture(wide, 0);
            int dark = 0;
            for (int y = 0; y < p.h; ++y)
                for (int x = 0; x < p.w; ++x) {
                    const Rgba c = p.at(x, y);
                    if (x == 0 || y == 0 || x == p.w - 1 || y == p.h - 1) CHECK(c[3] == 0);
                    if (c[3] != 0) continue;
                    for (int v = -1; v <= 1; ++v)
                        for (int u = -1; u <= 1; ++u)
                            if (p.at(x + u, y + v)[3] > 32 && c[0] + c[1] + c[2] < 100) ++dark;
                }
            CHECK(dark == 0);
        }
    }
}

TEST_CASE("colour pages live as glyph pages do") {
    SUBCASE("a colour page has its own format and counts as four") {
        Fonts f({colorFont(kSbix), colorFont(kColr0)}, {.pageSize = 128});
        CHECK(f.fs.pageCount() == 1);
        const auto run = f.fs.shapeFor(kHand, {"F"}, 32, 1, {});
        REQUIRE(f.fs.pages().size() == 2);
        CHECK(f.fs.pageCount() == 5);
        CHECK(f.r.textures.at(f.fs.pages()[0]).desc.format == wb::PixelFormat::R8);
        CHECK(f.r.textures.at(f.fs.pages()[1]).desc.format == wb::PixelFormat::RGBA8);
        CHECK(run.pages[0] == f.fs.pages()[1]);
        // A plain glyph after it goes on the plain page.
        const auto plain = f.fs.shapeFor("A", {"F"}, 32, 1, {});
        REQUIRE(plain.pages.size() == 1);
        CHECK(plain.pages[0] == f.fs.pages()[0]);
        CHECK(plain.colorGlyphs.empty());
        CHECK(f.fs.pageCount() == 5);
    }
    SUBCASE("one picture for every pen position, weight and slant") {
        Fonts f(kSbix);
        std::string text;
        for (int i = 0; i < 8; ++i) text += kHand;
        const auto run = f.fs.shapeFor(text, {"F"}, 17.3f, 1, {});
        REQUIRE(run.dst.size() == 8);
        CHECK(f.fs.cachedGlyphCount() == 1);
        std::set<float> widths;
        for (const wb::Rect& d : run.dst) {
            CHECK(d.x == std::round(d.x));
            widths.insert(d.w);
        }
        CHECK(widths.size() == 1);
        for (const wb::FontKey key : {wb::FontKey{"F", 700}, wb::FontKey{"F", 400, true}, wb::FontKey{"F", 900, true}})
            CHECK(f.fs.shapeFor(kHand, key, 17.3f, 1, {}).uv[0] == run.uv[0]);
        CHECK(f.fs.cachedGlyphCount() == 1);
        f.fs.shapeFor(kHand, {"F"}, 18, 1, {});
        CHECK(f.fs.cachedGlyphCount() == 2);
    }
    SUBCASE("eviction") {
        Fonts f({colorFont(kSbix)}, {.pageSize = 64, .maxPages = 8});
        // Each of these takes a page of its own: 1 + 3 * 4 units.
        for (const float px : {40.0f, 41.0f, 42.0f}) f.fs.shapeFor(kHand, {"F"}, px, 1, {});
        CHECK(f.fs.pageCount() == 13);
        const std::uint64_t generation = f.fs.atlasGeneration();
        f.fs.beginFrame();
        CHECK(f.fs.atlasGeneration() == generation + 1);
        // No colour page is kept for text that may have no colour glyph again.
        CHECK(f.fs.pageCount() == 1);
        CHECK(f.fs.pages().size() == 1);
        CHECK(f.r.textures.at(f.fs.pages()[0]).desc.format == wb::PixelFormat::R8);
        CHECK(std::ranges::none_of(f.r.textures, [](const auto& t) {
            return t.second.desc.format == wb::PixelFormat::RGBA8 && t.second.desc.width == 64;
        }));
        // The next frame touches more than the limit on its own, which raises the limit.
        for (const float px : {40.0f, 41.0f, 42.0f}) f.fs.shapeFor(kHand, {"F"}, px, 1, {});
        f.fs.beginFrame();
        CHECK(f.fs.effectiveMaxPages() == 9);  // the first colour page does not count
        const std::uint64_t settled = f.fs.atlasGeneration();
        CHECK(settled == generation + 1);
        for (int i = 0; i < 5; ++i) {
            for (const float px : {40.0f, 41.0f, 42.0f}) f.fs.shapeFor(kHand, {"F"}, px, 1, {});
            f.fs.beginFrame();
        }
        CHECK(f.fs.atlasGeneration() == settled);
    }
    SUBCASE("one page of text and one of pictures settle under a limit of one") {
        Fonts f({colorFont(kSbix), colorFont(kColr0)}, {.pageSize = 128, .maxPages = 1});
        for (int i = 0; i < 10; ++i) {
            f.fs.beginFrame();
            f.fs.shapeFor(std::string(kHand) + "A", {"F"}, 32, 1, {});
        }
        CHECK(f.fs.pageCount() == 5);
        CHECK(f.fs.atlasGeneration() == 0);
    }
    SUBCASE("text beside a picture has all the pages it had alone") {
        // Every frame has text of a new size.
        const auto evictions = [](bool picture) {
            Fonts f({colorFont(kSbix), colorFont(kColr0)}, {.pageSize = 128});
            for (int i = 0; i < 1500; ++i) {
                f.fs.beginFrame();
                if (picture) f.fs.shapeFor(kHand, {"F"}, 32, 1, {});
                f.fs.shapeFor("A", {"F"}, 30 + static_cast<float>(i) / 32, 1, {});
            }
            return f.fs.atlasGeneration();
        };
        const auto alone = evictions(false);
        CHECK(alone > 2);
        CHECK(evictions(true) <= alone);
    }
    SUBCASE("trimming") {
        Fonts f({colorFont(kSbix), colorFont(kColr0)}, {.pageSize = 64, .maxPages = 64});
        const auto kept = f.fs.shapeFor(kHand, {"F"}, 40, 1, {});
        f.fs.shapeFor(kHand, {"F"}, 41, 1, {});
        const auto plain = f.fs.shapeFor("A", {"F"}, 40, 1, {});
        CHECK(f.fs.pageCount() == 9);
        const Picture before = f.picture(kept, 0);
        const wb::FontTrim t = f.fs.trimMemory(std::array{kept.pages[0]});
        CHECK(t.pages == 5);
        CHECK(t.bytes == 5 * 64 * 64);
        CHECK(f.fs.pageCount() == 4);
        const auto again = f.fs.shapeFor(kHand, {"F"}, 40, 1, {});
        CHECK(again.pages == kept.pages);
        CHECK(again.uv == kept.uv);
        CHECK(f.picture(again, 0) == before);
        // The dropped ones come back.
        CHECK(f.fs.shapeFor("A", {"F"}, 40, 1, {}).pages.size() == plain.pages.size());
        CHECK(f.fs.shapeFor(kHand, {"F"}, 41, 1, {}).colorGlyphs.size() == 1);
        CHECK(f.fs.pageCount() == 9);
    }
    SUBCASE("a lost device gets the pictures again") {
        Fonts f(kSbix);
        const auto run = f.fs.shapeFor(kHand, {"F"}, 32, 1, {});
        const Picture before = f.picture(run, 0);
        f.r.textures.clear();
        f.ctx.deviceLost();
        f.ctx.resume();
        REQUIRE(f.r.textures.contains(run.pages[0]));
        CHECK(f.picture(run, 0) == before);
    }
    SUBCASE("a size above maxRasterPx is scaled up") {
        Fonts f({colorFont(kSbix)}, {.pageSize = 512, .maxRasterPx = 64});
        const Picture p = f.draw(kHand, 200);
        const float u = 1024.0f / 109;
        CHECK(p.w <= 78);
        CHECK(std::abs(p.dst.w - 128 * 200 / 109.0f) <= 4);
        CHECK(std::abs(p.dst.x - 4 * u * 200 / 1024) <= 4);
    }
    SUBCASE("every size above maxRasterPx has the same picture") {
        Fonts f({colorFont(kSbix)}, {.pageSize = 512, .maxRasterPx = 64});
        const auto first = f.fs.shapeFor(kHand, {"F"}, 100, 1, {});
        for (const float px : {120.0f, 150.5f, 300.0f}) {
            const auto run = f.fs.shapeFor(kHand, {"F"}, px, 1, {});
            CHECK(run.uv == first.uv);
            CHECK(std::abs(run.dst[0].w - 128 * px / 109) <= 4);
        }
        CHECK(f.fs.cachedGlyphCount() == 1);
        // Its shape too, but an outline's width in the raster depends on the size.
        const auto shape = f.fs.shapeVariantFor(kHand, {"F"}, 100, 1, {}, {.silhouette = true});
        CHECK(f.fs.shapeVariantFor(kHand, {"F"}, 150, 1, {}, {.silhouette = true})->uv == shape->uv);
        CHECK(f.fs.cachedGlyphCount() == 2);
        f.fs.shapeVariantFor(kHand, {"F"}, 100, 1, {}, {.outline = 2});
        f.fs.shapeVariantFor(kHand, {"F"}, 150, 1, {}, {.outline = 2});
        CHECK(f.fs.cachedGlyphCount() == 4);
    }
    SUBCASE("a glyph too big for a page is drawn smaller") {
        for (const char* name : {kSbix, kCbdt, kColr1}) {
            if (std::string_view(name) == kColr1 && !vectors()) continue;
            Fonts f({colorFont(name)}, {.pageSize = 64});
            const Picture p = f.draw(kHand, 200);
            CHECK(p.color);
            CHECK(p.w <= 62);
            CHECK(p.w >= 50);
            CHECK(std::abs(p.dst.w - 230) <= 8);
        }
    }
}

TEST_CASE("a colour glyph keeps its colours") {
    const std::string text = "a" + std::string(kHand) + "b";
    SUBCASE("text colour") {
        Scene s(text);
        s.label->setStylePatch(wb::StylePatch{.foreground = wb::Color{200, 10, 20, 255}});
        s.frame();
        const auto q = s.quads();
        REQUIRE(q.size() == 3);
        CHECK(q[0].color == (wb::Color{200, 10, 20, 255}).packABGR());
        CHECK_FALSE(q[0].picture);
        CHECK(q[1].picture);
        CHECK(q[1].color == kWhite);
        CHECK(q[2].color == q[0].color);
    }
    SUBCASE("the alpha of the text colour and of an opacity") {
        Scene s(text);
        s.label->setStylePatch(wb::StylePatch{.foreground = wb::Color{200, 10, 20, 100}});
        s.frame();
        REQUIRE(s.pictures().size() == 1);
        CHECK(s.pictures()[0].color == (wb::Color{255, 255, 255, 100}).packABGR());
        s.label->setStylePatch(wb::StylePatch{.foreground = wb::Color{200, 10, 20, 255}});
        s.label->setOpacity(0.5f);
        s.frame();
        const auto q = s.quads();
        REQUIRE(q.size() == 3);
        CHECK((q[1].color & 0xFFFFFFu) == 0xFFFFFFu);
        CHECK((q[1].color >> 24) == (q[0].color >> 24));
        CHECK(std::abs(static_cast<int>(q[1].color >> 24) - 128) <= 1);
    }
    SUBCASE("the disabled style") {
        Scene s(text);
        auto th = std::make_shared<wb::Theme>(s.ctx.theme());
        th->rule({"Label", "", wb::WidgetState::Disabled}, {.foreground = wb::Color{90, 90, 90, 77}});
        s.ctx.setTheme(th);
        s.label->setEnabled(false);
        s.frame();
        const auto q = s.quads();
        REQUIRE(q.size() == 3);
        CHECK(q[0].color == (wb::Color{90, 90, 90, 77}).packABGR());
        CHECK(q[1].color == (wb::Color{255, 255, 255, 77}).packABGR());
    }
    SUBCASE("a span's colour") {
        Scene s("x");
        s.label->setRichText({.items = {wb::RichSpan{.text = "p"},
                                        wb::RichSpan{.text = std::string(kHand), .color = wb::Color{1, 2, 3, 128}},
                                        wb::RichSpan{.text = "q"}}});
        s.frame();
        REQUIRE(s.pictures().size() == 1);
        CHECK(s.pictures()[0].color == (wb::Color{255, 255, 255, 128}).packABGR());
    }
    SUBCASE("a selection") {
        Scene s("x");
        s.label->setVisible(false);
        auto& field = s.window->root().add<wb::TextField>();
        field.setText(text);
        s.frame();
        REQUIRE(s.pictures().size() == 1);
        CHECK(s.pictures()[0].color == kWhite);
        field.focus();
        field.selectAll();
        s.frame();
        REQUIRE(s.pictures().size() == 1);
        CHECK(s.pictures()[0].color == kWhite);
    }
    SUBCASE("glyph colours given one by one") {
        Scene s("x");
        const wb::GlyphRun run = s.fs->shapeFor(text, {"Inter"}, 20, 1, {});
        REQUIRE(run.colorGlyphs == std::vector<std::uint8_t>{0, 1, 0});
        wb::DrawList dl;
        wb::Painter p(dl, 1, {0, 0, 100, 100});
        const std::array<wb::Color, 3> colors{wb::Color{1, 2, 3, 4}, wb::Color{5, 6, 7, 8}, wb::Color{9, 10, 11, 12}};
        p.glyphRun(run, {0, 0}, colors);
        REQUIRE(dl.vertices.size() == 12);
        CHECK(dl.vertices[0].color == colors[0].packABGR());
        CHECK(dl.vertices[4].color == (wb::Color{255, 255, 255, 8}).packABGR());
        CHECK(dl.vertices[8].color == colors[2].packABGR());
        // A page of its own is the only more command.
        CHECK(dl.commands.size() == 3);
    }
    SUBCASE("runs that the library joins") {
        Scene s("x");
        FamilyOnly f(*s.fs);
        const auto marksOf = [](const wb::GlyphRun& r) {
            std::string out;
            for (const std::uint8_t m : r.colorGlyphs) out += m ? '1' : '0';
            return out;
        };
        // The lines kept and the last one are shaped apart: with the picture in either, both and none.
        const std::string hand(kHand);
        const wb::TextOptions two{.wrap = true, .elide = true, .maxLines = 2};
        const auto lines = [&](const std::string& t) { return f.shapeFor(t, {"Inter"}, 20, 1, two); };
        CHECK(marksOf(lines(hand + "\nb\nc")) == "100");
        CHECK(marksOf(lines("a\n" + hand + "\nc")) == "010");
        CHECK(marksOf(lines("a\nb\n" + hand)).empty());
        // Rich text, by the default and by the FontSystem.
        const std::array<wb::TextRun, 3> runs{wb::TextRun{.utf8 = "ab", .font = {"Inter"}, .size = 20},
                                              wb::TextRun{.utf8 = hand, .font = {"Inter"}, .size = 20},
                                              wb::TextRun{.utf8 = "c", .font = {"Inter"}, .size = 20}};
        CHECK(marksOf(f.shapeRunsFor(runs, 1, {})) == "0010");
        CHECK(marksOf(s.fs->shapeRunsFor(runs, 1, {})) == "0010");
        CHECK(s.fs->shapeRunsVariantFor(runs, 1, {}, {.outline = 1})->colorGlyphs.empty());
        CHECK(s.fs->shapeRunsFor(std::span(runs).first(1), 1, {}).colorGlyphs.empty());
    }
    SUBCASE("a provider's distance field text beside a picture") {
        Scene s("x");
        wb::GlyphRun run = s.fs->shapeFor(text, {"Inter"}, 20, 1, {});
        run.effect = wb::Effect::SdfText;
        wb::DrawList dl;
        wb::Painter p(dl, 1, {0, 0, 100, 100});
        p.glyphRun(run, {0, 0}, wb::Color{1, 2, 3, 255});
        REQUIRE(dl.commands.size() == 3);
        CHECK(dl.commands[0].effect == wb::Effect::SdfText);
        CHECK(dl.commands[1].effect == wb::Effect::Textured);
    }
    SUBCASE("shadow and outline have its shape and their own colour") {
        const wb::Color red{255, 0, 0, 255}, blue{0, 0, 255, 255};
        for (const float blur : {0.0f, 3.0f}) {
            CAPTURE(blur);
            Scene s(text);
            s.label->setStylePatch(wb::StylePatch{.textOutline = wb::TextOutline{2, blue},
                                                  .textShadow = wb::TextShadow{{3, 4}, blur, red}});
            s.frame();
            const auto q = s.quads();
            REQUIRE(q.size() == 9);
            for (std::size_t i = 0; i < 9; ++i) CHECK(q[i].picture == (i == 7));
            CHECK(q[1].color == red.packABGR());
            CHECK(q[4].color == blue.packABGR());
            CHECK(q[7].color == kWhite);
            // The outline goes 2 px further out on every side.
            CHECK(q[4].rect.x == doctest::Approx(q[7].rect.x - 2).epsilon(0.001).scale(100));
            CHECK(std::abs(q[4].rect.w - q[7].rect.w - 4) <= 1);
            CHECK(std::abs(q[4].rect.h - q[7].rect.h - 4) <= 1);
        }
        // A hard shadow without an outline: the shape, not the picture again.
        Scene s(text);
        s.label->setStylePatch(wb::StylePatch{.textShadow = wb::TextShadow{{3, 4}, 0, red}});
        s.frame();
        const auto q = s.quads();
        REQUIRE(q.size() == 6);
        for (std::size_t i = 0; i < 6; ++i) CHECK(q[i].picture == (i == 4));
        CHECK(q[1].color == red.packABGR());
        CHECK(q[1].rect.x == q[4].rect.x + 3);
        CHECK(q[1].rect.w == q[4].rect.w);
        // Spans too.
        Scene t("x");
        t.label->setRichText({.items = {wb::RichSpan{.text = text}}});
        t.label->setStylePatch(wb::StylePatch{.textShadow = wb::TextShadow{{3, 4}, 0, red}});
        t.frame();
        REQUIRE(t.quads().size() == 6);
        CHECK(t.quads()[1].color == red.packABGR());
        CHECK_FALSE(t.quads()[1].picture);
        CHECK(t.pictures().size() == 1);
    }
    SUBCASE("the shape is the picture's alpha, and an outline surrounds it evenly") {
        Fonts f(kCbdt);
        const Picture plain = f.draw(kSquare, 40);  // a square of 40 px
        const auto shape = f.fs.shapeVariantFor(kSquare, {"F"}, 40, 1, {}, {.silhouette = true});
        REQUIRE(shape);
        CHECK(shape->colorGlyphs.empty());
        CHECK(shape->dst[0] == plain.dst);
        for (const Rgba& c : f.picture(*shape, 0).px) CHECK(c[3] == 255);
        const auto stroked = f.fs.shapeVariantFor(kSquare, {"F"}, 40, 1, {}, {.outline = 3});
        REQUIRE(stroked);
        CHECK(stroked->colorGlyphs.empty());
        const Picture o = f.picture(*stroked, 0);
        CHECK(o.dst.x <= plain.dst.x - 3);
        CHECK(o.dst.w >= plain.dst.w + 6);
        const int mid = o.h / 2, edge = static_cast<int>(plain.dst.x - o.dst.x);
        CHECK(o.at(edge - 3, mid)[3] >= 250);   // 0 to 1 px inside its edge
        if (edge > 3) CHECK(o.at(edge - 4, mid)[3] <= 5);
        CHECK(o.at(o.w / 2, mid)[3] == 255);
        // The corner is round: 3 px off in x and y is outside.
        CHECK(o.at(edge - 3, edge - 3)[3] <= 5);
        const auto blurred = f.fs.shapeVariantFor(kSquare, {"F"}, 40, 1, {}, {.blur = 4});
        REQUIRE(blurred);
        const Picture b = f.picture(*blurred, 0);
        CHECK(b.dst.w > plain.dst.w + 6);
        CHECK(b.at(b.w / 2, b.h / 2)[3] >= 250);
        CHECK(std::abs(b.at(static_cast<int>(plain.dst.x - b.dst.x), b.h / 2)[3] - 128) <= 25);
        // For text without a picture it is the plain run.
        Fonts plainText(kColr0);
        const auto a = plainText.fs.shapeFor("A", {"F"}, 40, 1, {});
        const auto v = plainText.fs.shapeVariantFor("A", {"F"}, 40, 1, {}, {.silhouette = true});
        CHECK(v->uv == a.uv);
        CHECK(plainText.fs.cachedGlyphCount() == 1);
    }
}

namespace {

// What each case of broken data must give: the next font's hand, or, when the change left the glyph
// whole, the picture as it was. Returns whether it was whole.
struct Broken {
    std::vector<std::byte> next = colorFont(kCbdt);
    // The hand as the first font of a chain, at 20 px.
    std::pair<int, Picture> show(const std::vector<std::byte>& font) const {
        Fonts f({}, {.pageSize = 32});
        // FreeType refuses a font of bitmaps alone without any.
        const int skipped = f.fs.addFont("F", font) < 0 ? 1 : 0;
        REQUIRE(f.fs.addFont("F", next) == 1 - skipped);
        const auto line = f.fs.shapeLine(kHand, "F", 20, 1);
        REQUIRE(line.size() == 1);
        return {line[0].face + skipped, f.draw(kHand, 20)};
    }
};

// The pictures of a font on its own, as a face has them.
struct Drawing {
    explicit Drawing(std::vector<std::byte> font) : bytes(std::move(font)) {
        hb_blob_t* blob =
            hb_blob_create(reinterpret_cast<const char*>(bytes.data()), static_cast<unsigned>(bytes.size()),
                           HB_MEMORY_MODE_READONLY, nullptr, nullptr);
        face = hb_face_create(blob, 0);
        hb_blob_destroy(blob);
        g = ColorGlyphs::load(face);
        REQUIRE(g);
    }
    ~Drawing() {
        g.reset();
        hb_face_destroy(face);
    }
    Drawing(const Drawing&) = delete;
    Drawing& operator=(const Drawing&) = delete;
    std::uint32_t glyphOf(char32_t c) const {
        hb_font_t* font = hb_font_create(face);
        hb_codepoint_t glyph = 0;
        hb_font_get_nominal_glyph(font, static_cast<hb_codepoint_t>(c), &glyph);
        hb_font_destroy(font);
        return glyph;
    }
    std::vector<std::byte> bytes;
    hb_face_t* face = nullptr;
    std::unique_ptr<ColorGlyphs> g;
};

// Draws the hand of `font` on its own, as a face does.
std::pair<GlyphKind, std::vector<std::byte>> drawHand(const std::vector<std::byte>& font) {
    hb_blob_t* blob = hb_blob_create(reinterpret_cast<const char*>(font.data()), static_cast<unsigned>(font.size()),
                                     HB_MEMORY_MODE_READONLY, nullptr, nullptr);
    hb_face_t* face = hb_face_create(blob, 0);
    hb_blob_destroy(blob);
    std::pair<GlyphKind, std::vector<std::byte>> out{GlyphKind::Blank, {}};
    if (const auto g = ColorGlyphs::load(face)) {
        out.first = g->kind(kHandGlyph, 20);
        if (g->hasPicture(kHandGlyph, 20)) out.second = g->draw(kHandGlyph, 20, 1000).rgba;
    }
    hb_face_destroy(face);
    return out;
}

// Cuts `tag` of `name` to each of `lengths`, or to every one: the picture stays whole or there is none.
void cutEverywhere(const char* name, std::string_view tag, std::vector<std::size_t> lengths = {}) {
    const auto whole = drawHand(colorFont(name));
    REQUIRE_FALSE(whole.second.empty());
    const auto uncut = colorFont(name);
    const auto table = fontTable(uncut, tag);
    REQUIRE(table);
    if (lengths.empty())
        for (std::size_t n = 0; n < table->size; ++n) lengths.push_back(n);
    const Broken chain;
    std::size_t wrong = 0, gone = 0;
    for (const std::size_t n : lengths) {
        REQUIRE(n < table->size);
        const auto font = cutTable(uncut, *table, n);
        const auto [kind, rgba] = drawHand(font);
        if (rgba.empty()) ++gone;
        else if (rgba != whole.second) ++wrong;
        // The whole way through a FontSystem for some.
        if (n % 97 == 0 || n + 2 >= table->size) {
            const auto [face, picture] = chain.show(font);
            if (face != (rgba.empty() ? 1 : 0) || !picture.color) ++wrong;
        }
    }
    CHECK(wrong == 0);
    CHECK(gone > 0);
}

// Where the parts of an sbix table of one strike end: the header, the strike's, its offsets, each glyph's
// data with its header, and each chunk of the hand's PNG. With the lengths beside them, and one in 97 of
// the rest: every length takes 20 s in a debug build, most of it to decode the same half PNG.
std::vector<std::size_t> sbixCuts(std::vector<std::byte> font) {
    const FontTable table = *fontTable(font, "sbix");
    const std::size_t strike = be(font, table.begin + 8, 4), glyphs = be(font, fontTable(font, "maxp")->begin + 4, 2);
    std::vector<std::size_t> ends{0, 4, 8, strike, strike + 4, strike + 4 + (glyphs + 1) * 4, table.size};
    for (std::size_t g = 0; g <= glyphs; ++g) {
        const std::size_t at = strike + be(font, table.begin + strike + 4 + g * 4, 4);
        ends.push_back(at);
        ends.push_back(at + 8);
    }
    const auto png = handPng(font);
    const std::size_t hand = static_cast<std::size_t>(png.data() - font.data()) - table.begin;
    for (std::size_t at = 8; at < png.size(); at += 12 + std::size_t{be(png, at, 4)})
        for (const std::size_t part : {0, 4, 8}) ends.push_back(hand + at + part);
    std::vector<std::size_t> out;
    for (const std::size_t end : ends)
        for (const std::size_t n : {end - 1, end, end + 1})
            if (n < table.size) out.push_back(n);
    for (std::size_t n = 0; n < table.size; n += 97) out.push_back(n);
    std::ranges::sort(out);
    const auto twice = std::ranges::unique(out);
    out.erase(twice.begin(), twice.end());
    return out;
}

}  // namespace

TEST_CASE("broken colour data is safe") {
    SUBCASE("COLR version 1 cut short") {
        if (vectors()) cutEverywhere(kColr1, "COLR");
    }
    SUBCASE("COLR version 0 cut short") {
        if (vectors()) cutEverywhere(kColr0, "COLR");
    }
    SUBCASE("CPAL cut short") {
        if (vectors()) cutEverywhere(kColr1, "CPAL");
    }
    SUBCASE("CBDT cut short") { cutEverywhere(kCbdt, "CBDT"); }
    SUBCASE("CBLC cut short") { cutEverywhere(kCbdt, "CBLC"); }
    SUBCASE("sbix cut short") { cutEverywhere(kSbix, "sbix", sbixCuts(colorFont(kSbix))); }
    SUBCASE("a PNG of 30,000 x 30,000") {
        auto font = colorFont(kSbix);
        const auto png = handPng(font);
        REQUIRE(be(png, 16, 4) == 128);
        putBe(png, 16, 4, 30000);
        putBe(png, 20, 4, 30000);
        CHECK(drawHand(font).first == GlyphKind::Broken);
        const auto [face, picture] = Broken().show(font);
        CHECK(face == 1);
        CHECK(picture.color);
        // Alone, the font shows its box for a missing glyph.
        Fonts alone({font});
        CHECK(alone.fs.shapeLine(kHand, "F", 20, 1)[0].glyph == 0);
        CHECK(alone.fs.shapeFor(kHand, {"F"}, 20, 1, {}).colorGlyphs.empty());
    }
    SUBCASE("a paint graph that refers to itself") {
        if (!vectors()) return;
        const auto whole = colorFont(kColr1);
        const std::size_t colr = fontTable(whole, "COLR")->begin;
        const std::size_t bases = colr + be(whole, colr + 14, 4), layers = colr + be(whole, colr + 18, 4);
        REQUIRE(be(whole, bases + 4, 2) == kHandGlyph);
        const std::size_t root = bases + be(whole, bases + 6, 4);
        REQUIRE(be(whole, root, 1) == 1);  // PaintColrLayers
        const std::size_t first = be(whole, root + 2, 4);
        const std::size_t layer = layers + be(whole, layers + 4 + first * 4, 4);
        REQUIRE(be(whole, layer, 1) == 10);  // PaintGlyph
        // The hand's first layer is the hand again.
        auto glyph = whole;
        putBe(glyph, layer, 1, 11);
        putBe(glyph, layer + 1, 2, kHandGlyph);
        // The hand's first layer is the list that it is in.
        auto list = whole;
        putBe(list, layer, 1, 1);
        putBe(list, layer + 1, 1, 1);
        putBe(list, layer + 2, 4, static_cast<std::uint32_t>(first));
        // The first layer's fill is that layer, or lies outside the table: HarfBuzz refuses the table.
        auto self = whole, far = whole;
        putBe(self, layer + 1, 3, 0);
        putBe(far, layer + 1, 3, 0xFFFFFF);
        CHECK(drawHand(glyph).first == GlyphKind::Broken);
        CHECK(drawHand(list).first == GlyphKind::Broken);
        for (const auto& font : {glyph, list, self, far}) {
            CHECK(drawHand(font).second.empty());
            const auto [face, picture] = Broken().show(font);
            CHECK(face == 1);
            CHECK(picture.color);
        }
    }
    SUBCASE("a colour that the palette does not have") {
        if (!vectors()) return;
        auto font = colorFont(kColr0);
        const std::size_t colr = fontTable(font, "COLR")->begin;
        putBe(font, colr + be(font, colr + 8, 4) + 2, 2, 999);
        CHECK(drawHand(font).first == GlyphKind::Broken);
        CHECK(Broken().show(font).first == 1);
    }
    SUBCASE("a broken glyph is not tried again") {
        auto png = colorFont(kSbix);
        const auto data = handPng(png);
        for (std::size_t i = 60; i < data.size(); ++i) data[i] = std::byte{0x55};
        Drawing f(png);
        CHECK(f.g->kind(kHandGlyph, 20) == GlyphKind::Broken);
        CHECK(f.g->tries() == 1);
        for (const float px : {20.0f, 20.0f, 40.0f, 200.0f}) {
            CHECK(f.g->kind(kHandGlyph, px) == GlyphKind::Broken);
            CHECK(f.g->draw(kHandGlyph, px, 1000).rgba.empty());
        }
        CHECK(f.g->tries() == 1);
    }
    SUBCASE("a broken strike is not tried again, and the good one is found from every size") {
        auto font = colorFont(kCbdt);
        // The small strike's square, the first PNG of the table.
        const auto t = *fontTable(font, "CBDT");
        const auto small = std::span(font).subspan(t.begin + 4 + 9);
        REQUIRE(be(small, 0, 4) == 0x89504E47);
        for (std::size_t i = 60; i < 80; ++i) small[i] = std::byte{0x55};
        Drawing f(font);
        const std::uint32_t square = f.glyphOf(0x270C);
        CHECK(f.g->kind(square, 20) == GlyphKind::Bitmap);
        CHECK(f.g->tries() == 2);
        // The good strike was decoded for the first of these already.
        for (std::size_t i = 0; i < 3; ++i) {
            const auto p = f.g->draw(square, 20, 1000);
            REQUIRE_FALSE(p.rgba.empty());
            CHECK(std::to_integer<int>(p.rgba[p.rgba.size() / 2]) == 229);
            CHECK(f.g->tries() == 2 + i);
        }
    }
    SUBCASE("many strikes of one clear picture") {
        const auto clear = clearPng(2048, 2048);
        for (const std::size_t n : {std::size_t{60}, std::size_t{2000}}) {
            CAPTURE(n);
            std::vector<Strike> strikes;
            for (std::size_t i = 0; i < n; ++i) strikes.push_back({static_cast<std::uint32_t>(20 + i), clear});
            Drawing f(sbixFont(strikes));
            f.g->kind(kHandGlyph, 20);
            CHECK(f.g->tries() <= 3);
            // Nor is every glyph of the font let to cost as much.
            for (std::uint32_t g = 0; g < 10; ++g) f.g->kind(g, 20);
            CHECK(f.g->tries() <= 16);
            CHECK_FALSE(f.g->hasPicture(kHandGlyph, 20));
        }
    }
    SUBCASE("a strike of many index subtables") {
        // HarfBuzz reads them one by one for every glyph.
        CHECK(Drawing(manySubtables(1000)).g->hasPicture(kHandGlyph, 109));
        CHECK_FALSE(Drawing(manySubtables(20000)).g->hasPicture(kHandGlyph, 109));
    }
    SUBCASE("a header that hides the size of a PNG") {
        // A chunk of Apple's before the header says 16 x 16.
        const auto big = flatPng(4096, 2048, false, true);
        std::vector<std::byte> hidden(big.begin(), big.begin() + 8);
        hidden.resize(8 + 8 + 16 + 4);
        putBe(hidden, 8, 4, 16);
        for (std::size_t i = 0; i < 4; ++i) hidden[12 + i] = static_cast<std::byte>("CgBI"[i]);
        putBe(hidden, 16, 4, 16);
        putBe(hidden, 20, 4, 16);
        hidden.insert(hidden.end(), big.begin() + 8, big.end());
        CHECK(Drawing(sbixFont({{109, hidden}})).g->kind(kHandGlyph, 20) == GlyphKind::Broken);
        // A second header after a small one.
        const auto little = flatPng(16, 16, false);
        CHECK(Drawing(sbixFont({{109, little}})).g->kind(kHandGlyph, 20) == GlyphKind::Bitmap);
        std::vector<std::byte> twice(little.begin(), little.begin() + 33);
        twice.insert(twice.end(), big.begin() + 8, big.end());
        CHECK(Drawing(sbixFont({{109, twice}})).g->kind(kHandGlyph, 20) == GlyphKind::Broken);
        // The header's length must be its own.
        auto longer = little;
        putBe(longer, 8, 4, 14);
        CHECK(Drawing(sbixFont({{109, longer}})).g->kind(kHandGlyph, 20) == GlyphKind::Broken);
    }
}

// Apart from the case above, for each spends all the work that a font may cost: some seconds in a debug build.
TEST_CASE("a colour font that asks for endless work is given up") {
    SUBCASE("many clear layers") {
        if (!vectors()) return;
        // Glyph 15 is the A, a small outline; 17 has 224 points.
        struct Case {
            int version;
            std::size_t layers;
            std::uint32_t glyph;
            std::size_t most;  // pictures painted before the font is given up
        };
        for (const Case c : {Case{0, 14000, 15, 6}, Case{0, 16384, 15, 5}, Case{0, 100, 15, 700}, Case{0, 2000, 17, 6},
                             Case{1, 7900, 15, 6}, Case{1, 1000, 15, 40}, Case{1, 2000, 17, 6}}) {
            CAPTURE(c.version);
            CAPTURE(c.layers);
            CAPTURE(c.glyph);
            Drawing f(clearLayers(c.version, 1000, c.layers, c.glyph));
            CHECK(f.g->kind(0, 20) == GlyphKind::Blank);
            for (std::uint32_t g = 1; g < 1000 && f.g->tries() <= c.most; ++g) f.g->kind(g, 20);
            CHECK(f.g->tries() <= c.most);
            CHECK(f.g->kind(999, 20) == GlyphKind::Broken);
        }
        // More layers than a paint graph may have are not drawn at all.
        Drawing over(clearLayers(0, 10, 16385, 15));
        CHECK(over.g->kind(0, 20) == GlyphKind::Broken);
        CHECK(over.g->tries() == 0);
        // A few clear glyphs cost a font nothing.
        Drawing good(clearLayers(0, 100, 20, 15, true));
        for (std::uint32_t g = 0; g < 100; ++g)
            CHECK(good.g->kind(g, 20) == (g == kHandGlyph ? GlyphKind::Vector : GlyphKind::Blank));
    }
    SUBCASE("outlines that take long to measure") {
        if (!vectors()) return;
        // 60000 points in one place, and as many 25 em away from the pen. No picture is painted of either.
        std::vector<std::array<int, 2>> dot(60000), far(60000, {25600, 0});
        far[1] = {26000, 400};
        far[2] = {26000, 0};
        for (const bool away : {false, true}) {
            CAPTURE(away);
            Drawing f(withOutline(clearLayers(0, 3000, 20, kSpareGlyph, true), away ? far : dot));
            int seen = 0;
            for (std::uint32_t g = 0; g < 60; ++g)
                if (g != kHandGlyph && f.g->kind(g, 20) == GlyphKind::Blank) ++seen;
            CHECK(f.g->tries() == 0);
            CHECK(seen <= 50);
            CHECK(f.g->kind(kHandGlyph, 20) == GlyphKind::Broken);  // the font is given up
        }
    }
    SUBCASE("heavy glyphs with ink") {
        if (!vectors()) return;
        const auto zigzag = [](int points, int width) {
            std::vector<std::array<int, 2>> p;
            for (int i = 0; i < points; ++i) p.push_back({i * width / (points - 1), i % 2 * 1000});
            return p;
        };
        struct Case {
            std::size_t layers;
            int points, width;
        };
        for (const Case c : {Case{600, 1000, 1024}, Case{200, 500, 10240}}) {
            CAPTURE(c.layers);
            CAPTURE(c.width);
            Drawing f(withOutline(clearLayers(0, 12, c.layers, kSpareGlyph, true, false), zigzag(c.points, c.width)));
            for (const std::uint32_t g : {0u, kHandGlyph}) CHECK(f.g->kind(g, 20) == GlyphKind::Vector);
        }
        // Those that are too much are refused, and two of them do not end the font's colour.
        Drawing f(withOutline(clearLayers(0, 100, 3000, kSpareGlyph, true, false), zigzag(1000, 1024)));
        CHECK(f.g->kind(0, 20) == GlyphKind::Broken);
        CHECK(f.g->kind(1, 20) == GlyphKind::Broken);
        CHECK(f.g->kind(kHandGlyph, 20) == GlyphKind::Vector);
        for (std::uint32_t g = 10; g < 100; ++g) f.g->kind(g, 20);
        CHECK(f.g->tries() <= 5);
    }
}

TEST_CASE("trimming lets go of the last colour picture decoded") {
    const auto png = flatPng(512, 512, false);
    Drawing one(sbixFont({{109, png}}));
    CHECK(one.g->kind(kHandGlyph, 20) == GlyphKind::Bitmap);
    one.g->trim();
    CHECK_FALSE(one.g->draw(kHandGlyph, 20, 1000).rgba.empty());
    CHECK(one.g->tries() == 2);
#if defined(__GLIBC__)
    // The FontSystem does so for its faces, also when there is no page to drop. Under a sanitizer the
    // allocator tells nothing.
    const auto used = [] {
        const auto m = mallinfo2();
        return m.uordblks + m.hblkhd;
    };
    Fonts f({sbixFont({{109, png}})});
    f.fs.trimMemory({});
    f.fs.shapeLine(kHand, "F", 20, 1);
    const std::size_t before = used();
    CHECK(f.fs.trimMemory({}).pages == 0);
    if (before > 0) CHECK(used() + 512 * 512 * 4 <= before);
#endif
}

TEST_CASE("a tiny size does not lose a colour glyph") {
    for (const char* name : {kSbix, kCbdt, kColr1, kColr0}) {
        CAPTURE(name);
        if ((std::string_view(name) == kColr1 || std::string_view(name) == kColr0) && !vectors()) continue;
        for (const float px : {0.02f, 0.1f, 0.6f}) {
            CAPTURE(px);
            Fonts f(name);
            f.fs.shapeFor(kHand, {"F"}, px, 1, {});
            CHECK(f.fs.shapeFor(kHand, {"F"}, 32, 1, {}).colorGlyphs == std::vector<std::uint8_t>{1});
        }
    }
}

TEST_CASE("a clear colour glyph is blank, not missing") {
    const auto blank = [](const std::vector<std::byte>& font, std::string_view text) {
        Fonts f({font});
        const auto line = f.fs.shapeLine(text, "F", 20, 1);
        REQUIRE(line.size() == 1);
        CHECK(line[0].glyph != 0);
        CHECK(f.fs.shapeFor(text, {"F"}, 20, 1, {}).dst.empty());
    };
    SUBCASE("a space of one clear pixel") {
        // The space's glyph gets the hand's data.
        auto font = sbixFont({{109, clearPng(1, 1)}});
        const std::uint32_t space = Drawing(font).glyphOf(' ');
        REQUIRE(space != 0);
        CHECK(Drawing(sbixFont({{109, clearPng(1, 1)}}, space)).g->kind(space, 20) == GlyphKind::Blank);
        blank(sbixFont({{109, clearPng(1, 1)}}, space), " ");
        // Neither do glyph pages get anything: the visible hand goes to the next font.
        const Broken next;
        CHECK(next.show(font).first == 1);
    }
    SUBCASE("a glyph of no layers, version 0") {
        if (!vectors()) return;
        auto font = colorFont(kColr0);
        const std::size_t colr = fontTable(font, "COLR")->begin;
        putBe(font, colr + be(font, colr + 4, 4) + 4, 2, 0);
        CHECK(Drawing(font).g->kind(kHandGlyph, 20) == GlyphKind::Blank);
        CHECK(Broken().show(font).first == 1);
        // A space with an outline that its colour data leaves out shows nothing.
        auto space = colorFont(kColr0);
        const std::uint32_t a = Drawing(space).glyphOf('A');
        putBe(space, colr + be(space, colr + 4, 4), 2, a);
        putBe(space, colr + be(space, colr + 4, 4) + 4, 2, 0);
        CHECK(Drawing(space).g->kind(a, 20) == GlyphKind::Blank);
    }
    SUBCASE("a glyph of no layers, version 1") {
        if (!vectors()) return;
        auto font = colorFont(kColr1);
        const std::size_t colr = fontTable(font, "COLR")->begin;
        const std::size_t bases = colr + be(font, colr + 14, 4);
        const std::size_t root = bases + be(font, bases + 6, 4);
        putBe(font, root + 1, 1, 0);
        CHECK(Drawing(font).g->kind(kHandGlyph, 20) == GlyphKind::Blank);
        CHECK(Broken().show(font).first == 1);
    }
    SUBCASE("a glyph of clear layers") {
        if (!vectors()) return;
        auto font = colorFont(kColr0);
        const std::size_t cpal = fontTable(font, "CPAL")->begin;
        const std::size_t colors = cpal + be(font, cpal + 8, 4);
        for (std::size_t i = 0; i < be(font, cpal + 6, 2); ++i) putBe(font, colors + i * 4 + 3, 1, 0);
        CHECK(Drawing(font).g->kind(kHandGlyph, 20) == GlyphKind::Blank);
    }
}
