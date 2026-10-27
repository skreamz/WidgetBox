#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/text_document.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/text_edit_hooks.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widgets.hpp"

// MonoTestFont at the theme's size 14: every code point advances 8.4 and a line is 16.8 high.
// The editor's padding is {8, 6, 8, 6}, so in a 600 x 400 window the text box is
// {8, 6, 584, 388} and row r's top is at 6 + 16.8 r (unscrolled).

namespace {

using wb::TextPosition;
using wb::TextSpan;

constexpr float kCell = 8.4f;
constexpr float kLine = 16.8f;
constexpr wb::Color kRed{255, 0, 0, 255}, kBlue{0, 0, 255, 255}, kGreen{0, 160, 0, 255};

// MonoTestFont that records the family of every caretStops and shape call.
struct FamilyFont : wb::MonoTestFont {
    std::vector<std::string>* stops = nullptr;
    std::vector<std::string>* shapes = nullptr;
    std::vector<wb::CaretStop> caretStops(std::string_view utf8, std::string_view family, float size,
                                          float scale) override {
        if (stops) stops->emplace_back(family);
        return MonoTestFont::caretStops(utf8, family, size, scale);
    }
    wb::GlyphRun shape(std::string_view utf8, std::string_view family, float size, float scale,
                       const wb::TextOptions& opts) override {
        if (shapes) shapes->emplace_back(family);
        return MonoTestFont::shape(utf8, family, size, scale, opts);
    }
};

// A TextEdit filling a Column in a 600 x 400 window, under a copy of the dark theme with
// TextSpan rules: keyword red, bg green background, bold family "Bold", blue blue.
struct Fixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    std::shared_ptr<wb::Theme> theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    wb::Window& win = ctx.createWindow({.size{600, 400}});
    wb::Column& col = win.root().add<wb::Column>();
    wb::TextEdit& te = col.add<wb::TextEdit>();

    explicit Fixture(std::string_view text = {}) {
        ctx.setPlatform(&platform);
        theme->rule({"TextSpan", "keyword"}, {.foreground = kRed});
        theme->rule({"TextSpan", "bg"}, {.background = kGreen});
        theme->rule({"TextSpan", "bold"}, {.fontFamily = std::string("Bold")});
        theme->rule({"TextSpan", "blue"}, {.foreground = kBlue});
        ctx.setTheme(theme);
        te.setText(text);
        te.layout().stretch = 1;
        ctx.update(0);
    }
    const wb::DrawList& paint() { return ctx.paintWindow(win); }
};

// The colour of each glyph quad (textured commands, 6 indices a quad), in draw order.
std::vector<std::uint32_t> glyphColors(const wb::DrawList& dl) {
    std::vector<std::uint32_t> out;
    for (const auto& cmd : dl.commands) {
        if (cmd.effect == wb::Effect::Solid || cmd.effect == wb::Effect::Shadow) continue;
        for (std::uint32_t i = cmd.indexOffset; i + 5 < cmd.indexOffset + cmd.indexCount; i += 6)
            out.push_back(dl.vertices[dl.indices[i]].color);
    }
    return out;
}

// Solid axis-aligned rects of colour c (Painter::fillRect's two triangles), with the index of
// their first index in the draw list.
struct Fill {
    wb::Rect r;
    std::size_t at = 0;
};
std::vector<Fill> solidFills(const wb::DrawList& dl, wb::Color col) {
    std::vector<Fill> out;
    const std::uint32_t packed = col.packABGR();
    for (const auto& cmd : dl.commands) {
        if (cmd.effect != wb::Effect::Solid) continue;
        for (std::uint32_t i = cmd.indexOffset; i + 5 < cmd.indexOffset + cmd.indexCount; i += 3) {
            const auto& a = dl.vertices[dl.indices[i]];
            const auto& b = dl.vertices[dl.indices[i + 1]];
            const auto& c = dl.vertices[dl.indices[i + 2]];
            if (a.color != packed || b.color != packed || c.color != packed) continue;
            if (a.pos.y != b.pos.y || b.pos.x != c.pos.x || !(b.pos.x > a.pos.x) || !(c.pos.y > b.pos.y))
                continue;
            out.push_back({{a.pos.x, a.pos.y, b.pos.x - a.pos.x, c.pos.y - b.pos.y}, i});
        }
    }
    return out;
}

std::vector<TextSpan> spansOf(const wb::TextEdit& te, wb::SpanLayerId layer, std::size_t line) {
    const auto s = te.lineSpans(layer, line);
    return {s.begin(), s.end()};
}

bool sameSpans(const std::vector<TextSpan>& a, const std::vector<TextSpan>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (a[i].begin != b[i].begin || a[i].end != b[i].end || a[i].cls != b[i].cls) return false;
    return true;
}

}  // namespace

TEST_CASE("a span colours its glyphs from the theme class") {
    Fixture f("int x");
    const auto kw = f.te.spanClass("keyword");
    CHECK(kw != 0);
    CHECK(f.te.spanClass("keyword") == kw);
    CHECK(f.te.spanClassName(kw) == "keyword");
    const auto layer = f.te.spanLayer("syntax");
    const TextSpan spans[] = {{0, 3, kw}};
    f.te.setLineSpans(layer, 0, spans);
    f.ctx.update(0);
    const std::uint32_t red = kRed.packABGR(), fg = f.te.style().foreground.packABGR();
    CHECK(glyphColors(f.paint()) == std::vector<std::uint32_t>{red, red, red, fg});
    // The theme edited in place: the looks are resolved again for its new generation.
    f.theme->rule({"TextSpan", "keyword"}, {.foreground = kBlue});
    f.ctx.update(0);
    const std::uint32_t blue = kBlue.packABGR();
    CHECK(glyphColors(f.paint()) == std::vector<std::uint32_t>{blue, blue, blue, fg});
    // While disabled, span foregrounds are ignored.
    f.te.setEnabled(false);
    f.ctx.update(0);
    const std::uint32_t off = f.te.style().foreground.packABGR();
    CHECK(glyphColors(f.paint()) == std::vector<std::uint32_t>{off, off, off, off});
}

TEST_CASE("an unthemed class paints like plain text") {
    Fixture f("int x");
    const auto layer = f.te.spanLayer("syntax");
    const TextSpan spans[] = {{0, 5, f.te.spanClass("comment")}};
    f.te.setLineSpans(layer, 0, spans);
    f.ctx.update(0);
    const std::uint32_t fg = f.te.style().foreground.packABGR();
    CHECK(glyphColors(f.paint()) == std::vector<std::uint32_t>{fg, fg, fg, fg});
    CHECK(solidFills(f.paint(), f.theme->resolve("TextSpan", "", 0).background).empty());
}

TEST_CASE("setSpanStyle overrides the theme and nullopt restores it") {
    Fixture f("int x");
    const auto layer = f.te.spanLayer("syntax");
    const TextSpan spans[] = {{0, 3, f.te.spanClass("keyword")}};
    f.te.setLineSpans(layer, 0, spans);
    f.te.setSpanStyle("keyword", wb::TextSpanStyle{.foreground = kBlue});
    f.ctx.update(0);
    const std::uint32_t red = kRed.packABGR(), blue = kBlue.packABGR(), fg = f.te.style().foreground.packABGR();
    CHECK(glyphColors(f.paint()) == std::vector<std::uint32_t>{blue, blue, blue, fg});
    f.te.setSpanStyle("keyword", std::nullopt);
    f.ctx.update(0);
    CHECK(glyphColors(f.paint()) == std::vector<std::uint32_t>{red, red, red, fg});
    // A class styled only in code, before any span uses it.
    f.te.setSpanStyle("type", wb::TextSpanStyle{.foreground = kGreen});
    const TextSpan typed[] = {{4, 5, f.te.spanClass("type")}};
    f.te.setLineSpans(layer, 0, typed);
    f.ctx.update(0);
    CHECK(glyphColors(f.paint()) == std::vector<std::uint32_t>{fg, fg, fg, kGreen.packABGR()});
}

TEST_CASE("a span background fills behind the selection") {
    Fixture f("int x");
    const auto layer = f.te.spanLayer("syntax");
    const TextSpan spans[] = {{0, 3, f.te.spanClass("bg")}};
    f.te.setLineSpans(layer, 0, spans);
    f.te.focus();
    f.te.setSelection({{0, 1}, {0, 4}});
    f.ctx.update(0);
    const auto& p = f.te.theme().tokens().palette;
    wb::Color selection = p.primary;
    selection.a = 0x66;
    const auto& dl = f.paint();
    const auto bg = solidFills(dl, kGreen);
    const auto sel = solidFills(dl, selection);
    REQUIRE(bg.size() == 1);
    REQUIRE(sel.size() == 1);
    CHECK(bg[0].r.x == doctest::Approx(8));
    CHECK(bg[0].r.w == doctest::Approx(3 * kCell));
    CHECK(bg[0].r.h == doctest::Approx(kLine));
    CHECK(bg[0].at < sel[0].at);
}

TEST_CASE("a span's font family splits shaping") {
    std::vector<std::string> stops, shapes;
    Fixture f("aaaa bbbb cccc\nplain");
    auto font = std::make_unique<FamilyFont>();
    font->stops = &stops;
    font->shapes = &shapes;
    f.ctx.setFontProvider(std::move(font));
    f.ctx.update(0);
    f.paint();
    const auto layer = f.te.spanLayer("syntax");
    const TextSpan spans[] = {{5, 9, f.te.spanClass("bold")}};
    f.te.setLineSpans(layer, 0, spans);
    f.te.resetStats();
    stops.clear();
    shapes.clear();
    f.ctx.update(0);
    f.paint();
    // Line 0 is measured again in three chunks, the middle one in "Bold"; line 1 is untouched.
    CHECK(f.te.stats().segmentsShaped == 3);
    CHECK(f.te.stats().chunksMeasured == 3);
    CHECK(std::count(stops.begin(), stops.end(), "Bold") == 1);
    CHECK(std::count(shapes.begin(), shapes.end(), "Bold") == 1);
    // The caret stops agree with the glyphs: the positions after the span are unchanged
    // (MonoTestFont ignores the family).
    const auto r = f.te.rectAt({0, 10});
    REQUIRE(r);
    CHECK(r->x == doctest::Approx(8 + 10 * kCell));
    // Changing only the colour of a span touches paint, not layout.
    const TextSpan coloured[] = {{5, 9, f.te.spanClass("bold")}, {0, 4, f.te.spanClass("keyword")}};
    f.te.setLineSpans(layer, 0, coloured);
    f.te.resetStats();
    f.ctx.update(0);
    f.paint();
    CHECK(f.te.stats().chunksMeasured == 0);
    CHECK(f.te.stats().segmentsShaped == 0);
    // Removing the family measures the line again, in one chunk.
    f.te.clearSpans(layer);
    f.te.resetStats();
    stops.clear();
    f.ctx.update(0);
    f.paint();
    CHECK(f.te.stats().chunksMeasured == 1);
    CHECK(std::count(stops.begin(), stops.end(), "Bold") == 0);
}

TEST_CASE("colour-only spans touch paint only") {
    Fixture f("int x = 1;\nsecond");
    f.paint();
    const auto layer = f.te.spanLayer("syntax");
    f.te.resetStats();
    const TextSpan spans[] = {{0, 3, f.te.spanClass("keyword")}, {4, 5, f.te.spanClass("bg")}};
    f.te.setLineSpans(layer, 0, spans);
    f.ctx.update(0);
    f.paint();
    CHECK(f.te.stats().chunksMeasured == 0);
    CHECK(f.te.stats().linesLaidOut == 0);
    CHECK(f.te.stats().segmentsShaped == 0);
}

TEST_CASE("spans are clamped, sorted and resolved by layer priority") {
    Fixture f("hello\na\xC3\xA9 b");
    const auto red = f.te.spanClass("keyword"), blue = f.te.spanClass("blue"), bg = f.te.spanClass("bg");
    const auto a = f.te.spanLayer("a", 0);
    const auto b = f.te.spanLayer("b", 1);
    CHECK(a != b);
    CHECK(f.te.spanLayer("a") == a);
    // Past the line's end, unsorted, empty, class 0 and unknown classes.
    const TextSpan raw[] = {{3, 100, red}, {0, 2, blue}, {2, 2, red}, {1, 3, 0}, {0, 1, 999}};
    f.te.setLineSpans(a, 0, raw);
    CHECK(sameSpans(spansOf(f.te, a, 0), {{0, 2, blue}, {3, 5, red}}));
    // Snapped outward to code-point boundaries: byte 2 is inside U+00E9 (bytes 1 and 2).
    const TextSpan inside[] = {{2, 3, red}};
    f.te.setLineSpans(a, 1, inside);
    CHECK(sameSpans(spansOf(f.te, a, 1), {{1, 3, red}}));
    // A line past the document and an unknown layer are ignored.
    f.te.setLineSpans(a, 7, inside);
    f.te.setLineSpans(static_cast<wb::SpanLayerId>(99), 0, inside);
    CHECK(f.te.lineSpans(a, 7).empty());
    CHECK(f.te.lineSpans(99, 0).empty());

    // Layer a red over [0, 5); layer b blue over [2, 3) and a background over [0, 5).
    const TextSpan la[] = {{0, 5, red}};
    const TextSpan lb[] = {{0, 5, bg}, {2, 3, blue}};
    f.te.setLineSpans(a, 0, la);
    f.te.setLineSpans(b, 0, lb);
    f.ctx.update(0);
    const std::uint32_t r = kRed.packABGR(), bl = kBlue.packABGR();
    const auto& dl = f.paint();
    const auto colours = glyphColors(dl);
    REQUIRE(colours.size() >= 5);
    CHECK(std::vector<std::uint32_t>(colours.begin(), colours.begin() + 5) ==
          std::vector<std::uint32_t>{r, r, bl, r, r});
    const auto fills = solidFills(dl, kGreen);
    REQUIRE(fills.size() == 1);
    CHECK(fills[0].r.w == doctest::Approx(5 * kCell));
    // The lower layer's priority raised above b: its red wins on glyph 2 too.
    f.te.spanLayer("a", 2);
    f.ctx.update(0);
    const auto again = glyphColors(f.paint());
    CHECK(std::vector<std::uint32_t>(again.begin(), again.begin() + 5) == std::vector<std::uint32_t>{r, r, r, r, r});
    // Within a layer, the later span wins where they overlap.
    const TextSpan overlap[] = {{0, 5, red}, {1, 2, blue}};
    f.te.setLineSpans(a, 0, overlap);
    f.ctx.update(0);
    const auto within = glyphColors(f.paint());
    CHECK(std::vector<std::uint32_t>(within.begin(), within.begin() + 5) ==
          std::vector<std::uint32_t>{r, bl, r, r, r});
    // clearSpans takes a line range.
    f.te.clearSpans(a, 1, 1);
    CHECK(f.te.lineSpans(a, 1).empty());
    CHECK(f.te.lineSpans(a, 0).size() == 2);
}

TEST_CASE("spans move with typing and shrink with deletions") {
    Fixture f("abcdef\nxy");
    const auto kw = f.te.spanClass("keyword");
    const auto layer = f.te.spanLayer("syntax");
    const TextSpan spans[] = {{0, 3, kw}};
    f.te.setLineSpans(layer, 0, spans);
    wb::TextDocument& doc = f.te.document();
    f.te.resetStats();
    doc.replace({{0, 1}, {0, 1}}, "X");  // inside: grows
    CHECK(sameSpans(spansOf(f.te, layer, 0), {{0, 4, kw}}));
    CHECK(f.te.stats().spansMapped == 1);
    doc.replace({{0, 1}, {0, 2}}, "");  // shrinks
    CHECK(sameSpans(spansOf(f.te, layer, 0), {{0, 3, kw}}));
    doc.replace({{0, 0}, {0, 0}}, "Y");  // at its start: shifts
    CHECK(sameSpans(spansOf(f.te, layer, 0), {{1, 4, kw}}));
    doc.replace({{0, 4}, {0, 4}}, "Z");  // at its end: does not grow
    CHECK(sameSpans(spansOf(f.te, layer, 0), {{1, 4, kw}}));
    doc.replace({{0, 0}, {0, 6}}, "");  // the whole span and more: gone
    CHECK(f.te.lineSpans(layer, 0).empty());
    // Joining lines: the second line's spans move to the first, shifted.
    f.te.setText("ab\ncd\nef");
    const TextSpan second[] = {{0, 2, kw}};
    f.te.setLineSpans(layer, 1, second);
    f.te.setLineSpans(layer, 2, second);
    doc.replace({{0, 2}, {1, 0}}, "");
    CHECK(f.te.lineSpans(layer, 0).size() == 1);
    CHECK(sameSpans(spansOf(f.te, layer, 0), {{2, 4, kw}}));
    // The later line moved up with its spans.
    CHECK(sameSpans(spansOf(f.te, layer, 1), {{0, 2, kw}}));
    // Inserted lines have none; the later lines move down.
    doc.replace({{0, 0}, {0, 0}}, "new\n\n");
    CHECK(f.te.lineSpans(layer, 0).empty());
    CHECK(f.te.lineSpans(layer, 1).empty());
    CHECK(sameSpans(spansOf(f.te, layer, 2), {{2, 4, kw}}));
    CHECK(sameSpans(spansOf(f.te, layer, 3), {{0, 2, kw}}));
}

TEST_CASE("Enter inside a span splits it onto the new line") {
    Fixture f("hello world");
    const auto kw = f.te.spanClass("keyword");
    const auto layer = f.te.spanLayer("syntax");
    const TextSpan spans[] = {{0, 5, kw}, {6, 11, kw}};
    f.te.setLineSpans(layer, 0, spans);
    f.te.focus();
    f.te.setSelection({{0, 2}, {0, 2}});
    f.ctx.update(0);
    f.ctx.queueEvent(f.win.id(), wb::KeyEvent{wb::Key::Enter, true, false, {}});
    f.ctx.update(0);
    REQUIRE(f.te.text() == "he\nllo world");
    CHECK(sameSpans(spansOf(f.te, layer, 0), {{0, 2, kw}}));
    CHECK(sameSpans(spansOf(f.te, layer, 1), {{0, 3, kw}, {4, 9, kw}}));
}

TEST_CASE("visibleLinesChanged reports the shown lines after scrolling") {
    std::string text;
    for (int i = 0; i < 100; ++i) text += "line " + std::to_string(i) + "\n";
    {
        wb::TextEdit loose(text);
        CHECK(loose.visibleLines() == std::pair<std::size_t, std::size_t>{0, 0});
    }
    Fixture f(text);
    // The text box is 388 high: rows [0, 24) meet it.
    CHECK(f.te.visibleLines() == std::pair<std::size_t, std::size_t>{0, 24});
    std::vector<std::pair<std::size_t, std::size_t>> seen;
    f.te.onVisibleLinesChanged([&](std::size_t a, std::size_t b) { seen.emplace_back(a, b); });
    f.te.setScrollOffset({0, 10 * kLine + 1});
    f.ctx.update(0);
    REQUIRE(seen.size() == 1);
    CHECK(seen[0] == std::pair<std::size_t, std::size_t>{10, 34});
    CHECK(f.te.visibleLines() == seen[0]);
    // Pushing spans emits nothing; neither does a layout that shows the same lines.
    const TextSpan spans[] = {{0, 4, f.te.spanClass("keyword")}};
    f.te.setLineSpans(f.te.spanLayer("syntax"), 12, spans);
    f.ctx.update(0);
    f.te.setTabWidth(8);
    f.ctx.update(0);
    CHECK(seen.size() == 1);
}

TEST_CASE("setText clears spans and reports the visible lines again") {
    Fixture f("one\ntwo");
    const auto kw = f.te.spanClass("keyword");
    const auto layer = f.te.spanLayer("syntax", 3);
    const TextSpan spans[] = {{0, 3, kw}};
    f.te.setLineSpans(layer, 0, spans);
    f.te.setSpanStyle("keyword", wb::TextSpanStyle{.foreground = kBlue});
    std::vector<std::pair<std::size_t, std::size_t>> seen;
    f.te.onVisibleLinesChanged([&](std::size_t a, std::size_t b) { seen.emplace_back(a, b); });
    f.te.setText("uno\ndos");
    CHECK(f.te.lineSpans(layer, 0).empty());
    f.ctx.update(0);
    REQUIRE(seen.size() == 1);
    CHECK(seen[0] == std::pair<std::size_t, std::size_t>{0, 2});
    // Classes, layers and overrides are kept.
    CHECK(f.te.spanClass("keyword") == kw);
    CHECK(f.te.spanLayer("syntax", 3) == layer);
    f.te.setLineSpans(layer, 0, spans);
    f.ctx.update(0);
    const std::uint32_t blue = kBlue.packABGR();
    const auto colours = glyphColors(f.paint());
    REQUIRE(colours.size() >= 3);
    CHECK(colours[0] == blue);
    // setDocument clears them too.
    f.te.setDocument(std::make_shared<wb::TextDocument>("x\ny"));
    CHECK(f.te.lineSpans(layer, 0).empty());
    f.ctx.update(0);
    CHECK(seen.size() == 2);
}

TEST_CASE("a host changed handler connected before the view sees spans already mapped") {
    auto doc = std::make_shared<wb::TextDocument>("abc def");
    std::vector<TextSpan> inHandler;
    wb::TextEdit* view = nullptr;
    wb::SpanLayerId layer = 0;
    doc->onChanged([&](const wb::TextChange&) {
        const auto s = view->lineSpans(layer, 0);
        inHandler.assign(s.begin(), s.end());
    });
    Fixture f;
    view = &f.te;
    f.te.setDocument(doc);
    layer = f.te.spanLayer("syntax");
    const auto kw = f.te.spanClass("keyword");
    const TextSpan spans[] = {{4, 7, kw}};
    f.te.setLineSpans(layer, 0, spans);
    doc->replace({{0, 0}, {0, 0}}, "xx");
    CHECK(sameSpans(inHandler, {{6, 9, kw}}));
}
