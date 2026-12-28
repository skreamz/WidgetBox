// Rich text in reading order with real fonts: a paragraph's runs are ordered together. Text is written
// as in bidi_support.hpp, a capital letter for a Hebrew one.
#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#include "bidi_support.hpp"
#include "text_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/text.hpp"

using wb::GlyphRun;
using wb::TextDirection;
using wb::TextOptions;
using wb::TextRun;
using wb::test::bidiText;
using wb::test::shownLines;

namespace {

constexpr wb::Color kRed{255, 0, 0, 255};

// The runs of one text, with the strings they view (which a copy shares).
struct Runs {
    std::vector<std::shared_ptr<const std::string>> texts;
    std::vector<TextRun> runs;
    std::string all;  // laid end to end

    Runs& add(std::string_view s, float size = 16) {
        texts.push_back(std::make_shared<const std::string>(bidiText(s)));
        TextRun r;
        r.utf8 = *texts.back();
        r.font = {"Inter"};
        r.size = size;
        runs.push_back(r);
        all += *texts.back();
        return *this;
    }
    Runs& red(std::string_view s) {
        add(s);
        runs.back().color = kRed;
        return *this;
    }
    Runs& line(std::string_view s) {
        add(s);
        runs.back().underline = true;
        return *this;
    }
    Runs& item(wb::Size box) {
        TextRun r;
        r.font = {"Inter"};
        r.size = 16;
        r.inlineBox = box;
        runs.push_back(r);
        return *this;
    }
};

struct Fonts {
    wb::Context ctx;
    wb::text::FontSystem fs{ctx};
    Fonts() {
        fs.addFont("Inter", wb::test::hebrewFont());
        fs.addFont("Inter", wb::test::arabicFont());
        fs.addFont("Hebrew", wb::test::hebrewFont());
    }
    GlyphRun rich(const Runs& r, const TextOptions& o = {}, float scale = 1) {
        return fs.shapeRunsFor(r.runs, scale, o);
    }
    GlyphRun base(const Runs& r, const TextOptions& o = {}, float scale = 1) {
        return fs.FontProvider::shapeRunsFor(r.runs, scale, o);
    }
    GlyphRun plain(std::string_view s, const TextOptions& o = {}) {
        return fs.shapeFor(bidiText(s), {"Inter"}, 16, 1, o);
    }
    std::vector<std::string> lines(const Runs& r, const TextOptions& o = {}) { return shownLines(r.all, rich(r, o)); }
    float width(std::string_view s) {
        const std::string text = bidiText(s);
        float w = 0;
        for (const wb::CaretStop& c : fs.caretStops(text, "Inter", 16, 1)) w = std::max({w, c.x, c.before});
        return w;
    }
};

using Lines = std::vector<std::string>;

// The same glyphs at the same places, but for rounding to the pixel.
void checkSamePlaces(const GlyphRun& a, const GlyphRun& b, float tolerance = 1.01f) {
    CHECK(a.lineCount == b.lineCount);
    CHECK(a.elided == b.elided);
    CHECK(a.size.w == doctest::Approx(b.size.w));
    CHECK(a.size.h == doctest::Approx(b.size.h));
    REQUIRE(a.clusters == b.clusters);
    for (std::size_t i = 0; i < a.dst.size(); ++i) {
        CAPTURE(i);
        CHECK(std::fabs(a.dst[i].x - b.dst[i].x) <= tolerance);
        CHECK(std::fabs(a.dst[i].y - b.dst[i].y) <= tolerance);
    }
}

// The quads whose cluster is in [from, to): their left and right edges.
struct Extent {
    float lo = 1e9f, hi = -1e9f;
};
Extent extent(const GlyphRun& g, std::size_t from, std::size_t to) {
    Extent e;
    for (std::size_t i = 0; i < g.dst.size(); ++i) {
        if (g.clusters[i] < from || g.clusters[i] >= to) continue;
        e.lo = std::min(e.lo, g.dst[i].x);
        e.hi = std::max(e.hi, g.dst[i].x + g.dst[i].w);
    }
    return e;
}

}  // namespace

TEST_CASE("rich bidi: the direction is the paragraph's, not each run's") {
    Fonts f;
    CHECK(f.lines(Runs{}.add("AB ").red("cd").add(" EF")) == Lines{"FEcdBA"});
    CHECK(f.lines(Runs{}.add("ab ").red("CD").add(" ef")) == Lines{"abDCef"});
    // The first letter that has a direction can stand in a later run.
    CHECK(f.lines(Runs{}.red("12").add(" - ").add("AB cd")) == Lines{"cdBA-12"});
    CHECK(f.lines(Runs{}.add("ab ").red("CD").add(" EF")) == Lines{"abFEDC"});
    // Each paragraph has its own, wherever the line break stands.
    CHECK(f.lines(Runs{}.add("AB\nc").red("d E").add("F\n").add("GH i")) == Lines{"BA", "cdFE", "iHG"});
    // Forced.
    CHECK(f.lines(Runs{}.add("AB ").red("cd"), {.direction = TextDirection::LeftToRight}) == Lines{"BAcd"});
    CHECK(f.lines(Runs{}.add("ab").red("."), {.direction = TextDirection::RightToLeft}) == Lines{".ab"});
    CHECK(f.lines(Runs{}.add("AB").red("cd"), {.singleRun = true}) == Lines{"ABcd"});
    // Clusters and colours stay with their glyphs.
    const GlyphRun g = f.rich(Runs{}.add("AB ").red("cd"));
    CHECK(g.clusters == std::vector<std::uint32_t>{5, 6, 2, 0});
    CHECK(g.colors == std::vector<std::optional<wb::Color>>{kRed, kRed, std::nullopt, std::nullopt});
}

TEST_CASE("rich bidi: a word in two colours stands as in one") {
    Fonts f;
    checkSamePlaces(f.rich(Runs{}.add("SH").red("ALOM")), f.plain("SHALOM"));
    checkSamePlaces(f.base(Runs{}.add("SH").red("ALOM")), f.plain("SHALOM"));
    checkSamePlaces(f.rich(Runs{}.add("ab SH").red("ALOM 12").add("3 cd")), f.plain("ab SHALOM 123 cd"));
    // A number styled alone, and a bracket that closes in another run.
    CHECK(f.lines(Runs{}.add("AB ").red("12.5").add(" CD")) == Lines{"DC12.5BA"});
    CHECK(f.lines(Runs{}.add("AB ").red("1").add("23 CD")) == Lines{"DC123BA"});
    checkSamePlaces(f.rich(Runs{}.add("A (").red("bc").add(") D")), f.plain("A (bc) D"));

    // Arabic letters keep their joined shapes over the edges, also beside an empty run.
    const std::string_view word = "\u0628\u0628\u0628 12";
    const GlyphRun whole = f.plain(word);
    const GlyphRun split = f.rich(Runs{}.add("\u0628").add("").red("\u0628").add("\u0628 ").red("12"));
    checkSamePlaces(split, whole, 0.01f);
    CHECK(split.uv == whole.uv);
    // An item between them parts them.
    const GlyphRun apart = f.rich(Runs{}.add("\u0628").item({4, 4}).add("\u0628"));
    const GlyphRun alone = f.plain("\u0628");
    REQUIRE(apart.dst.size() == 2 * alone.dst.size());
    CHECK(apart.dst[0].w == alone.dst[0].w);
}

TEST_CASE("rich bidi: each wrapped line is ordered alone") {
    Fonts f;
    const auto wrap = [&](std::string_view first) { return TextOptions{.maxWidth = f.width(first) + 1, .wrap = true}; };
    CHECK(f.lines(Runs{}.add("ab C").red("D E").add("F gh"), wrap("ab CD")) == Lines{"abDC", "FEgh"});
    CHECK(f.lines(Runs{}.add("AB c").red("d ef").add(" GH"), wrap("AB cd")) == Lines{"cdBA", "HGef"});
    // A run that a line cuts in the middle of a level, with letter spacing too.
    for (const float spacing : {0.0f, 3.0f, -1.0f}) {
        CAPTURE(spacing);
        for (const char* s : {"ab CDEF GH IJ", "AB cdef gh ij KL", "AB 12 cd EF", "AB CD EF"})
            for (float w = 20; w < 120; w += 9) {
                CAPTURE(s);
                CAPTURE(w);
                const TextOptions o{.maxWidth = w, .wrap = true, .letterSpacing = spacing};
                checkSamePlaces(f.rich(Runs{}.add(s), o), f.plain(s, o));
                checkSamePlaces(f.base(Runs{}.add(s), o), f.plain(s, o));
            }
    }
}

TEST_CASE("rich bidi: an inline item is neutral and moves with its neighbours") {
    Fonts f;
    const wb::Size box{20, 10};
    // Between Hebrew words of a left-to-right line it stands between them as they are shown.
    const GlyphRun g = f.rich(Runs{}.add("a BC").item(box).add("DE f"));
    REQUIRE(g.inlineBoxes.size() == 1);
    const wb::Rect r = g.inlineBoxes[0].rect;
    CHECK(r.w == box.w);
    CHECK(extent(g, 6, 10).hi <= r.x + 1);        // DE at its left
    CHECK(extent(g, 2, 6).lo >= r.x + r.w - 1);   // BC at its right
    // At the end of the Hebrew it follows the paragraph.
    const GlyphRun e = f.rich(Runs{}.add("a BC").item(box).add(" f"));
    CHECK(e.inlineBoxes.at(0).rect.x >= extent(e, 2, 6).hi - 1);
    // It opens a right-to-left line at the right.
    const GlyphRun first = f.rich(Runs{}.item(box).add("AB"));
    CHECK(first.inlineBoxes.at(0).rect.x >= extent(first, 0, 4).hi - 1);
    CHECK(first.inlineBoxes[0].rect.x + box.w <= first.size.w + 0.01f);
    // The boxes are in run order, whatever the order on the line; clusters do not count them.
    const GlyphRun two = f.rich(Runs{}.add("A").item(box).add("B").item({8, 8}).add("C"));
    REQUIRE(two.inlineBoxes.size() == 2);
    CHECK(two.inlineBoxes[0].run == 1);
    CHECK(two.inlineBoxes[1].run == 3);
    CHECK(two.inlineBoxes[0].rect.x > two.inlineBoxes[1].rect.x);
    CHECK(two.clusters == std::vector<std::uint32_t>{4, 2, 0});
    // One alone has the direction it is given.
    CHECK(f.rich(Runs{}.item(box), {.direction = TextDirection::RightToLeft}).inlineBoxes.at(0).rect.x == 0);
}

TEST_CASE("rich bidi: underlines cover the underlined glyphs only") {
    Fonts f;
    // The underlined run is shown in two parts, with another run between them.
    for (const bool own : {true, false}) {
        CAPTURE(own);
        const auto shape = [&](const Runs& r) { return own ? f.rich(r) : f.base(r); };
        const Runs parts = Runs{}.add("AB c").line("d EF").add(" gh");  // shown gh FE cd BA
        const GlyphRun g = shape(parts);
        REQUIRE(g.underlines.size() == 2);
        std::vector<wb::Rect> u{g.underlines[0].rect, g.underlines[1].rect};
        std::ranges::sort(u, {}, &wb::Rect::x);
        for (std::size_t i = 0; i < g.dst.size(); ++i) {
            const float centre = g.dst[i].x + g.dst[i].w / 2;
            const bool under = (centre > u[0].x && centre < u[0].x + u[0].w) ||
                               (centre > u[1].x && centre < u[1].x + u[1].w);
            CAPTURE(g.clusters[i]);
            CHECK(under == (g.clusters[i] >= 6 && g.clusters[i] < 12));
        }
        // Parts that touch are one, over the whole line here: letter spacing between them too.
        for (const char* s : {"AB cd 12 EF", "ab CD ef", "AB\tcd E", "AB\u200F12"}) {
            CAPTURE(s);
            const GlyphRun one = shape(Runs{}.line(s));
            REQUIRE(one.underlines.size() == 1);
            CHECK(one.underlines[0].rect.x == doctest::Approx(0));
            CHECK(one.underlines[0].rect.w == doctest::Approx(f.width(s)));
        }
        const GlyphRun spaced = own ? f.rich(Runs{}.line("AB cd EF"), {.letterSpacing = 3})
                                    : f.base(Runs{}.line("AB cd EF"), {.letterSpacing = 3});
        REQUIRE(spaced.underlines.size() == 1);
        CHECK(spaced.underlines[0].rect.w == doctest::Approx(f.width("AB cd EF") + 7 * 3));
        // The blank that ends the run is left out, at its left here.
        const GlyphRun blank = shape(Runs{}.line("AB ").add("CD"));
        REQUIRE(blank.underlines.size() == 1);
        CHECK(blank.underlines[0].rect.w == doctest::Approx(f.width("AB")));
        CHECK(blank.underlines[0].rect.x == doctest::Approx(f.width("CD ")));
    }
}

TEST_CASE("rich bidi: ellipsis and alignment of a right-to-left line") {
    Fonts f;
    const float dots = f.width("\u2026");
    const auto elide = [&](std::string_view kept) {
        return TextOptions{.maxWidth = f.width(kept) + dots + 1, .elide = true};
    };
    for (const float spacing : {0.0f, 2.0f}) {
        CAPTURE(spacing);
        TextOptions o = elide("SHAL");
        o.letterSpacing = spacing;
        checkSamePlaces(f.rich(Runs{}.add("SHALOM OLAM"), o), f.plain("SHALOM OLAM", o));
    }
    const TextOptions o = elide("AB cde");
    const Runs r = Runs{}.add("AB ").add("cdefghijk").red(" L");
    const GlyphRun g = f.rich(r, o);
    CHECK(g.elided);
    checkSamePlaces(g, f.plain("AB cdefghijk L", o));
    // It takes the colour of the line's last run in text order, and stands at the left.
    REQUIRE(g.dst.size() == 6);
    CHECK(g.dst[0].x < g.dst[1].x);
    CHECK(g.clusters[0] == 8);
    CHECK(g.colors[0] == kRed);
    // At the right of a left-to-right line, whatever it ends in.
    const GlyphRun l = f.rich(Runs{}.add("ab ").red("CDEFGHIJK"), elide("ab CDE"));
    CHECK(shownLines(bidiText("ab CDEFGHIJK"), l) == Lines{"abEDCF"});

    // Alignment places the line in the widest one's width; Start stays the left.
    const Runs two = Runs{}.add("AB c").red("d EF\n").add("GH");
    const GlyphRun start = f.rich(two), end = f.rich(two, {.align = wb::Align::End}),
                   centre = f.rich(two, {.align = wb::Align::Center});
    const Extent s = extent(start, 12, 20), e = extent(end, 12, 20), c = extent(centre, 12, 20);
    CHECK(s.lo < 3);
    CHECK(e.hi > end.size.w - 3);
    CHECK(std::fabs((c.lo + c.hi) / 2 - centre.size.w / 2) < 2);
    CHECK(std::fabs(extent(start, 0, 11).lo - extent(end, 0, 11).lo) <= 1);
}

TEST_CASE("rich bidi: tabs, trailing blanks and a single run are as in plain text") {
    Fonts f;
    for (const char* s : {"A\tB", "ab CD\tef", "AB cd\tEF\t12", "\tAB", "AB\t", "AB ", "ab CD ", "AB \tcd"}) {
        CAPTURE(s);
        checkSamePlaces(f.rich(Runs{}.add(s)), f.plain(s));
        checkSamePlaces(f.base(Runs{}.add(s)), f.plain(s));
        for (const TextDirection d : {TextDirection::LeftToRight, TextDirection::RightToLeft}) {
            const TextOptions o{.direction = d, .singleRun = true};
            checkSamePlaces(f.rich(Runs{}.add(s), o), f.plain(s, o));
        }
    }
}

TEST_CASE("rich bidi: one run is laid out as plain text") {
    Fonts f;
    std::mt19937 rng(31);
    const std::vector<std::string> parts = {"A", "B", "CD", "a", "bc", "->", " ", " ", "12", "3.5", "(", ")", ",",
                                            "\u0628", "\u0644\u0627", "\u0661", "\u200F", "\u202E", "\u202C", "\n"};
    for (int n = 0; n < 1000; ++n) {
        std::string s;
        for (std::size_t k = 1 + rng() % 14; k > 0; --k) s += parts[rng() % parts.size()];
        TextOptions o{.maxWidth = 20 + static_cast<float>(rng() % 100)};
        o.wrap = rng() % 2 == 0;
        o.elide = !o.wrap;
        o.maxLines = static_cast<int>(rng() % 3);
        o.letterSpacing = static_cast<float>(rng() % 4) - 1;
        o.direction = static_cast<TextDirection>(rng() % 3);
        CAPTURE(s);
        CAPTURE(o.maxWidth);
        CAPTURE(o.wrap);
        CAPTURE(o.maxLines);
        CAPTURE(o.letterSpacing);
        CAPTURE(static_cast<int>(o.direction));
        checkSamePlaces(f.rich(Runs{}.add(s), o), f.plain(s, o));
    }
}

TEST_CASE("rich bidi: a run of what has no width gets no letter spacing") {
    Fonts f;
    for (const float spacing : {3.0f, -1.0f})
        for (const TextDirection d : {TextDirection::LeftToRight, TextDirection::RightToLeft})
            for (const bool wrap : {false, true}) {
                CAPTURE(spacing);
                CAPTURE(static_cast<int>(d));
                CAPTURE(wrap);
                TextOptions o{.letterSpacing = spacing, .direction = d};
                if (wrap) {
                    o.maxWidth = 40;
                    o.wrap = true;
                }
                const Runs bare = Runs{}.line("ab").line("cd ").item({8, 8}).line("AB").line("CD");
                // Neither changes the order: a non-joiner, and the end of an isolate that never began.
                for (const char* mark : {"\u200C", "\u2069"}) {
                    Runs marked;
                    marked.add(mark).line("ab").add(mark).line("cd ").item({8, 8}).add(mark).line("AB");
                    marked.add(mark).add(mark).line("CD").add(mark);
                    for (const bool own : {true, false}) {
                        CAPTURE(own);
                        const GlyphRun a = own ? f.rich(marked, o) : f.base(marked, o),
                                       b = own ? f.rich(bare, o) : f.base(bare, o);
                        CHECK(a.size.w == b.size.w);
                        CHECK(a.lineCount == b.lineCount);
                        REQUIRE(a.dst.size() == b.dst.size());
                        for (std::size_t i = 0; i < a.dst.size(); ++i)
                            CHECK(std::fabs(a.dst[i].x - b.dst[i].x) <= 1.01f);
                        REQUIRE(a.inlineBoxes.size() == 1);
                        CHECK(a.inlineBoxes[0].rect.x == doctest::Approx(b.inlineBoxes[0].rect.x));
                    }
                }
            }
    // The tab before a mark ends at its stop, and so does the underline.
    const float stop = f.fs.caretStops("\t", "Inter", 16, 1).back().x;
    for (const float spacing : {0.0f, 3.0f}) {
        const Runs tab = Runs{}.line("i\t\u200C");
        for (const GlyphRun& g : {f.rich(tab, {.letterSpacing = spacing}), f.base(tab, {.letterSpacing = spacing})}) {
            REQUIRE(g.underlines.size() == 1);
            CHECK(g.underlines[0].rect.w == doctest::Approx(stop));
        }
    }
}

TEST_CASE("rich bidi: an ellipsis after a dropped line break names the break") {
    Fonts f;
    const TextOptions o{.maxLines = 1};
    for (const char* s : {"ab\ncd", "AB\ncd", "\nab"}) {
        CAPTURE(s);
        const auto brk = static_cast<std::uint32_t>(bidiText(s).find('\n'));
        for (const GlyphRun& g : {f.plain(s, o), f.rich(Runs{}.add(s), o), f.base(Runs{}.add(s), o)}) {
            CHECK(g.elided);
            CHECK(std::ranges::count(g.clusters, brk) == 1);
            CHECK(std::ranges::max(g.clusters) == brk);
        }
    }
    // Also when the break stands in a later run, or an item before it.
    CHECK(f.rich(Runs{}.add("ab").add("\ncd"), o).clusters == std::vector<std::uint32_t>{0, 1, 2});
    CHECK(f.rich(Runs{}.add("ab").item({4, 4}).add("\ncd"), o).clusters == std::vector<std::uint32_t>{0, 1, 2});
}

TEST_CASE("rich bidi: the default backend agrees with FontSystem on random mixes") {
    Fonts f;
    std::mt19937 rng(77);
    // No Arabic letters: only FontSystem joins them over the edges of runs.
    const std::vector<std::string> parts = {"A",  "B", "CD", "a",      "bc",     "fi",     "->",     " ",  " ", "12",
                                            "3.", "(", ")",  "\u0661", "\u200F", "\u202E", "\u202C", "\t", "\n"};
    for (int n = 0; n < 600; ++n) {
        Runs r;
        std::string shown;
        for (std::size_t k = 1 + rng() % 5; k > 0; --k) {
            std::string s;
            for (std::size_t j = rng() % 6; j > 0; --j) s += parts[rng() % parts.size()];
            if (s.empty()) {
                r.item({6 + static_cast<float>(rng() % 10), 12});
                shown += "[]";
            } else {
                r.add(s, 14 + static_cast<float>(rng() % 3) * 2);
                shown += "[" + s + "]";
                if (rng() % 3 == 0) r.runs.back().font.family = "Hebrew";
                if (rng() % 2 == 0) r.runs.back().color = kRed;
                r.runs.back().underline = rng() % 2 == 0;
            }
        }
        TextOptions o;
        if (rng() % 2 == 0) o.maxWidth = 20 + static_cast<float>(rng() % 100);
        o.wrap = rng() % 2 == 0;
        o.elide = rng() % 2 == 0;
        o.maxLines = static_cast<int>(rng() % 3);
        o.letterSpacing = static_cast<float>(rng() % 4) * 1.5f - 1.5f;
        o.align = static_cast<wb::Align>(rng() % 3);
        o.direction = static_cast<TextDirection>(rng() % 3);
        const float scale = rng() % 2 == 0 ? 1.0f : 1.5f;
        CAPTURE(shown);
        CAPTURE(n);
        const GlyphRun a = f.rich(r, o, scale), b = f.base(r, o, scale);
        checkSamePlaces(a, b, 1 / scale + 0.01f);
        CHECK(a.colors == b.colors);
        REQUIRE(a.underlines.size() == b.underlines.size());
        for (std::size_t i = 0; i < a.underlines.size(); ++i) {
            CHECK(std::fabs(a.underlines[i].rect.x - b.underlines[i].rect.x) < 0.01f);
            CHECK(std::fabs(a.underlines[i].rect.w - b.underlines[i].rect.w) < 0.01f);
            CHECK(a.underlines[i].color == b.underlines[i].color);
        }
        REQUIRE(a.inlineBoxes.size() == b.inlineBoxes.size());
        CHECK(std::ranges::is_sorted(a.inlineBoxes, {}, &wb::InlineBox::run));
        for (std::size_t i = 0; i < a.inlineBoxes.size(); ++i) {
            CHECK(a.inlineBoxes[i].run == b.inlineBoxes[i].run);
            CHECK(std::fabs(a.inlineBoxes[i].rect.x - b.inlineBoxes[i].rect.x) < 0.01f);
        }
        // Decorations lie under their glyphs, in both.
        const auto plainA = f.fs.shapeRunsVariantFor(r.runs, scale, o, {});
        const auto plainB = f.fs.FontProvider::shapeRunsVariantFor(r.runs, scale, o, {});
        REQUIRE(plainA);
        REQUIRE(plainB);
        CHECK(plainA->dst == a.dst);
        CHECK(plainB->dst == b.dst);
        const auto wide = f.fs.shapeRunsVariantFor(r.runs, scale, o, {2, 0});
        REQUIRE(wide);
        CHECK(wide->clusters == a.clusters);
        CHECK(wide->underlines == a.underlines);
        CHECK(wide->size == a.size);
    }
}

TEST_CASE("rich bidi: left-to-right rich text is laid out as before") {
    // The values of commit 42a5bbe5, the last one that ordered each run alone, at scale 1.
    // "Mix" is Noto Sans Hebrew, then Inter: its Latin letters fall back.
    struct Quad {
        std::uint32_t cluster;
        double x, y;
    };
    struct Box {
        double x, y, w, h;
    };
    struct Case {
        std::vector<TextRun> runs;
        TextOptions options;
        wb::Size size;
        int lines;
        std::vector<Quad> quads;
        std::vector<Box> underlines, items;
    };
    const auto run = [](std::string_view t, float size = 16, std::string_view family = "Inter", int weight = 400) {
        TextRun r;
        r.utf8 = t;
        r.font = {family, weight};
        r.size = size;
        return r;
    };
    const auto lined = [&](std::string_view t) {
        TextRun r = run(t);
        r.underline = true;
        return r;
    };
    const auto box = [&](float w, float h) {
        TextRun r = run("");
        r.inlineBox = {w, h};
        return r;
    };
    const std::vector<Case> cases = {
        {{run("A"), run("V", 16, "Inter", 700), run("A -"), run("> b", 20)},
         {},
         {77, 25}, 1,
         {{0, 0, 8}, {1, 11, 8}, {2, 22, 8}, {4, 39, 13}, {5, 47, 9}, {7, 65, 6}},
         {}, {}},
        {{run("one "), lined("two three "), run("four")},
         {.maxWidth = 80, .wrap = true, .align = wb::Align::End},
         {75, 40}, 2,
         {{0, 15, 7}, {1, 24, 7}, {2, 34, 7}, {4, 47, 5}, {5, 53, 7}, {6, 66, 7}, {8, 0, 25}, {9, 7, 24},
          {10, 16, 27}, {11, 22, 27}, {12, 31, 27}, {14, 44, 24}, {15, 50, 27}, {16, 60, 27}, {17, 69, 27}},
         {{47.125, 18, 27.875, 1}, {0.828125, 38, 39.125, 1}}, {}},
        {{run("ab\tc", 12), lined("d\te"), box(10, 24), run(" f1", 16, "Mix")},
         {.letterSpacing = 2},
         // Not that commit's: its tabs left the letter spacing out and ended beside their stops.
         {98, 29}, 1,
         {{0, 0, 17}, {1, 9, 15}, {3, 27, 17}, {4, 36, 12}, {6, 54, 15}, {8, 83, 12}, {9, 92, 12}},
         {{35.8594, 26, 27.3281, 1}}, {{65.1875, 0, 10, 24}}},
        {{run("Hello "), lined("wide world"), box(8, 8)},
         {.maxWidth = 90, .elide = true},
         {84, 20}, 1,
         {{0, 1, 4}, {1, 12, 7}, {2, 22, 4}, {3, 26, 4}, {4, 29, 7}, {6, 43, 7}, {7, 56, 4}, {8, 60, 4},
          {9, 71, 13}},
         {{43.0625, 18, 26.7656, 1}}, {}},
        {{lined("a b "), run("c\nd e"), run("f g h", 12)},
         {.maxWidth = 40, .wrap = true, .letterSpacing = -1, .lineHeight = 1.5f, .maxLines = 3,
          .align = wb::Align::Center},
         {34, 83}, 3,
         {{0, 1, 12}, {2, 13, 9}, {4, 25, 12}, {6, 0, 39}, {8, 13, 42}, {9, 20, 42}, {11, 27, 44}, {13, 14, 67}},
         {{0.539062, 23, 21.2812, 1}}, {}},
    };
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    fs.addFont("Mix", wb::test::hebrewFont());
    fs.addFont("Mix", wb::text::interRegular());
    const auto near = [](double a, double b) { return std::fabs(a - b) < 0.05; };
    const auto checkBox = [&](const wb::Rect& r, const Box& b) {
        CHECK(near(r.x, b.x));
        CHECK(near(r.y, b.y));
        CHECK(near(r.w, b.w));
        CHECK(near(r.h, b.h));
    };
    for (std::size_t n = 0; n < cases.size(); ++n) {
        CAPTURE(n);
        const Case& c = cases[n];
        const GlyphRun g = fs.shapeRunsFor(c.runs, 1, c.options);
        CHECK(near(g.size.w, c.size.w));
        CHECK(near(g.size.h, c.size.h));
        CHECK(g.lineCount == c.lines);
        REQUIRE(g.dst.size() == c.quads.size());
        for (std::size_t i = 0; i < c.quads.size(); ++i) {
            CAPTURE(i);
            CHECK(g.clusters[i] == c.quads[i].cluster);
            CHECK(near(g.dst[i].x, c.quads[i].x));
            CHECK(near(g.dst[i].y, c.quads[i].y));
        }
        REQUIRE(g.underlines.size() == c.underlines.size());
        for (std::size_t i = 0; i < c.underlines.size(); ++i) checkBox(g.underlines[i].rect, c.underlines[i]);
        REQUIRE(g.inlineBoxes.size() == c.items.size());
        for (std::size_t i = 0; i < c.items.size(); ++i) checkBox(g.inlineBoxes[i].rect, c.items[i]);
    }
}

TEST_CASE("rich bidi: plain text is elided where rich text is") {
    Fonts f;
    for (const char* s : {
             "hello wide world", "hello\nwide wide world", "a wide world\nab", "A WIDE WORLD", "ab CDEF ghi",
             "\u0915\u094D\u09374.5",             // one character, in no font: a box for each part
             "ab\u0915\u094D\u0937 \u0915\u094D\u0937",
             "\u0915\u094D\u0937\u0915\u094D\u0937\nab",
             "AB\U0001F3FDCD", "e\u0301e\u0301e\u0301e\u0301",
         })
        for (int lines = 0; lines <= 3; ++lines)
            for (int width = 2; width < 130; width += 3) {
                TextOptions o{.maxWidth = static_cast<float>(width), .maxLines = lines};
                for (const bool wrap : {false, true}) {
                    o.wrap = wrap;
                    o.elide = lines == 0;
                    CAPTURE(s);
                    CAPTURE(lines);
                    CAPTURE(width);
                    CAPTURE(wrap);
                    const GlyphRun plain = f.plain(s, o);
                    checkSamePlaces(f.rich(Runs{}.add(s), o), plain);
                    checkSamePlaces(f.base(Runs{}.add(s), o), plain);
                }
            }
    // The ellipsis takes the place of a whole character, also of one that two runs share.
    const TextOptions one{.maxWidth = f.width("a\u1100") + f.width("\u2026") + 1, .maxLines = 1};
    const GlyphRun shared = f.rich(Runs{}.add("a\u1100").red("\u1161bcd"), one);
    CHECK(shared.clusters == std::vector<std::uint32_t>{0, 1});
}

TEST_CASE("rich bidi: a long run costs about the same in many lines as in one") {
    Fonts f;
    const auto quickest = [](auto&& layout) {
        double best = 1e9;
        for (int i = 0; i < 2; ++i) {
            const auto t0 = std::chrono::steady_clock::now();
            CHECK_FALSE(layout().dst.empty());
            best = std::min(best, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
        }
        return best;
    };
    const TextOptions many{.maxWidth = 200, .wrap = true}, one{.maxWidth = 1e8f, .wrap = true};
    for (const std::string words : {"some words and more ", "SOME WORDS AND MORE "}) {
        CAPTURE(words);
        std::string s;
        while (s.size() < 100000) s += words;
        const Runs runs = Runs{}.add(s);
        CHECK(f.rich(runs, many).lineCount > 1000);
        // Lines that each look at all of the run's glyphs take ten times as long.
        CHECK(quickest([&] { return f.rich(runs, many); }) < 3 * quickest([&] { return f.rich(runs, one); }));
        if (words[0] == 's')
            CHECK(quickest([&] { return f.base(runs, many); }) < 3 * quickest([&] { return f.base(runs, one); }));
    }
}
