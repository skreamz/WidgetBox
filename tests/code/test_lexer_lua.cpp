#include <doctest/doctest.h>

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "lex_golden.hpp"
#include "widgetbox/code.hpp"

namespace {

using wb::code::LexContext;
using wb::code::LexState;

const wb::code::Lexer& lua() {
    static const std::shared_ptr<const wb::code::Lexer> lexer = wb::code::luaLexer();
    REQUIRE(lexer != nullptr);
    return *lexer;
}

// The states after each line of `text`, lexed from 0 with one context.
std::vector<LexState> statesAfter(std::string_view text) {
    LexContext ctx;
    LexState state = 0;
    std::vector<wb::TextSpan> spans;
    std::vector<LexState> states;
    for (const std::string_view line : wb::code::test::splitLines(text)) {
        state = lua().lexLine(line, state, ctx, spans);
        states.push_back(state);
    }
    return states;
}

// checkSpans plus checkSpanEdges, in one lex.
void hostile(std::string_view text) { checkHostile(lua(), text); }

}  // namespace

TEST_CASE("the lua lexer is registered by name and extension") {
    const auto lexer = wb::code::luaLexer();
    REQUIRE(lexer != nullptr);
    CHECK(lexer == wb::code::luaLexer());
    CHECK(lexer->name() == "lua");
    REQUIRE(lexer->extensions().size() == 1);
    CHECK(lexer->extensions()[0] == ".lua");
    CHECK(wb::code::lexerForName("lua") == lexer);
    CHECK(wb::code::lexerForName("LUA") == lexer);
    CHECK(wb::code::lexerForPath("scripts/init.lua") == lexer);
    CHECK(wb::code::lexerForPath("C:\\game\\MAIN.LUA") == lexer);
    const wb::code::LanguageConfig& cfg = lexer->config();
    CHECK(cfg.lineComment == "--");
    CHECK(cfg.blockCommentStart == "--[[");
    CHECK(cfg.blockCommentEnd == "]]");
    CHECK(cfg.brackets == wb::code::LanguageConfig{}.brackets);
    CHECK(cfg.quotes == "\"'");
}

TEST_CASE("lua keywords, constants, builtins and functions") {
    CHECK(golden(lua(), "local function f(x) return nil end print(x)") ==
          "keyword:local keyword:function function:f keyword:return constant:nil keyword:end builtin:print");
    CHECK(golden(lua(), "if a and not b or c then elseif true else false end") ==
          "keyword:if keyword:and keyword:not keyword:or keyword:then keyword:elseif constant:true "
          "keyword:else constant:false keyword:end");
    CHECK(golden(lua(), "for i, v in ipairs(t) do while x do repeat until y break end end") ==
          "keyword:for keyword:in builtin:ipairs keyword:do keyword:while keyword:do keyword:repeat "
          "keyword:until keyword:break keyword:end keyword:end");
    // Library tables are builtins; a field call is a function, a field named like a global is not
    // the global.
    CHECK(golden(lua(), "string.format(\"%d\", 1)") == "builtin:string function:format string:\"%d\" number:1");
    CHECK(golden(lua(), "obj.print(x) obj:type (y)") == "function:print function:type");
    CHECK(golden(lua(), "a = obj.print") == "");
    CHECK(golden(lua(), "s = a..print") == "builtin:print");
    CHECK(golden(lua(), "_G._VERSION") == "builtin:_G");
    // The name after `function` is a function, also through a dotted or method path.
    CHECK(golden(lua(), "function M.new (a) end") == "keyword:function function:new keyword:end");
    CHECK(golden(lua(), "function M.mt:get") == "keyword:function function:get");
    CHECK(golden(lua(), "local f = function (a) end") == "keyword:local keyword:function keyword:end");
    CHECK(golden(lua(), "call (1)") == "function:call number:1");
    // Labels, goto and attributes.
    CHECK(golden(lua(), "goto done ::done::") == "keyword:goto constant:::done::");
    CHECK(golden(lua(), ":: top ::") == "constant::: top ::");
    CHECK(golden(lua(), "local t <const> = 5") == "keyword:local keyword:<const> number:5");
    CHECK(golden(lua(), "local h < close > = f()") == "keyword:local keyword:< close > function:f");
    CHECK(golden(lua(), "if a < b then end") == "keyword:if keyword:then keyword:end");
    // An attribute only follows a name in a local declaration (review fix round 1).
    CHECK(golden(lua(), "if a<close>b then end") == "keyword:if keyword:then keyword:end");
    CHECK(golden(lua(), "x = a <const> b") == "");
    CHECK(golden(lua(), "local x <const>, y <close>, z = 1, 2") ==
          "keyword:local keyword:<const> keyword:<close> number:1 number:2");
    CHECK(golden(lua(), "local x = a <const> b") == "keyword:local");
    CHECK(golden(lua(), "local <const> x") == "keyword:local");
    // Comments, and a `#!` line (only valid first) as a comment.
    CHECK(golden(lua(), "x = 1 -- one  ") == "number:1 comment:-- one");
    CHECK(golden(lua(), "#!/usr/bin/env lua") == "comment:#!/usr/bin/env lua");
    CHECK(golden(lua(), "n = #t") == "");
}

TEST_CASE("lua numbers in every form") {
    CHECK(golden(lua(), "0x1F 0x1p4 3.5e-2 10") == "number:0x1F number:0x1p4 number:3.5e-2 number:10");
    CHECK(golden(lua(), ".5 0x.8P+1 1E10 0xA.Bp-3 3. 7e+2") ==
          "number:.5 number:0x.8P+1 number:1E10 number:0xA.Bp-3 number:3. number:7e+2");
    // Concatenation and varargs are not numbers.
    CHECK(golden(lua(), "a..b ... 1 .. 2") == "number:1 number:2");
    // An identifier holding digits is not a number.
    CHECK(golden(lua(), "x1 = v2") == "");
}

TEST_CASE("lua escapes inside strings") {
    CHECK(golden(lua(), R"("a\n\x41\u{48}\z")") ==
          R"(string:"a escape:\n escape:\x41 escape:\u{48} escape:\z string:")");
    CHECK(golden(lua(), R"('\65\0\2555\\\'')") ==
          R"(string:' escape:\65 escape:\0 escape:\255 string:5 escape:\\ escape:\' string:')");
    CHECK(golden(lua(), R"(s = "\a\b\f\r\t\v\"")") ==
          R"(string:" escape:\a escape:\b escape:\f escape:\r escape:\t escape:\v escape:\" string:")");
    // A decimal escape above 255 is malformed (luac rejects it): plain string text.
    CHECK(golden(lua(), R"('\255\256\300')") == R"(string:' escape:\255 string:\256\300')");
    // Malformed escapes are plain string text.
    CHECK(golden(lua(), R"("\q\x4\u{}\u{12")") == R"(string:"\q\x4\u{}\u{12")");
    // A backslash before a non-ASCII byte does not split the code point.
    CHECK(golden(lua(), "\"\\\xC3\xA9\"") == "string:\"\\\xC3\xA9\"");
    // The other quote does not close.
    CHECK(golden(lua(), R"(x = 'say "hi"' .. "it's")") == R"(string:'say "hi"' string:"it's")");
}

TEST_CASE("lua short strings end at the line end unless a backslash or \\z continues them") {
    // Unterminated: the string ends with the line, and the next line is code.
    CHECK(golden(lua(), "x = \"abc\ny = 1") == "string:\"abc\nnumber:1");
    CHECK(statesAfter("x = \"abc\ny = 1") == std::vector<LexState>{0, 0});
    // A backslash at the line's end continues the string (P6).
    CHECK(golden(lua(), "s = \"a\\\nb\" .. x") == "string:\"a escape:\\\nstring:b\"");
    const auto backslash = statesAfter("s = \"a\\\nb\"");
    CHECK(backslash[0] != 0);
    CHECK(backslash[1] == 0);
    CHECK(golden(lua(), "s = 'a\\\nb' -- c") == "string:'a escape:\\\nstring:b' comment:-- c");
    // ... for one line only: the next line break ends it.
    CHECK(golden(lua(), "s = \"a\\\n\nb\"") == "string:\"a escape:\\\n\nstring:\"");
    // \z skips the line break and every blank line after it.
    CHECK(golden(lua(), "s = \"a\\z  \n   b\"") == "string:\"a escape:\\z\nstring:b\"");
    CHECK(golden(lua(), "s = \"a\\z\n\n  \nb\" x") == "string:\"a escape:\\z\n\n\nstring:b\"");
    const auto z = statesAfter("s = \"a\\z\n\n  \nb\"");
    CHECK(z[0] != 0);
    CHECK(z[1] == z[0]);
    CHECK(z[2] == z[0]);
    CHECK(z[3] == 0);
    // The two quotes are told apart across the line break.
    CHECK(golden(lua(), "s = 'a\\\n\"b' x") == "string:'a escape:\\\nstring:\"b'");
    CHECK(statesAfter("'a\\")[0] != statesAfter("\"a\\")[0]);
}

TEST_CASE("lua long strings and comments span lines at any level") {
    CHECK(golden(lua(), "x = [==[\na]]b\n]==] y") == "string:[==[\nstring:a]]b\nstring:]==]");
    const auto strings = statesAfter("x = [==[\na]]b\n]==] y");
    CHECK(strings[0] != 0);
    CHECK(strings[1] == strings[0]);
    CHECK(strings[2] == 0);
    CHECK(golden(lua(), "--[[ c\nmid\n]] z") == "comment:--[[ c\ncomment:mid\ncomment:]]");
    const auto comments = statesAfter("--[[ c\nmid\n]] z");
    CHECK(comments[0] != 0);
    CHECK(comments[0] != strings[0]);
    CHECK(comments[1] == comments[0]);
    CHECK(comments[2] == 0);
    // On one line, inside an index, with blank lines between.
    CHECK(golden(lua(), "t[ [[x]] ] = [=[a]]b]=] .. y") == "string:[[x]] string:[=[a]]b]=]");
    CHECK(golden(lua(), "--[==[ x ]=] ]==] f()") == "comment:--[==[ x ]=] ]==] function:f");
    CHECK(golden(lua(), "s = [[\n\n   \n  ]]") == "string:[[\n\n\nstring:]]");
    // Not a long bracket: an index, an unclosed `[=`, a line comment starting with `[`.
    CHECK(golden(lua(), "a[b] = c[=") == "");
    CHECK(golden(lua(), "--[ not long\nx = 1") == "comment:--[ not long\nnumber:1");
    CHECK(golden(lua(), "--[== not long") == "comment:--[== not long");
    // Levels differ in the state.
    CHECK(statesAfter("[[")[0] != statesAfter("[=[")[0]);
}

TEST_CASE("a lua long bracket of level 100000 still matches exactly") {
    constexpr std::size_t kLevel = 100000;
    const std::string eq(kLevel, '=');
    const std::string less(kLevel - 1, '=');
    const std::string more(kLevel + 1, '=');
    LexContext ctx;
    std::vector<wb::TextSpan> spans;

    // Same line: closers one level short and one level long do not close it, the exact one does.
    const std::string same = "s = [" + eq + "[ ]" + less + "] ]" + more + "] ]" + eq + "] f()";
    CHECK(lua().lexLine(same, 0, ctx, spans) == 0);
    REQUIRE(spans.size() == 2);
    CHECK(spans[0].begin == 4);
    CHECK(spans[0].end == same.size() - 4);
    CHECK(lua().classes()[spans[0].cls - 1] == "string");
    CHECK(lua().classes()[spans[1].cls - 1] == "function");

    // Across lines: the state carries the exact level.
    const LexState open = lua().lexLine("s = [" + eq + "[", 0, ctx, spans);
    CHECK(open != 0);
    CHECK(open != lua().lexLine("s = [" + less + "[", 0, ctx, spans));
    CHECK(open != lua().lexLine("s = [" + more + "[", 0, ctx, spans));
    CHECK(wb::code::lexStatesMatch(open, lua().lexLine("t = [" + eq + "[ x", 0, ctx, spans)));
    const std::string near = "]" + less + "] ]" + more + "]";
    CHECK(lua().lexLine(near, open, ctx, spans) == open);
    REQUIRE(spans.size() == 1);
    CHECK(spans[0].begin == 0);
    CHECK(spans[0].end == near.size());
    const std::string close = "]" + eq + "] x = 1";
    CHECK(lua().lexLine(close, open, ctx, spans) == 0);
    REQUIRE(spans.size() == 2);
    CHECK(spans[0].end == kLevel + 2);
    CHECK(lua().classes()[spans[1].cls - 1] == "number");

    // The same for a comment.
    const LexState comment = lua().lexLine("--[" + eq + "[", 0, ctx, spans);
    CHECK(comment != 0);
    CHECK(comment != open);
    CHECK(lua().lexLine(near, comment, ctx, spans) == comment);
    CHECK(lua().lexLine(close, comment, ctx, spans) == 0);
}

TEST_CASE("lua hostile input keeps spans in bounds") {
    SUBCASE("every opener unterminated") {
        for (const std::string_view text :
             {"\"abc", "'abc", "[[abc", "[==[abc", "--[[abc", "--[=[", "\"\\u{48", "\"\\x", "\"\\", "'a\\z",
             "::lab", "::", "<const", "x = [=", "0x", "1e", "1e+", "0x1p", "--", "#!", "\\", "\"\\z\n\n",
             "a\n\"b\\\n"}) {
            CAPTURE(text);
            hostile(text);
        }
    }
    SUBCASE("control bytes, invalid UTF-8 and U+FFFD") {
        static constexpr char kBytes[] = "a\0b\x01\x7F\xFF\xFE\xC3\x80\x80\xE2\x82 \"\xFF\\\xFF\" --\xC3";
        hostile(std::string_view(kBytes, sizeof kBytes - 1));
        hostile("\xEF\xBF\xBD = \"\xEF\xBF\xBD\\\xEF\xBF\xBD\" -- \xEF\xBF\xBD");
        hostile(std::string("x = '\0\\\0'", 9));
    }
    SUBCASE("a long bracket of level 10000 and a lone backslash at the end") {
        const std::string eq(10000, '=');
        hostile("s = [" + eq + "[\nbody ]" + eq + "]\n--[" + eq + "[\n]" + eq + "] x");
        hostile("x = 1\n\\");
        // The other lexer's deep nesting: 50 f-strings read as Lua.
        std::string nested;
        for (int i = 0; i < 50; ++i) nested += "f\"{";
        nested += "x";
        for (int i = 0; i < 50; ++i) nested += "}\"";
        hostile(nested);
        hostile("x = \"a\\");
    }
}

TEST_CASE("lua megabyte lines keep spans in bounds") {
    // Each unit fills a 1 MB line; the variants entered in a multi-line construct lex a 64 KB
    // prefix of it (the same bytes, entered in another state), so the case stays fast under
    // the sanitizers.
    constexpr std::size_t kMB = 1 << 20;
    for (const char* unit : {"[", "\"", "'", "{", "--[==", "\"\"\"", "=", "]", "\\", "-", ":", "<", "0x",
                             "\xEF\xBF\xBD", "a ", "\t"}) {
        CAPTURE(unit);
        const std::string line = repeated(unit, kMB);
        hostile(line);
    }
    std::string nul(kMB, '\0');
    hostile(nul);
    // A long string whose body is a megabyte of near-closers.
    const std::string near = "[==[" + repeated("]=]===]]", kMB);
    hostile(near + "\n" + near);
    const std::string escapes = "\"" + repeated("\\u{1234\\x4\\9", kMB);
    hostile(escapes);
    hostile("[" + std::string(kMB, '=') + "\n" + "[" + std::string(kMB, '=') + "[\n]" + std::string(kMB, '='));
}

TEST_CASE("lua UTF-8 identifiers stay whole") {
    CHECK(golden(lua(), "\xC3\xA9t\xC3\xA9 = 1") == "number:1");
    CHECK(golden(lua(), "print(\xC3\xA9t\xC3\xA9)") == "builtin:print");
    CHECK(golden(lua(), "\xC3\xA9print(x) end\xC3\xA9 nil\xC3\xA9") == "function:\xC3\xA9print");
    CHECK(golden(lua(), "s = \"\xC3\xA9\\n\xC3\xA9\" -- \xC3\xA9") ==
          "string:\"\xC3\xA9 escape:\\n string:\xC3\xA9\" comment:-- \xC3\xA9");
    checkSpanEdges(lua(), "\xC3\xA9t\xC3\xA9 = \"\xE2\x82\xAC\\x41\xE2\x82\xAC\" [[\xF0\x9F\x98\x80]] -- \xF0\x9F\x98\x80");
}
