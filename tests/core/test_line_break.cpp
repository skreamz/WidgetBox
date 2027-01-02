#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <doctest/doctest.h>

#include <widgetbox/detail/text_layout.hpp>
#include <widgetbox/detail/unicode_text.hpp>
#include <widgetbox/font.hpp>

#include "unicode_test_file.hpp"
#include "unicode_walk.hpp"

using wb::WordBreaker;
using wb::detail::kLineBreakReach;
using wb::detail::kMaxWordBytes;
using wb::detail::lineBreaks;
using wb::detail::LineBreakState;
using wb::test::utf8;
using Breaks = std::vector<std::uint32_t>;

namespace {

Breaks breaksOf(std::string_view s, const WordBreaker* words = nullptr, bool korean = false) {
    Breaks out;
    LineBreakState state;
    lineBreaks(s, 0, s.size(), state, words, out, korean);
    return out;
}

// The text with a '|' where a line may start.
std::string marked(std::u32string_view text, const WordBreaker* words = nullptr) {
    std::string s = utf8(text);
    const Breaks breaks = breaksOf(s, words);
    for (std::size_t i = breaks.size(); i-- > 0;) s.insert(breaks[i], 1, '|');
    return s;
}

// The same with Korean words kept whole.
std::string markedKorean(std::u32string_view text) {
    std::string s = utf8(text);
    const Breaks breaks = breaksOf(s, nullptr, true);
    for (std::size_t i = breaks.size(); i-- > 0;) s.insert(breaks[i], 1, '|');
    return s;
}

// A dictionary of nothing: a run it is asked about stays whole, as the rules without one say.
const WordBreaker kNoWords = [](std::string_view, Breaks&) {};

// Breaks that depend on the whole run, so that a run cut short shows.
const WordBreaker kHashed = [](std::string_view word, Breaks& breaks) {
    std::uint32_t h = 7;
    for (const char c : word) h = h * 31 + static_cast<unsigned char>(c);
    for (std::uint32_t i = 1; i < word.size(); ++i)
        if (((h >> i % 23) & 1) != 0) breaks.push_back(i);
};

std::string randomText(std::mt19937& rng, std::size_t length) {
    static constexpr std::u32string_view kKinds =
        U"ab1,.-/$%( )[]{}\"'!?\t\u00AB\u00BB\u201C\u201D\u2014\u00A0\u200B\u2060\u0301\u200D\u05D0\u4E00\u3002\u300C"
        U"\u300D\uFF08\u3041\uAC00\u1100\u1161\U0001F1E6\U0001F600\U0001F3FD\U0001FAFF\u1B05\u1B44\u25CC\uFFFC\u2028"
        U"\u0E01\u0E02\u0E40\u0E32\u0E33\u0E48\u1780\u17D2\u1039\u1000";
    std::string s;
    while (s.size() < length) {
        const std::size_t pick = rng() % (kKinds.size() + 1);
        if (pick == kKinds.size()) s += static_cast<char>(static_cast<unsigned char>(rng() % 256));
        else for (std::size_t n = rng() % 8 ? 1 : 1 + rng() % 6; n > 0; --n) wb::test::appendUtf8(s, kKinds[pick]);
    }
    return s;
}

}  // namespace

TEST_CASE("line breaks follow Unicode's LineBreakTest") {
    // The file joins the letters of a run that needs a dictionary, as a dictionary without words does.
    wb::test::forEachTestLine(WB_LINE_BREAK_TEST, 19000, [](std::string_view data) -> std::string {
        std::string text;
        Breaks expected;
        for (std::string_view word; !(word = wb::test::nextWord(data)).empty();) {
            if (word == "\xC3\xB7") expected.push_back(static_cast<std::uint32_t>(text.size()));
            else if (word != "\xC3\x97") wb::test::appendUtf8(text, wb::test::number(word, 16));
        }
        // The end is no place for a line to start.
        if (!expected.empty() && expected.back() == text.size()) expected.pop_back();
        const Breaks got = breaksOf(text, &kNoWords);
        if (got == expected) return {};
        std::string wrong = "breaks at bytes";
        for (const std::uint32_t b : got) wrong += " " + std::to_string(b);
        return wrong;
    });
}

TEST_CASE("line breaks of everyday text") {
    CHECK(marked(U"a well-known word") == "a |well-|known |word");
    CHECK(marked(U"1,234.50 $5 word's 10%") == "1,234.50 |$5 |word's |10%");
    CHECK(marked(U"and/or yes\u2014no") == utf8(U"and/|or |yes|\u2014|no"));
    CHECK(marked(U"a\u00A0b") == utf8(U"a\u00A0b"));
    CHECK(marked(U"\u4E00\u4E8C\u3002\u300C\u4E09\u300D") == utf8(U"\u4E00|\u4E8C\u3002|\u300C\u4E09\u300D"));
    CHECK(marked(U"a  b") == "a  |b");
    CHECK(marked(U"a\nb") == "a\n|b");
    CHECK(marked(U"") == "");
    CHECK(marked(U" ") == " ");
}

TEST_CASE("a line resumed in pieces breaks alike") {
    std::mt19937 rng(14);
    for (int round = 0; round < 1500; ++round) {
        const bool longRun = round % 100 == 0;
        std::string s = randomText(rng, longRun ? 200 : rng() % 60);
        // A run that the word breaker gets in parts.
        if (longRun)
            for (int i = 0; i < 1500; ++i)
                wb::test::appendUtf8(s, rng() % 5 ? static_cast<char32_t>(0x0E01 + rng() % 40) : 0x0E48);
        for (const WordBreaker* words : {static_cast<const WordBreaker*>(nullptr), &kHashed}) {
            const Breaks whole = breaksOf(s, words);
            Breaks pieces;
            LineBreakState state;
            for (std::size_t from = 0; from < s.size();) {
                // Any byte, inside a character too.
                const std::size_t to = std::min<std::size_t>(s.size(), from + rng() % (longRun ? 900 : 9));
                lineBreaks(s, from, to, state, words, pieces);
                from = to;
            }
            INFO("round " << round);
            REQUIRE(pieces == whole);
            LineBreakState once;
            Breaks again;
            lineBreaks(s, 0, s.size(), once, words, again);
            REQUIRE(once == state);
        }
    }
}

TEST_CASE("line breaks read no further than they say") {
    std::mt19937 rng(15);
    for (int round = 0; round < 400; ++round) {
        std::string s = randomText(rng, rng() % 20);
        // Piles of marks, and runs for the word breaker, around the reach.
        const bool pile = round % 2 == 0;
        const std::size_t reach = pile ? kLineBreakReach : kMaxWordBytes;
        // A closing quote after a space, asked about at the quote: the end of the text and a letter
        // after the marks give it different answers.
        const bool closing = round % 4 == 0;
        if (closing) s += ' ';
        const char32_t base = closing ? U"\u00BB\u201D"[rng() % 2]
                              : pile  ? U"\u00BB\u201C(,\u1B05"[rng() % 5]
                                      : U'\u0E01';
        const std::size_t to = s.size() + (closing ? 0 : rng() % 3);
        wb::test::appendUtf8(s, base);
        while (s.size() < to + reach + 8)
            wb::test::appendUtf8(s, pile ? 0x0301 : static_cast<char32_t>(0x0E01 + rng() % 40));
        s += "1 a";
        const WordBreaker* words = pile ? nullptr : &kHashed;
        Breaks full, cut, ended;
        LineBreakState a, b, c;
        lineBreaks(s, 0, to, a, words, full);
        std::string other = s.substr(0, to + reach);
        lineBreaks(other, 0, to, c, words, ended);
        // Anything may follow, a character's other half too.
        for (int i = 0; i < 9; ++i) other += static_cast<char>(static_cast<unsigned char>(rng() % 256));
        lineBreaks(other, 0, to, b, words, cut);
        INFO("round " << round);
        REQUIRE(full == cut);
        REQUIRE(a == b);
        // Nothing may follow either.
        REQUIRE(full == ended);
        REQUIRE(a == c);
    }
}

TEST_CASE("equal line break states mean equal breaks after them") {
    // The same text after two different beginnings that leave the same state.
    const std::string rest = utf8(U" 12) \u0E01\u0E02\u0E03 x");
    const std::string one = utf8(U"some words, then a"), two = utf8(U"\u4E00 b");
    LineBreakState a, b;
    Breaks out;
    lineBreaks(one + rest, 0, one.size(), a, &kHashed, out);
    lineBreaks(two + rest, 0, two.size(), b, &kHashed, out);
    CHECK(a == b);
    CHECK(a != LineBreakState{});
    Breaks afterOne, afterTwo;
    lineBreaks(one + rest, one.size(), one.size() + rest.size(), a, &kHashed, afterOne);
    lineBreaks(two + rest, two.size(), two.size() + rest.size(), b, &kHashed, afterTwo);
    for (std::uint32_t& at : afterTwo) at += static_cast<std::uint32_t>(one.size() - two.size());
    CHECK(afterOne == afterTwo);
    // Another letter early in a run changes what the breaker is given, so the states differ too.
    const std::string x = utf8(U"\u0E01\u0E02\u0E03"), y = utf8(U"\u0E04\u0E02\u0E03");
    LineBreakState c, d, e;
    lineBreaks(x, 0, 6, c, &kHashed, out);
    lineBreaks(y, 0, 6, d, &kHashed, out);
    CHECK(c != d);
    // Without a breaker they do not matter.
    lineBreaks(x, 0, 6, d = {}, nullptr, out);
    lineBreaks(y, 0, 6, e, nullptr, out);
    CHECK(d == e);
}

TEST_CASE("Thai breaks where the app says") {
    const std::u32string_view text = U"a \u0E01\u0E34\u0E19\u0E02\u0E49\u0E32\u0E27 b";
    const std::string run = utf8(U"\u0E01\u0E34\u0E19\u0E02\u0E49\u0E32\u0E27");
    std::vector<std::string> asked;
    Breaks answer{6, 9};
    const WordBreaker words = [&](std::string_view word, Breaks& breaks) {
        CHECK(breaks.empty());
        asked.emplace_back(word);
        breaks = answer;
    };
    CHECK(marked(text, &words) == utf8(U"a |\u0E01\u0E34|\u0E19|\u0E02\u0E49\u0E32\u0E27 |b"));
    REQUIRE(asked.size() == 1);
    CHECK(asked[0] == run);
    // At the ends and outside, inside a code point, before a mark, and out of order: dropped.
    answer = {0, 1, 3, 9, 6, 9, 12, 21, 22, 4000000000u};
    CHECK(marked(text, &words) == utf8(U"a |\u0E01\u0E34\u0E19|\u0E02\u0E49\u0E32\u0E27 |b"));
    // SARA AM belongs to the character before it, though it is a letter to the line rules.
    answer = {3};
    CHECK(marked(U"\u0E01\u0E33", &words) == utf8(U"\u0E01\u0E33"));
    // Other text is none of its business.
    asked.clear();
    marked(U"plain \u4E00\u4E8C \u05D0 12", &words);
    CHECK(asked.empty());
}

TEST_CASE("Thai without a word breaker breaks between characters") {
    const std::u32string_view text = U"\u0E01\u0E34\u0E19\u0E02\u0E49\u0E32\u0E27";
    CHECK(marked(text) == utf8(U"\u0E01\u0E34|\u0E19|\u0E02\u0E49\u0E32|\u0E27"));
    const WordBreaker none;
    CHECK(marked(text, &none) == marked(text));
    // SARA E is written before its consonant, SARA AM and MAIYAMOK after.
    CHECK(marked(U"\u0E01\u0E40\u0E01\u0E33\u0E46\u0E01") == utf8(U"\u0E01|\u0E40\u0E01\u0E33\u0E46|\u0E01"));
    // Khmer COENG and the Burmese VIRAMA stack the next letter under this one.
    CHECK(marked(U"\u1780\u17D2\u1780\u1780") == utf8(U"\u1780\u17D2\u1780|\u1780"));
    CHECK(marked(U"\u1000\u1039\u1000\u1000") == utf8(U"\u1000\u1039\u1000|\u1000"));
    // With letters of other scripts and digits the rules are the usual ones.
    CHECK(marked(U"a\u0E01") == utf8(U"a\u0E01"));
    // Never inside a character.
    std::mt19937 rng(16);
    for (int round = 0; round < 2000; ++round) {
        std::string s;
        for (int i = 0; i < 8; ++i) {
            static constexpr char32_t kBlocks[] = {0x0E01, 0x0E81, 0x1000, 0x1780, 0x1A20, 0xAA80};
            wb::test::appendUtf8(s, static_cast<char32_t>(kBlocks[rng() % 6] + rng() % 0x50));
        }
        for (const std::uint32_t b : breaksOf(s)) {
            INFO("round " << round << ", byte " << b);
            REQUIRE(wb::detail::graphemeBoundary(s, b));
        }
    }
}

TEST_CASE("a Thai word breaker that throws changes nothing") {
    const std::string s = utf8(U"ab cd \u0E01\u0E02");
    const WordBreaker words = [](std::string_view, Breaks&) { throw std::runtime_error("no"); };
    Breaks out{77};
    LineBreakState state;
    CHECK_THROWS_AS(lineBreaks(s, 0, s.size(), state, &words, out), std::runtime_error);
    CHECK(out == Breaks{77});
    CHECK(state == LineBreakState{});
    lineBreaks(s, 0, s.size(), state, nullptr, out);
    CHECK(out == Breaks{77, 3, 6, 9});
}

TEST_CASE("line breaks of hostile text stay linear") {
    constexpr std::size_t kSize = std::size_t{1} << 20;
    std::size_t given = 0;
    const WordBreaker words = [&](std::string_view word, Breaks&) {
        CHECK(word.size() <= kMaxWordBytes);
        given += word.size();
    };
    for (const std::string& unit :
         {utf8(U"\u0301"), utf8(U"\u00BB"), utf8(U"\u201C\u0301"), std::string("$("), std::string("$(,"), utf8(U"\u1B05"),
          utf8(U"\U0001F1E6"), utf8(U"\u0E01"), utf8(U"\u0E48"), utf8(U"\u200D"), std::string(" "), std::string("\xF0\x9F"),
          std::string("\xBF")}) {
        // A pile of marks after every start.
        for (const bool pile : {false, true}) {
            std::string s;
            while (s.size() < kSize) {
                s += unit;
                for (int i = 0; pile && i < 400; ++i) s += "\xCC\x81";
            }
            for (const std::size_t piece : {s.size(), std::size_t{2048}}) {
                wb::detail::unicodeSteps() = 0;
                given = 0;
                Breaks out;
                LineBreakState state;
                for (std::size_t from = 0; from < s.size(); from += piece)
                    lineBreaks(s, from, from + piece, state, &words, out);
                INFO("unit of " << unit.size() << " bytes, pile " << pile << ", pieces of " << piece);
                CHECK(wb::detail::unicodeSteps() >= s.size() / 4);
                CHECK(wb::detail::unicodeSteps() <= 5 * s.size());
                CHECK(given <= 3 * s.size());
            }
        }
    }
}

TEST_CASE("plain ASCII words break as other letters do") {
    // The letters of ASCII take a short way; U+00E9, of the same class, does not.
    std::mt19937 rng(5);
    constexpr std::string_view kAscii = "aZbY  xw  .,-/$%()[]{}\"'!?:;19\t";
    for (int n = 0; n < 3000; ++n) {
        std::string ascii, other;
        std::vector<std::uint32_t> at;  // each character's byte in `other`
        for (std::size_t k = rng() % 40; k > 0; --k) {
            const char c = kAscii[rng() % kAscii.size()];
            at.push_back(static_cast<std::uint32_t>(other.size()));
            ascii += c;
            const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
            if (letter) other += "\u00E9";
            else other += c;
        }
        CAPTURE(ascii);
        // In two calls, so that the short way starts and ends anywhere.
        const std::size_t cut = ascii.empty() ? 0 : rng() % ascii.size();
        LineBreakState state;
        Breaks got;
        lineBreaks(ascii, 0, cut, state, nullptr, got);
        lineBreaks(ascii, cut, ascii.size(), state, nullptr, got);
        for (std::uint32_t& b : got) b = at[b];
        CHECK(got == breaksOf(other));
    }
}

TEST_CASE("the neighbours of a place tell most characters apart") {
    std::mt19937 rng(6);
    for (int n = 0; n < 3000; ++n) {
        const std::string s = randomText(rng, 40);
        CAPTURE(s);
        for (std::size_t i = 1; i < s.size(); ++i) {
            if ((static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) continue;
            const int b = wb::detail::boundaryByNeighbours(s, i);
            if (b >= 0) CHECK((b == 1) == wb::detail::graphemeBoundary(s, i));
        }
    }
    CHECK(wb::detail::boundaryByNeighbours("\u4E2D\u6587", 3) == 1);
    CHECK(wb::detail::boundaryByNeighbours("\u0E01\u0E48", 3) == 0);
}

TEST_CASE("Korean words stay whole") {
    CHECK(marked(U"\uD55C\uAD6D\uC5B4 \uBB38\uC7A5") == utf8(U"\uD55C|\uAD6D|\uC5B4 |\uBB38|\uC7A5"));
    CHECK(markedKorean(U"\uD55C\uAD6D\uC5B4 \uBB38\uC7A5") == utf8(U"\uD55C\uAD6D\uC5B4 |\uBB38\uC7A5"));
    // Syllables spelt with combining Jamo, one after the other and beside whole ones, and a tone mark.
    CHECK(marked(U"\u1112\u1161\u11AB\u1100\u116E\u11A8") == utf8(U"\u1112\u1161\u11AB|\u1100\u116E\u11A8"));
    CHECK(markedKorean(U"\u1112\u1161\u11AB\u1100\u116E\u11A8 \u1100\u1161\uAD6D\u302E\uAC00") ==
          utf8(U"\u1112\u1161\u11AB\u1100\u116E\u11A8 |\u1100\u1161\uAD6D\u302E\uAC00"));
    // The Jamo that stand alone, and the halfwidth ones, are Korean letters too.
    CHECK(marked(U"\uD558\u314B\u314B") == utf8(U"\uD558|\u314B|\u314B"));
    CHECK(markedKorean(U"\uD558\u314B\u314B \uFFA1\uFFC2") == utf8(U"\uD558\u314B\u314B |\uFFA1\uFFC2"));
    // Signs allow what they do between Latin letters.
    CHECK(markedKorean(U"\uC608/\uC544\uB2C8\uC624\u2014\uB05D. \uC11C\uC6B8-\uBD80\uC0B0") ==
          utf8(U"\uC608/|\uC544\uB2C8\uC624|\u2014|\uB05D. |\uC11C\uC6B8-|\uBD80\uC0B0"));
}

TEST_CASE("a particle stays with a Latin word and a number") {
    CHECK(marked(U"API\uB97C 3\uC6D4") == utf8(U"API|\uB97C |3|\uC6D4"));
    CHECK(markedKorean(U"API\uB97C 3\uC6D4 \uC81C2\uC7A5 50%\uB294") ==
          utf8(U"API\uB97C |3\uC6D4 |\uC81C2\uC7A5 |50%\uB294"));
    // After a closing bracket or quote.
    CHECK(markedKorean(U"\uC11C\uC6B8(Seoul)\uC740 \u201C\uB124\u201D\uB77C\uACE0 \"\uB124\"\uB77C\uACE0") ==
          utf8(U"\uC11C\uC6B8(Seoul)\uC740 |\u201C\uB124\u201D\uB77C\uACE0 |\"\uB124\"\uB77C\uACE0"));
}

TEST_CASE("Korean beside Chinese and Japanese") {
    CHECK(markedKorean(U"\u6F22\u5B57\uB294 \u3072\u3089\u304C\u306A\u3068\uD55C\uAE00\u3002\u30AB\u30FC\u30C9") ==
          utf8(U"\u6F22|\u5B57|\uB294 |\u3072|\u3089|\u304C|\u306A|\u3068|\uD55C\uAE00\u3002|\u30AB\u30FC|\u30C9"));
    // Without a Korean letter nothing changes.
    std::mt19937 rng(82);
    for (int round = 0; round < 3000; ++round) {
        std::string s;
        for (std::size_t k = rng() % 30; k > 0; --k) {
            static constexpr std::u32string_view kOther =
                U"ab1 .,-/$%()\"'!?\u201C\u201D\u2014\u4E00\u3002\u300C\u300D\uFF08\u3041\u30FC\uFF76\u0E01\U0001F600"
                U"\u05D0\u0301\u200D\u3130\u318F";
            wb::test::appendUtf8(s, kOther[rng() % kOther.size()]);
        }
        CAPTURE(s);
        REQUIRE(breaksOf(s, nullptr, true) == breaksOf(s));
    }
}

TEST_CASE("with Korean words kept whole a Korean letter breaks as a Latin one, in pieces too") {
    std::mt19937 rng(83);
    static constexpr std::u32string_view kLetters = U"\uD55C\uAC00\u1112\u1161\u11AB\uA960\uD7B0\u314B\uFFA1";
    static constexpr std::u32string_view kRest =
        U"ab19  .,-/$%()[]{}\"'!?:;\u00AB\u00BB\u201C\u201D\u2014\u00A0\u200B\u0301\u200D\u4E00\u3002\u300C\u300D"
        U"\uFF08\u3041\u05D0\U0001F1E6\U0001F600\uFFFC";
    for (int round = 0; round < 5000; ++round) {
        std::string korean, latin;
        std::vector<std::uint32_t> at;  // each byte of `korean` in `latin`
        const auto add = [&](char32_t k, char32_t l) {
            const std::size_t from = korean.size(), to = latin.size();
            wb::test::appendUtf8(korean, k);
            wb::test::appendUtf8(latin, l);
            at.resize(korean.size(), 0);
            at[from] = static_cast<std::uint32_t>(to);
        };
        for (std::size_t k = rng() % 50; k > 0; --k) {
            if (rng() % 2 != 0) {
                add(kLetters[rng() % kLetters.size()], U'\u00E9');
            } else {
                const char32_t c = kRest[rng() % kRest.size()];
                add(c, c);
            }
        }
        CAPTURE(korean);
        Breaks got;
        LineBreakState state;
        for (std::size_t from = 0; from < korean.size();) {
            const std::size_t to = std::min<std::size_t>(korean.size(), from + 1 + rng() % 9);
            lineBreaks(korean, from, to, state, nullptr, got, true);
            from = to;
        }
        REQUIRE(got == breaksOf(korean, nullptr, true));
        for (std::uint32_t& b : got) b = at[b];
        REQUIRE(got == breaksOf(latin));
    }
}

TEST_CASE("keepLeftToRight's marks leave the breaks of sums and numbers as they are") {
    // The breaks as the number of characters before them, without the marks.
    const auto places = [](const std::string& s) {
        Breaks out;
        for (const std::uint32_t b : breaksOf(s)) {
            std::uint32_t n = 0;
            for (std::size_t i = 0; i < b;) {
                const char32_t cp = wb::detail::decodeUtf8(s, i);
                n += cp != 0x2066 && cp != 0x2069;
            }
            out.push_back(n);
        }
        return out;
    };
    for (const char* piece : {"+2", "-5", "3 - 1 = 2", "2 : 1", "(4 + 5) * 6", "+972 (3) 555-0123", "$7.50", "12%", "a-b c"})
        for (const char* before : {"", "\u05D0\u05D1 ", "\u0627\u0644", "("})
            for (const char* after : {"", " \u05D2", "\u062A", ")", "."}) {
                CAPTURE(piece);
                CAPTURE(before);
                CAPTURE(after);
                CHECK(places(std::string(before) + wb::keepLeftToRight(piece) + after) ==
                      places(std::string(before) + piece + after));
            }
}
