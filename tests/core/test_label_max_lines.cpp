// TextOptions::maxLines through FontProvider's default measureFor and shapeFor (a provider that
// does not implement it, such as MonoTestFont), and Label::setMaxLines.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/font.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/widgets.hpp"

namespace {

wb::TextOptions clamped(int lines, float maxWidth, bool wrap) {
    wb::TextOptions o;
    o.maxWidth = maxWidth;
    o.wrap = wrap;
    o.maxLines = lines;
    return o;
}

}  // namespace

TEST_CASE("the default shapeFor keeps maxLines lines and ends the last in an ellipsis") {
    wb::MonoTestFont mono;
    wb::FontProvider& f = mono;
    // Cells are 6 wide at size 10, lines 12 tall. Four lines of four letters at 5 cells.
    const std::string text = "aaaa bbbb cccc dddd";
    REQUIRE(f.shapeFor(text, {"x"}, 10, 1, clamped(0, 30, true)).lineCount == 4);
    const wb::GlyphRun r = f.shapeFor(text, {"x"}, 10, 1, clamped(2, 30, true));
    CHECK(r.lineCount == 2);
    CHECK(r.elided);
    CHECK(r.size == wb::Size{30, 24});
    CHECK(r.size == f.measureFor(text, {"x"}, 10, 1, clamped(2, 30, true)));
    // "aaaa", then "bbbb" and the ellipsis, which names the first dropped byte (the space).
    REQUIRE(r.dst.size() == 9);
    CHECK(r.clusters == std::vector<std::uint32_t>{0, 1, 2, 3, 5, 6, 7, 8, 9});
    CHECK(r.dst[8] == wb::Rect{24, 12, 6, 12});
    // At 4.5 cells "bbbb..." does not fit: the line is elided as elide does it.
    const wb::GlyphRun n = f.shapeFor(text, {"x"}, 10, 1, clamped(2, 27, true));
    CHECK(n.lineCount == 2);
    CHECK(n.clusters == std::vector<std::uint32_t>{0, 1, 2, 3, 5, 6, 7, 8});
    CHECK(n.size == wb::Size{24, 24});
    CHECK(n.size == f.measureFor(text, {"x"}, 10, 1, clamped(2, 27, true)));
}

TEST_CASE("the default maxLines: enough lines, none, a negative count, empty text") {
    wb::MonoTestFont mono;
    wb::FontProvider& f = mono;
    const std::string text = "aaaa bbbb";
    const wb::GlyphRun all = f.shapeFor(text, {"x"}, 10, 1, clamped(0, 30, true));
    for (int lines : {2, 5, 0, -1}) {
        CAPTURE(lines);
        const wb::GlyphRun r = f.shapeFor(text, {"x"}, 10, 1, clamped(lines, 30, true));
        CHECK(r.dst == all.dst);
        CHECK(r.size == all.size);
        CHECK_FALSE(r.elided);
    }
    const wb::GlyphRun e = f.shapeFor("", {"x"}, 10, 1, clamped(1, 30, true));
    CHECK(e.dst.empty());
    CHECK_FALSE(e.elided);
}

TEST_CASE("the default maxLines: one word longer than the line, and no wrap") {
    wb::MonoTestFont mono;
    wb::FontProvider& f = mono;
    // One cluster per line past the width: 3 cells fit, so the first line is "abc".
    const wb::GlyphRun r = f.shapeFor("abcdefgh", {"x"}, 10, 1, clamped(1, 18, true));
    CHECK(r.lineCount == 1);
    CHECK(r.elided);
    CHECK(r.size.w <= 18);
    CHECK(r.clusters.size() == 3);  // "ab" and the ellipsis
    // Without wrap, maxLines 1 elides an overflowing line as elide does.
    wb::TextOptions elide;
    elide.maxWidth = 18;
    elide.elide = true;
    const wb::GlyphRun one = f.shapeFor("abcdefgh", {"x"}, 10, 1, clamped(1, 18, false));
    CHECK(one.dst == f.shape("abcdefgh", "x", 10, 1, elide).dst);
    CHECK(one.elided);
    // Paragraphs, unbounded: the first one and an ellipsis.
    const wb::GlyphRun p =
        f.shapeFor("ab\ncd", {"x"}, 10, 1, clamped(1, std::numeric_limits<float>::infinity(), false));
    CHECK(p.lineCount == 1);
    CHECK(p.elided);
    CHECK(p.clusters == std::vector<std::uint32_t>{0, 1, 2});
}

TEST_CASE("Label::setMaxLines clamps negatives, relayouts and limits the height") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size = {400, 300}});
    auto& l = win.root().add<wb::Canvas>().add<wb::Label>("aaaa bbbb cccc dddd");
    l.setWrap(true);
    l.layout().preferred.w = 30.f + l.style().padding.left + l.style().padding.right;
    ctx.update(0);
    const float line = 1.2f * l.style().fontSize;
    const float pad = l.style().padding.top + l.style().padding.bottom;
    CHECK(l.maxLines() == 0);
    const float all = l.bounds().h;
    const std::uint64_t measures = wb::test::measureCalls();
    CHECK(&l.setMaxLines(2) == &l);
    ctx.update(0);
    CHECK(wb::test::measureCalls() > measures);
    CHECK(l.bounds().h == doctest::Approx(2 * line + pad));
    CHECK(all > l.bounds().h);
    l.setMaxLines(-3);
    CHECK(l.maxLines() == 0);
    ctx.update(0);
    CHECK(l.bounds().h == doctest::Approx(all));
}

namespace {

// The cells of a MonoTestFont run at size 10 (line, column), sorted.
std::vector<std::pair<long, long>> cellsOf(const wb::GlyphRun& r) {
    std::vector<std::pair<long, long>> out;
    for (const wb::Rect& d : r.dst) out.emplace_back(std::lround(d.y / 12), std::lround(d.x / 6));
    std::ranges::sort(out);
    return out;
}

// What the lines before `line` show: each quad's cluster and place.
std::vector<std::pair<std::uint32_t, wb::Rect>> before(const wb::GlyphRun& r, int line) {
    std::vector<std::pair<std::uint32_t, wb::Rect>> out;
    for (std::size_t i = 0; i < r.dst.size(); ++i)
        if (std::lround(r.dst[i].y / 12) < line) out.emplace_back(r.clusters[i], r.dst[i]);
    return out;
}

}  // namespace

TEST_CASE("the default maxLines never draws two lines over each other") {
    wb::MonoTestFont mono;
    wb::FontProvider& f = mono;
    // The word that the third line starts with is not on the second.
    const std::string words = "hello wonderful world of text";
    const wb::GlyphRun two = f.shapeFor(words, {"x"}, 10, 1, clamped(2, 60, true));
    std::string shown;
    for (std::size_t i = 0; i < two.clusters.size(); ++i)
        if (two.dst[i].y > 0) shown += words[two.clusters[i]];
    CHECK(shown == "wonderful ");  // the ellipsis names the space
    const auto twoCells = cellsOf(two);
    CHECK(std::ranges::adjacent_find(twoCells) == twoCells.end());
    // No line may start with a full stop.
    const std::string chinese = "\u4E2D\u6587\u5B57\u4E2D\u3002\u5B57\u4E2D\u6587\u5B57\u4E2D\u6587";
    const auto cells = cellsOf(f.shapeFor(chinese, {"x"}, 10, 1, clamped(2, 24, true)));
    CHECK(std::ranges::adjacent_find(cells) == cells.end());
    CHECK(cells.size() == 3 + 4);
    // Lines that show nothing count.
    CHECK(f.shapeFor("\n\nab\n \ncd", {"x"}, 10, 1, clamped(4, 60, true)).clusters == std::vector<std::uint32_t>{2, 3, 5});
    CHECK(f.shapeFor("ab\n\n\ncd", {"x"}, 10, 1, clamped(2, 60, true)).clusters == std::vector<std::uint32_t>{0, 1, 3});

    std::mt19937 rng(20);
    const std::vector<std::string> parts = {"a", "bc", "word", "longerword", " ", " ", "  ", "\n", "\n", "\t", "-", "/",
                                            ".", ")", "(", "12", "\u4E2D", "\u6587", "\u3002", "\u300C", "\u0301",
                                            "\u200B", "\u200E", "\u200F", "\u05D0\u05D1", "\u05D2", "\u0E01\u0E02",
                                            "\U0001F1EF", "\U0001F3FD"};
    int clampedOnes = 0;
    for (int n = 0; n < 6000; ++n) {
        std::string text;
        for (std::size_t k = rng() % 24; k > 0; --k) text += parts[rng() % parts.size()];
        CAPTURE(text);
        const int lines = 1 + static_cast<int>(rng() % 5);
        const bool wrap = rng() % 5 != 0;
        CAPTURE(lines);
        CAPTURE(wrap);
        const float width = 6.0f * static_cast<float>(1 + rng() % 12);
        CAPTURE(width);
        wb::TextOptions o = clamped(lines, width, wrap), all = clamped(0, width, wrap);
        o.elide = all.elide = !wrap && rng() % 2 == 0;
        const wb::GlyphRun whole = f.shapeFor(text, {"x"}, 10, 1, all), r = f.shapeFor(text, {"x"}, 10, 1, o);
        const auto c = cellsOf(r);
        CHECK(std::ranges::adjacent_find(c) == c.end());
        CHECK(r.lineCount == std::min(lines, whole.lineCount));
        CHECK(before(r, r.lineCount - 1) == before(whole, r.lineCount - 1));
        CHECK(r.size == f.measureFor(text, {"x"}, 10, 1, o));
        for (const wb::Rect& d : r.dst) CHECK(d.x + d.w <= r.size.w + 0.01f);
        if (whole.lineCount <= lines) continue;
        ++clampedOnes;
        // The last line shows what it shows without maxLines, up to where the ellipsis needs room, and
        // names no byte of the lines around it.
        std::uint32_t first = 0, last = static_cast<std::uint32_t>(text.size());
        for (std::size_t i = 0; i < whole.dst.size(); ++i) {
            const long line = std::lround(whole.dst[i].y / 12);
            if (line < lines - 1) first = std::max(first, whole.clusters[i]);
            if (line > lines - 1) last = std::min(last, whole.clusters[i]);
        }
        for (std::size_t i = 0; i < r.dst.size(); ++i) {
            if (std::lround(r.dst[i].y / 12) != lines - 1) continue;
            CHECK(r.clusters[i] >= first);
            CHECK(r.clusters[i] <= last);
        }
    }
    CHECK(clampedOnes > 1000);
}
