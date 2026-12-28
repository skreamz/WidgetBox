#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "text_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/text.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widgets.hpp"

namespace {
struct ExpectedRun {
    std::size_t begin;  // byte offset where the script run starts
    bool rtl;
};

// Shaping invariants: every cluster comes from one face, a cluster's glyphs are contiguous (no
// glyph is duplicated elsewhere), runs appear in the order of a left-to-right paragraph and clusters
// are monotone within a run (non-decreasing for LTR, non-increasing for RTL).
void checkInvariants(const std::vector<wb::text::ShapedGlyph>& g, const std::vector<ExpectedRun>& runs) {
    std::map<std::uint32_t, int> faceOf;
    std::map<std::uint32_t, std::size_t> lastIndexOf;
    std::size_t prevRun = 0;
    for (std::size_t i = 0; i < g.size(); ++i) {
        const auto c = g[i].cluster;
        auto [it, fresh] = faceOf.try_emplace(c, g[i].face);
        CHECK(it->second == g[i].face);
        if (!fresh) CHECK(lastIndexOf[c] + 1 == i);  // same cluster only as an unbroken block
        lastIndexOf[c] = i;
        std::size_t r = 0;
        while (r + 1 < runs.size() && runs[r + 1].begin <= c) ++r;
        CHECK(r >= prevRun);
        if (i > 0 && r == prevRun) {
            if (runs[r].rtl)
                CHECK(c <= g[i - 1].cluster);
            else
                CHECK(c >= g[i - 1].cluster);
        }
        prevRun = r;
    }
}

float totalAdvance(const std::vector<wb::text::ShapedGlyph>& g) {
    float a = 0;
    for (const auto& x : g) a += x.advance;
    return a;
}
}  // namespace

TEST_CASE("Inter metrics snap to whole pixels") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    auto m = fs.metrics("Inter", 16, 1);
    CHECK(m.ascent == 16);
    CHECK(m.descent == 4);
    CHECK(m.lineHeight == 20);
    auto m2 = fs.metrics("Inter", 16, 2);  // 32 px: 31 + 8 = 39 px
    CHECK(m2.ascent == doctest::Approx(15.5));
    CHECK(m2.lineHeight == doctest::Approx(19.5));
    CHECK(fs.metrics("Inter", std::nanf(""), 1).lineHeight == 0);
}

TEST_CASE("kerning: AV advances less than A plus V") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    auto sum = [&](std::string_view s) {
        float a = 0;
        for (auto& g : fs.shapeLine(s, "Inter", 16, 1)) a += g.advance;
        return a;
    };
    CHECK(sum("AV") == doctest::Approx(21.0));
    CHECK(sum("A") + sum("V") == doctest::Approx(22.094).epsilon(0.001));
}

TEST_CASE("Inter's contextual ligature turns -> into one glyph") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    auto g = fs.shapeLine("->", "Inter", 16, 1);
    REQUIRE(g.size() == 1);
    CHECK(g[0].cluster == 0);
    CHECK(fs.shapeLine("fi", "Inter", 16, 1).size() == 2);  // Inter has no liga
}

TEST_CASE("a code point missing from every font renders the primary .notdef") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    int heb = fs.addFont("Inter", wb::test::hebrewFont());
    REQUIRE(heb == 2);
    auto g = fs.shapeLine("\xF0\x9F\x98\x80", "Inter", 16, 1);  // U+1F600
    REQUIRE(g.size() == 1);
    CHECK(g[0].glyph == 0);
    CHECK(g[0].face == 0);
    CHECK(g[0].advance == doctest::Approx(10.5));
}

TEST_CASE("fallback chain shapes Hebrew with the second font, right to left") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    int heb = fs.addFont("Inter", wb::test::hebrewFont());
    auto g = fs.shapeLine("\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D", "Inter", 16, 1);  // shalom
    REQUIRE(g.size() == 4);
    std::vector<std::uint32_t> clusters;
    for (auto& x : g) {
        CHECK(x.face == heb);
        clusters.push_back(x.cluster);
    }
    CHECK(clusters == std::vector<std::uint32_t>{6, 4, 2, 0});
}

TEST_CASE("script runs: Latin then Hebrew, and in a right-to-left line Hebrew then Latin") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    fs.addFont("Inter", wb::test::hebrewFont());
    auto g = fs.shapeLine("abc\xD7\xA9\xD7\x9C", "Inter", 16, 1);
    REQUIRE(g.size() == 5);
    CHECK(g[0].cluster == 0);
    CHECK(g[2].cluster == 2);
    CHECK(g[3].cluster == 5);
    CHECK(g[4].cluster == 3);
    // The paragraph's first letter is Hebrew: the Latin word stands left of it.
    g = fs.shapeLine("\xD7\xA9\xD7\x9C" "ab", "Inter", 16, 1);
    std::vector<std::uint32_t> clusters;
    for (auto& x : g) clusters.push_back(x.cluster);
    CHECK(clusters == std::vector<std::uint32_t>{4, 5, 2, 0});
}

TEST_CASE("invalid UTF-8 shapes as replacement glyphs without crashing") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    auto g = fs.shapeLine("\xFF" "A", "Inter", 16, 1);
    REQUIRE(g.size() == 2);
    CHECK(g[0].cluster == 0);
    CHECK(g[1].cluster == 1);
    CHECK(g[0].glyph == 0);
    CHECK(fs.shapeLine("A\xE2\x82", "Inter", 16, 1).size() == 3);  // each invalid byte is its own U+FFFD
}

TEST_CASE("unknown family uses the default, bad font data is rejected, no fonts is harmless") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    CHECK(fs.shapeLine("A", "NoSuchFamily", 16, 1).size() == 1);
    std::byte junk[10]{};
    CHECK(fs.addFont("X", junk) == -1);
    wb::text::FontSystem empty(ctx, {.embeddedInter = false});
    CHECK(empty.shapeLine("A", "Inter", 16, 1).empty());
    CHECK(empty.metrics("Inter", 16, 1).lineHeight == 0);
}

TEST_CASE("hasFamily tells a registered family from the default fallback") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    CHECK(fs.hasFamily("Inter"));
    CHECK(fs.hasFamily("Inter SemiBold"));
    CHECK_FALSE(fs.hasFamily("NoSuchFamily"));
    CHECK_FALSE(fs.hasFamily(""));
    std::byte junk[10]{};
    CHECK(fs.addFont("Junk", junk) == -1);
    CHECK_FALSE(fs.hasFamily("Junk"));  // a rejected face adds no family
    const auto hebrew = wb::test::hebrewFont();
    REQUIRE_FALSE(hebrew.empty());
    CHECK(fs.addFont("Hebrew", hebrew) >= 0);
    CHECK(fs.hasFamily("Hebrew"));
    wb::text::FontSystem empty(ctx, {.embeddedInter = false});
    CHECK_FALSE(empty.hasFamily("Inter"));
}

TEST_CASE("bad size or scale gives an empty line and zero metrics") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    for (float s : {0.f, -1.f, std::nanf(""), INFINITY}) {
        CHECK(fs.shapeLine("A", "Inter", s, 1).empty());
        CHECK(fs.shapeLine("A", "Inter", 16, s).empty());
        auto m = fs.metrics("Inter", 16, s);
        CHECK(m.ascent == 0);
        CHECK(m.descent == 0);
        CHECK(m.lineHeight == 0);
    }
    CHECK(fs.shapeLine("", "Inter", 16, 1).empty());
    auto huge = fs.shapeLine("A", "Inter", 1e9f, 1);  // clamps to 8192 px
    REQUIRE(huge.size() == 1);
    CHECK(std::isfinite(huge[0].advance));
    CHECK(huge[0].advance > 0);
    CHECK(huge[0].advance < 8192);
}

TEST_CASE("shapeLine advances are in layout units") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    auto a1 = fs.shapeLine("A", "Inter", 16, 1);
    auto a2 = fs.shapeLine("A", "Inter", 16, 2);
    REQUIRE(a1.size() == 1);
    REQUIRE(a2.size() == 1);
    // HarfBuzz rounds advances to 1/64 px at each size, so allow one 26.6 unit of difference.
    CHECK(std::fabs(a2[0].advance - a1[0].advance) <= 1.0f / 64);
    CHECK(a2[0].advance == doctest::Approx(11.047).epsilon(0.001));
}

TEST_CASE("fallback is per cluster: a space and its Hebrew mark go whole to the fallback face") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    int heb = fs.addFont("Inter", wb::test::hebrewFont());
    wb::text::FontSystem hebOnly(ctx, {.embeddedInter = false});
    hebOnly.addFont("H", wb::test::hebrewFont());
    const std::string_view s = " \xD6\xB8";  // space + U+05B8 qamats: one cluster, Inter lacks the mark
    auto g = fs.shapeLine(s, "Inter", 16, 1);
    REQUIRE(g.size() == 2);  // the space once, not Inter's space plus Noto's
    for (auto& x : g) {
        CHECK(x.face == heb);
        CHECK(x.cluster == 0);
        CHECK(x.glyph != 0);
    }
    CHECK(totalAdvance(g) == doctest::Approx(totalAdvance(hebOnly.shapeLine(s, "H", 16, 1))));
    checkInvariants(g, {{0, false}});  // no strong character: one Common (LTR) run
}

TEST_CASE("a cluster no face covers whole goes to the first face that covers its base") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    int heb = fs.addFont("Inter", wb::test::hebrewFont());
    wb::text::FontSystem hebOnly(ctx, {.embeddedInter = false});
    hebOnly.addFont("H", wb::test::hebrewFont());
    // Premises: Noto Sans Hebrew lacks "a" and U+0301, and Inter lacks U+05B8 and U+05E9.
    REQUIRE(hebOnly.shapeLine("a", "H", 16, 1).at(0).glyph == 0);
    REQUIRE(hebOnly.shapeLine("\xCC\x81", "H", 16, 1).at(0).glyph == 0);

    // "a" + qamats: the mark stays in the Latin run with its base. Inter covers the base, so the
    // whole cluster is Inter's: "a" and Inter's .notdef for the mark.
    auto a = fs.shapeLine("a\xD6\xB8", "Inter", 16, 1);
    REQUIRE(a.size() == 2);
    for (auto& x : a) {
        CHECK(x.face == 0);
        CHECK(x.cluster == 0);
    }
    CHECK(a[0].glyph != 0);
    CHECK(a[1].glyph == 0);
    checkInvariants(a, {{0, false}});

    // shin + combining acute: Noto covers the base, so the whole cluster is Noto's: its shin
    // plus whatever Noto gives the acute it lacks.
    const std::uint32_t shin = hebOnly.shapeLine("\xD7\xA9", "H", 16, 1).at(0).glyph;
    auto sa = fs.shapeLine("\xD7\xA9\xCC\x81", "Inter", 16, 1);
    REQUIRE(sa.size() == 2);
    int shins = 0;
    for (auto& x : sa) {
        CHECK(x.face == heb);
        CHECK(x.cluster == 0);
        shins += x.glyph == shin;
    }
    CHECK(shins == 1);
    checkInvariants(sa, {{0, true}});

    // U+1F600 + qamats: no face covers the base, so the cluster stays with the primary.
    auto e = fs.shapeLine("\xF0\x9F\x98\x80\xD6\xB8", "Inter", 16, 1);
    REQUIRE(e.size() == 2);
    for (auto& x : e) {
        CHECK(x.face == 0);
        CHECK(x.glyph == 0);
        CHECK(x.cluster == 0);
    }
    auto again = fs.shapeLine("\xF0\x9F\x98\x80\xD6\xB8", "Inter", 16, 1);
    REQUIRE(again.size() == e.size());
    for (std::size_t i = 0; i < e.size(); ++i) {
        CHECK(again[i].glyph == e[i].glyph);
        CHECK(again[i].advance == e[i].advance);
    }
}

TEST_CASE("mixed covered and uncovered spans use the primary .notdef for the gap") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    int heb = fs.addFont("Inter", wb::test::hebrewFont());
    auto check = [&](std::string_view s, std::uint32_t shinCluster, std::uint32_t emojiCluster) {
        auto g = fs.shapeLine(s, "Inter", 16, 1);
        REQUIRE(g.size() == 2);
        for (auto& x : g) {
            if (x.cluster == shinCluster) {
                CHECK(x.face == heb);
                CHECK(x.glyph != 0);
            } else {
                CHECK(x.cluster == emojiCluster);
                CHECK(x.face == 0);
                CHECK(x.glyph == 0);
                CHECK(x.advance == doctest::Approx(10.5));
            }
        }
        checkInvariants(g, {{0, true}});
    };
    check("\xD7\xA9\xF0\x9F\x98\x80", 0, 2);  // shin then U+1F600
    check("\xF0\x9F\x98\x80\xD7\xA9", 4, 0);  // U+1F600 then shin

    auto word = fs.shapeLine("\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D\xF0\x9F\x98\x80", "Inter", 16, 1);
    REQUIRE(word.size() == 5);
    CHECK(word[0].face == 0);  // RTL: the emoji (logically last) is visually first
    CHECK(word[0].glyph == 0);
    for (std::size_t i = 1; i < word.size(); ++i) CHECK(word[i].face == heb);
    checkInvariants(word, {{0, true}});
}

TEST_CASE("neutrals between runs of two directions take the paragraph's") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    int heb = fs.addFont("Inter", wb::test::hebrewFont());
    auto g = fs.shapeLine("a \xD7\xA9 b", "Inter", 16, 1);  // a, space, shin, space, b
    REQUIRE(g.size() == 5);
    std::vector<std::uint32_t> clusters;
    for (auto& x : g) clusters.push_back(x.cluster);
    CHECK(clusters == std::vector<std::uint32_t>{0, 1, 2, 4, 5});
    CHECK(g[2].face == heb);
    CHECK(g[3].face == 0);
    checkInvariants(g, {{0, false}, {2, true}, {4, false}});
    checkInvariants(fs.shapeLine("abc\xD7\xA9\xD7\x9C", "Inter", 16, 1), {{0, false}, {3, true}});
}

TEST_CASE("a Hebrew mark has no direction of its own") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    fs.addFont("Inter", wb::test::hebrewFont());
    // a, shin, space, qamats, b: the space and its mark are neutral between the two directions, so
    // they read left to right as the paragraph does.
    auto g = fs.shapeLine("a\xD7\xA9 \xD6\xB8" "b", "Inter", 16, 1);
    // The space + qamats cluster has two glyphs, both from Noto (the only face with the mark),
    // in LTR order: space, then mark.
    REQUIRE(g.size() == 5);
    std::vector<std::uint32_t> clusters;
    for (auto& x : g) clusters.push_back(x.cluster);
    CHECK(clusters == std::vector<std::uint32_t>{0, 1, 3, 3, 6});
    CHECK(g[2].advance > 0);
    CHECK(g[3].advance == 0);
    CHECK(g[4].face == 0);
    checkInvariants(g, {{0, false}, {1, true}, {3, false}});
    // In a line that begins with the shin they read right to left, and stand between the two.
    clusters.clear();
    for (auto& x : fs.shapeLine("\xD7\xA9 \xD6\xB8" "b", "Inter", 16, 1)) clusters.push_back(x.cluster);
    CHECK(clusters == std::vector<std::uint32_t>{5, 2, 2, 0});
    // qamats, a: a leading mark alone, then Latin, in one LTR run with "a" shaped by Inter.
    auto q = fs.shapeLine("\xD6\xB8" "a", "Inter", 16, 1);
    REQUIRE(q.size() == 2);
    CHECK(q[0].cluster == 0);
    CHECK(q[1].cluster == 2);
    CHECK(q[1].face == 0);
    CHECK(q[1].glyph != 0);
    checkInvariants(q, {{0, false}});
}

TEST_CASE("a zero vertical offset is +0, not -0") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    for (auto& x : fs.shapeLine("AV", "Inter", 16, 1)) CHECK_FALSE(std::signbit(x.dy));
}

TEST_CASE("addFont bumps fontsGeneration, and a rejected font does not") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    const std::uint64_t g0 = fs.fontsGeneration();
    REQUIRE(fs.addFont("Brand", wb::test::hebrewFont()) >= 0);
    CHECK(fs.fontsGeneration() == g0 + 1);
    const std::byte junk[4] = {};
    CHECK(fs.addFont("Brand", junk) < 0);
    CHECK(fs.fontsGeneration() == g0 + 1);
}

TEST_CASE("a Dropdown laid out before addFont measures with the added face afterwards") {
    wb::Context ctx;
    wb::text::install(ctx);
    auto& fs = dynamic_cast<wb::text::FontSystem&>(ctx.fonts());
    auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    theme->rule({"Dropdown"}, {.fontFamily = "Brand"});
    ctx.setTheme(theme);
    auto& w = ctx.createWindow({.size = {800, 200}});
    auto& col = w.root().add<wb::Column>();
    // Hebrew text: the fallback (Inter) has no Hebrew glyphs, so the added face measures it
    // differently.
    auto& dd = col.add<wb::Dropdown>(std::vector<std::string>{"\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D \xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D"});
    ctx.update(0);
    const float before = dd.measure({}).w;
    REQUIRE(fs.addFont("Brand", wb::test::hebrewFont()) >= 0);
    // What a fresh Dropdown measures now.
    auto& fresh = col.add<wb::Dropdown>(dd.items());
    ctx.update(0);
    CHECK(fresh.measure({}).w != doctest::Approx(before));
    CHECK(dd.measure({}).w == doctest::Approx(fresh.measure({}).w));
}

TEST_CASE("text: the default face covers the Apple modifier symbols") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    for (const char* s : {"\u2303", "\u2325", "\u21E7", "\u2318"}) {
        auto g = fs.shapeLine(s, "Inter", 16, 1);
        REQUIRE(!g.empty());
        CHECK(g[0].glyph != 0);
    }
}
