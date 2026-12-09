#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "lex_golden.hpp"
#include "widgetbox/code.hpp"
#include "widgetbox/theme.hpp"

namespace {

using wb::code::LexContext;
using wb::code::LexState;

// A minimal lexer: classes {"keyword"}, marks the word `if`, and keeps one bit of state for an
// unterminated `{` (a line ending inside braces enters the next with state 1).
class WordLexer final : public wb::code::Lexer {
public:
    std::string_view name() const override { return "word"; }
    std::span<const std::string_view> extensions() const override { return kExtensions; }
    std::span<const std::string_view> classes() const override { return kClasses; }
    LexState lexLine(std::string_view line, LexState in, LexContext&, std::vector<wb::TextSpan>& out) const override {
        out.clear();
        LexState state = in;
        std::size_t i = 0;
        while (i < line.size()) {
            const char c = line[i];
            if (c == '{') state = 1;
            if (c == '}') state = 0;
            if (!isWordByte(c)) {
                ++i;
                continue;
            }
            const std::size_t begin = i;
            while (i < line.size() && isWordByte(line[i])) ++i;
            if (line.substr(begin, i - begin) == "if")
                out.push_back({static_cast<std::uint32_t>(begin), static_cast<std::uint32_t>(i), 1});
        }
        return state;
    }
    const wb::code::LanguageConfig& config() const override { return config_; }

private:
    static bool isWordByte(char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
    }
    static constexpr std::array<std::string_view, 1> kExtensions{".word"};
    static constexpr std::array<std::string_view, 1> kClasses{"keyword"};
    wb::code::LanguageConfig config_{.lineComment = "//"};
};

}  // namespace

TEST_CASE("LexContext interns strings and round-trips their ids") {
    LexContext ctx;
    CHECK(ctx.size() == 0);
    const std::uint32_t abc = ctx.intern("abc");
    CHECK(abc == 1);
    CHECK(ctx.intern("abc") == abc);
    CHECK(ctx.text(abc) == "abc");
    const std::uint32_t xyz = ctx.intern("xyz");
    CHECK(xyz == 2);
    CHECK(ctx.text(xyz) == "xyz");
    CHECK(ctx.size() == 2);
    // At most kMaxInterned bytes: one more is refused with id 0 and nothing is stored.
    CHECK(ctx.intern(std::string(LexContext::kMaxInterned, 'a')) == 3);
    CHECK(ctx.intern(std::string(LexContext::kMaxInterned + 1, 'a')) == 0);
    CHECK(ctx.size() == 3);
    // An unknown id reads as the empty string.
    CHECK(ctx.text(0).empty());
    CHECK(ctx.text(99).empty());
    // Ids stay valid (and their text unchanged) as more strings are interned.
    for (int i = 0; i < 1000; ++i) ctx.intern("s" + std::to_string(i));
    CHECK(ctx.text(abc) == "abc");
    CHECK(ctx.intern("abc") == abc);
    CHECK(ctx.size() == 1003);
    // clear() forgets everything: ids start from 1 again.
    ctx.clear();
    CHECK(ctx.size() == 0);
    CHECK(ctx.text(abc).empty());
    CHECK(ctx.intern("xyz") == 1);
    CHECK(ctx.intern("abc") == 2);
    CHECK(ctx.text(1) == "xyz");
}

TEST_CASE("the golden renderer shows each line's classes") {
    const WordLexer lexer;
    CHECK(golden(lexer, "if x\nx if") == "keyword:if\nkeyword:if");
    CHECK(golden(lexer, "if if\n\nnone") == "keyword:if keyword:if\n\n");
    checkSpans(lexer, "if x\nx if\n{ if }");
    // The state carries the unterminated `{` to the next line.
    LexContext ctx;
    std::vector<wb::TextSpan> spans;
    CHECK(lexer.lexLine("a {", 0, ctx, spans) == 1);
    CHECK(lexer.lexLine("b", 1, ctx, spans) == 1);
    CHECK(lexer.lexLine("}", 1, ctx, spans) == 0);
}

TEST_CASE("default indent rules follow config brackets") {
    const WordLexer lexer;
    LexContext ctx;
    CHECK(lexer.indentChange("f(x) {", 0, ctx) == 1);
    CHECK(lexer.indentChange("x = 1", 0, ctx) == 0);
    CHECK(lexer.indentChange("call(", 0, ctx) == 1);
    CHECK(lexer.indentChange("a[  \t", 0, ctx) == 1);
    CHECK(lexer.indentChange("f(x)", 0, ctx) == 0);
    CHECK(lexer.indentChange("", 0, ctx) == 0);
    // Brackets inside quotes and after the line comment do not count.
    CHECK(lexer.indentChange("s = \"{\"", 0, ctx) == 0);
    CHECK(lexer.indentChange("c = '('", 0, ctx) == 0);
    CHECK(lexer.indentChange("s = \"a\\\"{\"", 0, ctx) == 0);
    CHECK(lexer.indentChange("x // {", 0, ctx) == 0);
    CHECK(lexer.indentChange("f( // }", 0, ctx) == 1);
    // An unterminated quote runs to the line's end.
    CHECK(lexer.indentChange("s = \"{", 0, ctx) == 0);
    CHECK(lexer.dedentsLine("}") == true);
    CHECK(lexer.dedentsLine(") + 1") == true);
    CHECK(lexer.dedentsLine("]") == true);
    CHECK(lexer.dedentsLine("x") == false);
    CHECK(lexer.dedentsLine("{") == false);
    CHECK(lexer.dedentsLine("") == false);
}

namespace {

// The pattern a lexer follows for a string it carries across lines: `R"name` opens a run that
// lasts until a line holds `name"`; the name is interned and its id packed in the high bits. A
// name LexContext refuses (over kMaxInterned bytes) cannot be packed, so the state is lossy.
class DelimLexer final : public wb::code::Lexer {
public:
    std::string_view name() const override { return "delim"; }
    std::span<const std::string_view> extensions() const override { return {}; }
    std::span<const std::string_view> classes() const override { return kClasses; }
    LexState lexLine(std::string_view line, LexState in, LexContext& ctx, std::vector<wb::TextSpan>& out) const override {
        out.clear();
        if (in != 0) {
            // Inside a run: a lossy state no longer knows its name, so the run goes on.
            if ((in & wb::code::kLexStateLossy) != 0) return in;
            const std::string close = std::string(ctx.text(static_cast<std::uint32_t>(in >> 32))) + "\"";
            return line.find(close) == std::string_view::npos ? in : 0;
        }
        if (!line.starts_with("R\"")) return 0;
        const std::uint32_t id = ctx.intern(line.substr(2));
        if (id == 0) return wb::code::kLexStateLossy | 1;
        return (LexState{id} << 32) | 1;
    }
    const wb::code::LanguageConfig& config() const override { return config_; }

private:
    static constexpr std::array<std::string_view, 1> kClasses{"string"};
    wb::code::LanguageConfig config_{};
};

}  // namespace

TEST_CASE("a lossy state matches no state, not even itself") {
    using wb::code::kLexStateLossy;
    using wb::code::lexStatesMatch;
    CHECK(lexStatesMatch(0, 0));
    CHECK(lexStatesMatch(LexState{7} << 32 | 1, LexState{7} << 32 | 1));
    CHECK_FALSE(lexStatesMatch(1, 2));
    CHECK_FALSE(lexStatesMatch(kLexStateLossy, kLexStateLossy));
    CHECK_FALSE(lexStatesMatch(kLexStateLossy | 1, kLexStateLossy | 1));
    CHECK_FALSE(lexStatesMatch(kLexStateLossy | 1, 1));
    CHECK_FALSE(lexStatesMatch(1, kLexStateLossy | 1));

    // Two different over-long names cannot be told apart by their states, so neither state may
    // end a re-lex (each compares unequal even to itself); names that fit stay exact.
    const DelimLexer lexer;
    LexContext ctx;
    std::vector<wb::TextSpan> spans;
    const std::string longA(LexContext::kMaxInterned + 1, 'a'), longB(LexContext::kMaxInterned + 1, 'b');
    const LexState a = lexer.lexLine("R\"" + longA, 0, ctx, spans);
    const LexState b = lexer.lexLine("R\"" + longB, 0, ctx, spans);
    CHECK(a == b);  // the packed bits are the same...
    CHECK_FALSE(lexStatesMatch(a, b));  // ...but they never match
    CHECK_FALSE(lexStatesMatch(a, a));
    const LexState x = lexer.lexLine("R\"x", 0, ctx, spans);
    const LexState y = lexer.lexLine("R\"y", 0, ctx, spans);
    CHECK(lexStatesMatch(x, lexer.lexLine("R\"x", 0, ctx, spans)));
    CHECK_FALSE(lexStatesMatch(x, y));
    CHECK(lexer.lexLine("x\"", x, ctx, spans) == 0);
}

TEST_CASE("lexerForName and lexerForPath return null for unknown names") {
    CHECK(wb::code::lexerForName("") == nullptr);
    CHECK(wb::code::lexerForName("word") == nullptr);
    CHECK(wb::code::lexerForName("no-such-language") == nullptr);
    CHECK(wb::code::lexerForPath("") == nullptr);
    CHECK(wb::code::lexerForPath("file.word") == nullptr);
    CHECK(wb::code::lexerForPath("dir.d/Makefile") == nullptr);
    CHECK(wb::code::lexerForPath("file.unknown") == nullptr);
}

namespace {

// WCAG 2 relative luminance and contrast ratio (opaque colours).
double luminance(wb::Color c) {
    auto channel = [](std::uint8_t v) {
        const double x = v / 255.0;
        return x <= 0.03928 ? x / 12.92 : std::pow((x + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * channel(c.r) + 0.7152 * channel(c.g) + 0.0722 * channel(c.b);
}

double contrastRatio(wb::Color a, wb::Color b) {
    const double la = luminance(a), lb = luminance(b);
    return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}

}  // namespace

TEST_CASE("built-in themes colour every syntax class") {
    struct Expected { std::string_view cls; std::uint32_t dark, light; };
    constexpr std::array<Expected, 11> kTable{{
        {"keyword", 0x569CD6FF, 0x0000FFFF},
        {"type", 0x4EC9B0FF, 0x247A93FF},
        {"builtin", 0xDCDCAAFF, 0x795E26FF},
        {"constant", 0x569CD6FF, 0x0000FFFF},
        {"function", 0xDCDCAAFF, 0x795E26FF},
        {"number", 0xB5CEA8FF, 0x098155FF},
        {"string", 0xCE9178FF, 0xA31515FF},
        {"escape", 0xD7BA7DFF, 0xE40000FF},
        {"comment", 0x6A9955FF, 0x008000FF},
        {"preprocessor", 0xC586C0FF, 0xAF00DBFF},
        {"decorator", 0xDCDCAAFF, 0x795E26FF},
    }};
    for (const bool light : {false, true}) {
        CAPTURE(light);
        const auto theme = light ? wb::themes::light() : wb::themes::dark();
        const wb::Color plain = theme->resolve("TextSpan", "", {}).foreground;
        const wb::Color editorBackground = theme->resolve("TextEdit", "code", {}).background;
        for (const Expected& e : kTable) {
            const std::string cls{e.cls};
            CAPTURE(cls);
            const wb::Color got = theme->resolve("TextSpan", cls, {}).foreground;
            CHECK(got != plain);
            CHECK(got == wb::Color::fromHex(light ? e.light : e.dark));
            // WCAG AA for body text against the editor's background.
            CHECK(contrastRatio(got, editorBackground) >= 4.5);
        }
    }
}

TEST_CASE("built-in themes give code the embedded monospace family") {
    for (const auto& theme : {wb::themes::dark(), wb::themes::light()}) {
        CHECK(theme->resolve("TextEdit", "code", {}).fontFamily == "JetBrains Mono");
        CHECK(theme->resolve("Label", "code-hover-code", {}).fontFamily == "JetBrains Mono");
        // Untagged TextEdits and Labels keep the theme's family.
        CHECK(theme->resolve("TextEdit", "", {}).fontFamily != "JetBrains Mono");
        CHECK(theme->resolve("Label", "", {}).fontFamily != "JetBrains Mono");
    }
}
