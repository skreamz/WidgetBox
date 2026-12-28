#include <cstddef>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#include <doctest/doctest.h>

#include <widgetbox/detail/unicode_text.hpp>

#include "unicode_test_file.hpp"
#include "unicode_walk.hpp"

using wb::detail::EmojiKind;
using wb::detail::emojiKind;
using wb::detail::graphemeBoundary;
using wb::detail::nextGrapheme;
using wb::test::utf8;

namespace {

// Every byte where nextGrapheme stops, 0 and the end included.
std::vector<std::size_t> starts(std::string_view s) {
    std::vector<std::size_t> out{0};
    while (out.back() < s.size()) out.push_back(nextGrapheme(s, out.back()));
    return out;
}

// What graphemeBoundary says of every byte.
std::vector<std::size_t> boundaries(std::string_view s) {
    std::vector<std::size_t> out;
    for (std::size_t i = 0; i <= s.size(); ++i)
        if (graphemeBoundary(s, i)) out.push_back(i);
    return out;
}

}  // namespace

TEST_CASE("characters follow Unicode's GraphemeBreakTest") {
    wb::test::forEachTestLine(WB_GRAPHEME_BREAK_TEST, 700, [](std::string_view data) -> std::string {
        std::string text;
        std::vector<std::size_t> expected;
        for (std::string_view word; !(word = wb::test::nextWord(data)).empty();) {
            if (word == "\xC3\xB7") expected.push_back(text.size());
            else if (word != "\xC3\x97") wb::test::appendUtf8(text, wb::test::number(word, 16));
        }
        if (starts(text) != expected) return "nextGrapheme differs";
        if (boundaries(text) != expected) return "graphemeBoundary differs";
        return {};
    });
}

TEST_CASE("characters are the same walked forwards and asked for") {
    const std::u32string_view kinds = U"a\u0301\u200D\r\n\x01 \U0001F1E6\U0001F1E7\U0001F600\U0001F3FD\uFE0F\u0915\u094D"
                                      U"\u093C\u0937\u1100\u1161\u11A8\uAC00\uAC01\u0600\u0903\u0E33";
    std::mt19937 rng(11);
    for (int round = 0; round < 3000; ++round) {
        std::string s;
        for (std::size_t n = rng() % 12; n > 0; --n) {
            if (rng() % 12 == 0) s += static_cast<char>(static_cast<unsigned char>(rng() % 256));
            else wb::test::appendUtf8(s, kinds[rng() % kinds.size()]);
        }
        INFO("round " << round);
        if (!s.empty()) REQUIRE(starts(s) == boundaries(s));
    }
}

TEST_CASE("characters at the ends and past them") {
    CHECK(nextGrapheme("", 0) == 0);
    CHECK(nextGrapheme("ab", 1) == 2);
    CHECK(nextGrapheme("ab", 9) == 2);
    CHECK(graphemeBoundary("", 0));
    CHECK(graphemeBoundary("ab", 2));
    CHECK(graphemeBoundary("ab", 9));
    CHECK_FALSE(graphemeBoundary("\xC3\xA9", 1));
    // Invalid bytes are characters of their own.
    CHECK(starts("\xC3\x28\xA9\xF0\x9F") == std::vector<std::size_t>{0, 1, 2, 3, 4, 5});
    CHECK(boundaries("\xC3\x28\xA9\xF0\x9F") == std::vector<std::size_t>{0, 1, 2, 3, 4, 5});
}

TEST_CASE("characters that are emoji by default") {
    CHECK(emojiKind(U'a') == EmojiKind::None);
    CHECK(emojiKind(0x4E00) == EmojiKind::None);
    CHECK(emojiKind(U'7') == EmojiKind::Text);
    CHECK(emojiKind(U'#') == EmojiKind::Text);
    CHECK(emojiKind(0xA9) == EmojiKind::Text);
    CHECK(emojiKind(0x2764) == EmojiKind::Text);
    CHECK(emojiKind(0x1F600) == EmojiKind::Emoji);
    CHECK(emojiKind(0x231A) == EmojiKind::Emoji);
    CHECK(emojiKind(0x1F1E6) == EmojiKind::Emoji);
    CHECK(emojiKind(0x1F3FD) == EmojiKind::Emoji);
    CHECK(emojiKind(0x10FFFF) == EmojiKind::None);
    CHECK(emojiKind(0x110000) == EmojiKind::None);
    CHECK(emojiKind(0xFFFFFFFF) == EmojiKind::None);
}

TEST_CASE("characters of hostile text stay linear") {
    constexpr std::size_t kSize = std::size_t{1} << 20;
    for (const std::string& unit : {utf8(U"\u0301"), utf8(U"\U0001F1E6"), utf8(U"\u200D"), utf8(U"\U0001F468\u200D"),
                                    utf8(U"\u0915\u094D"), utf8(U"\u0600"), utf8(U"\u1100"), std::string("\xE0")}) {
        std::string s;
        while (s.size() < kSize) s += unit;
        wb::detail::unicodeSteps() = 0;
        std::size_t clusters = 0;
        for (std::size_t i = 0; i < s.size(); i = nextGrapheme(s, i)) ++clusters;
        INFO("unit of " << unit.size() << " bytes, " << clusters << " characters");
        CHECK(wb::detail::unicodeSteps() >= s.size() / 4);
        CHECK(wb::detail::unicodeSteps() <= 2 * s.size());
        // One question costs at most one pass.
        wb::detail::unicodeSteps() = 0;
        graphemeBoundary(s, s.size() / unit.size() / 2 * unit.size());
        CHECK(wb::detail::unicodeSteps() <= s.size());
    }
}
