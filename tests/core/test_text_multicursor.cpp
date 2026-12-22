#include <doctest/doctest.h>

#include <cstdint>
#include <random>
#include <memory>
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
wb::Modifiers alt() { return {.alt = true}; }
wb::Modifiers altShift() { return {.shift = true, .alt = true}; }

TextSelection caretAt(std::size_t line, std::size_t column) { return {{line, column}, {line, column}}; }
TextSelection sel(std::size_t l0, std::size_t c0, std::size_t l1, std::size_t c1) { return {{l0, c0}, {l1, c1}}; }

std::string numberedLines(int n) {
    std::string s;
    for (int i = 0; i < n; ++i) {
        if (i) s += '\n';
        s += "line " + std::to_string(i);
    }
    return s;
}

// A TextEdit stretched over a 600 x 400 window, focused, with a Button after it.
struct Fixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win;
    wb::Column& col = win.root().add<wb::Column>();
    wb::TextEdit& te = col.add<wb::TextEdit>();
    wb::Button& after = col.add<wb::Button>("After");
    int edits = 0;
    int selectionChanges = 0;

    explicit Fixture(std::string_view text = {}, float width = 600)
        : win(ctx.createWindow({.size{width, 400}})) {
        ctx.setPlatform(&platform);
        ctx.setAppleModifiers(false);  // Ctrl is Primary
        te.setText(text);
        te.layout().stretch = 1;
        te.onEdited([this] { ++edits; });
        te.onSelectionChanged([this] { ++selectionChanges; });
        ctx.update(0);
        te.focus();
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
    void ptr(PointerAction a, wb::Vec2 p, wb::Modifiers m = {}, int button = 0, int clicks = 0) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, PointerType::Mouse, p, button, 0, clicks, m});
        ctx.update(0);
    }
    void click(wb::Vec2 p, wb::Modifiers m = {}) {
        ptr(PointerAction::Down, p, m, 0, 1);
        ptr(PointerAction::Up, p, m);
    }
    void drag(wb::Vec2 from, wb::Vec2 to, wb::Modifiers m = {}, int button = 0) {
        ptr(PointerAction::Down, from, m, button, 1);
        ptr(PointerAction::Move, to, m, button);
        ptr(PointerAction::Up, to, m, button);
    }
    // Whether the TextEdit itself consumes the key. Called directly, so primary is filled here as
    // the Context would.
    bool consumes(Key k, wb::Modifiers m = {}) {
        m.primary = wb::primaryModifier(m, ctx.appleModifiers());
        return te.handleEvent(wb::KeyEvent{k, true, false, m});
    }
    // The window point of a column's stop on an unscrolled row, vertically in the row's middle.
    static wb::Vec2 at(std::size_t line, float column) {
        return {kX + column * kCell, kY + (static_cast<float>(line) + 0.5f) * kLine};
    }
};

}  // namespace

TEST_CASE("Alt+click adds a caret and typing inserts at both") {
    Fixture f("ab\ncd");
    f.click(Fixture::at(0, 1));
    f.click(Fixture::at(1, 1), alt());
    CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(0, 1), caretAt(1, 1)});
    CHECK(f.te.primary() == 1);
    f.type("x");
    CHECK(f.te.text() == "axb\ncxd");
    CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(0, 2), caretAt(1, 2)});
    CHECK(f.edits == 1);
    // A plain click goes back to one caret.
    f.click(Fixture::at(0, 0));
    CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(0, 0)});
}

TEST_CASE("Alt+click on an existing caret removes it") {
    Fixture f("ab\ncd\nef");
    f.te.setSelections({caretAt(0, 1), caretAt(1, 1), caretAt(2, 1)}, 2);
    f.click(Fixture::at(1, 1), alt());
    CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(0, 1), caretAt(2, 1)});
    f.click(Fixture::at(2, 1), alt());
    CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(0, 1)});
    // The last caret stays.
    f.click(Fixture::at(0, 1), alt());
    CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(0, 1)});
}

TEST_CASE("Alt+click keeps the other carets' row affinity") {
    // A 100-wide window: ten cells per row, so the first line wraps after "abcdefghij".
    Fixture f("abcdefghijklmnopqrst\nxyz", 100);
    f.te.setWrapMode(wb::WrapMode::Viewport);
    f.ctx.update(0);
    f.te.setSelection(caretAt(0, 0));
    f.key(Key::End);  // the end of row 0: {0, 10}, drawn on row 0
    REQUIRE(f.te.caret() == TextPosition{0, 10});
    f.click(Fixture::at(2, 1), alt());  // row 2 is line 1
    REQUIRE(f.te.selections() == std::vector<TextSelection>{caretAt(0, 10), caretAt(1, 1)});
    // Down from row 0 at x 84 reaches row 1's end; from row 1 it would reach line 1.
    f.key(Key::Down);
    CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(0, 20), caretAt(1, 3)});
}

TEST_CASE("Alt+drag adds a selection and keeps the others") {
    Fixture f("abcdef\nabcdef");
    f.te.setSelection(caretAt(0, 1));
    f.drag(Fixture::at(1, 1), Fixture::at(1, 4), alt());
    CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(0, 1), sel(1, 1, 1, 4)});
    CHECK(f.te.primary() == 1);
    // A drag back over the first caret merges with it; the primary follows.
    f.drag(Fixture::at(0, 3), Fixture::at(0, 0), alt());
    CHECK(f.te.selections() == std::vector<TextSelection>{sel(0, 3, 0, 0), sel(1, 1, 1, 4)});
    CHECK(f.te.primary() == 0);
}

TEST_CASE("an edit during an Alt drag keeps the kept selections on their text") {
    Fixture f("abcdef\nabcdef");
    f.te.setSelection(caretAt(0, 1));
    f.ptr(PointerAction::Down, Fixture::at(1, 1), alt(), 0, 1);
    f.te.document().replace({{0, 0}, {0, 0}}, "new\n");
    f.ctx.update(0);
    f.ptr(PointerAction::Move, Fixture::at(2, 4), alt());
    f.ptr(PointerAction::Up, Fixture::at(2, 4), alt());
    CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(1, 1), sel(2, 1, 2, 4)});
    // A column drag's press row moves with its text too.
    f.ptr(PointerAction::Down, Fixture::at(1, 1), altShift(), 0, 1);
    f.te.document().replace({{0, 0}, {0, 0}}, "x\n");
    f.ctx.update(0);
    f.ptr(PointerAction::Move, Fixture::at(3, 3), altShift());
    f.ptr(PointerAction::Up, Fixture::at(3, 3), altShift());
    CHECK(f.te.selections() == std::vector<TextSelection>{sel(2, 1, 2, 3), sel(3, 1, 3, 3)});
}

TEST_CASE("typing at five carets is one undo step that restores the five carets") {
    Fixture f("aaaa\nbbbb\ncccc\ndddd\neeee");
    std::vector<TextSelection> five;
    for (std::size_t l = 0; l < 5; ++l) five.push_back(caretAt(l, 2));
    f.te.setSelections(five, 2);
    f.type("x");
    f.type("y");
    CHECK(f.te.text() == "aaxyaa\nbbxybb\nccxycc\nddxydd\neexyee");
    CHECK(f.te.selections().size() == 5);
    CHECK(f.te.primary() == 2);
    f.key(Key::Z, ctrl());
    CHECK(f.te.text() == "aaaa\nbbbb\ncccc\ndddd\neeee");
    CHECK(f.te.selections() == five);
    f.key(Key::Z, ctrl());  // nothing older
    CHECK(f.te.text() == "aaaa\nbbbb\ncccc\ndddd\neeee");
    f.key(Key::Y, ctrl());
    CHECK(f.te.text() == "aaxyaa\nbbxybb\nccxycc\nddxydd\neexyee");
    CHECK(f.te.selections().size() == 5);
}

TEST_CASE("Backspace at carets that meet merges them") {
    Fixture f("abc");
    f.te.setSelections({caretAt(0, 1), caretAt(0, 2)}, 1);
    f.key(Key::Backspace);
    CHECK(f.te.text() == "c");
    CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(0, 0)});
    CHECK(f.te.primary() == 0);
    f.key(Key::Backspace);
    CHECK(f.te.text() == "c");
    CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(0, 0)});
}

TEST_CASE("a no-op Backspace or Delete still reveals the caret") {
    Fixture f(numberedLines(60));
    f.te.setSelection(caretAt(0, 0));
    f.te.setScrollOffset({0, 1e9f});
    f.ctx.update(0);
    REQUIRE(f.te.scrollOffset().y > 0);
    f.key(Key::Backspace);
    CHECK(f.te.scrollOffset().y == 0);
    CHECK(f.edits == 0);
    f.te.setSelection({f.te.document().endPosition(), f.te.document().endPosition()});
    f.te.setScrollOffset({0, 0});
    f.ctx.update(0);
    f.key(Key::Delete);
    CHECK(f.te.scrollOffset().y > 0);
    CHECK(f.edits == 0);
}

TEST_CASE("Alt+Shift+drag makes one selection per row by x") {
    Fixture f("abcdef\na\nabcdef");
    f.drag(Fixture::at(0, 2), Fixture::at(2, 4), altShift());
    // The middle row ends before the press's x: a caret at its end.
    const std::vector<TextSelection> want{sel(0, 2, 0, 4), caretAt(1, 1), sel(2, 2, 2, 4)};
    CHECK(f.te.selections() == want);
    CHECK(f.te.primary() == 2);  // the pointer's row
    // Upwards and right to left: the anchors stay at the press's x.
    f.drag(Fixture::at(2, 4), Fixture::at(0, 2), altShift());
    CHECK(f.te.selections() == std::vector<TextSelection>{sel(0, 4, 0, 2), caretAt(1, 1), sel(2, 4, 2, 2)});
    CHECK(f.te.primary() == 0);
    // A middle-button drag is a column selection too.
    f.click(Fixture::at(0, 0));
    f.drag(Fixture::at(0, 2), Fixture::at(2, 4), {}, 1);
    CHECK(f.te.selections() == want);
    // Typing replaces every row's part.
    f.type("-");
    CHECK(f.te.text() == "ab-ef\na-\nab-ef");
}

TEST_CASE("a column selection over a wrapped line makes one selection per visual row") {
    // A 100-wide window: a text box of ten cells, so the line wraps after "abcdefghij ".
    Fixture f("abcdefghij klmnopqrst", 100);
    f.te.setWrapMode(wb::WrapMode::Viewport);
    f.ctx.update(0);
    f.drag(Fixture::at(0, 2), Fixture::at(1, 4), altShift());
    CHECK(f.te.selections() == std::vector<TextSelection>{sel(0, 2, 0, 4), sel(0, 13, 0, 15)});
    CHECK(f.te.primary() == 1);
}

TEST_CASE("Shift+Alt+Down adds a caret on the next row at the sticky x") {
    Fixture f("abcdef\nab\nabcdef");
    f.te.setSelection(caretAt(0, 5));
    f.key(Key::Down, altShift());
    CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(0, 5), caretAt(1, 2)});
    CHECK(f.te.primary() == 1);
    f.key(Key::Down, altShift());
    CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(0, 5), caretAt(1, 2), caretAt(2, 5)});
    CHECK(f.te.primary() == 2);
    // Past the last row: nothing added.
    f.key(Key::Down, altShift());
    CHECK(f.te.selections().size() == 3);
    // Shift+Alt+Up adds above the topmost caret.
    f.te.setSelection(caretAt(2, 4));
    f.key(Key::Up, altShift());
    CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(1, 2), caretAt(2, 4)});
    f.key(Key::Up, altShift());
    CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(0, 4), caretAt(1, 2), caretAt(2, 4)});
    CHECK(f.te.primary() == 0);
}

TEST_CASE("Primary+D selects the word and then adds the next occurrence") {
    Fixture f("foo bar foo foo");
    f.te.setSelection(caretAt(0, 1));
    f.key(Key::D, ctrl());
    CHECK(f.te.selections() == std::vector<TextSelection>{sel(0, 0, 0, 3)});
    f.key(Key::D, ctrl());
    CHECK(f.te.selections() == std::vector<TextSelection>{sel(0, 0, 0, 3), sel(0, 8, 0, 11)});
    CHECK(f.te.primary() == 1);
    f.key(Key::D, ctrl());
    CHECK(f.te.selections() == std::vector<TextSelection>{sel(0, 0, 0, 3), sel(0, 8, 0, 11), sel(0, 12, 0, 15)});
    CHECK(f.te.primary() == 2);
    // Every occurrence selected: nothing more.
    f.key(Key::D, ctrl());
    CHECK(f.te.selections().size() == 3);
    f.type("x");
    CHECK(f.te.text() == "x bar x x");

    SUBCASE("whole words when the first selection came from a word") {
        f.te.setText("foo food foo");
        f.te.setSelection(caretAt(0, 0));
        f.key(Key::D, ctrl());
        f.key(Key::D, ctrl());
        CHECK(f.te.selections() == std::vector<TextSelection>{sel(0, 0, 0, 3), sel(0, 9, 0, 12)});
        // A selection made by hand matches anywhere.
        f.te.setSelection(sel(0, 0, 0, 3));
        f.key(Key::D, ctrl());
        CHECK(f.te.selections() == std::vector<TextSelection>{sel(0, 0, 0, 3), sel(0, 4, 0, 7)});
    }
    SUBCASE("the search wraps to the start and is revealed") {
        f.te.setText(numberedLines(60) + "\nfoo x foo");
        f.te.setSelection(caretAt(60, 7));
        f.te.addNextOccurrence();
        CHECK(f.te.selections() == std::vector<TextSelection>{sel(60, 6, 60, 9)});
        f.te.setText("foo\n" + numberedLines(60) + "\nfoo");
        f.te.setSelection(sel(61, 0, 61, 3));
        f.te.setScrollOffset({0, 1e9f});
        f.ctx.update(0);
        REQUIRE_FALSE(f.te.rectAt({0, 0}).has_value());
        f.te.addNextOccurrence();
        f.ctx.update(0);
        CHECK(f.te.selections() == std::vector<TextSelection>{sel(0, 0, 0, 3), sel(61, 0, 61, 3)});
        CHECK(f.te.primary() == 0);
        CHECK(f.te.rectAt({0, 0}).has_value());
    }
    SUBCASE("case-sensitive, and across lines") {
        f.te.setText("ab\ncd Ab\ncd ab\ncd");
        f.te.setSelection(sel(0, 0, 1, 2));
        f.key(Key::D, ctrl());
        CHECK(f.te.selections() == std::vector<TextSelection>{sel(0, 0, 1, 2), sel(2, 3, 3, 2)});
    }
}

TEST_CASE("Escape keeps only the primary selection") {
    Fixture f("abc\ndef\nghi");
    f.te.setSelections({caretAt(0, 1), sel(1, 0, 1, 2), caretAt(2, 2)}, 1);
    CHECK(f.consumes(Key::Escape));
    CHECK(f.te.selections() == std::vector<TextSelection>{sel(1, 0, 1, 2)});
    CHECK(f.te.primary() == 0);
    // A second Escape bubbles.
    CHECK_FALSE(f.consumes(Key::Escape));
    CHECK(f.te.selections() == std::vector<TextSelection>{sel(1, 0, 1, 2)});
}

TEST_CASE("paste distributes clipboard lines across as many carets") {
    Fixture f("a\nb\nc");
    f.te.setSelections({caretAt(0, 1), caretAt(1, 1), caretAt(2, 1)}, 0);
    f.platform.clipboard = "1\n2\n3";
    f.key(Key::V, ctrl());
    CHECK(f.te.text() == "a1\nb2\nc3");
    CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(0, 2), caretAt(1, 2), caretAt(2, 2)});
    CHECK(f.edits == 1);
    f.key(Key::Z, ctrl());
    CHECK(f.te.text() == "a\nb\nc");
    // Another number of lines: the whole text at each caret.
    f.platform.clipboard = "1\n2";
    f.key(Key::V, ctrl());
    CHECK(f.te.text() == "a1\n2\nb1\n2\nc1\n2");
}

TEST_CASE("copy joins the selections with line breaks") {
    Fixture f("ab cd ef\ngh");
    f.te.setSelections({sel(0, 0, 0, 2), sel(0, 6, 0, 8), sel(1, 0, 1, 2)}, 0);
    f.key(Key::C, ctrl());
    CHECK(f.platform.clipboard == "ab\nef\ngh");
    CHECK(f.te.selectedText() == "ab\nef\ngh");
    // Several carets on one line copy it once.
    f.te.setSelections({caretAt(0, 1), caretAt(0, 4), caretAt(1, 0)}, 0);
    f.key(Key::C, ctrl());
    CHECK(f.platform.clipboard == "ab cd ef\ngh\n");
}

TEST_CASE("cut with empty and non-empty selections removes the empty ones' lines and paste restores it") {
    SUBCASE("the carets stay apart") {
        Fixture f("abc\nxyz\ndef");
        f.te.setSelections({caretAt(0, 1), sel(2, 0, 2, 2)}, 0);
        f.key(Key::X, ctrl());
        CHECK(f.platform.clipboard == "abc\nde");
        CHECK(f.te.text() == "xyz\nf");
        CHECK(f.te.selections().size() == 2);
        f.key(Key::V, ctrl());
        CHECK(f.te.text() == "abc\nxyz\ndef");
        CHECK(f.edits == 2);
    }
    SUBCASE("the carets merge") {
        Fixture f("abc\ndef");
        f.te.setSelections({caretAt(0, 1), sel(1, 0, 1, 2)}, 0);
        f.key(Key::X, ctrl());
        CHECK(f.platform.clipboard == "abc\nde");
        CHECK(f.te.text() == "f");
        CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(0, 0)});
        f.key(Key::V, ctrl());
        CHECK(f.te.text() == "abc\ndef");
    }
    SUBCASE("every selection empty") {
        Fixture f("one\ntwo\nthree\nfour");
        f.te.setSelections({caretAt(0, 1), caretAt(2, 2)}, 0);
        f.key(Key::X, ctrl());
        CHECK(f.platform.clipboard == "one\nthree\n");
        CHECK(f.te.text() == "two\nfour");
        f.key(Key::V, ctrl());
        CHECK(f.te.text() == "one\ntwo\nthree\nfour");
        // The carets keep their columns on their lines.
        CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(1, 0), caretAt(3, 0)});
    }
}

TEST_CASE("mixed copy and cut take each caret line once and absorb selections inside it") {
    SUBCASE("two carets on one line") {
        Fixture f("abc\nxyz\ndef");
        f.te.setSelections({caretAt(0, 1), caretAt(0, 2), sel(2, 0, 2, 2)}, 0);
        f.key(Key::C, ctrl());
        CHECK(f.platform.clipboard == "abc\nde");
        f.key(Key::X, ctrl());
        CHECK(f.platform.clipboard == "abc\nde");
        CHECK(f.te.text() == "xyz\nf");
        f.key(Key::V, ctrl());
        CHECK(f.te.text() == "abc\nxyz\ndef");
    }
    SUBCASE("a selection inside a caret's line") {
        Fixture f("abcdef\nxyz");
        f.te.setSelections({caretAt(0, 1), sel(0, 3, 0, 5)}, 0);
        f.key(Key::C, ctrl());
        CHECK(f.platform.clipboard == "abcdef\n");
        f.key(Key::X, ctrl());
        CHECK(f.platform.clipboard == "abcdef\n");
        CHECK(f.te.text() == "xyz");
        f.key(Key::V, ctrl());
        CHECK(f.te.text() == "abcdef\nxyz");
    }
    SUBCASE("a selection ending where a caret's line starts") {
        Fixture f("abc\ndef\nghi\njkl");
        f.te.setSelections({sel(0, 1, 1, 0), caretAt(1, 2), sel(3, 0, 3, 1)}, 0);
        f.key(Key::X, ctrl());
        CHECK(f.te.text() == "aghi\nkl");
        CHECK(f.te.selections().size() == 2);
        f.key(Key::V, ctrl());
        CHECK(f.te.text() == "abc\ndef\nghi\njkl");
    }
}

TEST_CASE("cut then paste restores the text for random selections") {
    std::mt19937 rng(0x2e16);
    auto pick = [&](std::size_t n) { return static_cast<std::size_t>(rng() % n); };
    Fixture f;
    for (int round = 0; round < 300; ++round) {
        // A few lines of a, b and c; the last line holds no caret (a whole-line cut of the last
        // line takes the break before it, so it does not paste back in place).
        const std::size_t lines = 2 + pick(6);
        std::string text;
        for (std::size_t l = 0; l < lines; ++l) {
            if (l) text += '\n';
            const std::size_t len = pick(7);
            for (std::size_t k = 0; k < len; ++k) text += static_cast<char>('a' + pick(3));
        }
        f.te.setText(text);
        const wb::TextDocument& d = f.te.document();
        std::vector<TextSelection> sels;
        const std::size_t n = 1 + pick(5);
        for (std::size_t i = 0; i < n; ++i) {
            const std::size_t l = pick(lines);
            const TextPosition a{l, pick(d.lineLength(l) + 1)};
            if (pick(2) == 0 && l + 1 < lines) {
                sels.push_back({a, a});
            } else {
                const std::size_t l2 = pick(lines);
                const TextPosition b{l2, pick(d.lineLength(l2) + 1)};
                if (a != b) sels.push_back({a, b});
            }
        }
        if (sels.empty()) continue;
        f.te.setSelections(sels, 0);
        const auto before = f.te.selections();
        CAPTURE(text);
        CAPTURE(round);
        f.key(Key::X, ctrl());
        f.key(Key::V, ctrl());
        CHECK(f.te.text() == text);
        // Undo twice restores the selections as well.
        f.key(Key::Z, ctrl());
        f.key(Key::Z, ctrl());
        CHECK(f.te.text() == text);
        CHECK(f.te.selections() == before);
    }
}

TEST_CASE("own whole-line copy pasted at two carets on one line keeps each caret on its line") {
    Fixture f("one\ntwo\nthree");
    f.te.setSelections({caretAt(0, 1), caretAt(2, 1)}, 0);
    f.key(Key::C, ctrl());
    CHECK(f.platform.clipboard == "one\nthree\n");
    f.te.setSelections({caretAt(1, 1), caretAt(1, 2)}, 0);
    f.key(Key::V, ctrl());
    CHECK(f.te.text() == "one\none\nthree\ntwo\nthree");
    CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(3, 1), caretAt(3, 2)});
}

TEST_CASE("a whole-line copy pastes above the caret's line at a single caret too") {
    Fixture f("one\ntwo\nthree");
    f.te.setSelection(caretAt(1, 1));
    f.key(Key::C, ctrl());
    CHECK(f.platform.clipboard == "two\n");
    f.te.setSelection(caretAt(0, 2));
    f.key(Key::V, ctrl());
    CHECK(f.te.text() == "two\none\ntwo\nthree");
    CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(1, 2)});
    // With a selection the line replaces it.
    f.te.setSelection(sel(2, 0, 2, 3));
    f.key(Key::V, ctrl());
    CHECK(f.te.text() == "two\none\ntwo\n\nthree");
}

TEST_CASE("an edit in another view sharing the document maps this view's carets") {
    Fixture f("ab\ncd\nef");
    auto& other = f.col.add<wb::TextEdit>();
    other.setDocument(f.te.sharedDocument());
    f.ctx.update(0);
    f.te.setSelections({caretAt(0, 1), sel(1, 0, 1, 2), caretAt(2, 2)}, 2);
    other.focus();
    other.setSelections({caretAt(0, 0), caretAt(2, 0)}, 0);
    f.ctx.update(0);
    f.type("z\n");
    CHECK(f.te.text() == "z\nab\ncd\nz\nef");
    CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(1, 1), sel(2, 0, 2, 2), caretAt(4, 2)});
    CHECK(f.te.primary() == 2);
    // A removal over this view's selection collapses it to the removal's start, where it merges
    // with the caret there.
    other.setSelection(sel(1, 1, 2, 2));
    f.key(Key::Backspace);
    CHECK(f.te.text() == "z\na\nz\nef");
    CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(1, 1), caretAt(3, 2)});
    CHECK(f.te.primary() == 1);
    CHECK(f.edits == 0);
}

TEST_CASE("selections never overlap after setSelections") {
    Fixture f("abcdefghij");
    f.te.setSelections({sel(0, 4, 0, 2), sel(0, 0, 0, 3), caretAt(0, 7), caretAt(0, 7), sel(0, 8, 0, 9)}, 3);
    CHECK(f.te.selections() == std::vector<TextSelection>{sel(0, 0, 0, 4), caretAt(0, 7), sel(0, 8, 0, 9)});
    CHECK(f.te.primary() == 1);
    // Touching non-empty selections merge; the primary follows its selection.
    f.te.setSelections({sel(0, 5, 0, 6), sel(0, 1, 0, 3), sel(0, 3, 0, 5)}, 1);
    CHECK(f.te.selections() == std::vector<TextSelection>{sel(0, 1, 0, 6)});
    CHECK(f.te.primary() == 0);
    // A caret touching a selection stays apart.
    f.te.setSelections({sel(0, 1, 0, 3), caretAt(0, 3)}, 1);
    CHECK(f.te.selections() == std::vector<TextSelection>{sel(0, 1, 0, 3), caretAt(0, 3)});
    CHECK(f.te.primary() == 1);
}

TEST_CASE("many off-screen carets add no counted work to painting or typing") {
    Fixture f(numberedLines(3000));
    f.te.setWrapMode(wb::WrapMode::Viewport);
    for (int i = 0; i < 40; ++i) f.ctx.update(0);
    f.te.setSelection(caretAt(0, 0));
    f.ctx.update(0);
    f.te.resetStats();
    f.ctx.paintWindow(f.win);
    const std::uint64_t oneCaret = f.te.stats().linesLaidOut + f.te.stats().segmentsShaped;
    std::vector<TextSelection> carets;
    for (std::size_t l = 0; l < 3000; ++l) carets.push_back(caretAt(l, 0));
    f.te.setSelections(carets, 0);
    f.ctx.update(0);
    f.te.resetStats();
    f.ctx.paintWindow(f.win);
    CHECK(f.te.stats().linesLaidOut + f.te.stats().segmentsShaped <= oneCaret);
    // Typing at every caret lays out only the lines in view again.
    f.te.resetStats();
    f.type("x");
    f.ctx.paintWindow(f.win);
    CHECK(f.te.text().substr(0, 9) == "xline 0\nx");
    CHECK(f.te.stats().linesLaidOut <= 30);
    CHECK(f.te.stats().segmentsShaped <= 30);
    // Each change maps only the selections on its line: n carets, n mappings (not n * n / 2).
    CHECK(f.te.stats().selectionsMapped == 3000);
    CHECK(f.te.selections().size() == 3000);
    CHECK(f.te.selections()[2999] == caretAt(2999, 1));
    // Enter at every caret shifts the later carets' lines without mapping them one by one.
    f.te.resetStats();
    f.key(Key::Enter);
    CHECK(f.te.stats().selectionsMapped == 3000);
    CHECK(f.te.document().lineCount() == 6000);
    CHECK(f.te.selections()[2999] == caretAt(5999, 0));
    f.key(Key::Z, ctrl());
    CHECK(f.te.selections()[2999] == caretAt(2999, 1));
}
