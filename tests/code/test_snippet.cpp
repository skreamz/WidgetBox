#include <doctest/doctest.h>

#include <cstddef>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "code_fixture.hpp"
#include "widgetbox/code.hpp"
#include "widgetbox/text_document.hpp"

// Snippets: parseSnippet's grammar, and CodeEditor's snippet completions with their tab-stop
// sessions (Tab and Shift+Tab, mirrored stops, several carets, indentation, how a session ends).

namespace {

using wb::Key;
using wb::TextPosition;
using wb::TextRange;
using wb::TextSelection;
using wb::code::CodeEditor;
using wb::code::CodeOptions;
using wb::code::CompletionItem;
using wb::code::CompletionResult;
using wb::code::cppLexer;
using wb::code::parseSnippet;
using wb::code::Snippet;
using wb::code::SnippetStop;
using wb::code::test::CodeFixture;
using wb::code::test::HostService;

CodeOptions cpp() {
    CodeOptions o;
    o.uri = "file:///a.cpp";
    o.lexer = cppLexer();
    return o;
}

using Stops = std::vector<SnippetStop>;
using Sels = std::vector<TextSelection>;

TextSelection sel(std::size_t l0, std::size_t c0, std::size_t l1, std::size_t c1) { return {{l0, c0}, {l1, c1}}; }
TextSelection caretAt(std::size_t line, std::size_t column) { return {{line, column}, {line, column}}; }

CompletionItem snippetItem(std::string label, std::string insert) {
    CompletionItem it;
    it.label = std::move(label);
    it.insertText = std::move(insert);
    it.snippet = true;
    return it;
}

// The editor's snippet layer (found again at its priority, 20, so the lookup does not change it).
std::vector<wb::TextDecoration> snippetLayer(wb::TextEdit& te) {
    const auto span = te.decorations(te.decorationLayer("snippet", 20));
    return {span.begin(), span.end()};
}

// Primary+Space at the current carets, the service answers `item`, Enter accepts it.
void accept(CodeFixture& f, CodeEditor& ed, HostService& svc, CompletionItem item) {
    REQUIRE(ed.triggerCompletion());
    CompletionResult r;
    r.items.push_back(std::move(item));
    svc.completionReplies.back()(std::move(r));
    REQUIRE(ed.completionOpen());
    f.key(Key::Enter);
}

constexpr const char* kBody = "void g() {\n    \n    \n}\n";

}  // namespace

// ---- parseSnippet -------------------------------------------------------------------------------

TEST_CASE("parseSnippet expands tab stops, placeholders and choices") {
    const Snippet s = parseSnippet("for (${1:int} ${2:i} = 0; $2 < ${3|n,m|}; ++$2) {\n\t$0\n}");
    CHECK(s.text == "for (int i = 0; i < n; ++i) {\n\t\n}");
    // P3: the actual byte offsets.
    CHECK(s.stops == Stops{{1, 5, 8}, {2, 9, 10}, {2, 16, 17}, {3, 20, 21}, {2, 25, 26}, {0, 31, 31}});
    CHECK(parseSnippet("$1${2}x${3:}").stops == Stops{{1, 0, 0}, {2, 0, 0}, {3, 1, 1}});
    CHECK(parseSnippet("$999").stops == Stops{{999, 0, 0}});
    // A mirror before its placeholder gets the placeholder's text too.
    const Snippet m = parseSnippet("$1 ${1:ab}");
    CHECK(m.text == "ab ab");
    CHECK(m.stops == Stops{{1, 0, 2}, {1, 3, 5}});
    // A choice mirrored, and its escapes.
    const Snippet c = parseSnippet("${1|a\\,b\\|c,d|} $1");
    CHECK(c.text == "a,b|c a,b|c");
    CHECK(c.stops == Stops{{1, 0, 5}, {1, 6, 11}});
}

TEST_CASE("nested placeholders and variables") {
    const Snippet s = parseSnippet("${1:a${2:b}c}");
    CHECK(s.text == "abc");
    CHECK(s.stops == Stops{{1, 0, 3}, {2, 1, 2}});
    CHECK(parseSnippet("${TM_SELECTED_TEXT:x}$UNKNOWN").text == "x");
    CHECK(parseSnippet("${TM_SELECTED_TEXT:x}$UNKNOWN").stops.empty());
    CHECK(parseSnippet("a${name}b${_v1}c$_v2${V:${1:d}}").text == "abcd");
    CHECK(parseSnippet("a${name}b${_v1}c$_v2${V:${1:d}}").stops == Stops{{1, 3, 4}});
    // A placeholder mirroring itself, and two mirroring each other: no recursion.
    CHECK(parseSnippet("${1:a$1}").text == "a");
    CHECK(parseSnippet("${1:a$2}${2:b$1}").text == "abba");
    // A mirror of a placeholder with nested stops copies them too (Task 9 review).
    const Snippet m = parseSnippet("${1:a${2:b}c} = $1;");
    CHECK(m.text == "abc = abc;");
    CHECK(m.stops == Stops{{1, 0, 3}, {2, 1, 2}, {1, 6, 9}, {2, 7, 8}});
    // A transform degrades to a plain mirror.
    const Snippet t = parseSnippet("${1:x} ${1/(.*)/${1:/upcase}/g}!");
    CHECK(t.text == "x x!");
    CHECK(t.stops == Stops{{1, 0, 1}, {1, 2, 3}});
}

TEST_CASE("a snippet keeps at most kMaxSnippetStops stops") {
    static_assert(wb::code::kMaxSnippetStops == 1024);
    std::string src = "${1:v}";
    for (int i = 0; i < 2000; ++i) src += " $1";
    const Snippet s = parseSnippet(src);
    CHECK(s.stops.size() == wb::code::kMaxSnippetStops);
    std::string text = "v";
    for (int i = 0; i < 2000; ++i) text += " v";
    CHECK(s.text == text);  // the stops past the cap are plain text
}

TEST_CASE("escapes and malformed input stay literal") {
    const Snippet s = parseSnippet("\\$1 ${");
    CHECK(s.text == "$1 ${");
    CHECK(s.stops.empty());
    CHECK(parseSnippet("a\\}b\\\\c\\q").text == "a}b\\c\\q");
    CHECK(parseSnippet("${1:a\\}b}").text == "a}b");
    CHECK(parseSnippet("$").text == "$");
    CHECK(parseSnippet("${}").text == "${}");
    CHECK(parseSnippet("$ x").text == "$ x");
    CHECK(parseSnippet("${1x}").text == "${1x}");
    CHECK(parseSnippet("${1:a").text == "${1:a");
    CHECK(parseSnippet("${1|a,b}").text == "${1|a,b}");
    CHECK(parseSnippet("${v/a/b/g}").text == "${v/a/b/g}");
    // A malformed construct inside a placeholder ends at its own '}', not the placeholder's.
    const Snippet in = parseSnippet("${1:a${2x}b}c");
    CHECK(in.text == "a${2x}bc");
    CHECK(in.stops == Stops{{1, 0, 7}});
    // Numbers above 999 are literal.
    CHECK(parseSnippet("$1000").text == "$1000");
    CHECK(parseSnippet("$1000").stops.empty());
    CHECK(parseSnippet("${1000:x}").text == "${1000:x}");
    CHECK(parseSnippet("$99999999999999999999999").text == "$99999999999999999999999");
    // A 9th level of nesting is literal.
    static_assert(wb::code::kMaxSnippetDepth == 8);
    const Snippet deep = parseSnippet("${1:${2:${3:${4:${5:${6:${7:${8:${9:x}}}}}}}}}");
    CHECK(deep.text == "${9:x}");
    REQUIRE(deep.stops.size() == 8);
    for (std::size_t i = 0; i < 8; ++i) CHECK(deep.stops[i] == SnippetStop{i + 1, 0, 6});
    CHECK(parseSnippet("${1:${2:${3:${4:${5:${6:${7:${8:${V:x}}}}}}}}}").text == "${V:x}");
    // CR line breaks are not the parser's business (the accept normalises them): kept.
    CHECK(parseSnippet("a\nb").text == "a\nb");
}

TEST_CASE("hostile snippets expand in linear size") {
    SUBCASE("unterminated nesting") {
        std::string src;
        for (int i = 0; i < 50000; ++i) src += "${1:";
        CHECK(parseSnippet(src).text == src);
    }
    SUBCASE("deep terminated nesting") {
        std::string src;
        for (int i = 0; i < 50000; ++i) src += "${1:";
        src += "x";
        for (int i = 0; i < 50000; ++i) src += "}";
        const Snippet s = parseSnippet(src);
        CHECK(s.text.size() < src.size());
        CHECK(s.stops.size() == wb::code::kMaxSnippetDepth);
    }
    SUBCASE("mirrors of a long placeholder") {
        std::string src = "${1:" + std::string(100000, 'a') + "}";
        for (int i = 0; i < 100000; ++i) src += "$1";
        const Snippet s = parseSnippet(src);
        CHECK(s.text.size() <= 2 * src.size() + wb::code::kMaxSnippetMirrorBytes);
        CHECK(s.stops.size() == wb::code::kMaxSnippetStops);
    }
    SUBCASE("mirrors nested in mirrored placeholders") {
        // Each level doubles the previous one's text: bounded by the mirror budget.
        std::string src = "${1:ab}";
        for (int n = 2; n <= 60; ++n)
            src += "${" + std::to_string(n) + ":$" + std::to_string(n - 1) + "$" + std::to_string(n - 1) + "}";
        const Snippet s = parseSnippet(src);
        CHECK(s.text.size() <= 2 * src.size() + wb::code::kMaxSnippetMirrorBytes);
    }
}

// ---- sessions -----------------------------------------------------------------------------------

TEST_CASE("a snippet completion selects its first stop and Tab walks the stops") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    accept(f, ed, *svc, snippetItem("f", "f(${1:x}, ${2:y})$0"));
    CHECK(f.te.document().lineText(1) == "    f(x, y)");
    CHECK(f.te.selections() == Sels{sel(1, 6, 1, 7)});
    // The stops are shown as Box decorations of class "snippet".
    const auto shown = snippetLayer(f.te);
    REQUIRE(shown.size() == 2);
    CHECK(shown[0].range == TextRange{{1, 6}, {1, 7}});
    CHECK(shown[0].cls == "snippet");
    CHECK(shown[0].kind == wb::DecorationKind::Box);
    CHECK(shown[1].range == TextRange{{1, 9}, {1, 10}});
    f.type("a");
    CHECK(f.te.document().lineText(1) == "    f(a, y)");
    f.key(Key::Tab);
    CHECK(f.te.selections() == Sels{sel(1, 9, 1, 10)});
    REQUIRE(snippetLayer(f.te).size() == 2);
    CHECK(snippetLayer(f.te)[0].range == TextRange{{1, 6}, {1, 7}});
    f.key(Key::Tab);
    CHECK(f.te.selections() == Sels{caretAt(1, 11)});
    CHECK(snippetLayer(f.te).empty());
    // Ended: Tab is the TextEdit's again.
    f.key(Key::Tab);
    CHECK(f.te.document().lineText(1) == "    f(a, y)\t");
}

TEST_CASE("typing into a placeholder keeps the stop around the typed text") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    accept(f, ed, *svc, snippetItem("f", "f(${1:x}, ${2:y})$0"));
    f.type("a");
    f.type("b");
    f.type("c");
    CHECK(f.te.document().lineText(1) == "    f(abc, y)");
    REQUIRE_FALSE(snippetLayer(f.te).empty());
    CHECK(snippetLayer(f.te).front().range == TextRange{{1, 6}, {1, 9}});
    f.key(Key::Tab);
    CHECK(f.te.selections() == Sels{sel(1, 11, 1, 12)});
    f.key(Key::Tab, {.shift = true});
    CHECK(f.te.selections() == Sels{sel(1, 6, 1, 9)});
    // Shift+Tab at the first stop stays there.
    f.key(Key::Tab, {.shift = true});
    CHECK(f.te.selections() == Sels{sel(1, 6, 1, 9)});
    // Backspace empties the stop; it is still there to type into.
    f.key(Key::Backspace);
    CHECK(f.te.document().lineText(1) == "    f(, y)");
    f.type("q");
    f.key(Key::Tab);
    f.key(Key::Tab, {.shift = true});
    CHECK(f.te.selections() == Sels{sel(1, 6, 1, 7)});
}

TEST_CASE("mirrored stops edit together") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    accept(f, ed, *svc, snippetItem("v", "${1:v} = $1;"));
    CHECK(f.te.document().lineText(1) == "    v = v;");
    CHECK(f.te.selections() == Sels{sel(1, 4, 1, 5), sel(1, 8, 1, 9)});
    f.type("n");
    f.type("m");
    CHECK(f.te.document().lineText(1) == "    nm = nm;");
    // The typing at both mirrors is one undo step, restoring both selections; the accept is
    // the step before it.
    f.key(Key::Z, {.ctrl = true});
    CHECK(f.te.document().lineText(1) == "    v = v;");
    CHECK(f.te.selections() == Sels{sel(1, 4, 1, 5), sel(1, 8, 1, 9)});
    f.key(Key::Z, {.ctrl = true});
    CHECK(f.te.text() == kBody);
}

TEST_CASE("Shift+Tab goes back and Escape ends the session") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    accept(f, ed, *svc, snippetItem("f", "f(${1:x}, ${2:y}, ${3:z})"));
    f.key(Key::Tab);
    f.key(Key::Tab);
    CHECK(f.te.selections() == Sels{sel(1, 12, 1, 13)});
    f.key(Key::Tab, {.shift = true});
    CHECK(f.te.selections() == Sels{sel(1, 9, 1, 10)});
    f.key(Key::Escape);
    CHECK(snippetLayer(f.te).empty());
    CHECK(f.te.selections() == Sels{sel(1, 9, 1, 10)});
    // Tab is the TextEdit's: it replaces the selection with a tab.
    f.key(Key::Tab);
    CHECK(f.te.document().lineText(1) == "    f(x, \t, z)");
}

TEST_CASE("Tab past the last stop without $0 puts the caret at the snippet's end") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    accept(f, ed, *svc, snippetItem("f", "f(${1:x})"));
    CHECK(f.te.selections() == Sels{sel(1, 6, 1, 7)});
    f.key(Key::Tab);
    CHECK(f.te.selections() == Sels{caretAt(1, 8)});
    CHECK(snippetLayer(f.te).empty());
}

TEST_CASE("a snippet without stops leaves the caret at its $0 and starts no session") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    accept(f, ed, *svc, snippetItem("f", "f($0)"));
    CHECK(f.te.document().lineText(1) == "    f()");
    CHECK(f.te.selections() == Sels{caretAt(1, 6)});
    CHECK(snippetLayer(f.te).empty());
    f.key(Key::Tab);
    CHECK(f.te.document().lineText(1) == "    f(\t)");
}

TEST_CASE("a snippet at two carets mirrors its tab stops") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    f.te.setSelections({caretAt(1, 4), caretAt(2, 4)}, 1);
    accept(f, ed, *svc, snippetItem("f", "f(${1:x}, ${2:y})$0"));
    CHECK(f.te.text() == "void g() {\n    f(x, y)\n    f(x, y)\n}\n");
    CHECK(f.te.selections() == Sels{sel(1, 6, 1, 7), sel(2, 6, 2, 7)});
    CHECK(f.te.primary() == 1);  // the primary caret's copy
    CHECK(snippetLayer(f.te).size() == 4);
    f.type("a");
    CHECK(f.te.text() == "void g() {\n    f(a, y)\n    f(a, y)\n}\n");
}

TEST_CASE("Tab walks the stops at every caret") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    f.te.setSelections({caretAt(1, 4), caretAt(2, 4)}, 0);
    accept(f, ed, *svc, snippetItem("f", "f(${1:x}, ${2:y})$0"));
    f.type("a");
    f.type("b");
    f.key(Key::Tab);
    CHECK(f.te.selections() == Sels{sel(1, 10, 1, 11), sel(2, 10, 2, 11)});
    f.type("c");
    CHECK(f.te.text() == "void g() {\n    f(ab, c)\n    f(ab, c)\n}\n");
    f.key(Key::Tab, {.shift = true});
    CHECK(f.te.selections() == Sels{sel(1, 6, 1, 8), sel(2, 6, 2, 8)});
    f.key(Key::Tab);
    f.key(Key::Tab);
    CHECK(f.te.selections() == Sels{caretAt(1, 12), caretAt(2, 12)});
    CHECK(snippetLayer(f.te).empty());
}

TEST_CASE("snippet lines keep the caret line's indentation") {
    CodeFixture f("void g() {\n    \n\t\t\n}\n");
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    f.te.setSelections({caretAt(1, 4), caretAt(2, 2)}, 0);
    accept(f, ed, *svc, snippetItem("if", "if (${1:c}) {\n\t$0\n}"));
    CHECK(f.te.text() == "void g() {\n    if (c) {\n    \t\n    }\n\t\tif (c) {\n\t\t\t\n\t\t}\n}\n");
    CHECK(f.te.selections() == Sels{sel(1, 8, 1, 9), sel(4, 6, 4, 7)});
    f.key(Key::Tab);
    CHECK(f.te.selections() == Sels{caretAt(2, 5), caretAt(5, 3)});
    CHECK(snippetLayer(f.te).empty());
}

TEST_CASE("leaving the stops ends the session") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    accept(f, ed, *svc, snippetItem("f", "f(${1:x}, ${2:y})$0"));
    // A caret move within the stop (closed: its end too) keeps it.
    f.key(Key::Right);
    CHECK(f.te.selections() == Sels{caretAt(1, 7)});
    CHECK(snippetLayer(f.te).size() == 2);
    const wb::Rect r = *f.te.rectAt({0, 0});
    f.click({r.x + 1, r.y + r.h / 2});
    CHECK(f.te.caret() == TextPosition{0, 0});
    CHECK(snippetLayer(f.te).empty());
    f.key(Key::Tab);
    CHECK(f.te.document().lineText(0) == "\tvoid g() {");
}

TEST_CASE("accepting a snippet is one undo step with the typed prefix, and undo ends the session") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    f.te.setSelections({caretAt(1, 4), caretAt(2, 4)}, 0);
    f.type("f");
    CompletionResult r;
    r.items.push_back(snippetItem("foo", "foo(${1:x})"));
    svc->completionReplies.back()(std::move(r));
    REQUIRE(ed.completionOpen());
    f.key(Key::Enter);
    CHECK(f.te.text() == "void g() {\n    foo(x)\n    foo(x)\n}\n");
    CHECK(f.te.selections() == Sels{sel(1, 8, 1, 9), sel(2, 8, 2, 9)});
    f.key(Key::Z, {.ctrl = true});
    CHECK(f.te.text() == kBody);
    CHECK(snippetLayer(f.te).empty());
    f.key(Key::Y, {.ctrl = true});
    CHECK(f.te.document().lineText(1) == "    foo(x)");
    // Redo restores the stops' selections, but no session.
    CHECK(f.te.selections() == Sels{sel(1, 8, 1, 9), sel(2, 8, 2, 9)});
    CHECK(snippetLayer(f.te).empty());
    f.key(Key::Tab);
    CHECK(f.te.document().lineText(1) == "    foo(\t)");
}

TEST_CASE("a snippet with an item range and additional edits places its stops after them") {
    CodeFixture f("x\nres\n");
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 3});
    CompletionItem it = snippetItem("result", "result(${1:a}, ${2:b})");
    it.range = TextRange{{1, 0}, {1, 3}};
    it.additionalEdits = {{{{0, 0}, {0, 0}}, "#include <x>\n"}, {{{1, 3}, {1, 3}}, ";"}};
    accept(f, ed, *svc, std::move(it));
    CHECK(f.te.text() == "#include <x>\nx\nresult(a, b);\n");
    CHECK(f.te.selections() == Sels{sel(2, 7, 2, 8)});
    f.key(Key::Tab);
    CHECK(f.te.selections() == Sels{sel(2, 10, 2, 11)});
    f.key(Key::Tab);
    CHECK(f.te.selections() == Sels{caretAt(2, 12)});
}

TEST_CASE("an edit outside the stops or a document replacement ends the session") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    SUBCASE("an edit by code elsewhere keeps it (Task 9 review)") {
        accept(f, ed, *svc, snippetItem("f", "f(${1:x}, ${2:y})$0"));
        f.te.applyEdits({{{{0, 0}, {0, 0}}, "// c\n"}, {{{3, 0}, {3, 0}}, "// d\n"}});
        CHECK(snippetLayer(f.te).size() == 2);
        CHECK(f.te.selections() == Sels{sel(2, 6, 2, 7)});
        f.key(Key::Tab);
        CHECK(f.te.selections() == Sels{sel(2, 9, 2, 10)});
        // An edit in another view of the document too.
        f.te.document().replace({{0, 0}, {0, 0}}, "\n");
        f.key(Key::Tab);
        CHECK(f.te.selections() == Sels{caretAt(3, 11)});
        CHECK(snippetLayer(f.te).empty());
    }
    SUBCASE("an edit by code at the active stop's end grows it") {
        accept(f, ed, *svc, snippetItem("f", "f(${1:x}, ${2:y})$0"));
        f.te.applyEdits({{{{1, 7}, {1, 7}}, "z"}});
        CHECK(f.te.document().lineText(1) == "    f(xz, y)");
        REQUIRE(snippetLayer(f.te).size() == 2);
        CHECK(snippetLayer(f.te).front().range == TextRange{{1, 6}, {1, 8}});
        f.key(Key::Tab);
        CHECK(f.te.selections() == Sels{sel(1, 10, 1, 11)});
        f.key(Key::Tab, {.shift = true});
        CHECK(f.te.selections() == Sels{sel(1, 6, 1, 8)});
    }
    SUBCASE("setText") {
        accept(f, ed, *svc, snippetItem("f", "f(${1:x}, ${2:y})$0"));
        f.te.setText("f(x, y)");
        f.te.setSelection(sel(0, 2, 0, 3));
        f.key(Key::Tab);
        CHECK(f.te.text() == "f(\t, y)");
    }
    SUBCASE("setDocument") {
        accept(f, ed, *svc, snippetItem("f", "f(${1:x}, ${2:y})$0"));
        auto doc = std::make_shared<wb::TextDocument>();
        doc->setText("f(x, y)");
        f.te.setDocument(doc);
        f.te.setSelection(sel(0, 2, 0, 3));
        f.key(Key::Tab);
        CHECK(f.te.text() == "f(\t, y)");
        CHECK(snippetLayer(f.te).empty());
    }
    SUBCASE("a caret moved by code is seen at the next Tab") {
        accept(f, ed, *svc, snippetItem("f", "f(${1:x}, ${2:y})$0"));
        f.te.setSelection(caretAt(0, 0));
        f.key(Key::Tab);
        CHECK(f.te.document().lineText(0) == "\tvoid g() {");
        CHECK(snippetLayer(f.te).empty());
    }
    SUBCASE("read-only") {
        accept(f, ed, *svc, snippetItem("f", "f(${1:x}, ${2:y})$0"));
        f.te.setReadOnly(true);
        f.key(Key::Tab);
        CHECK(f.te.selections() == Sels{sel(1, 6, 1, 7)});
        CHECK(snippetLayer(f.te).empty());
    }
}

TEST_CASE("with the list open Tab accepts it, and pairing wraps inside a stop") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    SUBCASE("a completion inside a stop") {
        accept(f, ed, *svc, snippetItem("f", "f(${1:x}, ${2:y})$0"));
        f.type("r");
        CompletionResult r;
        r.items.push_back({.label = "result"});
        svc->completionReplies.back()(std::move(r));
        REQUIRE(ed.completionOpen());
        f.key(Key::Tab);  // the list's
        CHECK_FALSE(ed.completionOpen());
        CHECK(f.te.document().lineText(1) == "    f(result, y)");
        f.key(Key::Tab);  // the snippet's
        CHECK(f.te.selections() == Sels{sel(1, 14, 1, 15)});
    }
    SUBCASE("a quote typed over a placeholder") {
        // The shell smoke's flow (P12): the quote wraps the placeholder, the name replaces it, and
        // the closing quote is typed over.
        accept(f, ed, *svc, snippetItem("spawn", "spawn(${1:name}, ${2:x})"));
        f.type("\"");
        f.type("h");
        f.type("i");
        f.type("\"");
        CHECK(f.te.document().lineText(1) == "    spawn(\"hi\", x)");
        f.key(Key::Tab);
        CHECK(f.te.selections() == Sels{sel(1, 16, 1, 17)});
        f.type("1");
        f.key(Key::Tab);
        CHECK(f.te.document().lineText(1) == "    spawn(\"hi\", 1)");
        CHECK(f.te.selections() == Sels{caretAt(1, 18)});
    }
    SUBCASE("Enter inside a stop") {
        accept(f, ed, *svc, snippetItem("f", "f(${1:x}, ${2:y})$0"));
        f.key(Key::Enter);
        f.type("z");
        f.key(Key::Tab);
        CHECK(f.te.selections().size() == 1);
        CHECK(f.te.selectedText() == "y");
    }
}

TEST_CASE("an IME commit replaces the placeholder") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    accept(f, ed, *svc, snippetItem("f", "f(${1:x}, ${2:y})$0"));
    f.ctx.queueEvent(f.win.id(), wb::TextEditingEvent{"k", 1, 0});
    f.ctx.update(0);
    REQUIRE(f.te.composing());
    f.type("ka");
    CHECK_FALSE(f.te.composing());
    CHECK(f.te.document().lineText(1) == "    f(ka, y)");
    f.key(Key::Tab);
    CHECK(f.te.selections() == Sels{sel(1, 10, 1, 11)});
}

TEST_CASE("nested stops: Tab goes inside, and overwriting the outer drops the inner") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    SUBCASE("walk") {
        accept(f, ed, *svc, snippetItem("f", "f(${1:a, ${2:b}})"));
        CHECK(f.te.selections() == Sels{sel(1, 6, 1, 10)});
        f.key(Key::Tab);
        CHECK(f.te.selections() == Sels{sel(1, 9, 1, 10)});
        f.type("q");
        f.type("r");
        f.key(Key::Tab, {.shift = true});
        CHECK(f.te.selections() == Sels{sel(1, 6, 1, 11)});  // the outer grew with the inner
    }
    SUBCASE("overwrite") {
        accept(f, ed, *svc, snippetItem("f", "f(${1:a, ${2:b}})"));
        f.type("z");
        f.key(Key::Tab);
        CHECK(f.te.selections() == Sels{caretAt(1, 8)});
        CHECK(snippetLayer(f.te).empty());
    }
}

TEST_CASE("an empty stop next to $0 grows with typing and $0 stays after it") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    accept(f, ed, *svc, snippetItem("f", "f($1$0)"));
    CHECK(f.te.selections() == Sels{caretAt(1, 6)});
    f.type("a");
    f.type("b");
    f.key(Key::Tab);
    CHECK(f.te.selections() == Sels{caretAt(1, 8)});
    CHECK(f.te.document().lineText(1) == "    f(ab)");
}

TEST_CASE("the editor going ends the session") {
    SUBCASE("the CodeEditor destroyed clears the layer") {
        CodeFixture f(kBody);
        auto svc = std::make_shared<HostService>();
        {
            CodeEditor ed(f.te, cpp());
            ed.addService(svc);
            f.caret({1, 4});
            accept(f, ed, *svc, snippetItem("f", "f(${1:x}, ${2:y})$0"));
            REQUIRE_FALSE(snippetLayer(f.te).empty());
        }
        CHECK(snippetLayer(f.te).empty());
        f.key(Key::Tab);
        CHECK(f.te.document().lineText(1) == "    f(\t, y)");
    }
    SUBCASE("the TextEdit destroyed leaves the editor inert") {
        CodeFixture f(kBody);
        auto svc = std::make_shared<HostService>();
        CodeEditor ed(f.te, cpp());
        ed.addService(svc);
        f.caret({1, 4});
        accept(f, ed, *svc, snippetItem("f", "f(${1:x}, ${2:y})$0"));
        f.te.remove();
        f.ctx.update(0);
        CHECK(ed.textEdit() == nullptr);
    }
}

TEST_CASE("a snippet accepted inside a session starts a new one") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    accept(f, ed, *svc, snippetItem("f", "f(${1:x}, ${2:y})$0"));
    f.type("g");
    CompletionResult r;
    r.items.push_back(snippetItem("g", "g($1)"));
    svc->completionReplies.back()(std::move(r));
    REQUIRE(ed.completionOpen());
    f.key(Key::Enter);
    CHECK(f.te.document().lineText(1) == "    f(g(), y)");
    CHECK(f.te.selections() == Sels{caretAt(1, 8)});
    CHECK(snippetLayer(f.te).size() == 1);
    f.key(Key::Tab);
    CHECK(f.te.selections() == Sels{caretAt(1, 9)});
    CHECK(snippetLayer(f.te).empty());
    f.key(Key::Tab);  // the first session is over too
    CHECK(f.te.document().lineText(1) == "    f(g()\t, y)");
}

TEST_CASE("a session with 1024 mirrors stays linear per keystroke") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    std::string src = "${1:v}";
    for (int i = 1; i < 1024; ++i) src += " $1";
    REQUIRE(ed.triggerCompletion());
    CompletionResult r;
    r.items.push_back(snippetItem("v", src));
    svc->completionReplies.back()(std::move(r));
    REQUIRE(ed.completionOpen());
    ed.resetStats();
    f.key(Key::Enter);
    REQUIRE(f.te.selections().size() == 1024);
    // stops (1024 and the end) plus carets, a small constant times: never stops x carets.
    const std::uint64_t bound = 8 * (1025 + 1024);
    CHECK(ed.stats().snippetStopsVisited > 0);
    CHECK(ed.stats().snippetStopsVisited <= bound);
    ed.resetStats();
    f.type("x");
    CHECK(f.te.document().lineText(1).substr(0, 11) == "    x x x x");
    CHECK(ed.stats().snippetStopsVisited > 0);
    CHECK(ed.stats().snippetStopsVisited <= bound);
    ed.resetStats();
    f.key(Key::Backspace);
    CHECK(ed.stats().snippetStopsVisited <= bound);
    CHECK(snippetLayer(f.te).size() == 1024);
}

TEST_CASE("an auto-import completion inside a stop keeps the session") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    accept(f, ed, *svc, snippetItem("f", "f(${1:x}, ${2:y})$0"));
    f.type("r");
    CompletionResult r;
    CompletionItem it;
    it.label = "result";
    it.additionalEdits = {{{{0, 0}, {0, 0}}, "#include <r>\n"}};
    r.items.push_back(std::move(it));
    svc->completionReplies.back()(std::move(r));
    REQUIRE(ed.completionOpen());
    f.key(Key::Enter);
    CHECK(f.te.document().lineText(0) == "#include <r>");
    CHECK(f.te.document().lineText(2) == "    f(result, y)");
    f.key(Key::Tab);
    CHECK(f.te.selections() == Sels{sel(2, 14, 2, 15)});
    f.key(Key::Tab);
    CHECK(f.te.selections() == Sels{caretAt(2, 16)});
}

TEST_CASE("a multi-line snippet's leading tabs become the editor's indent unit") {
    CodeFixture f("void g() {\n    \n}\n");
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    SUBCASE("spaces") {
        f.te.setIndentUsingSpaces(true, 4);
        f.caret({1, 4});
        accept(f, ed, *svc, snippetItem("if", "if (${1:c}) {\n\t${2:x}\n\t\t$0\n}"));
        CHECK(f.te.text() == "void g() {\n    if (c) {\n        x\n            \n    }\n}\n");
        f.key(Key::Tab);
        CHECK(f.te.selections() == Sels{sel(2, 8, 2, 9)});
        f.key(Key::Tab);
        CHECK(f.te.selections() == Sels{caretAt(3, 12)});
    }
    SUBCASE("two spaces") {
        f.te.setIndentUsingSpaces(true, 2);
        f.caret({1, 4});
        accept(f, ed, *svc, snippetItem("if", "if (${1:c}) {\n\t$0\n}"));
        CHECK(f.te.text() == "void g() {\n    if (c) {\n      \n    }\n}\n");
    }
    SUBCASE("tabs stay tabs") {
        f.caret({1, 4});
        accept(f, ed, *svc, snippetItem("if", "if (${1:c}) {\n\t$0\n}"));
        CHECK(f.te.text() == "void g() {\n    if (c) {\n    \t\n    }\n}\n");
    }
}

TEST_CASE("mirrors of a placeholder with nested stops follow the whole placeholder") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    accept(f, ed, *svc, snippetItem("a", "${1:a${2:b}c} = $1;"));
    CHECK(f.te.selections() == Sels{sel(1, 4, 1, 7), sel(1, 10, 1, 13)});
    f.key(Key::Tab);
    CHECK(f.te.selections() == Sels{sel(1, 5, 1, 6), sel(1, 11, 1, 12)});
    f.type("X");
    CHECK(f.te.document().lineText(1) == "    aXc = aXc;");
    f.key(Key::Tab, {.shift = true});
    CHECK(f.te.selections() == Sels{sel(1, 4, 1, 7), sel(1, 10, 1, 13)});
}

TEST_CASE("a choice stop opens the completion list with its options") {
    CodeFixture f(kBody);
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, cpp());
    ed.addService(svc);
    f.caret({1, 4});
    SUBCASE("the first stop, accepted with Enter") {
        accept(f, ed, *svc, snippetItem("f", "f(${1|a,bb,c|}) = $1;"));
        CHECK(f.te.selections() == Sels{sel(1, 6, 1, 7), sel(1, 11, 1, 12)});
        REQUIRE(ed.completionOpen());
        CHECK(ed.completionLabels() == std::vector<std::string>{"a", "bb", "c"});
        CHECK(svc->completions.size() == 1);  // the options are no request
        f.key(Key::Down);
        f.key(Key::Enter);
        CHECK_FALSE(ed.completionOpen());
        CHECK(f.te.document().lineText(1) == "    f(bb) = bb;");
        CHECK(f.te.selections() == Sels{caretAt(1, 8), caretAt(1, 14)});
        // One undo step.
        f.key(Key::Z, {.ctrl = true});
        CHECK(f.te.document().lineText(1) == "    f(a) = a;");
    }
    SUBCASE("reached with Tab, the session goes on after the accept") {
        accept(f, ed, *svc, snippetItem("f", "f(${1:x}, ${2|p,q|})$0"));
        CHECK_FALSE(ed.completionOpen());
        f.key(Key::Tab);
        CHECK(f.te.selections() == Sels{sel(1, 9, 1, 10)});
        REQUIRE(ed.completionOpen());
        CHECK(ed.completionLabels() == std::vector<std::string>{"p", "q"});
        f.key(Key::Down);
        f.key(Key::Tab);  // the list's
        CHECK(f.te.document().lineText(1) == "    f(x, q)");
        f.key(Key::Tab, {.shift = true});
        CHECK(f.te.selections() == Sels{sel(1, 6, 1, 7)});
        CHECK_FALSE(ed.completionOpen());
        f.key(Key::Tab);
        REQUIRE(ed.completionOpen());
        f.key(Key::Escape);  // closes the list only
        CHECK_FALSE(ed.completionOpen());
        f.key(Key::Tab);
        CHECK(f.te.selections() == Sels{caretAt(1, 11)});
    }
    SUBCASE("typing over the choice closes the list") {
        accept(f, ed, *svc, snippetItem("f", "f(${1|a,b|})"));
        REQUIRE(ed.completionOpen());
        f.type("z");
        CHECK(f.te.document().lineText(1) == "    f(z)");
        CHECK(ed.completionLabels() != std::vector<std::string>{"a", "b"});
        f.key(Key::Tab);
        CHECK(f.te.selections() == Sels{caretAt(1, 8)});
    }
}
