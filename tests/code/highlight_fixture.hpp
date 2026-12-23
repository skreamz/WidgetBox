#pragma once
// The Highlighter tests' window (test_highlighter.cpp, test_highlighter_perf.cpp): a TextEdit
// filling a Column in a 600 x 400 window over FakePlatform, as the 2e-2 contract test's Fixture,
// plus generated source files and a whole-document reference lex to compare spans with.

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/code.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/text_document.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/widgets.hpp"

namespace wb::code::test {

struct Fixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win;
    wb::Column& col;
    wb::TextEdit& te;

    explicit Fixture(std::string_view text = {}, wb::Size size = {600, 400})
        : win(ctx.createWindow({.size = size})), col(win.root().add<wb::Column>()), te(col.add<wb::TextEdit>()) {
        ctx.setPlatform(&platform);
        ctx.setAppleModifiers(false);  // Ctrl is Primary
        te.setText(text);
        te.layout().stretch = 1;
        ctx.update(0);
    }
    // Focuses the editor with one caret at p, revealed and laid out.
    void caret(wb::TextPosition p) {
        te.focus();
        te.setSelection({p, p});
        te.revealPosition(p);
        ctx.update(0);
    }
    // Runs updates until the highlighter is complete (at most `limit`); returns how many ran.
    int finish(const Highlighter& h, int limit = 200) {
        int n = 0;
        for (; n < limit && !h.complete(); ++n) ctx.update(0);
        return n;
    }
};

// n lines of C-family code in 20-line blocks: "if (nI > 0) {", 18 statements, "}"; no
// multi-line construct. Valid enough for the C++ and C# lexers. Without `quotes`, no line holds
// a quote character (a multi-line string opened above then runs to the end).
inline std::string cLines(std::size_t n, bool quotes = true) {
    const std::string arg = quotes ? "\"s\"" : "0";
    std::string s;
    for (std::size_t i = 0; i < n; ++i) {
        if (i) s += '\n';
        const std::string num = std::to_string(i);
        if (i % 20 == 0) s += "if (n" + num + " > 0) {";
        else if (i % 20 == 19) s += "}";
        else s += "    int v" + num + " = " + num + " + f(" + arg + "); // note";
    }
    return s;
}

// n lines of Lua in 20-line blocks.
inline std::string luaLines(std::size_t n, bool quotes = true) {
    const std::string arg = quotes ? "\"s\"" : "0";
    std::string s;
    for (std::size_t i = 0; i < n; ++i) {
        if (i) s += '\n';
        const std::string num = std::to_string(i);
        if (i % 20 == 0) s += "if n" + num + " > 0 then";
        else if (i % 20 == 19) s += "end";
        else s += "    local v" + num + " = " + num + " .. f(" + arg + ") -- note";
    }
    return s;
}

// n lines of Python in 20-line blocks.
inline std::string pythonLines(std::size_t n, bool quotes = true) {
    const std::string arg = quotes ? "'s'" : "0";
    std::string s;
    for (std::size_t i = 0; i < n; ++i) {
        if (i) s += '\n';
        const std::string num = std::to_string(i);
        if (i % 20 == 0) s += "if n" + num + " > 0:";
        else s += "    v" + num + " = " + num + " + f(" + arg + ")  # note";
    }
    return s;
}

// n lines in the lexer's language.
inline std::string sourceLines(const Lexer& lexer, std::size_t n, bool quotes = true) {
    if (lexer.name() == "lua") return luaLines(n, quotes);
    if (lexer.name() == "python") return pythonLines(n, quotes);
    return cLines(n, quotes);
}

// The spans a full lex from the top gives the lines [first, last), mapped to te's classes.
inline std::vector<std::vector<wb::TextSpan>> referenceSpans(wb::TextEdit& te, const Lexer& lexer, std::size_t first,
                                                             std::size_t last) {
    std::vector<std::uint16_t> map;
    for (std::string_view c : lexer.classes()) map.push_back(te.spanClass(c));
    LexContext ctx;
    LexState st = 0;
    std::string text;
    std::vector<wb::TextSpan> spans;
    std::vector<std::vector<wb::TextSpan>> out;
    last = std::min(last, te.document().lineCount());
    for (std::size_t line = 0; line < last; ++line) {
        te.document().lineText(line, text);
        st = lexer.lexLine(text, st, ctx, spans);
        if (line < first) continue;
        for (wb::TextSpan& sp : spans) sp.cls = map[sp.cls - 1];
        std::erase_if(spans, [](const wb::TextSpan& sp) { return sp.begin == sp.end; });
        out.push_back(spans);
    }
    return out;
}

// The first line in [first, last) whose highlighter spans differ from a full lex's, or last.
inline std::size_t firstWrongLine(wb::TextEdit& te, const Highlighter& h, std::size_t first, std::size_t last) {
    last = std::min(last, te.document().lineCount());
    const auto want = referenceSpans(te, *h.lexer(), first, last);
    for (std::size_t line = first; line < last; ++line) {
        const auto got = te.lineSpans(h.layer(), line);
        const auto& w = want[line - first];
        if (!std::equal(got.begin(), got.end(), w.begin(), w.end())) return line;
    }
    return last;
}

inline bool spansRight(wb::TextEdit& te, const Highlighter& h, std::size_t first, std::size_t last) {
    return firstWrongLine(te, h, first, last) == std::min(last, te.document().lineCount());
}

// Types `text` at p through the TextEdit's typing path (one caret there, not revealed).
inline void typeAt(wb::TextEdit& te, wb::TextPosition p, std::string_view text) {
    te.setSelection({p, p});
    te.typeText(text);
}

}  // namespace wb::code::test
