// Lines in reading order with real fonts: Hebrew, Arabic, numbers, brackets and Latin words. The
// expected orders are worked out by hand from the rules of UAX #9 (see bidi_support.hpp for how the
// text is written).
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#include "bidi_support.hpp"
#include "text_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/text.hpp"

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
                          "see AB 12, CD now", "  AB  ", "AB\tcd\tE", "-> AB ->", "", "a", "A"}) {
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

TEST_CASE("left-to-right text is laid out as before") {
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
