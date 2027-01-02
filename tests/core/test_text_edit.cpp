#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "text_edit_detail.hpp"
#include "text_segment.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/text_document.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widgets.hpp"

// MonoTestFont at the theme's size 14: every code point advances 8.4 and a line is 16.8 high.
// The editor's padding is {8, 6, 8, 6}, so in a 600 x 400 window the text box is
// {8, 6, 584, 388} and row r's top is at 6 + 16.8 r (unscrolled).

namespace {

using wb::Key;
using wb::PointerAction;
using wb::PointerType;
using wb::TextPosition;
using wb::TextSelection;

constexpr float kCell = 8.4f;
constexpr float kLine = 16.8f;
constexpr float kX = 8;
constexpr float kY = 6;

wb::Modifiers ctrl() { return {.ctrl = true}; }
wb::Modifiers shift() { return {.shift = true}; }
wb::Modifiers ctrlShift() { return {.shift = true, .ctrl = true}; }

std::string numberedLines(int n) {
    std::string s;
    for (int i = 0; i < n; ++i) {
        if (i) s += '\n';
        s += "line " + std::to_string(i);
    }
    return s;
}

// A TextEdit filling a Column in a 600 x 400 window.
struct Fixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{600, 400}});
    wb::Column& col = win.root().add<wb::Column>();
    wb::TextEdit& te = col.add<wb::TextEdit>();
    int selectionChanges = 0;

    explicit Fixture(std::string_view text = {}) {
        ctx.setPlatform(&platform);
        ctx.setAppleModifiers(false);  // Ctrl is Primary
        te.setText(text);
        te.layout().stretch = 1;
        te.onSelectionChanged([this] { ++selectionChanges; });
        ctx.update(0);
    }
    void key(Key k, wb::Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
        ctx.update(0);
    }
    void ptr(PointerAction a, wb::Vec2 p, int clicks = 0, wb::Modifiers m = {}, PointerType t = PointerType::Mouse,
             std::uint64_t id = 0) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, t, p, 0, id, clicks, m});
        ctx.update(0);
    }
    void click(wb::Vec2 p, int clicks = 1, wb::Modifiers m = {}) {
        ptr(PointerAction::Down, p, clicks, m);
        ptr(PointerAction::Up, p, 0, m);
    }
    // The window point of a column's stop on an unscrolled row (MonoTestFont: one cell per byte
    // of ASCII text), vertically in the row's middle.
    static wb::Vec2 at(std::size_t line, float column) {
        return {kX + column * kCell, kY + (static_cast<float>(line) + 0.5f) * kLine};
    }
    void focus() {
        te.focus();
        ctx.update(0);
    }
};

// Solid axis-aligned rects of colour c in the draw list (Painter::fillRect's two triangles).
std::vector<wb::Rect> solidRects(const wb::DrawList& dl, wb::Color col) {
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

// Whether any solid vertex has colour c.
bool hasSolidColor(const wb::DrawList& dl, wb::Color col) {
    const std::uint32_t packed = col.packABGR();
    for (const auto& cmd : dl.commands) {
        if (cmd.effect != wb::Effect::Solid) continue;
        for (std::uint32_t i = cmd.indexOffset; i < cmd.indexOffset + cmd.indexCount; ++i)
            if (dl.vertices[dl.indices[i]].color == packed) return true;
    }
    return false;
}

// Vertices of colour c in textured (glyph) commands.
int glyphVertices(const wb::DrawList& dl, wb::Color c) {
    const std::uint32_t packed = c.packABGR();
    int n = 0;
    for (const auto& cmd : dl.commands) {
        if (cmd.effect == wb::Effect::Solid || cmd.effect == wb::Effect::Shadow) continue;
        for (std::uint32_t i = cmd.indexOffset; i < cmd.indexOffset + cmd.indexCount; ++i)
            n += dl.vertices[dl.indices[i]].color == packed ? 1 : 0;
    }
    return n;
}

// The caret's quad, if the editor paints one (a foreground rect at most 1 px wide).
std::optional<wb::Rect> caretQuad(Fixture& f) {
    for (const wb::Rect& r : solidRects(f.ctx.paintWindow(f.win), f.te.style().foreground))
        if (r.w <= 1.01f) return r;
    return std::nullopt;
}

TextSelection caretAt(std::size_t line, std::size_t column) { return {{line, column}, {line, column}}; }

}  // namespace

TEST_CASE("TextEdit measures three lines and 240 units plus padding") {
    Fixture f("a\nb\nc\nd\ne");
    CHECK(f.te.measure({600, 400}).w == doctest::Approx(240 + 16));
    CHECK(f.te.measure({600, 400}).h == doctest::Approx(3 * kLine + 12));
    f.te.setHeightInLines(1, 0);
    CHECK(f.te.measure({600, 400}).h == doctest::Approx(5 * kLine + 12));
    f.te.setText("one");
    CHECK(f.te.measure({600, 400}).h == doctest::Approx(1 * kLine + 12));
    CHECK(f.te.typeName() == "TextEdit");
    CHECK(f.te.role() == wb::Role::TextEdit);
    CHECK(f.te.focusable());
    CHECK(f.te.lineHeight() == doctest::Approx(kLine));
    f.ptr(PointerAction::Move, Fixture::at(0, 1));
    CHECK(f.platform.cursor == wb::PlatformBackend::Cursor::IBeam);
}

TEST_CASE("only the visible rows are laid out") {
    Fixture f(numberedLines(10000));
    CHECK(f.te.document().lineCount() == 10000);
    CHECK(f.te.stats().linesLaidOut > 0);
    CHECK(f.te.stats().linesLaidOut <= static_cast<std::uint64_t>(400 / kLine + 2));
    CHECK(f.te.contentSize().h == doctest::Approx(10000 * kLine + 12));
    f.ctx.paintWindow(f.win);
    f.te.resetStats();
    f.te.setScrollOffset({0, 388});
    f.ctx.update(0);
    f.ctx.paintWindow(f.win);
    CHECK(f.te.scrollOffset().y == doctest::Approx(388));
    CHECK(f.te.stats().linesLaidOut <= static_cast<std::uint64_t>(400 / kLine + 2));
    CHECK(f.te.stats().segmentsShaped <= static_cast<std::uint64_t>(400 / kLine + 2));
}

TEST_CASE("a click puts the caret at the nearest stop of the row") {
    Fixture f("line zero\nline one\nline two");
    f.click(Fixture::at(1, 2.6f));
    CHECK(f.te.hasFocus());
    CHECK(f.te.caret() == TextPosition{1, 3});
    CHECK(f.te.selections().size() == 1);
    CHECK(f.selectionChanges == 1);
    // Past the end of a row: its last stop. Below the last row: the last row.
    f.click({kX + 40 * kCell, Fixture::at(0, 0).y});
    CHECK(f.te.caret() == TextPosition{0, 9});
    f.click({kX + 2 * kCell, 300});
    CHECK(f.te.caret() == TextPosition{2, 2});
    // Shift+press extends.
    f.click(Fixture::at(0, 1), 1, shift());
    CHECK(f.te.selections()[0] == TextSelection{{2, 2}, {0, 1}});
}

TEST_CASE("dragging selects and auto-scrolls past the edge") {
    Fixture f(numberedLines(100));
    f.ptr(PointerAction::Down, Fixture::at(0, 1), 1);
    f.ptr(PointerAction::Move, Fixture::at(2, 3));
    CHECK(f.te.selections()[0] == TextSelection{{0, 1}, {2, 3}});
    // Below the text box, near the window's bottom edge: the caret goes to the last visible row
    // and the view scrolls on a timer.
    f.ptr(PointerAction::Move, {kX + 3 * kCell, 396});
    CHECK(f.te.caret().line == 23);
    CHECK(f.te.scrollOffset().y == doctest::Approx(0));
    REQUIRE(f.ctx.timeUntilNextTimer());
    for (int i = 0; i < 4; ++i) f.ctx.update(0.05);
    CHECK(f.te.scrollOffset().y > 50);
    CHECK(f.te.caret().line > 25);
    CHECK(f.te.selections()[0].anchor == TextPosition{0, 1});
    const auto last = f.te.caret();
    f.ptr(PointerAction::Up, {kX + 3 * kCell, 396});
    const float off = f.te.scrollOffset().y;
    for (int i = 0; i < 4; ++i) f.ctx.update(0.05);
    CHECK(f.te.scrollOffset().y == doctest::Approx(off));  // the drag ended: no more scrolling
    CHECK(f.te.caret() == last);
}

TEST_CASE("double click selects a word and triple click a line") {
    Fixture f("hello world foo\nnext");
    f.click(Fixture::at(0, 7));
    f.click(Fixture::at(0, 7), 2);
    CHECK(f.te.selections()[0].range() == wb::TextRange{{0, 6}, {0, 11}});
    CHECK(f.te.selectedText() == "world");
    f.click(Fixture::at(0, 7), 3);
    CHECK(f.te.selections()[0].range() == wb::TextRange{{0, 0}, {1, 0}});
    CHECK(f.te.selectedText() == "hello world foo\n");
    // The last line has no line break: the selection ends at the document's end.
    f.click(Fixture::at(1, 1), 3);
    CHECK(f.te.selectedText() == "next");
}

TEST_CASE("Up and Down keep the sticky x across short lines") {
    Fixture f("abcdef\nab\nabcdef");
    f.focus();
    f.te.setSelection(caretAt(0, 5));
    f.key(Key::Down);
    CHECK(f.te.caret() == TextPosition{1, 2});
    f.key(Key::Down);
    CHECK(f.te.caret() == TextPosition{2, 5});
    f.key(Key::Up);
    f.key(Key::Up);
    CHECK(f.te.caret() == TextPosition{0, 5});
    // Up on the first row goes to its start, Down on the last to its end.
    f.key(Key::Up);
    CHECK(f.te.caret() == TextPosition{0, 0});
    f.te.setSelection(caretAt(2, 1));
    f.key(Key::Down, shift());
    CHECK(f.te.selections()[0] == TextSelection{{2, 1}, {2, 6}});
}

TEST_CASE("Home goes to the first non-blank and then column zero") {
    Fixture f("    indented\nx");
    f.focus();
    f.te.setSelection(caretAt(0, 12));
    f.key(Key::Home);
    CHECK(f.te.caret() == TextPosition{0, 4});
    f.key(Key::Home);
    CHECK(f.te.caret() == TextPosition{0, 0});
    f.key(Key::Home);
    CHECK(f.te.caret() == TextPosition{0, 4});
    f.key(Key::End, shift());
    CHECK(f.te.selections()[0] == TextSelection{{0, 4}, {0, 12}});
    f.key(Key::End, ctrl());
    CHECK(f.te.caret() == TextPosition{1, 1});
    f.key(Key::Home, ctrl());
    CHECK(f.te.caret() == TextPosition{0, 0});
}

TEST_CASE("PageDown moves by the visible rows minus one and reveals the caret") {
    Fixture f(numberedLines(100));
    f.focus();
    // The text box holds floor(388 / 16.8) = 23 whole rows: a page moves 22.
    f.key(Key::PageDown);
    CHECK(f.te.caret() == TextPosition{22, 0});
    CHECK(f.te.scrollOffset().y == doctest::Approx(0));
    f.key(Key::PageDown);
    CHECK(f.te.caret() == TextPosition{44, 0});
    const auto r = f.te.rectAt(f.te.caret());
    REQUIRE(r);
    const wb::Rect b = f.te.bounds();
    CHECK(r->y >= b.y + kY - 0.01f);
    CHECK(r->y + r->h <= b.y + b.h - kY + 0.01f);
    f.key(Key::PageUp, shift());
    CHECK(f.te.selections()[0] == TextSelection{{44, 0}, {22, 0}});
    // At the maximum offset the last row is entirely above the bottom padding.
    f.key(Key::End, ctrl());
    CHECK(f.te.caret() == TextPosition{99, 7});
    const auto last = f.te.rectAt(f.te.caret());
    REQUIRE(last);
    CHECK(last->y + last->h <= b.y + b.h - kY + 0.01f);
    CHECK(f.te.scrollOffset().y == doctest::Approx(f.te.contentSize().h - b.h));
}

TEST_CASE("Primary+arrows move by words and Shift extends the selection") {
    Fixture f("alpha beta.gamma\nnext");
    f.focus();
    f.te.setSelection(caretAt(0, 0));
    f.key(Key::Right, ctrl());
    CHECK(f.te.caret() == TextPosition{0, 5});
    f.key(Key::Right, ctrl());
    CHECK(f.te.caret() == TextPosition{0, 10});
    f.key(Key::Left, ctrlShift());
    CHECK(f.te.selections()[0] == TextSelection{{0, 10}, {0, 6}});
    // Cmd (super) is a Primary too; Ctrl+Alt (AltGr) is not.
    f.te.setSelection(caretAt(1, 0));
    f.key(Key::Left, {.super = true});
    CHECK(f.te.caret() == TextPosition{0, 16});
    f.key(Key::Left, {.ctrl = true, .alt = true});
    CHECK(f.te.caret() == TextPosition{0, 15});
    // Without Shift, Left and Right collapse a selection to its start and end.
    f.te.setSelection({{0, 2}, {0, 4}});
    f.key(Key::Left);
    CHECK(f.te.caret() == TextPosition{0, 2});
    f.te.setSelection({{0, 2}, {0, 4}});
    f.key(Key::Right);
    CHECK(f.te.caret() == TextPosition{0, 4});
    // Left and Right cross line ends.
    f.te.setSelection(caretAt(0, 16));
    f.key(Key::Right);
    CHECK(f.te.caret() == TextPosition{1, 0});
    f.key(Key::Left);
    CHECK(f.te.caret() == TextPosition{0, 16});
    // Primary+A selects all; one selectionChanged per event, none from setSelection.
    const int before = f.selectionChanges;
    f.key(Key::A, ctrl());
    CHECK(f.te.selections()[0] == TextSelection{{0, 0}, {1, 4}});
    CHECK(f.selectionChanges == before + 1);
}

TEST_CASE("copy puts the selection on the clipboard and an empty selection copies its line") {
    Fixture f("abc\nline one\nlast");
    f.focus();
    f.te.setSelection({{0, 1}, {0, 3}});
    f.key(Key::C, ctrl());
    CHECK(f.platform.clipboard == "bc");
    f.te.setSelection(caretAt(1, 2));
    f.key(Key::C, ctrl());
    CHECK(f.platform.clipboard == "line one\n");
    f.te.setSelection(caretAt(2, 0));
    f.te.copy();
    CHECK(f.platform.clipboard == "last\n");
    f.te.setSelection({{0, 2}, {1, 4}});
    CHECK(f.te.selectedText() == "c\nline");
    // Alt alone with C is not consumed and copies nothing.
    f.platform.clipboard.clear();
    f.key(Key::C, {.alt = true});
    CHECK(f.platform.clipboard.empty());
}

TEST_CASE("control characters keep their bytes and draw nothing") {
    Fixture f("a\x01" "b");
    CHECK(f.te.text() == "a\x01" "b");
    f.focus();
    f.te.setSelection(caretAt(0, 0));
    f.key(Key::Right);
    CHECK(f.te.caret() == TextPosition{0, 1});
    f.key(Key::Right);
    CHECK(f.te.caret() == TextPosition{0, 2});
    f.key(Key::Right);
    CHECK(f.te.caret() == TextPosition{0, 3});
    // The control character has no advance: the stops at 1 and 2 share their x.
    const auto r1 = f.te.rectAt({0, 1}), r2 = f.te.rectAt({0, 2});
    REQUIRE(r1);
    REQUIRE(r2);
    CHECK(r1->x == doctest::Approx(kX + kCell));
    CHECK(r2->x == doctest::Approx(kX + kCell));
    // Two glyph quads (6 indices each): a and b.
    CHECK(glyphVertices(f.ctx.paintWindow(f.win), f.te.style().foreground) == 2 * 6);
}

TEST_CASE("rectAt answers visible positions and nullopt for scrolled-out rows") {
    std::string text;
    for (int i = 0; i < 100; ++i) text += i ? "\nabc" : "abc";
    Fixture f(text);
    auto r = f.te.rectAt({1, 1});
    REQUIRE(r);
    CHECK(r->x == doctest::Approx(kX + kCell));
    CHECK(r->y == doctest::Approx(kY + kLine));
    CHECK(r->w == doctest::Approx(kCell));
    CHECK(r->h == doctest::Approx(kLine));
    // A line's end: a caret-wide box.
    r = f.te.rectAt({1, 3});
    REQUIRE(r);
    CHECK(r->x == doctest::Approx(kX + 3 * kCell));
    CHECK(r->w == doctest::Approx(wb::TextEdit::kCaretWidth));
    CHECK_FALSE(f.te.rectAt({50, 0}));
    f.te.setScrollOffset({0, 50 * kLine});
    f.ctx.update(0);
    r = f.te.rectAt({50, 0});
    REQUIRE(r);
    CHECK(r->y == doctest::Approx(kY).epsilon(1e-4));
    CHECK_FALSE(f.te.rectAt({0, 0}));
    CHECK(f.te.positionAt({kX + 1.2f * kCell, kY + 2.5f * kLine}) == TextPosition{52, 1});
}

TEST_CASE("the placeholder shows while the document is empty") {
    Fixture f;
    f.te.setPlaceholder("Type here");
    f.ctx.update(0);
    const wb::Color muted = f.te.theme().tokens().palette.textMuted;
    CHECK(glyphVertices(f.ctx.paintWindow(f.win), muted) == 8 * 6);  // no quad for the space
    f.focus();
    CHECK(glyphVertices(f.ctx.paintWindow(f.win), muted) == 8 * 6);  // still empty while focused
    f.te.setText("x");
    f.ctx.update(0);
    CHECK(glyphVertices(f.ctx.paintWindow(f.win), muted) == 0);
    CHECK(glyphVertices(f.ctx.paintWindow(f.win), f.te.style().foreground) == 6);
}

TEST_CASE("the caret blinks while focused and the timer stops on blur and destruction") {
    Fixture f("ab");
    auto& other = f.col.add<wb::Button>("other");
    f.ctx.update(0);
    CHECK_FALSE(caretQuad(f));  // not focused: no caret
    CHECK_FALSE(f.ctx.timeUntilNextTimer());
    f.click(Fixture::at(0, 1));
    CHECK(caretQuad(f));
    CHECK(*f.ctx.timeUntilNextTimer() == doctest::Approx(wb::TextEdit::kCaretBlinkSeconds));
    f.ctx.update(0.53);
    CHECK_FALSE(caretQuad(f));
    f.ctx.update(0.53);
    CHECK(caretQuad(f));
    f.ctx.update(0.53);
    CHECK_FALSE(caretQuad(f));
    f.key(Key::Left);  // a caret move shows it again
    CHECK(caretQuad(f));
    CHECK(*f.ctx.timeUntilNextTimer() == doctest::Approx(0.53));
    other.focus();
    CHECK_FALSE(caretQuad(f));
    CHECK_FALSE(f.ctx.timeUntilNextTimer());
    f.te.focus();
    REQUIRE(f.ctx.timeUntilNextTimer());
    f.te.remove();
    CHECK_FALSE(f.ctx.timeUntilNextTimer());
    f.ctx.update(1);  // a stale timer would run on the freed editor (ASan)
    f.ctx.update(1);
}

TEST_CASE("setDocument during a selection drag ends the drag") {
    Fixture f("one\ntwo\nthree");
    f.ptr(PointerAction::Down, Fixture::at(0, 1), 1);
    f.ptr(PointerAction::Move, Fixture::at(2, 2));
    REQUIRE_FALSE(f.te.selections()[0].empty());
    f.te.setDocument(std::make_shared<wb::TextDocument>("new\ntext\nhere"));
    f.ctx.update(0);
    CHECK(f.te.text() == "new\ntext\nhere");
    CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(0, 0)});
    f.ptr(PointerAction::Move, Fixture::at(1, 2));
    CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(0, 0)});
    f.ptr(PointerAction::Up, Fixture::at(1, 2));
    // A null document is a new empty one.
    f.te.setDocument(nullptr);
    CHECK(f.te.text().empty());
}

TEST_CASE("setText during a selection drag ends the drag") {
    Fixture f("one\ntwo\nthree");
    f.ptr(PointerAction::Down, Fixture::at(0, 1), 1);
    f.ptr(PointerAction::Move, Fixture::at(2, 2));
    REQUIRE_FALSE(f.te.selections()[0].empty());
    f.te.setText("other\ntext");
    f.ctx.update(0);
    CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(0, 0)});
    f.ptr(PointerAction::Move, Fixture::at(1, 2));
    CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(0, 0)});
    f.ptr(PointerAction::Up, Fixture::at(1, 2));
}

TEST_CASE("a shared document shows the same text in two views") {
    Fixture f("one\ntwo");
    auto& te2 = f.col.add<wb::TextEdit>();
    te2.layout().stretch = 1;
    te2.setDocument(f.te.sharedDocument());
    f.ctx.update(0);
    CHECK(te2.text() == "one\ntwo");
    CHECK(&te2.document() == &f.te.document());
    f.te.setText("x\nyz");
    CHECK(te2.text() == "x\nyz");
    // Code inserting at a caret leaves it before the text; text before it moves it.
    te2.setSelection(caretAt(1, 1));
    f.te.setSelection({{1, 0}, {1, 2}});
    f.te.document().replace({{1, 1}, {1, 1}}, "AB");
    CHECK(te2.caret() == TextPosition{1, 1});
    CHECK(f.te.selections()[0] == TextSelection{{1, 0}, {1, 4}});
    f.te.document().replace({{0, 0}, {0, 0}}, "new\n");
    CHECK(te2.caret() == TextPosition{2, 1});
    CHECK(f.te.selections()[0] == TextSelection{{2, 0}, {2, 4}});
    // A removed range holding the caret moves it to the range's start.
    f.te.document().replace({{1, 0}, {2, 3}}, "");
    CHECK(te2.caret() == TextPosition{1, 0});
    f.ctx.update(0);
    const auto dl = f.ctx.paintWindow(f.win);
    // "new" and "z" in each view.
    CHECK(glyphVertices(dl, f.te.style().foreground) == 2 * 4 * 6);
}

TEST_CASE("the theme parts colour the selection and the current line") {
    std::string text = "abc";
    for (int i = 0; i < 60; ++i) text += "\nmore";
    Fixture f(text);
    const auto& p = f.te.theme().tokens().palette;
    wb::Color selection = p.primary;
    selection.a = 0x66;
    wb::Color currentLine = p.text;
    currentLine.a = 0x0F;
    wb::Color thumb = p.textMuted;
    thumb.a = 0x80;
    f.focus();
    f.te.setSelection(caretAt(0, 1));
    f.ctx.update(0);
    auto dl = f.ctx.paintWindow(f.win);
    const auto cur = solidRects(dl, currentLine);
    REQUIRE(cur.size() == 1);
    CHECK(cur[0].x == doctest::Approx(kX));
    CHECK(cur[0].y == doctest::Approx(kY));
    CHECK(cur[0].w == doctest::Approx(600 - 2 * kX));
    CHECK(cur[0].h == doctest::Approx(kLine));
    CHECK(hasSolidColor(dl, thumb));  // the content overflows: the scrollbar's thumb
    f.te.setSelection({{0, 0}, {0, 2}});
    f.ctx.update(0);
    dl = f.ctx.paintWindow(f.win);
    const auto sel = solidRects(dl, selection);
    REQUIRE(sel.size() == 1);
    CHECK(sel[0].x == doctest::Approx(kX));
    CHECK(sel[0].w == doctest::Approx(2 * kCell));
    CHECK(solidRects(dl, currentLine).empty());  // only for an empty selection
    // A selected line break shows as one space advance past the line's end.
    f.te.setSelection({{0, 1}, {1, 2}});
    f.ctx.update(0);
    dl = f.ctx.paintWindow(f.win);
    const auto two = solidRects(dl, selection);
    REQUIRE(two.size() == 2);
    CHECK(two[0].x == doctest::Approx(kX + kCell));
    CHECK(two[0].w == doctest::Approx(3 * kCell));
    CHECK(two[1].x == doctest::Approx(kX));
    CHECK(two[1].w == doctest::Approx(2 * kCell));
    // Custom part rules.
    auto th = std::make_shared<wb::Theme>(*wb::themes::dark());
    const wb::Color kSel{10, 200, 30, 255}, kLineBg{200, 20, 120, 255};
    th->rule({"TextEdit", "", {}, "selection"}, {.background = kSel});
    th->rule({"TextEdit", "", {}, "current-line"}, {.background = kLineBg});
    f.ctx.setTheme(th);
    f.te.setSelection({{0, 0}, {0, 2}});
    f.ctx.update(0);
    CHECK(solidRects(f.ctx.paintWindow(f.win), kSel).size() == 1);
    f.te.setSelection(caretAt(0, 0));
    f.ctx.update(0);
    CHECK(solidRects(f.ctx.paintWindow(f.win), kLineBg).size() == 1);
}

TEST_CASE("tabs advance to the tab width from the row start") {
    Fixture f("a\tb\n\tc");
    CHECK(f.te.tabWidth() == 4);
    auto r = f.te.rectAt({0, 2});
    REQUIRE(r);
    CHECK(r->x == doctest::Approx(kX + 4 * kCell));
    r = f.te.rectAt({1, 1});
    REQUIRE(r);
    CHECK(r->x == doctest::Approx(kX + 4 * kCell));
    f.te.setTabWidth(2);
    f.ctx.update(0);
    r = f.te.rectAt({0, 2});
    REQUIRE(r);
    CHECK(r->x == doctest::Approx(kX + 2 * kCell));
    // The tab is one caret stop, and nothing is drawn for it.
    r = f.te.rectAt({0, 1});
    REQUIRE(r);
    CHECK(r->w == doctest::Approx(kCell));
    CHECK(glyphVertices(f.ctx.paintWindow(f.win), f.te.style().foreground) == 3 * 6);
    f.te.setTabWidth(0);
    CHECK(f.te.tabWidth() == 1);
    f.te.setTabWidth(17);
    CHECK(f.te.tabWidth() == 16);
}

namespace {
// A MonoTestFont whose atlas generation the test bumps.
struct BumpFont : wb::MonoTestFont {
    std::uint64_t generation = 0;
    std::uint64_t atlasGeneration() const override { return generation; }
};
}  // namespace

TEST_CASE("an atlas eviction re-shapes the painted segments and measures nothing") {
    wb::Context ctx;
    auto font = std::make_unique<BumpFont>();
    BumpFont* bump = font.get();
    ctx.setFontProvider(std::move(font));
    auto& win = ctx.createWindow({.size{600, 400}});
    auto& te = win.root().add<wb::TextEdit>(numberedLines(5));
    ctx.update(0);
    ctx.paintWindow(win);
    CHECK(te.stats().segmentsShaped == 5);
    te.resetStats();
    ctx.paintWindow(win);
    CHECK(te.stats().segmentsShaped == 0);
    bump->generation = 7;
    ctx.paintWindow(win);
    CHECK(te.stats().segmentsShaped == 5);
    CHECK(te.stats().chunksMeasured == 0);
    CHECK(te.stats().linesLaidOut == 0);
}

TEST_CASE("an edit in a long line measures only the chunks it changed") {
    std::string line;
    while (line.size() < 5000) line += line.size() % 60 == 59 ? ' ' : 'a';
    Fixture f(line);
    // Three chunks of at most 2048 bytes, all measured (the line's width needs them).
    CHECK(f.te.stats().chunksMeasured == 3);
    f.ctx.paintWindow(f.win);
    CHECK(f.te.stats().segmentsShaped == 1);  // only the first chunk is in view
    f.te.resetStats();
    f.te.document().replace({{0, 5000}, {0, 5000}}, "b");
    f.ctx.update(0);
    f.ctx.paintWindow(f.win);
    CHECK(f.te.stats().linesLaidOut == 1);
    CHECK(f.te.stats().chunksMeasured == 1);
    CHECK(f.te.stats().segmentsShaped == 0);
    // An insertion at the start shifts every chunk by a byte: the later chunks keep their bytes.
    f.te.resetStats();
    f.te.document().replace({{0, 0}, {0, 0}}, "c");
    f.ctx.update(0);
    f.ctx.paintWindow(f.win);
    CHECK(f.te.stats().chunksMeasured == 1);
    CHECK(f.te.stats().segmentsShaped == 1);
    CHECK(f.te.contentSize().w == doctest::Approx(5002 * kCell + 1 + 16).epsilon(1e-4));
}

TEST_CASE("RowMap counts rows per line and finds the line at a row") {
    wb::detail::RowMap m;
    m.reset(5, 1);
    CHECK(m.totalRows() == 5);
    m.setRows(2, 3);
    CHECK(m.totalRows() == 7);
    CHECK(m.rows(2) == 3);
    CHECK(m.firstRow(3) == 5);
    CHECK(m.lineAtRow(3) == std::pair<std::size_t, std::size_t>{2, 1});
    CHECK(m.lineAtRow(5) == std::pair<std::size_t, std::size_t>{3, 0});
    m.setRows(1, 0);  // hidden
    CHECK(m.lineAtRow(1) == std::pair<std::size_t, std::size_t>{2, 0});
    m.insertLines(0, 2, 2);  // rows: 2 2 1 0 3 1 1
    CHECK(m.lineCount() == 7);
    CHECK(m.totalRows() == 10);
    CHECK(m.firstRow(4) == 5);
    m.eraseLines(1, 3);  // rows: 2 3 1 1
    CHECK(m.totalRows() == 7);
    CHECK(m.lineAtRow(2) == std::pair<std::size_t, std::size_t>{1, 0});
    CHECK(m.lineAtRow(100) == std::pair<std::size_t, std::size_t>{3, 0});  // clamped to the last row
}

TEST_CASE("RowMap and GapVector match a plain vector under appends and front erases") {
    // Mostly a capped log's edits (append at the end, erase near the front), with row changes,
    // inserts and erases anywhere mixed in, each followed by queries (the sums kept in sync).
    std::mt19937 rng(0x2e1f);
    for (int round = 0; round < 20; ++round) {
        wb::detail::RowMap m;
        wb::detail::GapVector<std::uint32_t> g;
        std::vector<std::uint32_t> ref(50 + rng() % 200, 1);
        m.reset(ref.size(), 1);
        g.assign(ref.size(), 1);
        for (int op = 0; op < 400; ++op) {
            const std::uint32_t kind = rng() % 10, v = rng() % 4;
            if (kind < 3) {
                const std::size_t n = 1 + rng() % 5;
                m.insertLines(ref.size(), n, v);
                g.insert(g.size(), n, v);
                ref.insert(ref.end(), n, v);
            } else if (kind < 6 && ref.size() > 12) {
                const std::size_t at = rng() % 3, n = 1 + rng() % 4;
                m.eraseLines(at, n);
                g.erase(at, n);
                ref.erase(ref.begin() + static_cast<std::ptrdiff_t>(at), ref.begin() + static_cast<std::ptrdiff_t>(at + n));
            } else if (kind < 8 && !ref.empty()) {
                const std::size_t at = rng() % ref.size();
                m.setRows(at, v);
                g[at] = v;
                ref[at] = v;
            } else if (kind == 8) {
                const std::size_t at = rng() % (ref.size() + 1), n = 1 + rng() % 3;
                m.insertLines(at, n, v);
                g.insert(at, n, v);
                ref.insert(ref.begin() + static_cast<std::ptrdiff_t>(at), n, v);
            } else if (ref.size() > 12) {
                const std::size_t at = rng() % (ref.size() - 4), n = 1 + rng() % 3;
                m.eraseLines(at, n);
                g.erase(at, n);
                ref.erase(ref.begin() + static_cast<std::ptrdiff_t>(at), ref.begin() + static_cast<std::ptrdiff_t>(at + n));
            }
            REQUIRE(m.lineCount() == ref.size());
            REQUIRE(g.size() == ref.size());
            std::size_t sum = 0;
            for (std::size_t i = 0; i < ref.size(); ++i) {
                CAPTURE(round);
                CAPTURE(op);
                CAPTURE(i);
                REQUIRE(g[i] == ref[i]);
                REQUIRE(m.rows(i) == ref[i]);
                REQUIRE(m.firstRow(i) == sum);
                for (std::uint32_t r = 0; r < ref[i]; ++r)
                    REQUIRE(m.lineAtRow(sum + r) == std::pair<std::size_t, std::size_t>{i, r});
                sum += ref[i];
            }
            REQUIRE(m.totalRows() == sum);
        }
    }
}

TEST_CASE("word classes: blanks, words and punctuation") {
    CHECK(wb::detail::charClass(U' ') == 0);
    CHECK(wb::detail::charClass(U'x') == 1);
    CHECK(wb::detail::charClass(U'.') == 2);
}

namespace {
std::string repeat(std::string_view s, std::size_t n) {
    std::string out;
    for (std::size_t i = 0; i < n; ++i) out += s;
    return out;
}
}  // namespace

TEST_CASE("a full chunk is never cut inside a cluster") {
    using wb::detail::chunkEnd;
    constexpr std::size_t kMax = wb::TextEdit::kChunkBytes;
    // A tab is a chunk of its own; a short rest ends at the line's end or the next tab.
    CHECK(chunkEnd("\tab", 0, kMax) == 1);
    CHECK(chunkEnd("ab\tc", 0, kMax) == 2);
    CHECK(chunkEnd("abc", 0, kMax) == 3);
    // After the last space in the final 256 bytes.
    std::string s = repeat("a", 1900) + " " + repeat("b", 400);
    CHECK(chunkEnd(s, 0, kMax) == 1901);
    // No space: before the last ASCII byte, so e + U+0301 stays together.
    s = repeat("a", 2047) + "e\xCC\x81z";
    CHECK(chunkEnd(s, 0, kMax) == 2047);
    // No ASCII either: back off over combining marks to their base.
    s = repeat("\xC3\xA9", 1023) + repeat("\xCC\x81", 10);
    CHECK(chunkEnd(s, 0, kMax) == 2044);
    // ... over a ZWJ to the emoji before it,
    s = repeat("\xC3\xA9", 1022) + "\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9";
    CHECK(chunkEnd(s, 0, kMax) == 2044);
    // ... and never right after a ZWJ.
    s = repeat("\xC3\xA9", 1019) + "\xE4\xB8\x80" "\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9";
    CHECK(chunkEnd(s, 0, kMax) == 2041);
    // Plain non-ASCII text: at the limit's code-point boundary.
    s = repeat("\xC3\xA9", 1100);
    CHECK(chunkEnd(s, 0, kMax) == 2048);
    s = "x" + repeat("\xC3\xA9", 1100);
    CHECK(chunkEnd(s, 1, kMax) == 2049);
}

TEST_CASE("rectAt for an off-screen row lays nothing out") {
    Fixture f(numberedLines(1000));
    f.te.resetStats();
    CHECK_FALSE(f.te.rectAt({700, 2}));
    CHECK(f.te.stats().linesLaidOut == 0);
    CHECK(f.te.stats().chunksMeasured == 0);
}

TEST_CASE("an edit off-screen lays out, measures and shapes nothing") {
    Fixture f(numberedLines(10000));
    f.ctx.paintWindow(f.win);
    f.te.resetStats();
    f.te.document().replace({{9000, 0}, {9000, 4}}, "LINE\nmore");
    f.te.document().replace({{5000, 0}, {5002, 0}}, "");
    f.ctx.update(0);
    f.ctx.paintWindow(f.win);
    CHECK(f.te.stats().linesLaidOut == 0);
    CHECK(f.te.stats().chunksMeasured == 0);
    CHECK(f.te.stats().segmentsShaped == 0);
}

TEST_CASE("dragging after a double click extends by words and after a triple click by lines") {
    Fixture f("hello world foo bar\nline one\nline two\nline three");
    f.click(Fixture::at(0, 7));
    f.ptr(PointerAction::Down, Fixture::at(0, 7), 2);
    CHECK(f.te.selections()[0] == TextSelection{{0, 6}, {0, 11}});
    f.ptr(PointerAction::Move, Fixture::at(0, 13));
    CHECK(f.te.selections()[0] == TextSelection{{0, 6}, {0, 15}});
    f.ptr(PointerAction::Move, Fixture::at(0, 1));
    CHECK(f.te.selections()[0] == TextSelection{{0, 11}, {0, 0}});
    f.ptr(PointerAction::Up, Fixture::at(0, 1));
    f.ptr(PointerAction::Down, Fixture::at(1, 2), 3);
    CHECK(f.te.selections()[0] == TextSelection{{1, 0}, {2, 0}});
    f.ptr(PointerAction::Move, Fixture::at(2, 3));
    CHECK(f.te.selections()[0] == TextSelection{{1, 0}, {3, 0}});
    f.ptr(PointerAction::Move, Fixture::at(3, 3));  // the last line: to the document's end
    CHECK(f.te.selections()[0] == TextSelection{{1, 0}, {3, 10}});
    f.ptr(PointerAction::Move, Fixture::at(0, 3));
    CHECK(f.te.selections()[0] == TextSelection{{2, 0}, {0, 0}});
    f.ptr(PointerAction::Up, Fixture::at(0, 3));
}

TEST_CASE("every row's background is painted before any glyph") {
    Fixture f("abc\ndef\nghi");
    const auto& p = f.te.theme().tokens().palette;
    wb::Color selection = p.primary;
    selection.a = 0x66;
    f.focus();
    f.te.setSelection({{0, 1}, {2, 2}});
    f.ctx.update(0);
    const auto dl = f.ctx.paintWindow(f.win);
    const std::uint32_t sel = selection.packABGR(), fg = f.te.style().foreground.packABGR();
    std::size_t lastFill = 0, firstGlyph = SIZE_MAX, glyphs = 0, fills = 0;
    std::size_t at = 0;
    for (const auto& cmd : dl.commands) {
        for (std::uint32_t i = cmd.indexOffset; i < cmd.indexOffset + cmd.indexCount; ++i, ++at) {
            const std::uint32_t c = dl.vertices[dl.indices[i]].color;
            if (cmd.effect == wb::Effect::Solid && c == sel) {
                lastFill = at;
                ++fills;
            } else if (cmd.effect != wb::Effect::Solid && cmd.effect != wb::Effect::Shadow && c == fg) {
                firstGlyph = std::min(firstGlyph, at);
                ++glyphs;
            }
        }
    }
    REQUIRE(fills == 3 * 6);
    REQUIRE(glyphs == 9 * 6);
    CHECK(lastFill < firstGlyph);
}

TEST_CASE("word movement on a long line reads a bounded window of it") {
    std::string line;
    while (line.size() < 1'000'000) line += line.size() % 60 == 59 ? ' ' : 'a';
    Fixture f(line);
    f.focus();
    f.te.setSelection(caretAt(0, 500'000));
    f.ctx.update(0);
    f.ctx.paintWindow(f.win);
    f.te.resetStats();
    f.key(Key::Right, ctrl());
    CHECK(f.te.caret().column > 500'000);
    f.key(Key::Left, ctrl());
    f.key(Key::Left, ctrl());
    f.key(Key::Home);
    f.ptr(PointerAction::Down, Fixture::at(0, 3), 2);
    f.ptr(PointerAction::Up, Fixture::at(0, 3));
    CHECK(f.te.stats().textBytesRead > 0);
    CHECK(f.te.stats().textBytesRead <= 6 * 8192);
}

namespace {
// A container that records the keys bubbling to it and consumes none.
struct KeySink : wb::Column {
    std::vector<wb::KeyEvent> keys;
    bool handleEvent(const wb::Event& e) override {
        if (auto* k = std::get_if<wb::KeyEvent>(&e); k && k->down) keys.push_back(*k);
        return false;
    }
};
}  // namespace

TEST_CASE("Space with Ctrl, Cmd or Alt is not consumed") {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    ctx.setPlatform(&platform);
    ctx.setAppleModifiers(false);  // Ctrl is Primary
    auto& win = ctx.createWindow({.size{600, 400}});
    auto& sink = win.root().add<KeySink>();
    auto& te = sink.add<wb::TextEdit>("abc");
    ctx.update(0);
    te.focus();
    for (wb::Modifiers m : {wb::Modifiers{}, wb::Modifiers{.shift = true}, wb::Modifiers{.ctrl = true},
                            wb::Modifiers{.super = true}, wb::Modifiers{.alt = true},
                            wb::Modifiers{.shift = true, .ctrl = true}}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{Key::Space, true, false, m});
        ctx.update(0);
    }
    REQUIRE(sink.keys.size() == 4);
    CHECK(sink.keys[0].mods.ctrl);
    CHECK(sink.keys[1].mods.super);
    CHECK(sink.keys[2].mods.alt);
    CHECK((sink.keys[3].mods.ctrl && sink.keys[3].mods.shift));
}

// ---- the phone keyboard's options --------------------------------------------------------------

TEST_CASE("TextEdit's keyboard options start at the defaults and follow their setters") {
    wb::TextEdit te;
    CHECK(te.textInputOptions() == wb::TextInputOptions{});
    CHECK(te.inputKind() == wb::TextInputKind::Text);
    CHECK(te.capitalization() == wb::Capitalization::Default);
    CHECK(te.autocorrect());
    CHECK(te.returnKey() == wb::ReturnKey::Default);
    CHECK_FALSE(te.enterSubmits());
    te.setInputKind(wb::TextInputKind::Search)
        .setCapitalization(wb::Capitalization::Words)
        .setAutocorrect(false)
        .setReturnKey(wb::ReturnKey::Send);
    const wb::TextInputOptions want{.kind = wb::TextInputKind::Search,
                                    .autocorrect = false,
                                    .capitalization = wb::Capitalization::Words,
                                    .returnKey = wb::ReturnKey::Send};
    CHECK(te.textInputOptions() == want);
    CHECK(te.inputKind() == wb::TextInputKind::Search);
    CHECK(te.capitalization() == wb::Capitalization::Words);
    CHECK_FALSE(te.autocorrect());
    CHECK(te.returnKey() == wb::ReturnKey::Send);
    // There is no password mode: that kind is ignored, and the one before stays.
    te.setInputKind(wb::TextInputKind::Password);
    CHECK(te.textInputOptions() == want);
    CHECK(te.inputKind() == wb::TextInputKind::Search);
    // Enter's own setting changes no option.
    te.setEnterSubmits(true);
    CHECK(te.enterSubmits());
    CHECK(te.textInputOptions() == want);
}
