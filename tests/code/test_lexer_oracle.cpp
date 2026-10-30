// The whole-document oracle: for random documents (fixed seeds), each line lexer threaded through
// its LexState must give every non-blank byte the same coarse class (comment, string, other) as a
// reference lexer that sees the whole text as one stream (lex_reference.hpp). Unlike the
// incremental differential test, this catches a state that loses information affecting later
// lines. Documents whose states go lossy, or that nest deeper than a state carries, are skipped
// (counted, and most are compared). A mismatch is shrunk (fragments dropped while it persists)
// and reported.

#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "lex_golden.hpp"
#include "lex_reference.hpp"
#include "widgetbox/code.hpp"

namespace {

using wb::code::LexState;

enum class Lang { Cpp, Csharp, Lua, Python };

// The reference classes of `text`, or false when the reference marks it out of scope.
bool referenceClasses(Lang lang, const std::string& text, std::vector<char>& classes) {
    namespace ref = wb::code::test::ref;
    switch (lang) {
        case Lang::Cpp: {
            ref::CppRef r(text, classes);
            r.run();
            return !r.bad;
        }
        case Lang::Csharp: {
            ref::CsRef r(text, classes);
            r.run();
            return !r.bad;
        }
        case Lang::Lua: {
            ref::LuaRef r(text, classes);
            r.run();
            return !r.bad;
        }
        case Lang::Python: {
            ref::PyRef r(text, classes);
            r.run();
            return !r.bad;
        }
    }
    return false;
}

// The line lexer's classes of `text` (one context, states threaded), or false when a state went
// lossy.
bool lineClasses(const wb::code::Lexer& lexer, const std::string& text, std::vector<char>& classes) {
    classes.assign(text.size(), 'O');
    wb::code::LexContext ctx;
    LexState state = 0;
    std::vector<wb::TextSpan> spans;
    std::size_t start = 0;
    bool exact = true;
    for (const std::string_view line : wb::code::test::splitLines(text)) {
        state = lexer.lexLine(line, state, ctx, spans);
        if (state & wb::code::kLexStateLossy) exact = false;
        for (const wb::TextSpan& s : spans) {
            const std::string_view cls = lexer.classes()[s.cls - 1];
            const char c = cls == "comment" ? 'C' : (cls == "string" || cls == "escape") ? 'S' : 'O';
            for (std::uint32_t i = s.begin; i < s.end; ++i) classes[start + i] = c;
        }
        start += line.size() + 1;
    }
    return exact;
}

// 1 when `text` is compared and differs, 0 when it agrees, -1 when it is skipped.
int differs(Lang lang, const wb::code::Lexer& lexer, const std::string& text) {
    std::vector<char> want, got;
    if (!referenceClasses(lang, text, want) || !lineClasses(lexer, text, got)) return -1;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '\n' || c == ' ' || c == '\t') continue;
        if (want[i] != got[i]) return 1;
    }
    return 0;
}

void checkAgainstReference(Lang lang, const wb::code::Lexer& lexer, std::span<const std::string_view> fragments,
                           std::uint32_t seed, int docs) {
    std::mt19937 rng(seed);
    const auto build = [&](const std::vector<std::size_t>& picks) {
        std::string text;
        for (const std::size_t i : picks) text += fragments[i];
        return text;
    };
    int compared = 0, skipped = 0, mismatches = 0;
    std::string firstShrunk;
    for (int d = 0; d < docs; ++d) {
        std::vector<std::size_t> picks(1 + rng() % 40);
        for (std::size_t& p : picks) p = rng() % fragments.size();
        const int r = differs(lang, lexer, build(picks));
        if (r < 0) {
            ++skipped;
            continue;
        }
        ++compared;
        if (r == 0) continue;
        if (++mismatches > 1) continue;
        // Shrink the first mismatch: drop fragments while it still differs.
        for (bool progress = true; progress;) {
            progress = false;
            for (std::size_t i = 0; i < picks.size(); ++i) {
                std::vector<std::size_t> fewer = picks;
                fewer.erase(fewer.begin() + static_cast<std::ptrdiff_t>(i));
                if (differs(lang, lexer, build(fewer)) == 1) {
                    picks = std::move(fewer);
                    progress = true;
                    break;
                }
            }
        }
        firstShrunk = build(picks);
    }
    CAPTURE(firstShrunk);
    CAPTURE(compared);
    CAPTURE(skipped);
    CHECK(mismatches == 0);
    CHECK(compared > docs * 9 / 10);
}

}  // namespace

TEST_CASE("the cpp lexer's states lose nothing against a whole-document reference") {
    static constexpr auto kFragments = std::to_array<std::string_view>({
        "\n", "\n", "\n", " ", "int ", "x", "f(", ")", ";", "{", "}", "/*", "*/", "//", "\\", "\\\n", "\"", "'",
        "\"s\\n\"", "'a'", "R\"x(", ")x\"", "R\"(", ")\"", "u8R\"ab(", ")ab\"", "LR\"(", "R\"a b(",
        "R\"abcdefghijklmnopq(", "#if 0\n", "#if 1\n", "#endif\n", "#else\n", "#elif X\n", "#elif 0\n",
        "#elif false\n", "#ifdef Y\n", "#define M \\\n", "#include <a>\n", "#include \\\n", "<b>", "1'000", "0x1p3",
        "_km", "true", "return ", "\"\\u{41}\"", "#", "  #  if 0\n", "u8\"", "L'", "'\\\n", "\"\\\n", "// c \\\n",
        "#define S \"a\\\n", "#error x /* y\n", "z */ w\n", "#if 0 // c\n", "\"#endif\"", "*/ #define Q\n",
        "override", "final", "struct "});
    checkAgainstReference(Lang::Cpp, *wb::code::cppLexer(), kFragments, 7u, 6000);
    checkAgainstReference(Lang::Cpp, *wb::code::cppLexer(), kFragments, 20261027u, 6000);
}

TEST_CASE("the csharp lexer's states lose nothing against a whole-document reference") {
    static constexpr auto kFragments = std::to_array<std::string_view>({
        "\n", "\n", "\n", " ", "int ", "x", "f(", ")", ";", "{", "}", "{{", "}}", "/*", "*/", "//", "\\", "\"",
        "'", "\"\"\"", "\"\"\"\"", "$\"", "$$\"\"\"", "$\"\"\"", "@\"", "$@\"", "@$\"", "\"\"", ":", "::", "N2",
        "(", "[", "]", "@class", "var ", "#region a \"b // c\n", "#if X // d\n", "#line 1 \"f\"\n", "\"s\\n\"",
        "'a'", "1_000", "$\"{", "}\"", "u8", "\"\\{", "'{'", "'\"'", "a ? b : c", "$$\"\"\"{{", "}}\"\"\"",
        "/* x\n", "file ", "set;", "get "});
    checkAgainstReference(Lang::Csharp, *wb::code::csharpLexer(), kFragments, 7u, 6000);
    checkAgainstReference(Lang::Csharp, *wb::code::csharpLexer(), kFragments, 20261027u, 6000);
}

TEST_CASE("the lua lexer's states lose nothing against a whole-document reference") {
    static constexpr auto kFragments = std::to_array<std::string_view>({
        "\n", "\n", "\n", " ", "x", "f(", ")", "'", "\"", "[[", "]]", "[==[", "]==]", "[=[", "]=]", "--", "--[[",
        "--[==[", "\\", "\\\n", "\\z", "\\z \n", "#!x\n", "a.b", "::l::", "local x <const>", "1e5", ".5", "..",
        "-", "[", "=", "\"a\\\"b\"", "'\\''", "\\x4", "\\u{41}", "\\300", "\xC3\xA9"});
    checkAgainstReference(Lang::Lua, *wb::code::luaLexer(), kFragments, 7u, 6000);
    checkAgainstReference(Lang::Lua, *wb::code::luaLexer(), kFragments, 20261027u, 6000);
}

TEST_CASE("the python lexer's states lose nothing against a whole-document reference") {
    static constexpr auto kFragments = std::to_array<std::string_view>({
        "\n", "\n", "\n", " ", "x", "f(", ")", "'", "\"", "'''", "\"\"\"", "f\"", "f'", "rf\"", "b'", "F'''",
        "{", "}", "{{", "}}", ":", "!r", "#", "# c\n", "\\", "\\\n", "f\"{", "}\"", "f'{x:", "{y}", "'k'", "\"s\"",
        "\\N{X}", "\\{", "r'", "@d\n", "@f\"", "(", "[", "]", "1.5", "match x:\n", "\xC3\xA9"});
    checkAgainstReference(Lang::Python, *wb::code::pythonLexer(), kFragments, 7u, 6000);
    checkAgainstReference(Lang::Python, *wb::code::pythonLexer(), kFragments, 20261027u, 6000);
}
