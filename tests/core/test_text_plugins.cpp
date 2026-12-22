#include <doctest/doctest.h>

#include <cstddef>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/text_document.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/widgets.hpp"

// MonoTestFont at the theme's size 14: every code point advances 8.4 and a line is 16.8 high.
// The editor's padding is {8, 6, 8, 6}, so in a 600 x 400 window the text box starts at {8, 6}.

namespace {

using wb::EditMerge;
using wb::Key;
using wb::PointerAction;
using wb::PointerType;
using wb::TextEdit;
using wb::TextPosition;
using wb::TextRange;
using wb::TextReplace;
using wb::TextSelection;

constexpr float kCell = 8.4f;
constexpr float kLine = 16.8f;
constexpr float kX = 8, kY = 6;

wb::Vec2 cellMid(std::size_t row, std::size_t col) {
    return {kX + (static_cast<float>(col) + 0.5f) * kCell, kY + (static_cast<float>(row) + 0.5f) * kLine};
}

wb::Modifiers ctrl() { return {.ctrl = true}; }

TextSelection caretAt(std::size_t line, std::size_t column) { return {{line, column}, {line, column}}; }

struct Fixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{600, 400}});
    wb::Column& col = win.root().add<wb::Column>();
    wb::TextEdit& te = col.add<wb::TextEdit>();
    int edits = 0;
    int selectionChanges = 0;

    explicit Fixture(std::string_view text = {}) {
        ctx.setPlatform(&platform);
        ctx.setAppleModifiers(false);  // Ctrl is Primary
        te.setText(text);
        te.layout().stretch = 1;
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
    void compose(std::string s) {
        ctx.queueEvent(win.id(), wb::TextEditingEvent{std::move(s), -1, -1});
        ctx.update(0);
    }
    void press(wb::Vec2 p, wb::Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, p, 0, 0, 1, m});
        ctx.update(0);
        ctx.queueEvent(win.id(), wb::PointerEvent{PointerAction::Up, PointerType::Mouse, p, 0, 0, 0, m});
        ctx.update(0);
    }
    void focus() {
        te.focus();
        ctx.update(0);
    }
};

// A plug-in whose hooks are std::functions (unset: not consumed), counting its calls.
struct Hooks : wb::TextEditPlugin {
    std::function<bool(TextEdit&, const wb::KeyEvent&)> onKey;
    std::function<bool(TextEdit&, std::string_view)> onText;
    std::function<bool(TextEdit&, const wb::PointerEvent&, TextPosition)> onPress;
    std::function<void(TextEdit&)> onEdited, onSelection;
    int attachedCount = 0, detachedCount = 0, keys = 0, texts = 0, presses = 0, editedCount = 0,
        selectionCount = 0;

    void attached(TextEdit&) override { ++attachedCount; }
    void detached(TextEdit&) override { ++detachedCount; }
    bool keyDown(TextEdit& te, const wb::KeyEvent& k) override {
        ++keys;
        return onKey ? onKey(te, k) : false;
    }
    bool textInput(TextEdit& te, std::string_view text) override {
        ++texts;
        return onText ? onText(te, text) : false;
    }
    bool pointerDown(TextEdit& te, const wb::PointerEvent& p, TextPosition at) override {
        ++presses;
        return onPress ? onPress(te, p, at) : false;
    }
    void edited(TextEdit& te) override {
        ++editedCount;
        if (onEdited) onEdited(te);
    }
    void selectionChanged(TextEdit& te) override {
        ++selectionCount;
        if (onSelection) onSelection(te);
    }
};

// A bracket pairer: "(" types "()" with the caret between, ")" over the closer it inserted moves
// past it, and Backspace between a pair it inserted removes both.
struct BracketPairer : wb::TextEditPlugin {
    bool pairOpen = false;  // the caret sits before a closer this plug-in inserted

    bool textInput(TextEdit& te, std::string_view text) override {
        const TextPosition c = te.caret();
        if (text == "(") {
            te.insertText("(");
            const TextPosition at = te.caret();
            te.applyEdits({{{at, at}, ")"}}, {caretAt(at.line, at.column)}, EditMerge::Typing);
            pairOpen = true;
            return true;
        }
        if (text == ")" && pairOpen && te.document().text({c, {c.line, c.column + 1}}) == ")") {
            // Typing over the closer: retyped (an edit of this event, so it joins the typing run),
            // then the caret placed past it.
            te.applyEdits({{{c, {c.line, c.column + 1}}, ")"}}, {}, EditMerge::Typing);
            te.setSelection(caretAt(c.line, c.column + 1));
            pairOpen = false;
            return true;
        }
        return false;
    }
    bool keyDown(TextEdit& te, const wb::KeyEvent& k) override {
        if (k.key != Key::Backspace || !pairOpen) return false;
        const TextPosition c = te.caret();
        if (c.column == 0 || te.document().text({{c.line, c.column - 1}, {c.line, c.column + 1}}) != "()")
            return false;
        te.applyEdits({{{{c.line, c.column - 1}, {c.line, c.column + 1}}, ""}});
        pairOpen = false;
        return true;
    }
};

// Enter keeps each caret line's leading whitespace.
struct IndentKeeper : wb::TextEditPlugin {
    bool keyDown(TextEdit& te, const wb::KeyEvent& k) override {
        if (k.key != Key::Enter || k.mods.ctrl || k.mods.alt || k.mods.super) return false;
        std::vector<TextReplace> edits;
        for (const TextSelection& s : te.selections()) {
            const TextRange r = s.range();
            const std::string line = te.document().lineText(r.start.line);
            std::size_t n = 0;
            while (n < line.size() && n < r.start.column && (line[n] == ' ' || line[n] == '\t')) ++n;
            edits.push_back({r, "\n" + line.substr(0, n)});
        }
        const std::vector<TextRange> done = te.applyEdits(std::move(edits));
        std::vector<TextSelection> carets;
        for (const TextRange& r : done) carets.push_back({r.end, r.end});
        te.setSelections(std::move(carets), te.primary());
        return true;
    }
};

std::string numberedLines(int n) {
    std::string s;
    for (int i = 0; i < n; ++i) {
        if (i) s += '\n';
        s += "line " + std::to_string(i);
    }
    return s;
}

}  // namespace

TEST_CASE("a textInput plug-in pairs a bracket in one undo step with the typing") {
    Fixture f;
    f.te.addPlugin(std::make_shared<BracketPairer>());
    f.focus();
    f.type("f");
    f.type("(");
    CHECK(f.te.text() == "f()");
    CHECK(f.te.caret() == TextPosition{0, 2});
    CHECK(f.edits == 2);
    CHECK(f.te.document().undoCount() == 1);
    f.key(Key::Z, ctrl());
    CHECK(f.te.text().empty());
}

TEST_CASE("typing the closer over an auto-inserted one moves past it") {
    Fixture f;
    f.te.addPlugin(std::make_shared<BracketPairer>());
    f.focus();
    f.type("(");
    f.type("x");
    CHECK(f.te.text() == "(x)");
    f.type(")");
    CHECK(f.te.text() == "(x)");
    CHECK(f.te.caret() == TextPosition{0, 3});
    // Not after a closer typed by hand.
    f.type(")");
    CHECK(f.te.text() == "(x))");
}

TEST_CASE("a skip-over that retypes the closer keeps the typing run one undo step") {
    Fixture f;
    f.te.addPlugin(std::make_shared<BracketPairer>());
    f.focus();
    for (const char* s : {"f", "(", "x", ")", "y"}) f.type(s);
    CHECK(f.te.text() == "f(x)y");
    CHECK(f.te.caret() == TextPosition{0, 5});
    CHECK(f.te.document().undoCount() == 1);
    f.key(Key::Z, ctrl());
    CHECK(f.te.text().empty());
    f.key(Key::Y, ctrl());
    CHECK(f.te.text() == "f(x)y");
    CHECK(f.te.caret() == TextPosition{0, 5});
}

TEST_CASE("Backspace between a pair removes both") {
    Fixture f("a");
    f.te.addPlugin(std::make_shared<BracketPairer>());
    f.focus();
    f.te.setSelection(caretAt(0, 1));
    f.type("(");
    CHECK(f.te.text() == "a()");
    const int before = f.edits;
    f.key(Key::Backspace);
    CHECK(f.te.text() == "a");
    CHECK(f.te.caret() == TextPosition{0, 1});
    CHECK(f.edits == before + 1);
    // The next Backspace is the TextEdit's own.
    f.key(Key::Backspace);
    CHECK(f.te.text().empty());
}

TEST_CASE("an Enter plug-in keeps the indentation at every caret") {
    Fixture f("  a\n\tb");
    f.te.addPlugin(std::make_shared<IndentKeeper>());
    f.focus();
    f.te.setSelections({caretAt(0, 3), caretAt(1, 2)}, 1);
    f.key(Key::Enter);
    CHECK(f.te.text() == "  a\n  \n\tb\n\t");
    REQUIRE(f.te.selections().size() == 2);
    CHECK(f.te.selections()[0] == caretAt(1, 2));
    CHECK(f.te.selections()[1] == caretAt(3, 1));
    CHECK(f.te.primary() == 1);
    CHECK(f.edits == 1);
    f.key(Key::Z, ctrl());
    CHECK(f.te.text() == "  a\n\tb");
    CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(0, 3), caretAt(1, 2)});
    // Redo restores the carets the plug-in placed (its setSelections updated the step).
    f.key(Key::Y, ctrl());
    CHECK(f.te.text() == "  a\n  \n\tb\n\t");
    CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(1, 2), caretAt(3, 1)});
}

TEST_CASE("setSelections after an edit in the same event chooses the primary and the step's carets") {
    Fixture f("ab\ncd");
    auto h = std::make_shared<Hooks>();
    h->onKey = [](TextEdit& te, const wb::KeyEvent& k) {
        if (k.key != Key::F5) return false;
        const std::vector<TextRange> done = te.applyEdits({{{{0, 2}, {0, 2}}, "X"}, {{{1, 2}, {1, 2}}, "Y"}});
        te.setSelections({{done[0].end, done[0].end}, {done[1].end, done[1].end}}, 0);
        return true;
    };
    f.te.addPlugin(h);
    f.focus();
    f.te.setSelections({caretAt(0, 0), caretAt(1, 0)}, 1);
    f.key(Key::F5);
    CHECK(f.te.text() == "abX\ncdY");
    CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(0, 3), caretAt(1, 3)});
    CHECK(f.te.primary() == 0);
    CHECK(f.edits == 1);
    CHECK(f.te.document().undoCount() == 1);
    f.te.undo();
    CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(0, 0), caretAt(1, 0)});
    f.te.redo();
    CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(0, 3), caretAt(1, 3)});
}

TEST_CASE("plug-ins run by priority and the first true consumes") {
    Fixture f("abc");
    std::vector<std::string> log;
    auto a = std::make_shared<Hooks>(), b = std::make_shared<Hooks>(), c = std::make_shared<Hooks>();
    bool cConsumes = false;
    a->onKey = [&](TextEdit&, const wb::KeyEvent&) { log.push_back("a"); return false; };
    b->onKey = [&](TextEdit&, const wb::KeyEvent&) { log.push_back("b"); return false; };
    c->onKey = [&](TextEdit&, const wb::KeyEvent&) { log.push_back("c"); return cConsumes; };
    f.te.addPlugin(a).addPlugin(b, 10).addPlugin(c, 10);
    REQUIRE(f.te.plugins().size() == 3);
    CHECK(f.te.plugins()[0] == b);
    CHECK(f.te.plugins()[1] == c);
    CHECK(f.te.plugins()[2] == a);
    f.focus();
    f.te.setSelection(caretAt(0, 0));
    f.key(Key::Right);
    CHECK(log == std::vector<std::string>{"b", "c", "a"});
    CHECK(f.te.caret() == TextPosition{0, 1});
    log.clear();
    cConsumes = true;
    f.key(Key::Right);
    CHECK(log == std::vector<std::string>{"b", "c"});
    CHECK(f.te.caret() == TextPosition{0, 1});  // consumed: the TextEdit did not move
}

TEST_CASE("keyDown is not called while composing") {
    Fixture f;
    auto h = std::make_shared<Hooks>();
    f.te.addPlugin(h);
    f.focus();
    f.key(Key::Left);
    CHECK(h->keys == 1);
    f.compose("ka");
    f.key(Key::Left);
    f.key(Key::Enter);
    CHECK(h->keys == 1);
    // Not while unfocused either.
    f.compose("");
    f.win.clearFocus();
    f.ctx.update(0);
    f.key(Key::Left);
    CHECK(h->keys == 1);
}

TEST_CASE("textInput sees IME commits") {
    Fixture f;
    auto h = std::make_shared<Hooks>();
    std::vector<std::string> seen;
    h->onText = [&](TextEdit&, std::string_view t) {
        seen.emplace_back(t);
        return false;
    };
    f.te.addPlugin(h);
    f.focus();
    f.compose("か");
    CHECK(seen.empty());  // a composition is not typed text
    f.type("か");
    CHECK(seen == std::vector<std::string>{"か"});
    CHECK(f.te.text() == "か");
    // A consumed commit inserts nothing.
    h->onText = [&](TextEdit&, std::string_view t) {
        seen.emplace_back(t);
        return true;
    };
    f.compose("き");
    f.type("き");
    CHECK(seen.size() == 2);
    CHECK(f.te.text() == "か");
    CHECK_FALSE(f.te.composing());
}

TEST_CASE("pointerDown with Primary is offered before the caret moves") {
    Fixture f(numberedLines(4));
    auto h = std::make_shared<Hooks>();
    std::vector<TextPosition> seen;
    h->onPress = [&](TextEdit&, const wb::PointerEvent& p, TextPosition at) {
        seen.push_back(at);
        return p.mods.ctrl;  // Primary+click is the plug-in's (go to definition)
    };
    f.te.addPlugin(h);
    f.te.setSelection(caretAt(0, 0));
    f.press(cellMid(2, 3), ctrl());
    REQUIRE(seen.size() == 1);
    CHECK(seen[0] == TextPosition{2, 3});
    CHECK(f.te.caret() == TextPosition{0, 0});  // consumed: the caret did not move
    f.press(cellMid(1, 2));
    REQUIRE(seen.size() == 2);
    CHECK(seen[1] == TextPosition{1, 2});
    CHECK(f.te.caret() == TextPosition{1, 2});
}

TEST_CASE("the edited hook runs once per event before the edited signal") {
    Fixture f("xyz");
    std::vector<std::string> log;
    auto h = std::make_shared<Hooks>();
    h->onEdited = [&](TextEdit&) { log.push_back("edited hook"); };
    h->onSelection = [&](TextEdit&) { log.push_back("selection hook"); };
    f.te.addPlugin(h);
    f.te.onSelectionChanged([&] { log.push_back("selection signal"); });
    f.te.onEdited([&] { log.push_back("edited signal"); });
    f.focus();
    f.type("ab");
    CHECK(log == std::vector<std::string>{"edited hook", "selection hook", "selection signal", "edited signal"});
    log.clear();
    f.key(Key::Left);
    CHECK(log == std::vector<std::string>{"selection hook", "selection signal"});
    log.clear();
    // The public edit commands: the hooks, then edited.
    f.te.undo();
    CHECK(log == std::vector<std::string>{"edited hook", "edited signal"});
    log.clear();
    f.te.setReadOnly(true);  // read-only still calls selectionChanged
    f.key(Key::Right);
    CHECK(log == std::vector<std::string>{"selection hook", "selection signal"});
}

TEST_CASE("an edit from the edited hook joins the event's edit") {
    Fixture f("x");
    auto h = std::make_shared<Hooks>();
    // After an Enter, the hook indents the new line.
    h->onEdited = [&](TextEdit& te) {
        const TextPosition c = te.caret();
        if (c.column == 0 && c.line > 0) te.insertText("  ");
    };
    f.te.addPlugin(h);
    f.focus();
    f.te.setSelection(caretAt(0, 1));
    f.key(Key::Enter);
    CHECK(f.te.text() == "x\n  ");
    CHECK(f.te.caret() == TextPosition{1, 2});
    CHECK(f.edits == 1);
    CHECK(h->editedCount == 1);  // not called again for its own edit
    CHECK(f.te.document().undoCount() == 1);
    f.key(Key::Z, ctrl());
    CHECK(f.te.text() == "x");
    CHECK(f.te.caret() == TextPosition{0, 1});
}

TEST_CASE("a typing run with a plug-in edit after each letter is one undo step") {
    Fixture f;
    auto h = std::make_shared<Hooks>();
    h->onEdited = [&](TextEdit& te) {
        const TextPosition c = te.caret();
        te.applyEdits({{{c, c}, "#"}});
        te.applyEdits({{{c, {c.line, c.column + 1}}, ""}});
    };
    f.te.addPlugin(h);
    f.focus();
    f.type("a");
    f.type("b");
    f.type("c");
    CHECK(f.te.text() == "abc");
    CHECK(f.te.caret() == TextPosition{0, 3});
    CHECK(f.edits == 3);
    CHECK(f.te.document().undoCount() == 1);
    f.key(Key::Z, ctrl());
    CHECK(f.te.text().empty());
}

TEST_CASE("typeText by code emits edited once and applyEdits and insertText by code emit nothing") {
    Fixture f;
    auto h = std::make_shared<Hooks>();
    std::vector<std::string> seen;
    h->onText = [&](TextEdit&, std::string_view t) {
        seen.emplace_back(t);
        return false;
    };
    f.te.addPlugin(h);
    f.te.typeText("a\x01" "b");  // typed text: the control character is dropped
    CHECK(f.te.text() == "ab");
    CHECK(seen == std::vector<std::string>{"ab"});
    CHECK(f.edits == 1);
    CHECK(h->editedCount == 1);
    CHECK(f.selectionChanges == 0);  // by code
    f.te.insertText("c");
    CHECK(f.te.text() == "abc");
    CHECK(f.te.caret() == TextPosition{0, 3});
    f.te.applyEdits({{{{0, 0}, {0, 0}}, "d"}});
    CHECK(f.te.text() == "dabc");
    CHECK(f.edits == 1);
    CHECK(h->editedCount == 1);
    CHECK(seen.size() == 1);  // insertText skips the textInput hooks
    // The next input event emits only its own edited.
    f.focus();
    f.key(Key::Left);
    CHECK(f.edits == 1);
    f.type("e");
    CHECK(f.edits == 2);
}

TEST_CASE("applyEdits by code emits nothing and is one undo step") {
    Fixture f(numberedLines(50));
    f.te.setSelection(caretAt(10, 5));
    std::vector<TextReplace> edits;
    for (std::size_t i = 0; i < 50; ++i) edits.push_back({{{i, 0}, {i, 4}}, "LINE"});
    const std::vector<TextRange> done = f.te.applyEdits(std::move(edits));
    REQUIRE(done.size() == 50);
    CHECK(done[49] == TextRange{{49, 0}, {49, 4}});
    CHECK(f.te.document().lineText(0) == "LINE 0");
    CHECK(f.te.document().lineText(49) == "LINE 49");
    CHECK(f.te.caret() == TextPosition{10, 5});
    CHECK(f.edits == 0);
    CHECK(f.selectionChanges == 0);
    CHECK(f.te.document().undoCount() == 1);
    f.te.undo();
    CHECK(f.te.text() == numberedLines(50));
}

TEST_CASE("applyEdits sets the given selections after the edit") {
    Fixture f("abc");
    f.te.setSelection(caretAt(0, 0));
    f.te.applyEdits({{{{0, 3}, {0, 3}}, "d"}}, {caretAt(0, 4), caretAt(0, 1)});
    CHECK(f.te.text() == "abcd");
    REQUIRE(f.te.selections().size() == 2);
    CHECK(f.te.selections()[0] == caretAt(0, 1));
    CHECK(f.te.selections()[1] == caretAt(0, 4));
    CHECK(f.te.primary() == 1);  // index 0 was the caret at 4, now sorted second
    f.te.undo();
    CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(0, 0)});
    f.te.redo();
    CHECK(f.te.selections().size() == 2);
}

TEST_CASE("applyEdits is refused in read-only mode") {
    Fixture f("abc");
    auto h = std::make_shared<Hooks>();
    f.te.addPlugin(h);
    f.te.setReadOnly(true);
    CHECK(f.te.applyEdits({{{{0, 0}, {0, 0}}, "x"}}).empty());
    f.te.insertText("y");
    f.te.typeText("z");
    CHECK(f.te.text() == "abc");
    CHECK(h->texts == 0);
    CHECK(f.edits == 0);
    // keyDown is still offered.
    f.focus();
    f.key(Key::Right);
    CHECK(h->keys == 1);
}

TEST_CASE("applyEdits with overlapping ranges throws and changes nothing") {
    Fixture f("abcdef");
    f.te.setSelection(caretAt(0, 1));
    CHECK_THROWS_AS(f.te.applyEdits({{{{0, 0}, {0, 3}}, "x"}, {{{0, 2}, {0, 4}}, "y"}}), std::invalid_argument);
    CHECK(f.te.text() == "abcdef");
    CHECK(f.te.caret() == TextPosition{0, 1});
    CHECK_FALSE(f.te.document().canUndo());
    // From a keyDown hook: it propagates out of the event, and the next key works.
    auto h = std::make_shared<Hooks>();
    h->onKey = [](TextEdit& te, const wb::KeyEvent& k) {
        if (k.key != Key::F5) return false;
        te.applyEdits({{{{0, 0}, {0, 3}}, "x"}, {{{0, 1}, {0, 2}}, "y"}});
        return true;
    };
    f.te.addPlugin(h);
    f.focus();
    CHECK_THROWS_AS(f.key(Key::F5), std::invalid_argument);
    CHECK(f.te.text() == "abcdef");
    f.type("z");
    CHECK(f.te.text() == "azbcdef");
    CHECK(f.edits == 1);
}

TEST_CASE("applyEdits with Join outside an input event records as Never") {
    Fixture f;
    f.focus();
    f.type("a");
    REQUIRE(f.te.document().undoCount() == 1);
    f.te.applyEdits({{{{0, 1}, {0, 1}}, "b"}}, {}, EditMerge::Join);
    CHECK(f.te.text() == "ab");
    CHECK(f.te.document().undoCount() == 2);
    f.te.undo();
    CHECK(f.te.text() == "a");
    // insertText likewise.
    f.te.insertText("c", EditMerge::Join);
    CHECK(f.te.document().undoCount() == 2);
}

TEST_CASE("a throwing keyDown propagates and the next key works") {
    Fixture f("abc");
    auto h = std::make_shared<Hooks>();
    h->onKey = [](TextEdit& te, const wb::KeyEvent& k) {
        if (k.key == Key::F5) throw std::runtime_error("plug-in failed");
        if (k.key == Key::F6) {
            te.insertText("x");  // an edit, then a throw: the event ends without edited
            throw std::runtime_error("plug-in failed after an edit");
        }
        return false;
    };
    f.te.addPlugin(h);
    f.focus();
    f.te.setSelection(caretAt(0, 3));
    CHECK_THROWS_AS(f.key(Key::F5), std::runtime_error);
    f.key(Key::Left);
    CHECK(f.te.caret() == TextPosition{0, 2});
    f.type("d");
    CHECK(f.te.text() == "abdc");
    CHECK(f.edits == 1);
    CHECK_THROWS_AS(f.key(Key::F6), std::runtime_error);
    CHECK(f.te.text() == "abdxc");
    CHECK(f.edits == 1);
    f.key(Key::Left);
    CHECK(f.edits == 2);  // the failed event's edited is owed to the next event, not lost
    f.type("e");
    CHECK(f.edits == 3);
    f.key(Key::Z, ctrl());
    CHECK(f.te.text() == "abdxc");
}

TEST_CASE("an edit from a selectionChanged hook during auto-scroll is an event edit") {
    Fixture f(numberedLines(100));
    auto h = std::make_shared<Hooks>();
    bool armed = false;
    h->onSelection = [&](TextEdit& te) {
        if (!armed) return;
        armed = false;
        te.applyEdits({{{{99, 0}, {99, 0}}, "#"}});
    };
    f.te.addPlugin(h);
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, cellMid(0, 1), 0, 0, 1, {}});
    f.ctx.update(0);
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Move, PointerType::Mouse, {kX + 3 * kCell, 396}, 0, 0, 0, {}});
    f.ctx.update(0);
    const int selectionsBefore = f.selectionChanges;
    armed = true;
    REQUIRE(f.ctx.timeUntilNextTimer());
    for (int i = 0; i < 4; ++i) f.ctx.update(0.05);
    CHECK(f.selectionChanges > selectionsBefore);
    CHECK(f.te.document().lineText(99) == "#line 99");
    CHECK(f.edits == 1);  // the auto-scroll step is an input event: its hook's edit emits edited
}

TEST_CASE("setSelections in an event that recorded no edit ends the typing run") {
    Fixture f("");
    auto h = std::make_shared<Hooks>();
    h->onPress = [](TextEdit& te, const wb::PointerEvent& p, TextPosition) {
        if (!p.mods.ctrl) return false;
        te.setSelection(caretAt(0, 0));  // a plug-in's own caret move, no edit
        return true;
    };
    f.te.addPlugin(h);
    f.focus();
    f.type("a");
    f.type("b");
    REQUIRE(f.te.document().undoCount() == 1);
    f.press(cellMid(0, 1), ctrl());
    CHECK(f.te.caret() == TextPosition{0, 0});
    f.type("c");
    CHECK(f.te.text() == "cab");
    CHECK(f.te.document().undoCount() == 2);
    f.key(Key::Z, ctrl());
    CHECK(f.te.text() == "ab");
}

TEST_CASE("a plug-in removing itself from textInput is safe") {
    Fixture f;
    int texts = 0, detached = 0, laterTexts = 0;
    struct SelfRemover : wb::TextEditPlugin {
        int* texts;
        int* detachedCount;
        bool textInput(TextEdit& te, std::string_view) override {
            ++*texts;
            CHECK(te.removePlugin(*this));
            return false;
        }
        void detached(TextEdit&) override { ++*detachedCount; }
    };
    auto later = std::make_shared<Hooks>();
    later->onText = [&](TextEdit&, std::string_view) {
        ++laterTexts;
        return false;
    };
    {
        auto r = std::make_shared<SelfRemover>();
        r->texts = &texts;
        r->detachedCount = &detached;
        f.te.addPlugin(r, 5);
    }  // the TextEdit holds the only reference
    f.te.addPlugin(later);
    f.focus();
    f.type("a");
    CHECK(f.te.text() == "a");
    CHECK(texts == 1);
    CHECK(detached == 1);
    CHECK(laterTexts == 1);  // the rest of the snapshot still runs
    f.type("b");
    CHECK(texts == 1);
    CHECK(laterTexts == 2);
    CHECK(f.te.plugins().size() == 1);
    CHECK(f.te.removePlugin(*later));
    CHECK(later->detachedCount == 1);
    CHECK_FALSE(f.te.removePlugin(*later));
}

TEST_CASE("a plug-in removed by an earlier one is not called again in the event") {
    Fixture f;
    auto first = std::make_shared<Hooks>(), second = std::make_shared<Hooks>();
    first->onKey = [&](TextEdit& te, const wb::KeyEvent&) {
        te.removePlugin(*second);
        return false;
    };
    f.te.addPlugin(first, 1).addPlugin(second);
    f.focus();
    f.key(Key::Left);
    CHECK(first->keys == 1);
    CHECK(second->keys == 0);
    CHECK(second->detachedCount == 1);
}

TEST_CASE("removing the TextEdit from a hook is safe") {
    SUBCASE("keyDown") {
        Fixture f("abc");
        auto h = std::make_shared<Hooks>();
        h->onKey = [&](TextEdit& te, const wb::KeyEvent&) {
            te.remove();
            return false;
        };
        f.te.addPlugin(h);
        f.focus();
        f.key(Key::Right);
        CHECK(f.col.children().empty());
    }
    SUBCASE("textInput") {
        Fixture f;
        auto h = std::make_shared<Hooks>();
        h->onText = [&](TextEdit& te, std::string_view) {
            te.remove();
            return false;
        };
        f.te.addPlugin(h);
        f.focus();
        f.type("a");
        CHECK(f.col.children().empty());
    }
    SUBCASE("pointerDown") {
        Fixture f("abc");
        auto h = std::make_shared<Hooks>();
        h->onPress = [&](TextEdit& te, const wb::PointerEvent&, TextPosition) {
            te.remove();
            return false;
        };
        f.te.addPlugin(h);
        f.press(cellMid(0, 1));
        CHECK(f.col.children().empty());
    }
    SUBCASE("edited and selectionChanged") {
        Fixture f;
        auto h = std::make_shared<Hooks>();
        h->onEdited = [&](TextEdit& te) { te.remove(); };
        h->onSelection = [&](TextEdit& te) { te.remove(); };
        f.te.addPlugin(h);
        f.focus();
        f.type("a");
        CHECK(f.col.children().empty());
    }
    SUBCASE("typeText by code") {
        Fixture f;
        auto h = std::make_shared<Hooks>();
        h->onText = [&](TextEdit& te, std::string_view) {
            te.remove();
            return false;
        };
        h->onEdited = [&](TextEdit& te) { te.remove(); };
        f.te.addPlugin(h);
        f.te.typeText("a");
        f.ctx.update(0);
        CHECK(f.col.children().empty());
    }
    SUBCASE("attached and detached") {
        Fixture f;
        struct Remover : wb::TextEditPlugin {
            void attached(TextEdit& te) override { te.remove(); }
            void detached(TextEdit& te) override { te.remove(); }
        };
        auto r = std::make_shared<Remover>();
        f.te.addPlugin(r);
        f.ctx.update(0);
        CHECK(f.col.children().empty());
        Fixture g;
        g.te.addPlugin(std::make_shared<Hooks>());
        struct Quiet : wb::TextEditPlugin {
            void detached(TextEdit& te) override { te.remove(); }
        };
        auto q = std::make_shared<Quiet>();
        g.te.addPlugin(q);
        CHECK(g.te.removePlugin(*q));
        g.ctx.update(0);
        CHECK(g.col.children().empty());
    }
}

TEST_CASE("typeText from textInput throws a logic error") {
    Fixture f;
    auto h = std::make_shared<Hooks>();
    h->onText = [](TextEdit& te, std::string_view t) {
        if (t == "a") te.typeText("x");
        return false;
    };
    f.te.addPlugin(h);
    f.focus();
    CHECK_THROWS_AS(f.type("a"), std::logic_error);
    CHECK(f.te.text().empty());
    f.type("b");
    CHECK(f.te.text() == "b");
    CHECK(f.edits == 1);
    // typeText from keyDown is the typing path (its textInput hooks run).
    h->onKey = [](TextEdit& te, const wb::KeyEvent& k) {
        if (k.key != Key::F5) return false;
        te.typeText("c");
        return true;
    };
    f.key(Key::F5);
    CHECK(f.te.text() == "bc");
    CHECK(h->texts == 3);
    CHECK(f.edits == 2);  // one per event
}

TEST_CASE("adding a plug-in twice throws") {
    Fixture f;
    auto h = std::make_shared<Hooks>();
    f.te.addPlugin(h);
    CHECK_THROWS_AS(f.te.addPlugin(h, 3), std::logic_error);
    CHECK_THROWS_AS(f.te.addPlugin(nullptr), std::invalid_argument);
    CHECK(h->attachedCount == 1);
    CHECK(f.te.plugins().size() == 1);
    // A throwing attached leaves the plug-in out.
    struct Refuses : wb::TextEditPlugin {
        void attached(TextEdit&) override { throw std::runtime_error("no"); }
    };
    CHECK_THROWS_AS(f.te.addPlugin(std::make_shared<Refuses>()), std::runtime_error);
    CHECK(f.te.plugins().size() == 1);
}

TEST_CASE("runAsInputEvent runs code as an input event") {
    SUBCASE("one edited, joined to the typing run with Typing, the caret revealed") {
        std::string text;
        for (int i = 0; i < 100; ++i) text += "line\n";
        Fixture f(text);
        f.focus();
        f.te.setSelection(caretAt(0, 4));
        f.type(" ");
        f.type("r");
        f.type("e");
        REQUIRE(f.edits == 3);
        const int selections = f.selectionChanges;
        f.te.runAsInputEvent([&] {
            f.te.applyEdits({{{{0, 5}, {0, 7}}, "result"}}, {caretAt(0, 11)}, EditMerge::Typing);
            f.te.runAsInputEvent([&] {  // nested: the same event
                f.te.applyEdits({{{{90, 0}, {90, 0}}, "x"}}, {caretAt(90, 1)}, EditMerge::Typing);
            });
        });
        CHECK(f.edits == 4);
        CHECK(f.selectionChanges == selections + 1);
        CHECK(f.te.document().lineText(0) == "line result");
        f.ctx.update(0);
        CHECK(f.te.rectAt({90, 1}).has_value());  // revealed
        // The accept joined the typing run (the nested edit joined the event's step).
        f.te.undo();
        CHECK(f.te.document().lineText(0) == "line");
        CHECK(f.te.document().lineText(90) == "line");
    }
    SUBCASE("nothing changed: nothing emitted") {
        Fixture f("abc");
        f.te.runAsInputEvent([] {});
        CHECK(f.edits == 0);
        f.te.runAsInputEvent({});  // empty: a no-op
        CHECK(f.edits == 0);
    }
    SUBCASE("the TextEdit removed inside is safe") {
        Fixture f("abc");
        f.focus();
        f.te.runAsInputEvent([&] {
            f.te.applyEdits({{{{0, 0}, {0, 0}}, "x"}}, {caretAt(0, 1)}, EditMerge::Typing);
            f.te.remove();
        });
        f.ctx.update(0);
        CHECK(f.col.children().empty());
    }
}
