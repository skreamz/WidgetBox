// TextOptions letterSpacing, lineHeight and maxLines with real shaping, and the widgets that pass
// them from Style.
#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <limits>
#include <memory>
#include <string>
#include <type_traits>
#include <string_view>
#include <vector>

#include "text_support.hpp"
#include "widgetbox/widgetbox.hpp"

namespace {

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
constexpr float kSize = 20;

wb::TextOptions spaced(float s) {
    wb::TextOptions o;
    o.letterSpacing = s;
    return o;
}

wb::TextOptions pitched(float m) {
    wb::TextOptions o;
    o.lineHeight = m;
    return o;
}

wb::TextOptions clamped(int lines, float maxWidth, bool wrap) {
    wb::TextOptions o;
    o.maxWidth = maxWidth;
    o.wrap = wrap;
    o.maxLines = lines;
    return o;
}

struct Fonts {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    wb::text::FontSystem* fs = nullptr;
    Fonts() {
        ctx.setRenderer(&r);
        fs = &wb::text::install(ctx);
    }
    wb::Size measure(std::string_view t, const wb::TextOptions& o = {}) {
        return fs->measureFor(t, {"Inter"}, kSize, 1, o);
    }
    wb::GlyphRun shape(std::string_view t, const wb::TextOptions& o = {}) {
        return fs->shapeFor(t, {"Inter"}, kSize, 1, o);
    }
    float line() { return fs->metricsFor({"Inter"}, kSize, 1).lineHeight; }
};

}  // namespace

TEST_CASE("letter spacing widens a run by (clusters - 1) x spacing") {
    Fonts f;
    CHECK(f.measure("abcde", spaced(3)).w == f.measure("abcde").w + 12);
    CHECK(f.measure("abcde", spaced(-1)).w == f.measure("abcde").w - 4);
    CHECK(f.measure("a b", spaced(3)).w == f.measure("a b").w + 6);  // a space is a cluster
    CHECK(f.measure("a", spaced(3)).w == f.measure("a").w);           // nothing after the last
    CHECK(f.measure("ab ", spaced(3)).w == f.measure("ab").w + 3);     // trailing spaces never count
    CHECK(f.measure("", spaced(3)) == f.measure(""));
    // A ligature is one cluster: "->" is one glyph, so "a->b" has three clusters.
    REQUIRE(f.shape("->").dst.size() == 1);
    CHECK(f.measure("a->b", spaced(3)).w == f.measure("a->b").w + 6);
    // NaN counts as 0, and so does an infinite spacing.
    CHECK(f.measure("abcde", spaced(kNaN)) == f.measure("abcde"));
    CHECK(f.measure("abcde", spaced(std::numeric_limits<float>::infinity())) == f.measure("abcde"));
    // The glyphs move by the spacing of the clusters before them.
    const wb::GlyphRun plain = f.shape("abcd"), wide = f.shape("abcd", spaced(4));
    REQUIRE(plain.dst.size() == 4);
    REQUIRE(wide.dst.size() == 4);
    for (std::size_t i = 0; i < 4; ++i) CHECK(wide.dst[i].x == plain.dst[i].x + 4.f * static_cast<float>(i));
    CHECK(wide.size == f.measure("abcd", spaced(4)));
}

TEST_CASE("letter spacing: text measured at its own width fits it, wrapping and eliding account for it") {
    Fonts f;
    const std::string text = "spaced words";
    wb::TextOptions o = spaced(5);
    const float w = f.measure(text, o).w;
    o.wrap = true;
    o.maxWidth = w;
    CHECK(f.shape(text, o).lineCount == 1);
    o.maxWidth = w - 1;
    CHECK(f.shape(text, o).lineCount == 2);
    wb::TextOptions e = spaced(5);
    e.elide = true;
    e.maxWidth = w - 10;
    const wb::GlyphRun el = f.shape(text, e);
    CHECK(el.elided);
    CHECK(el.size.w <= e.maxWidth);
    CHECK(el.size == f.measure(text, e));
}

TEST_CASE("caret stops include the letter spacing, but not after the last cluster") {
    Fonts f;
    const auto plain = f.fs->caretStopsFor("abc", {"Inter"}, kSize, 1, {});
    const auto wide = f.fs->caretStopsFor("abc", {"Inter"}, kSize, 1, spaced(5));
    REQUIRE(plain.size() == 4);
    REQUIRE(wide.size() == 4);
    for (std::size_t i = 0; i < 3; ++i) CHECK(wide[i].x == doctest::Approx(plain[i].x + 5.f * static_cast<float>(i)));
    CHECK(wide[3].x == doctest::Approx(plain[3].x + 10));
    CHECK(f.fs->caretStopsFor("abc", {"Inter"}, kSize, 1, spaced(kNaN))[3].x == doctest::Approx(plain[3].x));
}

TEST_CASE("line height multiplies the line pitch, with the extra room split above and below") {
    Fonts f;
    const float L = f.line();
    REQUIRE(L > 0);
    CHECK(f.measure("a\nb").h == 2 * L);
    CHECK(f.measure("a\nb", pitched(2)).h == 4 * L);  // twice the box: twice the pitch per line
    CHECK(f.measure("a", pitched(2)).h == 2 * L);
    // The baselines are twice as far apart.
    const wb::GlyphRun one = f.shape("x\nx"), two = f.shape("x\nx", pitched(2));
    REQUIRE(one.dst.size() == 2);
    REQUIRE(two.dst.size() == 2);
    CHECK(one.dst[1].y - one.dst[0].y == L);
    CHECK(two.dst[1].y - two.dst[0].y == 2 * L);
    // Half the extra room above the first line.
    CHECK(two.dst[0].y == one.dst[0].y + std::floor(L / 2));
    CHECK(two.size == f.measure("x\nx", pitched(2)));
    CHECK(two.lineCount == 2);
    // 0, a negative multiplier and NaN are the font's own.
    for (float m : {0.f, -1.f, kNaN}) {
        CAPTURE(m);
        CHECK(f.measure("a\nb", pitched(m)) == f.measure("a\nb"));
    }
    // A pitch below the font's: lines overlap, the box shrinks.
    CHECK(f.measure("a\nb", pitched(0.5f)).h == 2 * std::round(L * 0.5f));
}

TEST_CASE("maxLines stops after N lines and ends the last in an ellipsis") {
    Fonts f;
    const std::string text = "one two three four five six seven eight nine ten";
    const float w = f.measure("one two three").w;
    const wb::GlyphRun all = f.shape(text, clamped(0, w, true));
    REQUIRE(all.lineCount >= 4);
    const wb::GlyphRun two = f.shape(text, clamped(2, w, true));
    CHECK(two.lineCount == 2);
    CHECK(two.elided);
    CHECK(two.size.h == 2 * f.line());
    CHECK(two.size.w <= w);
    CHECK(two.size == f.measure(text, clamped(2, w, true)));
    // The ellipsis is the last glyph of the second line, the rightmost one there.
    REQUIRE_FALSE(two.dst.empty());
    const wb::Rect last = two.dst.back();
    for (const wb::Rect& d : two.dst)
        if (d.y > f.line() * 0.5f) CHECK(d.x <= last.x);
    // Its cluster is where the dropped text starts.
    CHECK(two.clusters.back() > 0);
    CHECK(two.clusters.back() < text.size());
    // The first line is the unclamped run's first line.
    for (std::size_t i = 0; i < two.dst.size() && two.dst[i].y < f.line() * 0.5f; ++i) CHECK(two.dst[i] == all.dst[i]);
    // As many lines as the text has (or more), and none or a negative number, change nothing.
    for (int n : {0, -3, all.lineCount, all.lineCount + 5}) {
        CAPTURE(n);
        const wb::GlyphRun r = f.shape(text, clamped(n, w, true));
        CHECK(r.dst == all.dst);
        CHECK(r.size == all.size);
        CHECK_FALSE(r.elided);
    }
}

TEST_CASE("maxLines with one word longer than the line, and with empty text") {
    Fonts f;
    const std::string word = "Supercalifragilisticexpialidocious";
    const float w = f.measure("Supercali").w;
    const wb::GlyphRun r = f.shape(word, clamped(1, w, true));
    CHECK(r.lineCount == 1);
    CHECK(r.elided);
    CHECK(r.size.w <= w);
    CHECK(r.size == f.measure(word, clamped(1, w, true)));
    const wb::GlyphRun two = f.shape(word, clamped(2, w, true));
    CHECK(two.lineCount == 2);
    CHECK(two.elided);
    // Empty text: one empty line, not elided.
    const wb::GlyphRun e = f.shape("", clamped(2, 50, true));
    CHECK(e.dst.empty());
    CHECK_FALSE(e.elided);
    CHECK(f.measure("", clamped(1, 50, true)) == f.measure("", clamped(0, 50, true)));
}

TEST_CASE("maxLines 1 without wrap elides an overflowing line and ends a cut one in an ellipsis") {
    Fonts f;
    const std::string text = "a line that overflows the box";
    const float w = f.measure("a line that").w;
    const wb::GlyphRun r = f.shape(text, clamped(1, w, false));
    CHECK(r.elided);
    CHECK(r.lineCount == 1);
    CHECK(r.size.w <= w);
    wb::TextOptions elide;
    elide.maxWidth = w;
    elide.elide = true;
    CHECK(r.dst == f.shape(text, elide).dst);  // as elide does
    // Several paragraphs, unbounded: the first and an ellipsis.
    const wb::GlyphRun p = f.shape("ab\ncd", clamped(1, std::numeric_limits<float>::infinity(), false));
    CHECK(p.lineCount == 1);
    CHECK(p.elided);
    CHECK(p.dst.size() == 3);  // a, b, the ellipsis
    CHECK(p.clusters.back() == 2);
    // A line that fits and nothing cut: unchanged.
    CHECK_FALSE(f.shape("ab", clamped(1, w, false)).elided);
}

TEST_CASE("Label passes letter spacing, line height and maxLines") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    auto& fs = wb::text::install(ctx);
    auto& win = ctx.createWindow({.size{600, 400}});
    auto& col = win.root().add<wb::Canvas>();
    auto& l = col.add<wb::Label>("abcde");
    ctx.update(0);
    const wb::Size base{l.bounds().w, l.bounds().h};
    l.setStylePatch(wb::StylePatch{.letterSpacing = 2.f});
    ctx.update(0);
    CHECK(l.bounds().w == doctest::Approx(base.w + 8));
    l.setStylePatch(wb::StylePatch{.lineHeight = 2.f});
    l.setText("abc\ndef");
    ctx.update(0);
    const float L = fs.metricsFor({"Inter"}, l.style().fontSize, 1).lineHeight;
    CHECK(l.bounds().h == doctest::Approx(4 * L + l.style().padding.top + l.style().padding.bottom));
    l.setStylePatch(std::nullopt);
    l.setText("one two three four five six seven eight nine ten");
    l.setWrap(true);
    l.setMaxLines(2);
    CHECK(l.maxLines() == 2);
    l.layout().preferred.w = 120.f;
    ctx.update(0);
    CHECK(l.bounds().h == doctest::Approx(2 * L + l.style().padding.top + l.style().padding.bottom));
    l.setMaxLines(-4);
    CHECK(l.maxLines() == 0);
    ctx.update(0);
    CHECK(l.bounds().h > 2 * L + l.style().padding.top + l.style().padding.bottom);
}

TEST_CASE("TextField caret positions follow the letter spacing") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    auto& fs = wb::text::install(ctx);
    auto& win = ctx.createWindow({.size{600, 400}});
    auto& tf = win.root().add<wb::Canvas>().add<wb::TextField>("abcd");
    tf.setStylePatch(wb::StylePatch{.letterSpacing = 6.f});
    ctx.update(0);
    tf.focus();
    const float size = tf.style().fontSize;
    const auto stops = fs.caretStopsFor("abcd", {"Inter"}, size, 1, spaced(6));
    REQUIRE(stops.size() == 5);
    tf.setSelection(0, 0);
    ctx.update(0);
    const auto start = tf.textInputArea();
    REQUIRE(start);
    for (std::size_t k = 0; k < stops.size(); ++k) {
        CAPTURE(k);
        tf.setSelection(k, k);
        ctx.update(0);
        const auto area = tf.textInputArea();
        REQUIRE(area);
        CHECK(area->cursorX - start->cursorX == doctest::Approx(stops[k].x));
    }
    // The painted run is as wide as the last stop says.
    CHECK(fs.measureFor("abcd", {"Inter"}, size, 1, spaced(6)).w == doctest::Approx(std::ceil(stops.back().x)));
}

TEST_CASE("TextEdit caret positions follow the letter spacing") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    auto& fs = wb::text::install(ctx);
    auto& win = ctx.createWindow({.size{600, 400}});
    auto& te = win.root().add<wb::TextEdit>("abcd efg");
    te.setStylePatch(wb::StylePatch{.letterSpacing = 6.f});
    ctx.update(0);
    const float size = te.style().fontSize;
    const auto stops = fs.caretStopsFor("abcd efg", {"Inter"}, size, 1, spaced(6));
    const auto r0 = te.rectAt({0, 0});
    REQUIRE(r0);
    REQUIRE(stops.size() == 9);
    for (std::size_t k = 0; k < stops.size(); ++k) {
        CAPTURE(k);
        const auto rk = te.rectAt({0, k});
        REQUIRE(rk);
        CHECK(rk->x - r0->x == doctest::Approx(stops[k].x).epsilon(1e-4));
    }
}

TEST_CASE("a Dropdown's kept text size follows the weight and the letter spacing, not the line height") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    wb::text::install(ctx);
    auto& win = ctx.createWindow({.size{600, 400}});
    auto& d = win.root().add<wb::Canvas>().add<wb::Dropdown>();
    d.setItems({"Alpha", "Bravo"});
    ctx.update(0);
    const wb::Rect base = d.bounds();
    d.setStylePatch(wb::StylePatch{.fontWeight = 700});
    ctx.update(0);
    CHECK(d.bounds().w > base.w);
    d.setStylePatch(wb::StylePatch{.letterSpacing = 3.f});
    ctx.update(0);
    CHECK(d.bounds().w == doctest::Approx(base.w + 12));
    d.setStylePatch(wb::StylePatch{.lineHeight = 2.f});
    ctx.update(0);
    CHECK(d.bounds() == base);  // one line: the line height does not apply
    d.setStylePatch(std::nullopt);
    ctx.update(0);
    CHECK(d.bounds() == base);
}

TEST_CASE("TextEdit gives a chunk without width no letter spacing") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    auto& fs = wb::text::install(ctx);
    auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    theme->rule({"TextSpan", "bold"}, {.fontFamily = std::string("Inter SemiBold")});
    ctx.setTheme(theme);
    auto& win = ctx.createWindow({.size{600, 400}});
    const std::string text = "mm\u200Emm\u200E";
    for (const float spacing : {3.f, -1.f})
        for (const bool wrap : {false, true}) {
            CAPTURE(spacing);
            CAPTURE(wrap);
            auto& te = win.root().add<wb::TextEdit>(text);
            te.setWrapMode(wrap ? wb::WrapMode::Viewport : wb::WrapMode::Off);
            te.setStylePatch(wb::StylePatch{.letterSpacing = spacing});
            const wb::TextSpan marks[] = {{2, 5, te.spanClass("bold")}, {7, 10, te.spanClass("bold")}};
            te.setLineSpans(te.spanLayer("s"), 0, marks);  // each mark is a chunk
            ctx.update(0);
            const auto place = [&] {
                std::vector<float> x;
                for (const std::size_t k : {0u, 1u, 2u, 5u, 6u, 7u, 10u}) {
                    const auto at = te.rectAt({0, k});
                    REQUIRE(at);
                    x.push_back(at->x);
                }
                return x;
            };
            const std::vector<float> x = place();
            const auto stops = fs.caretStopsFor(text, {"Inter"}, te.style().fontSize, 1, spaced(spacing));
            REQUIRE(stops.size() == x.size());
            for (std::size_t k = 0; k < x.size(); ++k) {
                CAPTURE(k);
                CHECK(x[k] - x[0] == doctest::Approx(stops[k].x).epsilon(1e-4));
            }
            // Typed on: the layout goes on after what it kept.
            te.setSelection({{0, 10}, {0, 10}});
            te.insertText("m");
            ctx.update(0);
            const auto end = te.rectAt({0, 11});
            REQUIRE(end);
            const auto more = fs.caretStopsFor(text + "m", {"Inter"}, te.style().fontSize, 1, spaced(spacing));
            CHECK(end->x - x[0] == doctest::Approx(more.back().x).epsilon(1e-4));
            te.setVisible(false, wb::Transition::Immediate);
        }
}

TEST_CASE("TextEdit wraps and goes on after a chunk without width as without it") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    wb::text::install(ctx);
    auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    theme->rule({"TextSpan", "bold"}, {.fontFamily = std::string("Inter SemiBold")});
    ctx.setTheme(theme);
    auto& win = ctx.createWindow({.size{600, 400}});
    auto& col = win.root().add<wb::Column>();
    const auto field = [&](const std::string& text) -> wb::TextEdit& {
        auto& te = col.add<wb::TextEdit>(text);
        te.layout().crossAlign = wb::Align::Start;
        te.setStylePatch(wb::StylePatch{.letterSpacing = 3.f});
        const wb::TextSpan mark[] = {{2, 5, te.spanClass("bold")}};
        if (text.contains("\u200E")) te.setLineSpans(te.spanLayer("s"), 0, mark);
        return te;
    };
    SUBCASE("rows") {
        wb::TextEdit &marked = field("mm\u200Emm mm"), &bare = field("mmmm mm");
        int second = 0;
        for (float w = 50; w < 160; ++w) {  // from where "mm" fits a row, with the spacing after it
            CAPTURE(w);
            for (wb::TextEdit* te : {&marked, &bare}) {
                te->setWrapMode(wb::WrapMode::Viewport);
                te->layout().preferred.w = w;
                te->layout().preferred.h = 120;
                te->invalidateLayout();
            }
            ctx.update(0);
            const auto down = [](wb::TextEdit& te, std::size_t byte) {
                const auto a = te.rectAt({0, 0}), b = te.rectAt({0, byte});
                REQUIRE(a);
                REQUIRE(b);
                return b->y - a->y;
            };
            CHECK(down(marked, 8) == down(bare, 5));
            if (down(bare, 5) > 0) ++second;
        }
        CHECK(second > 10);
        CHECK(second < 100);
    }
    SUBCASE("after an edit that keeps the chunks up to it") {
        const std::string text = "mm\u200E" + std::string(2 * wb::TextEdit::kChunkBytes, 'a');
        const std::size_t at = wb::TextEdit::kChunkBytes + 8;  // near enough to lay the chunk after it out again
        wb::TextEdit& te = field(text);
        ctx.update(0);
        REQUIRE(te.rectAt({0, 5}));
        te.setSelection({{0, at}, {0, at}});
        te.insertText("b");
        ctx.update(0);
        std::string after = text;
        after.insert(at, "b");
        wb::TextEdit& fresh = field(after);
        ctx.update(0);
        for (const std::size_t byte : {2u, 5u, 6u, 40u}) {
            CAPTURE(byte);
            const auto a = te.rectAt({0, byte}), b = fresh.rectAt({0, byte});
            const auto a0 = te.rectAt({0, 0}), b0 = fresh.rectAt({0, 0});
            REQUIRE((a && b && a0 && b0));
            CHECK(a->x - a0->x == doctest::Approx(b->x - b0->x));
        }
    }
}

TEST_CASE("TextEdit letter spacing holds across a family span edge and a chunk edge") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    auto& fs = wb::text::install(ctx);
    auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    theme->rule({"TextSpan", "bold"}, {.fontFamily = std::string("Inter SemiBold")});
    ctx.setTheme(theme);
    auto& win = ctx.createWindow({.size{600, 400}});
    std::string longLine;
    while (longLine.size() < wb::TextEdit::kChunkBytes + 600) longLine += "ab ";
    auto& te = win.root().add<wb::TextEdit>("mmmm mmmm\n" + longLine);
    te.setStylePatch(wb::StylePatch{.letterSpacing = 3.f});
    const wb::TextSpan sp[] = {{5, 9, te.spanClass("bold")}};
    te.setLineSpans(te.spanLayer("s"), 0, sp);
    ctx.update(0);
    const float size = te.style().fontSize;
    const wb::TextOptions o = spaced(3);
    // Line 0: "mmmm " in Inter, then "mmmm" in Inter SemiBold, 3 units apart as one run would be.
    const auto plain = fs.caretStopsFor("mmmm ", {"Inter"}, size, 1, o);
    const auto bold = fs.caretStopsFor("mmmm", {"Inter SemiBold"}, size, 1, o);
    const auto r0 = te.rectAt({0, 0});
    REQUIRE(r0);
    for (std::size_t k = 0; k < plain.size(); ++k) {
        CAPTURE(k);
        const auto rk = te.rectAt({0, k});
        REQUIRE(rk);
        const float want = k + 1 < plain.size() ? plain[k].x : plain.back().x + 3;  // the span edge
        CHECK(rk->x - r0->x == doctest::Approx(want).epsilon(1e-4));
    }
    for (std::size_t k = 0; k < bold.size(); ++k) {
        CAPTURE(k);
        const auto rk = te.rectAt({0, 5 + k});
        REQUIRE(rk);
        CHECK(rk->x - r0->x == doctest::Approx(plain.back().x + 3 + bold[k].x).epsilon(1e-4));
    }
    // Line 1: longer than a chunk; every stop where the single run puts it.
    const auto run = fs.caretStopsFor(longLine, {"Inter"}, size, 1, o);
    const auto l0 = te.rectAt({1, 0});
    REQUIRE(l0);
    int bad = 0;
    for (const wb::CaretStop& s : run) {
        const auto rk = te.rectAt({1, s.byte});
        REQUIRE(rk);
        if (std::abs(rk->x - l0->x - s.x) > 0.05f) ++bad;
    }
    CHECK(bad == 0);
}

namespace {

// A window over real fonts whose theme gives `type` a line height of 2.
struct Pitched {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    wb::text::FontSystem& fs;
    std::shared_ptr<wb::Theme> theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    wb::Window* win = nullptr;
    explicit Pitched(const char* type) : fs((ctx.setRenderer(&r), wb::text::install(ctx))) {
        theme->rule({type}, {.lineHeight = 2.f});
        ctx.setTheme(theme);
        win = &ctx.createWindow({.size{800, 600}});
    }
    float line(float size) { return fs.metricsFor({"Inter"}, size, 1).lineHeight; }
};

}  // namespace

TEST_CASE("TextEdit rows take the line height") {
    Pitched f("TextEdit");
    auto& te = f.win->root().add<wb::TextEdit>("one\ntwo\nthree");
    f.ctx.update(0);
    const float L = f.line(te.style().fontSize);
    const auto a = te.rectAt({0, 0}), b = te.rectAt({1, 0}), c = te.rectAt({2, 0});
    REQUIRE(a);
    REQUIRE(b);
    REQUIRE(c);
    CHECK(b->y - a->y == doctest::Approx(2 * L));
    CHECK(c->y - b->y == doctest::Approx(2 * L));
    CHECK(a->h == doctest::Approx(2 * L));
    // The glyphs sit in the middle of the taller rows: half the extra room above them.
    const wb::GlyphRun plain = f.fs.shapeFor("one", {"Inter"}, te.style().fontSize, 1, {});
    const wb::GlyphRun tall = f.fs.shapeFor("one", {"Inter"}, te.style().fontSize, 1, pitched(2));
    REQUIRE_FALSE(plain.dst.empty());
    CHECK(tall.dst[0].y == plain.dst[0].y + std::floor(L / 2));
}

TEST_CASE("the tooltip takes the line height") {
    Pitched f("Tooltip");
    auto& cv = f.win->root().add<wb::Canvas>();
    auto& b = cv.add<wb::Button>("A");
    b.layout().offsets = {20, 20, 120, 50};
    b.setTooltip("one line");
    f.ctx.update(0);
    f.ctx.queueEvent(f.win->id(), wb::PointerEvent{wb::PointerAction::Move, wb::PointerType::Mouse,
                                                   b.bounds().center(), 0, 0});
    f.ctx.update(0);
    f.ctx.update(0.6);
    wb::Widget* tip = nullptr;
    for (auto& c : f.win->overlay().children())
        if (c->typeName() == "Tooltip") tip = c.get();
    REQUIRE(tip);
    const wb::Style& s = tip->style();
    CHECK(tip->bounds().h == doctest::Approx(2 * f.line(s.fontSize) + s.padding.top + s.padding.bottom));
}

TEST_CASE("a Toast's text takes the line height") {
    auto height = [](bool withRule) {
        wb::test::RecordingRenderer r;
        wb::Context ctx;
        ctx.setRenderer(&r);
        wb::text::install(ctx);
        auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
        if (withRule) theme->rule({"Toast"}, {.lineHeight = 2.f});
        ctx.setTheme(theme);
        auto& win = ctx.createWindow({.size{800, 600}});
        wb::Toast& t = wb::notify(win, "Saved the file to disk, and then some more words to wrap it onto lines");
        ctx.update(0);
        return t.bounds().h - t.style().padding.top - t.style().padding.bottom;
    };
    const float plain = height(false), twice = height(true);
    REQUIRE(plain > 0);
    CHECK(twice == doctest::Approx(2 * plain));
}

TEST_CASE("single-line widgets ignore the line height") {
    for (const char* type : {"Button", "TextField"}) {
        CAPTURE(type);
        Pitched f(type);
        auto& cv = f.win->root().add<wb::Canvas>();
        wb::Widget& w = std::string_view(type) == "Button" ? static_cast<wb::Widget&>(cv.add<wb::Button>("Hello"))
                                                            : cv.add<wb::TextField>("Hello");
        f.ctx.update(0);
        const float withRule = w.bounds().h;
        f.theme->clearRules();
        f.ctx.setTheme(std::make_shared<wb::Theme>(*wb::themes::dark()));
        f.ctx.update(0);
        CHECK(w.bounds().h == doctest::Approx(withRule));
    }
}

TEST_CASE("a line height transition from the font's own never brings the lines closer than its pitch") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    wb::text::FontSystem& fs = wb::text::install(ctx);
    auto th = std::make_shared<wb::Theme>(*wb::themes::dark());
    th->rule({"Label"}, {.padding = wb::Insets{}, .fontSize = 20, .transitionSeconds = 1.f});
    th->rule({"Label", "", wb::WidgetState::Hovered}, {.lineHeight = 1.5f});
    ctx.setTheme(th);
    auto& win = ctx.createWindow({.size = {400, 300}});
    auto& l = win.root().add<wb::Canvas>().add<wb::Label>("one\ntwo");
    ctx.update(0);
    const float own = 2 * fs.metricsFor({"Inter"}, 20, 1).lineHeight;
    CHECK(l.bounds().h == doctest::Approx(own));
    wb::test::setState(l, wb::WidgetState::Hovered);
    for (int i = 0; i < 12; ++i) {
        ctx.update(0.1);
        CAPTURE(i);
        CHECK(l.bounds().h >= own);
    }
    CHECK(l.bounds().h > own);  // it got there: 1.5 times the pitch
}

TEST_CASE("extreme letter spacing is clamped, measures finite and never wraps one cluster per line") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    wb::text::FontSystem& fs = wb::text::install(ctx);
    wb::TextOptions huge;
    huge.letterSpacing = 1e38f;
    wb::TextOptions max;
    max.letterSpacing = wb::kMaxLetterSpacing;
    const wb::Size h = fs.measureFor("abc def", {"Inter"}, 16, 2, huge);
    CHECK(std::isfinite(h.w));
    CHECK(h == fs.measureFor("abc def", {"Inter"}, 16, 2, max));
    const wb::TextRun run{"abc def", {"Inter"}, 16};
    const wb::GlyphRun rich = fs.shapeRunsFor(std::span<const wb::TextRun>(&run, 1), 2, huge);
    CHECK(std::isfinite(rich.size.w));
    CHECK(rich.size == h);
    for (const wb::Rect& d : rich.dst) CHECK(std::isfinite(d.x));

    // A large negative spacing with wrap: the clusters overlap, so the text fits on one line.
    for (const float s : {-1e6f, -wb::kMaxLetterSpacing, -60.0f}) {
        CAPTURE(s);
        wb::TextOptions neg;
        neg.letterSpacing = s;
        neg.maxWidth = 50;
        neg.wrap = true;
        CHECK(fs.shapeFor("abc def ghi", {"Inter"}, 16, 1, neg).lineCount == 1);
        const wb::TextRun words{"abc def ghi", {"Inter"}, 16};
        CHECK(fs.shapeRunsFor(std::span<const wb::TextRun>(&words, 1), 1, neg).lineCount == 1);
        CHECK(fs.FontProvider::shapeRunsFor(std::span<const wb::TextRun>(&words, 1), 1, neg).lineCount == 1);
    }

    // A style clamps it too.
    auto& win = ctx.createWindow({.size{400, 100}});
    auto& l = win.root().add<wb::Canvas>().add<wb::Label>("abc");
    l.setStylePatch(wb::StylePatch{.letterSpacing = 1e38f});
    ctx.update(0);
    CHECK(l.style().letterSpacing == wb::kMaxLetterSpacing);
    CHECK(std::isfinite(l.bounds().w));
    l.setStylePatch(wb::StylePatch{.letterSpacing = -1e38f});
    ctx.update(0);
    CHECK(l.style().letterSpacing == -wb::kMaxLetterSpacing);
}

TEST_CASE_TEMPLATE("a wrapped toggle breaks its text where a wrapped Label does", T, wb::Checkbox, wb::Radio,
                   wb::Switch) {
    constexpr float kInf = std::numeric_limits<float>::infinity();
    const std::string text = "Send a report when the app stops, with the last 20 lines of its log.";
    Fonts f;
    auto& win = f.ctx.createWindow({.size{600, 400}});
    auto& col = win.root().add<wb::Column>();
    auto& label = col.add<wb::Label>(text);
    label.setWrap(true);
    auto& toggle = col.template add<T>(text);
    toggle.setWrap(true);
    for (wb::Widget* w : {static_cast<wb::Widget*>(&label), static_cast<wb::Widget*>(&toggle)})
        w->setStylePatch(wb::StylePatch{.padding = wb::Insets{}, .fontSize = kSize});
    f.ctx.update(0);
    const float before = toggle.measure({kInf, kInf}).w - label.measure({kInf, kInf}).w;
    CHECK(before == doctest::Approx(toggle.typeName() == "Switch" ? 44 : 24));
    for (const float width : {0.f, 90.f, 133.5f, 250.f, 400.f}) {
        CAPTURE(width);
        const wb::Size want = label.measure({width, kInf}), got = toggle.measure({before + width, kInf});
        CHECK(got.w == doctest::Approx(before + want.w));
        CHECK(got.h == doctest::Approx(want.h));
        CHECK(got.h > 1.5f * f.line());
        // At its own width it has the same lines (with no room, short words had lines of their own).
        if (width > 0) CHECK(toggle.measure({got.w, kInf}).h == doctest::Approx(got.h));
    }
    // The style's line height counts while it wraps, and only then.
    const float one = toggle.measure({kInf, kInf}).h, lines = toggle.measure({before + 250, kInf}).h;
    toggle.setStylePatch(wb::StylePatch{.padding = wb::Insets{}, .fontSize = kSize, .lineHeight = 2.f});
    f.ctx.update(1);
    CHECK(toggle.measure({before + 250, kInf}).h == doctest::Approx(2 * lines));
    if constexpr (std::is_same_v<T, wb::Switch>) {  // its track is centred on the taller first line
        toggle.layout().preferred.w = before + 250;
        toggle.layout().crossAlign = wb::Align::Start;
        f.ctx.update(1);
        REQUIRE(toggle.bounds().h == doctest::Approx(2 * lines));
        const float first = toggle.measure({kInf, kInf}).h;
        REQUIRE(first > 1.5f * one);
        CHECK(toggle.thumbRect().center().y == doctest::Approx(toggle.bounds().y + first * 0.5f));
    }
    toggle.setWrap(false);
    CHECK(toggle.measure({before + 250, kInf}).h == doctest::Approx(one));
}
