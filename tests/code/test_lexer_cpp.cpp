#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <initializer_list>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "lex_golden.hpp"
#include "widgetbox/code.hpp"

namespace {

constexpr std::size_t kMB = 1 << 20;
constexpr std::size_t kEntered = 64 << 10;

using wb::code::LexContext;
using wb::code::LexState;

const wb::code::Lexer& cpp() {
    static const std::shared_ptr<const wb::code::Lexer> lexer = wb::code::cppLexer();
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
        state = cpp().lexLine(line, state, ctx, spans);
        states.push_back(state);
    }
    return states;
}

// checkSpans plus checkSpanEdges, in one lex.
void hostile(std::string_view text) { checkHostile(cpp(), text); }

}  // namespace

TEST_CASE("the cpp lexer is registered by name and extension") {
    const auto lexer = wb::code::cppLexer();
    REQUIRE(lexer != nullptr);
    CHECK(lexer == wb::code::cppLexer());
    CHECK(lexer->name() == "cpp");
    const std::vector<std::string_view> exts(lexer->extensions().begin(), lexer->extensions().end());
    CHECK(exts == std::vector<std::string_view>{".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx", ".inl",
                                                ".ipp"});
    for (const std::string_view name : {"cpp", "C", "c++", "CPP"}) {
        CAPTURE(name);
        CHECK(wb::code::lexerForName(name) == lexer);
    }
    for (const std::string_view path : {"a.c", "src/b.CC", "c.cpp", "d.cxx", "e.h", "f.hh", "g.HPP", "h.hxx",
                                        "i.inl", "dir\\j.ipp"}) {
        CAPTURE(path);
        CHECK(wb::code::lexerForPath(path) == lexer);
    }
    const wb::code::LanguageConfig& cfg = lexer->config();
    CHECK(cfg.lineComment == "//");
    CHECK(cfg.blockCommentStart == "/*");
    CHECK(cfg.blockCommentEnd == "*/");
    CHECK(cfg.brackets == wb::code::LanguageConfig{}.brackets);
    CHECK(cfg.quotes == "\"'");
}

TEST_CASE("cpp keywords, types, constants and functions") {
    CHECK(golden(cpp(), "constexpr auto f(int x) -> bool { return nullptr; }") ==
          "keyword:constexpr type:auto function:f type:int type:bool keyword:return constant:nullptr");
    CHECK(golden(cpp(), "co_await g(); concept C = requires { true; };") ==
          "keyword:co_await function:g keyword:concept keyword:requires constant:true");
    // Precedence: keyword > constant > type > function.
    CHECK(golden(cpp(), "sizeof(int) + int(x) + alignof (T)") == "keyword:sizeof type:int type:int keyword:alignof");
    CHECK(golden(cpp(), "contract_assert(x); consteval constinit") ==
          "keyword:contract_assert keyword:consteval keyword:constinit");
    // Contextual identifiers stay identifiers.
    CHECK(golden(cpp(), "int pre = post; import module;") == "type:int");
    CHECK(golden(cpp(), "unsigned long long n = false;") == "type:unsigned type:long type:long constant:false");
    CHECK(golden(cpp(), "char8_t a; char16_t b; char32_t c; wchar_t d; signed short e; double f2; float g2;") ==
          "type:char8_t type:char16_t type:char32_t type:wchar_t type:signed type:short type:double type:float");
    CHECK(golden(cpp(), "std::vector<int> v; v.push_back (1);") == "type:int function:push_back number:1");
    CHECK(golden(cpp(), "template <typename T> struct S : public B { this->x = 0; };") ==
          "keyword:template keyword:typename keyword:struct keyword:public keyword:this number:0");
    CHECK(golden(cpp(), "x = a # b;") == "");
}

TEST_CASE("cpp override and final are keywords where they are contextual") {
    CHECK(golden(cpp(), "void g() override final;") == "type:void function:g keyword:override keyword:final");
    CHECK(golden(cpp(), "void f() const override;") == "type:void function:f keyword:const keyword:override");
    CHECK(golden(cpp(), "void g() noexcept final {}") == "type:void function:g keyword:noexcept keyword:final");
    CHECK(golden(cpp(), "auto h() & override -> int;") == "type:auto function:h keyword:override type:int");
    CHECK(golden(cpp(), "struct S final : B {};") == "keyword:struct keyword:final");
    CHECK(golden(cpp(), "class C final {};") == "keyword:class keyword:final");
    // A qualified class name: final after its last part.
    CHECK(golden(cpp(), "struct A::B final : C {};") == "keyword:struct keyword:final");
    CHECK(golden(cpp(), "class a::b::C final {};") == "keyword:class keyword:final");
    CHECK(golden(cpp(), "struct A :: B final {};") == "keyword:struct keyword:final");
    // Elsewhere they are identifiers, the class name among them.
    CHECK(golden(cpp(), "int override = final; f(override);") == "type:int function:f");
    CHECK(golden(cpp(), "struct final {}; S s final;") == "keyword:struct");
}

TEST_CASE("cpp preprocessor lines with includes and continuations") {
    CHECK(golden(cpp(), "#include <vector>") == "preprocessor:#include string:<vector>");
    CHECK(golden(cpp(), "  #  include \"a.h\" // why") == "preprocessor:#  include string:\"a.h\" comment:// why");
    CHECK(golden(cpp(), "#include <a") == "preprocessor:#include string:<a");
    CHECK(golden(cpp(), "#pragma once") == "preprocessor:#pragma preprocessor:once");
    CHECK(golden(cpp(), "#") == "preprocessor:#");
    CHECK(golden(cpp(), "#if defined(X) && Y > 2") ==
          "preprocessor:#if preprocessor:defined preprocessor:( preprocessor:X preprocessor:) preprocessor:&& "
          "preprocessor:Y preprocessor:> preprocessor:2");
    // `<...>` is a header name only after an include-like directive.
    CHECK(golden(cpp(), "#if A < B") == "preprocessor:#if preprocessor:A preprocessor:< preprocessor:B");
    // A backslash at the line's end carries the directive to the next line.
    CHECK(golden(cpp(), "#define X \\\n  1\nint y;") ==
          "preprocessor:#define preprocessor:X preprocessor:\\\npreprocessor:1\ntype:int");
    const auto cont = statesAfter("#define X \\\n  1\nint y;");
    CHECK(cont[0] != 0);
    CHECK(cont[1] == 0);
    CHECK(cont[2] == 0);
    // An include's operand may follow on a continuation line (the state carries it).
    CHECK(golden(cpp(), "#include \\\n  <vector>\nint x;") ==
          "preprocessor:#include preprocessor:\\\nstring:<vector>\ntype:int");
    CHECK(golden(cpp(), "#include \\\n\\\n<a>") == "preprocessor:#include preprocessor:\\\npreprocessor:\\\nstring:<a>");
    CHECK(golden(cpp(), "#if X \\\n  < 2") ==
          "preprocessor:#if preprocessor:X preprocessor:\\\npreprocessor:< preprocessor:2");
    CHECK(statesAfter("#include \\")[0] != statesAfter("#define X \\")[0]);
    // A block comment and a string continued inside a directive keep it going.
    CHECK(golden(cpp(), "#define Y /* a\nb */ 2\nint z;") ==
          "preprocessor:#define preprocessor:Y comment:/* a\ncomment:b */ preprocessor:2\ntype:int");
    CHECK(golden(cpp(), "#error \"msg\\\nmore\" x\nint z;") ==
          "preprocessor:#error string:\"msg escape:\\\nstring:more\" preprocessor:x\ntype:int");
    CHECK(statesAfter("#error \"msg\\\nmore\" x\nint z;") == std::vector<LexState>{statesAfter("#error \"msg\\")[0], 0, 0});
    // A backslash in ordinary code continues nothing.
    CHECK(statesAfter("int x = 1 + \\\n2;") == std::vector<LexState>{0, 0});
    // Only the line's first token starts a directive.
    CHECK(golden(cpp(), "/* c */ x # y") == "comment:/* c */");
}

TEST_CASE("#if 0 greys a nested block as a comment") {
    CHECK(golden(cpp(), "#if 0\n#if X\nint a;\n#endif\n#endif\nint b;") ==
          "comment:#if 0\ncomment:#if X\ncomment:int a;\ncomment:#endif\ncomment:#endif\ntype:int");
    const auto states = statesAfter("#if 0\n#if X\nint a;\n#endif\n#endif\nint b;");
    CHECK(states[0] != 0);
    CHECK(states[1] != states[0]);
    CHECK(states[3] == states[0]);
    CHECK(states[4] == 0);
    CHECK(states[5] == 0);
    // #else and #elif at depth 1 end the region; nested ones only count depth.
    CHECK(golden(cpp(), "#if 0\nint a;\n#else\nint b;\n#endif") ==
          "comment:#if 0\ncomment:int a;\npreprocessor:#else\ntype:int\npreprocessor:#endif");
    CHECK(golden(cpp(), "  # if 0 // off\n#ifdef A\n#else\n#endif\n  #elif B\nint c;\n#endif") ==
          "comment:# if 0 // off\ncomment:#ifdef A\ncomment:#else\ncomment:#endif\npreprocessor:#elif "
          "preprocessor:B\ntype:int\npreprocessor:#endif");
    CHECK(golden(cpp(), "#if 0\n/* x\n#endif\nint d;") == "comment:#if 0\ncomment:/* x\ncomment:#endif\ntype:int");
    // #elif 0 (or false) keeps the region dead; any other #elif ends it (Task 4 review amendment).
    CHECK(golden(cpp(), "#if 0\nint a;\n#elif 0\nint b;\n#elif false // no\nint c;\n#elif X\nint d;\n#endif") ==
          "comment:#if 0\ncomment:int a;\ncomment:#elif 0\ncomment:int b;\ncomment:#elif false // no\ncomment:int c;\n"
          "preprocessor:#elif preprocessor:X\ntype:int\npreprocessor:#endif");
    CHECK(golden(cpp(), "#if 0\n#elif 0x0\nint e;\n#endif") ==
          "comment:#if 0\npreprocessor:#elif preprocessor:0x0\ntype:int\npreprocessor:#endif");
    // Not `#if 0`.
    CHECK(golden(cpp(), "#if 0x0\nint e;") == "preprocessor:#if preprocessor:0x0\ntype:int");
    CHECK(golden(cpp(), "#if 01\nint e;") == "preprocessor:#if preprocessor:01\ntype:int");
    CHECK(golden(cpp(), "#if 0 /* off */\nint f;\n#endif") == "comment:#if 0 /* off */\ncomment:int f;\ncomment:#endif");
    // 300 nested regions stay exact: the 300th #endif ends them.
    std::string deep;
    for (int i = 0; i < 300; ++i) deep += "#if 0\n";
    for (int i = 0; i < 299; ++i) deep += "#endif\n";
    const auto deepStates = statesAfter(deep + "int g;\n#endif\nint h;");
    CHECK(deepStates[599] != 0);
    CHECK((deepStates[599] & wb::code::kLexStateLossy) == 0);
    CHECK(deepStates[600] == 0);
    CHECK(deepStates[601] == 0);
    CHECK(golden(cpp(), deep + "int g;\n#endif\nint h;").ends_with("\ncomment:int g;\ncomment:#endif\ntype:int"));
}

TEST_CASE("cpp raw strings across lines with interned delimiters") {
    CHECK(golden(cpp(), "R\"xy(a)\"b\n)xy\" z") == "string:R\"xy(a)\"b\nstring:)xy\"");
    CHECK(golden(cpp(), "auto s = R\"(\n)\" + 1;") == "type:auto string:R\"(\nstring:)\" number:1");
    CHECK(statesAfter("R\"xy(a)\"b\n)xy\" z") == std::vector<LexState>{statesAfter("R\"xy(")[0], 0});
    // The delimiter is interned (once); the empty one needs no context.
    LexContext ctx;
    std::vector<wb::TextSpan> spans;
    const LexState open = cpp().lexLine("x = R\"xy(", 0, ctx, spans);
    CHECK((open >> 32) != 0);
    CHECK((open & wb::code::kLexStateLossy) == 0);
    CHECK(ctx.size() == 1);
    CHECK(wb::code::lexStatesMatch(open, cpp().lexLine("auto y = u8R\"xy(abc", 0, ctx, spans)));
    CHECK(ctx.size() == 1);
    CHECK(cpp().lexLine("still )x\" )xy", open, ctx, spans) == open);
    CHECK(cpp().lexLine(")xy\";", open, ctx, spans) == 0);
    LexContext other;
    CHECK(cpp().lexLine("R\"(", 0, other, spans) != 0);
    CHECK(other.size() == 0);
    // Every encoding prefix, a user-defined-literal suffix, and no escapes inside.
    CHECK(golden(cpp(), "LR\"(a)\" uR\"(b)\" UR\"(c)\" u8R\"(d)\" R\"(\\n)\"_s") ==
          "string:LR\"(a)\" string:uR\"(b)\" string:UR\"(c)\" string:u8R\"(d)\" string:R\"(\\n)\"_s");
    CHECK(golden(cpp(), "R\"xy(a)x\" )xy\" + 1") == "string:R\"xy(a)x\" )xy\" number:1");
    // A 16-character delimiter is valid across lines.
    CHECK(golden(cpp(), "R\"abcdefghijklmnop(\n)abcdefghijklmno\"\n)abcdefghijklmnop\" x") ==
          "string:R\"abcdefghijklmnop(\nstring:)abcdefghijklmno\"\nstring:)abcdefghijklmnop\"");
    // Invalid delimiters (17 characters; a space, backslash or ')') lex as a string to the line's
    // end and leave state 0.
    for (const std::string_view bad : {"R\"abcdefghijklmnopq(x)abcdefghijklmnopq\" y", "R\"a b(x)a b\" y",
                                       "R\"a\\b(x)a\\b\" y", "R\"a)b(x)a)b\" y", "u8R\"abc", "R\"\tx("}) {
        CAPTURE(bad);
        const std::string text = "s = " + std::string(bad) + "\nint z;";
        CHECK(golden(cpp(), text) == "string:" + std::string(bad) + "\ntype:int");
        CHECK(statesAfter(text) == std::vector<LexState>{0, 0});
    }
    // A raw string inside a directive.
    CHECK(golden(cpp(), "#define S R\"(a\nb)\" x\nint z;") ==
          "preprocessor:#define preprocessor:S string:R\"(a\nstring:b)\" preprocessor:x\ntype:int");
}

TEST_CASE("cpp numbers with separators and suffixes") {
    CHECK(golden(cpp(), "1'000'000ull 0x1.8p3 0b1010 42_km") ==
          "number:1'000'000ull number:0x1.8p3 number:0b1010 number:42_km");
    CHECK(golden(cpp(), ".5f 1e+10 0x1p-3 077 1.f 0xFF'FFu 3.14L 1z") ==
          "number:.5f number:1e+10 number:0x1p-3 number:077 number:1.f number:0xFF'FFu number:3.14L number:1z");
    CHECK(golden(cpp(), "a[1]+b2-c.d") == "number:1");
    CHECK(golden(cpp(), "x = 1'a';") == "number:1'a string:';");
}

TEST_CASE("cpp strings and characters with prefixes and escapes") {
    CHECK(golden(cpp(), "L\"a\\n\" u8\"b\" u'c' U'\\x41' '\\''") ==
          "string:L\"a escape:\\n string:\" string:u8\"b\" string:u'c' string:U' escape:\\x41 string:' string:' "
          "escape:\\' string:'");
    // String and character UDL suffixes are part of the literal.
    CHECK(golden(cpp(), "\"x\"_s + 'a'_c + \"y\"sv") == "string:\"x\"_s string:'a'_c string:\"y\"sv");
    CHECK(golden(cpp(), "\"\\u{1F600}\\N{SPACE}\\o{17}\\101\\u00e9\\U0001F600\\x{41}\\q\"") ==
          "string:\" escape:\\u{1F600} escape:\\N{SPACE} escape:\\o{17} escape:\\101 escape:\\u00e9 "
          "escape:\\U0001F600 escape:\\x{41} string:\\q\"");
    // Braced \x, \o and \u take only their own digits.
    CHECK(golden(cpp(), "\"\\x{zz}\\o{18}\\o{17}\\u{g}\\x{1F}\"") ==
          "string:\"\\x{zz}\\o{18} escape:\\o{17} string:\\u{g} escape:\\x{1F} string:\"");
    // An unterminated literal ends at the line's end; a backslash there continues it.
    CHECK(golden(cpp(), "s = \"abc\nint x;") == "string:\"abc\ntype:int");
    CHECK(statesAfter("s = \"abc\nint x;") == std::vector<LexState>{0, 0});
    CHECK(golden(cpp(), "s = \"abc\\\ndef\" + 1;") == "string:\"abc escape:\\\nstring:def\" number:1");
    CHECK(golden(cpp(), "c = 'a\\\n';") == "string:'a escape:\\\nstring:'");
    CHECK(statesAfter("s = \"abc\\\\\nint x;") == std::vector<LexState>{0, 0});
    // A prefix-like identifier before a quote that is no prefix.
    CHECK(golden(cpp(), "foo\"x\"") == "string:\"x\"");
}

TEST_CASE("a backslash continues a cpp line comment") {
    CHECK(golden(cpp(), "int a; // a \\\nb\nc") == "type:int comment:// a \\\ncomment:b\n");
    const auto states = statesAfter("// a \\\nb \\\nc\nd");
    CHECK(states[0] != 0);
    CHECK(states[1] != 0);
    CHECK(states[2] == 0);
    CHECK(states[3] == 0);
    CHECK(golden(cpp(), "/// doc\n//! more") == "comment:/// doc\ncomment://! more");
}

TEST_CASE("cpp block comments span lines") {
    CHECK(golden(cpp(), "/* a\n  b\n*/ int x; /* c */ y /*/ z */") ==
          "comment:/* a\ncomment:b\ncomment:*/ type:int comment:/* c */ comment:/*/ z */");
    CHECK(statesAfter("/* a\n\nb */") == std::vector<LexState>{statesAfter("/*")[0], statesAfter("/*")[0], 0});
    CHECK(golden(cpp(), "/* \"quoted */ int") == "comment:/* \"quoted */ type:int");
}

TEST_CASE("cpp incremental re-lexing equals a full lex under random edits") {
    static constexpr auto kFragments = std::to_array<std::string_view>({
        "\n", "\n", "\n", " ", "int ", "x", "f(", ")", ";", "{", "}", "/*", "*/", "//", "\\", "\\\n", "\"", "'",
        "\"s\\n\"", "'a'", "R\"x(", ")x\"", "R\"(", ")\"", "u8R\"ab(", ")ab\"", "LR\"(", "R\"a b(",
        "R\"abcdefghijklmnopq(", "#if 0\n", "#if 1\n", "#endif\n", "#else\n", "#elif X\n", "#ifdef Y\n",
        "#define M \\\n", "#include <a>\n", "1'000", "0x1p3", "_km", "true", "return ", "\xC3\xA9", "\"\\u{41}\"",
        "#", "  #  if 0\n"});
    checkIncrementalLexing(cpp(), kFragments, 20261027u, 150, 60);
}

TEST_CASE("cpp hostile input keeps spans in bounds") {
    SUBCASE("every opener unterminated at the end of the file") {
        for (const std::string_view text :
             {"\"abc", "'a", "/*", "/* a\n", "// a\\", "R\"(", "R\"x(\n", "u8R\"abcdefghijklmnop(", "R\"", "LR\"ab",
             "#define X \\", "#if 0", "#if 0\n#if 1\n", "#include <a", "#include", "\"\\x{", "\"\\N{", "\"\\u{",
             "\"\\o{", "L'", "u8", "0x", "1'", "1e+", "\\", "#", "\"a\\", "#define S \"a\\\n", "R\"a b(",
             "R\"a\\b(", "R\"a)b(", "#if", "#  "}) {
            CAPTURE(text);
            hostile(text);
        }
    }
    SUBCASE("raw delimiters of 16, 17 and 1000 characters and with forbidden characters") {
        const std::string d16(16, 'd'), d17(17, 'd'), d1000(1000, 'd');
        hostile("R\"" + d16 + "(\nbody\n)" + d16 + "\" x");
        hostile("R\"" + d17 + "(\nbody\n)" + d17 + "\" x");
        hostile("R\"" + d1000 + "(\nbody\n)" + d1000 + "\" x");
        CHECK(statesAfter("R\"" + d1000 + "(") == std::vector<LexState>{0});
        CHECK(statesAfter("R\"" + d17 + "(") == std::vector<LexState>{0});
        for (const std::string_view bad : {"a b", "a\\b", "a)b", "a\tb", "a\x01" "b", "\xC3\xA9"}) {
            CAPTURE(bad);
            const std::string text = "R\"" + std::string(bad) + "(\nx";
            hostile(text);
            CHECK(statesAfter(text) == std::vector<LexState>{0, 0});
        }
        // An unterminated raw string at the end of the file.
        hostile("x = R\"" + d16 + "(\n" + std::string(kMB, ')') + "\n)" + d16);
    }
    SUBCASE("nested #if 0 300 and 10000 deep") {
        std::string deep;
        for (int i = 0; i < 300; ++i) deep += "#if 0\n";
        hostile(deep + "int x;");
        std::string deeper;
        for (int i = 0; i < 10000; ++i) deeper += "#if 0\n#ifdef X\n";
        for (int i = 0; i < 20000; ++i) deeper += "#endif\n";
        hostile(deeper + "int x;");
        CHECK(statesAfter(deeper + "int x;").back() == 0);
        std::string parens;
        for (int i = 0; i < 10000; ++i) parens += "f(";
        hostile(parens);
    }
    SUBCASE("control bytes, invalid UTF-8, U+FFFD and a lone backslash at the end") {
        static constexpr char kBytes[] = "a\0b\x01\x7F\xFF\xFE\xC3\x80\x80\xE2\x82 \"\xFF\\\xFF\" //\xC3 '\xFF' R\"(\xFF)\"";
        hostile(std::string_view(kBytes, sizeof kBytes - 1));
        hostile("\xEF\xBF\xBD = \"\xEF\xBF\xBD\\\xEF\xBF\xBD\" // \xEF\xBF\xBD");
        hostile(std::string("x = '\0\\\0'", 9));
        hostile("x = 1\n\\");
        // The other lexers' openers.
        hostile("s = [" + std::string(10000, '=') + "[\n\"\"\"\n$$\"\"\"{{\n@\"");
    }
}

// Each unit fills a 1 MB line; the variants entered in a multi-line construct lex a 64 KB prefix
// of it (the same bytes, entered in another state), so each case stays fast under the sanitizers.
namespace {

void megabyteLines(std::initializer_list<const char*> units) {
    for (const char* unit : units) {
        CAPTURE(unit);
        const std::string line = repeated(unit, kMB);
        hostile(line);
        const std::string entered = line.substr(0, kEntered);
        hostile("/*\n" + entered);        // entered in a block comment
        hostile("R\"xy(\n" + entered);    // entered in a raw string
        hostile("#define X " + entered);  // inside a directive
        hostile("#if 0\n" + entered);     // inside an #if 0 region
    }
}

}  // namespace

TEST_CASE("cpp megabyte lines keep spans in bounds") {
    megabyteLines({"(", "\"", "'", "/*", "*/", "//", "\\", "R\"", "R\"(", ")\"", ")xy", "#"});
}

TEST_CASE("cpp more megabyte lines keep spans in bounds") {
    megabyteLines({"0x1'", "1e+", "\"\\x", "\"\\N{", "u8\"", "<", "\xEF\xBF\xBD", "a ", "\t", "'a'", "1'"});
    hostile(std::string(kMB, '\0'));
    const std::string escapes = "\"" + repeated("\\N{LATIN\\u12\\x\\o{7\\", kMB);
    hostile(escapes);
    // A raw string whose body is a megabyte of near-closers.
    const std::string near = "R\"abcdefghijklmnop(" + repeated(")abcdefghijklmno\")abcdefghijklmnopq", kMB);
    hostile(near + "\n" + near);
}

TEST_CASE("cpp UTF-8 identifiers stay whole") {
    CHECK(golden(cpp(), "int \xC3\xA9t\xC3\xA9 = 1;") == "type:int number:1");
    CHECK(golden(cpp(), "\xC3\xA9" "f(x)") == "function:\xC3\xA9" "f");
    CHECK(golden(cpp(), "1\xC3\xA9") == "number:1\xC3\xA9");
    checkSpanEdges(cpp(), "auto \xC3\xA9 = u8\"\xE2\x82\xAC\\x41\xE2\x82\xAC\" /* \xF0\x9F\x98\x80 */ // \xF0\x9F\x98\x80");
}
