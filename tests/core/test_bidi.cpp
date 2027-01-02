#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#include <doctest/doctest.h>

#include <widgetbox/detail/text_layout.hpp>
#include <widgetbox/detail/unicode_text.hpp>
#include <widgetbox/font.hpp>

#include "unicode_tables.hpp"
#include "unicode_test_file.hpp"
#include "unicode_walk.hpp"

using wb::TextDirection;
using wb::detail::BidiParagraph;
using wb::detail::BidiRun;
using wb::detail::needsBidi;
using wb::detail::resolveBidi;
using wb::detail::visualRuns;
using wb::test::utf8;

namespace {

constexpr int kRemoved = -1;

// A test's answer: a level per character (kRemoved for one that rule X9 removes) and the characters
// left to right, without the removed ones.
struct Answer {
    std::vector<int> levels;
    std::vector<int> order;
    bool operator==(const Answer&) const = default;
};

std::string shown(const std::vector<int>& numbers) {
    std::string s;
    for (const int n : numbers) s += n == kRemoved ? " x" : " " + std::to_string(n);
    return s;
}

// What the library says of the text as one line. `expected` tells which characters are removed: Unicode
// gives those no level.
Answer answerFor(std::string_view text, const BidiParagraph& p, const std::vector<int>& expected) {
    Answer a;
    a.levels.assign(expected.size(), -2);
    std::vector<int> characterAt(text.size(), -1);
    int count = 0;
    for (std::size_t i = 0; i < text.size(); ++count) {
        characterAt[i] = count;
        wb::detail::decodeUtf8(text, i);
    }
    if (count != static_cast<int>(expected.size())) return a;
    const std::vector<BidiRun> runs = visualRuns(p, text, 0, static_cast<std::uint32_t>(text.size()));
    for (const BidiRun& r : runs) {
        const std::size_t first = a.order.size();
        for (std::uint32_t b = r.begin; b < r.end; ++b) {
            const int c = characterAt[b];
            if (c < 0) continue;
            const bool removed = expected[static_cast<std::size_t>(c)] == kRemoved;
            a.levels[static_cast<std::size_t>(c)] = removed ? kRemoved : r.level;
            if (!removed) a.order.push_back(c);
        }
        if (r.level & 1) std::reverse(a.order.begin() + static_cast<std::ptrdiff_t>(first), a.order.end());
    }
    return a;
}

std::string compare(const Answer& got, const Answer& expected) {
    if (got == expected) return {};
    return "levels" + shown(got.levels) + ", order" + shown(got.order) + ", expected levels" + shown(expected.levels) +
           ", order" + shown(expected.order);
}

std::vector<int> numbers(std::string_view list) {
    std::vector<int> out;
    for (std::string_view word; !(word = wb::test::nextWord(list)).empty();)
        out.push_back(word == "x" ? kRemoved : static_cast<int>(wb::test::number(word, 10)));
    return out;
}

// A character of a class that BidiTest names.
char32_t characterOf(std::string_view name) {
    struct Sample {
        std::string_view name;
        char32_t cp;
    };
    static constexpr Sample kSamples[] = {
        {"L", U'a'},      {"R", 0x05D0},    {"AL", 0x0627},  {"EN", U'1'},    {"ES", U'+'},   {"ET", U'#'},
        {"AN", 0x0661},   {"CS", U','},     {"NSM", 0x0300}, {"BN", 0x00AD},  {"B", 0x2029},  {"S", U'\t'},
        {"WS", U' '},     {"ON", U'!'},     {"LRE", 0x202A}, {"RLE", 0x202B}, {"PDF", 0x202C}, {"LRO", 0x202D},
        {"RLO", 0x202E},  {"LRI", 0x2066},  {"RLI", 0x2067}, {"FSI", 0x2068}, {"PDI", 0x2069}};
    for (const Sample& s : kSamples)
        if (s.name == name) return s.cp;
    FAIL_CHECK("unknown class " << name);
    return U'?';
}

// The runs of the whole text as one line, as "begin-end:level".
std::string runsOf(std::string_view text, TextDirection base = TextDirection::Auto, bool obey = true) {
    const BidiParagraph p = resolveBidi(text, base, obey);
    std::string s;
    for (const BidiRun& r : visualRuns(p, text, 0, static_cast<std::uint32_t>(text.size())))
        s += (s.empty() ? "" : " ") + std::to_string(r.begin) + "-" + std::to_string(r.end) + ":" + std::to_string(r.level);
    return s;
}

}  // namespace

TEST_CASE("direction follows Unicode's BidiTest") {
    Answer expected;
    std::size_t cases = 0;
    wb::test::forEachTestLine(WB_BIDI_TEST, 490000, [&](std::string_view data) -> std::string {
        if (data[0] == '@') {
            const std::string_view name = wb::test::nextWord(data);
            if (name == "@Levels:") expected.levels = numbers(data);
            else if (name == "@Reorder:") expected.order = numbers(data);
            return {};
        }
        const std::size_t semicolon = data.find(';');
        if (semicolon == std::string_view::npos) return "no directions";
        std::string text;
        std::string_view classes = data.substr(0, semicolon);
        for (std::string_view name; !(name = wb::test::nextWord(classes)).empty();)
            wb::test::appendUtf8(text, characterOf(name));
        std::string_view rest = data.substr(semicolon + 1);
        const std::uint32_t directions = wb::test::number(wb::test::nextWord(rest), 16);
        std::string wrong;
        constexpr TextDirection kBases[] = {TextDirection::Auto, TextDirection::LeftToRight, TextDirection::RightToLeft};
        for (std::uint32_t i = 0; i < 3; ++i) {
            if ((directions >> i & 1) == 0) continue;
            ++cases;
            wrong += compare(answerFor(text, resolveBidi(text, kBases[i]), expected.levels), expected);
        }
        return wrong;
    });
    CHECK(cases >= 770000);
}

TEST_CASE("direction follows Unicode's BidiCharacterTest") {
    wb::test::forEachTestLine(WB_BIDI_CHARACTER_TEST, 91000, [](std::string_view data) -> std::string {
        std::string_view fields[5];
        for (std::string_view& f : fields) {
            const std::size_t end = std::min(data.find(';'), data.size());
            f = data.substr(0, end);
            data.remove_prefix(std::min(end + 1, data.size()));
        }
        std::string text;
        for (std::string_view word; !(word = wb::test::nextWord(fields[0])).empty();)
            wb::test::appendUtf8(text, wb::test::number(word, 16));
        const TextDirection base = fields[1] == "0"   ? TextDirection::LeftToRight
                                   : fields[1] == "1" ? TextDirection::RightToLeft
                                                      : TextDirection::Auto;
        const BidiParagraph p = resolveBidi(text, base);
        if (std::to_string(p.base) != fields[2]) return "paragraph level " + std::to_string(p.base);
        const Answer expected{numbers(fields[3]), numbers(fields[4])};
        return compare(answerFor(text, p, expected.levels), expected);
    });
}

TEST_CASE("plain text needs no bidi") {
    CHECK_FALSE(needsBidi(""));
    CHECK_FALSE(needsBidi("plain ASCII, with 12 numbers (and brackets)\t\n"));
    CHECK_FALSE(needsBidi(utf8(U"\u00E9\u00FC\u00DF \u0159\u017E \u0393\u03B1 \u0416")));
    CHECK_FALSE(needsBidi(utf8(U"\u4E00\u4E8C\u3002\u300C\u3042\u300D\uAC00\uFF01")));
    CHECK_FALSE(needsBidi(utf8(U"\U0001F600\U0001F468\u200D\U0001F469\uFE0F \u2014 \u20AC")));
    CHECK_FALSE(needsBidi("\xFF\xD7\xE2\x80"));  // invalid bytes
    CHECK(needsBidi(utf8(U"plain and \u05D0")));
    CHECK(needsBidi(utf8(U"\u0627")));
    CHECK(needsBidi(utf8(U"\u0661 \u0662")));  // Arabic numbers read right to left one after another
    CHECK(needsBidi(utf8(U"\U00010900")));
    for (const char32_t mark : {U'\u061C', U'\u200E', U'\u200F', U'\u202A', U'\u202B', U'\u202C', U'\u202D', U'\u202E',
                                U'\u2066', U'\u2067', U'\u2068', U'\u2069'})
        CHECK(needsBidi(utf8(std::u32string{U'a', mark, U'b'})));
    // Every code point against the table: the quick test of the first byte skips none.
    int marks = 0, wrong = 0;
    std::string s;
    for (char32_t cp = 0; cp <= 0x10FFFF; ++cp) {
        if (cp >= 0xD800 && cp <= 0xDFFF) continue;
        s.clear();
        wb::test::appendUtf8(s, cp);
        const auto c = wb::detail::unicode::bidiClass(wb::detail::unicode::bidiEntry(cp));
        using enum wb::detail::unicode::BidiClass;
        const bool control = wb::detail::isBidiControl(cp);
        marks += control;
        if (needsBidi(s) != (c == R || c == AL || c == AN || control)) ++wrong;
    }
    CHECK(marks == 12);
    CHECK(wrong == 0);
}

TEST_CASE("direction of everyday lines") {
    CHECK(runsOf("") == "");
    CHECK(runsOf("abc") == "0-3:0");
    CHECK(runsOf("abc", TextDirection::RightToLeft) == "0-3:2");
    // Hebrew, a space and a number: the number stands left of the word and reads left to right.
    const std::string word = utf8(U"\u05D0\u05D1");
    CHECK(runsOf(word + " 12") == "5-7:2 0-5:1");
    CHECK(runsOf("ab " + word + " cd") == "0-3:0 3-7:1 7-10:0");
    CHECK(runsOf(word + " ab") == "5-7:2 0-5:1");
    CHECK(runsOf(word + " ab", TextDirection::LeftToRight) == "0-4:1 4-7:0");
    // A bracket pair goes with what it holds.
    CHECK(runsOf("a (" + word + ") b") == "0-3:0 3-7:1 7-10:0");
    // Without a letter that has a direction, left to right.
    CHECK(runsOf("12 !") == "0-4:0");
    CHECK(resolveBidi("", TextDirection::RightToLeft).base == 1);
    CHECK(resolveBidi("", TextDirection::RightToLeft).runs.empty());
}

TEST_CASE("direction marks can be ignored") {
    // RLO reverses the letters after it, unless the marks are only shown.
    const std::string s = utf8(U"ab\u202Ecd\u202C");
    // (An invisible mark has the level of the character before it.)
    CHECK(runsOf(s) == "0-5:0 5-7:1 7-10:0");
    CHECK(runsOf(s, TextDirection::Auto, false) == "0-10:0");
    // A letter keeps its own direction, and a mark is no letter that sets the paragraph's.
    CHECK(runsOf(utf8(U"a\u2067\u05D0\u05D1"), TextDirection::LeftToRight, false) == "0-4:0 4-8:1");
    CHECK(resolveBidi(utf8(U"\u200Fa"), TextDirection::Auto).base == 1);
    CHECK(resolveBidi(utf8(U"\u200Fa"), TextDirection::Auto, false).base == 0);
    // At a line's end an obeyed isolate is a blank, a shown one is not.
    const std::string end = utf8(U"\u05D0\u2067\u05D0");
    for (const bool obey : {true, false}) {
        const BidiParagraph p = resolveBidi(end, TextDirection::LeftToRight, obey);
        const std::vector<BidiRun> line = visualRuns(p, end, 0, 5);
        CHECK(line == (obey ? std::vector<BidiRun>{{0, 2, 1}, {2, 5, 0}} : std::vector<BidiRun>{{0, 5, 1}}));
    }
}

TEST_CASE("direction after a separator inside a paragraph") {
    // It ends an open override, and the text after it keeps the paragraph's direction.
    const std::string s = utf8(U"a\u202Eb\u2029c");
    CHECK(runsOf(s) == "0-4:0 4-5:1 5-9:0");
    const std::string t = utf8(U"\u05D0\u2029a");
    const BidiParagraph p = resolveBidi(t, TextDirection::Auto);
    CHECK(p.base == 1);
    CHECK(p.runs == std::vector<BidiRun>{{0, 5, 1}, {5, 6, 2}});
}

TEST_CASE("direction of a wrapped line") {
    // Two Hebrew words, wrapped between them: the space goes to the paragraph's end on each line.
    const std::string s = "ab " + utf8(U"\u05D0\u05D1 \u05D2\u05D3");
    const BidiParagraph p = resolveBidi(s, TextDirection::Auto);
    CHECK(p.runs == std::vector<BidiRun>{{0, 3, 0}, {3, 12, 1}});
    CHECK(visualRuns(p, s, 0, 8) == std::vector<BidiRun>{{0, 3, 0}, {3, 7, 1}, {7, 8, 0}});
    CHECK(visualRuns(p, s, 8, 12) == std::vector<BidiRun>{{8, 12, 1}});
    // Ranges that are empty, reversed or past the end.
    CHECK(visualRuns(p, s, 4, 4).empty());
    CHECK(visualRuns(p, s, 9, 4).empty());
    CHECK(visualRuns(p, s, 90, 99).empty());
    CHECK(visualRuns(p, s, 8, 99) == std::vector<BidiRun>{{8, 12, 1}});
    CHECK(visualRuns(p, s.substr(0, 5), 3, 99) == std::vector<BidiRun>{{3, 5, 1}});
    CHECK(visualRuns({}, s, 0, 8).empty());
}

TEST_CASE("direction of random bytes covers every byte once") {
    const std::u32string_view kinds = U"ab \t12,.+#([)]\u2329\u3009\u05D0\u05D1\u0627\u0661\u0301\u00AD\u200E\u200F\u202A\u202B"
                                      U"\u202C\u202D\u202E\u2066\u2067\u2068\u2069\u2029";
    std::mt19937 rng(9);
    for (int round = 0; round < 3000; ++round) {
        std::string s;
        for (std::size_t n = rng() % 40; n > 0; --n) {
            if (rng() % 10 == 0) s += static_cast<char>(static_cast<unsigned char>(rng() % 256));
            else wb::test::appendUtf8(s, kinds[rng() % kinds.size()]);
        }
        const auto size = static_cast<std::uint32_t>(s.size());
        const BidiParagraph p = resolveBidi(s, static_cast<TextDirection>(rng() % 3), rng() % 4 != 0);
        INFO("round " << round);
        std::uint32_t at = 0;
        for (std::size_t i = 0; i < p.runs.size(); ++i) {
            REQUIRE(p.runs[i].begin == at);
            REQUIRE(p.runs[i].end > at);
            if (i > 0) REQUIRE(p.runs[i].level != p.runs[i - 1].level);
            at = p.runs[i].end;
        }
        REQUIRE(at == size);
        // Any two bytes, inside a character too.
        const std::uint32_t begin = size ? static_cast<std::uint32_t>(rng() % size) : 0;
        const std::uint32_t end = begin + static_cast<std::uint32_t>(rng() % (size - begin + 1));
        std::vector<BidiRun> line = visualRuns(p, s, begin, end);
        std::sort(line.begin(), line.end(), [](const BidiRun& a, const BidiRun& b) { return a.begin < b.begin; });
        at = begin;
        for (const BidiRun& r : line) {
            REQUIRE(r.begin == at);
            REQUIRE(r.end > at);
            at = r.end;
        }
        REQUIRE(at == end);
    }
}

TEST_CASE("direction of hostile text stays linear") {
    constexpr std::size_t kSize = std::size_t{1} << 20;
    const std::string alef = utf8(U"\u05D0");
    // Deep nesting, unclosed or closed, and what might be looked for again and again.
    for (const std::string& unit :
         {utf8(U"\u202B"), utf8(U"\u202A\u202B"), utf8(U"\u2067"), utf8(U"\u2068"), utf8(U"\u2068a\u05D0"), utf8(U"\u2069"),
          utf8(U"\u202C"), std::string("("), std::string("(a)"), "(" + alef, "[(" + alef + "])", std::string(")"),
          utf8(U"\u0301"), utf8(U"(\u0301"), utf8(U"\u202Ea\u202C"), utf8(U"\u2067a\u2069"), utf8(U"1,"), utf8(U"#"),
          utf8(U"a\u05D0"), std::string("\t "), utf8(U"\u2029"), std::string("\xFF"), std::string("\xE2\x80")}) {
        std::string s = alef;  // so that no shortcut for plain text applies
        while (s.size() < kSize) s += unit;
        wb::detail::unicodeSteps() = 0;
        const BidiParagraph p = resolveBidi(s, TextDirection::Auto);
        INFO("unit of " << unit.size() << " bytes, first " << static_cast<int>(static_cast<unsigned char>(unit[0])));
        CHECK(wb::detail::unicodeSteps() >= s.size() / 4);
        CHECK(wb::detail::unicodeSteps() <= 20 * s.size());
        // A row costs its own length, wherever it is.
        wb::detail::unicodeSteps() = 0;
        const auto middle = static_cast<std::uint32_t>(s.size() / 2);
        visualRuns(p, s, middle, middle + 100);
        CHECK(wb::detail::unicodeSteps() <= 100 * 128);
        wb::detail::unicodeSteps() = 0;
        visualRuns(p, s, 0, static_cast<std::uint32_t>(s.size()));
        CHECK(wb::detail::unicodeSteps() <= 60 * s.size());
    }
    // Full bracket stacks, each searched to its bottom again and again.
    std::string s = alef;
    while (s.size() < kSize) s += std::string(62, '(') + std::string(80, ']') + std::string(62, ')');
    wb::detail::unicodeSteps() = 0;
    resolveBidi(s, TextDirection::Auto);
    CHECK(wb::detail::unicodeSteps() <= 50 * s.size());
}

namespace {

// What keepLeftToRight gives, with the marks as ASCII: < for U+2066, > for U+2069, r for U+2067, f for U+2068.
std::string kept(std::string_view marked) {
    std::string text;
    for (const char c : marked) {
        if (c == '<') text += "\u2066";
        else if (c == '>') text += "\u2069";
        else if (c == 'r') text += "\u2067";
        else if (c == 'f') text += "\u2068";
        else text += c;
    }
    const std::string got = wb::keepLeftToRight(text);
    CHECK(wb::keepLeftToRight(got) == got);
    std::string out;
    for (std::size_t i = 0; i < got.size();) {
        const std::size_t at = i;
        switch (wb::detail::decodeUtf8(got, i)) {
        case 0x2066: out += '<'; break;
        case 0x2067: out += 'r'; break;
        case 0x2068: out += 'f'; break;
        case 0x2069: out += '>'; break;
        default: out.append(got, at, i - at);
        }
    }
    return out;
}

// The characters of one line as shown, without the direction marks.
std::u32string seen(const std::string& line, TextDirection base) {
    const BidiParagraph p = resolveBidi(line, base);
    std::u32string out;
    for (const BidiRun& r : visualRuns(p, line, 0, static_cast<std::uint32_t>(line.size()))) {
        std::u32string run;
        for (std::size_t i = r.begin; i < r.end;) {
            const char32_t cp = wb::detail::decodeUtf8(line, i);
            if (!wb::detail::isBidiControl(cp)) run += cp;
        }
        if (r.level & 1) std::ranges::reverse(run);
        out += run;
    }
    return out;
}

}  // namespace

TEST_CASE("keepLeftToRight: +2 in an Arabic sentence") {
    const std::string before = utf8(U"\u0627\u0628 "), after = utf8(U" \u062A");
    // Without the marks the sign goes to the number's other side.
    CHECK(seen(before + "+2" + after, TextDirection::Auto) == U"\u062A 2+ \u0628\u0627");
    for (const TextDirection d : {TextDirection::Auto, TextDirection::RightToLeft})
        CHECK(seen(before + wb::keepLeftToRight("+2") + after, d) == U"\u062A +2 \u0628\u0627");
    // As the whole text.
    CHECK(seen("+2", TextDirection::RightToLeft) == U"2+");
    for (const TextDirection d : {TextDirection::Auto, TextDirection::LeftToRight, TextDirection::RightToLeft})
        CHECK(seen(wb::keepLeftToRight("+2"), d) == U"+2");
}

TEST_CASE("keepLeftToRight: a sum keeps its order") {
    const std::string before = utf8(U"\u05D0\u05D1 "), after = utf8(U" \u05D2");
    for (const std::u32string_view piece : {U"3 - 1 = 2", U"2 : 1", U"(4 + 5) * 6", U"-7%", U"\u06F3 - \u06F1"}) {
        const std::string text = utf8(piece);
        const std::u32string expected = U"\u05D2 " + std::u32string(piece) + U" \u05D1\u05D0";
        CHECK(seen(before + text + after, TextDirection::Auto) != expected);
        CHECK(seen(before + wb::keepLeftToRight(text) + after, TextDirection::Auto) == expected);
    }
    // Arabic digits with a sign between them follow each other as Arabic writes a sum, here too.
    CHECK(seen(wb::keepLeftToRight(utf8(U"\u0663 - \u0661")), TextDirection::RightToLeft) == U"\u0661 - \u0663");
    // A tab goes the way the paragraph reads, whatever holds it.
    CHECK(seen(wb::keepLeftToRight("1\t2"), TextDirection::RightToLeft) == U"2\t1");
}

TEST_CASE("keepLeftToRight: a phone number") {
    const std::string number = "+972 (3) 555-0123";
    CHECK(seen(utf8(U"\u05D0 ") + wb::keepLeftToRight(number), TextDirection::Auto) == U"+972 (3) 555-0123 \u05D0");
    CHECK(seen(wb::keepLeftToRight(number), TextDirection::RightToLeft) == U"+972 (3) 555-0123");
}

TEST_CASE("keepLeftToRight: two lines") {
    CHECK(kept("") == "");
    CHECK(kept("a") == "<a>");
    CHECK(kept("+1\n-2") == "<+1>\n<-2>");
    CHECK(kept("+1\r\n-2\r\n") == "<+1>\r\n<-2>\r\n");
    CHECK(kept("\n\na\n\n") == "\n\n<a>\n\n");
    // Line ends of several kinds in a row, and inside isolates of several kinds.
    CHECK(kept("1\n\r2") == "<1>\n\r<2>");
    CHECK(kept("1\r\r\n2\r") == "<1>\r\r\n<2>\r");
    CHECK(kept("1\u2028\n2\n\u20283") == "<1>\u2028\n<2>\n\u2028<3>");
    CHECK(kept("1 rAf2\r\n3>>4") == "<1 rAf2>>>\r\n<34>");
    CHECK(kept("<r1\u2029f2\v>") == "<r1>>\u2029<f2>>\v");
    // Every place where the text layout or the direction rules see a line's end.
    int ends = 0, wrong = 0;
    for (char32_t cp = 1; cp <= 0xFFFF; ++cp) {
        if (cp >= 0xD800 && cp <= 0xDFFF) continue;
        const std::string c = utf8(std::u32string(1, cp));
        const std::string got = wb::keepLeftToRight("1" + c + "2");
        const bool apart = got == utf8(U"\u20661\u2069") + c + utf8(U"\u20662\u2069");
        ends += apart;
        const bool breaks = (cp >= 0x0A && cp <= 0x0D) || (cp >= 0x1C && cp <= 0x1E) || cp == 0x85 || cp == 0x2028 ||
                            cp == 0x2029;
        wrong += apart != breaks;
    }
    CHECK(ends == 10);
    CHECK(wrong == 0);
}

TEST_CASE("keepLeftToRight: unbalanced marks") {
    CHECK(kept(">") == "");
    CHECK(kept("a>b") == "<ab>");
    CHECK(kept(">>1\n>") == "<1>\n");
    CHECK(kept("1 rA") == "<1 rA>>");
    CHECK(kept("1 fA r") == "<1 fA r>>>");
    CHECK(kept("1 rA\n2>") == "<1 rA>>\n<2>");
    CHECK(kept("1 rA> 2") == "<1 rA> 2>");
    // Kept left to right as a whole already, or not.
    CHECK(kept("<1>") == "<1>");
    CHECK(kept("<1") == "<1>");
    CHECK(kept("<1>>") == "<1>");
    CHECK(kept("<1>2") == "<<1>2>");
    CHECK(kept("<1><2>") == "<<1><2>>");
    CHECK(kept("r1>") == "<r1>>");
    // Invalid bytes stay, a cut mark among them.
    CHECK(wb::keepLeftToRight("\xFF\xE2\x81") == "\u2066\xFF\xE2\x81\u2069");
    // Bytes on either side of a closing mark that is dropped don't make a mark together.
    const std::string split = wb::keepLeftToRight("\xE2\u2069\x81\xA6 1");
    CHECK(split == "\u2066\xE2\u2066\u2069\x81\xA6 1\u2069");
    CHECK(wb::keepLeftToRight(split) == split);
}

TEST_CASE("keepLeftToRight: a second time changes nothing, whatever the lines hold") {
    std::mt19937 rng(21);
    const std::vector<std::string> kinds{"1", " ", "\u05D0", "\u2066", "\u2067", "\u2068", "\u2069", "\u202E", "\n",
                                         "\r", "\v", "\u0085", "\u2028", "\u2029", "\xE2", "\x81", "\xA6"};
    for (int n = 0; n < 5000; ++n) {
        std::string text;
        for (std::size_t k = 1 + rng() % 20; k > 0; --k) text += kinds[rng() % kinds.size()];
        const std::string once = wb::keepLeftToRight(text);
        CHECK(wb::keepLeftToRight(once) == once);
    }
}

TEST_CASE("keepLeftToRight: a long text costs linear work") {
    constexpr std::size_t kCount = 300000;
    const auto times = [](std::string_view unit) {
        std::string s;
        s.reserve(unit.size() * kCount);
        for (std::size_t k = 0; k < kCount; ++k) s += unit;
        return s;
    };
    struct Case {
        std::string text, expected;
    };
    for (const Case& c : {
             Case{times("1\n"), times("\u20661\u2069\n")},  // many lines
             Case{times("1"), "\u2066" + times("1") + "\u2069"},
             Case{times("\n"), times("\n")},
             Case{times("\u2066"), times("\u2066") + times("\u2069")},
             Case{times("\u2067"), "\u2066" + times("\u2067") + times("\u2069") + "\u2069"},
             Case{times("\u2069"), ""},
             Case{times("\u2067\n"), times("\u2066\u2067\u2069\u2069\n")},
         }) {
        CAPTURE(c.text.substr(0, 4));
        wb::detail::unicodeSteps() = 0;
        const std::string got = wb::keepLeftToRight(c.text);
        CHECK(wb::detail::unicodeSteps() >= c.text.size() / 4);
        CHECK(wb::detail::unicodeSteps() <= 4 * c.text.size());
        CHECK((got == c.expected));  // too long to print
    }
}

TEST_CASE("keepLeftToRight: nothing in the text changes the order around it") {
    std::mt19937 rng(12);
    const std::u32string_view kinds = U"ab 12+-()\u05D0\u0627\u0661\u0301\u200E\u200F\u061C\u202A\u202B\u202C\u202D\u202E"
                                      U"\u2066\u2067\u2068\u2069";
    const std::string before = utf8(U"x \u05D0 1 + "), after = utf8(U" - 2 \u05D1 (y) \u0627 3");
    const auto levels = [](const std::string& s, TextDirection d) {
        const BidiParagraph p = resolveBidi(s, d);
        std::vector<std::uint8_t> out(s.size());
        for (const BidiRun& r : p.runs) std::fill(out.begin() + r.begin, out.begin() + r.end, r.level);
        return out;
    };
    // Inside the embeddings and the isolate of an outer text too: a mark in the piece closes none of them.
    for (const std::u32string_view outer : {U"", U"\u202B", U"\u202E", U"\u2067\u202A"}) {
        const std::string head = utf8(outer) + before;
        for (const TextDirection d : {TextDirection::Auto, TextDirection::LeftToRight, TextDirection::RightToLeft}) {
            const std::vector<std::uint8_t> plain = levels(head + wb::keepLeftToRight("x") + after, d);
            for (int n = 0; n < 500; ++n) {
                std::u32string piece;
                for (std::size_t k = 1 + rng() % 12; k > 0; --k) piece += kinds[rng() % kinds.size()];
                const std::string marked = wb::keepLeftToRight(utf8(piece));
                CHECK(wb::keepLeftToRight(marked) == marked);
                const std::vector<std::uint8_t> got = levels(head + marked + after, d);
                const auto tail = static_cast<std::ptrdiff_t>(after.size());
                const auto front = static_cast<std::ptrdiff_t>(head.size());
                CHECK(std::equal(plain.begin(), plain.begin() + front, got.begin(), got.begin() + front));
                CHECK(std::equal(plain.end() - tail, plain.end(), got.end() - tail, got.end()));
            }
        }
    }
}
