#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

#include "text_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/text.hpp"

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

TEST_CASE("script runs: Latin then Hebrew keep logical run order") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    fs.addFont("Inter", wb::test::hebrewFont());
    auto g = fs.shapeLine("abc\xD7\xA9\xD7\x9C", "Inter", 16, 1);
    REQUIRE(g.size() == 5);
    CHECK(g[0].cluster == 0);
    CHECK(g[2].cluster == 2);
    CHECK(g[3].cluster == 5);
    CHECK(g[4].cluster == 3);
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
