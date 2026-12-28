#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <string_view>
#include <vector>

#include "text_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/text.hpp"

namespace {

std::vector<std::uint32_t> bytesOf(const std::vector<wb::CaretStop>& s) {
    std::vector<std::uint32_t> out;
    for (const auto& c : s) out.push_back(c.byte);
    return out;
}

float advanceOf(wb::text::FontSystem& fs, std::string_view s) {
    float w = 0;
    for (const auto& g : fs.shapeLine(s, "Inter", 16, 1)) w += g.advance;
    return w;
}

}  // namespace

TEST_CASE("caret stops end at the line's advance") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    const auto s = fs.caretStops("Hello", "Inter", 16, 1);
    REQUIRE(s.size() == 6);
    CHECK(bytesOf(s) == std::vector<std::uint32_t>{0, 1, 2, 3, 4, 5});
    CHECK(s.front().x == 0);
    CHECK(s.back().x == doctest::Approx(advanceOf(fs, "Hello")));
    for (std::size_t i = 1; i < s.size(); ++i) CHECK(s[i].x >= s[i - 1].x);
}

TEST_CASE("interior and trailing spaces advance the caret") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    const float space = advanceOf(fs, " ");
    REQUIRE(space > 0);
    const auto s = fs.caretStops("a b ", "Inter", 16, 1);
    REQUIRE(s.size() == 5);
    CHECK(bytesOf(s) == std::vector<std::uint32_t>{0, 1, 2, 3, 4});
    for (std::size_t i = 1; i < s.size(); ++i) CHECK(s[i].x > s[i - 1].x);
    CHECK(s[2].x - s[1].x == doctest::Approx(space));
    CHECK(s[4].x - s[3].x == doctest::Approx(space));
    CHECK(s.back().x == doctest::Approx(advanceOf(fs, "a b ")));
}

TEST_CASE("a base with a combining mark is one stop") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    const auto s = fs.caretStops("e\xCC\x81x", "Inter", 16, 1);
    CHECK(bytesOf(s) == std::vector<std::uint32_t>{0, 3, 4});
    CHECK(s.back().x == doctest::Approx(advanceOf(fs, "e\xCC\x81x")));
    // A zero-width joiner and a variation selector never get a stop of their own.
    CHECK(bytesOf(fs.caretStops("a\xE2\x80\x8D" "b", "Inter", 16, 1)).size() == 3);  // a, b, end
}

TEST_CASE("a ligature gets one stop per code point, split evenly across its advance") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    REQUIRE(fs.shapeLine("->", "Inter", 16, 1).size() == 1);
    const auto s = fs.caretStops("->", "Inter", 16, 1);
    REQUIRE(bytesOf(s) == std::vector<std::uint32_t>{0, 1, 2});
    CHECK(s[1].x == doctest::Approx(s[2].x / 2));
    CHECK(s[2].x == doctest::Approx(advanceOf(fs, "->")));
}

TEST_CASE("an RTL word starts at its right edge") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    fs.addFont("Inter", wb::test::hebrewFont());
    const std::string_view shalom = "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D";
    const auto s = fs.caretStops(shalom, "Inter", 16, 1);
    REQUIRE(bytesOf(s) == std::vector<std::uint32_t>{0, 2, 4, 6, 8});
    CHECK(s[0].x > s.back().x);
    CHECK(s[0].x == doctest::Approx(advanceOf(fs, shalom)));
    CHECK(s.back().x == doctest::Approx(0));
    for (std::size_t i = 1; i < s.size(); ++i) CHECK(s[i].x < s[i - 1].x);
}

TEST_CASE("caret stops: empty text, invalid UTF-8, bad scale and layout units") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    const auto e = fs.caretStops("", "Inter", 16, 1);
    REQUIRE(e.size() == 1);
    CHECK(e[0].byte == 0);
    CHECK(e[0].x == 0);
    CHECK(bytesOf(fs.caretStops("\xFF" "A", "Inter", 16, 1)) == std::vector<std::uint32_t>{0, 1, 2});
    for (float sc : {0.f, -1.f, std::nanf(""), INFINITY}) {
        const auto bad = fs.caretStops("a\xC3\xA9", "Inter", 16, sc);
        CHECK(bytesOf(bad) == std::vector<std::uint32_t>{0, 1, 3});
        for (const auto& c : bad) CHECK(c.x == 0);
    }
    const auto x1 = fs.caretStops("Hello", "Inter", 16, 1).back().x;
    const auto x2 = fs.caretStops("Hello", "Inter", 16, 2).back().x;
    CHECK(std::fabs(x2 - x1) <= 5.0f / 64);  // HarfBuzz rounds each advance to 1/64 px per size
}

TEST_CASE("variation selectors never get a stop of their own") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    // U+2764 U+FE0F (3 + 3 bytes), then x.
    CHECK(bytesOf(fs.caretStops("\xE2\x9D\xA4\xEF\xB8\x8F" "x", "Inter", 16, 1)) ==
          std::vector<std::uint32_t>{0, 6, 7});
    // U+E0100 (VARIATION SELECTOR-17, 4 bytes) after a.
    CHECK(bytesOf(fs.caretStops("a\xF3\xA0\x84\x80" "b", "Inter", 16, 1)) == std::vector<std::uint32_t>{0, 5, 6});
}

TEST_CASE("emoji modifiers, tags, ZWJ sequences, flag pairs and Hangul jamo get no stop of their own") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    using V = std::vector<std::uint32_t>;
    // U+1F44D U+1F3FD (a skin tone modifier), x.
    CHECK(bytesOf(fs.caretStops("\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD" "x", "Inter", 16, 1)) == V{0, 8, 9});
    // U+1F468 ZWJ U+1F469, x.
    CHECK(bytesOf(fs.caretStops("\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9" "x", "Inter", 16, 1)) ==
          V{0, 11, 12});
    // A letter after a ZWJ still starts its own character (not an emoji sequence).
    CHECK(bytesOf(fs.caretStops("a\xE2\x80\x8D" "b", "Inter", 16, 1)) == V{0, 4, 5});
    // U+1F3F4 and the tags U+E0067 U+E0062 U+E007F (a subdivision flag).
    CHECK(bytesOf(fs.caretStops("\xF0\x9F\x8F\xB4\xF3\xA0\x81\xA7\xF3\xA0\x81\xA2\xF3\xA0\x81\xBF", "Inter", 16,
                                1)) == V{0, 16});
    // Regional indicators pair up: JP US, then a lone third.
    CHECK(bytesOf(fs.caretStops("\xF0\x9F\x87\xAF\xF0\x9F\x87\xB5\xF0\x9F\x87\xBA\xF0\x9F\x87\xB8", "Inter", 16,
                                1)) == V{0, 8, 16});
    CHECK(bytesOf(fs.caretStops("\xF0\x9F\x87\xAF\xF0\x9F\x87\xB5\xF0\x9F\x87\xBA", "Inter", 16, 1)) ==
          V{0, 8, 12});
    // Hangul L V T (U+1100 U+1161 U+11A8) is one character; a vowel jamo after a Latin letter
    // is not joined to it.
    CHECK(bytesOf(fs.caretStops("\xE1\x84\x80\xE1\x85\xA1\xE1\x86\xA8" "x", "Inter", 16, 1)) == V{0, 9, 10});
    CHECK(bytesOf(fs.caretStops("a\xE1\x85\xA1", "Inter", 16, 1)) == V{0, 1, 4});
    // A syllable U+AC00 (LV) followed by a trailing jamo U+11A8.
    CHECK(bytesOf(fs.caretStops("\xEA\xB0\x80\xE1\x86\xA8", "Inter", 16, 1)) == V{0, 6});
}

TEST_CASE("an Indian syllable is one stop") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    using V = std::vector<std::uint32_t>;
    // Devanagari KA, virama, SSA, vowel sign I (3 bytes each), then x.
    CHECK(bytesOf(fs.caretStops("\u0915\u094D\u0937\u093Fx", "Inter", 16, 1)) == V{0, 12, 13});
    // Bengali KA, virama, TA; then a second syllable.
    CHECK(bytesOf(fs.caretStops("\u0995\u09CD\u09A4\u0995", "Inter", 16, 1)) == V{0, 9, 12});
    // A vowel sign that stands beside its letter belongs to it too, and a number sign to its number.
    CHECK(bytesOf(fs.caretStops("\u0915\u093E\u0915", "Inter", 16, 1)) == V{0, 6, 9});
    CHECK(bytesOf(fs.caretStops("\u06001", "Inter", 16, 1)) == V{0, 3});
    // The same stops where nothing can be shaped.
    CHECK(bytesOf(fs.caretStops("\u0915\u094D\u0937\u093Fx", "Inter", 0, 1)) == V{0, 12, 13});
}
