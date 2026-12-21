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

// `font` with the family names (name IDs 1 and 16) of its name table renumbered, so it names no
// design family (a font without a name table at all does not load).
std::vector<std::byte> withoutFamilyNames(std::vector<std::byte> font) {
    const auto u16 = [&](std::size_t at) {
        return static_cast<std::size_t>(std::to_integer<unsigned>(font[at]) << 8 | std::to_integer<unsigned>(font[at + 1]));
    };
    const auto u32 = [&](std::size_t at) { return u16(at) << 16 | u16(at + 2); };
    const std::size_t tables = u16(4);
    for (std::size_t t = 0; t < tables; ++t) {
        const std::size_t rec = 12 + 16 * t;
        if (std::memcmp(&font[rec], "name", 4) != 0) continue;
        const std::size_t name = u32(rec + 8);
        const std::size_t count = u16(name + 2);
        for (std::size_t r = 0; r < count; ++r) {
            const std::size_t id = name + 6 + 12 * r + 6;
            if (u16(id) == 1 || u16(id) == 16) font[id] = std::byte{0x7F};
        }
    }
    return font;
}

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

TEST_CASE("TextEdit span rules set weight and italic: bold measures wider, carets stay on the runs") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    auto& fs = wb::text::install(ctx);
    auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    theme->rule({"TextSpan", "keyword"}, {.fontWeight = 900});
    ctx.setTheme(theme);
    auto& win = ctx.createWindow({.size{600, 200}});
    auto& te = win.root().add<wb::TextEdit>("mmmm mmmm mmmm");
    const wb::TextSpan sp[] = {{5, 9, te.spanClass("keyword")}};
    te.setLineSpans(te.spanLayer("syntax"), 0, sp);
    ctx.update(0);
    const float size = te.style().fontSize;
    const auto x = [&](std::size_t col) {
        const auto r0 = te.rectAt({0, 0}), rk = te.rectAt({0, col});
        REQUIRE(r0);
        REQUIRE(rk);
        return rk->x - r0->x;
    };
    // Every caret: "mmmm " regular, "mmmm" in the span's face from the edge, " mmmm" regular again.
    const auto check = [&](const wb::FontKey& face) {
        const auto before = fs.caretStopsFor("mmmm ", {"Inter"}, size, 1, {});
        const auto span = fs.caretStopsFor("mmmm", face, size, 1, {});
        const auto after = fs.caretStopsFor(" mmmm", {"Inter"}, size, 1, {});
        for (std::size_t k = 0; k < before.size(); ++k) CHECK(x(k) == doctest::Approx(before[k].x).epsilon(1e-4));
        const float edge = before.back().x;
        for (std::size_t k = 0; k < span.size(); ++k)
            CHECK(x(5 + k) == doctest::Approx(edge + span[k].x).epsilon(1e-4));
        const float edge2 = edge + span.back().x;
        for (std::size_t k = 0; k < after.size(); ++k)
            CHECK(x(9 + k) == doctest::Approx(edge2 + after[k].x).epsilon(1e-4));
        return x(9) - x(5);
    };
    const float regular = fs.caretStopsFor("mmmm", {"Inter"}, size, 1, {}).back().x;
    const float bold = check({"Inter", 900});
    CHECK(bold > regular + 1);

    // An italic override in code: a synthesised slant keeps the advances (and the carets).
    te.setSpanStyle("keyword", wb::TextSpanStyle{.fontWeight = 400, .fontItalic = true});
    ctx.update(0);
    CHECK(check({"Inter", 400, true}) == doctest::Approx(regular).epsilon(1e-4));

    // Clearing the override goes back to the theme's bold, and a rule of 400 to the plain run.
    te.setSpanStyle("keyword", std::nullopt);
    ctx.update(0);
    CHECK(check({"Inter", 900}) == doctest::Approx(bold).epsilon(1e-4));
    theme->rule({"TextSpan", "keyword"}, {.fontWeight = 400});
    ctx.update(0);
    CHECK(check({"Inter"}) == doctest::Approx(regular).epsilon(1e-4));
}

TEST_CASE("overlapping TextEdit spans merge their faces field by field: italic over bold is bold italic") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    auto& fs = wb::text::install(ctx);
    auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    theme->rule({"TextSpan", "keyword"}, {.fontWeight = 900});
    theme->rule({"TextSpan", "comment"}, {.fontItalic = true});
    ctx.setTheme(theme);
    auto& win = ctx.createWindow({.size{600, 200}});
    auto& te = win.root().add<wb::TextEdit>("mmmm mmmm mmmm");
    // keyword over [5, 9), then a later comment over [7, 12): [5, 7) bold, [7, 9) bold italic,
    // [9, 12) italic, the rest plain.
    const wb::TextSpan sp[] = {{5, 9, te.spanClass("keyword")}, {7, 12, te.spanClass("comment")}};
    te.setLineSpans(te.spanLayer("syntax"), 0, sp);
    ctx.update(0);
    ctx.render();
    const float size = te.style().fontSize;
    const auto x = [&](std::size_t col) {
        const auto r0 = te.rectAt({0, 0}), rk = te.rectAt({0, col});
        REQUIRE(r0);
        REQUIRE(rk);
        return rk->x - r0->x;
    };
    // Every caret sits on its run's stops, each run shaped in its merged face from its edge.
    struct Piece {
        std::string_view text;
        wb::FontKey face;
    };
    const Piece pieces[] = {{"mmmm ", {"Inter"}},
                            {"mm", {"Inter", 900}},
                            {"mm", {"Inter", 900, true}},
                            {" mm", {"Inter", 400, true}},
                            {"mm", {"Inter"}}};
    float edge = 0;
    std::size_t col = 0;
    for (const Piece& pc : pieces) {
        CAPTURE(col);
        const auto stops = fs.caretStopsFor(pc.text, pc.face, size, 1, {});
        for (std::size_t k = 0; k < stops.size(); ++k)
            CHECK(x(col + k) == doctest::Approx(edge + stops[k].x).epsilon(1e-4));
        edge += stops.back().x;
        col += pc.text.size();
    }
    // The bold italic run is drawn from the bold italic glyphs (a slanted bold, not a slanted regular).
    const wb::GlyphRun boldItalic = fs.shapeFor("m", {"Inter", 900, true}, size, 1, {});
    REQUIRE(boldItalic.uv.size() == 1);
    const auto& dl = r.renderCalls.back()[0].drawList;
    bool drawn = false;
    for (const auto& v : dl.vertices)
        drawn = drawn || (v.uv.x == boldItalic.uv[0].x && v.uv.y == boldItalic.uv[0].y);
    CHECK(drawn);
    // Bold italic is as wide as bold (the slant keeps advances), wider than the italic regular.
    CHECK(x(9) - x(7) == doctest::Approx(x(7) - x(5)).epsilon(1e-4));
    CHECK(x(9) - x(7) > fs.caretStopsFor("mm", {"Inter", 400, true}, size, 1, {}).back().x + 0.25f);
}

namespace {
// The face index each glyph of `text` comes from, through the family-only shapeLine (400 upright).
std::vector<int> facesOf(wb::text::FontSystem& fs, std::string_view text, std::string_view family) {
    std::vector<int> out;
    for (const auto& g : fs.shapeLine(text, family, 20, 1)) out.push_back(g.face);
    return out;
}
}  // namespace

TEST_CASE("faces of another design family are never promoted over the family's own faces") {
    wb::Context ctx;
    wb::text::FontSystemOptions o;
    o.embeddedInter = false;
    wb::text::FontSystem fs(ctx, o);
    // A SemiBold UI face, then a regular face of another design (Noto Sans Hebrew, which also has
    // a space and a hyphen) as its fallback, as an app adds an icon or CJK font.
    const int semi = fs.addFont("UI", bytesOf(wb::text::interSemiBold()));
    const int hebrew = fs.addFont("UI", wb::test::hebrewFont());
    REQUIRE(semi >= 0);
    REQUIRE(hebrew >= 0);
    REQUIRE(fs.addFont("Ref", bytesOf(wb::text::interSemiBold())) >= 0);
    // Asked for 400 (the fallback's exact weight), the UI face still leads.
    CHECK(facesOf(fs, "a - b", "UI") == std::vector<int>(5, semi));
    for (const int weight : {100, 400, 500, 700, 900})
        for (const bool italic : {false, true}) {
            CAPTURE(weight);
            CAPTURE(italic);
            CHECK(width(fs, {"UI", weight, italic}, "a - b") == width(fs, {"Ref", weight, italic}, "a - b"));
        }
    // The fallback still draws what the UI face lacks.
    const std::vector<int> mixed = facesOf(fs, "a \xD7\xA9", "UI");
    REQUIRE(mixed.size() == 3);
    CHECK(mixed[0] == semi);
    CHECK(mixed[2] == hebrew);
}

TEST_CASE("faces of one design family compete by weight, whatever order they were added in") {
    wb::Context ctx;
    wb::text::FontSystemOptions o;
    o.embeddedInter = false;
    wb::text::FontSystem fs(ctx, o);
    const int semi = fs.addFont("UI", bytesOf(wb::text::interSemiBold()));
    const int regular = fs.addFont("UI", bytesOf(wb::text::interRegular()));
    // Both name "Inter" as their design family: 400 picks the Regular face, 600 and up the SemiBold.
    CHECK(facesOf(fs, "H", "UI") == std::vector<int>{regular});
    CHECK(fs.shapeFor("H", {"UI", 700}, 20, 1, {}).dst == fs.shapeFor("H", {"UI", 600}, 20, 1, {}).dst);
    CHECK(width(fs, {"UI", 700}) > width(fs, {"UI"}));
    CHECK(semi != regular);
}

TEST_CASE("faces that name no design family keep the order they were added in") {
    wb::Context ctx;
    wb::text::FontSystemOptions o;
    o.embeddedInter = false;
    wb::text::FontSystem fs(ctx, o);
    const int semi = fs.addFont("UI", withoutFamilyNames(bytesOf(wb::text::interSemiBold())));
    const int regular = fs.addFont("UI", withoutFamilyNames(bytesOf(wb::text::interRegular())));
    REQUIRE(semi >= 0);
    REQUIRE(regular >= 0);
    // No group beyond the first face: it leads at every weight, the other face is its fallback.
    CHECK(facesOf(fs, "H", "UI") == std::vector<int>{semi});
    REQUIRE(fs.addFont("Ref", bytesOf(wb::text::interSemiBold())) >= 0);
    for (const int weight : {100, 400, 700}) {
        CAPTURE(weight);
        CHECK(width(fs, {"UI", weight}) == width(fs, {"Ref", weight}));
    }
}
