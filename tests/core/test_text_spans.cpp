#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "text_edit_detail.hpp"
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
    const TextSpan spans[] = {{0, 5, f.te.spanClass("no-theme-rule")}};
    f.te.setLineSpans(layer, 0, spans);
    f.ctx.update(0);
    const std::uint32_t fg = f.te.style().foreground.packABGR();
    CHECK(glyphColors(f.paint()) == std::vector<std::uint32_t>{fg, fg, fg, fg});
    CHECK(solidFills(f.paint(), f.theme->resolve("TextSpan", "", {}).background).empty());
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
    CHECK(f.te.lineSpans(static_cast<wb::SpanLayerId>(99), 0).empty());
    // Invalid (the value-initialised id) names no layer, even though "a" was the first one created.
    CHECK(a != wb::SpanLayerId::Invalid);
    f.te.setLineSpans(wb::SpanLayerId::Invalid, 0, inside);
    CHECK(f.te.lineSpans(wb::SpanLayerId::Invalid, 0).empty());
    CHECK(sameSpans(spansOf(f.te, a, 0), {{0, 2, blue}, {3, 5, red}}));
    f.te.clearSpans(wb::SpanLayerId::Invalid);
    CHECK(sameSpans(spansOf(f.te, a, 0), {{0, 2, blue}, {3, 5, red}}));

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
    // clearSpans takes a half-open line range, as visibleLines() reports.
    f.te.clearSpans(a, 1, 1);
    CHECK(f.te.lineSpans(a, 1).size() == 1);
    f.te.clearSpans(a, 1, 2);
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

TEST_CASE("spanGeneration changes when every span is dropped and only then") {
    Fixture f("one\ntwo\nthree");
    const auto kw = f.te.spanClass("keyword");
    const auto layer = f.te.spanLayer("syntax");
    const TextSpan spans[] = {{0, 3, kw}};
    std::uint64_t g = f.te.spanGeneration();
    // Ordinary edits and span calls keep it.
    f.te.setLineSpans(layer, 0, spans);
    f.te.clearSpans(layer, 0, 1);
    f.te.setLineSpans(layer, 1, spans);
    f.te.setSelection({{0, 3}, {0, 3}});
    f.te.typeText("x\n");
    f.te.applyEdits({{{{1, 0}, {2, 0}}, ""}});
    f.te.undo();
    f.te.document().applyEdits(std::vector<wb::TextReplace>{{{{0, 0}, {0, 0}}, "a"}});
    f.ctx.update(0);
    CHECK(f.te.spanGeneration() == g);
    // The same document again is no change.
    f.te.setDocument(f.te.sharedDocument());
    CHECK(f.te.spanGeneration() == g);
    // setText (the document's reset) and setDocument drop every span: it changes.
    f.te.setText("uno\ndos");
    CHECK(f.te.spanGeneration() != g);
    g = f.te.spanGeneration();
    auto mine = f.te.sharedDocument();
    f.te.setDocument(std::make_shared<wb::TextDocument>("x"));
    CHECK(f.te.spanGeneration() != g);
    g = f.te.spanGeneration();
    // Back to the first document: still a change (its spans were dropped).
    f.te.setDocument(mine);
    CHECK(f.te.spanGeneration() != g);
    g = f.te.spanGeneration();
    // A reset of a document shared with another view changes this view's too.
    auto& other = f.col.add<wb::TextEdit>();
    other.setDocument(mine);
    const std::uint64_t og = other.spanGeneration();
    mine->setText("shared");
    CHECK(f.te.spanGeneration() != g);
    CHECK(other.spanGeneration() != og);
}

TEST_CASE("a host changed handler connected before the view sees spans already mapped") {
    auto doc = std::make_shared<wb::TextDocument>("abc def");
    std::vector<TextSpan> inHandler;
    wb::TextEdit* view = nullptr;
    wb::SpanLayerId layer = wb::SpanLayerId::Invalid;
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

TEST_CASE("GapVector of strings matches a plain vector through inserts, erases and an empty gap") {
    std::mt19937 rng(7);
    for (int round = 0; round < 50; ++round) {
        wb::detail::GapVector<std::string> g;
        std::vector<std::string> v;
        const std::size_t n0 = rng() % 40;
        g.reset(n0);  // no gap at all
        v.assign(n0, std::string{});
        int next = 0;
        auto label = [&] { return "item-" + std::to_string(next++) + std::string(20, 'x'); };  // past SSO
        for (std::size_t i = 0; i < n0; ++i) g[i] = v[i] = label();
        for (int step = 0; step < 200; ++step) {
            const auto op = rng() % 4;
            if (op == 0) {
                const std::size_t at = v.empty() ? 0 : rng() % (v.size() + 1), n = rng() % 4;
                g.insert(at, n);
                v.insert(v.begin() + static_cast<std::ptrdiff_t>(at), n, std::string{});
                for (std::size_t i = at; i < at + n; ++i) g[i] = v[i] = label();
            } else if (op == 1 && !v.empty()) {
                const std::size_t at = rng() % v.size(), n = 1 + rng() % std::min<std::size_t>(5, v.size() - at);
                g.erase(at, n);
                v.erase(v.begin() + static_cast<std::ptrdiff_t>(at), v.begin() + static_cast<std::ptrdiff_t>(at + n));
            } else if (op == 2) {
                // Fill the gap exactly, so the next erase moves an empty gap.
                const std::size_t at = rng() % (v.size() + 1);
                g.insert(at, 1);
                v.insert(v.begin() + static_cast<std::ptrdiff_t>(at), std::string{});
                g[at] = v[at] = label();
            } else if (!v.empty()) {
                const std::size_t i = rng() % v.size();
                g[i] = v[i] = label();
            }
            REQUIRE(g.size() == v.size());
            for (std::size_t i = 0; i < v.size(); ++i) REQUIRE(g[i] == v[i]);
        }
        // A fresh table (no gap) erased and inserted in the middle.
        g.reset(10);
        v.assign(10, std::string{});
        for (std::size_t i = 0; i < 10; ++i) g[i] = v[i] = label();
        g.erase(6, 1);
        v.erase(v.begin() + 6);
        for (std::size_t i = 0; i < v.size(); ++i) REQUIRE(g[i] == v[i]);
    }
}

TEST_CASE("a line join keeps the spans of the lines before it") {
    std::string text;
    for (int i = 0; i < 2000; ++i) text += "word " + std::to_string(i) + "\n";
    Fixture f(text);
    const auto kw = f.te.spanClass("keyword");
    const auto layer = f.te.spanLayer("syntax");
    const TextSpan spans[] = {{0, 4, kw}};
    for (std::size_t line = 0; line < 2000; ++line) f.te.setLineSpans(layer, line, spans);
    // Backspace at the start of line 1000 joins it to line 999.
    f.te.document().replace({{999, 8}, {1000, 0}}, "");
    for (std::size_t line : {std::size_t{0}, std::size_t{500}, std::size_t{998}, std::size_t{1000}, std::size_t{1998}})
        CHECK(sameSpans(spansOf(f.te, layer, line), {{0, 4, kw}}));
    CHECK(sameSpans(spansOf(f.te, layer, 999), {{0, 4, kw}, {8, 12, kw}}));
    // And a split in the middle of a fresh table.
    f.te.document().replace({{10, 2}, {10, 2}}, "\n");
    CHECK(sameSpans(spansOf(f.te, layer, 9), {{0, 4, kw}}));
    CHECK(sameSpans(spansOf(f.te, layer, 10), {{0, 2, kw}}));
    CHECK(sameSpans(spansOf(f.te, layer, 11), {{0, 2, kw}}));
    CHECK(sameSpans(spansOf(f.te, layer, 12), {{0, 4, kw}}));
}

TEST_CASE("undo and redo map spans like the edits they replay") {
    Fixture f("abcdef");
    const auto kw = f.te.spanClass("keyword");
    const auto layer = f.te.spanLayer("syntax");
    const TextSpan spans[] = {{0, 3, kw}};
    f.te.setLineSpans(layer, 0, spans);
    f.te.focus();
    f.te.setSelection({{0, 1}, {0, 1}});
    f.ctx.update(0);
    f.ctx.queueEvent(f.win.id(), wb::TextInputEvent{"XY"});
    f.ctx.update(0);
    REQUIRE(f.te.text() == "aXYbcdef");
    CHECK(sameSpans(spansOf(f.te, layer, 0), {{0, 5, kw}}));
    f.te.undo();
    CHECK(f.te.text() == "abcdef");
    CHECK(sameSpans(spansOf(f.te, layer, 0), {{0, 3, kw}}));
    f.te.redo();
    CHECK(sameSpans(spansOf(f.te, layer, 0), {{0, 5, kw}}));
    // Undoing a deletion brings the text back outside the span (the host re-pushes).
    f.te.document().replace({{0, 0}, {0, 2}}, "");
    CHECK(sameSpans(spansOf(f.te, layer, 0), {{0, 3, kw}}));
    f.te.undo();
    CHECK(sameSpans(spansOf(f.te, layer, 0), {{2, 5, kw}}));
}

TEST_CASE("typing at several carets maps every caret line's spans") {
    Fixture f("abc\nabc\nabc");
    const auto kw = f.te.spanClass("keyword");
    const auto layer = f.te.spanLayer("syntax");
    const TextSpan spans[] = {{0, 3, kw}};
    for (std::size_t line = 0; line < 3; ++line) f.te.setLineSpans(layer, line, spans);
    f.te.focus();
    f.te.setSelections({{{0, 1}, {0, 1}}, {{1, 0}, {1, 0}}, {{2, 3}, {2, 3}}}, 0);
    f.ctx.update(0);
    f.ctx.queueEvent(f.win.id(), wb::TextInputEvent{"Z"});
    f.ctx.update(0);
    REQUIRE(f.te.text() == "aZbc\nZabc\nabcZ");
    CHECK(sameSpans(spansOf(f.te, layer, 0), {{0, 4, kw}}));  // inside: grows
    CHECK(sameSpans(spansOf(f.te, layer, 1), {{1, 4, kw}}));  // at its start: moves
    CHECK(sameSpans(spansOf(f.te, layer, 2), {{0, 3, kw}}));  // at its end: unchanged
    // Enter at every caret: each line's span is cut onto its new line.
    f.te.setSelections({{{0, 2}, {0, 2}}, {{1, 2}, {1, 2}}}, 0);
    f.ctx.update(0);
    f.ctx.queueEvent(f.win.id(), wb::KeyEvent{wb::Key::Enter, true, false, {}});
    f.ctx.update(0);
    REQUIRE(f.te.text() == "aZ\nbc\nZa\nbc\nabcZ");
    CHECK(sameSpans(spansOf(f.te, layer, 0), {{0, 2, kw}}));
    CHECK(sameSpans(spansOf(f.te, layer, 1), {{0, 2, kw}}));
    CHECK(sameSpans(spansOf(f.te, layer, 2), {{1, 2, kw}}));
    CHECK(sameSpans(spansOf(f.te, layer, 3), {{0, 2, kw}}));
    CHECK(sameSpans(spansOf(f.te, layer, 4), {{0, 3, kw}}));
}

TEST_CASE("a chunk of the same bytes in another family is measured again") {
    std::vector<std::string> stops;
    Fixture f("abcd\nabcd");
    auto font = std::make_unique<FamilyFont>();
    font->stops = &stops;
    f.ctx.setFontProvider(std::move(font));
    f.ctx.update(0);
    f.paint();
    const auto layer = f.te.spanLayer("syntax");
    const TextSpan spans[] = {{0, 4, f.te.spanClass("bold")}};
    f.te.setLineSpans(layer, 0, spans);
    f.te.resetStats();
    stops.clear();
    f.ctx.update(0);
    f.paint();
    CHECK(f.te.stats().chunksMeasured == 1);
    CHECK(stops == std::vector<std::string>{"Bold"});
    // The same bytes in the same family elsewhere are reused: moving the line's family span to
    // line 1 measures line 1 in Bold and line 0 back in the TextEdit's own family.
    f.te.clearSpans(layer);
    f.te.setLineSpans(layer, 1, spans);
    f.te.resetStats();
    stops.clear();
    f.ctx.update(0);
    f.paint();
    CHECK(f.te.stats().chunksMeasured == 2);
    CHECK(std::count(stops.begin(), stops.end(), "Bold") == 1);
}

TEST_CASE("wrapping with mixed families keeps carets on the measured stops") {
    std::vector<std::string> stops;
    std::string text;
    for (int i = 0; i < 40; ++i) text += "word" + std::to_string(i) + " ";
    Fixture f(text);
    auto font = std::make_unique<FamilyFont>();
    font->stops = &stops;
    f.ctx.setFontProvider(std::move(font));
    f.te.setWrapMode(wb::WrapMode::Viewport);
    f.ctx.update(0);
    const auto layer = f.te.spanLayer("syntax");
    const auto bold = f.te.spanClass("bold"), kw = f.te.spanClass("keyword");
    // Family spans across row breaks, with a colour span over one of them.
    const TextSpan spans[] = {{10, 90, bold}, {60, 70, kw}, {150, 220, bold}};
    f.te.setLineSpans(layer, 0, spans);
    stops.clear();
    f.ctx.update(0);
    f.paint();
    CHECK(std::count(stops.begin(), stops.end(), "Bold") >= 2);
    const std::size_t len = text.size();
    std::size_t rowsSeen = 0;
    for (std::size_t c = 0; c <= len; ++c) {
        const auto r = f.te.rectAt({0, c});
        REQUIRE(r);
        rowsSeen = std::max(rowsSeen, static_cast<std::size_t>((r->y - 6) / kLine + 0.5f));
        const auto back = f.te.positionAt({r->x + 0.01f, r->y + kLine / 2});
        // At a row break the point lands on the earlier row's end or the column itself.
        CHECK((back.column == c || f.te.rectAt({0, back.column})->y != r->y || back.column + 1 == c));
    }
    CHECK(rowsSeen >= 2);
    // An edit inside the wrapped line keeps them agreeing.
    f.te.document().replace({{0, 12}, {0, 12}}, "inserted ");
    f.ctx.update(0);
    f.paint();
    for (std::size_t c = 0; c <= f.te.document().lineLength(0); c += 7) {
        const auto r = f.te.rectAt({0, c});
        REQUIRE(r);
        CHECK(f.te.positionAt({r->x + 0.01f, r->y + kLine / 2}).column == c);
    }
}

TEST_CASE("joining lines past kMaxSpansPerLine keeps the first ones") {
    const std::string line(40000, 'x');
    Fixture f(line + "\n" + line);
    const auto kw = f.te.spanClass("keyword");
    const auto layer = f.te.spanLayer("syntax");
    std::vector<TextSpan> spans;
    for (std::uint32_t b = 0; b < 40000; ++b) spans.push_back({b, b + 1, kw});
    f.te.setLineSpans(layer, 0, spans);
    f.te.setLineSpans(layer, 1, spans);
    f.te.document().replace({{0, 40000}, {1, 0}}, "");
    const auto joined = f.te.lineSpans(layer, 0);
    REQUIRE(joined.size() == wb::TextEdit::kMaxSpansPerLine);
    CHECK(joined[39999] == TextSpan{39999, 40000, kw});
    CHECK(joined[40000] == TextSpan{40000, 40001, kw});  // the tail's first span, moved
    CHECK(joined.back() == TextSpan{65534, 65535, kw});
}

namespace {

// The 2e-2 span storage, one vector per line, with its mapping: the reference the pooled
// storage is compared against.
struct SpanModel {
    std::vector<std::vector<TextSpan>> lines;  // empty while the layer has never held spans

    void set(const wb::TextDocument& doc, std::size_t classes, std::size_t line, const std::vector<TextSpan>& raw) {
        if (line >= doc.lineCount()) return;
        if (lines.size() != doc.lineCount()) lines.assign(doc.lineCount(), {});
        const std::size_t len = doc.lineLength(line);  // ASCII text: no snapping
        std::vector<TextSpan> v;
        for (const TextSpan& s : raw) {
            if (s.cls == 0 || s.cls >= classes) continue;
            const auto b = std::min<std::size_t>(s.begin, len), e = std::min<std::size_t>(s.end, len);
            if (b >= e) continue;
            v.push_back({static_cast<std::uint32_t>(b), static_cast<std::uint32_t>(e), s.cls});
        }
        std::stable_sort(v.begin(), v.end(), [](const TextSpan& a, const TextSpan& b) { return a.begin < b.begin; });
        if (v.size() > wb::TextEdit::kMaxSpansPerLine) v.resize(wb::TextEdit::kMaxSpansPerLine);
        lines[line] = std::move(v);
    }
    void clear(std::size_t first, std::size_t last) {
        for (std::size_t i = first; i < std::min(last, lines.size()); ++i) lines[i].clear();
    }
    void map(const wb::TextChange& c) {
        const wb::TextRange& b = c.before;
        const std::size_t at = b.start.line, endLine = b.end.line;
        const std::size_t removed = endLine - at, added = c.after.end.line - c.after.start.line;
        if (lines.empty() || endLine >= lines.size()) return;
        auto shifted = [&](TextPosition p) {
            return TextPosition{c.after.end.line, c.after.end.column + (p.column - b.end.column)};
        };
        auto mapBegin = [&](TextPosition p) {
            if (p < b.start) return p;
            if (p >= b.end) return shifted(p);
            return c.after.end;
        };
        auto mapEnd = [&](TextPosition p) {
            if (p <= b.start) return p;
            if (p >= b.end) return shifted(p);
            return c.after.start;
        };
        std::vector<TextSpan> firstSpans = std::move(lines[at]), lastSpans;
        if (endLine != at) lastSpans = std::move(lines[endLine]);
        const auto pos = lines.begin() + static_cast<std::ptrdiff_t>(at + 1);
        if (added > removed) lines.insert(pos, added - removed, {});
        else if (removed > added) lines.erase(pos, pos + static_cast<std::ptrdiff_t>(removed - added));
        for (std::size_t i = at; i <= at + added; ++i) lines[i].clear();
        std::vector<TextSpan>& top = lines[at];
        std::vector<TextSpan>& bottom = lines[at + added];
        auto place = [&](const TextSpan& sp, std::size_t line) {
            const TextPosition s0 = mapBegin({line, sp.begin}), e0 = mapEnd({line, sp.end});
            if (!(s0 < e0)) return;
            if (s0.line == e0.line) {
                (s0.line == at ? top : bottom)
                    .push_back({static_cast<std::uint32_t>(s0.column), static_cast<std::uint32_t>(e0.column), sp.cls});
                return;
            }
            if (s0.column < b.start.column)
                top.push_back({static_cast<std::uint32_t>(s0.column), static_cast<std::uint32_t>(b.start.column), sp.cls});
            if (c.after.end.column < e0.column)
                bottom.push_back(
                    {static_cast<std::uint32_t>(c.after.end.column), static_cast<std::uint32_t>(e0.column), sp.cls});
        };
        for (const TextSpan& sp : firstSpans) place(sp, at);
        for (const TextSpan& sp : lastSpans) place(sp, endLine);
        for (std::size_t i : {at, at + added})
            if (lines[i].size() > wb::TextEdit::kMaxSpansPerLine) lines[i].resize(wb::TextEdit::kMaxSpansPerLine);
    }
};

}  // namespace

TEST_CASE("pooled span storage matches the per-line model through random edits") {
    std::mt19937 rng(20261027);
    auto pick = [&](std::size_t n) { return n == 0 ? std::size_t{0} : static_cast<std::size_t>(rng() % n); };
    auto randomText = [&](std::size_t maxLen, bool breaks) {
        std::string s;
        const std::size_t n = pick(maxLen + 1);
        for (std::size_t i = 0; i < n; ++i) s += breaks && pick(5) == 0 ? '\n' : static_cast<char>('a' + pick(26));
        return s;
    };
    std::string text;
    for (int i = 0; i < 30; ++i) text += randomText(20, false) + "\n";
    auto doc = std::make_shared<wb::TextDocument>(text);
    Fixture f;
    f.te.setDocument(doc);
    // A second view on the same document, with a layer of its own.
    wb::TextEdit& other = f.col.add<wb::TextEdit>();
    other.setDocument(doc);
    const std::uint16_t kw = f.te.spanClass("keyword"), blue = f.te.spanClass("blue");
    const std::uint16_t otherKw = other.spanClass("keyword");
    REQUIRE((kw == 1 && blue == 2 && otherKw == 1));  // the ids are every class there is
    struct Layer {
        wb::TextEdit* te;
        wb::SpanLayerId id;
        std::uint16_t classes[2];
        SpanModel model;
    };
    std::vector<Layer> layers;
    layers.push_back({&f.te, f.te.spanLayer("syntax"), {kw, blue}, {}});
    layers.push_back({&f.te, f.te.spanLayer("semantic", 5), {blue, kw}, {}});
    layers.push_back({&other, other.spanLayer("syntax"), {otherKw, otherKw}, {}});
    doc->onChanged([&](const wb::TextChange& c) {
        for (Layer& l : layers) l.model.map(c);
    });
    auto randomSpans = [&](const Layer& l, std::size_t lineLen) {
        // Counts across the capacity classes 1, 2, 3, 4, 6, 8, 12, 16 and 24.
        const std::size_t n = pick(5) == 0 ? pick(25) : pick(7);
        std::vector<TextSpan> out;
        for (std::size_t i = 0; i < n; ++i) {
            const auto b = static_cast<std::uint32_t>(pick(lineLen + 3));
            const auto e = static_cast<std::uint32_t>(b + pick(6));
            const std::size_t k = pick(10);
            const std::uint16_t cls = k == 0 ? std::uint16_t{0} : k == 1 ? std::uint16_t{999} : l.classes[k % 2];
            out.push_back({b, e, cls});
        }
        return out;
    };
    auto randomPos = [&] {
        const std::size_t line = pick(doc->lineCount());
        return TextPosition{line, pick(doc->lineLength(line) + 1)};
    };
    std::size_t minLines = doc->lineCount(), maxLines = 0;
    for (int step = 0; step < 3000; ++step) {
        CAPTURE(step);
        const std::size_t op = pick(20);
        if (op < 8) {
            Layer& l = layers[pick(layers.size())];
            const std::size_t line = pick(doc->lineCount() + 1);  // sometimes past the end
            const auto spans = randomSpans(l, line < doc->lineCount() ? doc->lineLength(line) : 4);
            l.te->setLineSpans(l.id, line, spans);
            l.model.set(*doc, std::size_t{std::max(l.classes[0], l.classes[1])} + 1, line, spans);
        } else if (op < 9) {
            Layer& l = layers[pick(layers.size())];
            const std::size_t first = pick(doc->lineCount() + 1), last = first + pick(12);
            l.te->clearSpans(l.id, first, last);
            l.model.clear(first, last);
        } else if (op < 15) {
            // An insertion, or a replacement reaching up to two lines down.
            const TextPosition a = randomPos();
            TextPosition b = a;
            if (pick(3) != 0) {
                const std::size_t line = std::min(a.line + pick(3), doc->lineCount() - 1);
                b = {line, pick(doc->lineLength(line) + 1)};
                if (b < a) b = a;
            }
            // (A short document gets a line break more, so it stays tens of lines long.)
            doc->replace({a, b}, randomText(pick(4) == 0 ? 12 : 3, true) + (doc->lineCount() < 20 ? "\n" : ""));
        } else if (op < 17) {
            // Two edits on different lines in one applyEdits (several carets).
            if (doc->lineCount() < 2) continue;
            const std::size_t l1 = pick(doc->lineCount() - 1), l2 = l1 + 1 + pick(doc->lineCount() - l1 - 1);
            const TextPosition p1{l1, pick(doc->lineLength(l1) + 1)}, p2{l2, pick(doc->lineLength(l2) + 1)};
            const wb::TextReplace edits[] = {{{p1, p1}, randomText(3, true)}, {{p2, p2}, randomText(3, false)}};
            doc->applyEdits(edits);
        } else if (op < 19) {
            if (pick(2) == 0) doc->undo();
            else doc->redo();
        } else {
            // A join: the line break before a random line goes.
            if (doc->lineCount() < 10) continue;
            const std::size_t line = 1 + pick(doc->lineCount() - 1);
            doc->replace({{line - 1, doc->lineLength(line - 1)}, {line, 0}}, "");
        }
        minLines = std::min(minLines, doc->lineCount());
        maxLines = std::max(maxLines, doc->lineCount());
        for (const Layer& l : layers) {
            for (std::size_t line = 0; line < doc->lineCount(); ++line) {
                const std::vector<TextSpan> want =
                    line < l.model.lines.size() ? l.model.lines[line] : std::vector<TextSpan>{};
                REQUIRE(sameSpans(spansOf(*l.te, l.id, line), want));
            }
        }
    }
    CHECK(minLines >= 5);  // the edits kept a document of many lines
    CHECK(maxLines <= 200);
}
