#include <doctest/doctest.h>

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "highlight_fixture.hpp"
#include "widgetbox/code.hpp"

// The editing plug-ins (Task 6), driven by real input through ctx.queueEvent, as the 2e-2
// contract test does.

namespace {

using wb::Key;
using wb::Modifiers;
using wb::TextPosition;
using wb::TextSelection;
using wb::code::AutoIndentPlugin;
using wb::code::cppLexer;
using wb::code::csharpLexer;
using wb::code::Highlighter;
using wb::code::LexContext;
using wb::code::Lexer;
using wb::code::LineCommandsPlugin;
using wb::code::luaLexer;
using wb::code::PairingPlugin;
using wb::code::pythonLexer;

TextSelection caretAt(std::size_t line, std::size_t column) { return {{line, column}, {line, column}}; }
TextSelection sel(TextPosition anchor, TextPosition caret) { return {anchor, caret}; }

constexpr Modifiers kPrimary{.ctrl = true};
constexpr Modifiers kPrimaryShift{.shift = true, .ctrl = true};
constexpr Modifiers kAlt{.alt = true};

struct Ed : wb::code::test::Fixture {
    explicit Ed(std::string_view text) : Fixture(text) {}
    void key(Key k, Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, m});
        ctx.update(0);
    }
    // One TextInputEvent.
    void type(std::string s) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{std::move(s)});
        ctx.update(0);
    }
    // One TextInputEvent per byte (ASCII), as typing does.
    void typeEach(std::string_view s) {
        for (const char c : s) type(std::string(1, c));
    }
    void undo() { key(Key::Z, kPrimary); }
    void select(std::vector<TextSelection> s, std::size_t primary = 0) {
        te.focus();
        te.setSelections(std::move(s), primary);
        ctx.update(0);
    }
    std::string line(std::size_t n) const { return te.document().lineText(n); }
    // The three plug-ins at CodeEditor's priorities.
    void plugins(std::shared_ptr<const Lexer> lexer, Highlighter* h = nullptr) {
        te.addPlugin(std::make_shared<PairingPlugin>(lexer, h), 50);
        te.addPlugin(std::make_shared<AutoIndentPlugin>(lexer, h), 40);
        te.addPlugin(std::make_shared<LineCommandsPlugin>(lexer, h), 30);
    }
};

int indentOf(const Lexer& lexer, std::string_view line, wb::code::LexState in = 0) {
    LexContext ctx;
    return lexer.indentChange(line, in, ctx);
}

}  // namespace

// ---- auto-indent ---------------------------------------------------------------------------------

TEST_CASE("Enter keeps the indent and indents after an opener") {
    Ed f("  if (x) {");
    f.plugins(cppLexer());
    SUBCASE("space units") {
        f.te.setIndentUsingSpaces(true, 4);
        f.caret({0, 10});
        f.key(Key::Enter);
        CHECK(f.te.text() == "  if (x) {\n      ");
        CHECK(f.te.caret() == TextPosition{1, 6});
        // A plain line keeps its indent.
        f.typeEach("y;");
        f.key(Key::Enter);
        CHECK(f.line(2) == "      ");
        CHECK(f.te.caret() == TextPosition{2, 6});
        // Each Enter is one undo step.
        f.undo();
        CHECK(f.te.text() == "  if (x) {\n      y;");
        CHECK(f.te.caret() == TextPosition{1, 8});
    }
    SUBCASE("tab units") {
        f.te.setIndentUsingSpaces(false);
        f.caret({0, 10});
        f.key(Key::Enter);
        CHECK(f.te.text() == "  if (x) {\n\t");  // not "  \t": one style
        CHECK(f.te.caret() == TextPosition{1, 1});
    }
    SUBCASE("a selection is replaced") {
        f.te.setIndentUsingSpaces(true, 4);
        f.select({sel({0, 10}, {0, 4})});
        f.key(Key::Enter);
        CHECK(f.te.text() == "  if\n  ");
        CHECK(f.te.caret() == TextPosition{1, 2});
    }
    SUBCASE("a line inside a block comment, known through the Highlighter") {
        f.te.setText("/*\n  x {");
        f.te.setIndentUsingSpaces(true, 4);
        Highlighter h(f.te, cppLexer());
        f.te.removePlugin(*f.te.plugins()[1]);  // the auto-indent without a Highlighter
        f.te.addPlugin(std::make_shared<AutoIndentPlugin>(cppLexer(), &h), 40);
        f.finish(h);
        f.caret({1, 5});
        f.key(Key::Enter);
        CHECK(f.line(2) == "  ");
    }
    SUBCASE("inside the indent") {
        f.te.setIndentUsingSpaces(true, 4);
        f.caret({0, 1});
        f.key(Key::Enter);
        CHECK(f.te.text() == " \n  if (x) {");
        CHECK(f.te.caret() == TextPosition{1, 1});
    }
}

TEST_CASE("Enter after { at two carets indents both") {
    Ed f("a {\nb {");
    f.te.setIndentUsingSpaces(true, 4);
    f.plugins(cppLexer());
    f.select({caretAt(0, 3), caretAt(1, 3)}, 1);
    f.key(Key::Enter);
    CHECK(f.te.text() == "a {\n    \nb {\n    ");
    REQUIRE(f.te.selections().size() == 2);
    CHECK(f.te.selections()[0] == caretAt(1, 4));
    CHECK(f.te.selections()[1] == caretAt(3, 4));
    CHECK(f.te.primary() == 1);
    f.undo();
    CHECK(f.te.text() == "a {\nb {");
    REQUIRE(f.te.selections().size() == 2);
    CHECK(f.te.selections()[0] == caretAt(0, 3));
    CHECK(f.te.selections()[1] == caretAt(1, 3));
}

TEST_CASE("Enter between braces puts the closer on its own line") {
    SUBCASE("typed text") {
        Ed f("  f() {}");
        f.te.setIndentUsingSpaces(true, 4);
        f.plugins(cppLexer());
        f.caret({0, 7});
        f.key(Key::Enter);
        CHECK(f.te.text() == "  f() {\n      \n  }");
        CHECK(f.te.caret() == TextPosition{1, 6});
        f.undo();
        CHECK(f.te.text() == "  f() {}");
        CHECK(f.te.caret() == TextPosition{0, 7});
    }
    SUBCASE("a pair the pairer inserted, at two carets") {
        Ed f("a\nb");
        f.te.setIndentUsingSpaces(true, 2);
        f.plugins(cppLexer());
        f.select({caretAt(0, 1), caretAt(1, 1)});
        f.type("[");
        CHECK(f.te.text() == "a[]\nb[]");
        f.key(Key::Enter);
        CHECK(f.te.text() == "a[\n  \n]\nb[\n  \n]");
        REQUIRE(f.te.selections().size() == 2);
        CHECK(f.te.selections()[0] == caretAt(1, 2));
        CHECK(f.te.selections()[1] == caretAt(4, 2));
    }
}

TEST_CASE("typing a closer on a blank line dedents it") {
    SUBCASE("C++ brace") {
        Ed f("{\n    x;\n    ");
        f.te.setIndentUsingSpaces(true, 4);
        f.plugins(cppLexer());
        f.caret({2, 4});
        f.type("}");
        CHECK(f.line(2) == "}");
        CHECK(f.te.caret() == TextPosition{2, 1});
        f.undo();
        CHECK(f.line(2) == "    ");
    }
    SUBCASE("a line already one unit left is kept") {
        Ed f("    {\n        x;\n    ");
        f.te.setIndentUsingSpaces(true, 4);
        f.plugins(cppLexer());
        f.caret({2, 4});
        f.type("}");
        CHECK(f.line(2) == "    }");
    }
    SUBCASE("only whitespace before the caret") {
        Ed f("{\n    x;\n    y");
        f.te.setIndentUsingSpaces(true, 4);
        f.plugins(cppLexer());
        f.caret({2, 5});
        f.type("}");
        CHECK(f.line(2) == "    y}");
    }
    SUBCASE("Lua end on a following space, else on Enter") {
        Ed f("if a then\n    b\n    ");
        f.te.setIndentUsingSpaces(true, 4);
        f.plugins(luaLexer());
        f.caret({2, 4});
        f.typeEach("end");
        CHECK(f.line(2) == "    end");  // not yet: the word may go on
        f.type(" ");
        CHECK(f.line(2) == "end ");
        CHECK(f.te.caret() == TextPosition{2, 4});
    }
    SUBCASE("Lua else and until on Enter") {
        Ed f("if a then\n    b\n    ");
        f.te.setIndentUsingSpaces(true, 4);
        f.plugins(luaLexer());
        f.caret({2, 4});
        f.typeEach("else");
        f.key(Key::Enter);
        CHECK(f.line(2) == "else");
        CHECK(f.line(3) == "    ");
        CHECK(f.te.caret() == TextPosition{3, 4});
        f.typeEach("c");
        f.key(Key::Enter);
        f.typeEach("end");
        f.key(Key::Enter);
        CHECK(f.te.text() == "if a then\n    b\nelse\n    c\nend\n");
        Ed g("repeat\n    b\n    ");
        g.te.setIndentUsingSpaces(true, 4);
        g.plugins(luaLexer());
        g.caret({2, 4});
        g.typeEach("until x");
        CHECK(g.line(2) == "until x");
    }
    SUBCASE("Python else:, elif and except") {
        Ed f("if a:\n    b\n    ");
        f.te.setIndentUsingSpaces(true, 4);
        f.plugins(pythonLexer());
        f.caret({2, 4});
        f.typeEach("else");
        CHECK(f.line(2) == "    else");
        f.type(":");
        CHECK(f.line(2) == "else:");
        f.key(Key::Enter);
        CHECK(f.line(3) == "    ");
        Ed g("if a:\n    b\n    ");
        g.te.setIndentUsingSpaces(true, 4);
        g.plugins(pythonLexer());
        g.caret({2, 4});
        g.typeEach("elif x:");
        CHECK(g.line(2) == "elif x:");
        Ed h("try:\n    b\n    ");
        h.te.setIndentUsingSpaces(true, 4);
        h.plugins(pythonLexer());
        h.caret({2, 4});
        h.typeEach("except E:");
        CHECK(h.line(2) == "except E:");
    }
    SUBCASE("identifiers starting with a keyword keep their indent") {
        Ed f("if a:\n    b\n    ");
        f.te.setIndentUsingSpaces(true, 4);
        f.plugins(pythonLexer());
        f.caret({2, 4});
        f.typeEach("elsewhere = 1");
        CHECK(f.line(2) == "    elsewhere = 1");
        Ed g("if a then\n    b\n    ");
        g.te.setIndentUsingSpaces(true, 4);
        g.plugins(luaLexer());
        g.caret({2, 4});
        g.typeEach("endpoint = 1");
        CHECK(g.line(2) == "    endpoint = 1");
        g.key(Key::Enter);
        CHECK(g.line(2) == "    endpoint = 1");
    }
}

TEST_CASE("lua and python indent rules") {
    const Lexer& lua = *luaLexer();
    CHECK(indentOf(lua, "function f()") > 0);
    CHECK(indentOf(lua, "local f = function(a, b)") > 0);
    CHECK(indentOf(lua, "if a then b end") == 0);
    CHECK(indentOf(lua, "if a then") > 0);
    CHECK(indentOf(lua, "for i = 1, 3 do") > 0);
    CHECK(indentOf(lua, "while x do") > 0);
    CHECK(indentOf(lua, "repeat") > 0);
    CHECK(indentOf(lua, "else") > 0);
    CHECK(indentOf(lua, "elseif b then") > 0);
    CHECK(indentOf(lua, "if a then b else c end") == 0);
    CHECK(indentOf(lua, "t = {") > 0);
    CHECK(indentOf(lua, "x = f(a,") > 0);
    CHECK(indentOf(lua, "    b)") < 0);
    // Leading closers dedented their own line and do not count again.
    CHECK(indentOf(lua, "end") == 0);
    CHECK(indentOf(lua, "end)") == 0);
    CHECK(indentOf(lua, "until x") == 0);
    CHECK(indentOf(lua, "}") == 0);
    // Strings and comments do not count, nor words that only start with a keyword.
    CHECK(indentOf(lua, "s = 'then do'") == 0);
    CHECK(indentOf(lua, "x = 1 -- function f()") == 0);
    CHECK(indentOf(lua, "x = [[ do") == 0);
    CHECK(indentOf(lua, "endpoint = done") == 0);
    CHECK(lua.dedentsLine("end"));
    CHECK(lua.dedentsLine("end)"));
    CHECK(lua.dedentsLine("else"));
    CHECK(lua.dedentsLine("elseif x then"));
    CHECK(lua.dedentsLine("until x"));
    CHECK(lua.dedentsLine("}"));
    CHECK_FALSE(lua.dedentsLine("endpoint"));
    CHECK_FALSE(lua.dedentsLine("x = 1"));

    const Lexer& py = *pythonLexer();
    CHECK(indentOf(py, "def f():") > 0);
    CHECK(indentOf(py, "if a:  # note") > 0);
    CHECK(indentOf(py, "  return 1") < 0);
    CHECK(indentOf(py, "  pass") < 0);
    CHECK(indentOf(py, "raise E") < 0);
    CHECK(indentOf(py, "break") < 0);
    CHECK(indentOf(py, "continue") < 0);
    CHECK(indentOf(py, "x = [1,") > 0);
    CHECK(indentOf(py, "f(a, (b,") > 0);
    CHECK(indentOf(py, "     2]") < 0);
    CHECK(indentOf(py, "x = 1") == 0);
    CHECK(indentOf(py, "returned = 1") == 0);
    CHECK(indentOf(py, "s = 'a:'") == 0);
    CHECK(indentOf(py, "x = 1  # if a:") == 0);
    CHECK(indentOf(py, "s = '''(") == 0);
    CHECK(py.dedentsLine("else:"));
    CHECK(py.dedentsLine("elif x:"));
    CHECK(py.dedentsLine("except E:"));
    CHECK(py.dedentsLine("finally:"));
    CHECK(py.dedentsLine(")"));
    CHECK_FALSE(py.dedentsLine("elsewhere = 1"));
    CHECK_FALSE(py.dedentsLine("x"));

    // Through Enter.
    Ed f("def f():");
    f.te.setIndentUsingSpaces(true, 4);
    f.plugins(pythonLexer());
    f.caret({0, 8});
    f.key(Key::Enter);
    CHECK(f.te.caret() == TextPosition{1, 4});
    f.typeEach("return 1");
    f.key(Key::Enter);
    CHECK(f.te.text() == "def f():\n    return 1\n");
    CHECK(f.te.caret() == TextPosition{2, 0});
}

TEST_CASE("the default indent rule skips block comments and the lexer's strings") {
    const Lexer& cpp = *cppLexer();
    CHECK(indentOf(cpp, "foo( /* x */") > 0);
    CHECK(indentOf(cpp, "foo(); /* { */") == 0);
    CHECK(indentOf(cpp, "foo(); // {") == 0);
    CHECK(indentOf(cpp, "s = \"{\";") == 0);
    CHECK(indentOf(cpp, "n = 1'000 + f(") > 0);  // a digit separator is not a quote
    CHECK(indentOf(cpp, "s = R\"x({)x\";") == 0);
    // A line entered inside a block comment.
    LexContext ctx;
    std::vector<wb::TextSpan> spans;
    const wb::code::LexState inComment = cpp.lexLine("/* a", 0, ctx, spans);
    CHECK(cpp.indentChange("  b {", inComment, ctx) == 0);
    CHECK(cpp.indentChange("  */ f(", inComment, ctx) > 0);
    const Lexer& cs = *csharpLexer();
    CHECK(indentOf(cs, "Foo( /* x */") > 0);
    CHECK(indentOf(cs, "s = @\"{\";") == 0);
}

// ---- pairing --------------------------------------------------------------------------------------

TEST_CASE("pairing inserts the closer and types over it") {
    Ed f("");
    f.plugins(cppLexer());
    f.caret({0, 0});
    f.type("f");
    f.type("(");
    CHECK(f.te.text() == "f()");
    CHECK(f.te.caret() == TextPosition{0, 2});
    f.type("x");
    f.type(")");
    f.type("y");
    CHECK(f.te.text() == "f(x)y");
    CHECK(f.te.caret() == TextPosition{0, 5});
    f.undo();
    CHECK(f.te.text().empty());
    // Quotes pair and type over too; nested pairs type over one at a time.
    f.typeEach("g([\"");
    CHECK(f.te.text() == "g([\"\"])");
    f.typeEach("s\"])");
    CHECK(f.te.text() == "g([\"s\"])");
    CHECK(f.te.caret() == TextPosition{0, 8});
    // A closer it did not insert is typed.
    f.type(")");
    CHECK(f.te.text() == "g([\"s\"]))");
    // Text of several characters is never paired.
    f.type("((");
    CHECK(f.te.text() == "g([\"s\"]))((");
}

TEST_CASE("pairing at three carets is one undo step") {
    Ed f("a\nb\nc");
    f.plugins(cppLexer());
    f.select({caretAt(0, 1), caretAt(1, 1), caretAt(2, 1)}, 2);
    f.type("(");
    CHECK(f.te.text() == "a()\nb()\nc()");
    f.type("1");
    f.type(")");
    CHECK(f.te.text() == "a(1)\nb(1)\nc(1)");
    REQUIRE(f.te.selections().size() == 3);
    for (std::size_t i = 0; i < 3; ++i) CHECK(f.te.selections()[i] == caretAt(i, 4));
    f.undo();
    CHECK(f.te.text() == "a\nb\nc");
    REQUIRE(f.te.selections().size() == 3);
    for (std::size_t i = 0; i < 3; ++i) CHECK(f.te.selections()[i] == caretAt(i, 1));
    CHECK(f.te.primary() == 2);
}

TEST_CASE("an opener over a selection wraps it") {
    SUBCASE("one selection") {
        Ed f("abc");
        f.plugins(cppLexer());
        f.select({sel({0, 0}, {0, 3})});
        f.type("(");
        CHECK(f.te.text() == "(abc)");
        REQUIRE(f.te.selections().size() == 1);
        CHECK(f.te.selections()[0] == sel({0, 1}, {0, 4}));
    }
    SUBCASE("two selections, one reversed") {
        Ed f("ab cd");
        f.plugins(cppLexer());
        f.select({sel({0, 0}, {0, 2}), sel({0, 5}, {0, 3})});
        f.type("[");
        CHECK(f.te.text() == "[ab] [cd]");
        REQUIRE(f.te.selections().size() == 2);
        CHECK(f.te.selections()[0] == sel({0, 1}, {0, 3}));
        CHECK(f.te.selections()[1] == sel({0, 8}, {0, 6}));
        f.undo();
        CHECK(f.te.text() == "ab cd");
    }
    SUBCASE("across lines") {
        Ed f("ab\ncd");
        f.plugins(cppLexer());
        f.select({sel({0, 1}, {1, 1})});
        f.type("{");
        CHECK(f.te.text() == "a{b\nc}d");
        CHECK(f.te.selections()[0] == sel({0, 2}, {1, 1}));
    }
    SUBCASE("a closer replaces the selection") {
        Ed f("abc");
        f.plugins(cppLexer());
        f.select({sel({0, 0}, {0, 3})});
        f.type(")");
        CHECK(f.te.text() == ")");
    }
}

TEST_CASE("a wrapped quote's closer is typed over") {
    Ed f("f(name, 1)");
    f.plugins(pythonLexer());
    f.select({sel({0, 2}, {0, 6})});
    f.type("\"");
    CHECK(f.te.text() == "f(\"name\", 1)");
    CHECK(f.te.selections()[0] == sel({0, 3}, {0, 7}));
    f.typeEach("hero");
    CHECK(f.te.text() == "f(\"hero\", 1)");
    f.type("\"");
    CHECK(f.te.text() == "f(\"hero\", 1)");
    CHECK(f.te.caret() == TextPosition{0, 8});
}

TEST_CASE("no pairing inside strings and comments or before an identifier") {
    SUBCASE("with a Highlighter") {
        Ed f("s = \"abc\";\n// note\n/*\nx\n*/\ny = z;");
        Highlighter h(f.te, cppLexer());
        f.plugins(cppLexer(), &h);
        f.finish(h);
        f.caret({0, 7});
        f.type("(");
        CHECK(f.line(0) == "s = \"ab(c\";");
        f.caret({1, 7});
        f.type("(");
        CHECK(f.line(1) == "// note(");
        f.caret({3, 1});  // inside a block comment opened on an earlier line
        f.type("[");
        CHECK(f.line(3) == "x[");
        f.caret({5, 4});
        f.type("(");
        CHECK(f.line(5) == "y = (z;");
        f.caret({5, 6});
        f.type("(");
        CHECK(f.line(5) == "y = (z();");
        // After a closed string a quote pairs again.
        f.caret({0, 4});
        f.type("x");
        f.caret({0, 11});
        f.type("'");
        CHECK(f.line(0) == "s = x\"ab(c\"'';");
    }
    SUBCASE("quotes after identifiers") {
        Ed f("don");
        Highlighter h(f.te, cppLexer());
        f.plugins(cppLexer(), &h);
        f.caret({0, 3});
        f.type("'");
        CHECK(f.te.text() == "don'");
        f.te.setText("n = 1");
        f.caret({0, 5});
        f.type("'");
        CHECK(f.te.text() == "n = 1'");  // a C++ digit separator
        f.te.setText("s = u8");
        f.caret({0, 6});
        f.type("\"");
        CHECK(f.te.text() == "s = u8\"\"");  // a string prefix
        CHECK(f.te.caret() == TextPosition{0, 7});
        // The same quote right before the caret.
        f.te.setText("x = \"");
        f.caret({0, 5});
        f.type("\"");
        CHECK(f.te.text() == "x = \"\"");
    }
    SUBCASE("Python prefixes and triple quotes") {
        Ed f("x = f");
        Highlighter h(f.te, pythonLexer());
        f.plugins(pythonLexer(), &h);
        f.caret({0, 5});
        f.type("\"");
        CHECK(f.te.text() == "x = f\"\"");
        f.te.setText("x = Rb");
        f.caret({0, 6});
        f.type("'");
        CHECK(f.te.text() == "x = Rb''");
        f.te.setText("elif");
        f.caret({0, 4});
        f.type("'");
        CHECK(f.te.text() == "elif'");
        f.te.setText("x = ");
        f.caret({0, 4});
        f.typeEach("\"\"\"");
        CHECK(f.te.text() == "x = \"\"\"\"\"\"");
        CHECK(f.te.caret() == TextPosition{0, 7});
        f.typeEach("doc\"\"\"");
        CHECK(f.te.text() == "x = \"\"\"doc\"\"\"");
        CHECK(f.te.caret() == TextPosition{0, 13});
    }
    SUBCASE("C# raw strings and Lua long brackets") {
        Ed f("var s = ");
        Highlighter h(f.te, csharpLexer());
        f.plugins(csharpLexer(), &h);
        f.caret({0, 8});
        f.typeEach("\"\"\"");
        CHECK(f.te.text() == "var s = \"\"\"\"\"\"");
        CHECK(f.te.caret() == TextPosition{0, 11});
        // Backspace right after the third quote takes back its closer.
        f.key(Key::Backspace);
        CHECK(f.te.text() == "var s = \"\"");
        Ed g("x = ");
        Highlighter hl(g.te, luaLexer());
        g.plugins(luaLexer(), &hl);
        g.caret({0, 4});
        g.typeEach("[[");
        CHECK(g.te.text() == "x = [[]]");
        CHECK(g.te.caret() == TextPosition{0, 6});
    }
    SUBCASE("without a Highlighter pairing applies inside strings") {
        Ed f("s = \"a  b\"");
        f.plugins(cppLexer());
        f.caret({0, 7});
        f.type("(");
        CHECK(f.te.text() == "s = \"a () b\"");
    }
}

TEST_CASE("Backspace between an auto-inserted pair deletes both") {
    Ed f("a\nb");
    f.plugins(cppLexer());
    f.select({caretAt(0, 1), caretAt(1, 1)});
    f.type("(");
    CHECK(f.te.text() == "a()\nb()");
    f.key(Key::Backspace);
    CHECK(f.te.text() == "a\nb");
    REQUIRE(f.te.selections().size() == 2);
    CHECK(f.te.selections()[1] == caretAt(1, 1));
    // After typing between and deleting it again, the pair still goes together.
    f.type("[");
    f.type("x");
    f.key(Key::Backspace);
    CHECK(f.te.text() == "a[]\nb[]");
    f.key(Key::Backspace);
    CHECK(f.te.text() == "a\nb");
    // A pair it did not insert loses only its opener.
    f.te.setText("()");
    f.caret({0, 1});
    f.key(Key::Backspace);
    CHECK(f.te.text() == ")");
}

// ---- line commands -------------------------------------------------------------------------------

TEST_CASE("comment toggle comments mixed lines at the common indent") {
    const std::string original = "  a\n    b\n\n  // c";
    Ed f(original);
    f.plugins(cppLexer());
    f.select({sel({0, 0}, {3, 6})});
    f.key(Key::Slash, kPrimary);
    CHECK(f.te.text() == "  // a\n  //   b\n\n  // // c");
    f.key(Key::Slash, kPrimary);
    CHECK(f.te.text() == original);
    // Lua's and Python's markers.
    Ed g("x = 1\n  y = 2");
    g.plugins(luaLexer());
    g.select({sel({0, 0}, {1, 2})});
    g.key(Key::Slash, kPrimary);
    CHECK(g.te.text() == "-- x = 1\n--   y = 2");
    CHECK(wb::code::toggleLineComment(g.te, luaLexer()->config()));
    CHECK(g.te.text() == "x = 1\n  y = 2");
    CHECK(wb::code::toggleLineComment(g.te, pythonLexer()->config()));
    CHECK(g.te.text() == "# x = 1\n#   y = 2");
    // A selection ending at a line's start does not touch that line; blank lines alone do nothing.
    Ed h("a\nb\n\n");
    h.plugins(cppLexer());
    h.select({sel({0, 0}, {1, 0})});
    h.key(Key::Slash, kPrimary);
    CHECK(h.te.text() == "// a\nb\n\n");
    h.select({caretAt(2, 0)});
    CHECK_FALSE(wb::code::toggleLineComment(h.te, cppLexer()->config()));
}

TEST_CASE("block comment toggle wraps and unwraps a selection") {
    Ed f("abc def\n  x = 1");
    f.plugins(cppLexer());
    f.select({sel({0, 4}, {0, 7})});
    f.key(Key::Slash, kPrimaryShift);
    CHECK(f.line(0) == "abc /* def */");
    CHECK(f.te.selections()[0] == sel({0, 7}, {0, 10}));
    f.key(Key::Slash, kPrimaryShift);
    CHECK(f.line(0) == "abc def");
    CHECK(f.te.selections()[0] == sel({0, 4}, {0, 7}));
    // A selection of the whole comment unwraps too.
    f.select({sel({0, 4}, {0, 7})});
    f.key(Key::Slash, kPrimaryShift);
    f.select({sel({0, 4}, {0, 13})});
    f.key(Key::Slash, kPrimaryShift);
    CHECK(f.line(0) == "abc def");
    // So does one without inner spaces.
    f.te.setText("abc /*def*/\n  x = 1");
    f.select({sel({0, 4}, {0, 11})});
    f.key(Key::Slash, kPrimaryShift);
    CHECK(f.line(0) == "abc def");
    f.select({sel({0, 4}, {0, 7})});
    // A caret wraps its line after the indent.
    f.select({caretAt(1, 3)});
    f.key(Key::Slash, kPrimaryShift);
    CHECK(f.line(1) == "  /* x = 1 */");
    f.key(Key::Slash, kPrimaryShift);
    CHECK(f.line(1) == "  x = 1");
    // Python has no block comment.
    CHECK_FALSE(wb::code::toggleBlockComment(f.te, pythonLexer()->config()));
    CHECK(f.te.text() == "abc def\n  x = 1");
}

TEST_CASE("moving lines with carets on adjacent lines moves the block once") {
    Ed f("l0\nl1\nl2\nl3\nl4\nl5");
    f.plugins(cppLexer());
    f.select({caretAt(3, 1), caretAt(4, 1)}, 1);
    f.key(Key::Up, kAlt);
    CHECK(f.te.text() == "l0\nl1\nl3\nl4\nl2\nl5");
    REQUIRE(f.te.selections().size() == 2);
    CHECK(f.te.selections()[0] == caretAt(2, 1));
    CHECK(f.te.selections()[1] == caretAt(3, 1));
    CHECK(f.te.primary() == 1);
    f.key(Key::Down, kAlt);
    CHECK(f.te.text() == "l0\nl1\nl2\nl3\nl4\nl5");
    CHECK(f.te.selections()[0] == caretAt(3, 1));
    f.undo();
    CHECK(f.te.text() == "l0\nl1\nl3\nl4\nl2\nl5");
    f.undo();
    CHECK(f.te.text() == "l0\nl1\nl2\nl3\nl4\nl5");
    REQUIRE(f.te.selections().size() == 2);
    CHECK(f.te.selections()[0] == caretAt(3, 1));
    CHECK(f.te.selections()[1] == caretAt(4, 1));
    // Two separate blocks move down; a selection keeps its text.
    f.select({caretAt(1, 0), sel({4, 0}, {4, 2})});
    f.key(Key::Down, kAlt);
    CHECK(f.te.text() == "l0\nl2\nl1\nl3\nl5\nl4");
    CHECK(f.te.selections()[1] == sel({5, 0}, {5, 2}));
    // At the document's edge nothing moves, and the key is still consumed.
    f.select({caretAt(0, 1)});
    f.key(Key::Up, kAlt);
    CHECK(f.te.text() == "l0\nl2\nl1\nl3\nl5\nl4");
    CHECK(f.te.caret() == TextPosition{0, 1});
    CHECK_FALSE(wb::code::moveLines(f.te, -1));
    f.select({caretAt(5, 1)});
    CHECK_FALSE(wb::code::moveLines(f.te, 1));
    // A selection ending at a line's start moves only the lines before it.
    f.select({sel({1, 0}, {3, 0})});
    CHECK(wb::code::moveLines(f.te, 1));
    CHECK(f.te.text() == "l0\nl3\nl2\nl1\nl5\nl4");
    CHECK(f.te.selections()[0] == sel({2, 0}, {4, 0}));
}

TEST_CASE("duplicate lines puts the carets on the copies") {
    Ed f("a\nb\nc");
    f.plugins(cppLexer());
    f.select({caretAt(1, 1)});
    f.key(Key::D, kPrimaryShift);
    CHECK(f.te.text() == "a\nb\nb\nc");
    CHECK(f.te.caret() == TextPosition{2, 1});
    f.select({caretAt(0, 0), caretAt(3, 1)}, 1);
    f.key(Key::D, kPrimaryShift);
    CHECK(f.te.text() == "a\na\nb\nb\nc\nc");
    REQUIRE(f.te.selections().size() == 2);
    CHECK(f.te.selections()[0] == caretAt(1, 0));
    CHECK(f.te.selections()[1] == caretAt(5, 1));
    CHECK(f.te.primary() == 1);
    // A block of two lines is copied once, below itself.
    f.select({sel({0, 0}, {1, 1})});
    CHECK(wb::code::duplicateLines(f.te));
    CHECK(f.te.text() == "a\na\na\na\nb\nb\nc\nc");
    CHECK(f.te.selections()[0] == sel({2, 0}, {3, 1}));
}

TEST_CASE("comment toggle and duplicate are one undo step restoring the carets") {
    Ed f("a\nb\nc");
    f.plugins(cppLexer());
    f.select({caretAt(0, 1), caretAt(2, 0)}, 1);
    f.key(Key::Slash, kPrimary);
    CHECK(f.te.text() == "// a\nb\n// c");
    f.key(Key::D, kPrimaryShift);
    CHECK(f.te.text() == "// a\n// a\nb\n// c\n// c");
    f.undo();
    CHECK(f.te.text() == "// a\nb\n// c");
    f.undo();
    CHECK(f.te.text() == "a\nb\nc");
    REQUIRE(f.te.selections().size() == 2);
    CHECK(f.te.selections()[0] == caretAt(0, 1));
    CHECK(f.te.selections()[1] == caretAt(2, 0));
    CHECK(f.te.primary() == 1);
}

TEST_CASE("read-only refuses every command") {
    Ed f("{\n    x\n}");
    f.plugins(cppLexer());
    f.select({caretAt(1, 1)});
    f.te.setReadOnly(true);
    const std::string text = f.te.text();
    f.key(Key::Up, kAlt);
    f.key(Key::D, kPrimaryShift);
    f.key(Key::Slash, kPrimary);
    f.key(Key::Slash, kPrimaryShift);
    f.key(Key::Enter);
    f.key(Key::Backspace);
    f.type("(");
    CHECK(f.te.text() == text);
    CHECK_FALSE(wb::code::moveLines(f.te, 1));
    CHECK_FALSE(wb::code::duplicateLines(f.te));
    CHECK_FALSE(wb::code::toggleLineComment(f.te, cppLexer()->config()));
    CHECK_FALSE(wb::code::toggleBlockComment(f.te, cppLexer()->config()));
    CHECK(f.te.text() == text);
    // The keys bubble: Alt+Up moves the caret as Up does.
    f.select({caretAt(1, 1)});
    f.key(Key::Up, kAlt);
    CHECK(f.te.caret().line == 0);
}

TEST_CASE("Shift+Alt+Up still adds a caret") {
    Ed f("a\nb\nc");
    f.plugins(cppLexer());
    f.select({caretAt(2, 1)});
    f.key(Key::Up, {.shift = true, .alt = true});
    CHECK(f.te.text() == "a\nb\nc");
    CHECK(f.te.selections().size() == 2);
}

TEST_CASE("an IME composition keeps its keys and its commit is typed as given") {
    Ed f("a {");
    f.te.setIndentUsingSpaces(true, 4);
    f.plugins(cppLexer());
    f.caret({0, 3});
    f.ctx.queueEvent(f.win.id(), wb::TextEditingEvent{"k", 1, 0});
    f.ctx.update(0);
    REQUIRE(f.te.composing());
    // While composing the keys belong to the input method: no plug-in sees them.
    f.key(Key::Enter);
    f.key(Key::Up, kAlt);
    f.key(Key::Slash, kPrimary);
    CHECK(f.te.text() == "a {");
    // A commit of several characters is not paired; one opener is.
    f.type("()");
    CHECK(f.te.text() == "a {()");
    f.type("(");
    CHECK(f.te.text() == "a {()()");
}

TEST_CASE("the plug-ins outlive their TextEdit and Highlighter") {
    std::shared_ptr<PairingPlugin> pairing;
    std::shared_ptr<AutoIndentPlugin> indent;
    {
        Ed f("x");
        auto h = std::make_unique<Highlighter>(f.te, cppLexer());
        pairing = std::make_shared<PairingPlugin>(cppLexer(), h.get());
        indent = std::make_shared<AutoIndentPlugin>(cppLexer(), h.get());
        f.te.addPlugin(pairing, 50);
        f.te.addPlugin(indent, 40);
        f.caret({0, 1});
        f.type("(");
        CHECK(f.te.text() == "x()");
        f.te.remove();  // destroys the TextEdit: the plug-ins drop the Highlighter
        f.ctx.update(0);
        h.reset();
    }
    // Nothing dangles (ASan): the plug-ins are destroyed last.
    pairing.reset();
    indent.reset();
    // A null lexer does nothing.
    Ed g("a");
    g.plugins(nullptr);
    g.caret({0, 1});
    g.type("(");
    g.key(Key::Enter);
    CHECK(g.te.text() == "a(\n");
}

// ---- review fix round 1 --------------------------------------------------------------------------

namespace {

// A lexer that counts the bytes passed to lexLine, around a built-in one.
class CountingLexer final : public Lexer {
public:
    explicit CountingLexer(std::shared_ptr<const Lexer> inner) : inner_(std::move(inner)) {}
    std::string_view name() const override { return inner_->name(); }
    std::span<const std::string_view> extensions() const override { return inner_->extensions(); }
    std::span<const std::string_view> classes() const override { return inner_->classes(); }
    wb::code::LexState lexLine(std::string_view line, wb::code::LexState in, LexContext& ctx,
                               std::vector<wb::TextSpan>& out) const override {
        bytes += line.size();
        return inner_->lexLine(line, in, ctx, out);
    }
    const wb::code::LanguageConfig& config() const override { return inner_->config(); }
    mutable std::size_t bytes = 0;

private:
    std::shared_ptr<const Lexer> inner_;
};

}  // namespace

TEST_CASE("a keyword dedents once, right after the keyword") {
    SUBCASE("Lua end with a comment after it") {
        Ed f("    function f()");
        f.te.setIndentUsingSpaces(true, 4);
        f.plugins(luaLexer());
        f.caret({0, 16});
        f.key(Key::Enter);
        CHECK(f.line(1) == "        ");
        f.typeEach("end -- f");
        CHECK(f.line(1) == "    end -- f");
    }
    SUBCASE("Lua end then Enter") {
        Ed f("    function f()");
        f.te.setIndentUsingSpaces(true, 4);
        f.plugins(luaLexer());
        f.caret({0, 16});
        f.key(Key::Enter);
        f.typeEach("end ");
        f.key(Key::Enter);
        CHECK(f.line(1) == "    end ");
        CHECK(f.line(2) == "    ");
    }
    SUBCASE("Lua else with a comment after it") {
        Ed f("    if a then");
        f.te.setIndentUsingSpaces(true, 4);
        f.plugins(luaLexer());
        f.caret({0, 13});
        f.key(Key::Enter);
        f.typeEach("else -- x");
        CHECK(f.line(1) == "    else -- x");
    }
    SUBCASE("typing after a correctly indented else keeps it") {
        Ed f("    if a then\n    else\n    end");
        f.te.setIndentUsingSpaces(true, 4);
        f.plugins(luaLexer());
        f.caret({1, 8});
        f.typeEach(" -- n");
        CHECK(f.line(1) == "    else -- n");
        f.caret({1, 8});
        f.key(Key::Enter);
        CHECK(f.line(1) == "    else");
    }
    SUBCASE("Python else after a one-line if") {
        Ed f("    if a: pass");
        f.te.setIndentUsingSpaces(true, 4);
        f.plugins(pythonLexer());
        f.caret({0, 14});
        f.key(Key::Enter);
        CHECK(f.line(1) == "    ");
        f.typeEach("else: pass");
        CHECK(f.line(1) == "    else: pass");
    }
}

TEST_CASE("no dedent inside strings or comments") {
    SUBCASE("a brace in a C++ block comment and in a raw string") {
        Ed f("/*\n    x\n    ");
        f.te.setIndentUsingSpaces(true, 4);
        Highlighter h(f.te, cppLexer());
        f.plugins(cppLexer(), &h);
        f.finish(h);
        f.caret({2, 4});
        f.type("}");
        CHECK(f.line(2) == "    }");
        Ed g("s = R\"(\n    {\n    ");
        g.te.setIndentUsingSpaces(true, 4);
        Highlighter hg(g.te, cppLexer());
        g.plugins(cppLexer(), &hg);
        g.finish(hg);
        g.caret({2, 4});
        g.type("}");
        CHECK(g.line(2) == "    }");
    }
    SUBCASE("a keyword in a Python docstring and a Lua long comment") {
        Ed f("def f():\n    \"\"\"\n    x\n    ");
        f.te.setIndentUsingSpaces(true, 4);
        Highlighter h(f.te, pythonLexer());
        f.plugins(pythonLexer(), &h);
        f.finish(h);
        f.caret({3, 4});
        f.typeEach("else this");
        CHECK(f.line(3) == "    else this");
        Ed g("--[[\n    x\n    ");
        g.te.setIndentUsingSpaces(true, 4);
        Highlighter hg(g.te, luaLexer());
        g.plugins(luaLexer(), &hg);
        g.finish(hg);
        g.caret({2, 4});
        g.typeEach("end of story");
        CHECK(g.line(2) == "    end of story");
    }
}

TEST_CASE("line move and duplicate treat a folded region as one unit") {
    SUBCASE("a folded header moves with its body") {
        Ed f("z\nif a {\n  x\n  y\n}\nb");
        f.plugins(cppLexer());
        f.te.setFoldRegions({{1, 3}});
        f.te.fold(1);
        f.select({caretAt(1, 0)});
        f.key(Key::Up, kAlt);
        CHECK(f.te.text() == "if a {\n  x\n  y\nz\n}\nb");
        CHECK(f.te.caret() == TextPosition{0, 0});
        CHECK(f.te.isFolded(0));
        CHECK(f.te.isLineHidden(2));
        f.undo();
        CHECK(f.te.text() == "z\nif a {\n  x\n  y\n}\nb");
    }
    SUBCASE("a line steps over a folded region") {
        Ed f("z\nif a {\n  x\n  y\n}\nb");
        f.plugins(cppLexer());
        f.te.setFoldRegions({{1, 3}});
        f.te.fold(1);
        f.select({caretAt(0, 1)});
        f.key(Key::Down, kAlt);
        CHECK(f.te.text() == "if a {\n  x\n  y\nz\n}\nb");
        CHECK(f.te.caret() == TextPosition{3, 1});
        CHECK(f.te.isFolded(0));
        f.key(Key::Up, kAlt);
        CHECK(f.te.text() == "z\nif a {\n  x\n  y\n}\nb");
        CHECK(f.te.caret() == TextPosition{0, 1});
        CHECK(f.te.isFolded(1));
    }
    SUBCASE("duplicating a folded header copies the region") {
        Ed f("if a {\n  x\n}");
        f.plugins(cppLexer());
        f.te.setFoldRegions({{0, 1}});
        f.te.fold(0);
        f.select({caretAt(0, 2)});
        f.key(Key::D, kPrimaryShift);
        CHECK(f.te.text() == "if a {\n  x\nif a {\n  x\n}");
        CHECK(f.te.caret() == TextPosition{2, 2});
        CHECK(f.te.isFolded(0));
        CHECK(f.te.isFolded(2));
    }
}

TEST_CASE("C and C# Enter after an unclosed bracket indents one unit") {
    for (const auto& lexer : {cppLexer(), csharpLexer()}) {
        Ed f("    f(a,");
        f.te.setIndentUsingSpaces(true, 4);
        f.plugins(lexer);
        f.caret({0, 8});
        f.key(Key::Enter);
        CHECK(f.line(1) == "        ");
        f.typeEach("b);");
        f.key(Key::Enter);
        CHECK(f.line(2) == "    ");
    }
    CHECK(indentOf(*cppLexer(), "} else {") > 0);
    CHECK(indentOf(*cppLexer(), "});") == 0);
}

TEST_CASE("pairing only before whitespace, the line end or a closing punctuation") {
    Ed f("x = \"a\"");
    f.plugins(cppLexer());
    f.caret({0, 4});
    f.type("\"");
    CHECK(f.te.text() == "x = \"\"a\"");
    f.te.setText("a.b");
    f.caret({0, 1});
    f.type("(");
    CHECK(f.te.text() == "a().b");  // '.' is one of ;:.,=}])>
    f.te.setText("x = 5");
    f.caret({0, 4});
    f.type("(");
    CHECK(f.te.text() == "x = (5");
    f.te.setText("f(x, y)");
    f.caret({0, 4});
    f.type("[");
    CHECK(f.te.text() == "f(x,[] y)");
}

TEST_CASE("comment toggle measures indent in columns") {
    Ed f("\ta\n    b");
    f.plugins(cppLexer());
    f.select({sel({0, 0}, {1, 5})});
    f.key(Key::Slash, kPrimary);
    CHECK(f.te.text() == "\t// a\n    // b");
    f.key(Key::Slash, kPrimary);
    CHECK(f.te.text() == "\ta\n    b");
}

TEST_CASE("a full-line selection covers the inserted markers") {
    Ed f("a\nb\nc");
    f.plugins(cppLexer());
    f.select({sel({0, 0}, {2, 0})});
    f.key(Key::Slash, kPrimary);
    CHECK(f.te.text() == "// a\n// b\nc");
    CHECK(f.te.selections()[0] == sel({0, 0}, {2, 0}));
    f.key(Key::Slash, kPrimary);
    CHECK(f.te.text() == "a\nb\nc");
    CHECK(f.te.selections()[0] == sel({0, 0}, {2, 0}));
}

TEST_CASE("a Lua long comment line is not line-commented") {
    Ed f("--[[ x ]]\n-- y");
    f.plugins(luaLexer());
    f.select({sel({0, 0}, {1, 4})});
    f.key(Key::Slash, kPrimary);
    CHECK(f.te.text() == "-- --[[ x ]]\n-- -- y");
    f.key(Key::Slash, kPrimary);
    CHECK(f.te.text() == "--[[ x ]]\n-- y");
}

TEST_CASE("auto-indent whitespace on a line left blank is removed") {
    SUBCASE("by a second Enter") {
        Ed f("if x:");
        f.te.setIndentUsingSpaces(true, 4);
        f.plugins(pythonLexer());
        f.caret({0, 5});
        f.key(Key::Enter);
        f.key(Key::Enter);
        CHECK(f.te.text() == "if x:\n\n    ");
        CHECK(f.te.caret() == TextPosition{2, 4});
    }
    SUBCASE("by a caret move") {
        Ed f("if x:");
        f.te.setIndentUsingSpaces(true, 4);
        f.plugins(pythonLexer());
        f.caret({0, 5});
        f.key(Key::Enter);
        CHECK(f.line(1) == "    ");
        f.key(Key::Up);
        CHECK(f.te.text() == "if x:\n");
        CHECK(f.te.caret().line == 0);
    }
    SUBCASE("typed text keeps it") {
        Ed f("if x:");
        f.te.setIndentUsingSpaces(true, 4);
        f.plugins(pythonLexer());
        f.caret({0, 5});
        f.key(Key::Enter);
        f.type("y");
        f.key(Key::Up);
        CHECK(f.te.text() == "if x:\n    y");
    }
    SUBCASE("a tab indent with a space unit is not mixed") {
        Ed f("\tif (x) {");
        f.te.setIndentUsingSpaces(true, 4);
        f.plugins(cppLexer());
        f.caret({0, 9});
        f.key(Key::Enter);
        CHECK(f.line(1) == "        ");
    }
}

TEST_CASE("Enter between braces inside a string does not split them") {
    Ed f("s = \"{}\";");
    f.plugins(cppLexer());
    f.caret({0, 6});
    f.key(Key::Enter);
    CHECK(f.te.text() == "s = \"{\n}\";");
}

TEST_CASE("pairing at many carets on one long line lexes the line once") {
    std::string line;
    for (int i = 0; i < 10000; ++i) line += "x ";
    Ed f(line);
    auto lexer = std::make_shared<CountingLexer>(cppLexer());
    Highlighter h(f.te, lexer);
    f.plugins(lexer, &h);
    f.finish(h);
    std::vector<TextSelection> carets;
    for (std::size_t c = 1; c < line.size(); c += 40) carets.push_back(caretAt(0, c));
    f.select(carets);
    lexer->bytes = 0;
    h.resetStats();
    f.type("(");
    CHECK(f.te.document().lineLength(0) == line.size() + 2 * carets.size());
    // Everything the lexer saw for the keystroke: the plug-ins' own lexing (about the line once)
    // and the Highlighter's re-lex of the edit (the edited line once per edit call, however many
    // carets), so about twice the edited line, not once per caret.
    CAPTURE(lexer->bytes);
    CAPTURE(h.stats().bytesLexed);
    CHECK(h.stats().bytesLexed == f.te.document().lineLength(0));  // the one line, once
    CHECK(lexer->bytes <= 2 * f.te.document().lineLength(0) + carets.size());
}
