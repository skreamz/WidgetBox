#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "bidi_support.hpp"
#include "text_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/detail/text_layout.hpp"
#include "widgetbox/text.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/theme.hpp"

namespace {

void pressKey(wb::Context& ctx, wb::Window& win, wb::Key k) {
    ctx.queueEvent(win.id(), wb::KeyEvent{k, true});
    ctx.update(0);
}

}  // namespace

TEST_CASE("the caret never stops inside a cluster with real shaping") {
    wb::Context ctx;
    wb::text::install(ctx);
    auto& win = ctx.createWindow({.size{600, 400}});
    // A decomposed e + U+0301 (3 bytes), x, then man ZWJ woman ZWJ girl (one cluster, 18 bytes).
    auto& te = win.root().add<wb::TextEdit>(
        "e\xCC\x81x\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7");
    ctx.update(0);
    te.focus();
    te.setSelection({{0, 0}, {0, 0}});
    pressKey(ctx, win, wb::Key::Right);
    CHECK(te.caret() == wb::TextPosition{0, 3});
    pressKey(ctx, win, wb::Key::Right);
    CHECK(te.caret() == wb::TextPosition{0, 4});
    pressKey(ctx, win, wb::Key::Right);
    CHECK(te.caret() == wb::TextPosition{0, 22});
    pressKey(ctx, win, wb::Key::Left);
    CHECK(te.caret() == wb::TextPosition{0, 4});
    pressKey(ctx, win, wb::Key::Left);
    CHECK(te.caret() == wb::TextPosition{0, 3});
    pressKey(ctx, win, wb::Key::Left);
    CHECK(te.caret() == wb::TextPosition{0, 0});
    // A click inside the cluster lands on one of its edges.
    CHECK(te.positionAt({te.bounds().x + 8 + 1, te.bounds().y + 10}).column % 3 == 0);
}

TEST_CASE("Left and Right follow the glyphs of a right-to-left run") {
    wb::Context ctx;
    auto& fs = wb::text::install(ctx);
    fs.addFont("Inter", wb::test::hebrewFont());
    auto& win = ctx.createWindow({.size{600, 400}});
    const std::string_view shalom = "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D";
    auto& te = win.root().add<wb::TextEdit>(shalom);
    ctx.update(0);
    te.focus();
    te.setSelection({{0, 0}, {0, 0}});
    const auto stops = fs.caretStops(shalom, "Inter", te.style().fontSize, 1);
    REQUIRE(stops.size() == 5);
    REQUIRE(stops.front().x > stops.back().x);  // right to left
    for (std::size_t i = 0; i < stops.size(); ++i) {
        CHECK(te.caret() == wb::TextPosition{0, stops[i].byte});
        const auto area = te.textInputArea();
        REQUIRE(area);
        CHECK(area->cursorX == doctest::Approx(stops[i].x).epsilon(1e-4));
        // The cluster's box starts, in reading order, at its right edge.
        if (i + 1 < stops.size()) {
            const auto r = te.rectAt(te.caret());
            REQUIRE(r);
            CHECK(r->x + r->w == doctest::Approx(te.bounds().x + te.style().padding.left + stops[i].x).epsilon(1e-4));
        }
        pressKey(ctx, win, wb::Key::Left);
    }
    CHECK(te.caret() == wb::TextPosition{0, 8});
    pressKey(ctx, win, wb::Key::Right);
    CHECK(te.caret() == wb::TextPosition{0, 6});
}

TEST_CASE("a chunk boundary never splits a cluster with real shaping") {
    wb::Context ctx;
    wb::text::install(ctx);
    auto& win = ctx.createWindow({.size{600, 400}});
    // 2047 a's, then e + U+0301 across the 2048-byte chunk limit, then z.
    std::string text(2047, 'a');
    text += "e\xCC\x81z";
    auto& te = win.root().add<wb::TextEdit>(text);
    ctx.update(0);
    te.focus();
    te.setSelection({{0, 2047}, {0, 2047}});
    pressKey(ctx, win, wb::Key::Right);
    CHECK(te.caret() == wb::TextPosition{0, 2050});
    pressKey(ctx, win, wb::Key::Left);
    CHECK(te.caret() == wb::TextPosition{0, 2047});
}

TEST_CASE("Backspace removes a whole cluster with real shaping") {
    wb::Context ctx;
    wb::text::install(ctx);
    auto& win = ctx.createWindow({.size{600, 400}});
    // A decomposed e + U+0301 (3 bytes): one cluster.
    auto& te = win.root().add<wb::TextEdit>("e\xCC\x81");
    ctx.update(0);
    te.focus();
    te.setSelection({{0, 3}, {0, 3}});
    pressKey(ctx, win, wb::Key::Backspace);
    CHECK(te.text().empty());
    CHECK(te.caret() == wb::TextPosition{0, 0});
}

TEST_CASE("wrapping never splits a cluster with real shaping") {
    wb::Context ctx;
    wb::text::install(ctx);
    // A one-unit text box: every cluster on a row of its own.
    auto& win = ctx.createWindow({.size{17, 400}});
    // Two decomposed e + U+0301, x, then man ZWJ woman ZWJ girl (one cluster, bytes 7-25).
    auto& te = win.root().add<wb::TextEdit>(
        "e\xCC\x81" "e\xCC\x81" "x\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7");
    te.setWrapMode(wb::WrapMode::Viewport);
    te.setHeightInLines(1, 0);
    ctx.update(0);
    const float lh = te.lineHeight();
    const float pad = te.style().padding.top + te.style().padding.bottom;
    CHECK(std::lround((te.measure({1e6f, 1e9f}).h - pad) / lh) == 4);
    const float x = te.bounds().x + te.style().padding.left;
    const float y0 = te.bounds().y + te.style().padding.top;
    const std::size_t starts[] = {0, 3, 6, 7};
    for (std::size_t r = 0; r < 4; ++r) {
        CAPTURE(r);
        CHECK(te.positionAt({x, y0 + (static_cast<float>(r) + 0.5f) * lh}).column == starts[r]);
    }
}

namespace {

// A TextEdit over real fonts whose span class "bold" is drawn in Inter SemiBold.
struct SpanFonts {
    wb::Context ctx;
    wb::text::FontSystem& fs = wb::text::install(ctx);
    std::shared_ptr<wb::Theme> theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    wb::Window& win = ctx.createWindow({.size{600, 400}});
    wb::TextEdit* te = nullptr;
    explicit SpanFonts(std::string_view text) {
        theme->rule({"TextSpan", "bold"}, {.fontFamily = std::string("Inter SemiBold")});
        ctx.setTheme(theme);
        te = &win.root().add<wb::TextEdit>(text);
        ctx.update(0);
    }
};

// The left edge (physical px, scale 1) of each glyph quad drawn from the font system's pages.
std::vector<float> glyphLefts(const wb::DrawList& dl, const wb::text::FontSystem& fs) {
    std::vector<float> out;
    for (const auto& c : dl.commands) {
        if (std::find(fs.pages().begin(), fs.pages().end(), c.texture) == fs.pages().end()) continue;
        for (std::uint32_t i = c.indexOffset; i + 5 < c.indexOffset + c.indexCount; i += 6) {
            float x = HUGE_VALF;
            for (std::uint32_t k = 0; k < 6; ++k) x = std::min(x, dl.vertices[dl.indices[i + k]].pos.x);
            out.push_back(x);
        }
    }
    return out;
}

}  // namespace

TEST_CASE("a span family edge inside a cluster keeps the cluster whole with real shaping") {
    // e + U+0301 (3 bytes), then x; the family span ends inside the cluster.
    SpanFonts f("e\xCC\x81x");
    const wb::TextSpan sp[] = {{0, 1, f.te->spanClass("bold")}};
    f.te->setLineSpans(f.te->spanLayer("s"), 0, sp);
    f.ctx.update(0);
    f.te->focus();
    f.te->setSelection({{0, 0}, {0, 0}});
    pressKey(f.ctx, f.win, wb::Key::Right);
    CHECK(f.te->caret() == wb::TextPosition{0, 3});
    pressKey(f.ctx, f.win, wb::Key::Right);
    CHECK(f.te->caret() == wb::TextPosition{0, 4});
    pressKey(f.ctx, f.win, wb::Key::Left);
    pressKey(f.ctx, f.win, wb::Key::Left);
    CHECK(f.te->caret() == wb::TextPosition{0, 0});
}

TEST_CASE("glyphs in a span's family sit on that family's caret stops with real shaping") {
    SpanFonts f("mmmm mmmm mmmm");
    const float size = f.te->style().fontSize;
    const auto plainStops = f.fs.caretStops("mmmm ", "Inter", size, 1);
    const auto boldStops = f.fs.caretStops("mmmm", "Inter SemiBold", size, 1);
    const auto plainWord = f.fs.caretStops("mmmm", "Inter", size, 1);
    REQUIRE(boldStops.back().x != doctest::Approx(plainWord.back().x));  // the families differ
    const wb::TextSpan sp[] = {{5, 9, f.te->spanClass("bold")}};
    f.te->setLineSpans(f.te->spanLayer("s"), 0, sp);
    f.ctx.update(0);
    const auto r5 = f.te->rectAt({0, 5}), r9 = f.te->rectAt({0, 9});
    REQUIRE(r5);
    REQUIRE(r9);
    // The caret stops: the bold chunk is as wide as Inter SemiBold measures it.
    const float originX = f.te->bounds().x + f.te->style().padding.left;
    CHECK(r5->x == doctest::Approx(originX + plainStops.back().x).epsilon(1e-4));
    CHECK(r9->x - r5->x == doctest::Approx(boldStops.back().x).epsilon(1e-4));
    for (std::size_t k = 0; k + 1 < boldStops.size(); ++k) {
        const auto r = f.te->rectAt({0, 5 + k});
        REQUIRE(r);
        CHECK(r->x == doctest::Approx(r5->x + boldStops[k].x).epsilon(1e-4));
    }
    // The painted glyphs: the bold ones where Inter SemiBold shapes them from the chunk's x.
    const auto lefts = glyphLefts(f.ctx.paintWindow(f.win), f.fs);
    const wb::GlyphRun bold = f.fs.shape("mmmm", "Inter SemiBold", size, 1, {});
    const wb::GlyphRun tail = f.fs.shape(" mmmm", "Inter", size, 1, {});
    REQUIRE(lefts.size() == 4 + bold.dst.size() + tail.dst.size());
    for (std::size_t k = 0; k < bold.dst.size(); ++k)
        CHECK(lefts[4 + k] == doctest::Approx(std::round(r5->x) + std::round(bold.dst[k].x)).epsilon(1e-4));
    for (std::size_t k = 0; k < tail.dst.size(); ++k)
        CHECK(lefts[4 + bold.dst.size() + k] ==
              doctest::Approx(std::round(r9->x) + std::round(tail.dst[k].x)).epsilon(1e-4));
}

namespace {

// An editor in Inter with Hebrew and Arabic letters, wide enough for one row.
struct MixedFonts {
    wb::Context ctx;
    wb::text::FontSystem& fs = wb::text::install(ctx);
    wb::Window& win = ctx.createWindow({.size{4000, 100}});
    wb::TextEdit& te;
    explicit MixedFonts(float spacing) : te(withFonts(*this).root().add<wb::TextEdit>()) {
        auto th = std::make_shared<wb::Theme>(*wb::themes::dark());
        th->rule({"TextEdit"}, {.letterSpacing = spacing});
        ctx.setTheme(th);
        ctx.update(0);
    }
    static wb::Window& withFonts(MixedFonts& f) {
        f.fs.addFont("Inter", wb::test::hebrewFont());
        f.fs.addFont("Inter", wb::test::arabicFont());
        return f.win;
    }
    float left() const { return te.bounds().x + te.style().padding.left; }
};

std::string mixedLine(std::mt19937& rng) {
    constexpr std::array<std::string_view, 22> kParts{
        "AV", "office", " ", "  ", "12", "3.4", "(", ")", "\t", "e\xCC\x81", "\xF0\x9F\x98\x80",
        "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D", "\xD7\x90", "\xD7\x91\xD6\xB0", "\xD8\xB3\xD9\x84\xD8\xA7\xD9\x85",
        "\xD8\xA8\xD8\xA8", "\xD9\xA1\xD9\xA2", "-", ", ", "\xE2\x80\x8F", "\xE2\x80\x8E", "word "};
    // A direction mark beside an Arabic letter is left out: letters join across it in one layout and not
    // over a chunk's edge ("Arabic letters do not join across a direction mark").
    const auto arabic = [](std::string_view part) { return part[0] == '\xD8'; };
    const auto mark = [](std::string_view part) { return part.starts_with("\xE2\x80"); };
    std::string s;
    std::string_view last = " ";
    for (std::size_t n = 1 + rng() % 14; n > 0; --n) {
        const std::string_view part = kParts[rng() % kParts.size()];
        if ((arabic(last) && mark(part)) || (mark(last) && (arabic(part) || mark(part)))) continue;
        s += part;
        last = part;
    }
    return s;
}

}  // namespace

TEST_CASE("TextEdit bidi: carets stand where one plain layout puts them with real shaping") {
    for (const float spacing : {0.f, 2.f, -1.f}) {
        std::mt19937 rng(11);
        MixedFonts f(spacing);
        for (int round = 0; round < 700; ++round) {
            const std::string s = mixedLine(rng);
            const wb::TextDirection d = std::array{wb::TextDirection::Auto, wb::TextDirection::LeftToRight,
                                                   wb::TextDirection::RightToLeft}[rng() % 3];
            CAPTURE(s);
            CAPTURE(spacing);
            CAPTURE(static_cast<int>(d));
            f.te.setTextDirection(d);
            f.te.setText(s);
            f.ctx.update(0);
            wb::TextOptions o;
            o.letterSpacing = spacing;
            o.direction = d;
            const auto stops = f.fs.caretStopsFor(s, {"Inter"}, f.te.style().fontSize, 1, o);
            // Tabs stand at the editor's own steps (setTabWidth), which are the plain layout's by default.
            for (std::size_t i = 0; i + 1 < stops.size(); ++i) {
                CAPTURE(i);
                const auto r = f.te.rectAt({0, stops[i].byte});
                REQUIRE(r);
                const float a = std::min(stops[i].x, stops[i + 1].before), b = std::max(stops[i].x, stops[i + 1].before);
                CHECK(std::fabs(r->x - f.left() - a) < 0.5f);
                if (b - a > 2) CHECK(std::fabs(r->w - (b - a)) < 0.5f);
            }
        }
    }
}

TEST_CASE("TextEdit bidi: glyphs are painted where one plain layout paints them with real shaping") {
    for (const float spacing : {0.f, 3.f}) {
        std::mt19937 rng(12);
        MixedFonts f(spacing);
        const wb::TextOptions o{.letterSpacing = spacing};
        for (int round = 0; round < 200; ++round) {
            const std::string s = mixedLine(rng);
            CAPTURE(s);
            f.te.setText(s);
            f.ctx.update(0);
            std::vector<float> got = glyphLefts(f.ctx.paintWindow(f.win), f.fs), want;
            const wb::GlyphRun run = f.fs.shape(s, "Inter", f.te.style().fontSize, 1, o);
            const auto stops = f.fs.caretStopsFor(s, {"Inter"}, f.te.style().fontSize, 1, o);
            const float shift = wb::detail::trailingBlankRoom(s, stops, o);
            for (const wb::Rect& r : run.dst) want.push_back(f.left() + shift + r.x);
            std::ranges::sort(got);
            std::ranges::sort(want);
            REQUIRE(got.size() == want.size());
            for (std::size_t i = 0; i < got.size(); ++i) CHECK(std::fabs(got[i] - want[i]) < 1.6f);  // whole pixels, twice
        }
    }
}

TEST_CASE("TextEdit bidi: rows of mixed text with letter spacing fit the width") {
    // The spacing after a row's last cluster is not shown: a negative one must not let a wider row through. The
    // outermost box may hold the spacing to the blanks that hang beside it, and a negative one draws the text over
    // a hanging tab, past the edge when the tab is narrower.
    for (const float spacing : {-3.f, 0.f, 4.f}) {
        std::mt19937 rng(14);
        MixedFonts f(spacing);
        f.te.setWrapMode(wb::WrapMode::Viewport);
        const float gap = std::max(0.f, spacing);
        int rows = 0;
        for (int round = 0; round < 300; ++round) {
            std::string s;
            for (std::size_t n = 10 + rng() % 40; n > 0; --n)
                s += std::array<std::string_view, 10>{"m", "word", "i", "\xD7\x90", "\xD7\xA9\xD7\x9C", " ", " ", "  ", "7", "\t"}[rng() % 10];
            CAPTURE(s);
            CAPTURE(spacing);
            const bool rtl = rng() % 2 == 0;
            CAPTURE(rtl);
            f.te.setTextDirection(rtl ? wb::TextDirection::RightToLeft : wb::TextDirection::LeftToRight);
            f.te.setText(s + "\xD7\x90");
            f.win.resize({100 + static_cast<float>(rng() % 60), 1200});
            f.ctx.update(0);
            const float width = f.te.bounds().w - f.te.style().padding.left - f.te.style().padding.right;
            for (std::size_t i = 0; i < s.size(); ++i) {
                if (s[i] == ' ' || s[i] == '\t' || (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) continue;
                CAPTURE(i);
                const auto r = f.te.rectAt({0, i});
                REQUIRE(r);
                CHECK(r->x - f.left() > -0.1f - (rtl ? std::fabs(spacing) : 0));
                CHECK(r->x + r->w - f.left() < width + 0.1f + (rtl ? 0 : gap));
                rows += r->y > f.te.bounds().y + 30;
            }
        }
        CHECK(rows > 0);
    }
}

TEST_CASE("TextEdit bidi: right-to-left text before hanging blanks keeps to the width with letter spacing") {
    // The blanks are a chunk of their own, as a tab or at a family's edge: the spacing beside them hangs too.
    const std::string word = wb::test::bidiText("ABCDEFGH");
    for (const float spacing : {4.f, 8.f, -1.f}) {
        for (const std::string_view blanks : {"\t", "   ", " \t "}) {
            CAPTURE(spacing);
            CAPTURE(blanks);
            MixedFonts f(spacing);
            f.fs.addFont("Other", wb::test::hebrewFont());
            f.te.setTextDirection(wb::TextDirection::RightToLeft);
            f.te.setWrapMode(wb::WrapMode::Viewport);
            f.te.setText(word + std::string(blanks) + wb::test::bidiText("JK"));
            f.te.setSpanStyle("fam", wb::TextSpanStyle{.fontFamily = "Other"});
            const wb::TextSpan span{static_cast<std::uint32_t>(word.size()),
                                    static_cast<std::uint32_t>(word.size() + blanks.size()), f.te.spanClass("fam")};
            f.te.setLineSpans(f.te.spanLayer("s", 1), 0, std::span<const wb::TextSpan>(&span, 1));
            int hanging = 0;
            for (int w = 60; w < 180; ++w) {
                CAPTURE(w);
                f.win.resize({static_cast<float>(w), 1200});
                f.ctx.update(0);
                const float width = f.te.bounds().w - f.te.style().padding.left - f.te.style().padding.right;
                const auto first = f.te.rectAt({0, 0}), last = f.te.rectAt({0, word.size() - 2});
                REQUIRE(first);
                REQUIRE(last);
                CHECK(first->x + first->w - f.left() < width + 0.1f);
                const auto after = f.te.rectAt({0, word.size() + blanks.size()});
                REQUIRE(after);
                hanging += first->y == last->y && after->y > last->y;
            }
            CHECK(hanging > 0);
        }
    }
}

TEST_CASE("TextEdit marks: shown marks keep a line in its bytes' order with real shaping") {
    // A published attack ("Trojan Source"): obeyed, its marks turn the condition and the comment around.
    const std::string s = "/*\xE2\x80\xAE } \xE2\x81\xA6if (isAdmin)\xE2\x81\xA9 \xE2\x81\xA6 begin admins only */";
    for (const float spacing : {0.f, 4.f, -1.f}) {
        CAPTURE(spacing);
        MixedFonts f(spacing);
        f.te.setText(s);
        f.ctx.update(0);
        const auto inOrder = [&] {
            float last = f.left() - 1;
            for (std::size_t i = 0; i < s.size(); ++i) {
                if ((static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) continue;
                const auto r = f.te.rectAt({0, i});
                REQUIRE(r);
                if (!(r->x > last)) return false;
                last = r->x;
            }
            return true;
        };
        CHECK_FALSE(inOrder());
        f.te.setDirectionMarksShown(true);
        f.ctx.update(0);
        CHECK(inOrder());
        // Each mark's code is drawn between its two caret stops, four digits, and no digit anywhere else.
        const std::vector<float> lefts = glyphLefts(f.ctx.paintWindow(f.win), f.fs);
        std::size_t letters = 0, marks = 0;
        for (std::size_t i = 0; i < s.size(); ++i) {
            const auto byte = static_cast<unsigned char>(s[i]);
            if ((byte & 0xC0) == 0x80) continue;
            letters += byte < 0x80 && s[i] != ' ';
            if (byte < 0x80) continue;
            ++marks;
            CAPTURE(i);
            const auto from = f.te.rectAt({0, i}), to = f.te.rectAt({0, i + 3});
            REQUIRE(from);
            REQUIRE(to);
            CHECK(std::ranges::count_if(lefts, [&](float x) {
                      // The digits stand in the box, clear of its edges (and of the letters beside it).
                      return x > from->x + 2 && x < from->x + from->w - 2;
                  }) == 4);
            CHECK(from->x + from->w <= to->x + 0.1f + std::max(0.f, -spacing));
        }
        CHECK(marks == 4);
        CHECK(lefts.size() == letters + 4 * marks);
    }
}

TEST_CASE("TextEdit marks: wrapped rows with shown marks fit the width with real shaping") {
    for (const float spacing : {-1.f, 0.f, 4.f}) {
        std::mt19937 rng(15);
        MixedFonts f(spacing);
        f.te.setWrapMode(wb::WrapMode::Viewport).setDirectionMarksShown(true);
        int rows = 0;
        for (int round = 0; round < 200; ++round) {
            std::string s;
            for (std::size_t n = 10 + rng() % 40; n > 0; --n)
                s += std::array<std::string_view, 8>{"m", "word", "\xD7\x90", "\xD7\xA9\xD7\x9C", " ", "7", "\xE2\x80\xAE",
                                                     "\xE2\x81\xA6"}[rng() % 8];
            CAPTURE(s);
            CAPTURE(spacing);
            const bool rtl = rng() % 2 == 0;
            f.te.setTextDirection(rtl ? wb::TextDirection::RightToLeft : wb::TextDirection::LeftToRight);
            f.te.setText(s + "\xD7\x90");
            f.win.resize({100 + static_cast<float>(rng() % 60), 1200});
            f.ctx.update(0);
            const float width = f.te.bounds().w - f.te.style().padding.left - f.te.style().padding.right;
            for (std::size_t i = 0; i < s.size(); ++i) {
                if (s[i] == ' ' || (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) continue;
                CAPTURE(i);
                const auto r = f.te.rectAt({0, i});
                REQUIRE(r);
                CHECK(r->x - f.left() > -0.1f - (rtl ? std::fabs(spacing) : 0));
                CHECK(r->x + r->w - f.left() < width + 0.1f + (rtl ? 0 : std::max(0.f, spacing)));
                rows += r->y > f.te.bounds().y + 30;
            }
        }
        CHECK(rows > 0);
    }
}

TEST_CASE("TextEdit bidi: Arabic letters do not join across a direction mark") {
    // One plain layout shapes the letters on both sides of the mark together; the editor cuts the line where the
    // level changes, and each part is shaped alone. Its boxes still touch, and carets follow what is painted.
    MixedFonts f(0);
    const std::string s = "\xD8\xA8\xD8\xA8\xE2\x80\x8E\xD8\xA8\xD8\xA8";
    f.te.setText(s);
    f.ctx.update(0);
    float edge = 0;
    for (const std::size_t at : {9, 7, 4, 2, 0}) {
        CAPTURE(at);
        const auto r = f.te.rectAt({0, at});
        REQUIRE(r);
        CHECK(std::fabs(r->x - f.left() - edge) < 0.01f);
        if (at != 4) edge += r->w;
    }
}
