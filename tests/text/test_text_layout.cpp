#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>
#include <string_view>

#include "layout.hpp"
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
    for (float sc : {0.f, -1.f, std::nanf(""), INFINITY}) {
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
    // NaN is unbounded, and maxWidth <= 0 with wrap gives one word per line (never breaking one).
    CHECK(fs.measure("ab cd", "Inter", 16, 1, {.maxWidth = std::nanf(""), .wrap = true}).h == 20);
    CHECK(fs.measure("abc", "Inter", 16, 1, {.maxWidth = 0, .wrap = true}).h == 20);
    CHECK(fs.measure("ab cd", "Inter", 16, 1, {.maxWidth = 0, .wrap = true}).h == 40);
    CHECK(fs.measure("ab cd", "Inter", 16, 1, {.maxWidth = 0, .wrap = true}).w ==
          std::max(fs.measure("ab", "Inter", 16, 1, {}).w, fs.measure("cd", "Inter", 16, 1, {}).w));
}
TEST_CASE("measure elides a single line to fit") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    auto m = fs.measure("Hello world", "Inter", 16, 1, {.maxWidth = 60, .elide = true});
    CHECK(m.w == 53);  // "Hello" 38.56 + U+2026 13.83, trailing space trimmed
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
    auto cap = fs.measure("A", "Inter", 8192, 1, {});
    CHECK(m.w == cap.w);
    CHECK(m.h == cap.h);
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

namespace {
struct Rig {
    FT_Library lib = nullptr;
    std::vector<std::byte> inter, heb;
    std::unique_ptr<wb::text::detail::Face> fInter, fHeb;
    Rig() {
        FT_Init_FreeType(&lib);
        inter.assign(wb::text::interRegular().begin(), wb::text::interRegular().end());
        heb = wb::test::hebrewFont();
        fInter = wb::text::detail::Face::load(lib, inter);
        fHeb = wb::text::detail::Face::load(lib, heb);
    }
    ~Rig() {
        fInter.reset();
        fHeb.reset();
        FT_Done_FreeType(lib);
    }
};
}  // namespace

TEST_CASE("layoutText: wrapped Hebrew keeps trailing spaces off the line and within maxWidth") {
    Rig r;
    wb::text::detail::Face* chain[] = {r.fHeb.get()};
    std::string_view one = "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D";
    const std::string text = std::string(one) + " " + std::string(one) + " " + std::string(one);
    const float w1 = wb::text::detail::layoutText(chain, one, 16, INFINITY, false, false).width;
    const float maxW = w1 + 1;
    auto l = wb::text::detail::layoutText(chain, text, 16, maxW, true, false);
    CHECK(l.lineCount == 3);
    float lo = 1e9f, hi = 0;
    for (auto& g : l.glyphs) {
        CHECK(g.x >= -1e-3f);
        lo = std::min(lo, g.x);
    }
    // Per-line extent: re-measure each line's right edge from the single-word layout.
    auto ref = wb::text::detail::layoutText(chain, one, 16, INFINITY, false, false);
    for (auto& g : l.glyphs) hi = std::max(hi, g.x);
    float refHi = 0;
    for (auto& g : ref.glyphs) refHi = std::max(refHi, g.x);
    CHECK(hi == doctest::Approx(refHi).epsilon(1e-4));
    CHECK(l.width == doctest::Approx(w1));
    CHECK(l.width <= maxW + 1e-3f);
    for (int k = 0; k < 3; ++k) {
        int n = 0;
        for (auto& g : l.glyphs)
            if (g.baseline == k * l.metrics.lineHeight + l.metrics.ascent) ++n;
        CHECK(n == static_cast<int>(ref.glyphs.size()));
    }
}

TEST_CASE("layoutText: pointed Hebrew marks stay on their base's line, baselines step by lineHeight") {
    Rig r;
    wb::text::detail::Face* chain[] = {r.fHeb.get()};
    // shin + shin-dot + lamed + qamats, three times
    std::string_view w = "\xD7\xA9\xD7\x81\xD7\x9C\xD7\xB8";
    const std::string text = std::string(w) + " " + std::string(w) + " " + std::string(w);
    const float w1 = wb::text::detail::layoutText(chain, w, 16, INFINITY, false, false).width;
    auto l = wb::text::detail::layoutText(chain, text, 16, w1 + 1, true, false);
    REQUIRE(l.lineCount == 3);
    for (auto& g : l.glyphs) {
        const int line = (g.baseline - l.metrics.ascent) / l.metrics.lineHeight;
        CHECK(g.baseline == line * l.metrics.lineHeight + l.metrics.ascent);
        // clusters 0..7 on line 0, 9..16 on line 1, 18..25 on line 2
        CHECK(static_cast<int>(g.cluster) / 9 == line);
        CHECK(g.x >= -1e-3f);
    }
}

TEST_CASE("layoutText: RTL ellipsis sits at the logical end, left of the kept glyphs") {
    Rig r;
    wb::text::detail::Face* chain[] = {r.fHeb.get()};
    const std::string text = "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D \xD7\xA2\xD7\x95\xD7\x9C\xD7\x9D \xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D";
    auto l = wb::text::detail::layoutText(chain, text, 16, 50, false, true);
    REQUIRE(l.elided);
    REQUIRE(l.glyphs.size() > 1);
    CHECK(l.width <= 50 + 1e-3f);
    const auto ell = *std::min_element(l.glyphs.begin(), l.glyphs.end(),
                                       [](auto& a, auto& b) { return a.x < b.x; });
    // The ellipsis glyph is the one with the largest cluster byte (first undrawn cluster).
    std::uint32_t maxCluster = 0;
    for (auto& g : l.glyphs) maxCluster = std::max(maxCluster, g.cluster);
    CHECK(ell.cluster == maxCluster);
    CHECK(ell.x == doctest::Approx(0).epsilon(1e-3));
    int atMax = 0;
    for (auto& g : l.glyphs) {
        if (g.cluster == maxCluster) {
            ++atMax;
            CHECK(g.x <= ell.x + 1e-3f);
        } else {
            CHECK(g.x > ell.x);
        }
    }
    CHECK(atMax == 1);
    CHECK(maxCluster > 0);
    CHECK(maxCluster < text.size());
}

TEST_CASE("layoutText: LTR ellipsis is appended and its cluster is the first undrawn byte") {
    Rig r;
    wb::text::detail::Face* chain[] = {r.fInter.get()};
    auto l = wb::text::detail::layoutText(chain, "Hello world", 16, 60, false, true);
    REQUIRE(l.elided);
    REQUIRE(l.glyphs.size() == 6);  // H e l l o + ellipsis
    CHECK(l.glyphs.back().cluster == 5);  // the space is the first undrawn cluster
    CHECK(l.glyphs.back().x > l.glyphs[4].x);
    CHECK(l.glyphs[0].x == 0);
    CHECK(l.glyphs[0].baseline == l.metrics.ascent);
}

TEST_CASE("tabs align to four-space stops in shape, measure and caretStops") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    auto adv = [&](std::string_view s) {
        float w = 0;
        for (const auto& g : fs.shapeLine(s, "Inter", 16, 1)) w += g.advance;
        return w;
    };
    const float step = 4 * adv(" "), b = adv("b");
    REQUIRE(step > 0);
    const float bx = fs.shape("b", "Inter", 16, 1, {}).dst.at(0).x;  // b's bearing from its pen
    for (std::string_view text : {"a\tb", "abcdefgh\tb", "\t\tb"}) {
        CAPTURE(text);
        const auto tab = text.rfind('\t');
        const auto stops = fs.caretStops(text, "Inter", 16, 1);
        REQUIRE(stops.size() == text.size() + 1);
        const float pen = stops[tab].x;
        const float expected = (std::floor(pen / step) + 1) * step;
        CHECK(stops[tab + 1].x == doctest::Approx(expected));
        CHECK(stops[tab + 1].x > pen);
        CHECK(adv(text) == doctest::Approx(expected + b));
        CHECK(fs.measure(text, "Inter", 16, 1, {}).w == std::ceil(expected + b));
        const auto run = fs.shape(text, "Inter", 16, 1, {});
        CHECK(std::fabs(run.dst.back().x - (expected + bx)) <= 1.0f);  // quads snap to whole px
    }
    // Stops are measured from each wrapped line's start, not the paragraph's.
    const auto one = fs.shape("aaaa\tb", "Inter", 16, 1, {});
    const auto wrapped = fs.shape("aaaa aaaa\tb", "Inter", 16, 1, {.maxWidth = adv("aaaa\tb") + 1, .wrap = true});
    REQUIRE(wrapped.lineCount == 2);
    CHECK(wrapped.dst.back().x == doctest::Approx(one.dst.back().x));
    CHECK(wrapped.size.w == one.size.w);
}

TEST_CASE("FontSystem breaks lines by Unicode's rules and the word breaker") {
    wb::Context ctx;
    wb::text::FontSystem fs(ctx);
    // The first cluster of each line, with no room at all: every piece stands alone.
    const auto starts = [&](std::string_view text, bool rich, bool korean = false) {
        const wb::TextOptions o{.maxWidth = 0, .wrap = true, .keepKoreanWords = korean};
        wb::TextRun run;
        run.utf8 = text;
        run.font = {"Inter"};
        run.size = 16;
        const wb::GlyphRun g = rich ? fs.shapeRunsFor({&run, 1}, 1, o) : fs.shapeFor(text, {"Inter"}, 16, 1, o);
        CHECK(fs.measureFor(text, {"Inter"}, 16, 1, o) == g.size);
        const float pitch = g.size.h / static_cast<float>(g.lineCount);
        std::vector<std::uint32_t> out;
        int line = -1;
        for (std::size_t i = 0; i < g.dst.size(); ++i) {
            const int at = static_cast<int>((g.dst[i].y + g.dst[i].h / 2) / pitch);
            if (at != line) out.push_back(g.clusters[i]);
            line = at;
        }
        return out;
    };
    using V = std::vector<std::uint32_t>;
    const std::string_view thai = "\u0E01\u0E02\u0E04\u0E07";
    for (const bool rich : {false, true}) {
        CAPTURE(rich);
        CHECK(starts("well-known and/or 1,234.50", rich) == V{0, 5, 11, 15, 18});
        CHECK(starts("\u4E2D\u6587)\u5B57", rich) == V{0, 3, 7});
        // "->" is one glyph here, so no line starts between its characters.
        CHECK(starts("a->b", rich).size() == 1);
        CHECK(starts("\uD55C\uAD6DAPI\uB97C \uAC00", rich) == V{0, 3, 6, 9, 13});
        CHECK(starts("\uD55C\uAD6DAPI\uB97C \uAC00", rich, true) == V{0, 13});
        fs.setWordBreaker({});
        CHECK(starts(thai, rich) == V{0, 3, 6, 9});
        fs.setWordBreaker([](std::string_view, std::vector<std::uint32_t>& breaks) { breaks.push_back(6); });
        CHECK(starts(thai, rich) == V{0, 6});
    }
}
