#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/text_document.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/text_edit_hooks.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widgets.hpp"

// MonoTestFont at the theme's size 14: every code point advances 8.4 and a line is 16.8 high.
// The editor's padding is {8, 6, 8, 6}, so in a 600 x 400 window the text box is
// {8, 6, 584, 388} and row r's top is at 6 + 16.8 r (unscrolled).

namespace {

using wb::DecorationKind;
using wb::TextDecoration;
using wb::TextPosition;
using wb::TextRange;

constexpr float kCell = 8.4f;
constexpr float kLine = 16.8f;
constexpr float kLeft = 8, kTop = 6;
constexpr wb::Color kRed{255, 0, 0, 255}, kBlue{0, 0, 255, 255}, kGreen{0, 160, 0, 255},
    kOrange{200, 100, 0, 255}, kCyan{0, 200, 200, 255};

float colX(std::size_t col) { return kLeft + static_cast<float>(col) * kCell; }
float rowTop(std::size_t row) { return kTop + static_cast<float>(row) * kLine; }

// A TextEdit filling a Column in a 600 x 400 window, under a copy of the dark theme with
// TextDecoration rules: mark green background, under blue, strike orange, wavy cyan, boxed a
// red border.
struct Fixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    std::shared_ptr<wb::Theme> theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    wb::Window& win = ctx.createWindow({.size{600, 400}});
    wb::Column& col = win.root().add<wb::Column>();
    wb::TextEdit& te = col.add<wb::TextEdit>();

    explicit Fixture(std::string_view text = {}) {
        ctx.setPlatform(&platform);
        theme->rule({"TextDecoration", "mark"}, {.background = kGreen});
        theme->rule({"TextDecoration", "under"}, {.foreground = kBlue});
        theme->rule({"TextDecoration", "strike"}, {.foreground = kOrange});
        theme->rule({"TextDecoration", "wavy"}, {.foreground = kCyan});
        theme->rule({"TextDecoration", "boxed"}, {.border = kRed, .borderWidth = 1});
        ctx.setTheme(theme);
        te.setText(text);
        te.layout().stretch = 1;
        ctx.update(0);
    }
    const wb::DrawList& paint() { return ctx.paintWindow(win); }
};

TextDecoration deco(TextPosition a, TextPosition b, std::string cls, DecorationKind kind,
                    std::string tooltip = {}) {
    return TextDecoration{TextRange{a, b}, std::move(cls), kind, std::move(tooltip)};
}

std::vector<TextRange> rangesOf(const wb::TextEdit& te, wb::DecorationLayerId layer) {
    std::vector<TextRange> out;
    for (const TextDecoration& d : te.decorations(layer)) out.push_back(d.range);
    return out;
}

// Solid axis-aligned rects of colour c (Painter::fillRect's two triangles).
std::vector<wb::Rect> solidFills(const wb::DrawList& dl, wb::Color col) {
    std::vector<wb::Rect> out;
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
            out.push_back({a.pos.x, a.pos.y, b.pos.x - a.pos.x, c.pos.y - b.pos.y});
        }
    }
    return out;
}

// The positions of the solid vertices of colour c (at scale 1, a 1-unit polyline's solid
// vertices lie on its path).
std::vector<wb::Vec2> solidVertices(const wb::DrawList& dl, wb::Color col) {
    std::vector<wb::Vec2> out;
    const std::uint32_t packed = col.packABGR();
    for (const auto& v : dl.vertices)
        if (v.color == packed) out.push_back(v.pos);
    return out;
}

constexpr std::size_t kNever = std::numeric_limits<std::size_t>::max();

// Where in the draw order (index buffer position) the first triangle of colour c is drawn.
std::size_t firstDrawOf(const wb::DrawList& dl, wb::Color col) {
    const std::uint32_t packed = col.packABGR();
    for (const auto& cmd : dl.commands)
        for (std::uint32_t i = cmd.indexOffset; i < cmd.indexOffset + cmd.indexCount; ++i)
            if (dl.vertices[dl.indices[i]].color == packed) return i;
    return kNever;
}

// Where in the draw order the first glyph is drawn, and the last one.
std::pair<std::size_t, std::size_t> glyphDraws(const wb::DrawList& dl) {
    std::size_t first = kNever, last = 0;
    for (const auto& cmd : dl.commands) {
        if (cmd.effect == wb::Effect::Solid || cmd.effect == wb::Effect::Shadow || cmd.indexCount == 0) continue;
        first = std::min<std::size_t>(first, cmd.indexOffset);
        last = std::max<std::size_t>(last, cmd.indexOffset + cmd.indexCount - 1);
    }
    return {first, last};
}

wb::Popup* shownTip(wb::Window& w) {
    for (auto& c : w.overlay().children())
        if (c->typeName() == "Tooltip")
            if (auto* p = dynamic_cast<wb::Popup*>(c.get()); p && p->isOpen()) return p;
    return nullptr;
}

}  // namespace

TEST_CASE("a squiggle draws a zigzag under its range in the class colour") {
    Fixture f("let value = 1");
    // The built-in rules: error in the palette's danger.
    const wb::Color danger = f.theme->tokens().palette.danger;
    const auto layer = f.te.decorationLayer("lsp");
    f.te.setDecorations(layer, {deco({0, 2}, {0, 5}, "error", DecorationKind::Squiggle, "bad")});
    f.ctx.update(0);
    const auto pts = solidVertices(f.paint(), danger);
    REQUIRE(pts.size() >= 4);
    float minX = pts[0].x, maxX = pts[0].x, minY = pts[0].y, maxY = pts[0].y;
    for (const wb::Vec2 v : pts) {
        minX = std::min(minX, v.x);
        maxX = std::max(maxX, v.x);
        minY = std::min(minY, v.y);
        maxY = std::max(maxY, v.y);
    }
    CHECK(minX == doctest::Approx(colX(2)));
    CHECK(maxX == doctest::Approx(colX(5)));
    // A zigzag of amplitude 1.5 along the row's bottom, inside the row.
    const float bottom = rowTop(1);
    CHECK(maxY <= bottom);
    CHECK(minY >= bottom - 4);
    CHECK(maxY - minY == doctest::Approx(3));
    // Its period is 4: a peak every 2 units.
    CHECK(pts.size() >= 7);
}

TEST_CASE("each kind paints in its place in the order") {
    Fixture f("abcdef");
    const wb::Color selection = f.theme->resolve("TextEdit", "", {}, "selection").background;
    const auto layer = f.te.decorationLayer("all");
    f.te.setDecorations(layer, {
                                   deco({0, 1}, {0, 4}, "strike", DecorationKind::Strike),
                                   deco({0, 1}, {0, 4}, "wavy", DecorationKind::Squiggle),
                                   deco({0, 1}, {0, 4}, "under", DecorationKind::Underline),
                                   deco({0, 1}, {0, 4}, "boxed", DecorationKind::Box),
                                   deco({0, 1}, {0, 4}, "mark", DecorationKind::Highlight),
                               });
    f.te.setSelection({{0, 2}, {0, 5}});
    f.ctx.update(0);
    const wb::DrawList& dl = f.paint();
    const auto [glyph0, glyph1] = glyphDraws(dl);
    const std::size_t mark = firstDrawOf(dl, kGreen), sel = firstDrawOf(dl, selection),
                      box = firstDrawOf(dl, kRed), under = firstDrawOf(dl, kBlue),
                      wavy = firstDrawOf(dl, kCyan), strike = firstDrawOf(dl, kOrange);
    REQUIRE(glyph0 != kNever);
    REQUIRE(mark != kNever);
    REQUIRE(sel != kNever);
    REQUIRE(box != kNever);
    REQUIRE(under != kNever);
    REQUIRE(wavy != kNever);
    REQUIRE(strike != kNever);
    // Highlight, then the selection, then the glyphs, then Box, Underline, Squiggle, Strike.
    CHECK(mark < sel);
    CHECK(sel < glyph0);
    CHECK(glyph1 < box);
    CHECK(box < under);
    CHECK(under < wavy);
    CHECK(wavy < strike);
    // The highlight fills the range's clusters; the underline is 1 unit at the row's bottom, the
    // strike 1 unit at mid-height.
    const auto marks = solidFills(dl, kGreen);
    REQUIRE(marks.size() == 1);
    CHECK(marks[0].x == doctest::Approx(colX(1)));
    CHECK(marks[0].w == doctest::Approx(3 * kCell));
    CHECK(marks[0].y == doctest::Approx(rowTop(0)));
    CHECK(marks[0].h == doctest::Approx(kLine));
    const auto unders = solidFills(dl, kBlue);
    REQUIRE(unders.size() == 1);
    CHECK(unders[0].x == doctest::Approx(colX(1)));
    CHECK(unders[0].w == doctest::Approx(3 * kCell));
    CHECK(unders[0].h == doctest::Approx(1));
    CHECK(unders[0].y + unders[0].h == doctest::Approx(rowTop(1)).epsilon(0.05));
    const auto strikes = solidFills(dl, kOrange);
    REQUIRE(strikes.size() == 1);
    CHECK(strikes[0].h == doctest::Approx(1));
    CHECK(std::abs(strikes[0].y + 0.5f - (rowTop(0) + kLine / 2)) <= 1);
}

TEST_CASE("an empty range draws over its cluster") {
    Fixture f("abc\nxy");
    const auto layer = f.te.decorationLayer("lsp");
    f.te.setDecorations(layer, {deco({0, 1}, {0, 1}, "under", DecorationKind::Underline),
                                deco({1, 2}, {1, 2}, "mark", DecorationKind::Highlight)});
    f.ctx.update(0);
    const wb::DrawList& dl = f.paint();
    const auto unders = solidFills(dl, kBlue);
    REQUIRE(unders.size() == 1);
    CHECK(unders[0].x == doctest::Approx(colX(1)));
    CHECK(unders[0].w == doctest::Approx(kCell));
    // At a line's end: 4 units wide.
    const auto marks = solidFills(dl, kGreen);
    REQUIRE(marks.size() == 1);
    CHECK(marks[0].x == doctest::Approx(colX(2)));
    CHECK(marks[0].w == doctest::Approx(4));
    CHECK(marks[0].y == doctest::Approx(rowTop(1)));
}

TEST_CASE("a decoration across lines draws on every row it covers, folded or wrapped rows included") {
    SUBCASE("lines") {
        Fixture f("abc\ndefgh\nij");
        const auto layer = f.te.decorationLayer("lsp");
        f.te.setDecorations(layer, {deco({0, 1}, {2, 1}, "mark", DecorationKind::Highlight)});
        f.ctx.update(0);
        auto marks = solidFills(f.paint(), kGreen);
        std::sort(marks.begin(), marks.end(), [](const wb::Rect& a, const wb::Rect& b) { return a.y < b.y; });
        REQUIRE(marks.size() == 3);
        // Each line the range continues past ends with its line-break cell (one space advance).
        CHECK(marks[0].x == doctest::Approx(colX(1)));
        CHECK(marks[0].w == doctest::Approx(3 * kCell));
        CHECK(marks[0].y == doctest::Approx(rowTop(0)));
        CHECK(marks[1].x == doctest::Approx(colX(0)));
        CHECK(marks[1].w == doctest::Approx(6 * kCell));
        CHECK(marks[1].y == doctest::Approx(rowTop(1)));
        CHECK(marks[2].x == doctest::Approx(colX(0)));
        CHECK(marks[2].w == doctest::Approx(kCell));
        CHECK(marks[2].y == doctest::Approx(rowTop(2)));
    }
    SUBCASE("folded rows") {
        // Lines 1 and 2 folded into line 0: a decoration on them draws nothing, and one across the
        // fold draws on line 0 (with its line-break cell) and on line 3, now row 1.
        Fixture f("abc\n  d\n  e\nfg");
        f.te.setFoldRegions({{0, 2}});
        f.te.fold(0);
        const auto layer = f.te.decorationLayer("lsp");
        f.te.setDecorations(layer, {deco({1, 2}, {2, 3}, "mark", DecorationKind::Highlight),
                                    deco({0, 1}, {3, 1}, "under", DecorationKind::Underline)});
        f.ctx.update(0);
        const wb::DrawList& dl = f.paint();
        CHECK(solidFills(dl, kGreen).empty());
        auto unders = solidFills(dl, kBlue);
        std::sort(unders.begin(), unders.end(), [](const wb::Rect& a, const wb::Rect& b) { return a.y < b.y; });
        REQUIRE(unders.size() == 2);
        const float left = colX(0) + f.te.gutterWidth();
        CHECK(unders[0].x == doctest::Approx(left + kCell));
        CHECK(unders[0].w == doctest::Approx(3 * kCell));
        CHECK(unders[0].y > rowTop(0));
        CHECK(unders[0].y < rowTop(1));
        CHECK(unders[1].x == doctest::Approx(left));
        CHECK(unders[1].w == doctest::Approx(kCell));
        CHECK(unders[1].y > rowTop(1));
        CHECK(unders[1].y < rowTop(2));
        // Unfolded, the hidden lines' rows draw both again.
        f.te.unfold(0);
        f.ctx.update(0);
        CHECK(solidFills(f.paint(), kGreen).size() == 2);
        CHECK(solidFills(f.paint(), kBlue).size() == 4);
    }
    SUBCASE("wrapped rows") {
        // 584 / 8.4: 69 cells a row; 20 words of 5 cells wrap onto a second row.
        std::string text;
        for (int i = 0; i < 20; ++i) text += "word ";
        Fixture f(text);
        f.te.setWrapMode(wb::WrapMode::Viewport);
        f.ctx.update(0);
        const auto layer = f.te.decorationLayer("lsp");
        f.te.setDecorations(layer, {deco({0, 0}, {0, text.size()}, "under", DecorationKind::Underline)});
        f.ctx.update(0);
        auto unders = solidFills(f.paint(), kBlue);
        std::sort(unders.begin(), unders.end(), [](const wb::Rect& a, const wb::Rect& b) { return a.y < b.y; });
        REQUIRE(unders.size() == 2);
        CHECK(unders[0].y < rowTop(1));
        CHECK(unders[1].y > rowTop(1));
        CHECK(unders[1].y < rowTop(2));
        CHECK(unders[0].x == doctest::Approx(colX(0)));
        CHECK(unders[1].x == doctest::Approx(colX(0)));
    }
}

TEST_CASE("typing at a decoration's edges does not grow it") {
    Fixture f("abc def ghi");
    const auto layer = f.te.decorationLayer("lsp");
    f.te.setDecorations(layer, {deco({0, 4}, {0, 7}, "error", DecorationKind::Squiggle)});
    f.te.focus();
    f.te.setSelection({{0, 4}, {0, 4}});
    f.ctx.update(0);
    f.ctx.queueEvent(f.win.id(), wb::TextInputEvent{"X"});
    f.ctx.update(0);
    REQUIRE(f.te.text() == "abc Xdef ghi");
    CHECK(rangesOf(f.te, layer) == std::vector<TextRange>{{{0, 5}, {0, 8}}});
    f.te.setSelection({{0, 8}, {0, 8}});
    f.ctx.queueEvent(f.win.id(), wb::TextInputEvent{"Y"});
    f.ctx.update(0);
    REQUIRE(f.te.text() == "abc XdefY ghi");
    CHECK(rangesOf(f.te, layer) == std::vector<TextRange>{{{0, 5}, {0, 8}}});
    // A line inserted above moves it down; Enter at its start moves it to the new line.
    f.te.document().replace({{0, 0}, {0, 0}}, "top\n");
    CHECK(rangesOf(f.te, layer) == std::vector<TextRange>{{{1, 5}, {1, 8}}});
    f.te.document().replace({{1, 5}, {1, 5}}, "\n");
    CHECK(rangesOf(f.te, layer) == std::vector<TextRange>{{{2, 0}, {2, 3}}});
    // An empty decoration stays before text inserted at it.
    f.te.setDecorations(layer, {deco({0, 1}, {0, 1}, "error", DecorationKind::Squiggle)});
    f.te.document().replace({{0, 1}, {0, 1}}, "zz");
    CHECK(rangesOf(f.te, layer) == std::vector<TextRange>{{{0, 1}, {0, 1}}});
}

TEST_CASE("typing inside grows it") {
    Fixture f("abc def ghi");
    const auto layer = f.te.decorationLayer("lsp");
    f.te.setDecorations(layer, {deco({0, 4}, {0, 7}, "error", DecorationKind::Squiggle),
                                deco({0, 8}, {0, 11}, "error", DecorationKind::Squiggle)});
    f.te.focus();
    f.te.setSelection({{0, 5}, {0, 5}});
    f.ctx.update(0);
    f.ctx.queueEvent(f.win.id(), wb::TextInputEvent{"XY"});
    f.ctx.update(0);
    REQUIRE(f.te.text() == "abc dXYef ghi");
    CHECK(rangesOf(f.te, layer) == std::vector<TextRange>{{{0, 4}, {0, 9}}, {{0, 10}, {0, 13}}});
    // Enter inside spreads it across the break.
    f.te.document().replace({{0, 6}, {0, 6}}, "\n");
    CHECK(rangesOf(f.te, layer) == std::vector<TextRange>{{{0, 4}, {1, 3}}, {{1, 4}, {1, 7}}});
}

TEST_CASE("deleting a decorated range leaves an empty decoration at the cut") {
    Fixture f("abc def ghi");
    const auto layer = f.te.decorationLayer("lsp");
    f.te.setDecorations(layer, {deco({0, 4}, {0, 7}, "under", DecorationKind::Underline),
                                deco({0, 8}, {0, 11}, "under", DecorationKind::Underline)});
    f.te.document().replace({{0, 4}, {0, 7}}, "");
    CHECK(rangesOf(f.te, layer) == std::vector<TextRange>{{{0, 4}, {0, 4}}, {{0, 5}, {0, 8}}});
    // A deletion covering more than the ranges.
    f.te.document().replace({{0, 2}, {0, 8}}, "");
    CHECK(rangesOf(f.te, layer) == std::vector<TextRange>{{{0, 2}, {0, 2}}, {{0, 2}, {0, 2}}});
    REQUIRE(f.te.text() == "ab");
    // Still drawn: 4 units at the line's end.
    f.ctx.update(0);
    const auto unders = solidFills(f.paint(), kBlue);
    REQUIRE(unders.size() == 2);
    CHECK(unders[0].x == doctest::Approx(colX(2)));
    CHECK(unders[0].w == doctest::Approx(4));
    // A deletion across lines.
    f.te.setText("one\ntwo\nthree");
    f.te.setDecorations(layer, {deco({1, 0}, {1, 3}, "under", DecorationKind::Underline),
                                deco({2, 1}, {2, 4}, "under", DecorationKind::Underline)});
    f.te.document().replace({{0, 2}, {2, 2}}, "");
    REQUIRE(f.te.text() == "onree");
    CHECK(rangesOf(f.te, layer) == std::vector<TextRange>{{{0, 2}, {0, 2}}, {{0, 2}, {0, 4}}});
}

TEST_CASE("decorations with reversed or out-of-range ranges are normalised") {
    Fixture f("abc def\n\xC3\xA9t\xC3\xA9");  // "\u00e9t\u00e9": e-acute is 2 bytes
    const auto layer = f.te.decorationLayer("lsp");
    f.te.setDecorations(layer, {
                                   deco({0, 7}, {0, 4}, "error", DecorationKind::Squiggle),    // reversed
                                   deco({0, 1}, {0, 99}, "error", DecorationKind::Squiggle),   // past the end
                                   deco({9, 3}, {12, 1}, "error", DecorationKind::Squiggle),   // past the last line
                                   deco({1, 1}, {1, 4}, "error", DecorationKind::Squiggle),    // inside code points
                                   deco({0, 0}, {0, 2}, "error", DecorationKind::Squiggle),    // out of order
                               });
    CHECK(rangesOf(f.te, layer) == std::vector<TextRange>{
                                       {{0, 0}, {0, 2}},
                                       {{0, 1}, {0, 7}},
                                       {{0, 4}, {0, 7}},
                                       {{1, 0}, {1, 5}},
                                       {{1, 5}, {1, 5}},
                                   });
    // Unknown layers do nothing and hold nothing.
    const auto unknown = static_cast<wb::DecorationLayerId>(std::to_underlying(layer) + 7);
    f.te.setDecorations(unknown, {deco({0, 0}, {0, 1}, "error", DecorationKind::Box)});
    CHECK(f.te.decorations(unknown).empty());
    // Invalid (the value-initialised id) names no layer, even though "lsp" was the first one created.
    CHECK(layer != wb::DecorationLayerId::Invalid);
    f.te.setDecorations(wb::DecorationLayerId::Invalid, {deco({0, 0}, {0, 1}, "error", DecorationKind::Box)});
    CHECK(f.te.decorations(wb::DecorationLayerId::Invalid).empty());
    CHECK(rangesOf(f.te, layer).size() == 5);
    // The same name finds the same layer; setText drops the decorations and keeps the layer.
    CHECK(f.te.decorationLayer("lsp") == layer);
    f.te.setText("new");
    CHECK(f.te.decorations(layer).empty());
    CHECK(f.te.decorationLayer("lsp") == layer);
    f.te.setDecorations(layer, {deco({0, 0}, {0, 1}, "error", DecorationKind::Box)});
    f.te.setDocument(std::make_shared<wb::TextDocument>("other"));
    CHECK(f.te.decorations(layer).empty());
    // Painting a decoration whose class has no rule draws with the theme's defaults (no crash).
    f.te.setDecorations(layer, {deco({0, 0}, {0, 3}, "unthemed", DecorationKind::Highlight)});
    f.ctx.update(0);
    f.paint();
}

TEST_CASE("the tooltip over a decoration joins its layers' tooltips") {
    Fixture f("abc def ghi");
    f.te.setTooltip("editor");
    const auto lint = f.te.decorationLayer("lint", 0);
    const auto lsp = f.te.decorationLayer("lsp", 1);
    f.te.setDecorations(lint, {deco({0, 5}, {0, 9}, "hint", DecorationKind::Underline, "unused"),
                               deco({0, 6}, {0, 7}, "hint", DecorationKind::Underline)});
    f.te.setDecorations(lsp, {deco({0, 4}, {0, 7}, "error", DecorationKind::Squiggle, "type error")});
    f.ctx.update(0);
    // decorationsAt: every layer, highest priority first.
    const auto at = f.te.decorationsAt({0, 6});
    REQUIRE(at.size() == 3);
    CHECK(at[0]->tooltip == "type error");
    CHECK(at[1]->tooltip == "unused");
    CHECK(at[2]->tooltip.empty());
    CHECK(f.te.decorationsAt({0, 9}).empty());  // ends are exclusive
    // Over the cluster at column 5 (its right half: the cluster, not the nearest stop).
    const wb::Vec2 over{colX(5) + kCell * 0.75f, rowTop(0) + kLine / 2};
    const auto spot = f.te.tooltipAt(over);
    REQUIRE(spot);
    CHECK(spot->text == "type error\nunused");
    CHECK(spot->anchor.x == doctest::Approx(colX(5)));
    CHECK(spot->anchor.w == doctest::Approx(kCell));
    CHECK(spot->anchor.y == doctest::Approx(rowTop(0)));
    CHECK(spot->anchor.h == doctest::Approx(kLine));
    // Outside every decoration, and below the text: no answer, so the TextEdit's own applies.
    CHECK_FALSE(f.te.tooltipAt({colX(1) + 1, rowTop(0) + 2}));
    CHECK_FALSE(f.te.tooltipAt({colX(5) + 1, rowTop(3) + 2}));
    // Through the window's hover.
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{wb::PointerAction::Move, wb::PointerType::Mouse, over, 0, 0});
    f.ctx.update(0);
    f.ctx.update(wb::Window::kTooltipDelay);
    REQUIRE(shownTip(f.win));
    CHECK(shownTip(f.win)->label() == "type error\nunused");
    const wb::Vec2 plain{colX(1) + 1, rowTop(0) + 2};
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{wb::PointerAction::Move, wb::PointerType::Mouse, plain, 0, 0});
    f.ctx.update(0);
    f.ctx.update(wb::Window::kTooltipDelay);
    REQUIRE(shownTip(f.win));
    CHECK(shownTip(f.win)->label() == "editor");
}

TEST_CASE("undo brings the text back but not a deleted decoration's length") {
    Fixture f("abc def ghi");
    const auto layer = f.te.decorationLayer("lsp");
    f.te.setDecorations(layer, {deco({0, 4}, {0, 7}, "error", DecorationKind::Squiggle)});
    f.te.focus();
    f.te.setSelection({{0, 4}, {0, 7}});
    f.ctx.update(0);
    f.ctx.queueEvent(f.win.id(), wb::KeyEvent{wb::Key::Delete, true, false, {}});
    f.ctx.update(0);
    REQUIRE(f.te.text() == "abc  ghi");
    CHECK(rangesOf(f.te, layer) == std::vector<TextRange>{{{0, 4}, {0, 4}}});
    // The text comes back after the empty decoration; the host re-pushes its diagnostics.
    f.te.undo();
    REQUIRE(f.te.text() == "abc def ghi");
    CHECK(rangesOf(f.te, layer) == std::vector<TextRange>{{{0, 4}, {0, 4}}});
}

TEST_CASE("typing maps only the decorations of the typed line") {
    std::string text;
    for (int i = 0; i < 200; ++i) text += "line " + std::to_string(i) + "\n";
    Fixture f(text);
    const auto layer = f.te.decorationLayer("lsp");
    std::vector<TextDecoration> ds;
    for (std::size_t line = 0; line < 200; ++line)
        ds.push_back(deco({line, 0}, {line, 4}, "error", DecorationKind::Squiggle));
    f.te.setDecorations(layer, ds);
    f.te.resetStats();
    f.te.document().replace({{10, 2}, {10, 2}}, "x");
    CHECK(f.te.stats().decorationsMapped == 1);
    CHECK(f.te.decorations(layer)[10].range == TextRange{{10, 0}, {10, 5}});
    // A line-count change moves the later ones too.
    f.te.resetStats();
    f.te.document().replace({{10, 2}, {10, 2}}, "\n");
    CHECK(f.te.stats().decorationsMapped == 190);
    CHECK(f.te.decorations(layer)[11].range == TextRange{{12, 0}, {12, 4}});
}

TEST_CASE("multi-line highlights, boxes and underlines cover blank lines and line breaks like the selection") {
    Fixture f("abc\n\ndef");
    const auto layer = f.te.decorationLayer("lsp");
    f.te.setDecorations(layer, {deco({0, 1}, {2, 2}, "mark", DecorationKind::Highlight),
                                deco({0, 1}, {2, 2}, "under", DecorationKind::Underline),
                                deco({0, 3}, {2, 0}, "boxed", DecorationKind::Box),
                                deco({0, 1}, {2, 2}, "wavy", DecorationKind::Squiggle)});
    // The selection over the same range, for comparison.
    f.te.setSelection({{0, 1}, {2, 2}});
    f.ctx.update(0);
    const wb::DrawList& dl = f.paint();
    auto byY = [](std::vector<wb::Rect> v) {
        std::sort(v.begin(), v.end(), [](const wb::Rect& a, const wb::Rect& b) { return a.y < b.y; });
        return v;
    };
    const auto marks = byY(solidFills(dl, kGreen));
    const auto sels = byY(solidFills(dl, f.theme->resolve("TextEdit", "", {}, "selection").background));
    REQUIRE(marks.size() == 3);
    REQUIRE(sels.size() == 3);
    for (std::size_t i = 0; i < 3; ++i) {
        CAPTURE(i);
        CHECK(marks[i].x == doctest::Approx(sels[i].x));
        CHECK(marks[i].w == doctest::Approx(sels[i].w));
        CHECK(marks[i].y == doctest::Approx(sels[i].y));
    }
    // The blank line: its line-break cell.
    CHECK(marks[1].x == doctest::Approx(colX(0)));
    CHECK(marks[1].w == doctest::Approx(kCell));
    const auto unders = byY(solidFills(dl, kBlue));
    REQUIRE(unders.size() == 3);
    CHECK(unders[1].x == doctest::Approx(colX(0)));
    CHECK(unders[1].w == doctest::Approx(kCell));
    // A box from a line's end: the break cells of lines 0 and 1 (nothing on line 2).
    const auto boxed = solidVertices(dl, kRed);
    REQUIRE_FALSE(boxed.empty());
    float maxY = 0;
    for (const wb::Vec2 v : boxed) maxY = std::max(maxY, v.y);
    CHECK(maxY <= rowTop(2) + 0.01f);
    // The squiggle stays on the text: nothing on the blank line.
    for (const wb::Vec2 v : solidVertices(dl, kCyan)) CHECK((v.y < rowTop(1) || v.y > rowTop(2)));
}

TEST_CASE("a keystroke maps the edited line's decorations and the multi-line ones only") {
    std::string text;
    for (int i = 0; i < 10000; ++i) text += "line\n";
    Fixture f(text);
    const auto layer = f.te.decorationLayer("lsp");
    std::vector<TextDecoration> ds;
    for (std::size_t line = 0; line < 10000; line += 5)
        ds.push_back(deco({line, 0}, {line, 4}, "error", DecorationKind::Squiggle));
    f.te.setDecorations(layer, ds);
    f.te.resetStats();
    f.te.document().replace({{9000, 1}, {9000, 1}}, "x");
    CHECK(f.te.stats().decorationsMapped == 1);
    SUBCASE("one decoration across the whole file") {
        ds.push_back(deco({0, 0}, {9999, 1}, "mark", DecorationKind::Highlight));
        f.te.setDecorations(layer, ds);
        f.te.resetStats();
        f.te.document().replace({{9000, 1}, {9000, 1}}, "x");
        CHECK(f.te.stats().decorationsMapped == 2);
        CHECK(f.te.decorationsAt({9000, 0}).size() == 2);
        CHECK(f.te.decorationsAt({4999, 0}).size() == 1);
    }
    SUBCASE("a decoration that grows through an edit and shrinks back") {
        std::string lines;
        for (int i = 0; i < 5000; ++i) lines += "x\n";
        f.te.document().replace({{100, 2}, {100, 2}}, lines);
        CHECK(f.te.decorations(layer)[20].range == TextRange{{100, 0}, {5100, 2}});
        f.te.resetStats();
        f.te.document().replace({{14000, 1}, {14000, 1}}, "x");
        CHECK(f.te.stats().decorationsMapped == 2);  // line 14000's and the grown one
        f.te.document().replace({{100, 2}, {5100, 0}}, "");
        CHECK(f.te.decorations(layer)[20].range == TextRange{{100, 0}, {100, 4}});
        f.te.resetStats();
        f.te.document().replace({{9000, 1}, {9000, 1}}, "x");
        CHECK(f.te.stats().decorationsMapped == 1);
    }
}

TEST_CASE("decorations out of view on a long row are not painted") {
    // A 1 MB line with a 10-byte decoration every 50 bytes (20 000 of them).
    std::string line(1000000, 'a');
    Fixture f(line);
    const auto layer = f.te.decorationLayer("lsp");
    std::vector<TextDecoration> ds;
    for (std::size_t c = 0; c < 1000000; c += 50) ds.push_back(deco({0, c}, {0, c + 10}, "under", DecorationKind::Underline));
    f.te.setDecorations(layer, ds);
    f.ctx.update(0);
    f.te.resetStats();
    f.paint();
    // The text box shows about 70 columns: two decorations.
    CHECK(f.te.stats().decorationsPainted <= 4);
    CHECK(solidFills(f.paint(), kBlue).size() == 2);
    // Scrolled to the middle.
    f.te.setScrollOffset({500000 * kCell, 0});
    f.ctx.update(0);
    f.te.resetStats();
    const auto unders = solidFills(f.paint(), kBlue);
    CHECK(f.te.stats().decorationsPainted <= 4);
    REQUIRE_FALSE(unders.empty());
    // Wrapped: the rows in view only (24 rows of 69 columns).
    f.te.setWrapMode(wb::WrapMode::Viewport);
    f.te.setScrollOffset({0, 0});
    f.ctx.update(0);
    f.te.resetStats();
    f.paint();
    CHECK(f.te.stats().decorationsPainted > 0);
    CHECK(f.te.stats().decorationsPainted <= 24 * 3);
}

TEST_CASE("decorations paint while the TextEdit is disabled") {
    Fixture f("abc");
    const auto layer = f.te.decorationLayer("lsp");
    f.te.setDecorations(layer, {deco({0, 0}, {0, 2}, "under", DecorationKind::Underline)});
    f.te.setEnabled(false);
    f.ctx.update(0);
    CHECK(solidFills(f.paint(), kBlue).size() == 1);
}

TEST_CASE("a shown decoration tooltip hides when its decoration goes or moves") {
    Fixture f("abc def ghi");
    f.te.setTooltip("editor");
    const auto layer = f.te.decorationLayer("lsp");
    const std::vector<TextDecoration> ds{deco({0, 4}, {0, 7}, "error", DecorationKind::Squiggle, "type error")};
    f.te.setDecorations(layer, ds);
    f.ctx.update(0);
    const wb::Vec2 over{colX(5) + 2, rowTop(0) + kLine / 2};
    auto hover = [&](wb::Vec2 at) {
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{wb::PointerAction::Move, wb::PointerType::Mouse, at, 0, 0});
        f.ctx.update(0);
        f.ctx.update(wb::Window::kTooltipDelay);
    };
    hover(over);
    REQUIRE(shownTip(f.win));
    f.te.setDecorations(layer, {});
    f.ctx.update(0);
    CHECK_FALSE(shownTip(f.win));
    // Shown again, then an edit moves the decorated text away.
    f.te.setDecorations(layer, ds);
    hover(over + wb::Vec2{1, 0});
    REQUIRE(shownTip(f.win));
    f.te.document().replace({{0, 0}, {0, 0}}, "moved ");
    f.ctx.update(0);
    CHECK_FALSE(shownTip(f.win));
    // The next move asks again, even at the same answer: no decoration there now, so the
    // TextEdit's own tooltip.
    hover(over + wb::Vec2{2, 0});
    REQUIRE(shownTip(f.win));
    CHECK(shownTip(f.win)->label() == "editor");
    // The TextEdit's own tooltip (not a decoration's) is left alone by setDecorations.
    f.te.setDecorations(layer, {});
    f.ctx.update(0);
    CHECK(shownTip(f.win));
}

TEST_CASE("decorations map through multi-caret typing, redo and joins") {
    Fixture f("ab cd\nef gh\nij");
    const auto layer = f.te.decorationLayer("lsp");
    f.te.setDecorations(layer, {deco({0, 3}, {0, 5}, "error", DecorationKind::Squiggle),
                                deco({1, 0}, {1, 2}, "error", DecorationKind::Squiggle),
                                deco({2, 0}, {2, 2}, "error", DecorationKind::Squiggle)});
    f.te.focus();
    // Carets at the first one's start (outside), inside the second and at the third's end.
    f.te.setSelections({{{0, 3}, {0, 3}}, {{1, 1}, {1, 1}}, {{2, 2}, {2, 2}}}, 0);
    f.ctx.update(0);
    f.ctx.queueEvent(f.win.id(), wb::TextInputEvent{"X"});
    f.ctx.update(0);
    REQUIRE(f.te.text() == "ab Xcd\neXf gh\nijX");
    const std::vector<TextRange> typed{{{0, 4}, {0, 6}}, {{1, 0}, {1, 3}}, {{2, 0}, {2, 2}}};
    CHECK(rangesOf(f.te, layer) == typed);
    f.te.undo();
    REQUIRE(f.te.text() == "ab cd\nef gh\nij");
    // Undo removes the inserted text: inside shrinks back, the edges are where they were.
    const std::vector<TextRange> undone{{{0, 3}, {0, 5}}, {{1, 0}, {1, 2}}, {{2, 0}, {2, 2}}};
    CHECK(rangesOf(f.te, layer) == undone);
    f.te.redo();
    CHECK(rangesOf(f.te, layer) == typed);
    // Joining lines 0 and 1 (Delete at line 0's end) moves line 1's decoration up, shifted.
    f.te.setSelection({{0, 6}, {0, 6}});
    f.ctx.queueEvent(f.win.id(), wb::KeyEvent{wb::Key::Delete, true, false, {}});
    f.ctx.update(0);
    REQUIRE(f.te.text() == "ab XcdeXf gh\nijX");
    CHECK(rangesOf(f.te, layer) == std::vector<TextRange>{{{0, 4}, {0, 6}}, {{0, 6}, {0, 9}}, {{1, 0}, {1, 2}}});
}

TEST_CASE("another view's edit maps this view's decorations") {
    auto doc = std::make_shared<wb::TextDocument>("abc def\nghi");
    Fixture f;
    f.te.setDocument(doc);
    wb::TextEdit& other = f.col.add<wb::TextEdit>();
    other.setDocument(doc);
    const auto layer = f.te.decorationLayer("lsp");
    f.te.setDecorations(layer, {deco({0, 4}, {0, 7}, "error", DecorationKind::Squiggle),
                                deco({1, 0}, {1, 3}, "error", DecorationKind::Squiggle)});
    // A host changed handler sees them mapped already.
    std::vector<TextRange> inHandler;
    doc->onChanged([&](const wb::TextChange&) { inHandler = rangesOf(f.te, layer); });
    other.focus();
    other.setSelection({{0, 0}, {0, 0}});
    f.ctx.update(0);
    f.ctx.queueEvent(f.win.id(), wb::KeyEvent{wb::Key::Enter, true, false, {}});
    f.ctx.update(0);
    REQUIRE(doc->text() == "\nabc def\nghi");
    const std::vector<TextRange> moved{{{1, 4}, {1, 7}}, {{2, 0}, {2, 3}}};
    CHECK(rangesOf(f.te, layer) == moved);
    CHECK(inHandler == moved);
    CHECK(other.decorations(layer).empty());
}

TEST_CASE("Highlight decorations paint under span backgrounds and find matches") {
    Fixture f("abcdef abc");
    f.theme->rule({"TextSpan", "bg"}, {.background = kCyan});
    f.ctx.update(0);
    const auto layer = f.te.decorationLayer("lsp");
    f.te.setDecorations(layer, {deco({0, 0}, {0, 10}, "mark", DecorationKind::Highlight)});
    const wb::TextSpan spans[] = {{1, 3, f.te.spanClass("bg")}};
    f.te.setLineSpans(f.te.spanLayer("syntax"), 0, spans);
    f.te.setSearch("abc", {});
    f.te.focus();
    f.te.setSelection({{0, 10}, {0, 10}});
    f.ctx.update(0);
    f.ctx.update(0);
    const wb::DrawList& dl = f.paint();
    const wb::Color current = f.theme->resolve("TextEdit", "", {}, "current-line").background;
    const wb::Color match = f.theme->resolve("TextEdit", "", {}, "find-match").background;
    const std::size_t cur = firstDrawOf(dl, current), mark = firstDrawOf(dl, kGreen), span = firstDrawOf(dl, kCyan),
                      found = firstDrawOf(dl, match);
    REQUIRE(cur != kNever);
    REQUIRE(mark != kNever);
    REQUIRE(span != kNever);
    REQUIRE(found != kNever);
    CHECK(cur < mark);
    CHECK(mark < span);
    CHECK(span < found);
}
