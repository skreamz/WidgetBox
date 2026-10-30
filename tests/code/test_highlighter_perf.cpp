// Counted budgets of the Highlighter (never wall-clock): bytes per keystroke, the first frame of
// a newly opened large file, the idle slice's bound, and one pass per line for each lexer.

#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

#include "highlight_fixture.hpp"
#include "widgetbox/code.hpp"

using wb::code::Highlighter;
using wb::code::test::cLines;
using wb::code::test::Fixture;
using wb::code::test::sourceLines;
using wb::code::test::spansRight;

TEST_CASE("bytes lexed per keystroke are the edited line's") {
    Fixture f(cLines(10000));
    Highlighter h(f.te, wb::code::cppLexer());
    f.finish(h);
    f.caret({5000, 4});
    h.resetStats();
    f.te.typeText("x");
    CHECK(h.stats().linesLexed == 1);
    CHECK(h.stats().bytesLexed == f.te.document().lineLength(5000));
    CHECK(h.stats().idleSlices == 0);
}

TEST_CASE("opening a 100 000-line C++ file lexes the view first") {
    Fixture f;
    Highlighter h(f.te, wb::code::cppLexer());
    f.ctx.update(0);
    h.resetStats();
    f.te.setText(cLines(100000));
    f.ctx.update(0);
    const auto [a, b] = f.te.visibleLines();
    REQUIRE(a == 0);
    REQUIRE(b > 10);
    CHECK(h.stats().linesLexed <= b + Highlighter::kSyncLines);
    CHECK(h.stats().idleSlices == 0);
    CHECK(spansRight(f.te, h, 0, b));
    CHECK_FALSE(h.complete());

    SUBCASE("idle lexing never exceeds kIdleLines per update") {
        h.resetStats();
        std::uint64_t most = 0;
        for (int i = 0; i < 60; ++i) {
            const std::uint64_t before = h.stats().linesLexed;
            f.ctx.update(0);
            most = std::max(most, h.stats().linesLexed - before);
        }
        CHECK(most <= Highlighter::kIdleLines);
        CHECK(most > 0);
        // 100 000 lines at kIdleLines an update: 50 updates, each line once.
        CHECK(h.complete());
        CHECK(h.stats().linesLexed == 100000 - b);
        CHECK(h.stats().idleSlices == (100000 - b + Highlighter::kIdleLines - 1) / Highlighter::kIdleLines);
        CHECK(spansRight(f.te, h, 0, 100000));
    }
}

TEST_CASE("highlighting a 10 000-line file completes in one pass") {
    for (const auto& lexer :
         {wb::code::luaLexer(), wb::code::pythonLexer(), wb::code::cppLexer(), wb::code::csharpLexer()}) {
        CAPTURE(lexer->name());
        Fixture f(sourceLines(*lexer, 10000));
        Highlighter h(f.te, lexer);
        f.finish(h);
        CHECK(h.complete());
        CHECK(h.stats().linesLexed == 10000);
        CHECK(spansRight(f.te, h, 0, 10000));
    }
}

TEST_CASE("idle slices are bounded in bytes as well as lines") {
    // 160 lines of 16 KiB: a line budget alone would lex all of them in one slice.
    std::string line;
    while (line.size() < 16 * 1024) line += "int a = 1; ";
    std::string text;
    for (int i = 0; i < 160; ++i) text += line + "\n";
    Fixture f(text);
    Highlighter h(f.te, wb::code::cppLexer());
    std::uint64_t most = 0;
    for (int i = 0; i < 200 && !h.complete(); ++i) {
        const std::uint64_t before = h.stats().bytesLexed;
        f.ctx.update(0);
        most = std::max(most, h.stats().bytesLexed - before);
    }
    CHECK(h.complete());
    CHECK(most > 0);
    // A slice stops once it has lexed kIdleBytes (always at least one line).
    CHECK(most <= Highlighter::kIdleBytes + line.size());
    CHECK(h.stats().idleSlices >= (160 * line.size()) / (Highlighter::kIdleBytes + line.size()) - 1);
    CHECK(spansRight(f.te, h, 0, 161));
}
