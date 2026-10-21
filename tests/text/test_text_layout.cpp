#include <doctest/doctest.h>

#include <cmath>
#include <string_view>

#include "text_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/text.hpp"

TEST_CASE("measure: single line, kerning, empty text and degenerate sizes") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    CHECK(fs.measure("AV", "Inter", 16, 1, {}).w == 21);
    CHECK(fs.measure("A", "Inter", 16, 1, {}).w == 12);
    CHECK(fs.measure("Hello", "Inter", 16, 1, {}).h == 20);
    auto e = fs.measure("", "Inter", 16, 1, {});
    CHECK(e.w == 0);
    CHECK(e.h == 20);
    for (float s : {0.f, -1.f, std::nanf(""), INFINITY}) {
        auto m = fs.measure("Hi", "Inter", s, 1, {});
        CHECK(m.w == 0);
        CHECK(m.h == 0);
    }
    CHECK(fs.measure("\xFF" "A", "Inter", 16, 1, {}).w == 22);  // .notdef 10.5 + A 11.047
}
TEST_CASE("measure: degenerate scale gives an empty result") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    for (float sc : {0.f, -1.f, std::nanf("")}) {
        auto m = fs.measure("Hi", "Inter", 16, sc, {});
        CHECK(m.w == 0);
        CHECK(m.h == 0);
    }
}
TEST_CASE("measure wraps at maxWidth and honours newlines") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    auto two = fs.measure("aaaa bbbb cccc", "Inter", 16, 1, {.maxWidth = 80, .wrap = true});
    CHECK(two.w == 80);
    CHECK(two.h == 40);
    auto three = fs.measure("aaaa bbbb cccc", "Inter", 16, 1, {.maxWidth = 50, .wrap = true});
    CHECK(three.w == 40);
    CHECK(three.h == 60);
    CHECK(fs.measure("aaaaaaaaaa", "Inter", 16, 1, {.maxWidth = 40, .wrap = true}).h == 60);  // 4 + 4 + 2
    CHECK(fs.measure("a\nb", "Inter", 16, 1, {}).h == 40);
    CHECK(fs.measure("a\n", "Inter", 16, 1, {}).h == 40);
    // NaN is unbounded, and maxWidth <= 0 with wrap gives one cluster per line.
    CHECK(fs.measure("ab cd", "Inter", 16, 1, {.maxWidth = std::nanf(""), .wrap = true}).h == 20);
    CHECK(fs.measure("abc", "Inter", 16, 1, {.maxWidth = 0, .wrap = true}).h == 60);
}
TEST_CASE("measure elides a single line to fit") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    auto m = fs.measure("Hello world", "Inter", 16, 1, {.maxWidth = 60, .elide = true});
    CHECK(m.w == 53);  // "Hello" 38.56 + "…" 13.83, trailing space trimmed
    CHECK(fs.measure("Hello", "Inter", 16, 1, {.maxWidth = 60, .elide = true}).w == 39);
    CHECK(fs.measure("Hello world", "Inter", 16, 1, {.maxWidth = 60, .wrap = true, .elide = true}).h == 40);  // wrap wins
}
TEST_CASE("measure scales with userScale and dpi in layout units") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    auto m = fs.measure("Hello", "Inter", 16, 2, {});
    CHECK(m.h == doctest::Approx(19.5));  // 39 px / 2
    CHECK(m.w == doctest::Approx(39));    // ceil(77.125 px) / 2
}
TEST_CASE("huge sizes clamp instead of overflowing") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    auto m = fs.measure("A", "Inter", 1e9f, 1, {});
    CHECK(std::isfinite(m.w));
    CHECK(m.w > 0);
    CHECK(m.w < 8192);
}
TEST_CASE("fallback measure matches the covering font") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    wb::text::FontSystem hebOnly(ctx, {.embeddedInter = false});
    hebOnly.addFont("H", wb::test::hebrewFont());
    fs.addFont("Inter", wb::test::hebrewFont());
    std::string_view shalom = "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D";
    CHECK(fs.measure(shalom, "Inter", 16, 1, {}).w == hebOnly.measure(shalom, "H", 16, 1, {}).w);
    CHECK(fs.measure(shalom, "Inter", 16, 1, {}).w == 36);
}
