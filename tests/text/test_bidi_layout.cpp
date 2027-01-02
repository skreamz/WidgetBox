// Lines in reading order with real fonts: Hebrew, Arabic, numbers, brackets and Latin words. The
// expected orders are worked out by hand from the rules of UAX #9 (see bidi_support.hpp for how the
// text is written).
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "bidi_support.hpp"
#include "mnemonic_lines.hpp"
#include "text_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/detail/unicode_text.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/text.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/theme.hpp"

using wb::TextDirection;
using wb::TextOptions;
using wb::test::bidiChar;
using wb::test::bidiText;
using wb::test::checkStops;
using wb::test::shownLines;
using wb::test::shownOrder;

namespace {

struct Fonts {
    wb::Context ctx;
    wb::text::FontSystem fs{ctx};
    Fonts() {
        fs.addFont("Inter", wb::test::hebrewFont());
        fs.addFont("Inter", wb::test::arabicFont());
    }

    // The clusters shapeLine gives, from left to right.
    std::string line(std::string_view s) {
        const std::string text = bidiText(s);
        std::string out;
        std::uint32_t last = UINT32_MAX;
        for (const auto& g : fs.shapeLine(text, "Inter", 16, 1)) {
            if (g.cluster != last) out.push_back(bidiChar(text, g.cluster));
            last = g.cluster;
        }
        return out;
    }
    std::vector<wb::CaretStop> stops(std::string_view text, const TextOptions& o = {}) {
        return fs.caretStopsFor(text, {"Inter"}, 16, 1, o);
    }
    std::string shown(std::string_view s, const TextOptions& o = {}) {
        const std::string text = bidiText(s);
        return shownOrder(text, stops(text, o));
    }
    std::vector<std::string> lines(std::string_view s, const TextOptions& o) {
        const std::string text = bidiText(s);
        return shownLines(text, fs.shapeFor(text, {"Inter"}, 16, 1, o));
    }
    float width(std::string_view s) { return fs.measure(bidiText(s), "Inter", 16, 1, {}).w; }
};

using Lines = std::vector<std::string>;

}  // namespace

TEST_CASE("mixed lines are placed in reading order") {
    Fonts f;
    struct Case {
        const char *text, *shown;
    };
    for (const Case& c : {
             Case{"SHALOM OLAM", "MALO MOLAHS"},
             Case{"SHALOM 12", "12 MOLAHS"},
             Case{"PRICE 12.50 OK", "KO 12.50 ECIRP"},
             Case{"12 A", "A 12"},
             Case{"A (B) C", "C )B( A"},
             Case{"A (bc) D", "D )bc( A"},
             Case{"CAR MEANS car.", ".car SNAEM RAC"},
             Case{"A, b c: D", "D :b c ,A"},
             Case{"car means CAR.", "car means RAC."},
             Case{"he said \"CAR MEANS CAR\", ok", "he said \"RAC SNAEM RAC\", ok"},
             Case{"a (B) c", "a (B) c"},
             Case{"see AB 12, CD now", "see DC ,12 BA now"},
             Case{"plain text", "plain text"},
         }) {
        CAPTURE(c.text);
        CHECK(f.line(c.text) == c.shown);
        CHECK(f.shown(c.text) == c.shown);
    }
    // A bracket opens towards the text it holds: in right-to-left text it is drawn as its mirror.
    const auto glyphOf = [&](std::string_view s, char bracket) {
        const std::string text = bidiText(s);
        for (const auto& g : f.fs.shapeLine(text, "Inter", 16, 1))
            if (text[g.cluster] == bracket) return g.glyph;
        return 0u;
    };
    CHECK(glyphOf("A (B) C", '(') == glyphOf("a (b) c", ')'));
    CHECK(glyphOf("a (B) c", '(') == glyphOf("a (b) c", '('));
}

TEST_CASE("stops know both sides of a direction change") {
    Fonts f;
    for (const char* s : {"SHALOM 12", "A (bc) D", "he said \"CAR MEANS CAR\", ok", "AB cd", "ab CD", "PRICE 12.50 OK",
                          "see AB 12, CD now", "  AB  ", "AB\tcd\tE", "-> AB ->", "", "a", "A",
                          "a Z\U0001F3FD"}) {
        CAPTURE(s);
        const std::string text = bidiText(s);
        const auto stops = f.stops(text);
        const float total = checkStops(text, stops);
        std::map<std::uint32_t, float> advance;
        for (const auto& g : f.fs.shapeLine(text, "Inter", 16, 1)) advance[g.cluster] += g.advance;
        float sum = 0;
        for (const auto& [byte, w] : advance) sum += w;
        CHECK(total == doctest::Approx(sum));
        // A cluster's stops (more than one in a ligature) cover its glyphs.
        std::map<std::uint32_t, float> covered;
        for (std::size_t i = 0; i + 1 < stops.size(); ++i)
            covered[std::prev(advance.upper_bound(stops[i].byte))->first] += std::fabs(stops[i + 1].before - stops[i].x);
        for (const auto& [byte, w] : advance) CHECK(covered[byte] == doctest::Approx(w));
    }
    const auto s = f.stops(bidiText("abCD"));
    REQUIRE(s.size() == 5);
    CHECK(s[2].before < s[2].x);
    CHECK(s[2].rtl);
    CHECK(s[4].x == s[2].before);  // the text ends where its right-to-left word began on the left
}

TEST_CASE("letter spacing leaves no hole where the direction changes") {
    Fonts f;
    for (const float spacing : {3.0f, -1.0f})
        for (const char* s : {"abc", "ABC", "ab CD ef", "AB cd EF", "AB 12 cd", "A (bc) D"}) {
            CAPTURE(s);
            const std::string text = bidiText(s);
            const TextOptions o{.letterSpacing = spacing};
            const float total = checkStops(text, f.stops(text, o), o);
            const float plain = checkStops(text, f.stops(text));
            CHECK(total == doctest::Approx(plain + spacing * static_cast<float>(f.stops(text).size() - 2)));
            CHECK(f.fs.measureFor(text, {"Inter"}, 16, 1, o).w == doctest::Approx(std::ceil(total - 1e-3f)));
        }
}

TEST_CASE("what has no width gets no letter spacing") {
    Fonts f;
    struct Case {
        const char *marked, *bare;  // bare: without the invisible characters
    };
    const std::vector<Case> cases = {
        {"A\u200Eb", "Ab"},       {"a\u200Eb", "ab"},   {"\u200Eab", "ab"},      {"ab\u200E", "ab"},
        {"a\u200E\u200Eb", "ab"}, {"A\u200FB", "AB"},   {"\u200FAB cd", "AB cd"}, {"AB\u200F", "AB"},
        {"ab \u200Ecd", "ab cd"}, {"ab\u200E\tc", "ab\tc"}, {"ab\t\u200Ec", "ab\tc"}, {"AB\u200F\tC", "AB\tC"},
        {"\u200E", ""},           {"\u2066ab\u2069 CD", "ab CD"}, {"ab CD\u200E ef", "ab CD ef"}};
    for (const float spacing : {3.0f, -1.0f})
        for (const Case& c : cases) {
            CAPTURE(std::string(c.marked));
            CAPTURE(spacing);
            const std::string marked = bidiText(c.marked), bare = bidiText(c.bare);
            // Where each byte of `marked` is in `bare`.
            std::vector<std::uint32_t> at;
            for (std::size_t i = 0, k = 0; i < marked.size();) {
                const bool mark = k == bare.size() || marked[i] != bare[k];
                for (std::size_t n = mark ? 3 : 1; n > 0; --n, ++i) at.push_back(static_cast<std::uint32_t>(k));
                if (!mark) ++k;
            }
            // The mark must not choose the direction.
            const auto plain = f.stops(bare);
            const bool rtl = plain.front().rtl;
            const TextOptions o{.letterSpacing = spacing,
                                .direction = rtl ? TextDirection::RightToLeft : TextDirection::LeftToRight};
            const auto s = f.stops(marked, o), t = f.stops(bare, o);
            CHECK(checkStops(marked, s, o) == doctest::Approx(checkStops(bare, t, o)));
            for (std::size_t i = 0; i + 1 < s.size(); ++i) {
                const std::size_t next = s[i + 1].byte < at.size() ? at[s[i + 1].byte] : bare.size();
                if (at[s[i].byte] == next) {
                    CHECK(s[i].x == s[i + 1].before);  // no room at all
                    continue;
                }
                const auto same = std::ranges::find(t, at[s[i].byte], &wb::CaretStop::byte);
                REQUIRE(same != t.end());
                CHECK(s[i].x == doctest::Approx(same->x));
            }
            for (const int kind : {0, 1, 2, 3}) {
                // A mark after a blank keeps its room at a line's end, whatever the spacing.
                if (kind == 2 && bare.find('\t') != std::string::npos) continue;
                TextOptions l = o;
                if (kind == 1 || kind == 2) l.maxWidth = 21;
                l.elide = kind == 1;
                l.wrap = kind == 2;
                l.singleRun = kind == 3;
                CAPTURE(l.elide);
                CAPTURE(l.wrap);
                const auto a = f.fs.shapeFor(marked, {"Inter"}, 16, 1, l), b = f.fs.shapeFor(bare, {"Inter"}, 16, 1, l);
                CHECK(a.dst == b.dst);
                CHECK(a.size.w == b.size.w);
                CHECK(a.lineCount == b.lineCount);
                wb::TextRun run;
                run.utf8 = marked;
                run.font = {"Inter"};
                run.size = 16;
                const std::span<const wb::TextRun> one(&run, 1);
                for (const auto& rich : {f.fs.shapeRunsFor(one, 1, l), f.fs.FontProvider::shapeRunsFor(one, 1, l)}) {
                    CHECK(rich.size.w == b.size.w);
                    REQUIRE(rich.dst.size() == b.dst.size());
                    for (std::size_t g = 0; g < b.dst.size(); ++g)
                        CHECK(std::fabs(rich.dst[g].x - b.dst[g].x) <= 1.01f);
                }
            }
        }
    // A mark on a letter is part of the letter's cluster.
    const TextOptions o{.letterSpacing = 3};
    const std::string text = bidiText("A\u05B8B");
    CHECK(f.stops(text, o).front().x == doctest::Approx(f.stops(text).front().x + 3));
}

TEST_CASE("each wrapped line is ordered alone") {
    Fonts f;
    const auto wrap = [&](std::string_view first) { return TextOptions{.maxWidth = f.width(first) + 1, .wrap = true}; };
    CHECK(f.lines("ab CD EF gh", wrap("ab CD")) == Lines{"abDC", "FEgh"});
    CHECK(f.lines("AB cd ef GH", wrap("AB cd")) == Lines{"cdBA", "HGef"});
    // A paragraph after a line break has a direction of its own.
    CHECK(f.lines("AB c\nab C\n12 D", {}) == Lines{"cBA", "abC", "D12"});
}

TEST_CASE("trailing blanks go to the paragraph's end") {
    Fonts f;
    CHECK(f.line("AB  ") == "  BA");
    CHECK(f.line("AB cd ") == " cd BA");
    CHECK(f.line("ab CD ") == "ab DC ");
    // They take no room in a laid out line, but do in a single run, where the stops are.
    const std::string text = bidiText("AB "), bare = bidiText("AB");
    const auto quads = [&](std::string_view t, const TextOptions& o) { return f.fs.shapeFor(t, {"Inter"}, 16, 1, o); };
    CHECK(quads(text, {}).dst == quads(bare, {}).dst);
    CHECK(quads(text, {}).size == quads(bare, {}).size);
    const TextOptions single{.direction = TextDirection::RightToLeft, .singleRun = true};
    const auto stops = f.stops(text, single);
    const float blank = stops[2].x;
    REQUIRE(blank > 1);
    const auto kept = quads(text, single);
    CHECK(kept.size.w == std::ceil(stops[0].x));
    REQUIRE(kept.dst.size() == 2);
    CHECK(std::fabs(kept.dst[0].x - quads(bare, single).dst[0].x - blank) <= 1);
    CHECK(quads("ab ", {.singleRun = true}).size == quads("ab", {}).size);
}

TEST_CASE("a tab in a right-to-left line advances leftwards") {
    Fonts f;
    const float step = 4 * f.fs.caretStops(" ", "Inter", 16, 1).back().x;
    const std::string text = bidiText("A\tB");
    const auto s = f.stops(text);
    REQUIRE(s.size() == 4);
    CHECK(s[0].x - s[2].x == doctest::Approx(step));
    CHECK(s[2].x > s[3].x);
    const auto run = f.fs.shapeFor(text, {"Inter"}, 16, 1, {});
    REQUIRE(run.dst.size() == 2);
    CHECK(run.dst[0].x < s[2].x);   // B
    CHECK(run.dst[1].x >= s[1].x - 1);  // A
    // Measured from the start of its own line when wrapped, with letter spacing too.
    for (const float spacing : {0.f, 2.f}) {
        TextOptions o{.letterSpacing = spacing};
        const auto one = f.fs.shapeFor(text, {"Inter"}, 16, 1, o);
        o.wrap = true;
        o.maxWidth = one.size.w + 1;
        const auto two = f.fs.shapeFor(bidiText("CD A\tB"), {"Inter"}, 16, 1, o);
        REQUIRE(two.lineCount == 2);
        CHECK(two.dst.back().x == one.dst.back().x);
        CHECK(two.dst[two.dst.size() - 2].x == one.dst[0].x);
    }
}

TEST_CASE("an ellipsis ends a right-to-left line at its left") {
    Fonts f;
    const float dots = f.fs.measure("\u2026", "Inter", 16, 1, {}).w;
    // The last line shown without its ellipsis, which must be the outermost quad on its side.
    const auto last = [&](std::string_view s, const TextOptions& o, bool atLeft) {
        const std::string text = bidiText(s);
        const auto run = f.fs.shapeFor(text, {"Inter"}, 16, 1, o);
        CHECK(run.elided);
        CHECK(run.size.w <= o.maxWidth);
        const float y = static_cast<float>(run.lineCount - 1) * run.size.h / static_cast<float>(run.lineCount);
        std::size_t dot = run.dst.size();
        for (std::size_t i = 0; i < run.dst.size(); ++i)
            if (run.dst[i].y >= y && (dot == run.dst.size() || run.clusters[i] > run.clusters[dot])) dot = i;
        REQUIRE(dot < run.dst.size());
        for (std::size_t i = 0; i < run.dst.size(); ++i) {
            if (i == dot || run.dst[i].y < y) continue;
            if (atLeft) CHECK(run.dst[i].x > run.dst[dot].x);
            else CHECK(run.dst[i].x < run.dst[dot].x);
        }
        const std::string line = shownLines(text, run).back();
        return atLeft ? line.substr(1) : line.substr(0, line.size() - 1);
    };
    const auto elide = [&](std::string_view kept) {
        return TextOptions{.maxWidth = f.width(kept) + dots + 1, .elide = true};
    };
    CHECK(last("SHALOM OLAM", elide("SHAL"), true) == "LAHS");
    CHECK(last("AB cdefghijk L", elide("AB cde"), true) == "cdeBA");  // the last letters shown are Latin
    CHECK(last("ab CDEFGHIJK", elide("ab CDE"), false) == "abEDC");
    TextOptions two{.maxWidth = f.width("ABCD ef") + 1, .wrap = true, .maxLines = 2};
    CHECK(last("ABCD ef gh IJ KLMNOP QRST", two, true) == "JIgh");
    two.maxWidth = f.width("abcd EF") + 1;
    CHECK(last("abcd EF GH ij klmnop qrst", two, false) == "HGij");
    // With letter spacing the line still fits, and the ellipsis stays at the edge.
    TextOptions wide = elide("SHAL");
    wide.letterSpacing = 1;
    CHECK(last("SHALOM OLAM", wide, true).size() < 4);
}

TEST_CASE("Arabic letters join") {
    Fonts f;
    // Each cluster's glyphs: a letter's shape says whether it joins the ones beside it.
    using Shapes = std::map<std::uint32_t, std::vector<std::uint32_t>>;
    const auto shapes = [&](std::string_view text) {
        Shapes out;
        for (const auto& g : f.fs.shapeLine(text, "Inter", 16, 1)) {
            CHECK(g.glyph != 0);
            out[g.cluster].push_back(g.glyph);
        }
        return out;
    };
    const Shapes alone = shapes("\u0628"), word = shapes("\u0628\u0628\u0628");
    REQUIRE(alone.size() == 1);
    REQUIRE(word.size() == 3);
    CHECK(word.at(0) != alone.at(0));
    CHECK(word.at(4) != alone.at(0));
    CHECK(word.at(0) != word.at(4));  // the first joins the next only, the last the one before
    CHECK(f.fs.shapeLine("\u0628\u0628\u0628", "Inter", 16, 1).front().cluster == 4);
    // A mark on a letter leaves it joined: the shapes begin as without it.
    const Shapes marked = shapes("\u0628\u064E\u0628");
    const Shapes two = shapes("\u0628\u0628");
    REQUIRE(marked.size() == 2);
    CHECK(marked.at(4) == two.at(2));
    for (const std::uint32_t g : two.at(0)) CHECK(std::ranges::count(marked.at(0), g) == 1);
    // Beside a number, which stands at its left and in its own order.
    const std::string number = "\u0628\u0628 12";
    const Shapes beside = shapes(number);
    CHECK(beside.at(0) == two.at(0));
    CHECK(beside.at(2) == two.at(2));
    const auto line = f.fs.shapeLine(number, "Inter", 16, 1);
    REQUIRE(line.size() >= 5);
    CHECK(line[0].cluster == 5);
    CHECK(line[1].cluster == 6);
    CHECK(line[2].cluster == 4);
    const Shapes touching = shapes("\u0628\u062812");
    CHECK(touching.at(0) == two.at(0));
    CHECK(touching.at(2) == two.at(2));
    checkStops(number, f.stops(number));
}

TEST_CASE("direction can be forced") {
    Fonts f;
    const TextOptions ltr{.direction = TextDirection::LeftToRight}, rtl{.direction = TextDirection::RightToLeft};
    CHECK(f.shown("/AB/CD.txt") == "txt.DC/BA/");
    CHECK(f.shown("/AB/CD.txt", ltr) == "/DC/BA.txt");
    CHECK(f.shown("ab, cd.", rtl) == ".ab, cd");
    CHECK(f.lines("AB.", ltr) == Lines{"BA."});
    // A single run takes its order from `direction` alone.
    TextOptions single = rtl;
    single.singleRun = true;
    CHECK(f.shown("abc 12", single) == "21 cba");
    CHECK(f.lines("abc 12", single) == Lines{"21cba"});
    const auto s = f.stops("abc 12", single);
    checkStops("abc 12", s, single);
    for (std::size_t i = 0; i < s.size(); ++i) {
        CHECK(s[i].rtl);
        CHECK(s[i].before == s[i].x);
    }
    CHECK(f.shown("ABC", {.singleRun = true}) == "ABC");
    CHECK(f.shown("A\u200E(b", single) == "b(?A");  // a mark changes nothing in it
}

TEST_CASE("direction marks are invisible and have a stop") {
    Fonts f;
    const std::string text = bidiText("AB\u200F.");
    const auto s = f.stops(text);
    REQUIRE(s.size() == 5);
    CHECK(s[2].x == s[3].x);  // no width
    CHECK(f.fs.shapeFor(text, {"Inter"}, 16, 1, {}).dst.size() == 3);
    // It does what it is for: the full stop goes with the Hebrew before it.
    CHECK(f.shown("ab CD.") == "ab DC.");
    CHECK(f.shown("ab CD.\u200F") == "ab ?.DC");
}

TEST_CASE("the marks of keepLeftToRight take no width and draw nothing") {
    Fonts f;
    for (const TextDirection d : {TextDirection::Auto, TextDirection::LeftToRight, TextDirection::RightToLeft})
        for (const float spacing : {0.0f, 3.0f})
            for (const char* s : {"+2", "3 - 1 = 2", "+972 (3) 555-0123", "2 : 1", "AB"}) {
                CAPTURE(s);
                const TextOptions o{.letterSpacing = spacing, .direction = d};
                const std::string plain = bidiText(s), kept = wb::keepLeftToRight(plain);
                const auto run = f.fs.shapeFor(kept, {"Inter"}, 16, 1, o);
                const auto bare = f.fs.shapeFor(plain, {"Inter"}, 16, 1, {.letterSpacing = spacing});
                CHECK(run.dst.size() == bare.dst.size());
                CHECK(run.size.w == doctest::Approx(bare.size.w));
                CHECK(run.size.h == bare.size.h);
                const auto stops = f.stops(kept, o);
                checkStops(kept, stops, o);
                REQUIRE(stops.size() == f.stops(plain).size() + 2);
                CHECK(stops[0].x == stops[1].before);                                  // U+2066
                CHECK(stops[stops.size() - 2].x == stops[stops.size() - 1].before);    // U+2069
                // The signs and digits stand as they do in a left-to-right text.
                std::string shown = shownOrder(kept, stops);
                std::erase(shown, '?');
                CHECK(shown == f.shown(s, {.direction = TextDirection::LeftToRight}));
            }
    // Inside a Hebrew line.
    const std::string line = bidiText("AB ") + wb::keepLeftToRight("3 - 1 = 2") + bidiText(" CD");
    std::string shown = shownOrder(line, f.stops(line));
    std::erase(shown, '?');
    CHECK(shown == "DC 3 - 1 = 2 BA");
    CHECK(f.fs.measure(line, "Inter", 16, 1, {}).w == doctest::Approx(f.width("AB 3 - 1 = 2 CD")));
}

TEST_CASE("left-to-right text is laid out as before") {
    // The values of commit 5bfed7c2, the last one without reading order, at size 16 and scale 1.
    // "Mix" is Noto Sans Hebrew, then Inter, then Noto Naskh Arabic: its Latin letters fall back.
    struct Quad {
        std::uint32_t cluster;
        double x, y;
    };
    struct Stop {
        std::uint32_t byte;
        double x;
    };
    struct Case {
        const char *text, *family;
        TextOptions options;
        wb::Size size;
        int lines;
        std::vector<Quad> quads;
        std::vector<Stop> stops;
    };
    const std::vector<Case> cases = {
    {"AVAToWa", "Inter", {}, {72, 20}, 1,
     {{0, 0, 4}, {1, 10, 4}, {2, 20, 4}, {3, 30, 4}, {4, 39, 7}, {5, 47, 4}, {6, 62, 7}},
     {{0, 0}, {1, 9.95312}, {2, 19.9062}, {3, 29.5938}, {4, 38.6719}, {5, 47.4531}, {6, 62.4062},
      {7, 71.3906}}},
    {"a -> b", "Inter", {}, {44, 20}, 1,
     {{0, 0, 7}, {2, 15, 5}, {5, 34, 4}},
     {{0, 0}, {1, 8.98438}, {2, 13.4844}, {3, 21.1172}, {4, 28.75}, {5, 33.25}, {6, 43.0469}}},
    {"ab\tcd\te", "Inter", {}, {82, 20}, 1,
     {{0, 0, 7}, {1, 9, 4}, {3, 36, 7}, {4, 45, 4}, {6, 72, 7}},
     {{0, 0}, {1, 8.98438}, {2, 18.7812}, {3, 36}, {4, 45.1406}, {5, 54.9375}, {6, 72}, {7, 81.3281}}},
    {"e\u0301a\u0308 x", "Inter", {}, {32, 20}, 1,
     {{0, 0, 3}, {3, 9, 4}, {7, 23, 7}},
     {{0, 0}, {3, 9.48438}, {6, 18.4688}, {7, 22.9688}, {8, 31.7031}}},
    {"a1 b2", "Mix", {}, {39, 23}, 1,
     {{0, 0, 9}, {1, 9, 6}, {3, 20, 6}, {4, 29, 6}},
     {{0, 0}, {1, 8.35938}, {2, 14.875}, {3, 19.1875}, {4, 28.9844}, {5, 38.75}}},
    {"one\ntwo three", "Inter", {}, {72, 40}, 2,
     {{0, 0, 7}, {1, 10, 7}, {2, 19, 7}, {4, 0, 25}, {5, 5, 27}, {6, 19, 27}, {8, 32, 25}, {9, 38, 24},
      {10, 48, 27}, {11, 53, 27}, {12, 62, 27}},
     {{0, 0}, {1, 9.59375}, {2, 19.0469}, {3, 28.375}, {4, 28.375}, {5, 33.8438}, {6, 46.6562}, {7, 56.25},
      {8, 60.75}, {9, 65.9844}, {10, 75.4531}, {11, 81.2188}, {12, 90.5469}, {13, 99.875}}},
    {"The quick brown fox", "Inter", {.maxWidth = 80, .wrap = true}, {76, 40}, 2,
     {{0, 0, 4}, {1, 11, 4}, {2, 20, 7}, {4, 34, 7}, {5, 44, 7}, {6, 53, 4}, {7, 57, 7}, {8, 66, 4},
      {10, 1, 24}, {11, 10, 27}, {12, 16, 27}, {13, 25, 27}, {14, 38, 27}, {16, 51, 24}, {17, 58, 27},
      {18, 67, 27}},
     {{0, 0}, {1, 10.3281}, {2, 19.7969}, {3, 29.125}, {4, 33.625}, {5, 43.4219}, {6, 52.8906}, {7, 56.7656},
      {8, 65.9062}, {9, 74.6875}, {10, 79.1875}, {11, 88.9844}, {12, 94.75}, {13, 104.062}, {14, 117.156},
      {15, 126.609}, {16, 131.109}, {17, 136.562}, {18, 145.797}, {19, 154.531}}},
    {"aa bb\tc dddd", "Inter", {.maxWidth = 60, .wrap = true}, {53, 40}, 2,
     {{0, 0, 7}, {1, 9, 7}, {3, 23, 4}, {4, 33, 4}, {6, 0, 27}, {8, 14, 24}, {9, 24, 24}, {10, 33, 24},
      {11, 43, 24}},
     {{0, 0}, {1, 8.98438}, {2, 17.9688}, {3, 22.4688}, {4, 32.2656}, {5, 42.0625}, {6, 54}, {7, 63.1406},
      {8, 67.6406}, {9, 77.4375}, {10, 87.2344}, {11, 97.0312}, {12, 106.828}}},
    {"Hello world", "Inter", {.maxWidth = 60, .elide = true}, {53, 20}, 1,
     {{0, 1, 4}, {1, 12, 7}, {2, 22, 4}, {3, 26, 4}, {4, 29, 7}, {5, 39, 13}},
     {{0, 0}, {1, 11.8906}, {2, 21.2188}, {3, 25.0938}, {4, 28.9688}, {5, 38.5625}, {6, 43.0625},
      {7, 55.875}, {8, 65.4688}, {9, 71.75}, {10, 75.625}, {11, 85.4219}}},
    {"Letters AV", "Inter", {.letterSpacing = 3}, {105, 20}, 1,
     {{0, 1, 4}, {1, 12, 7}, {2, 24, 5}, {3, 32, 5}, {4, 41, 7}, {5, 54, 7}, {6, 62, 7}, {8, 81, 4},
      {9, 94, 4}},
     {{0, 0}, {1, 12.0469}, {2, 24.375}, {3, 32.6094}, {4, 40.6875}, {5, 53.0156}, {6, 62.0469}, {7, 73.5},
      {8, 81}, {9, 93.9531}, {10, 105}}},
    {"To be or not", "Inter", {.maxWidth = 50, .wrap = true, .letterSpacing = -1}, {40, 40}, 2,
     {{0, 0, 4}, {1, 8, 7}, {3, 21, 4}, {4, 29, 7}, {6, 0, 27}, {7, 9, 27}, {9, 18, 27}, {10, 26, 27},
      {11, 34, 25}},
     {{0, 0}, {1, 8.07812}, {2, 16.6719}, {3, 20.1719}, {4, 28.9688}, {5, 37.2969}, {6, 40.7969},
      {7, 49.3906}, {8, 54.4219}, {9, 57.9219}, {10, 66.375}, {11, 74.9688}, {12, 80.2031}}},
    {"one two three four", "Inter", {.maxWidth = 70, .wrap = true, .lineHeight = 1.5f, .maxLines = 2},
      {61, 60}, 2,
     {{0, 0, 12}, {1, 10, 12}, {2, 19, 12}, {4, 32, 10}, {5, 38, 12}, {6, 51, 12}, {8, 0, 40}, {9, 6, 39},
      {10, 15, 42}, {11, 21, 42}, {12, 30, 42}, {13, 40, 48}},
     {{0, 0}, {1, 9.59375}, {2, 19.0469}, {3, 28.375}, {4, 32.875}, {5, 38.3438}, {6, 51.1562}, {7, 60.75},
      {8, 65.25}, {9, 70.4844}, {10, 79.9531}, {11, 85.7188}, {12, 95.0469}, {13, 104.375}, {14, 108.875},
      {15, 114.328}, {16, 123.922}, {17, 133.391}, {18, 139.422}}},
    {"trailing  ", "Inter", {}, {52, 20}, 1,
     {{0, 0, 5}, {1, 6, 7}, {2, 11, 7}, {3, 21, 4}, {4, 25, 4}, {5, 28, 4}, {6, 32, 7}, {7, 42, 7}},
     {{0, 0}, {1, 5.23438}, {2, 11.2656}, {3, 20.25}, {4, 24.125}, {5, 28}, {6, 31.875}, {7, 41.3281},
      {8, 51.1406}, {9, 55.6406}, {10, 60.1406}}},
    };
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    fs.addFont("Mix", wb::test::hebrewFont());
    fs.addFont("Mix", wb::text::interRegular());
    fs.addFont("Mix", wb::test::arabicFont());
    for (const Case& c : cases) {
        CAPTURE(c.text);
        const auto run = fs.shapeFor(c.text, {c.family}, 16, 1, c.options);
        CHECK(run.size == c.size);
        CHECK(run.lineCount == c.lines);
        REQUIRE(run.dst.size() == c.quads.size());
        for (std::size_t i = 0; i < c.quads.size(); ++i) {
            CAPTURE(i);
            CHECK(run.clusters[i] == c.quads[i].cluster);
            CHECK(std::fabs(run.dst[i].x - c.quads[i].x) < 0.05);
            CHECK(std::fabs(run.dst[i].y - c.quads[i].y) < 0.05);
        }
        const auto stops = fs.caretStopsFor(c.text, {c.family}, 16, 1, c.options);
        REQUIRE(stops.size() == c.stops.size());
        for (std::size_t i = 0; i < c.stops.size(); ++i) {
            CAPTURE(i);
            CHECK(stops[i].byte == c.stops[i].byte);
            CHECK(std::fabs(stops[i].x - c.stops[i].x) < 0.05);
        }
    }
}

TEST_CASE("needsBidi sends left-to-right text the way of a single run") {
    Fonts f;
    std::mt19937 rng(7);
    const std::vector<std::string> parts = {"a",  "fi", "AV", "->", " ",  "  ",       "\t",      "\n",     "12.5",
                                            "(x)", "-",  "\u00E9", "e\u0301", "\u2014", "\u6F22", "\u03A9", "\U0001F44D\U0001F3FD",
                                            "\xFF", "word", "\u0416"};
    for (int n = 0; n < 200; ++n) {
        std::string text;
        for (std::size_t k = 1 + rng() % 12; k > 0; --k) text += parts[rng() % parts.size()];
        CAPTURE(text);
        TextOptions o{.maxWidth = 60 + static_cast<float>(rng() % 60)};
        o.wrap = rng() % 2 == 0;
        o.elide = !o.wrap;
        o.letterSpacing = static_cast<float>(rng() % 3);
        TextOptions single = o;
        single.direction = TextDirection::LeftToRight;
        single.singleRun = true;
        const auto a = f.fs.shapeFor(text, {"Inter"}, 16, 1, o), b = f.fs.shapeFor(text, {"Inter"}, 16, 1, single);
        CHECK(a.dst == b.dst);
        CHECK(a.uv == b.uv);
        CHECK(a.clusters == b.clusters);
        CHECK(a.size == b.size);
        CHECK(std::ranges::is_sorted(a.clusters));
        const auto s = f.stops(text, o), t = f.stops(text, single);
        REQUIRE(s.size() == t.size());
        for (std::size_t i = 0; i < s.size(); ++i) {
            CHECK(s[i].x == t[i].x);
            CHECK(s[i].before == s[i].x);
            CHECK_FALSE(s[i].rtl);
            if (i > 0) CHECK(s[i].x >= s[i - 1].x);
        }
    }
}

TEST_CASE("stops without a usable size keep their directions") {
    Fonts f;
    const std::string text = bidiText("ab C1");
    for (const auto& s : f.fs.caretStops(text, "Inter", 0, 1)) {
        CHECK(s.x == 0);
        CHECK(s.before == 0);
        CHECK(s.rtl == (s.byte == 3));
    }
}

TEST_CASE("the room of trailing blanks moves the quads under the stops") {
    Fonts f;
    const auto room = [&](std::string_view s, const TextOptions& o = {}) {
        const std::string text = bidiText(s);
        return wb::detail::trailingBlankRoom(text, f.stops(text, o), o);
    };
    const auto ab = f.stops("a b");
    const float blank = ab[2].x - ab[1].x;
    CHECK(room("AB  ") == doctest::Approx(2 * blank));
    CHECK(room("AB ", {.letterSpacing = 3}) == doctest::Approx(blank + 3));
    CHECK(room("\u200F  ", {.letterSpacing = 3}) == doctest::Approx(2 * blank + 3));  // no letter before them
    CHECK(room("A ", {.letterSpacing = 1500}) == doctest::Approx(blank + 1000));  // clamped as layout does
    CHECK(room("ab ", {.direction = TextDirection::RightToLeft}) == doctest::Approx(blank));
    // No blanks at the end, or not at the left edge.
    for (const char* s : {"", "AB", " AB", "ab ", "ab CD ", "a\u202E \u0301"}) CHECK(room(s) == 0);
    CHECK(room("AB ", {.singleRun = true}) == 0);
}

TEST_CASE("random lines tile, and shifted quads lie in their boxes") {
    Fonts f;
    std::mt19937 rng(1112);
    int checked = 0;
    const std::vector<std::string> parts = {
        "A", "B", "Z", "a", "b", "fi", "->", " ", " ", "\t", "1", "23", "(", ")", "[", "]", ".", ",",
        "\u0628", "\u0644\u0627", "\u0661", "\u06F1", "\u05B8", "\u0301", "\u064E",      // Arabic, digits, marks
        "\u200D", "\u200C", "\u200E", "\u200F", "\u061C", "\u202A", "\u202B", "\u202C",  // joiners, direction marks
        "\u202D", "\u202E", "\u2066", "\u2067", "\u2068", "\u2069",
        "\U0001F3FD", "\U0001F44D", "\u2764\uFE0F", "\U0001F1EF", "\U0001F1F5", "\u1100", "\u1161",
        "\xFF", "\xD7", "\xE2\x80", "\x01"};
    for (int n = 0; n < 4000; ++n) {
        std::string raw;
        for (std::size_t k = rng() % 12; k > 0; --k) raw += parts[rng() % parts.size()];
        const std::string text = bidiText(raw);
        TextOptions o{.direction = static_cast<TextDirection>(rng() % 3), .singleRun = rng() % 4 == 0};
        if (rng() % 3 == 0) o.letterSpacing = std::array{3.0f, 1.25f, -1.0f}[rng() % 3];
        std::string shownText;  // readable in a failure
        for (std::size_t i = 0; i < text.size();)
            shownText += std::to_string(static_cast<unsigned>(wb::detail::decodeUtf8(text, i))) + " ";
        CAPTURE(shownText);
        CAPTURE(static_cast<int>(o.direction));
        CAPTURE(o.singleRun);
        CAPTURE(o.letterSpacing);
        const auto s = f.stops(text, o);
        checkStops(text, s, o);
        // The quads of a single run stand under the stops as they are (see test_mono_bidi.cpp).
        if (o.singleRun) continue;
        // Where the shaped clusters start: a ligature is one with several stops. shapeLine takes no
        // direction, so a mark before the text stands for it.
        const std::string_view mark = o.direction == TextDirection::Auto          ? ""
                                      : o.direction == TextDirection::LeftToRight ? "\u200E"
                                                                                  : "\u200F";
        std::vector<std::uint32_t> starts{0};
        for (const auto& g : f.fs.shapeLine(std::string(mark) + text, "Inter", 16, 1))
            if (g.cluster >= mark.size()) starts.push_back(g.cluster - static_cast<std::uint32_t>(mark.size()));
        starts.push_back(static_cast<std::uint32_t>(text.size()));
        std::ranges::sort(starts);
        starts.erase(std::ranges::unique(starts).begin(), starts.end());
        const auto run = f.fs.shapeFor(text, {"Inter"}, 16, 1, o);
        const float shift = wb::detail::trailingBlankRoom(text, s, o);
        for (std::size_t g = 0; g < run.dst.size(); ++g) {
            CAPTURE(run.clusters[g]);
            const std::uint32_t next = *std::ranges::upper_bound(starts, run.clusters[g]);
            float lo = std::numeric_limits<float>::infinity(), hi = -lo;
            for (std::size_t i = 0; i + 1 < s.size(); ++i) {
                // Also the stop before: a cluster that continues a character lies in that one's box.
                if (s[i + 1].byte <= run.clusters[g] || s[i].byte >= next) continue;
                lo = std::min({lo, s[i].x, s[i + 1].before});
                hi = std::max({hi, s[i].x, s[i + 1].before});
            }
            const std::string_view cluster = std::string_view(text).substr(run.clusters[g], next - run.clusters[g]);
            const auto has = [&](std::string_view m) { return cluster.find(m) != std::string_view::npos; };
            if (has("\u0301") || has("\u05B8") || has("\u064E")) continue;  // marks are drawn beside their box
            const float centre = run.dst[g].x + run.dst[g].w / 2 + shift;
            const float slack = 1 + std::max(0.0f, -o.letterSpacing);  // it narrows the box, not the glyph
            CHECK(centre > lo - slack);
            CHECK(centre < hi + slack);
            ++checked;
        }
    }
    CHECK(checked > 2000);
}

TEST_CASE("a blank with a mark or a skin tone on it is drawn") {
    Fonts f;
    const auto clusters = [&](std::string_view s, const TextOptions& o = {}) {
        return f.fs.shapeFor(s, {"Inter"}, 16, 1, o).clusters;
    };
    using V = std::vector<std::uint32_t>;
    const std::string_view tone = "a \U0001F3FD";
    CHECK(clusters(tone) == V{0, 1});
    CHECK(clusters("a \u0301").size() == 2);
    // Blanks with nothing to see on them are still left out.
    CHECK(clusters("a \u200D") == V{0});
    CHECK(clusters("a  \t ") == V{0});
    // In rich text too, where a run ends in one, with both backends.
    wb::TextRun one, two;
    one.utf8 = tone;
    two.utf8 = "\nb";
    one.font = two.font = {"Inter"};
    one.size = two.size = 16;
    const wb::TextRun runs[] = {one, two};
    CHECK(f.fs.shapeRunsFor(runs, 1, {}).clusters == V{0, 1, 7});
    CHECK(f.fs.FontProvider::shapeRunsFor(runs, 1, {}).clusters == V{0, 1, 7});
}

TEST_CASE("a tab ends at the same place in the stops and in the glyphs, with letter spacing") {
    Fonts f;
    const float step = 4 * f.fs.caretStops(" ", "Inter", 16, 1).back().x;
    for (const char* s : {"ob11\t1", "a\tb\tc", "\ta", "AB\tcd", "ab CD\tE"})
        for (const float spacing : {-2.0f, 1.5f, 5.0f}) {
            CAPTURE(s);
            CAPTURE(spacing);
            const std::string text = bidiText(s);
            const TextOptions o{.letterSpacing = spacing};
            const auto stops = f.stops(text, o);
            checkStops(text, stops, o);
            const auto run = f.fs.shapeFor(text, {"Inter"}, 16, 1, o);
            // Each quad lies in its stops' box.
            for (std::size_t g = 0; g < run.dst.size(); ++g) {
                const auto at = std::ranges::find(stops, run.clusters[g], &wb::CaretStop::byte);
                REQUIRE(at != stops.end());
                const float lo = std::min(at->x, std::next(at)->before), hi = std::max(at->x, std::next(at)->before);
                const float centre = run.dst[g].x + run.dst[g].w / 2;
                CHECK(centre > lo - 1.5f);
                CHECK(centre < hi + 1.5f + std::max(0.0f, -spacing));
            }
            // The tab ends at a multiple of the step from the edge the line starts at.
            const std::size_t tab = text.find('\t');
            const auto after = std::ranges::find(stops, tab + 1, &wb::CaretStop::byte);
            const float edge = text[0] == s[0] ? 0.0f : stops.front().x;
            const float turns = std::fabs(after->before - edge) / step;
            CHECK(std::fabs(turns - std::round(turns)) < 0.01f);
        }
}

TEST_CASE("a text field's arrows and glyphs follow real fonts, with letter spacing") {
    for (const float spacing : {0.f, 1.25f, -1.f}) {
        CAPTURE(spacing);
        wb::Context ctx;
        auto fs = std::make_unique<wb::text::FontSystem>(ctx);
        fs->addFont("Inter", wb::test::hebrewFont());
        fs->addFont("Inter", wb::test::arabicFont());
        ctx.setFontProvider(std::move(fs));
        auto th = std::make_shared<wb::Theme>(*wb::themes::dark());
        th->rule({"TextField"}, {.letterSpacing = spacing});
        ctx.setTheme(th);
        wb::Window& win = ctx.createWindow({.size{800, 100}});
        auto& tf = win.root().add<wb::Column>().add<wb::TextField>();
        tf.layout().preferred.w = 700;
        ctx.update(0);
        tf.focus();
        ctx.update(0);
        const auto press = [&](wb::Key k) {
            ctx.queueEvent(win.id(), wb::KeyEvent{k, true});
            ctx.update(0);
            return tf.textInputArea()->cursorX;
        };
        for (const char* raw : {"AB cd 12 (EF)", "ab CD, 34 ef", "\u0633\u0644\u0627\u0645 12 ab", "A\u05B8B c",
                                "ab\u200E cd\u200E", "\u200FA\u200Eb C\u200F"}) {
            CAPTURE(raw);
            tf.setText(bidiText(raw));
            for (int i = 0; i < 20; ++i) press(wb::Key::Left);
            std::vector<float> xs{tf.textInputArea()->cursorX};
            CHECK(xs.front() == 0);
            for (float x = press(wb::Key::Right); x != xs.back(); x = press(wb::Key::Right)) {
                CHECK(x > xs.back());
                xs.push_back(x);
                REQUIRE(xs.size() < 20);
            }
            CHECK(xs.size() >= 5);
            for (std::size_t i = xs.size() - 1; i > 0; --i) CHECK(press(wb::Key::Left) == doctest::Approx(xs[i - 1]));
            CHECK(press(wb::Key::Left) == doctest::Approx(0));
        }
        // A blank typed at the end moves the letters, not the caret: they stay off it.
        const auto leftmost = [&] {
            const wb::DrawList& dl = ctx.paintWindow(win);
            float x = 1e6f;
            for (const auto& c : dl.commands)
                if (c.effect == wb::Effect::Textured)
                    for (std::uint32_t i = 0; i < c.indexCount; ++i)
                        x = std::min(x, dl.vertices[dl.indices[c.indexOffset + i]].pos.x);
            return x;
        };
        tf.setText(bidiText("AB"));
        ctx.update(0);
        const float before = leftmost();
        tf.setText(bidiText("AB "));
        ctx.update(0);
        press(wb::Key::End);
        CHECK(tf.textInputArea()->cursorX == 0);
        const float blank = press(wb::Key::Right);
        CHECK(blank > 2);
        CHECK(std::fabs(leftmost() - before - blank) <= 1.5f);
    }
}

TEST_CASE("a mnemonic's line is as wide as its letter and under it, with letter spacing") {
    wb::Context ctx;
    auto& fs = wb::text::install(ctx);
    fs.addFont("Inter", wb::test::hebrewFont());
    ctx.setAppleModifiers(false);
    auto& win = ctx.createWindow({.size = {9000, 100}});
    auto& bar = win.root().add<wb::Column>().add<wb::MenuBar>();
    struct Title {
        std::string text;
        std::size_t at, length;
    };
    std::vector<Title> titles;
    // Every letter of each label in turn.
    for (const char* label : {"open", "ABC", "ab CDE", "ABC def", "ab CD ef GH", "AB cd EF gh", "A 12 b", "a 1 B"}) {
        const std::string text = bidiText(label);
        for (std::size_t i = 0; i < text.size();) {
            const std::size_t next = wb::detail::nextGrapheme(text, i);
            if (text[i] != ' ') {
                bar.addMenu(text.substr(0, i) + "&" + text.substr(i));
                titles.push_back({text, i, next - i});
            }
            i = next;
        }
    }
    for (const float spacing : {0.f, 3.f, -1.f}) {
        CAPTURE(spacing);
        std::vector<wb::MenuBarItem*> items;
        for (const auto& c : bar.children())
            if (auto* it = dynamic_cast<wb::MenuBarItem*>(c.get())) items.push_back(it);
        REQUIRE(items.size() == titles.size());
        for (wb::MenuBarItem* it : items) it->setStylePatch(wb::StylePatch{.letterSpacing = spacing});
        ctx.update(0);
        if (!bar.mnemonicsShown()) {
            ctx.queueEvent(win.id(), wb::KeyEvent{wb::Key::F10, true, false, {}});
            ctx.queueEvent(win.id(), wb::KeyEvent{wb::Key::F10, false, false, {}});
            ctx.update(0);
        }
        REQUIRE(bar.mnemonicsShown());
        const auto lines =
            wb::test::mnemonicLines(ctx.paintWindow(win), items[0]->style().foreground);
        REQUIRE(lines.size() == items.size());
        for (std::size_t i = 0; i < items.size(); ++i) {
            const Title& t = titles[i];
            CAPTURE(t.text);
            CAPTURE(t.at);
            const float size = items[i]->style().fontSize;
            const std::string letter = t.text.substr(t.at, t.length);
            // Where the letter's glyph is, less its place in the room of the letter alone.
            const auto run = fs.shapeFor(t.text, {"Inter"}, size, 1, {.letterSpacing = spacing});
            const auto alone = fs.shapeFor(letter, {"Inter"}, size, 1, {});
            const auto k = static_cast<std::size_t>(std::ranges::find(run.clusters, t.at) - run.clusters.begin());
            REQUIRE(k < run.dst.size());
            const float left = items[i]->bounds().x + items[i]->style().padding.left;
            CHECK(std::fabs(lines[i].x - (left + run.dst[k].x - alone.dst[0].x)) <= 1.01f);
            float advance = 0;
            for (const auto& g : fs.shapeLine(t.text, "Inter", size, 1))
                if (g.cluster == t.at) advance += g.advance;
            CHECK(lines[i].w == doctest::Approx(advance).epsilon(0.02));
        }
    }
}
