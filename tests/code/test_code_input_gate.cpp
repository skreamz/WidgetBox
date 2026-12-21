#include <doctest/doctest.h>

#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include "highlight_fixture.hpp"
#include "widgetbox/code.hpp"
#include "widgetbox/input_filter.hpp"

// TextEdit's edit gate against structured edits (plug-ins, formatters, completions): they are
// atomic, never filtered or trimmed, and refused only when they grow the text past the max length
// or the validator refuses the result.

namespace {

using wb::Key;
using wb::TextPosition;

struct Ed : wb::code::test::Fixture {
    int rejections = 0;
    explicit Ed(std::string_view text) : Fixture(text) { te.rejected.connect([this] { ++rejections; }); }
    void key(Key k, wb::Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, m});
        ctx.update(0);
    }
    void lineCommands() { te.addPlugin(std::make_shared<wb::code::LineCommandsPlugin>(wb::code::cppLexer()), 30); }
};

}  // namespace

TEST_CASE("gate: moving lines in a document already past the max length keeps every line") {
    Ed f("aaaa\nbbbb");
    f.lineCommands();
    f.caret({1, 0});
    f.te.setMaxLength(5);
    f.key(Key::Up, {.alt = true});
    CHECK(f.te.text() == "bbbb\naaaa");  // the same length: allowed, nothing lost
    CHECK(f.rejections == 0);
}

TEST_CASE("gate: moving lines never runs the character filter over the moved text") {
    Ed f("a b\nc d");
    f.lineCommands();
    f.caret({1, 0});
    f.te.setInputFilter([](char32_t c) { return c != U' '; });
    f.key(Key::Up, {.alt = true});
    CHECK(f.te.text() == "c d\na b");
    CHECK(f.rejections == 0);
}

TEST_CASE("gate: duplicating lines under a no-spaces filter is allowed and unchanged") {
    Ed f("a b");
    f.lineCommands();
    f.caret({0, 1});
    f.te.setInputFilter(wb::InputFilter::noWhitespace());
    f.key(Key::D, {.shift = true, .ctrl = true});
    CHECK(f.te.text() == "a b\na b");
    CHECK(f.rejections == 0);
}

TEST_CASE("gate: a formatter-like replacement past the max length is refused whole") {
    Ed f("x{a;b;}");
    f.caret({0, 7});
    f.te.setMaxLength(9);
    f.te.runAsInputEvent([&] { f.te.applyEdits({{{{0, 1}, {0, 7}}, "{ a; b; }"}}, {}, wb::EditMerge::Never); });
    CHECK(f.te.text() == "x{a;b;}");  // not cut to "x{ a; b; "
    CHECK(f.rejections == 1);
    f.te.setMaxLength(10);
    f.te.runAsInputEvent([&] { f.te.applyEdits({{{{0, 1}, {0, 7}}, "{ a; b; }"}}, {}, wb::EditMerge::Never); });
    CHECK(f.te.text() == "x{ a; b; }");
}

TEST_CASE("gate: Enter with AutoIndent near the max length is refused whole, the caret unchanged") {
    Ed f("{ab");
    f.te.setIndentUsingSpaces(true, 4);
    f.te.addPlugin(std::make_shared<wb::code::AutoIndentPlugin>(wb::code::cppLexer()), 40);
    f.caret({0, 1});
    f.te.setMaxLength(6);  // room for "\n" and two spaces, not four
    f.key(Key::Enter);
    CHECK(f.te.text() == "{ab");
    REQUIRE(f.te.selections().size() == 1);
    CHECK(f.te.selections().front().caret == TextPosition{0, 1});
    CHECK(f.te.selections().front().anchor == TextPosition{0, 1});
    CHECK(f.rejections == 1);
}

TEST_CASE("gate: a completion insert near the max length is refused, not trimmed") {
    Ed f("pr xyz");
    f.caret({0, 2});
    f.te.setMaxLength(8);  // room for two more
    f.te.runAsInputEvent([&] {
        f.te.applyEdits({{{{0, 0}, {0, 2}}, "printf"}}, {{{0, 6}, {0, 6}}}, wb::EditMerge::Typing);
    });
    CHECK(f.te.text() == "pr xyz");  // not "prin xyz"
    CHECK(f.te.selections().front().caret == TextPosition{0, 2});  // its selectionsAfter not applied
    CHECK(f.rejections == 1);
}

TEST_CASE("gate: a structured edit the validator refuses changes nothing") {
    Ed f("a b\nc d");
    f.lineCommands();
    f.caret({1, 0});
    f.te.setValidator([](std::string_view s) { return s.substr(0, 1) == "a"; });
    f.key(Key::Up, {.alt = true});
    CHECK(f.te.text() == "a b\nc d");
    CHECK(f.te.selections().front().caret == TextPosition{1, 0});
    CHECK(f.rejections == 1);
}
