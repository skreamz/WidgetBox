#include <doctest/doctest.h>

#include <array>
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

const wb::code::Lexer& cs() {
    static const std::shared_ptr<const wb::code::Lexer> lexer = wb::code::csharpLexer();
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
        state = cs().lexLine(line, state, ctx, spans);
        states.push_back(state);
    }
    return states;
}

// checkSpans plus checkSpanEdges, in one lex.
void hostile(std::string_view text) { checkHostile(cs(), text); }

// `depth` interpolated strings nested in each other's holes around `inner`.
std::string nestedInterpolations(std::size_t depth, std::string_view inner) {
    std::string text;
    for (std::size_t i = 0; i < depth; ++i) text += "$\"{";
    text += inner;
    for (std::size_t i = 0; i < depth; ++i) text += "}\"";
    return text;
}

}  // namespace

TEST_CASE("the csharp lexer is registered by name and extension") {
    const auto lexer = wb::code::csharpLexer();
    REQUIRE(lexer != nullptr);
    CHECK(lexer == wb::code::csharpLexer());
    CHECK(lexer->name() == "csharp");
    REQUIRE(lexer->extensions().size() == 1);
    CHECK(lexer->extensions()[0] == ".cs");
    for (const std::string_view name : {"csharp", "CS", "c#", "C#", "CSharp"}) {
        CAPTURE(name);
        CHECK(wb::code::lexerForName(name) == lexer);
    }
    CHECK(wb::code::lexerForPath("src/Program.cs") == lexer);
    CHECK(wb::code::lexerForPath("A.CS") == lexer);
    const wb::code::LanguageConfig& cfg = lexer->config();
    CHECK(cfg.lineComment == "//");
    CHECK(cfg.blockCommentStart == "/*");
    CHECK(cfg.blockCommentEnd == "*/");
    CHECK(cfg.brackets == wb::code::LanguageConfig{}.brackets);
    CHECK(cfg.quotes == "\"'");
}

TEST_CASE("csharp keywords, types, constants and functions") {
    CHECK(golden(cs(), "public static int Main(string[] args) { return 0; }") ==
          "keyword:public keyword:static type:int function:Main type:string keyword:return number:0");
    CHECK(golden(cs(), "class Foo : IBar { }") == "keyword:class type:Foo");
    CHECK(golden(cs(), "public partial record struct P(int X);") ==
          "keyword:public keyword:partial keyword:record keyword:struct type:P type:int");
    CHECK(golden(cs(), "interface I<T> {} enum E : byte {}") == "keyword:interface type:I keyword:enum type:E type:byte");
    CHECK(golden(cs(), "x = null ?? true || false;") == "constant:null constant:true constant:false");
    CHECK(golden(cs(), "decimal a; nint b; object c; ushort d; void e(); sbyte f;") ==
          "type:decimal type:nint type:object type:ushort type:void function:e type:sbyte");
    CHECK(golden(cs(), "typeof(int) is not null") == "keyword:typeof type:int keyword:is keyword:not constant:null");
}

TEST_CASE("csharp contextual keywords and value") {
    CHECK(golden(cs(), "var x = await y;") == "keyword:var keyword:await");
    CHECK(golden(cs(), "int value = value;") == "type:int");
    CHECK(golden(cs(), "set { field = value; } get => value; init;") == "keyword:set keyword:get keyword:init");
    CHECK(golden(cs(), "async Task F() { yield return nameof(x); }") ==
          "keyword:async function:F keyword:yield keyword:return keyword:nameof");
    CHECK(golden(cs(), "where T : class, new()") == "keyword:where keyword:class keyword:new");
    CHECK(golden(cs(), "dynamic d; file class F; scoped ref int r; required int X; a with { }; when") ==
          "keyword:dynamic keyword:file keyword:class type:F keyword:scoped keyword:ref type:int keyword:required "
          "type:int keyword:with keyword:when");
    // file only as a type modifier; get, set, init, add and remove only before ';', '{' or '=>'
    // (Task 4 review amendment).
    CHECK(golden(cs(), "var file = new FileInfo(p);") == "keyword:var keyword:new function:FileInfo");
    CHECK(golden(cs(), "foreach (var set in sets) add(set);") == "keyword:foreach keyword:var keyword:in function:add");
    CHECK(golden(cs(), "public int X { get; set; }") == "keyword:public type:int keyword:get keyword:set");
    CHECK(golden(cs(), "public int Y { get => 1; init { } }") == "keyword:public type:int keyword:get number:1 keyword:init");
    CHECK(golden(cs(), "event E { add { } remove => x; }") == "keyword:event keyword:add keyword:remove");
    CHECK(golden(cs(), "file sealed class G {} file record R; file delegate void D();") ==
          "keyword:file keyword:sealed keyword:class type:G keyword:file keyword:record type:R keyword:file "
          "keyword:delegate type:void function:D");
    CHECK(golden(cs(), "int init = get + set + 1;") == "type:int number:1");
    // Pattern combinators and global.
    CHECK(golden(cs(), "if (x is not null and > 0 or < -1) {}") ==
          "keyword:if keyword:is keyword:not constant:null keyword:and number:0 keyword:or number:1");
    CHECK(golden(cs(), "global using System; global::System.X") == "keyword:global keyword:using keyword:global");
    // After a '.', a contextual keyword is a member name.
    CHECK(golden(cs(), "obj.get(1); obj.value = cfg.record;") == "function:get number:1");
}

TEST_CASE("csharp verbatim identifiers") {
    CHECK(golden(cs(), "@class = @\"x\"; @if(1);") == "string:@\"x\" function:@if number:1");
    CHECK(golden(cs(), "class @event {}") == "keyword:class type:@event");
    CHECK(golden(cs(), "a @ b") == "");
}

TEST_CASE("csharp verbatim, interpolated and raw strings") {
    // Verbatim: "" is the escape; it spans lines; backslashes are text.
    CHECK(golden(cs(), "@\"a\"\"b\nc\"") == "string:@\"a escape:\"\" string:b\nstring:c\"");
    const auto verbatim = statesAfter("@\"a\"\"b\nc\"");
    CHECK(verbatim[0] != 0);
    CHECK(verbatim[1] == 0);
    CHECK(golden(cs(), "@\"C:\\dir\\\" + x") == "string:@\"C:\\dir\\\"");
    // Interpolated: holes are code; {{ and }} are escapes; the spec after ':' is string text.
    CHECK(golden(cs(), "$\"x{a + \"y\"}z\"") == "string:$\"x string:\"y\" string:z\"");
    CHECK(golden(cs(), "$\"{{x}} {y,5:N2}\"") ==
          "string:$\" escape:{{ string:x escape:}} number:5 string:N2 string:\"");
    CHECK(golden(cs(), "$\"{global::System.Math.PI}\"") == "string:$\" keyword:global string:\"");
    CHECK(golden(cs(), "$@\"{a}\n{b}\" + 1") == "string:$@\"\nstring:\" number:1");
    CHECK(golden(cs(), "@$\"{a}\"\"\" + 1") == "string:@$\" escape:\"\" string:\" number:1");
    // C# 11: a hole spans lines in a regular interpolated string; holes nest other kinds.
    CHECK(golden(cs(), "$\"{a\n+ b}\" + 1") == "string:$\"\nstring:\" number:1");
    const auto hole = statesAfter("$\"{a\n+ b}\" + 1");
    CHECK(hole[0] != 0);
    CHECK(hole[1] == 0);
    CHECK(golden(cs(), "$@\"{ $\"x\" }\"") == "string:$@\" string:$\"x\" string:\"");
    CHECK(golden(cs(), "$\"{a /* c */ + b // d\n}\"") == "string:$\" comment:/* c */ comment:// d\nstring:\"");
    CHECK(golden(cs(), "$@\"{a /* c\n*/ }\"") == "string:$@\" comment:/* c\ncomment:*/ string:\"");
    // A regular string's text and spec end at the line's end; an open hole does not.
    CHECK(golden(cs(), "$\"{x:N2\nint y;") == "string:$\" string:N2\ntype:int");
    CHECK(statesAfter("$\"{x:N2\nint y;") == std::vector<LexState>{0, 0});
    CHECK(golden(cs(), "s = \"abc\nint x;") == "string:\"abc\ntype:int");
    CHECK(statesAfter("s = \"abc\nint x;") == std::vector<LexState>{0, 0});
    // Raw strings: 3 to 15 quotes, across lines; $$ holes open on {{.
    CHECK(golden(cs(), "var s = \"\"\"\n  text \"quoted\" \"\"\n  \"\"\";") ==
          "keyword:var string:\"\"\"\nstring:text \"quoted\" \"\"\nstring:\"\"\"");
    CHECK(golden(cs(), "\"\"\"\"a\"\"\"b\"\"\"\" + 1") == "string:\"\"\"\"a\"\"\"b\"\"\"\" number:1");
    CHECK(golden(cs(), "$$\"\"\"{{x}}\"\"\"") == "string:$$\"\"\" string:\"\"\"");
    CHECK(golden(cs(), "$$\"\"\"{x}{{y}}\"\"\"") == "string:$$\"\"\"{x} string:\"\"\"");
    CHECK(golden(cs(), "$$\"\"\"{{{x}}}\"\"\"") == "string:$$\"\"\"{ string:}\"\"\"");
    CHECK(golden(cs(), "$\"\"\"{x:N2}\"\"\"") == "string:$\"\"\" string:N2 string:\"\"\"");
    CHECK(golden(cs(), "$$\"\"\"\n{{new { a = 1 }}}\n\"\"\"") ==
          "string:$$\"\"\"\nkeyword:new number:1\nstring:\"\"\"");
    // 16 quotes are no raw string: a string to the line's end.
    const std::string q16(16, '"');
    CHECK(golden(cs(), "s = " + q16 + " x\nint y;") == "string:" + q16 + " x\ntype:int");
    CHECK(statesAfter("s = " + q16 + "\nint y;") == std::vector<LexState>{0, 0});
    // Empty strings, escapes, UTF-8 suffixes and characters.
    CHECK(golden(cs(), "\"\" + $\"\" + @\"\"") == "string:\"\" string:$\"\" string:@\"\"");
    CHECK(golden(cs(), "\"a\\n\\\"b\\u0041\\x4\\U0001F600\\q\"") ==
          "string:\"a escape:\\n escape:\\\" string:b escape:\\u0041 escape:\\x4 escape:\\U0001F600 string:\\q\"");
    CHECK(golden(cs(), "\"abc\"u8 + \"x\"U8") == "string:\"abc\"u8 string:\"x\"U8");
    CHECK(golden(cs(), "'a' '\\n' '\\''") == "string:'a' string:' escape:\\n string:' string:' escape:\\' string:'");
}

TEST_CASE("csharp nested string frames round-trip through the lex context") {
    LexContext ctx;
    std::vector<wb::TextSpan> spans;
    const LexState open = cs().lexLine("x = $\"{$@\"{y", 0, ctx, spans);
    CHECK((open >> 32) != 0);  // four frames: interned
    CHECK((open & wb::code::kLexStateLossy) == 0);
    CHECK(ctx.size() == 1);
    CHECK(wb::code::lexStatesMatch(open, cs().lexLine("z = $\"{$@\"{w", 0, ctx, spans)));
    CHECK(ctx.size() == 1);
    CHECK(open != cs().lexLine("z = $\"{@$\"{w(", 0, ctx, spans));
    CHECK(cs().lexLine("}\"}\" + 1", open, ctx, spans) == 0);
    // One frame packs without the context.
    LexContext other;
    const LexState one = cs().lexLine("@\"", 0, other, spans);
    CHECK(one != 0);
    CHECK((one >> 32) == 0);
    CHECK(other.size() == 0);
    CHECK(cs().lexLine("/*", 0, other, spans) != 0);
    CHECK(other.size() == 0);
}

TEST_CASE("csharp nesting past the frame cap still pops its closers") {
    // 33 interpolations deep is 66 frames, past the 32 a state carries: levels 1-16 lex normally,
    // level 17 (with everything inside it) is one string span, and the closers on the same line
    // bring the stack back to empty.
    const std::string deep = "x = " + nestedInterpolations(33, "y") + " + 1";
    std::string expected;
    for (int i = 0; i < 16; ++i) expected += "string:$\" ";
    expected += "string:" + nestedInterpolations(17, "y");
    for (int i = 0; i < 16; ++i) expected += " string:\"";
    expected += " number:1\nnumber:1\nkeyword:class type:C";
    CHECK(golden(cs(), deep + "\ny = 1\nclass C {}") == expected);
    CHECK(statesAfter(deep + "\ny = 1") == std::vector<LexState>{0, 0});
    // Left open past the cap, the state keeps the first frames and is lossy.
    LexContext ctx;
    std::vector<wb::TextSpan> spans;
    const std::string open = nestedInterpolations(33, "y").substr(0, 33 * 3);
    const LexState state = cs().lexLine(open, 0, ctx, spans);
    CHECK((state & wb::code::kLexStateLossy) != 0);
    CHECK_FALSE(wb::code::lexStatesMatch(state, state));
    checkSpans(cs(), open + "\n}\"}\" + 1\nz = 2");
}

TEST_CASE("csharp hole brackets past their cap make the state lossy") {
    constexpr auto kLossy = wb::code::kLexStateLossy;
    LexContext ctx;
    std::vector<wb::TextSpan> spans;
    const LexState under = cs().lexLine("$\"{" + std::string(16382, '('), 0, ctx, spans);
    CHECK((under & kLossy) == 0);
    const LexState over = cs().lexLine("$\"{" + std::string(16384, '('), 0, ctx, spans);
    CHECK((over & kLossy) != 0);
    CHECK_FALSE(wb::code::lexStatesMatch(over, over));
    // A line entered in it stays lossy while the hole is open.
    CHECK((cs().lexLine("x", over, ctx, spans) & kLossy) != 0);
    // Saturated and closed on the same line: the closers were miscounted, so the state is lossy.
    const LexState closed =
        cs().lexLine("$\"{" + std::string(20000, '(') + std::string(20000, ')') + "}\" + 1", 0, ctx, spans);
    CHECK((closed & kLossy) != 0);
}

TEST_CASE("csharp preprocessor and doc comments") {
    CHECK(golden(cs(), "#region X") == "preprocessor:#region preprocessor:X");
    CHECK(golden(cs(), "/// <summary>") == "comment:/// <summary>");
    CHECK(golden(cs(), "  #if DEBUG // c") == "preprocessor:#if preprocessor:DEBUG comment:// c");
    // The text after #region, #endregion, #error, #warning and #pragma is one span (Task 4 review
    // amendment).
    CHECK(golden(cs(), "#pragma warning disable CS0168") == "preprocessor:#pragma preprocessor:warning disable CS0168");
    CHECK(golden(cs(), "#region see http://x.y \"q") == "preprocessor:#region preprocessor:see http://x.y \"q");
    CHECK(golden(cs(), "#error Don't // stop") == "preprocessor:#error preprocessor:Don't // stop");
    CHECK(golden(cs(), "  #warning   x  ") == "preprocessor:#warning preprocessor:x");
    CHECK(golden(cs(), "#endregion done") == "preprocessor:#endregion preprocessor:done");
    CHECK(golden(cs(), "#line 1 \"f.cs\"") == "preprocessor:#line preprocessor:1 string:\"f.cs\"");
    CHECK(golden(cs(), "#endregion\nint x;") == "preprocessor:#endregion\ntype:int");
    CHECK(statesAfter("#region \"open\n#if A /* x\nint x;") == std::vector<LexState>{0, 0, 0});
    CHECK(golden(cs(), "x = a #b") == "");
    CHECK(golden(cs(), "/* a\n  b */ int c;") == "comment:/* a\ncomment:b */ type:int");
}

TEST_CASE("csharp numbers in every form") {
    CHECK(golden(cs(), "1_000 0xFF_FFul 0b1010 1.5e-3m 2f 3d 10UL .5 1e10") ==
          "number:1_000 number:0xFF_FFul number:0b1010 number:1.5e-3m number:2f number:3d number:10UL number:.5 "
          "number:1e10");
    CHECK(golden(cs(), "a[1..2] + 1.ToString() + 0x1E+5") ==
          "number:1 number:2 number:1 function:ToString number:0x1E number:5");
}

TEST_CASE("csharp incremental re-lexing equals a full lex under random edits") {
    static constexpr auto kFragments = std::to_array<std::string_view>({
        "\n", "\n", "\n", " ", "int ", "x", "f(", ")", ";", "{", "}", "{{", "}}", "/*", "*/", "//", "\\", "\"",
        "'", "\"\"\"", "\"\"\"\"", "$\"", "$$\"\"\"", "$\"\"\"", "@\"", "$@\"", "@$\"", "\"\"", ":", "N2", "(",
        "@class", "var ", "#region a\n", "#if X\n", "\"s\\n\"", "'a'", "1_000", "\xC3\xA9", "$\"{", "}\"",
        std::string_view("\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"")});
    checkIncrementalLexing(cs(), kFragments, 20261027u, 150, 60);
}

TEST_CASE("csharp hostile input keeps spans in bounds") {
    SUBCASE("every opener unterminated at the end of the file") {
        for (const std::string_view text :
             {"\"abc", "@\"abc", "$\"", "$\"{", "$\"{x:", "$@\"{", "@$\"{\n", "\"\"\"", "\"\"\"\n", "$$\"\"\"{{",
             "$$\"\"\"{{\n", "'", "'\\", "/*", "/*\n", "#", "@", "$", "$$", "\"\\u12", "\"\\", "\"\\x", "0x", "1e",
             "1e+", "$\"{/*", "$\"{\"", "$\"{'", "$$$$$$$$$$$$$$$$\"\"\"{", "\\", "$\"{a\n+"}) {
            CAPTURE(text);
            hostile(text);
        }
    }
    SUBCASE("interpolations nested 50 and 10000 deep") {
        hostile(nestedInterpolations(50, "x"));
        hostile(nestedInterpolations(50, "x") + "\n" + nestedInterpolations(50, "y"));
        hostile(nestedInterpolations(10000, "x\n") + " + 1");
        CHECK(statesAfter(nestedInterpolations(10000, "x") + "\nint y;") == std::vector<LexState>{0, 0});
        // Unclosed: every line after stays inside the frames, still in bounds.
        std::string open;
        for (int i = 0; i < 10000; ++i) open += "$@\"{";
        hostile(open + "\nx}\"\n" + open + "\n\"\"\"");
        std::string raw;
        for (int i = 0; i < 10000; ++i) raw += "$$\"\"\"{{";
        hostile(raw + "\n}}\"\"\"");
    }
    SUBCASE("control bytes, invalid UTF-8, U+FFFD and a lone backslash at the end") {
        static constexpr char kBytes[] = "a\0b\x01\x7F\xFF\xFE\xC3\x80\x80\xE2\x82 \"\xFF\\\xFF\" //\xC3 $\"{\xFF}\" @\xFF";
        hostile(std::string_view(kBytes, sizeof kBytes - 1));
        hostile("\xEF\xBF\xBD = $\"\xEF\xBF\xBD{\xEF\xBF\xBD}\\\xEF\xBF\xBD\" // \xEF\xBF\xBD");
        hostile(std::string("x = '\0\\\0'", 9));
        hostile("x = 1\n\\");
        // The other lexers' openers.
        hostile("s = [" + std::string(10000, '=') + "[\nR\"x(\n#if 0\nf\"{");
    }
}

TEST_CASE("csharp megabyte lines keep spans in bounds") {
    // Each unit fills a 1 MB line; the variants entered in a multi-line construct lex a 64 KB
    // prefix of it (the same bytes, entered in another state), so the case stays fast under
    // the sanitizers.
    constexpr std::size_t kMB = 1 << 20;
    constexpr std::size_t kEntered = 64 << 10;
    for (const char* unit : {"\"", "$", "{", "}", "$\"{", "@\"", "\"\"", "\"\"\"", "{{", "}}", "/*", "*/", "'",
                             "\\", "@", "0x", "$$\"\"\"{{", ":", "\xEF\xBF\xBD", "a ", "\t", "(", "//", "#"}) {
        CAPTURE(unit);
        const std::string line = repeated(unit, kMB);
        hostile(line);
        const std::string entered = line.substr(0, kEntered);
        hostile("@\"\n" + entered);           // entered in a verbatim string
        hostile("\"\"\"\n" + entered);        // entered in a raw string
        hostile("$$\"\"\"\n" + entered);      // entered in a raw interpolated string
        hostile("$\"{\n" + entered);          // entered in a hole
        hostile("$@\"{x:\n" + entered);       // entered in a format spec
    }
    hostile(std::string(kMB, '\0'));
    const std::string escapes = "\"" + repeated("\\u12\\x\\U1234\\", kMB);
    hostile(escapes);
}

TEST_CASE("csharp UTF-8 identifiers stay whole") {
    CHECK(golden(cs(), "int \xC3\xA9t\xC3\xA9 = 1;") == "type:int number:1");
    CHECK(golden(cs(), "\xC3\xA9" "f(x)") == "function:\xC3\xA9" "f");
    CHECK(golden(cs(), "$\"{\xC3\xA9t\xC3\xA9}\xC3\xA9\"") == "string:$\" string:\xC3\xA9\"");
    checkSpanEdges(cs(), "var \xC3\xA9 = $\"\xE2\x82\xAC{x}\\x41\xE2\x82\xAC\" /* \xF0\x9F\x98\x80 */ // \xF0\x9F\x98\x80");
}
