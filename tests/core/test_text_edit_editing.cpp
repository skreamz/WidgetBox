#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/text_document.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widgets.hpp"

// MonoTestFont at the theme's size 14: every code point advances 8.4 and a line is 16.8 high.
// The editor's padding is {8, 6, 8, 6}, so in a 600 x 400 window the text box starts at {8, 6}.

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

std::string numberedLines(int n, int from = 0) {
    std::string s;
    for (int i = from; i < from + n; ++i) {
        if (i > from) s += '\n';
        s += "line " + std::to_string(i);
    }
    return s;
}

TextSelection caretAt(std::size_t line, std::size_t column) { return {{line, column}, {line, column}}; }

// A TextEdit in a Column in a 600 x 400 window (stretched to fill it unless `fill` is false), a
// Button after it to take focus.
struct Fixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{600, 400}});
    wb::Column& col = win.root().add<wb::Column>();
    wb::TextEdit& te = col.add<wb::TextEdit>();
    wb::Button& after = col.add<wb::Button>("After");
    int edits = 0;
    int selectionChanges = 0;

    explicit Fixture(std::string_view text = {}, bool fill = true) {
        ctx.setPlatform(&platform);
        ctx.setAppleModifiers(false);  // Ctrl is Primary
        te.setText(text);
        if (fill) te.layout().stretch = 1;
        te.onEdited([this] { ++edits; });
        te.onSelectionChanged([this] { ++selectionChanges; });
        ctx.update(0);
    }
    void key(Key k, wb::Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
        ctx.update(0);
    }
    void type(std::string s) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{std::move(s)});
        ctx.update(0);
    }
    void compose(std::string s, int cursor = -1) {
        ctx.queueEvent(win.id(), wb::TextEditingEvent{std::move(s), cursor, -1});
        ctx.update(0);
    }
    void focus() {
        te.focus();
        ctx.update(0);
    }
    // Whether the TextEdit itself consumes the key (it must have focus). Called directly, so
    // primary is filled here as the Context would.
    bool consumes(Key k, wb::Modifiers m = {}) {
        m.primary = wb::primaryModifier(m, ctx.appleModifiers());
        return te.handleEvent(wb::KeyEvent{k, true, false, m});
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

}  // namespace

TEST_CASE("typing inserts at the caret and emits edited once per event") {
    Fixture f("hello");
    f.focus();
    f.te.setSelection(caretAt(0, 5));
    f.type(" world");
    CHECK(f.te.text() == "hello world");
    CHECK(f.te.caret() == TextPosition{0, 11});
    CHECK(f.edits == 1);
    CHECK(f.selectionChanges == 1);
    // Typing replaces the selection.
    f.te.setSelection({{0, 0}, {0, 5}});
    f.type("bye");
    CHECK(f.te.text() == "bye world");
    CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(0, 3)});
    CHECK(f.edits == 2);
    // Code never emits edited.
    f.te.setText("x");
    f.te.appendText("y");
    f.te.document().replace({{0, 0}, {0, 0}}, "z");
    CHECK(f.edits == 2);
    // An unfocused editor takes no text.
    f.after.focus();
    f.ctx.update(0);
    f.type("q");
    CHECK(f.te.text() == "zxy");
}

TEST_CASE("Enter is its own undo step") {
    Fixture f;
    f.focus();
    f.type("a");
    f.type("b");
    f.key(Key::Enter);
    f.type("c");
    f.type("d");
    CHECK(f.te.text() == "ab\ncd");
    CHECK(f.te.caret() == TextPosition{1, 2});
    f.key(Key::Z, ctrl());
    CHECK(f.te.text() == "ab\n");
    f.key(Key::Z, ctrl());
    CHECK(f.te.text() == "ab");
    f.key(Key::Z, ctrl());
    CHECK(f.te.text() == "");
    CHECK(f.edits == 8);
    // Ctrl+Enter is left to the host's bindings.
    CHECK_FALSE(f.consumes(Key::Enter, ctrl()));
    CHECK(f.te.text() == "");
}

TEST_CASE("Enter inserts a line break and keeps the caret visible at the last line") {
    Fixture f(numberedLines(10), false);
    f.te.setHeightInLines(3, 3);
    f.ctx.update(0);
    f.focus();
    f.key(Key::End, ctrl());
    REQUIRE(f.te.scrollOffset().y > 0);
    f.key(Key::Enter);
    CHECK(f.te.text() == numberedLines(10) + "\n");
    CHECK(f.te.caret() == TextPosition{10, 0});
    const auto r = f.te.rectAt(f.te.caret());
    REQUIRE(r.has_value());
    const float boxBottom = f.te.bounds().y + f.te.bounds().h - f.te.style().padding.bottom;
    CHECK(r->y >= f.te.bounds().y);
    CHECK(r->y + r->h <= boxBottom + 0.01f);
}

TEST_CASE("Backspace and Delete remove a stop, a selection or a word") {
    Fixture f("abc def ghi");
    f.focus();
    f.te.setSelection(caretAt(0, 11));
    f.key(Key::Backspace);
    CHECK(f.te.text() == "abc def gh");
    f.key(Key::Backspace, ctrl());
    CHECK(f.te.text() == "abc def ");
    f.te.setSelection({{0, 1}, {0, 3}});
    f.key(Key::Delete);
    CHECK(f.te.text() == "a def ");
    CHECK(f.te.caret() == TextPosition{0, 1});
    f.key(Key::Delete);
    CHECK(f.te.text() == "adef ");
    f.key(Key::Delete, ctrl());
    CHECK(f.te.text() == "a ");
    f.te.setSelection(caretAt(0, 0));
    f.key(Key::Backspace);  // nothing before it: no edit
    CHECK(f.te.text() == "a ");
    CHECK(f.edits == 5);
    // Across line breaks.
    f.te.setText("ab\ncd");
    f.te.setSelection(caretAt(1, 0));
    f.key(Key::Backspace);
    CHECK(f.te.text() == "abcd");
    CHECK(f.te.caret() == TextPosition{0, 2});
    f.te.setText("ab\ncd");
    f.te.setSelection(caretAt(0, 2));
    f.key(Key::Delete);
    CHECK(f.te.text() == "abcd");
    CHECK(f.te.caret() == TextPosition{0, 2});
    // A multi-byte code point goes whole.
    f.te.setText("x\xC3\xA9");
    f.te.setSelection(caretAt(0, 3));
    f.key(Key::Backspace);
    CHECK(f.te.text() == "x");
}

TEST_CASE("a Backspace run is one undo step and Delete after it starts another") {
    Fixture f("abcdef");
    f.focus();
    f.te.setSelection(caretAt(0, 4));
    f.key(Key::Backspace);
    f.key(Key::Backspace);
    CHECK(f.te.text() == "abef");
    f.key(Key::Delete);
    f.key(Key::Delete);
    CHECK(f.te.text() == "ab");
    f.key(Key::Z, ctrl());
    CHECK(f.te.text() == "abef");
    CHECK(f.te.caret() == TextPosition{0, 2});
    f.key(Key::Z, ctrl());
    CHECK(f.te.text() == "abcdef");
    CHECK(f.te.caret() == TextPosition{0, 4});
    CHECK_FALSE(f.te.document().canUndo());
}

TEST_CASE("Tab inserts the indent unit and indents selected lines") {
    Fixture f("ab\ncd");
    f.focus();
    CHECK_FALSE(f.te.indentUsingSpaces());
    CHECK(f.te.indentWidth() == 4);
    f.te.setSelection(caretAt(0, 1));
    f.key(Key::Tab);
    CHECK(f.te.text() == "a\tb\ncd");
    CHECK(f.te.caret() == TextPosition{0, 2});
    f.te.setText("ab\ncd");
    f.te.setIndentUsingSpaces(true, 2);
    CHECK(f.te.indentUsingSpaces());
    CHECK(f.te.indentWidth() == 2);
    f.te.setSelection(caretAt(0, 1));
    f.key(Key::Tab);
    CHECK(f.te.text() == "a  b\ncd");
    // A selection over two lines indents both and stays over them.
    f.te.setText("ab\ncd");
    f.te.setSelection({{0, 0}, {1, 2}});
    f.key(Key::Tab);
    CHECK(f.te.text() == "  ab\n  cd");
    CHECK(f.te.selections() == std::vector<TextSelection>{{{0, 0}, {1, 4}}});
    f.key(Key::Tab, shift());
    CHECK(f.te.text() == "ab\ncd");
    CHECK(f.te.selections() == std::vector<TextSelection>{{{0, 0}, {1, 2}}});
    // A selection ending at a line's start does not touch that line.
    f.te.setText("ab\ncd\nef");
    f.te.setSelection({{0, 1}, {2, 0}});
    f.key(Key::Tab);
    CHECK(f.te.text() == "  ab\n  cd\nef");
    // Shift+Tab removes a tab, or up to the width's spaces, from each line touched.
    f.te.setText("\tab\n   cd\nef");
    f.te.setSelection({{0, 1}, {2, 1}});
    f.key(Key::Tab, shift());
    CHECK(f.te.text() == "ab\n cd\nef");
    // Shift+Tab with a caret outdents its line.
    f.te.setSelection(caretAt(1, 2));
    f.key(Key::Tab, shift());
    CHECK(f.te.text() == "ab\ncd\nef");
    CHECK(f.te.caret() == TextPosition{1, 1});
    // Indent widths are clamped to [1, 16].
    f.te.setIndentUsingSpaces(true, 0);
    CHECK(f.te.indentWidth() == 1);
    f.te.setIndentUsingSpaces(true, 40);
    CHECK(f.te.indentWidth() == 16);
}

TEST_CASE("Primary+Tab and Escape bubble") {
    Fixture f("ab");
    f.focus();
    CHECK_FALSE(f.consumes(Key::Tab, ctrl()));
    CHECK_FALSE(f.consumes(Key::Tab, ctrlShift()));
    CHECK_FALSE(f.consumes(Key::Tab, {.super = true}));
    CHECK_FALSE(f.consumes(Key::Escape));
    f.key(Key::Tab, ctrl());
    CHECK(f.win.focusedWidget() == &f.after);
    CHECK(f.te.text() == "ab");
}

TEST_CASE("setTabMovesFocus leaves Tab to the window") {
    Fixture f("ab");
    CHECK_FALSE(f.te.tabMovesFocus());
    f.te.setTabMovesFocus(true);
    CHECK(f.te.tabMovesFocus());
    f.focus();
    CHECK_FALSE(f.consumes(Key::Tab));
    CHECK_FALSE(f.consumes(Key::Tab, shift()));
    f.key(Key::Tab);
    CHECK(f.win.focusedWidget() == &f.after);
    CHECK(f.te.text() == "ab");
}

TEST_CASE("cut and paste go through the clipboard as one undo step each") {
    Fixture f("abcd");
    f.focus();
    f.te.setSelection({{0, 1}, {0, 3}});
    f.key(Key::X, ctrl());
    CHECK(f.platform.clipboard == "bc");
    CHECK(f.te.text() == "ad");
    CHECK(f.te.caret() == TextPosition{0, 1});
    f.te.setSelection(caretAt(0, 2));
    f.key(Key::V, ctrl());
    CHECK(f.te.text() == "adbc");
    CHECK(f.te.caret() == TextPosition{0, 4});
    CHECK(f.edits == 2);
    f.key(Key::Z, ctrl());
    CHECK(f.te.text() == "ad");
    f.key(Key::Z, ctrl());
    CHECK(f.te.text() == "abcd");
    CHECK(f.te.selections() == std::vector<TextSelection>{{{0, 1}, {0, 3}}});
    // Cut with an empty selection takes the caret's whole line.
    f.te.setText("one\ntwo\nthree");
    f.te.setSelection(caretAt(1, 1));
    f.te.cut();
    CHECK(f.platform.clipboard == "two\n");
    CHECK(f.te.text() == "one\nthree");
    // The public calls paste multi-line text and emit edited.
    f.platform.clipboard = "x\ny";
    f.te.setSelection(caretAt(0, 0));
    f.te.paste();
    CHECK(f.te.text() == "x\nyone\nthree");
    CHECK(f.te.caret() == TextPosition{1, 1});
    CHECK(f.edits == 6);
    // Empty clipboard: no edit.
    f.platform.clipboard.clear();
    f.te.paste();
    CHECK(f.edits == 6);
}

TEST_CASE("a typing run is one undo step and a caret move ends it") {
    Fixture f;
    f.focus();
    f.type("a");
    f.type("b");
    f.type("c");
    f.key(Key::Z, ctrl());
    CHECK(f.te.text() == "");
    f.type("a");
    f.type("b");
    f.key(Key::Left);
    f.type("c");
    CHECK(f.te.text() == "acb");
    f.key(Key::Z, ctrl());
    CHECK(f.te.text() == "ab");
    CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(0, 1)});
    // A click ends a run too.
    f.te.setSelection(caretAt(0, 2));
    f.type("x");
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse,
                                                  {kX + 1 * kCell, kY + 0.5f * kLine}, 0, 0, 1, {}});
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Up, PointerType::Mouse,
                                                  {kX + 1 * kCell, kY + 0.5f * kLine}, 0, 0, 0, {}});
    f.ctx.update(0);
    f.type("y");
    CHECK(f.te.text() == "aybx");
    f.key(Key::Z, ctrl());
    CHECK(f.te.text() == "abx");
}

TEST_CASE("Primary+Y and Primary+Shift+Z redo") {
    Fixture f;
    f.focus();
    f.type("ab");
    f.key(Key::Enter);
    f.key(Key::Z, ctrl());
    f.key(Key::Z, ctrl());
    CHECK(f.te.text() == "");
    f.key(Key::Y, ctrl());
    CHECK(f.te.text() == "ab");
    CHECK(f.te.caret() == TextPosition{0, 2});
    f.key(Key::Z, ctrlShift());
    CHECK(f.te.text() == "ab\n");
    CHECK(f.te.caret() == TextPosition{1, 0});
    f.key(Key::Y, ctrl());  // nothing left to redo
    CHECK(f.te.text() == "ab\n");
    CHECK(f.edits == 6);
    // Cmd is Primary only with Apple modifiers; Alt alone is left to routing.
    f.key(Key::Z, {.super = true});
    CHECK(f.te.text() == "ab\n");
    f.ctx.setAppleModifiers(true);
    f.key(Key::Z, {.super = true});
    CHECK(f.te.text() == "ab");
    f.ctx.setAppleModifiers(false);
    CHECK_FALSE(f.consumes(Key::Z, {.alt = true}));
    CHECK_FALSE(f.consumes(Key::Y, {.alt = true}));
    // The public calls.
    f.te.undo();
    CHECK(f.te.text() == "");
    f.te.redo();
    CHECK(f.te.text() == "ab");
}

TEST_CASE("an IME composition draws inline and its commit is its own undo step") {
    Fixture f("ab");
    f.focus();
    f.te.setSelection(caretAt(0, 2));
    f.type("c");
    f.compose("ni");
    CHECK(f.te.composing());
    CHECK(f.te.text() == "abc");
    CHECK(f.edits == 1);
    // textInputArea: the caret's row, the caret at the preedit's end.
    auto area = f.te.textInputArea();
    REQUIRE(area.has_value());
    CHECK(area->rect.y == doctest::Approx(kY));
    CHECK(area->rect.h == doctest::Approx(kLine));
    CHECK(area->rect.x + area->cursorX == doctest::Approx(kX + 5 * kCell));
    f.compose("ni", 1);
    area = f.te.textInputArea();
    REQUIRE(area.has_value());
    CHECK(area->rect.x + area->cursorX == doctest::Approx(kX + 4 * kCell));
    // Drawn inline: "abc" and "ni" (6 vertices a glyph; the button's "After" is 5 more),
    // underlined from x 3 to 5 cells.
    const auto dl = f.ctx.paintWindow(f.win);
    CHECK(glyphVertices(dl, f.te.style().foreground) == (5 + 5) * 6);
    bool underline = false;
    for (const wb::Rect& r : solidRects(dl, f.te.style().foreground))
        if (r.h <= 1.01f && std::abs(r.x - (kX + 3 * kCell)) < 1 && std::abs(r.w - 2 * kCell) < 1) underline = true;
    CHECK(underline);
    // Keys belong to the input method meanwhile.
    f.key(Key::Backspace);
    f.key(Key::Left);
    CHECK(f.te.text() == "abc");
    CHECK(f.te.composing());
    CHECK_FALSE(f.consumes(Key::Escape));
    // The commit replaces the preedit, as a step of its own after the typing run.
    f.type("\xE4\xBD\xA0");
    CHECK_FALSE(f.te.composing());
    CHECK(f.te.text() == "abc\xE4\xBD\xA0");
    CHECK(f.te.caret() == TextPosition{0, 6});
    CHECK(f.edits == 2);
    CHECK(f.platform.clearedCompositions.empty());
    f.key(Key::Z, ctrl());
    CHECK(f.te.text() == "abc");
    f.key(Key::Z, ctrl());
    CHECK(f.te.text() == "ab");
    // An empty composition ends it without an edit; blur abandons one.
    f.compose("x");
    f.compose("");
    CHECK_FALSE(f.te.composing());
    f.compose("x");
    f.after.focus();
    f.ctx.update(0);
    CHECK_FALSE(f.te.composing());
    CHECK(f.platform.clearedCompositions.size() == 1);
    CHECK(f.te.text() == "ab");
}

TEST_CASE("a programmatic edit during composition ends the composition") {
    Fixture f("hello");
    f.focus();
    f.te.setSelection(caretAt(0, 5));
    f.compose("ni");
    REQUIRE(f.te.composing());
    f.te.document().replace({{0, 0}, {0, 0}}, ">>");
    CHECK_FALSE(f.te.composing());
    CHECK(f.platform.clearedCompositions.size() == 1);
    CHECK(f.te.caret() == TextPosition{0, 7});
    CHECK(f.te.text() == ">>hello");
    f.ctx.update(0);
    // The preedit is gone from the painted line: ">>hello" only (and the button's "After").
    CHECK(glyphVertices(f.ctx.paintWindow(f.win), f.te.style().foreground) == (7 + 5) * 6);
    // A press in the editor abandons one too.
    f.compose("ni");
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse,
                                                  {kX + 1 * kCell, kY + 0.5f * kLine}, 0, 0, 1, {}});
    f.ctx.update(0);
    CHECK_FALSE(f.te.composing());
    CHECK(f.platform.clearedCompositions.size() == 2);
}

TEST_CASE("read-only refuses edits and still copies and moves") {
    Fixture f("abc\ndef");
    f.te.setReadOnly(true);
    CHECK(f.te.readOnly());
    CHECK_FALSE(f.te.acceptsTextInput());
    f.focus();
    f.te.setSelection(caretAt(0, 1));
    CHECK_FALSE(f.te.handleEvent(wb::TextInputEvent{"x"}));
    CHECK_FALSE(f.te.handleEvent(wb::TextEditingEvent{"x", -1, -1}));
    CHECK_FALSE(f.consumes(Key::Backspace));
    CHECK_FALSE(f.consumes(Key::Delete));
    CHECK_FALSE(f.consumes(Key::Enter));
    CHECK_FALSE(f.consumes(Key::Tab));
    CHECK_FALSE(f.consumes(Key::Tab, shift()));
    CHECK_FALSE(f.consumes(Key::V, ctrl()));
    CHECK_FALSE(f.consumes(Key::X, ctrl()));
    CHECK_FALSE(f.consumes(Key::Z, ctrl()));
    CHECK_FALSE(f.consumes(Key::Y, ctrl()));
    f.platform.clipboard = "pasted";
    f.te.paste();
    f.te.cut();
    CHECK(f.te.text() == "abc\ndef");
    CHECK(f.edits == 0);
    // Movement, selection and copy work.
    CHECK(f.consumes(Key::Right, shift()));
    CHECK(f.te.selections() == std::vector<TextSelection>{{{0, 1}, {0, 2}}});
    CHECK(f.consumes(Key::C, ctrl()));
    CHECK(f.platform.clipboard == "b");
    CHECK(f.consumes(Key::Down));
    CHECK(f.consumes(Key::A, ctrl()));
    // Code still edits it.
    f.te.document().replace({{0, 0}, {0, 0}}, "x");
    CHECK(f.te.text() == "xabc\ndef");
    f.te.appendText("!");
    CHECK(f.te.text() == "xabc\ndef!");
    f.te.setReadOnly(false);
    CHECK(f.te.acceptsTextInput());
    f.te.setEnabled(false);
    CHECK_FALSE(f.te.acceptsTextInput());
}

TEST_CASE("appendText follows the tail only when scrolled to the bottom") {
    Fixture f(numberedLines(40), false);
    f.te.setHeightInLines(5, 5);
    f.ctx.update(0);
    // At the top of an overflowing log: the offset stays.
    f.te.appendText("\nmore");
    f.ctx.update(0);
    CHECK(f.te.scrollOffset().y == 0);
    // At the bottom: it follows.
    f.te.setScrollOffset({0, 1e9f});
    f.ctx.update(0);
    const float bottom = f.te.scrollOffset().y;
    REQUIRE(bottom > 0);
    REQUIRE(bottom == doctest::Approx(f.te.contentSize().h - f.te.viewportSize().h));
    f.te.appendText("\nx\ny");
    f.ctx.update(0);
    CHECK(f.te.scrollOffset().y == doctest::Approx(bottom + 2 * kLine));
    CHECK(f.te.scrollOffset().y == doctest::Approx(f.te.contentSize().h - f.te.viewportSize().h));
    // Scrolled up: unchanged.
    f.te.setScrollOffset({0, 40});
    f.ctx.update(0);
    f.te.appendText("\nz");
    f.ctx.update(0);
    CHECK(f.te.scrollOffset().y == doctest::Approx(40));
    CHECK(f.te.document().lineCount() == 44);
}

TEST_CASE("appendText in an editable TextEdit leaves undo working") {
    Fixture f;
    f.focus();
    f.type("ab");
    f.te.appendText("log\n");
    CHECK(f.te.text() == "ablog\n");
    CHECK(f.te.caret() == TextPosition{0, 2});
    f.key(Key::Z, ctrl());
    CHECK(f.te.text() == "log\n");
}

TEST_CASE("setLineLimit drops the oldest lines in the same append") {
    Fixture f;
    f.focus();
    f.type("x");
    REQUIRE(f.te.document().canUndo());
    f.te.setLineLimit(100);
    CHECK(f.te.lineLimit() == 100);
    std::uint64_t changes = 0;
    f.te.document().onChanged([&](const wb::TextChange&) { ++changes; });
    // 150 lines appended to "x": the first line becomes "xline 0".
    f.te.appendText(numberedLines(150));
    CHECK(f.te.document().lineCount() == 100);
    CHECK(f.te.document().lineText(99) == "line 149");
    CHECK(f.te.document().lineText(0) == "line 50");
    CHECK_FALSE(f.te.document().canUndo());
    CHECK(changes == 1);
    // An append onto kept lines removes the oldest in the same edit (two changes, one call).
    changes = 0;
    f.te.appendText("\n" + numberedLines(3, 150));
    CHECK(f.te.document().lineCount() == 100);
    CHECK(f.te.document().lineText(0) == "line 53");
    CHECK(f.te.document().lineText(99) == "line 152");
    CHECK(changes == 2);
    // CRLF counts as one line break.
    f.te.appendText("\r\nlast\r\n");
    CHECK(f.te.document().lineCount() == 100);
    CHECK(f.te.document().lineText(98) == "last");
    CHECK(f.te.document().lineText(99) == "");
    f.ctx.update(0);
}

TEST_CASE("an edit by another view maps the caret before an insertion at the caret") {
    Fixture f("abcd");
    auto& other = f.col.add<wb::TextEdit>();
    other.setDocument(f.te.sharedDocument());
    f.ctx.update(0);
    f.te.setSelection(caretAt(0, 2));
    other.focus();
    other.setSelection(caretAt(0, 2));
    f.ctx.update(0);
    f.type("XY");
    CHECK(f.te.text() == "abXYcd");
    CHECK(other.caret() == TextPosition{0, 4});
    CHECK(f.te.caret() == TextPosition{0, 2});
    CHECK(f.edits == 0);
}

TEST_CASE("setReadOnly on a focused editor starts and stops the platform's text input") {
    Fixture f("abc");
    f.focus();
    REQUIRE_FALSE(f.platform.textInput.empty());
    CHECK(f.platform.textInput.back() == std::pair{f.win.id(), true});
    f.platform.textInput.clear();
    f.te.setReadOnly(true);
    CHECK(f.platform.textInput == std::vector<std::pair<wb::WindowId, bool>>{{f.win.id(), false}});
    f.te.setReadOnly(true);  // no change: nothing sent
    CHECK(f.platform.textInput.size() == 1);
    f.te.setReadOnly(false);
    REQUIRE(f.platform.textInput.size() == 2);
    CHECK(f.platform.textInput.back() == std::pair{f.win.id(), true});
    // An unfocused editor tells the platform nothing.
    f.after.focus();
    f.ctx.update(0);
    f.platform.textInput.clear();
    f.te.setReadOnly(true);
    f.te.setReadOnly(false);
    CHECK(f.platform.textInput.empty());
}

TEST_CASE("public edits survive a changed handler removing the editor outside dispatch") {
    for (int which = 0; which < 5; ++which) {
        CAPTURE(which);
        Fixture f("abc");
        f.te.setSelection({{0, 0}, {0, 1}});
        f.platform.clipboard = "z";
        f.te.document().replace({{0, 3}, {0, 3}}, "d");
        if (which == 4) f.te.undo();  // something to redo
        const auto doc = f.te.sharedDocument();
        wb::TextEdit* te = &f.te;
        doc->onChanged([&](const wb::TextChange&) {
            if (te) te->remove();
            te = nullptr;
        });
        switch (which) {
        case 0: f.te.appendText("log\n"); break;
        case 1: f.te.undo(); break;
        case 2: f.te.cut(); break;
        case 3: f.te.paste(); break;
        default: f.te.redo(); break;
        }
        CHECK(te == nullptr);
        CHECK(f.col.children().size() == 1);
    }
}

TEST_CASE("an IME commit after an empty composition is still its own undo step") {
    Fixture f;
    f.focus();
    f.type("a");
    f.compose("ni");
    f.compose("");
    f.type("\xE4\xBD\xA0");
    f.type("b");
    f.type("c");
    CHECK(f.te.text() == "a\xE4\xBD\xA0" "bc");
    f.key(Key::Z, ctrl());
    CHECK(f.te.text() == "a\xE4\xBD\xA0");
    f.key(Key::Z, ctrl());
    CHECK(f.te.text() == "a");
    // The flag lasts one event only: typing after anything else runs as usual.
    f.compose("x");
    f.compose("");
    f.key(Key::Right);
    f.type("d");
    f.type("e");
    f.key(Key::Z, ctrl());
    CHECK(f.te.text() == "a");
}

TEST_CASE("typing after an ended composition and an unrelated key merges as usual") {
    Fixture f;
    f.focus();
    f.compose("ni");
    f.compose("");  // nothing committed
    f.key(Key::F9);  // no binding, no caret move: only the event clears the flag
    f.type("a");
    f.type("b");
    CHECK(f.te.text() == "ab");
    f.key(Key::Z, ctrl());
    CHECK(f.te.text().empty());
}

TEST_CASE("typed text drops control characters but keeps tabs and line breaks") {
    Fixture f;
    f.focus();
    f.type("a\x1b" "b\x7f" "c\td\ne\r\nf\x01\xC2\x85g");
    CHECK(f.te.text() == "abc\td\ne\nfg");
    f.type("\x1b");  // nothing left: no edit
    CHECK(f.edits == 1);
}

TEST_CASE("a change away from the composing line keeps the composition") {
    Fixture f("one\ntwo\nthree");
    f.focus();
    f.te.setSelection(caretAt(1, 3));
    f.compose("ni");
    f.te.appendText("\nlog");
    CHECK(f.te.composing());
    f.te.document().replace({{0, 0}, {0, 0}}, "zero\n");
    CHECK(f.te.composing());
    CHECK(f.te.caret() == TextPosition{2, 3});
    CHECK(f.platform.clearedCompositions.empty());
    f.ctx.update(0);
    auto area = f.te.textInputArea();
    REQUIRE(area.has_value());
    CHECK(area->rect.y == doctest::Approx(kY + 2 * kLine));
    CHECK(area->rect.x + area->cursorX == doctest::Approx(kX + 5 * kCell));
    // The commit lands on the moved line.
    f.type("X");
    CHECK(f.te.document().lineText(2) == "twoX");
    // A change touching the composing line ends it.
    f.compose("ni");
    f.te.document().replace({{2, 0}, {2, 0}}, ">");
    CHECK_FALSE(f.te.composing());
    CHECK(f.platform.clearedCompositions.size() == 1);
}

TEST_CASE("cut on an empty document copies nothing") {
    Fixture f;
    f.focus();
    f.platform.clipboard = "keep";
    f.key(Key::X, ctrl());
    CHECK(f.platform.clipboard == "keep");
    f.te.cut();
    CHECK(f.platform.clipboard == "keep");
    CHECK(f.edits == 0);
}

// ---- the phone keyboard ------------------------------------------------------------------------

TEST_CASE("a focused TextEdit sends changed keyboard options at once") {
    Fixture f;
    auto& sent = f.platform.textInputOptions;
    f.te.setReturnKey(wb::ReturnKey::Go);  // not focused: nothing is sent
    CHECK(sent.empty());
    f.focus();
    REQUIRE(sent.size() == 1);
    REQUIRE(sent.back().has_value());
    CHECK(sent.back()->returnKey == wb::ReturnKey::Go);
    f.te.setInputKind(wb::TextInputKind::Url);
    REQUIRE(sent.size() == 2);
    CHECK(sent.back()->kind == wb::TextInputKind::Url);
    f.te.setCapitalization(wb::Capitalization::Characters);
    REQUIRE(sent.size() == 3);
    CHECK(sent.back()->capitalization == wb::Capitalization::Characters);
    f.te.setAutocorrect(false);
    REQUIRE(sent.size() == 4);
    CHECK_FALSE(sent.back()->autocorrect);
    f.te.setReturnKey(wb::ReturnKey::Send);
    REQUIRE(sent.size() == 5);
    CHECK(sent.back()->returnKey == wb::ReturnKey::Send);
    // No change: nothing is sent.
    f.te.setInputKind(wb::TextInputKind::Password)
        .setInputKind(wb::TextInputKind::Url)
        .setCapitalization(wb::Capitalization::Characters)
        .setAutocorrect(false)
        .setReturnKey(wb::ReturnKey::Send)
        .setEnterSubmits(true);
    CHECK(sent.size() == 5);
}

// ---- Enter to send -----------------------------------------------------------------------------

TEST_CASE("without setEnterSubmits Enter emits no submitted") {
    Fixture f("ab");
    int sends = 0;
    f.te.onSubmit([&] { ++sends; });
    f.focus();
    f.key(Key::Enter);
    CHECK(sends == 0);
    CHECK(f.te.text() == "\nab");
}

TEST_CASE("setEnterSubmits makes Enter emit submitted and Shift+Enter start a new line") {
    Fixture f;
    std::vector<std::string> sends;
    f.te.setEnterSubmits(true).onSubmit([&] { sends.push_back(f.te.text()); });
    f.focus();
    f.type("hi");
    f.key(Key::Enter);
    CHECK(sends == std::vector<std::string>{"hi"});
    CHECK(f.te.text() == "hi");
    CHECK(f.edits == 1);  // only the typing
    // A held Enter submits once, and adds no line.
    f.ctx.queueEvent(f.win.id(), wb::KeyEvent{Key::Enter, true, true, {}});
    f.ctx.update(0);
    CHECK(sends.size() == 1);
    CHECK(f.te.text() == "hi");
    f.key(Key::Enter, shift());
    CHECK(sends.size() == 1);
    CHECK(f.te.text() == "hi\n");
    // With Ctrl, Cmd or Alt, Enter is the host's, as without the setting.
    CHECK_FALSE(f.consumes(Key::Enter, ctrl()));
    CHECK_FALSE(f.consumes(Key::Enter, {.alt = true}));
    CHECK_FALSE(f.consumes(Key::Enter, {.super = true}));
    CHECK(sends.size() == 1);
    CHECK(f.te.text() == "hi\n");
    CHECK(f.consumes(Key::Enter));
    CHECK(sends.size() == 2);
}

TEST_CASE("a read-only editor that submits on Enter still does") {
    Fixture f("log");
    int sends = 0;
    f.te.setEnterSubmits(true).setReadOnly(true).onSubmit([&] { ++sends; });
    f.focus();
    CHECK(f.consumes(Key::Enter));
    CHECK(sends == 1);
    CHECK_FALSE(f.consumes(Key::Enter, shift()));  // a new line is an edit: refused, and it bubbles
    CHECK(sends == 1);
    CHECK(f.te.text() == "log");
}

TEST_CASE("Enter while composing submits nothing") {
    Fixture f;
    int sends = 0;
    f.te.setEnterSubmits(true).onSubmit([&] { ++sends; });
    f.focus();
    f.compose("ka");
    f.key(Key::Enter);
    CHECK(sends == 0);
    CHECK(f.te.composing());
    f.type("か");
    CHECK(f.te.text() == "か");
    f.key(Key::Enter);
    CHECK(sends == 1);
}

TEST_CASE("a plug-in's keyDown comes before submitted") {
    struct Plugin : wb::TextEditPlugin {
        bool take = true;
        bool keyDown(wb::TextEdit& te, const wb::KeyEvent& k) override {
            if (k.key == Key::Enter && !take) te.insertText("!");
            return k.key == Key::Enter && take;
        }
    };
    Fixture f;
    std::vector<std::string> order;
    f.te.setEnterSubmits(true).onSubmit([&] { order.push_back("submitted " + f.te.text()); });
    f.te.onEdited([&] { order.push_back("edited"); });
    auto p = std::make_shared<Plugin>();
    f.te.addPlugin(p);
    f.focus();
    f.key(Key::Enter);
    CHECK(order.empty());
    CHECK(f.te.text().empty());
    // One that edits and passes the key on: its edit is reported first.
    p->take = false;
    f.key(Key::Enter);
    CHECK(order == std::vector<std::string>{"edited", "submitted !"});
}

TEST_CASE("Enter delivered inside runAsInputEvent submits at the event's end") {
    Fixture f;
    std::vector<std::string> sends;
    f.te.setEnterSubmits(true).onSubmit([&] { sends.push_back(f.te.text()); });
    f.focus();
    f.te.runAsInputEvent([&] {
        f.te.handleEvent(wb::KeyEvent{Key::Enter, true, false, {}});
        CHECK(sends.empty());
        f.te.insertText("x");
    });
    CHECK(sends == std::vector<std::string>{"x"});
    f.type("y");  // it is not owed again
    CHECK(sends.size() == 1);
}

TEST_CASE("an Enter whose event ends in a throw is not submitted by a later key") {
    struct Plugin : wb::TextEditPlugin {
        bool throws = true;
        bool keyDown(wb::TextEdit& te, const wb::KeyEvent& k) override {
            if (k.key == Key::Enter) te.insertText("!");
            return false;
        }
        void edited(wb::TextEdit&) override {
            if (std::exchange(throws, false)) throw std::runtime_error("edited");
        }
    };
    Fixture f;
    int sends = 0;
    f.te.setEnterSubmits(true).onSubmit([&] { ++sends; });
    f.te.addPlugin(std::make_shared<Plugin>());
    f.focus();
    CHECK_THROWS_WITH(f.te.handleEvent(wb::KeyEvent{Key::Enter, true, false, {}}), "edited");
    CHECK(sends == 0);
    f.type("a");
    f.key(Key::Left);
    CHECK(sends == 0);
    f.key(Key::Enter);
    CHECK(sends == 1);
}

TEST_CASE("submitted may remove the editor") {
    Fixture f("bye");
    int sends = 0, later = 0;
    bool gone = false;
    f.te.destroyed.connect([&] { gone = true; });
    f.te.setEnterSubmits(true).onSubmit([&] {
        ++sends;
        f.te.remove();
    });
    f.te.onSelectionChanged([&] { ++later; });
    f.focus();
    later = 0;
    SUBCASE("through the window") { f.key(Key::Enter); }
    SUBCASE("through a direct call") { f.te.handleEvent(wb::KeyEvent{Key::Enter, true, false, {}}); }
    SUBCASE("through runAsInputEvent") {
        f.te.runAsInputEvent([&] { f.te.handleEvent(wb::KeyEvent{Key::Enter, true, false, {}}); });
    }
    CHECK(sends == 1);
    CHECK(later == 0);
    CHECK(gone);
    f.ctx.update(0);
}

TEST_CASE("clearing the text in submitted leaves one undo history") {
    Fixture f;
    bool byEdit = false;
    SUBCASE("by setText") {}
    SUBCASE("by an edit") { byEdit = true; }
    f.te.setEnterSubmits(true).onSubmit([&] {
        if (byEdit) f.te.selectAll().cut();
        else f.te.setText("");
    });
    f.focus();
    f.type("one");
    f.key(Key::Enter);
    CHECK(f.te.text().empty());
    CHECK(f.te.caret() == TextPosition{0, 0});
    f.type("two");
    CHECK(f.te.text() == "two");
    f.key(Key::Z, ctrl());  // the new message is a step of its own
    CHECK(f.te.text().empty());
    if (byEdit) {
        f.key(Key::Z, ctrl());  // and so is the clearing
        CHECK(f.te.text() == "one");
        f.key(Key::Z, ctrl());
    }
    CHECK(f.te.text().empty());
    CHECK_FALSE(f.te.document().canUndo());
}

// ---- appendLine --------------------------------------------------------------------------------

TEST_CASE("appendLine puts each text on a line of its own") {
    Fixture f;
    f.te.appendLine("");  // still empty: the first line with text takes its place
    CHECK(f.te.text().empty());
    std::uint64_t changes = 0;
    f.te.document().onChanged([&](const wb::TextChange&) { ++changes; });
    f.te.appendLine("one");
    CHECK(f.te.text() == "one");
    f.te.appendLine("two\nthree").appendLine("").appendLine("four");
    CHECK(f.te.text() == "one\ntwo\nthree\n\nfour");
    CHECK(changes == 4);  // one edit each
    CHECK(f.edits == 0);
}

TEST_CASE("appendLine keeps the bottom, the line limit and the undo history") {
    Fixture f({}, false);
    f.te.setHeightInLines(5, 5);
    f.focus();
    f.type("ab");
    for (int i = 0; i < 20; ++i) f.te.appendLine("line " + std::to_string(i));
    f.ctx.update(0);
    CHECK(f.te.caret() == TextPosition{0, 2});
    const float bottom = f.te.scrollOffset().y;
    CHECK(bottom > 0);
    CHECK(bottom == doctest::Approx(f.te.contentSize().h - f.te.viewportSize().h));
    f.te.appendLine("more");
    f.ctx.update(0);
    CHECK(f.te.scrollOffset().y == doctest::Approx(bottom + kLine));
    // Scrolled up: it stays.
    f.te.setScrollOffset({0, 40});
    f.ctx.update(0);
    f.te.appendLine("unseen");
    f.ctx.update(0);
    CHECK(f.te.scrollOffset().y == doctest::Approx(40));
    // The appended lines are no undo steps, and the typing still is.
    f.te.undo();
    CHECK(f.te.document().lineText(0).empty());
    CHECK(f.te.document().lineCount() == 23);
    // Past the limit the oldest lines go.
    f.te.setLineLimit(3);
    f.te.appendLine("last");
    CHECK(f.te.text() == "more\nunseen\nlast");
}
