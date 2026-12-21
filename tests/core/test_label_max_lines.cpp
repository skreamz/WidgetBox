// TextOptions::maxLines through FontProvider's default measureFor and shapeFor (a provider that
// does not implement it, such as MonoTestFont), and Label::setMaxLines.
#include <doctest/doctest.h>

#include <cstdint>
#include <limits>
#include <string>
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
