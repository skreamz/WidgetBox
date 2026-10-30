#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "highlight_fixture.hpp"
#include "widgetbox/code.hpp"

namespace {

using wb::TextPosition;
using wb::TextSelection;
using wb::code::Highlighter;
using wb::code::test::cLines;
using wb::code::test::firstWrongLine;
using wb::code::test::Fixture;
using wb::code::test::sourceLines;
using wb::code::test::spansRight;
using wb::code::test::typeAt;

constexpr std::uint64_t kIdle = Highlighter::kIdleLines;
constexpr std::uint64_t kSync = Highlighter::kSyncLines;

TextSelection caretAt(std::size_t line, std::size_t column) { return {{line, column}, {line, column}}; }

// Whether every span of `line` in the layer has class `cls` and together they cover the line.
bool allOfClass(const wb::TextEdit& te, wb::SpanLayerId layer, std::size_t line, std::uint16_t cls) {
    const auto spans = te.lineSpans(layer, line);
    if (spans.empty()) return te.document().lineLength(line) == 0;
    return std::ranges::all_of(spans, [&](const wb::TextSpan& s) { return s.cls == cls; });
}

// Runs updates until complete, checking each lexes at most `budget` lines; returns the most one
// update lexed.
std::uint64_t finishWithin(Fixture& f, const Highlighter& h, std::uint64_t budget, int limit = 200) {
    std::uint64_t most = 0;
    for (int i = 0; i < limit && !h.complete(); ++i) {
        const std::uint64_t before = h.stats().linesLexed;
        f.ctx.update(0);
        const std::uint64_t lexed = h.stats().linesLexed - before;
        CAPTURE(i);
        CHECK(lexed <= budget);
        most = std::max(most, lexed);
    }
    CHECK(h.complete());
    return most;
}

// The text with `text` removed at [from, from + text.size()) of line `line`.
void eraseAt(wb::TextEdit& te, TextPosition p, std::size_t length) {
    te.applyEdits({{{p, {p.line, p.column + length}}, ""}});
}

// A C++ lexer that throws from lexLine on a line containing "boom" while armed.
class ThrowingLexer final : public wb::code::Lexer {
public:
    bool armed = true;
    std::string_view name() const override { return inner_->name(); }
    std::span<const std::string_view> extensions() const override { return inner_->extensions(); }
    std::span<const std::string_view> classes() const override { return inner_->classes(); }
    wb::code::LexState lexLine(std::string_view line, wb::code::LexState in, wb::code::LexContext& ctx,
                               std::vector<wb::TextSpan>& out) const override {
        if (armed && line.find("boom") != std::string_view::npos) throw std::runtime_error("boom");
        return inner_->lexLine(line, in, ctx, out);
    }
    const wb::code::LanguageConfig& config() const override { return inner_->config(); }

private:
    std::shared_ptr<const wb::code::Lexer> inner_ = wb::code::cppLexer();
};

// A lexer whose region from a line "open" to a line "close" is entered in a lossy state (as a
// lexer packs one when LexContext::intern refuses): each line in it is one "string" span.
class LossyLexer final : public wb::code::Lexer {
public:
    std::string_view name() const override { return "lossy"; }
    std::span<const std::string_view> extensions() const override { return {}; }
    std::span<const std::string_view> classes() const override { return kClasses; }
    wb::code::LexState lexLine(std::string_view line, wb::code::LexState in, wb::code::LexContext&,
                               std::vector<wb::TextSpan>& out) const override {
        out.clear();
        if (in != 0) out.push_back({0, static_cast<std::uint32_t>(line.size()), 1});
        if (line == "open") return wb::code::kLexStateLossy | 1;
        if (line == "close") return 0;
        return in;
    }
    const wb::code::LanguageConfig& config() const override { return config_; }

private:
    static constexpr std::array<std::string_view, 1> kClasses{"string"};
    wb::code::LanguageConfig config_{};
};

}  // namespace

TEST_CASE("the shown lines are highlighted after the first update") {
    Fixture f(cLines(10000));
    Highlighter h(f.te, wb::code::cppLexer());
    CHECK(h.layer() == f.te.spanLayer("syntax"));
    f.ctx.update(0);
    const auto [a, b] = f.te.visibleLines();
    REQUIRE(a == 0);
    REQUIRE(b > 10);
    CHECK(spansRight(f.te, h, 0, b));
    CHECK_FALSE(f.te.lineSpans(h.layer(), 0).empty());
    CHECK(h.stats().linesLexed <= b + kSync);
    CHECK_FALSE(h.complete());
    CHECK(f.te.lineSpans(h.layer(), 9000).empty());
    // The idle timer lexes the rest, each line once.
    finishWithin(f, h, kIdle);
    CHECK(h.stats().linesLexed == 10000);
    CHECK(h.stats().idleSlices >= 10000 / kIdle);
    CHECK(spansRight(f.te, h, 0, 10000));
}

TEST_CASE("typing a letter re-lexes one line") {
    Fixture f(cLines(10000));
    Highlighter h(f.te, wb::code::cppLexer());
    SUBCASE("once everything is lexed") { f.finish(h); }
    SUBCASE("while the view is lexed only speculatively") {}
    f.caret({5000, 4});
    f.ctx.update(0);  // the idle slice lexes the shown lines
    const auto [a, b] = f.te.visibleLines();
    REQUIRE(a <= 5000);
    REQUIRE(b > 5000);
    REQUIRE(spansRight(f.te, h, a, b));
    h.resetStats();
    f.te.typeText("x");
    CHECK(f.te.document().lineText(5000) == "if (xn5000 > 0) {");
    CHECK(h.stats().linesLexed == 1);
    CHECK(spansRight(f.te, h, a, b));
    f.finish(h);
    CHECK(spansRight(f.te, h, 0, 10000));
}

TEST_CASE("an unterminated opener re-lexes to the view's end now and the rest in idle slices") {
    Fixture f(cLines(10000));
    Highlighter h(f.te, wb::code::cppLexer());
    f.ctx.update(0);
    const auto [a, b] = f.te.visibleLines();
    REQUIRE(a == 0);
    REQUIRE(b > 12);
    const std::uint16_t comment = f.te.spanClass("comment");
    h.resetStats();
    typeAt(f.te, {10, 4}, "/*");
    // At once: line 10 to the view's end, so the spans on screen are right.
    CHECK(h.stats().linesLexed == b - 10);
    CHECK(spansRight(f.te, h, 0, b));
    CHECK(f.te.lineSpans(h.layer(), 10).back().cls == comment);
    for (std::size_t line = 11; line < b; ++line) CHECK(allOfClass(f.te, h.layer(), line, comment));
    CHECK_FALSE(allOfClass(f.te, h.layer(), b, comment));  // not yet
    // Then the idle timer, kIdleLines an update.
    finishWithin(f, h, kIdle);
    CHECK(h.stats().linesLexed == 10000 - 10);
    CHECK(spansRight(f.te, h, 0, 10000));
    CHECK(allOfClass(f.te, h.layer(), 9999, comment));
}

TEST_CASE("closing the opener stops at the first matching line") {
    Fixture f(cLines(10000));
    Highlighter h(f.te, wb::code::cppLexer());
    f.finish(h);
    const auto [a, b] = f.te.visibleLines();
    REQUIRE(a == 0);
    REQUIRE(b > 13);
    h.resetStats();
    typeAt(f.te, {10, 4}, "/*");
    REQUIRE(h.stats().linesLexed == b - 10);

    SUBCASE("before the idle pass") {
        // The lines past the view still hold their code states: closing stops at the view's end.
        typeAt(f.te, {12, 4}, "*/");
        CHECK(h.stats().linesLexed == (b - 10) + (b - 12));
        CHECK(spansRight(f.te, h, 0, b + 1));
        finishWithin(f, h, kIdle);
        CHECK(h.stats().linesLexed == (b - 10) + (b - 12));
    }
    SUBCASE("after the idle pass") {
        finishWithin(f, h, kIdle);
        REQUIRE(h.stats().linesLexed == 10000 - 10);
        h.resetStats();
        typeAt(f.te, {12, 4}, "*/");
        CHECK(h.stats().linesLexed == b - 12);
        CHECK(spansRight(f.te, h, 0, b));
        // The idle pass undoes the opener's change on the rest, each line once.
        finishWithin(f, h, kIdle);
        CHECK(h.stats().linesLexed == 10000 - 12);
    }
    CHECK(spansRight(f.te, h, 0, 10000));
}

// P17: a multi-line opener typed on line 10 of a 100 000-line file re-lexes to the view's end
// at once and the rest in idle slices; deleting it restores every line within the same budgets.
void checkOpener(const std::shared_ptr<const wb::code::Lexer>& lexer, std::string_view opener) {
    // No quotes in the file, so each opener runs to its end.
    Fixture f(sourceLines(*lexer, 100000, false));
    Highlighter h(f.te, lexer);
    f.ctx.update(0);
    const auto [a, b] = f.te.visibleLines();
    REQUIRE(a == 0);
    h.resetStats();
    typeAt(f.te, {10, 4}, opener);
    CHECK(h.stats().linesLexed == b - 10);
    CHECK(spansRight(f.te, h, 0, b));
    finishWithin(f, h, kIdle, 100);
    CHECK(h.stats().linesLexed == 100000 - 10);
    // Every later line is inside the opened comment or string (as a full lex says, without
    // paying for one: the whole-file comparison runs once, after the deletion).
    const std::uint16_t cls = f.te.lineSpans(h.layer(), 99999).front().cls;
    CHECK((cls == f.te.spanClass("comment") || cls == f.te.spanClass("string")));
    std::size_t outside = 0;
    for (std::size_t line = 11; line < 100000; ++line)
        if (!allOfClass(f.te, h.layer(), line, cls)) ++outside;
    CHECK(outside == 0);

    // Deleting the opener restores every line within the budgets.
    h.resetStats();
    eraseAt(f.te, {10, 4}, opener.size());
    CHECK(h.stats().linesLexed == b - 10);
    CHECK(spansRight(f.te, h, 0, b));
    finishWithin(f, h, kIdle, 100);
    CHECK(h.stats().linesLexed == 100000 - 10);
    CHECK(spansRight(f.te, h, 0, 100000));
}

TEST_CASE("a C++ block comment opened on line 10 of 100 000 lines re-lexes to the view's end and idles") {
    checkOpener(wb::code::cppLexer(), "/*");
}
TEST_CASE("a Python triple quote opened on line 10 of 100 000 lines re-lexes to the view's end and idles") {
    checkOpener(wb::code::pythonLexer(), "\"\"\"");
}
TEST_CASE("a Lua long comment opened on line 10 of 100 000 lines re-lexes to the view's end and idles") {
    checkOpener(wb::code::luaLexer(), "--[==[");
}
TEST_CASE("a C++ raw string opened on line 10 of 100 000 lines re-lexes to the view's end and idles") {
    checkOpener(wb::code::cppLexer(), "R\"x(");
}
TEST_CASE("a C# verbatim string opened on line 10 of 100 000 lines re-lexes to the view's end and idles") {
    checkOpener(wb::code::csharpLexer(), "@\"");
}

TEST_CASE("a far jump is lexed lazily within the per-update budget") {
    std::string text = cLines(100000);
    SUBCASE("in code") {}
    SUBCASE("inside a comment opened at the top") { text.insert(0, "/* never closed\n"); }
    Fixture f(text);
    Highlighter h(f.te, wb::code::cppLexer());
    f.ctx.update(0);
    REQUIRE_FALSE(h.complete());
    const std::size_t view = f.te.visibleLines().second;
    f.te.revealPosition({90000, 0});
    int shownAfter = -1;
    for (int i = 0; i < 100 && !h.complete(); ++i) {
        const std::uint64_t before = h.stats().linesLexed;
        f.ctx.update(0);
        CAPTURE(i);
        CHECK(h.stats().linesLexed - before <= kIdle + kSync);
        const auto [a, b] = f.te.visibleLines();
        REQUIRE(a <= 90000);
        REQUIRE(b > 90000);
        if (shownAfter < 0 && !f.te.lineSpans(h.layer(), 90000).empty() && spansRight(f.te, h, a, b))
            shownAfter = i;
    }
    CHECK(h.complete());
    CHECK(spansRight(f.te, h, 0, f.te.document().lineCount()));
    if (text.starts_with("/*")) {
        // Speculated from state 0 (as code), so they are right only once the prefix arrives;
        // that re-lexes them once.
        CHECK(shownAfter > 10);
        CHECK(h.stats().linesLexed <= f.te.document().lineCount() + 2 * view);
    } else {
        // Shown right in the jump's own frame (the view pass in visibleLinesChanged), and never
        // lexed again: the speculation was right.
        CHECK(shownAfter == 0);
        CHECK(h.stats().linesLexed == 100000);
    }
}

TEST_CASE("a far jump in a fresh file shows every visible line lexed in its own frame") {
    Fixture f(cLines(100000));
    Highlighter h(f.te, wb::code::cppLexer());
    f.te.revealPosition({90000, 0});
    h.resetStats();
    f.ctx.update(0);
    const auto [a, b] = f.te.visibleLines();
    REQUIRE(a <= 90000);
    REQUIRE(b > 90000);
    CHECK(spansRight(f.te, h, a, b));
    CHECK(h.stats().linesLexed <= (b - a) + kSync);
    CHECK_FALSE(h.stateAt(a).has_value());  // speculative until the prefix arrives
}

TEST_CASE("a paste that moves the view shows every visible line lexed in its own frame") {
    Fixture f(cLines(10000));
    Highlighter h(f.te, wb::code::cppLexer());
    f.finish(h);
    const auto [a0, b0] = f.te.visibleLines();
    f.platform.clipboard = cLines(10000) + "\n";
    f.te.focus();
    f.te.setSelection(caretAt(5, 0));
    h.resetStats();
    f.te.paste();
    CHECK(h.stats().linesLexed <= b0 - a0);
    const std::uint64_t pasted = h.stats().linesLexed;
    // The paste's frame: the view follows the caret to the paste's end, far past the prefix.
    f.ctx.update(0);
    auto [a, b] = f.te.visibleLines();
    REQUIRE(a > 5000);
    CHECK(spansRight(f.te, h, a, b));
    // The idle slice (before the layout) plus the view pass.
    CHECK(h.stats().linesLexed - pasted <= kIdle + (b - a) + kSync);
    f.finish(h);
    CHECK(spansRight(f.te, h, 0, 20000));

    // Undo scrolls back to line 5: right in its own frame too.
    f.te.undo();
    REQUIRE(f.te.document().lineCount() == 10000);
    f.ctx.update(0);
    std::tie(a, b) = f.te.visibleLines();
    REQUIRE(a < 10);
    CHECK(spansRight(f.te, h, a, b));
    f.finish(h);
    CHECK(spansRight(f.te, h, 0, 10000));
}

TEST_CASE("pasting 10 000 lines lexes at most the view now") {
    Fixture f(cLines(10000));
    Highlighter h(f.te, wb::code::cppLexer());
    f.finish(h);
    const auto [a, b] = f.te.visibleLines();
    const std::uint64_t view = b - a;
    // An open comment in the paste turns everything after it into comment.
    f.platform.clipboard = "/* pasted\n" + cLines(9999) + "\n";
    f.te.setSelection(caretAt(5, 0));
    h.resetStats();
    f.te.paste();
    REQUIRE(f.te.document().lineCount() == 20000);
    CHECK(h.stats().linesLexed <= view);
    CHECK(spansRight(f.te, h, a, b));
    finishWithin(f, h, kIdle + view);
    CHECK(spansRight(f.te, h, 0, 20000));
    CHECK(allOfClass(f.te, h.layer(), 19999, f.te.spanClass("comment")));

    SUBCASE("undo of a large paste re-lexes within the budgets") {
        // The view is at the paste's end, so the undo's change (line 5) is above it: it re-lexes
        // at most kSyncLines lines at once (the following lines' states all differ).
        h.resetStats();
        f.te.undo();
        REQUIRE(f.te.document().lineCount() == 10000);
        CHECK(h.stats().linesLexed <= kSync);
        finishWithin(f, h, kIdle + view);
        CHECK(h.stats().linesLexed <= 10000);
        CHECK(spansRight(f.te, h, 0, 10000));
    }
}

TEST_CASE("a hundred carets re-lex at most a hundred lines plus the state changes") {
    Fixture f(cLines(10000));
    Highlighter h(f.te, wb::code::cppLexer());
    f.finish(h);
    const auto [a, b] = f.te.visibleLines();
    std::vector<TextSelection> carets;
    for (std::size_t line = 1001; line < 1200; line += 2) carets.push_back(caretAt(line, 4));
    REQUIRE(carets.size() == 100);
    f.te.setSelections(carets, 0);
    SUBCASE("a letter") {
        h.resetStats();
        f.te.typeText("x");
        CHECK(h.stats().linesLexed == 100);
        f.finish(h);
        CHECK(h.stats().linesLexed == 100);
    }
    SUBCASE("a line break at each") {
        // Each change shifts the states and re-lexes its first line at once (the carets are below
        // the view, so the inserted lines wait for the idle pass); nothing starts over.
        h.resetStats();
        f.te.typeText("\n");
        REQUIRE(f.te.document().lineCount() == 10100);
        CHECK(h.stats().linesLexed == 100);
        finishWithin(f, h, kIdle);
        CHECK(h.stats().linesLexed == 200);
        CHECK(spansRight(f.te, h, 0, 10100));
    }
    SUBCASE("an opener at each") {
        h.resetStats();
        f.te.typeText("/*");
        CHECK(h.stats().linesLexed <= 100 + (b - a));
        finishWithin(f, h, kIdle);
        CHECK(h.stats().linesLexed <= 100 + 10000);
    }
    SUBCASE("an opener at each with the view at their end") {
        // Most carets are above the view. Each change re-lexes its line, the next one (now in
        // the comment) and the next caret's line (entered in the comment), then the state
        // matches: at most three lines a caret, plus the view.
        f.te.revealPosition({1200, 0});
        f.ctx.update(0);
        f.finish(h);
        const auto [va, vb] = f.te.visibleLines();
        REQUIRE(va > 1001);
        REQUIRE(vb <= 1300);
        f.te.setSelections(carets, 0);
        h.resetStats();
        f.te.typeText("/*");
        CHECK(h.stats().linesLexed <= 3 * carets.size() + (vb - va));
        CHECK(spansRight(f.te, h, va, vb));
        finishWithin(f, h, kIdle);
        CHECK(spansRight(f.te, h, 0, 10000));
        // Its undo: the same bound.
        h.resetStats();
        f.te.undo();
        CHECK(h.stats().linesLexed <= 3 * carets.size() + (vb - va));
        finishWithin(f, h, kIdle);
    }
    CHECK(spansRight(f.te, h, 0, f.te.document().lineCount()));
}

TEST_CASE("one edit call re-lexes each touched line once however many changes it holds") {
    SUBCASE("500 carets on one 20 000-byte line") {
        std::string line;
        while (line.size() < 20000) line += "int a = b + c; ";
        Fixture f(line + "\n" + cLines(1000));
        Highlighter h(f.te, wb::code::cppLexer());
        f.finish(h);
        std::vector<TextSelection> carets;
        for (std::size_t c = 0; c < 500; ++c) carets.push_back(caretAt(0, c * 40));
        f.te.setSelections(carets, 0);
        h.resetStats();
        f.te.typeText("x");
        REQUIRE(f.te.document().lineLength(0) == line.size() + 500);
        // Line 0 once (and the line after it, to see the state match), not once per change.
        CHECK(h.stats().linesLexed <= 2);
        CHECK(h.stats().bytesLexed <= 2 * f.te.document().lineLength(0));
        CHECK(spansRight(f.te, h, 0, f.te.visibleLines().second));
        // Its undo is one call too.
        h.resetStats();
        f.te.undo();
        CHECK(h.stats().bytesLexed <= 2 * f.te.document().lineLength(0));
        CHECK(spansRight(f.te, h, 0, f.te.visibleLines().second));
    }
    SUBCASE("100 carets on 100 lines") {
        Fixture f(cLines(1000));
        Highlighter h(f.te, wb::code::cppLexer());
        f.finish(h);
        std::vector<TextSelection> carets;
        for (std::size_t l = 1; l < 200; l += 2) carets.push_back(caretAt(l, 4));
        f.te.setSelections(carets, 0);
        h.resetStats();
        f.te.typeText("x");
        std::uint64_t bytes = 0;
        for (const TextSelection& c : carets) bytes += f.te.document().lineLength(c.caret.line);
        CHECK(h.stats().linesLexed == 100);
        CHECK(h.stats().bytesLexed == bytes);
        // A line break at each: every changed line once, plus the lines it inserted.
        h.resetStats();
        f.te.typeText("\n");
        CHECK(h.stats().linesLexed <= 200 + 1);
        f.finish(h);
        CHECK(spansRight(f.te, h, 0, f.te.document().lineCount()));
    }
}

TEST_CASE("setText and setDocument start over") {
    Fixture f("auto s = R\"abc(\nraw\n)abc\";\n" + cLines(3000));
    Highlighter h(f.te, wb::code::cppLexer());
    f.finish(h);
    CHECK(h.context().size() == 1);
    CHECK(h.context().text(1) == "abc");

    SUBCASE("setText") {
        h.resetStats();
        f.te.setText("int a;\n/* b\nc */ int d;\n" + cLines(5000));
        // The context is cleared: nothing interned from the old text survives.
        CHECK(h.context().size() == 0);
        CHECK_FALSE(h.complete());
        // Nothing is lexed inside the reset (TextEdit's own reset handler may run after this
        // one and drop the spans): the view is lexed in the next frame, from visibleLinesChanged.
        CHECK(h.stats().linesLexed == 0);
        f.ctx.update(0);
        const auto [a, b] = f.te.visibleLines();
        CHECK(h.stats().linesLexed <= b + kSync);
        CHECK(spansRight(f.te, h, a, b));
        CHECK(*h.stateAt(2) != 0);
        finishWithin(f, h, kIdle);
        CHECK(spansRight(f.te, h, 0, 5003));
    }
    SUBCASE("setDocument") {
        auto old = f.te.sharedDocument();
        auto doc = std::make_shared<wb::TextDocument>("int a;\n/* b\nc */ int d;\n" + cLines(5000));
        f.te.setDocument(doc);
        CHECK_FALSE(h.complete());
        CHECK_FALSE(h.stateAt(0).has_value());
        f.finish(h);
        CHECK(h.context().size() == 0);
        CHECK(spansRight(f.te, h, 0, 5003));
        // Edits to the old document no longer reach the layer.
        old->applyEdits(std::vector<wb::TextReplace>{{{{0, 0}, {0, 0}}, "/*"}});
        CHECK(h.complete());
        CHECK(spansRight(f.te, h, 0, 5003));
        // And edits to the new one do.
        typeAt(f.te, {0, 0}, "/*");
        CHECK(spansRight(f.te, h, 0, 10));
        f.finish(h);
        CHECK(spansRight(f.te, h, 0, 5003));
    }
    SUBCASE("setDocument away and back before any update") {
        // TextEdit drops every span on each setDocument, though the document is the same one.
        auto mine = f.te.sharedDocument();
        f.te.setDocument(std::make_shared<wb::TextDocument>("other"));
        f.te.setDocument(mine);
        f.ctx.update(0);
        const auto [a, b] = f.te.visibleLines();
        CHECK(spansRight(f.te, h, a, b));
        f.finish(h);
        CHECK(spansRight(f.te, h, 0, 3003));
        // TextEdit now listens to the document's reset after the Highlighter: a later setText
        // still leaves the view coloured.
        f.te.setText("int a;\n/* b\nc */ int d;\n" + cLines(2000));
        f.ctx.update(0);
        CHECK(spansRight(f.te, h, 0, f.te.visibleLines().second));
        f.finish(h);
        CHECK(spansRight(f.te, h, 0, 2003));
    }
    SUBCASE("setDocument away and back, then an edit, before any update") {
        auto mine = f.te.sharedDocument();
        f.te.setDocument(std::make_shared<wb::TextDocument>("other"));
        f.te.setDocument(mine);
        typeAt(f.te, {5, 4}, "x");
        CHECK(spansRight(f.te, h, 0, f.te.visibleLines().second));
        f.finish(h);
        CHECK(spansRight(f.te, h, 0, 3003));
    }
    SUBCASE("a document swapped then edited before any update") {
        auto doc = std::make_shared<wb::TextDocument>(cLines(3000));
        f.te.setDocument(doc);
        typeAt(f.te, {1, 4}, "/*");
        // Seen through the edit (TextEdit::edited), before any layout: the view is right at once.
        CHECK(h.stateAt(0) == wb::code::LexState{0});
        CHECK(spansRight(f.te, h, 0, f.te.visibleLines().second));
        f.finish(h);
        CHECK(spansRight(f.te, h, 0, 3000));
        CHECK(h.stats().linesLexed > 0);
    }
}

TEST_CASE("setDocument away and back is seen with no span in the view or near the top") {
    // 300 lines that lex to no span (identifiers alone), then code with spans.
    std::string text;
    for (int i = 0; i < 300; ++i) text += "abc def\n";
    text += cLines(2000);
    Fixture f(text);
    Highlighter h(f.te, wb::code::cppLexer());
    f.finish(h);
    REQUIRE(f.te.lineSpans(h.layer(), 0).empty());
    REQUIRE_FALSE(f.te.lineSpans(h.layer(), 1000).empty());
    // The first line with spans becomes one without: no line near the top or in view has any.
    f.te.applyEdits({{{{300, 0}, {300, f.te.document().lineLength(300)}}, "abc"}});
    REQUIRE(f.te.lineSpans(h.layer(), 300).empty());
    auto mine = f.te.sharedDocument();
    f.te.setDocument(std::make_shared<wb::TextDocument>("other"));
    f.te.setDocument(mine);
    f.ctx.update(0);
    CHECK_FALSE(h.complete());
    f.finish(h);
    // Scrolled there later: coloured.
    f.caret({1000, 0});
    const auto [a, b] = f.te.visibleLines();
    REQUIRE(a <= 1000);
    CHECK_FALSE(f.te.lineSpans(h.layer(), 1000).empty());
    CHECK(spansRight(f.te, h, a, b));
    CHECK(spansRight(f.te, h, 0, 2300));
}

TEST_CASE("two views sharing a document each stay right") {
    Fixture f(cLines(2000));
    auto& te2 = f.col.add<wb::TextEdit>();
    te2.layout().stretch = 1;
    te2.setDocument(f.te.sharedDocument());
    Highlighter h1(f.te, wb::code::cppLexer());
    Highlighter h2(te2, wb::code::luaLexer());
    f.ctx.update(0);
    typeAt(f.te, {3, 4}, "/*");
    CHECK(spansRight(f.te, h1, 0, f.te.visibleLines().second));
    CHECK(spansRight(te2, h2, 0, te2.visibleLines().second));
    for (int i = 0; i < 50 && !(h1.complete() && h2.complete()); ++i) f.ctx.update(0);
    CHECK(spansRight(f.te, h1, 0, 2000));
    CHECK(spansRight(te2, h2, 0, 2000));
}

TEST_CASE("setLexer mid-idle-lex starts over") {
    Fixture f(cLines(10000));
    Highlighter h(f.te, wb::code::cppLexer());
    f.ctx.update(0);
    f.ctx.update(0);
    REQUIRE_FALSE(h.complete());
    h.resetStats();
    h.setLexer(wb::code::luaLexer());
    CHECK(h.lexer() == wb::code::luaLexer());
    // The view at once, from the top, with the new lexer.
    const auto [a, b] = f.te.visibleLines();
    CHECK(h.stats().linesLexed == b);
    CHECK(spansRight(f.te, h, 0, b));
    finishWithin(f, h, kIdle);
    CHECK(h.stats().linesLexed == 10000);
    // The layer holds only Lua spans: exactly a full Lua lex's, on every line.
    CHECK(spansRight(f.te, h, 0, 10000));

    // The same lexer again does nothing.
    h.setLexer(wb::code::luaLexer());
    CHECK(h.complete());
    CHECK(h.stats().linesLexed == 10000);

    // A null lexer clears the layer and lexes nothing.
    h.setLexer(nullptr);
    CHECK(h.complete());
    for (std::size_t line = 0; line < 10000; ++line) REQUIRE(f.te.lineSpans(h.layer(), line).empty());
    typeAt(f.te, {3, 4}, "/*");
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(h.stats().linesLexed == 10000);
    CHECK(f.te.lineSpans(h.layer(), 3).empty());
    CHECK_FALSE(h.stateAt(0).has_value());

    // And back.
    h.setLexer(wb::code::cppLexer());
    finishWithin(f, h, kIdle);
    CHECK(spansRight(f.te, h, 0, 10000));
}

TEST_CASE("a lossy state never matches so re-lexing continues past it") {
    // Line 1 opens the region, line 60 closes it.
    std::string text = "a\nopen";
    for (int i = 0; i < 58; ++i) text += "\nx";
    text += "\nclose\n" + cLines(1000);
    Fixture f(text);
    Highlighter h(f.te, std::make_shared<LossyLexer>());
    f.finish(h);
    const auto [a, b] = f.te.visibleLines();
    REQUIRE(a == 0);
    REQUIRE(b < 60);
    CHECK(spansRight(f.te, h, 0, 1061));
    // A letter inside the region: the next line's state equals the one it was lexed with, but a
    // lossy state is never known to match, so the re-lex runs to the view's end at once and to
    // the region's end in the idle pass, where the state is exact again.
    h.resetStats();
    typeAt(f.te, {5, 1}, "y");
    CHECK(h.stats().linesLexed == b - 5);
    f.finish(h);
    CHECK(h.stats().linesLexed == 61 - 5);
    CHECK(spansRight(f.te, h, 0, 1061));
    // stateAt reports a lossy entering state as it is (the line is lexed and in the prefix).
    REQUIRE(h.stateAt(30).has_value());
    CHECK((*h.stateAt(30) & wb::code::kLexStateLossy) != 0);
}

TEST_CASE("stateAt reports entering states of consistent lines") {
    Fixture f("int a;\n/* open\ninside\nclose */ int b;\n" + cLines(10000));
    Highlighter h(f.te, wb::code::cppLexer());
    f.ctx.update(0);
    CHECK(h.stateAt(0) == wb::code::LexState{0});
    CHECK(h.stateAt(1) == wb::code::LexState{0});
    REQUIRE(h.stateAt(2).has_value());
    CHECK(*h.stateAt(2) != 0);  // inside a block comment
    CHECK(h.stateAt(3) == h.stateAt(2));
    CHECK(h.stateAt(4) == wb::code::LexState{0});
    // Unlexed: nullopt.
    CHECK_FALSE(h.stateAt(9000).has_value());
    CHECK_FALSE(h.stateAt(20000).has_value());
    // Lexed only speculatively (a far jump): not consistent yet.
    f.caret({9000, 0});
    f.ctx.update(0);
    REQUIRE_FALSE(f.te.lineSpans(h.layer(), 9000).empty());
    CHECK_FALSE(h.stateAt(9000).has_value());
    f.finish(h);
    CHECK(h.stateAt(9000) == wb::code::LexState{0});
    // An edit above a line makes it unknown until it is re-lexed and found consistent.
    typeAt(f.te, {4, 0}, "/*");
    CHECK(h.stateAt(4) == wb::code::LexState{0});
    CHECK(*h.stateAt(5) != 0);
    CHECK_FALSE(h.stateAt(9000).has_value());
    f.finish(h);
    CHECK(*h.stateAt(9000) != 0);
}

TEST_CASE("destroying the TextEdit leaves the highlighter inert") {
    Fixture f(cLines(10000));
    auto h = std::make_unique<Highlighter>(f.te, wb::code::cppLexer());
    f.ctx.update(0);
    f.ctx.update(0);
    REQUIRE_FALSE(h->complete());  // the idle timer is pending
    SUBCASE("the window first") {
        f.ctx.destroyWindow(f.win);
        f.ctx.update(0);
        f.ctx.update(0);
        CHECK(h->complete());
        CHECK_FALSE(h->stateAt(0).has_value());
        const std::uint64_t lexed = h->stats().linesLexed;
        h->setLexer(wb::code::luaLexer());
        CHECK(h->stats().linesLexed == lexed);
        h.reset();
        f.ctx.update(0);
    }
    SUBCASE("the highlighter first") {
        const wb::SpanLayerId layer = h->layer();
        h.reset();
        // Its layer is cleared and its timer cancelled.
        CHECK(f.te.lineSpans(layer, 0).empty());
        f.ctx.update(0);
        typeAt(f.te, {0, 0}, "/*");
        f.ctx.update(0);
        CHECK(f.te.lineSpans(layer, 0).empty());
    }
}

TEST_CASE("a raw string delimiter round-trips through the context") {
    Fixture f("auto s = R\"abc(\nmiddle )abd\" still raw\n)abc\";\nint x = 1;\n" + cLines(3000));
    Highlighter h(f.te, wb::code::cppLexer());
    f.finish(h);
    const std::uint16_t str = f.te.spanClass("string");
    CHECK(allOfClass(f.te, h.layer(), 1, str));
    CHECK_FALSE(allOfClass(f.te, h.layer(), 3, str));
    // An edit inside: line 1 leaves the same interned delimiter, so line 2 matches and stops it.
    h.resetStats();
    typeAt(f.te, {1, 0}, "x");
    CHECK(h.stats().linesLexed == 1);
    CHECK(spansRight(f.te, h, 0, 10));
    // Another delimiter: the string no longer closes on line 2, and the context interns it.
    h.resetStats();
    typeAt(f.te, {0, 14}, "d");
    REQUIRE(f.te.document().lineText(0) == "auto s = R\"abcd(");
    CHECK(h.context().size() == 2);
    const auto [a, b] = f.te.visibleLines();
    CHECK(h.stats().linesLexed == b);
    CHECK(allOfClass(f.te, h.layer(), 3, str));
    CHECK(spansRight(f.te, h, 0, b));
    // Back: line 1 is entered with the old id again, and the rest returns to code.
    eraseAt(f.te, {0, 14}, 1);
    CHECK(spansRight(f.te, h, 0, b));
    f.finish(h);
    CHECK(spansRight(f.te, h, 0, 3004));
    CHECK_FALSE(allOfClass(f.te, h.layer(), 3, str));
}

TEST_CASE("a throwing lexer propagates and the highlighter resumes") {
    Fixture f(cLines(5000));
    auto lexer = std::make_shared<ThrowingLexer>();
    Highlighter h(f.te, lexer);
    f.ctx.update(0);
    // An edit lexed at once throws out of the edit; the document holds the edit.
    f.te.setSelection(caretAt(2, 4));
    CHECK_THROWS_AS(f.te.typeText("boom"), std::runtime_error);
    CHECK(f.te.document().lineText(2).starts_with("    boom"));
    CHECK_FALSE(h.stateAt(2).has_value());
    lexer->armed = false;
    // The next edit resumes, and the line that threw is lexed again.
    typeAt(f.te, {0, 0}, " ");
    f.finish(h);
    CHECK(spansRight(f.te, h, 0, 5000));
}

TEST_CASE("a change the highlighter missed is seen by the revision and starts over") {
    Fixture f(cLines(3000));
    // A handler connected before the Highlighter's: when it throws, the document skips the later
    // handlers of that emission, so the Highlighter never sees that change.
    bool armed = false;
    wb::ScopedConnection thrower = f.te.document().changed.connect([&](const wb::TextChange&) {
        if (std::exchange(armed, false)) throw std::runtime_error("host");
    });
    Highlighter h(f.te, wb::code::cppLexer());
    f.finish(h);
    armed = true;
    CHECK_THROWS_AS(typeAt(f.te, {3, 4}, "/*"), std::runtime_error);
    // Another edit before any update: its revision is not the next one the Highlighter expects.
    typeAt(f.te, {20, 4}, "x");
    CHECK(spansRight(f.te, h, 0, f.te.visibleLines().second));
    f.finish(h);
    CHECK(spansRight(f.te, h, 0, 3000));
}
