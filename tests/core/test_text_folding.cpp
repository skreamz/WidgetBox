#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>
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
// The editor's padding is {8, 6, 8, 6}, so in a 600 x 400 window the gutter starts at x 8 and
// row r's top is at 6 + 16.8 r (unscrolled). While there are regions the folding column (one line
// height wide) is the gutter, so the text starts at 8 + 16.8. The fold part's padding is
// {4, 0, 4, 0}: the box after a folded line is 4 + 8.4 + 4 wide, one space advance after the text.

namespace {

using wb::FoldRegion;
using wb::Key;
using wb::PointerAction;
using wb::PointerType;
using wb::TextPosition;
using wb::TextRange;
using wb::TextSelection;

constexpr float kCell = 8.4f;
constexpr float kLine = 16.8f;
constexpr float kLeft = 8, kTop = 6;
constexpr wb::Color kBlue{0, 0, 255, 255}, kGreen{0, 160, 0, 255}, kOrange{200, 100, 0, 255},
    kRed{255, 0, 0, 255};

float rowTop(std::size_t row) { return kTop + static_cast<float>(row) * kLine; }

std::string numberedLines(int n) {
    std::string s;
    for (int i = 0; i < n; ++i) {
        if (i) s += '\n';
        s += "line " + std::to_string(i);
    }
    return s;
}

// A Python-like text: a function (lines 0-5, an inner block 2-3, a blank line inside), two
// trailing blank lines, then another function (8-9).
constexpr std::string_view kPython = "def a():\n"     // 0
                                     "    x = 1\n"    // 1
                                     "    if x:\n"    // 2
                                     "        y()\n"  // 3
                                     "\n"             // 4
                                     "    z()\n"      // 5
                                     "\n"             // 6
                                     "  \n"           // 7
                                     "def b():\n"     // 8
                                     "    pass";      // 9

// A TextEdit filling a Column in a 600 x 400 window, under a copy of the dark theme: the text
// blue, the fold box green with red text, the fold arrows orange.
struct Fixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    std::shared_ptr<wb::Theme> theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    wb::Window& win = ctx.createWindow({.size{600, 400}});
    wb::Column& col = win.root().add<wb::Column>();
    wb::TextEdit& te = col.add<wb::TextEdit>();
    int foldsChanged = 0;

    explicit Fixture(std::string_view text = {}) {
        ctx.setPlatform(&platform);
        ctx.setAppleModifiers(false);  // Ctrl is Primary
        theme->rule({"TextEdit"}, {.foreground = kBlue});
        theme->rule({"TextEdit", "", {}, "fold"}, {.background = kGreen, .foreground = kRed});
        theme->rule({"TextEdit", "", {}, "fold-marker"}, {.foreground = kOrange});
        ctx.setTheme(theme);
        te.setText(text);
        te.layout().stretch = 1;
        te.onFoldsChanged([this] { ++foldsChanged; });
        ctx.update(0);
    }
    const wb::DrawList& paint() { return ctx.paintWindow(win); }
    void key(Key k, wb::Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
        ctx.update(0);
    }
    void ptr(PointerAction a, wb::Vec2 p, int clicks = 0, PointerType t = PointerType::Mouse) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, t, p, 0, 0, clicks, {}});
        ctx.update(0);
    }
    void click(wb::Vec2 p) {
        ptr(PointerAction::Down, p, 1);
        ptr(PointerAction::Up, p, 0);
    }
    void focus() {
        te.focus();
        ctx.update(0);
    }
    float textLeft() const { return kLeft + te.gutterWidth(); }
    // The rows measure() asks for (with no line bounds: every shown row).
    double contentRows() {
        te.setHeightInLines(0, 0);
        const float h = te.measure({600, std::numeric_limits<float>::infinity()}).h;
        return std::round((static_cast<double>(h) - 12.0) / static_cast<double>(kLine));
    }
};

// The bounding box of the solid vertices of colour c (at scale 1).
std::optional<wb::Rect> solidBox(const wb::DrawList& dl, wb::Color col) {
    const std::uint32_t packed = col.packABGR();
    float x0 = std::numeric_limits<float>::infinity(), y0 = x0, x1 = -x0, y1 = -x0;
    bool any = false;
    for (const auto& cmd : dl.commands) {
        if (cmd.effect != wb::Effect::Solid) continue;
        for (std::uint32_t i = cmd.indexOffset; i < cmd.indexOffset + cmd.indexCount; ++i) {
            const auto& v = dl.vertices[dl.indices[i]];
            if (v.color != packed) continue;
            any = true;
            x0 = std::min(x0, v.pos.x);
            y0 = std::min(y0, v.pos.y);
            x1 = std::max(x1, v.pos.x);
            y1 = std::max(y1, v.pos.y);
        }
    }
    if (!any) return std::nullopt;
    return wb::Rect{x0, y0, x1 - x0, y1 - y0};
}

// The solid vertices of colour c inside the band of one row.
std::optional<wb::Rect> solidBoxOnRow(const wb::DrawList& dl, wb::Color col, std::size_t row) {
    const std::uint32_t packed = col.packABGR();
    const float top = rowTop(row), bottom = top + kLine;
    float x0 = std::numeric_limits<float>::infinity(), y0 = x0, x1 = -x0, y1 = -x0;
    bool any = false;
    for (const auto& v : dl.vertices) {
        if (v.color != packed || v.pos.y < top - 0.01f || v.pos.y > bottom + 0.01f) continue;
        any = true;
        x0 = std::min(x0, v.pos.x);
        y0 = std::min(y0, v.pos.y);
        x1 = std::max(x1, v.pos.x);
        y1 = std::max(y1, v.pos.y);
    }
    if (!any) return std::nullopt;
    return wb::Rect{x0, y0, x1 - x0, y1 - y0};
}

// Glyph quads (textured commands, 6 indices a quad) of colour c: their top-left corners.
std::vector<wb::Vec2> glyphsOf(const wb::DrawList& dl, wb::Color c) {
    std::vector<wb::Vec2> out;
    for (const auto& cmd : dl.commands) {
        if (cmd.effect == wb::Effect::Solid || cmd.effect == wb::Effect::Shadow) continue;
        for (std::uint32_t i = cmd.indexOffset; i + 5 < cmd.indexOffset + cmd.indexCount; i += 6) {
            if (dl.vertices[dl.indices[i]].color != c.packABGR()) continue;
            float x = std::numeric_limits<float>::infinity(), y = x;
            for (std::uint32_t k = 0; k < 6; ++k) {
                x = std::min(x, dl.vertices[dl.indices[i + k]].pos.x);
                y = std::min(y, dl.vertices[dl.indices[i + k]].pos.y);
            }
            out.push_back({x, y});
        }
    }
    std::sort(out.begin(), out.end(), [](wb::Vec2 a, wb::Vec2 b) { return std::tie(a.y, a.x) < std::tie(b.y, b.x); });
    return out;
}
std::size_t glyphsOnRow(const std::vector<wb::Vec2>& qs, std::size_t row) {
    return static_cast<std::size_t>(
        std::count_if(qs.begin(), qs.end(), [row](wb::Vec2 q) { return std::abs(q.y - rowTop(row)) <= 0.5f; }));
}

std::vector<FoldRegion> regionsOf(const wb::TextEdit& te) {
    const auto r = te.foldRegions();
    return {r.begin(), r.end()};
}

// Within a pixel's snap or a rounded fill's half-pixel inset (at scale 1).
bool near(float a, float b) { return std::abs(a - b) <= 1.01f; }

wb::Vec2 middle(wb::Rect r) { return {r.x + r.w / 2, r.y + r.h / 2}; }

}  // namespace

TEST_CASE("indentFoldRegions finds nested regions and skips trailing blank lines") {
    const wb::TextDocument doc(kPython);
    CHECK(wb::indentFoldRegions(doc) == std::vector<FoldRegion>{{0, 5}, {2, 3}, {8, 9}});
    // A tab counts tabWidth columns: 2 spaces are shallower than a tab at width 4, deeper at 1.
    const wb::TextDocument tabs("a\n\tb\n  c\nd");
    CHECK(wb::indentFoldRegions(tabs) == std::vector<FoldRegion>{{0, 2}});
    CHECK(wb::indentFoldRegions(tabs, 1) == std::vector<FoldRegion>{{0, 2}, {1, 2}});
    const wb::TextDocument deeper("a\n  b\n\tc\nd");
    CHECK(wb::indentFoldRegions(deeper, 4) == std::vector<FoldRegion>{{0, 2}, {1, 2}});
    CHECK(wb::indentFoldRegions(deeper, 2) == std::vector<FoldRegion>{{0, 2}});
    // Nothing deeper, blank lines only, an empty document.
    CHECK(wb::indentFoldRegions(wb::TextDocument("a\nb\n  \n")).empty());
    CHECK(wb::indentFoldRegions(wb::TextDocument("")).empty());
    // Indentation longer than one read (the reader continues past its window).
    const wb::TextDocument wide("x\n" + std::string(300, ' ') + "y\nz");
    CHECK(wb::indentFoldRegions(wide) == std::vector<FoldRegion>{{0, 1}});
}

TEST_CASE("folding hides the region's lines and shows the ellipsis box") {
    Fixture f(kPython);
    f.te.setFoldRegions(wb::indentFoldRegions(f.te.document()));
    f.ctx.update(0);
    // The folding column: one line height wide.
    CHECK(f.te.gutterWidth() == doctest::Approx(kLine));
    CHECK(f.contentRows() == 10);
    CHECK(f.te.fold(2));
    CHECK_FALSE(f.te.fold(2));  // already folded
    CHECK_FALSE(f.te.fold(1));  // no region starts there
    f.ctx.update(0);
    CHECK(f.contentRows() == 9);
    CHECK(f.te.isFolded(2));
    CHECK(f.te.isLineHidden(3));
    CHECK_FALSE(f.te.isLineHidden(2));
    CHECK(f.te.fold(0));
    f.ctx.update(0);
    // Lines 1-5 hide (the inner region stays folded inside).
    CHECK(f.contentRows() == 5);
    for (std::size_t l = 1; l <= 5; ++l) CHECK(f.te.isLineHidden(l));
    CHECK_FALSE(f.te.isLineHidden(6));
    CHECK(f.foldsChanged == 0);  // never from calls by code
    const wb::DrawList& dl = f.paint();
    // The box: one space after "def a():" (8 cells) on row 0, 4 + 8.4 + 4 wide, a line high.
    const auto box = solidBox(dl, kGreen);
    REQUIRE(box);
    // (A rounded fill's solid vertices sit half a pixel inside its rect.)
    const float boxX = f.textLeft() + 9 * kCell;
    CHECK(near(box->x, boxX));
    CHECK(near(box->y, rowTop(0)));
    CHECK(near(box->w, 4 + kCell + 4));
    CHECK(near(box->h, kLine));
    // The ellipsis in it after the left padding, in the fold part's foreground.
    const std::vector<wb::Vec2> dots = glyphsOf(dl, kRed);
    REQUIRE(dots.size() == 1);
    CHECK(near(dots[0].x, boxX + 4));
    // Row 1 shows line 6 (blank), row 2 line 7 (two spaces), row 3 "def b():".
    const std::vector<wb::Vec2> text = glyphsOf(dl, kBlue);
    // Spaces draw no glyph.
    CHECK(glyphsOnRow(text, 0) == 7);
    CHECK(glyphsOnRow(text, 1) == 0);
    CHECK(glyphsOnRow(text, 3) == 7);
    CHECK(glyphsOnRow(text, 4) == 4);
    // A click on the box unfolds that region (the inner one stays folded), as input.
    f.click(middle(*box));
    CHECK_FALSE(f.te.isFolded(0));
    CHECK(f.te.isFolded(2));
    CHECK(f.foldsChanged == 1);
    CHECK(f.te.caret() == TextPosition{0, 0});  // the click did not place the caret
    CHECK(f.contentRows() == 9);
    // unfold, toggleFold and their answers.
    CHECK(f.te.unfold(2));
    CHECK_FALSE(f.te.unfold(2));
    CHECK(f.te.toggleFold(8));
    CHECK(f.te.isFolded(8));
    CHECK(f.te.toggleFold(8));
    CHECK_FALSE(f.te.isFolded(8));
    CHECK_FALSE(f.te.toggleFold(7));
    f.ctx.update(0);
    CHECK(f.contentRows() == 10);
    CHECK(f.foldsChanged == 1);
    // Without markers the folding column goes; the regions stay.
    f.te.setFoldMarkers(false);
    CHECK(f.te.gutterWidth() == 0);
    CHECK(f.te.foldRegions().size() == 3);
}

TEST_CASE("Down skips hidden lines") {
    Fixture f(kPython);
    f.te.setFoldRegions(wb::indentFoldRegions(f.te.document()));
    f.te.fold(0);
    f.focus();
    f.key(Key::Down);
    CHECK(f.te.caret() == TextPosition{6, 0});
    f.key(Key::Up);
    CHECK(f.te.caret() == TextPosition{0, 0});
    // PageDown and PageUp count shown rows.
    f.key(Key::PageDown);
    CHECK(f.te.caret() == TextPosition{9, 8});
    f.key(Key::PageUp);
    CHECK(f.te.caret() == TextPosition{0, 0});
    // Right at the folded line's end steps over the hidden lines, Left back.
    f.key(Key::End);
    CHECK(f.te.caret() == TextPosition{0, 8});
    f.key(Key::Right);
    CHECK(f.te.caret() == TextPosition{6, 0});
    f.key(Key::Left);
    CHECK(f.te.caret() == TextPosition{0, 8});
    // Shift+Down selects across the fold without unfolding it.
    f.key(Key::Home);
    f.key(Key::Down, {.shift = true});
    CHECK(f.te.selections()[0] == TextSelection{{0, 0}, {6, 0}});
    CHECK(f.te.isFolded(0));
    // Down on the last shown row with the document's last lines hidden: that row's end.
    f.te.unfold(0);
    f.te.fold(8);
    f.te.setSelection({{8, 3}, {8, 3}});
    f.key(Key::Down);
    CHECK(f.te.caret() == TextPosition{8, 8});
    CHECK(f.te.isFolded(8));
    CHECK(f.foldsChanged == 0);
}

TEST_CASE("the fold arrow toggles and Primary+Shift+brackets fold and unfold at the caret") {
    Fixture f(kPython);
    f.te.setFoldRegions(wb::indentFoldRegions(f.te.document()));
    f.ctx.update(0);
    std::vector<std::tuple<std::string, std::size_t>> pressed;
    f.te.onGutterPressed([&](std::string_view id, std::size_t line, const wb::PointerEvent&) {
        pressed.emplace_back(std::string(id), line);
    });
    // An arrow on each region's start line: down while unfolded (wider than high).
    const wb::DrawList& dl = f.paint();
    for (std::size_t row : {0u, 2u, 8u}) {
        const auto arrow = solidBoxOnRow(dl, kOrange, row);
        REQUIRE(arrow);
        CHECK(arrow->x >= kLeft);
        CHECK(arrow->x + arrow->w <= kLeft + kLine);
        CHECK(arrow->w > arrow->h);
    }
    CHECK_FALSE(solidBoxOnRow(dl, kOrange, 1));
    // A press on line 2's arrow folds it (foldsChanged once), and the gutter reports it.
    const wb::Vec2 arrow2{kLeft + kLine / 2, rowTop(2) + kLine / 2};
    f.click(arrow2);
    CHECK(f.te.isFolded(2));
    CHECK(f.foldsChanged == 1);
    CHECK(pressed == std::vector<std::tuple<std::string, std::size_t>>{{"folding", 2}});
    CHECK(f.te.caret() == TextPosition{0, 0});
    {
        // Now pointing right (higher than wide).
        const auto arrow = solidBoxOnRow(f.paint(), kOrange, 2);
        REQUIRE(arrow);
        CHECK(arrow->h > arrow->w);
    }
    f.click(arrow2);
    CHECK_FALSE(f.te.isFolded(2));
    CHECK(f.foldsChanged == 2);
    // A press on a line without a region toggles nothing.
    f.click({kLeft + kLine / 2, rowTop(1) + kLine / 2});
    CHECK(f.foldsChanged == 2);
    // Primary+Shift+[ folds the innermost region holding the caret's line (the caret moves out
    // of the hidden lines, to the start line's end), Primary+Shift+] unfolds it.
    f.focus();
    f.te.setSelection({{3, 4}, {3, 4}});
    f.key(Key::LeftBracket, {.shift = true, .ctrl = true});
    CHECK(f.te.isFolded(2));
    CHECK_FALSE(f.te.isFolded(0));
    CHECK(f.te.caret() == TextPosition{2, 9});
    CHECK(f.foldsChanged == 3);
    // Again: the innermost region holding line 2 is still the folded one; nothing changes.
    f.key(Key::LeftBracket, {.shift = true, .ctrl = true});
    CHECK(f.foldsChanged == 3);
    f.key(Key::RightBracket, {.shift = true, .ctrl = true});
    CHECK_FALSE(f.te.isFolded(2));
    CHECK(f.foldsChanged == 4);
    // With the caret on line 1 the innermost region is line 0's.
    f.te.setSelection({{1, 0}, {1, 0}});
    f.ctx.setAppleModifiers(true);  // Cmd is Primary
    f.key(Key::LeftBracket, {.shift = true, .super = true});
    f.ctx.setAppleModifiers(false);
    CHECK(f.te.isFolded(0));
    CHECK(f.te.caret() == TextPosition{0, 8});
    CHECK(f.foldsChanged == 5);
}

TEST_CASE("a selection placed inside a folded region unfolds it") {
    SUBCASE("by setSelection") {
        Fixture f(kPython);
        f.te.setFoldRegions(wb::indentFoldRegions(f.te.document()));
        f.te.fold(2);
        f.te.fold(0);
        f.ctx.update(0);
        // Every region hiding line 3 unfolds; foldsChanged comes from the next layout.
        f.te.setSelection({{3, 2}, {3, 2}});
        CHECK_FALSE(f.te.isFolded(0));
        CHECK_FALSE(f.te.isFolded(2));
        CHECK(f.foldsChanged == 0);
        f.ctx.update(0);
        CHECK(f.foldsChanged == 1);
        CHECK(f.contentRows() == 10);
        // A selection across a folded region (its ends shown) keeps it folded.
        f.te.fold(2);
        f.te.setSelection({{1, 0}, {5, 0}});
        CHECK(f.te.isFolded(2));
        // An anchor inside unfolds too.
        f.te.fold(0);
        f.te.setSelection({{4, 0}, {9, 0}});
        CHECK_FALSE(f.te.isFolded(0));
        CHECK(f.te.isFolded(2));  // line 4 is not inside line 2's region
    }
    SUBCASE("by findNext") {
        Fixture f(kPython);
        f.te.setFoldRegions(wb::indentFoldRegions(f.te.document()));
        f.te.fold(0);
        f.te.setSearch("y()", {});
        f.ctx.update(0);
        CHECK(f.te.findNext());
        CHECK(f.te.selections()[0] == TextSelection{{3, 8}, {3, 11}});
        CHECK_FALSE(f.te.isFolded(0));
        f.ctx.update(0);
        CHECK(f.foldsChanged == 1);
    }
    SUBCASE("by Primary+D") {
        Fixture f("key\n    key\nkey");
        f.te.setFoldRegions({{0, 1}});
        f.te.fold(0);
        f.focus();
        f.key(Key::D, {.ctrl = true});  // selects "key" on line 0
        CHECK(f.te.isFolded(0));
        f.key(Key::D, {.ctrl = true});  // adds line 1's, hidden: unfolded
        CHECK(f.te.selections().size() == 2);
        CHECK(f.te.selections()[1] == TextSelection{{1, 4}, {1, 7}});
        CHECK_FALSE(f.te.isFolded(0));
        CHECK(f.foldsChanged == 1);
    }
    SUBCASE("by undo") {
        Fixture f(kPython);
        f.te.setFoldRegions(wb::indentFoldRegions(f.te.document()));
        f.focus();
        f.te.setSelection({{5, 4}, {5, 4}});
        f.ctx.queueEvent(f.win.id(), wb::TextInputEvent{"w"});
        f.ctx.update(0);
        f.te.setSelection({{0, 0}, {0, 0}});
        f.te.fold(0);
        f.ctx.update(0);
        CHECK(f.te.isFolded(0));
        f.te.undo();  // restores the caret at {5, 4}, inside the region
        CHECK(f.te.caret() == TextPosition{5, 4});
        CHECK_FALSE(f.te.isFolded(0));
        f.ctx.update(0);
        CHECK(f.foldsChanged == 1);
    }
}

TEST_CASE("an edit inside a folded region unfolds it") {
    Fixture f(kPython);
    f.te.setFoldRegions(wb::indentFoldRegions(f.te.document()));
    f.te.fold(0);
    f.ctx.update(0);
    // By code, through the document: the region unfolds and maps.
    f.te.document().replace({{3, 8}, {3, 8}}, "\nq()");
    CHECK_FALSE(f.te.isFolded(0));
    CHECK(regionsOf(f.te) == std::vector<FoldRegion>{{0, 6}, {2, 4}, {9, 10}});
    f.ctx.update(0);
    CHECK(f.foldsChanged == 1);
    CHECK(f.contentRows() == 11);
    // Typing at the end of a folded start line keeps it folded.
    f.te.fold(0);
    f.focus();
    f.te.setSelection({{0, 8}, {0, 8}});
    f.ctx.queueEvent(f.win.id(), wb::TextInputEvent{" #"});
    f.ctx.update(0);
    CHECK(f.te.isFolded(0));
    CHECK(f.foldsChanged == 1);
    // Delete there removes the start line's line break: unfolded.
    f.key(Key::Delete);
    CHECK_FALSE(f.te.isFolded(0));
    f.ctx.update(0);
    CHECK(f.foldsChanged == 2);
    // Enter at the end of a folded start line: unfolded (the new line is not hidden).
    f.te.undo();
    f.te.fold(0);
    f.te.setSelection({{0, 10}, {0, 10}});
    f.key(Key::Enter);
    CHECK_FALSE(f.te.isFolded(0));
    CHECK_FALSE(f.te.isLineHidden(1));
    // Backspace at the start of the line after a fold joins it to a hidden line: unfolded.
    Fixture g("a\n b\n c\nd");
    g.te.setFoldRegions({{0, 2}});
    g.te.fold(0);
    g.focus();
    g.te.setSelection({{3, 0}, {3, 0}});
    g.key(Key::Backspace);
    CHECK_FALSE(g.te.isFolded(0));
    CHECK(g.te.text() == "a\n b\n cd");
    // The document's reset and setDocument drop every region.
    g.te.setText("x\n y");
    CHECK(g.te.foldRegions().empty());
    CHECK_FALSE(g.te.isLineHidden(1));
    g.te.setFoldRegions({{0, 1}});
    g.te.fold(0);
    g.te.setDocument(std::make_shared<wb::TextDocument>("p\n q"));
    CHECK(g.te.foldRegions().empty());
    CHECK_FALSE(g.te.isLineHidden(1));
}

TEST_CASE("folding wrapped lines hides all their rows and unfolding brings them back") {
    // 69 cells a row less the folding column: each 100-cell line wraps onto 2 rows.
    std::string text = "head";
    for (int i = 0; i < 6; ++i) text += "\n" + std::string(100, 'w');
    text += "\ntail";
    Fixture f(text);
    f.te.setWrapMode(wb::WrapMode::Viewport);
    f.te.setFoldRegions({{0, 6}});
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(f.contentRows() == 14);
    f.te.fold(0);
    f.ctx.update(0);
    CHECK(f.contentRows() == 2);
    f.te.unfold(0);
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(f.contentRows() == 14);
    // Down from the folded line skips every wrapped row.
    f.te.fold(0);
    f.focus();
    f.key(Key::Down);
    CHECK(f.te.caret() == TextPosition{7, 0});
}

TEST_CASE("an edit above a fold shifts it") {
    Fixture f(kPython);
    f.te.setFoldRegions(wb::indentFoldRegions(f.te.document()));
    f.te.fold(8);
    f.te.fold(2);
    f.ctx.update(0);
    // Two lines inserted at line 0's start: every region moves down 2, still folded.
    f.te.document().replace({{0, 0}, {0, 0}}, "#\n#\n");
    CHECK(regionsOf(f.te) == std::vector<FoldRegion>{{2, 7}, {4, 5}, {10, 11}});
    CHECK(f.te.isFolded(4));
    CHECK(f.te.isFolded(10));
    CHECK(f.te.isLineHidden(5));
    CHECK(f.te.isLineHidden(11));
    CHECK_FALSE(f.te.isLineHidden(4));
    // A line removed above them moves them up; a line removed before a start line's text (its
    // start at column 0) keeps the region.
    f.te.document().replace({{0, 0}, {1, 0}}, "");
    CHECK(regionsOf(f.te) == std::vector<FoldRegion>{{1, 6}, {3, 4}, {9, 10}});
    f.te.document().replace({{0, 0}, {1, 0}}, "");
    CHECK(regionsOf(f.te) == std::vector<FoldRegion>{{0, 5}, {2, 3}, {8, 9}});
    CHECK(f.te.isFolded(2));
    CHECK(f.te.isFolded(8));
    f.ctx.update(0);
    CHECK(f.contentRows() == 8);
    CHECK(f.foldsChanged == 0);
    // Joining a start line to the line above removes it: that region is dropped (its lines show).
    f.te.document().replace({{1, 9}, {2, 0}}, "");
    CHECK(regionsOf(f.te) == std::vector<FoldRegion>{{0, 4}, {7, 8}});
    CHECK_FALSE(f.te.isLineHidden(2));
    CHECK(f.te.isFolded(7));
    // An edit that leaves a region's end at or before its start drops it.
    f.te.document().replace({{7, 3}, {8, 8}}, "");
    CHECK(regionsOf(f.te) == std::vector<FoldRegion>{{0, 4}});
    f.ctx.update(0);
    CHECK(f.contentRows() == 8);
    // Typing on a line keeps the line count: only that line's regions are visited (none of the
    // later ones).
    Fixture big(numberedLines(1000));
    std::vector<FoldRegion> many;
    for (std::size_t s = 10; s + 2 < 1000; s += 5) many.push_back({s, s + 2});
    big.te.setFoldRegions(many);
    big.te.foldAll();
    big.ctx.update(0);
    big.te.resetStats();
    big.te.document().replace({{0, 2}, {0, 2}}, "x");
    CHECK(big.te.stats().foldsMapped == 0);
    big.te.document().replace({{10, 2}, {10, 2}}, "x");
    CHECK(big.te.stats().foldsMapped == 1);
    CHECK(big.te.isFolded(10));
    // A line inserted visits every later region.
    big.te.resetStats();
    big.te.document().replace({{0, 0}, {0, 0}}, "\n");
    CHECK(big.te.stats().foldsMapped == many.size());
    CHECK(big.te.isFolded(11));
}

TEST_CASE("crossing and inverted regions are dropped") {
    Fixture f(numberedLines(20));
    f.te.setFoldRegions({{5, 9},
                         {2, 2},     // empty: dropped
                         {8, 3},     // inverted: dropped
                         {1, 12},
                         {5, 7},     // same start as {5, 9}: the outermost kept
                         {7, 11},    // crosses {5, 9}: dropped
                         {10, 11},
                         {15, 25},   // past the document: dropped
                         {18, 19},
                         {6, 8}});
    CHECK(regionsOf(f.te) == std::vector<FoldRegion>{{1, 12}, {5, 9}, {6, 8}, {10, 11}, {18, 19}});
    // Folding nested regions; isFolded and isLineHidden follow.
    CHECK(f.te.fold(6));
    CHECK(f.te.fold(1));
    CHECK(f.te.isLineHidden(12));
    CHECK_FALSE(f.te.isLineHidden(13));
    CHECK_FALSE(f.te.isFolded(5));
    CHECK_FALSE(f.te.isFolded(3));
    f.ctx.update(0);
    CHECK(f.contentRows() == 9);
    // unfoldAll shows every line; foldAll hides the outer regions' lines.
    f.te.unfoldAll();
    f.ctx.update(0);
    CHECK(f.contentRows() == 20);
    f.te.foldAll();
    f.ctx.update(0);
    CHECK(f.contentRows() == 8);
    // An empty list removes the regions and shows every line (and the folding column goes).
    f.te.setFoldRegions({});
    f.ctx.update(0);
    CHECK(f.contentRows() == 20);
    CHECK(f.te.gutterWidth() == 0);
}

TEST_CASE("setFoldRegions keeps folded the regions that start on the same line") {
    Fixture f(numberedLines(20));
    f.te.setFoldRegions({{2, 5}, {8, 10}, {12, 14}});
    f.te.fold(2);
    f.te.fold(12);
    f.ctx.update(0);
    // New ends for 2 and 8, 12 gone, 16 new.
    f.te.setFoldRegions({{2, 6}, {8, 9}, {16, 18}});
    CHECK(f.te.isFolded(2));
    CHECK_FALSE(f.te.isFolded(8));
    CHECK_FALSE(f.te.isFolded(16));
    CHECK(f.te.isLineHidden(6));
    CHECK_FALSE(f.te.isLineHidden(13));
    f.ctx.update(0);
    CHECK(f.contentRows() == 16);
    CHECK(f.foldsChanged == 0);
    // A caret the new regions hide moves to the start line's end.
    f.te.setSelection({{17, 2}, {17, 2}});
    f.te.setFoldRegions({{2, 6}, {16, 18}});
    f.te.fold(16);
    CHECK(f.te.caret() == TextPosition{16, 7});
}

TEST_CASE("copy across a folded region includes the hidden text") {
    Fixture f("a {\n  b\n  c\n}\nd");
    f.te.setFoldRegions({{0, 2}});
    f.te.fold(0);
    f.focus();
    f.te.setSelection({{0, 0}, {3, 1}});
    CHECK(f.te.isFolded(0));
    f.key(Key::C, {.ctrl = true});
    CHECK(f.platform.clipboard == "a {\n  b\n  c\n}");
}

TEST_CASE("another view's edit maps this view's folds") {
    Fixture f(kPython);
    wb::TextEdit& other = f.col.add<wb::TextEdit>();
    other.setDocument(f.te.sharedDocument());
    f.te.setFoldRegions(wb::indentFoldRegions(f.te.document()));
    f.te.fold(2);
    f.te.fold(8);
    f.ctx.update(0);
    // The other view keeps its own folds (none).
    CHECK(other.foldRegions().empty());
    // Lines inserted at the top shift this view's regions; still folded.
    other.focus();
    other.setSelection({{0, 0}, {0, 0}});
    f.platform.clipboard = "#\n";
    f.key(Key::V, {.ctrl = true});
    CHECK(regionsOf(f.te) == std::vector<FoldRegion>{{1, 6}, {3, 4}, {9, 10}});
    CHECK(f.te.isFolded(3));
    CHECK(f.te.isLineHidden(4));
    // The other view types inside line 3's hidden lines: it unfolds here (foldsChanged from the
    // layout after it).
    other.setSelection({{4, 3}, {4, 3}});
    f.ctx.queueEvent(f.win.id(), wb::TextInputEvent{"!"});
    f.ctx.update(0);
    CHECK(f.te.document().lineText(4) == "   !     y()");
    CHECK_FALSE(f.te.isFolded(3));
    CHECK(f.te.isFolded(9));
    CHECK(f.foldsChanged == 1);
}

TEST_CASE("foldAll with a thousand regions on a 10k-line file") {
    Fixture f(numberedLines(10000));
    std::vector<FoldRegion> regions;
    // 500 outer regions of 19 lines, each holding an inner region of 5: 1000 regions.
    for (std::size_t s = 0; s + 19 < 10000; s += 20) {
        regions.push_back({s, s + 18});
        regions.push_back({s + 2, s + 7});
        if (regions.size() == 1000) break;
    }
    f.te.setFoldRegions(regions);
    CHECK(f.te.foldRegions().size() == 1000);
    f.te.foldAll();
    f.ctx.update(0);
    // Each outer region shows its start line and the line after it (20 lines, 18 hidden).
    std::size_t shown = 0;
    for (std::size_t l = 0; l < 10000; ++l) shown += f.te.isLineHidden(l) ? 0 : 1;
    CHECK(shown == 10000 - 500 * 18);
    CHECK(f.contentRows() == static_cast<double>(shown));
    // The caret walks the shown lines.
    f.focus();
    f.key(Key::Down);
    CHECK(f.te.caret() == TextPosition{19, 0});
    f.key(Key::Down);
    CHECK(f.te.caret() == TextPosition{20, 0});
    f.te.unfoldAll();
    f.ctx.update(0);
    CHECK(f.contentRows() == 10000);
    for (std::size_t l = 0; l < 10000; l += 997) CHECK_FALSE(f.te.isLineHidden(l));
    // Folding only the inner regions hides 5 lines each.
    for (std::size_t i = 1; i < regions.size(); i += 2) f.te.fold(regions[i].startLine);
    f.ctx.update(0);
    CHECK(f.contentRows() == 10000 - 500 * 5);
    f.te.foldAll();
    f.te.unfoldAll();
    f.ctx.update(0);
    CHECK(f.contentRows() == 10000);
}

TEST_CASE("regions stay consistent through random edits, folds and selections") {
    Fixture f(kPython);
    std::uint64_t seed = 12345;
    auto next = [&](std::size_t n) {
        seed = seed * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<std::size_t>((seed >> 33) % n);
    };
    const char* pieces[] = {"", "x", "\n", "  y\n", "\n\n", "    z", "\n    w\n", "1\n2\n3\n4\n5"};
    wb::TextDocument& doc = f.te.document();
    std::size_t foldedSteps = 0;
    for (int step = 0; step < 2000; ++step) {
        const std::size_t lines = doc.lineCount();
        auto pos = [&] {
            const std::size_t l = next(lines);
            return TextPosition{l, next(doc.lineLength(l) + 1)};
        };
        switch (next(10)) {
        case 0: f.te.setFoldRegions(wb::indentFoldRegions(doc)); break;
        case 1:
        case 2: {
            const auto r = f.te.foldRegions();
            if (!r.empty()) f.te.toggleFold(r[next(r.size())].startLine);
            break;
        }
        case 3: f.te.foldAll(); break;
        case 4:
            if (next(3) == 0) f.te.unfoldAll();
            else if (next(2) == 0) f.te.setSelection({pos(), pos()});
            break;
        default: {
            // Short ranges (within a line or into the next), or a block while the text is short.
            const TextPosition a = pos();
            TextPosition b = a;
            if (next(2) == 0) {
                // Into the next line, or (one time in three) across up to 5 lines.
                const std::size_t l = std::min(lines - 1, a.line + (next(3) == 0 ? next(6) : next(2)));
                b = TextPosition{l, next(doc.lineLength(l) + 1)};
                if (b < a) b = a;
            }
            const char* text = lines < 30 && next(2) == 0 ? "\nif q:\n    a\n    if r:\n        b\n    c\n"
                                                          : pieces[next(std::size(pieces))];
            doc.replace({a, b}, text);
            break;
        }
        }
        if (next(3) == 0) f.ctx.update(0);
        // The regions: sorted, valid, nested or disjoint.
        const auto r = f.te.foldRegions();
        std::vector<std::size_t> open;
        for (std::size_t i = 0; i < r.size(); ++i) {
            REQUIRE(r[i].endLine > r[i].startLine);
            REQUIRE(r[i].endLine < doc.lineCount());
            if (i > 0) REQUIRE(r[i].startLine > r[i - 1].startLine);
            while (!open.empty() && open.back() < r[i].startLine) open.pop_back();
            if (!open.empty()) REQUIRE(r[i].endLine <= open.back());
            open.push_back(r[i].endLine);
        }
        // Hidden lines are exactly the folded regions' lines (a line has 0 rows only inside a
        // folded region, and every such line has none).
        std::vector<char> hidden(doc.lineCount(), 0);
        bool any = false;
        for (const FoldRegion& g : r) {
            if (!f.te.isFolded(g.startLine)) continue;
            any = true;
            for (std::size_t l = g.startLine + 1; l <= g.endLine; ++l) hidden[l] = 1;
        }
        foldedSteps += any ? 1 : 0;
        std::size_t shown = 0;
        for (std::size_t l = 0; l < doc.lineCount(); ++l) {
            REQUIRE(f.te.isLineHidden(l) == (hidden[l] != 0));
            shown += hidden[l] ? 0 : 1;
        }
        REQUIRE(f.contentRows() == static_cast<double>(shown));
        // No selection end in a hidden line.
        for (const TextSelection& s : f.te.selections()) {
            REQUIRE_FALSE(f.te.isLineHidden(s.anchor.line));
            REQUIRE_FALSE(f.te.isLineHidden(s.caret.line));
        }
    }
    // Folds were there to map (and edits unfolded some).
    CHECK(foldedSteps > 500);
    CHECK(f.foldsChanged > 10);
}

TEST_CASE("pasting more lines over a selection across a fold leaves no line hidden") {
    for (const bool wrap : {false, true}) {
        CAPTURE(wrap);
        Fixture f("a {\n  b\n  c\n}\nd\ne");
        if (wrap) f.te.setWrapMode(wb::WrapMode::Viewport);
        f.te.setFoldRegions({{0, 2}});
        f.te.fold(0);
        f.focus();
        f.te.setSelection({{0, 1}, {0, 1}});
        f.key(Key::Down, {.shift = true});  // (0,1)-(3,1): across the fold
        CHECK(f.te.selections()[0] == TextSelection{{0, 1}, {3, 1}});
        f.platform.clipboard = "1\n2\n3\n4\n5";
        f.key(Key::V, {.ctrl = true});
        CHECK(f.te.text() == "a1\n2\n3\n4\n5\nd\ne");
        for (std::size_t l = 0; l < 7; ++l) CHECK_FALSE(f.te.isLineHidden(l));
        f.ctx.update(0);
        CHECK(f.contentRows() == 7);
    }
}

TEST_CASE("removing a whole start line drops its region") {
    Fixture f(numberedLines(10));
    f.te.setFoldRegions({{0, 2}, {5, 7}});
    f.te.fold(0);
    f.te.fold(5);
    // Line 5 with its line break: the region goes and its lines show.
    f.te.document().replace({{5, 0}, {6, 0}}, "");
    CHECK(regionsOf(f.te) == std::vector<FoldRegion>{{0, 2}});
    CHECK_FALSE(f.te.isLineHidden(5));
    CHECK_FALSE(f.te.isLineHidden(6));
    // A log's line limit trimming the start line off the front.
    f.te.setLineLimit(9);
    f.te.appendText("\nmore");
    CHECK(f.te.foldRegions().empty());
    for (std::size_t l = 0; l < f.te.document().lineCount(); ++l) CHECK_FALSE(f.te.isLineHidden(l));
}

TEST_CASE("the box after a folded line counts in the content width and the wrapped rows") {
    SUBCASE("wrapping off: the widest line's box scrolls into view") {
        Fixture f("x\n" + std::string(100, 'w') + "\n  in\nend");
        f.te.setFoldRegions({{1, 2}});
        f.te.fold(1);
        f.ctx.update(0);
        f.ctx.update(0);
        // The content holds the text, one space and the box.
        const float textW = 100 * kCell + kCell + (4 + kCell + 4);
        CHECK(f.te.contentSize().w >= kLeft + f.te.gutterWidth() + textW + 8 - 0.01f);
        f.te.setScrollOffset({100000, 0});
        f.ctx.update(0);
        f.ctx.update(0);
        const auto box = solidBox(f.paint(), kGreen);
        REQUIRE(box);
        CHECK(box->x + box->w <= 592 + 0.01f);
        f.click(middle(*box));
        CHECK_FALSE(f.te.isFolded(1));
    }
    SUBCASE("wrapping on: the start line wraps early so the box fits") {
        // 567.2 / 8.4: 67 cells fit a row; 67 cells and the box do not.
        Fixture f(std::string(67, 'w') + "\n  in\nend");
        f.te.setWrapMode(wb::WrapMode::Viewport);
        f.te.setFoldRegions({{0, 1}});
        f.ctx.update(0);
        f.ctx.update(0);
        CHECK(f.contentRows() == 3);
        f.te.fold(0);
        f.ctx.update(0);
        f.ctx.update(0);
        CHECK(f.contentRows() == 3);  // the start line on 2 rows, then "end"
        const auto box = solidBox(f.paint(), kGreen);
        REQUIRE(box);
        CHECK(box->x + box->w <= 592 + 0.01f);
        CHECK(near(box->y, rowTop(1)));
        f.click(middle(*box));
        CHECK_FALSE(f.te.isFolded(0));
        f.ctx.update(0);
        f.ctx.update(0);
        CHECK(f.contentRows() == 3);  // 1 row again, plus 2 lines
    }
}

TEST_CASE("foldsChanged owed by a layout survives a throwing visibleLinesChanged handler") {
    Fixture f(numberedLines(100));
    f.te.setFoldRegions({{0, 50}});
    f.te.fold(0);
    f.ctx.update(0);
    bool throwNext = true;
    f.te.onVisibleLinesChanged([&](std::size_t, std::size_t) {
        if (std::exchange(throwNext, false)) throw std::runtime_error("handler");
    });
    // Unfolds (foldsChanged owed) and changes the visible lines in the same layout.
    f.te.setSelection({{10, 0}, {10, 0}});
    CHECK_THROWS_AS(f.ctx.update(0), std::runtime_error);
    CHECK(f.foldsChanged == 1);
    f.ctx.update(0);
    CHECK(f.foldsChanged == 1);
}
