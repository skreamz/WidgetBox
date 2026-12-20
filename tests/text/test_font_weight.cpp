// FontKey: face selection by weight and slant, synthesis, and the caches that must see them.
#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>
#include <vector>

#include "text_support.hpp"
#include "widgetbox/widgetbox.hpp"

namespace {

std::vector<std::byte> bytesOf(std::span<const std::byte> s) { return {s.begin(), s.end()}; }

// `font` with its OS/2 table renamed in the table directory, so FreeType finds none.
std::vector<std::byte> withoutOs2(std::vector<std::byte> font) {
    const auto u16 = [&](std::size_t at) {
        return static_cast<unsigned>(std::to_integer<unsigned>(font[at]) << 8 | std::to_integer<unsigned>(font[at + 1]));
    };
    const unsigned tables = u16(4);
    for (unsigned t = 0; t < tables; ++t) {
        const std::size_t rec = 12 + 16 * static_cast<std::size_t>(t);
        if (std::memcmp(&font[rec], "OS/2", 4) == 0) font[rec] = std::byte{'X'};
    }
    return font;
}

float width(wb::text::FontSystem& fs, const wb::FontKey& k, std::string_view text = "Hamburgefonstiv") {
    return fs.measureFor(text, k, 20, 1, {}).w;
}

}  // namespace

TEST_CASE("the family-only calls are FontKey{family}") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    const wb::GlyphRun a = fs.shape("Hello", "Inter", 16, 1, {});
    const wb::GlyphRun b = fs.shapeFor("Hello", wb::FontKey{"Inter"}, 16, 1, {});
    CHECK(a.dst == b.dst);
    CHECK(a.uv == b.uv);
    CHECK(fs.measure("Hello", "Inter", 16, 1, {}) == fs.measureFor("Hello", {"Inter"}, 16, 1, {}));
    const auto m = fs.metrics("Inter", 16, 1), mk = fs.metricsFor({"Inter"}, 16, 1);
    CHECK(m.lineHeight == mk.lineHeight);
    const auto s = fs.caretStops("Hello", "Inter", 16, 1), sk = fs.caretStopsFor("Hello", {"Inter"}, 16, 1, {});
    REQUIRE(s.size() == sk.size());
    for (std::size_t i = 0; i < s.size(); ++i) CHECK(s[i].x == sk[i].x);
}

TEST_CASE("a bold request on a regular-only family is synthesised wider, with the same line metrics") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    wb::text::FontSystem fs(ctx);
    REQUIRE(fs.addFont("Regular", bytesOf(wb::text::interRegular())) >= 0);
    const float regular = width(fs, {"Regular"});
    const float semi = width(fs, {"Regular", 600});
    const float bold = width(fs, {"Regular", 700});
    const float black = width(fs, {"Regular", 900});
    CHECK(semi > regular);
    CHECK(bold > semi);
    CHECK(black > bold);
    // Lighter than 600 asks for nothing bolder.
    CHECK(width(fs, {"Regular", 500}) == regular);
    CHECK(width(fs, {"Regular", 100}) == regular);
    // 1/24 em more per glyph (15 glyphs at 20 px), whole px rounded.
    CHECK(bold - regular == doctest::Approx(15.0 * 20.0 / 24.0).epsilon(0.1));
    CHECK(fs.metricsFor({"Regular", 900}, 20, 1).lineHeight == fs.metricsFor({"Regular"}, 20, 1).lineHeight);
    CHECK(fs.metricsFor({"Regular", 900}, 20, 1).ascent == fs.metricsFor({"Regular"}, 20, 1).ascent);
    // The emboldened glyphs are their own cache entries, with wider bitmaps.
    const wb::GlyphRun up = fs.shapeFor("H", {"Regular"}, 60, 1, {});
    const std::size_t cached = fs.cachedGlyphCount();
    const wb::GlyphRun b = fs.shapeFor("H", {"Regular", 700}, 60, 1, {});
    CHECK(fs.cachedGlyphCount() == cached + 1);
    REQUIRE(up.dst.size() == 1);
    REQUIRE(b.dst.size() == 1);
    CHECK(b.dst[0].w >= up.dst[0].w + 2);  // 2.5 px of emboldening at 60 px
    CHECK(b.dst[0].x == up.dst[0].x);  // grows to the right, as HarfBuzz widens the advance
}

TEST_CASE("an italic request on an upright family is slanted: same advances, other glyphs") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    wb::text::FontSystem fs(ctx);
    CHECK(width(fs, {"Inter", 400, true}) == width(fs, {"Inter"}));
    const wb::GlyphRun up = fs.shapeFor("l", {"Inter"}, 40, 1, {});
    const wb::GlyphRun it = fs.shapeFor("l", {"Inter", 400, true}, 40, 1, {});
    REQUIRE(up.dst.size() == 1);
    REQUIRE(it.dst.size() == 1);
    CHECK(it.uv != up.uv);
    CHECK(it.dst[0].w > up.dst[0].w + 4);  // a 40 px tall stem leans about 8 px
    // Bold and italic combine.
    const wb::GlyphRun both = fs.shapeFor("l", {"Inter", 700, true}, 40, 1, {});
    REQUIRE(both.dst.size() == 1);
    CHECK(both.dst[0].w > it.dst[0].w);
}

TEST_CASE("selection follows CSS font matching over the faces' OS/2 weights") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    const auto regular = bytesOf(wb::text::interRegular()), semi = bytesOf(wb::text::interSemiBold());
    REQUIRE(fs.addFont("Duo", regular) >= 0);
    REQUIRE(fs.addFont("Duo", semi) >= 0);
    // The same faces added the other way round: the order added does not pick the face.
    REQUIRE(fs.addFont("Oud", semi) >= 0);
    REQUIRE(fs.addFont("Oud", regular) >= 0);
    const float r = width(fs, {"Inter"}), s = width(fs, {"Inter SemiBold"});
    REQUIRE(s > r);
    for (const char* fam : {"Duo", "Oud"}) {
        CAPTURE(fam);
        CHECK(width(fs, {fam}) == r);
        CHECK(width(fs, {fam, 500}) == r);       // 400..500: lighter before heavier than 500
        CHECK(width(fs, {fam, 300}) == r);       // below 400: lighter first, then the nearest heavier
        CHECK(width(fs, {fam, 600}) == s);       // exact
        CHECK(width(fs, {fam, 700}) == s);       // above 500: heavier first, then the nearest lighter
        CHECK(width(fs, {fam, 900}) == s);       // a 600 face is bold enough: nothing synthesised
        CHECK(fs.metricsFor({fam, 700}, 20, 1).lineHeight == fs.metricsFor({"Inter SemiBold"}, 20, 1).lineHeight);
    }
    // The embedded Inter family holds SemiBold as its weight 600.
    CHECK(width(fs, {"Inter", 600}) == s);
    CHECK(width(fs, {"Inter", 700}) == s);
    CHECK(width(fs, {"Inter", 550}) == s);
    CHECK(width(fs, {"Inter", 450}) == r);
}

TEST_CASE("a family with only a bold face asked for regular uses it as it is") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    CHECK(width(fs, {"Inter SemiBold"}) == width(fs, {"Inter SemiBold", 100}));
    CHECK(width(fs, {"Inter SemiBold"}) == width(fs, {"Inter", 600}));
    // A weight out of range is clamped to [100, 900].
    CHECK(width(fs, {"Inter", -5}) == width(fs, {"Inter", 100}));
    CHECK(width(fs, {"Inter", 5000}) == width(fs, {"Inter", 900}));
}

TEST_CASE("a face without an OS/2 table counts as regular and upright") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    REQUIRE(fs.addFont("Bare", withoutOs2(bytesOf(wb::text::interSemiBold()))) >= 0);
    REQUIRE(fs.addFont("Semi", bytesOf(wb::text::interSemiBold())) >= 0);
    // Read as 400, so 700 is synthesised on it; the real 600 face is bold enough as it is.
    CHECK(width(fs, {"Bare"}) == width(fs, {"Semi"}));
    CHECK(width(fs, {"Bare", 700}) > width(fs, {"Semi", 700}));
}

TEST_CASE("selection and synthesis are deterministic across font systems") {
    for (const wb::FontKey k : {wb::FontKey{"Inter", 700, true}, wb::FontKey{"Inter SemiBold", 300, true},
                                wb::FontKey{"Inter", 900}}) {
        CAPTURE(k.weight);
        wb::Context c1, c2;
        wb::text::FontSystem a(c1), b(c2);
        const wb::GlyphRun ra = a.shapeFor("Weight & slant", k, 18, 1.5f, {});
        const wb::GlyphRun rb = b.shapeFor("Weight & slant", k, 18, 1.5f, {});
        CHECK(ra.dst == rb.dst);
        CHECK(ra.uv == rb.uv);
        CHECK(ra.size == rb.size);
    }
}

TEST_CASE("a Label's weight and italic reach the font, and changing them re-shapes") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    wb::text::install(ctx);
    auto& w = ctx.createWindow({.size{400, 100}});
    auto& cv = w.root().add<wb::Canvas>();
    auto& l = cv.add<wb::Label>("Hamburgefonstiv");
    ctx.update(0);
    ctx.render();
    const float regular = l.bounds().w;
    const auto quads = [&] {
        std::vector<wb::Vec2> out;
        const auto& dl = r.renderCalls.back()[0].drawList;
        for (const auto& v : dl.vertices) out.push_back(v.uv);
        return out;
    };
    const auto upright = quads();
    l.setStylePatch(wb::StylePatch{.fontWeight = 700});
    ctx.update(0);
    ctx.render();
    CHECK(l.bounds().w > regular);
    const auto boldQuads = quads();
    CHECK(boldQuads != upright);
    l.setStylePatch(wb::StylePatch{.fontWeight = 700, .fontItalic = true});
    ctx.update(0);
    ctx.render();
    CHECK(quads() != boldQuads);
    l.setStylePatch(std::nullopt);
    ctx.update(0);
    ctx.render();
    CHECK(l.bounds().w == regular);
    CHECK(quads() == upright);
}
