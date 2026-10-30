#include <doctest/doctest.h>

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

const wb::code::Lexer& py() {
    static const std::shared_ptr<const wb::code::Lexer> lexer = wb::code::pythonLexer();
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
        state = py().lexLine(line, state, ctx, spans);
        states.push_back(state);
    }
    return states;
}

// checkSpans plus checkSpanEdges, in one lex.
void hostile(std::string_view text) { checkHostile(py(), text); }

// `depth` f-strings nested in each other's replacement fields around `inner`, all with '"'.
std::string nestedFStrings(std::size_t depth, std::string_view inner) {
    std::string text;
    for (std::size_t i = 0; i < depth; ++i) text += "f\"{";
    text += inner;
    for (std::size_t i = 0; i < depth; ++i) text += "}\"";
    return text;
}

}  // namespace

TEST_CASE("the python lexer is registered by name and extension") {
    const auto lexer = wb::code::pythonLexer();
    REQUIRE(lexer != nullptr);
    CHECK(lexer == wb::code::pythonLexer());
    CHECK(lexer->name() == "python");
    REQUIRE(lexer->extensions().size() == 2);
    CHECK(lexer->extensions()[0] == ".py");
    CHECK(lexer->extensions()[1] == ".pyi");
    CHECK(wb::code::lexerForName("Python") == lexer);
    CHECK(wb::code::lexerForPath("pkg/mod.py") == lexer);
    CHECK(wb::code::lexerForPath("stubs/mod.PYI") == lexer);
    const wb::code::LanguageConfig& cfg = lexer->config();
    CHECK(cfg.lineComment == "#");
    CHECK(cfg.blockCommentStart.empty());
    CHECK(cfg.blockCommentEnd.empty());
    CHECK(cfg.brackets == wb::code::LanguageConfig{}.brackets);
    CHECK(cfg.quotes == "\"'");
}

TEST_CASE("python keywords, soft keywords and builtins") {
    // Soft keywords: only a line's first token, followed by a space and then not `=`, `.` or `(`.
    CHECK(golden(py(), "match x:") == "keyword:match");
    CHECK(golden(py(), "match = 1") == "number:1");
    CHECK(golden(py(), "match.group(1)") == "function:group number:1");
    CHECK(golden(py(), "match(x)") == "function:match");
    CHECK(golden(py(), "match (x)") == "function:match");
    // match and case: only when the line ends in a top-level ':' (review fix round 1).
    CHECK(golden(py(), "match (x):") == "keyword:match");
    CHECK(golden(py(), "match x:  # c") == "keyword:match comment:# c");
    CHECK(golden(py(), "match -= 1") == "number:1");
    CHECK(golden(py(), "match += 1") == "number:1");
    CHECK(golden(py(), "match x") == "");
    CHECK(golden(py(), "match = {1: 2}") == "number:1 number:2");
    CHECK(golden(py(), "case {\"a\": 1}:") == "keyword:case string:\"a\" number:1");
    CHECK(golden(py(), "case [a, b]:") == "keyword:case");
    CHECK(golden(py(), "match(x):") == "keyword:match");
    CHECK(golden(py(), "    case _:") == "keyword:case");
    CHECK(golden(py(), "y = match x") == "");
    CHECK(golden(py(), "match") == "");
    CHECK(golden(py(), "type X = int") == "keyword:type builtin:int");
    CHECK(golden(py(), "type(x)") == "builtin:type");
    CHECK(golden(py(), "t = type") == "builtin:type");
    // Hard keywords, constants and builtins (keyword > constant > builtin > function).
    CHECK(golden(py(), "def f(self): return None") ==
          "keyword:def function:f builtin:self keyword:return constant:None");
    CHECK(golden(py(), "if True and not False: pass") ==
          "keyword:if constant:True keyword:and keyword:not constant:False keyword:pass");
    CHECK(golden(py(), "raise ValueError(\"x\") from cls") ==
          "keyword:raise builtin:ValueError string:\"x\" keyword:from builtin:cls");
    CHECK(golden(py(), "async def g(): await h()") ==
          "keyword:async keyword:def function:g keyword:await function:h");
    CHECK(golden(py(), "print(x)  # done  ") == "builtin:print comment:# done");
    CHECK(golden(py(), "self.print(x)") == "builtin:self function:print");
    CHECK(golden(py(), "x = obj.len") == "");
    CHECK(golden(py(), "for i in range(3): yield i is not None") ==
          "keyword:for keyword:in builtin:range number:3 keyword:yield keyword:is keyword:not constant:None");
    CHECK(golden(py(), "with open(p) as fh: del fh") == "keyword:with builtin:open keyword:as keyword:del");
}

TEST_CASE("python numbers in every form") {
    CHECK(golden(py(), "0x_FF 0o17 0b1010 1_000 3.14 .5 1e-5 3j 1.5J 10. 1_0.0_1e1_0") ==
          "number:0x_FF number:0o17 number:0b1010 number:1_000 number:3.14 number:.5 number:1e-5 number:3j "
          "number:1.5J number:10. number:1_0.0_1e1_0");
    // Binary and octal literals take only their own digits.
    CHECK(golden(py(), "0b12 0o78 0B1_0 0O7_7") == "number:0b1 number:2 number:0o7 number:8 number:0B1_0 number:0O7_7");
    CHECK(golden(py(), "x1 = 2if y else 3") == "number:2 keyword:if keyword:else number:3");
    CHECK(golden(py(), "a.b ... 1") == "number:1");
}

TEST_CASE("python string prefixes and triple quotes across lines") {
    CHECK(golden(py(), "rb'x'") == "string:rb'x'");
    CHECK(golden(py(), "Rb\"\\n\" + b'\\x00' + u'a' + BR'\\'' + ub'x'") ==
          "string:Rb\"\\n\" string:b' escape:\\x00 string:' string:u'a' string:BR'\\'' string:'x'");
    // P5: the replacement field's code is lexed as code; there is no escape in it.
    CHECK(golden(py(), "F\"{a!r:>{w}}\"") == "string:F\" string:> string:\"");
    CHECK(golden(py(), "F\"{len(a)!r:>{w}}\"") == "string:F\" builtin:len string:> string:\"");
    CHECK(golden(py(), "fr'{x}\\n'") == "string:fr' string:\\n'");
    CHECK(golden(py(), R"(s = "\N{BULLET} \u00e9 \U0001F600 \101 \q")") ==
          R"(string:" escape:\N{BULLET} escape:\u00e9 escape:\U0001F600 escape:\101 string:\q")");
    CHECK(golden(py(), R"(b"\N{X}\u1234\t")") == R"(string:b"\N{X}\u1234 escape:\t string:")");
    CHECK(golden(py(), "x = '' + '''''' + \"\"\"doc\"\"\"") == "string:'' string:'''''' string:\"\"\"doc\"\"\"");
    CHECK(golden(py(), "x = '''a\nb b\nc''' + 1") == "string:'''a\nstring:b b\nstring:c''' number:1");
    const auto triple = statesAfter("x = '''a\nb b\nc''' + 1");
    CHECK(triple[0] != 0);
    CHECK(triple[1] == triple[0]);
    CHECK(triple[2] == 0);
    // The other quote kind, and fewer quotes than three, do not close.
    CHECK(golden(py(), "\"\"\"a ''' b\n\"\" x\n\"\"\" y") == "string:\"\"\"a ''' b\nstring:\"\" x\nstring:\"\"\"");
    CHECK(statesAfter("'''")[0] != statesAfter("\"\"\"")[0]);
    CHECK(statesAfter("r'''")[0] != statesAfter("'''")[0]);
    CHECK(statesAfter("f'''")[0] != statesAfter("'''")[0]);
}

TEST_CASE("a python string opener at the end of a line has its span") {
    CHECK(golden(py(), "x = '''") == "string:'''");
    CHECK(golden(py(), "x = \"") == "string:\"");
    CHECK(golden(py(), "x = '") == "string:'");
    CHECK(golden(py(), "f\"") == "string:f\"");
    CHECK(golden(py(), "rb'''") == "string:rb'''");
    CHECK(golden(py(), "def f():\n    \"\"\"\n    Doc.\n    \"\"\"") ==
          "keyword:def function:f\nstring:\"\"\"\nstring:Doc.\nstring:\"\"\"");
}

TEST_CASE("python f-string fields nest quotes and braces") {
    CHECK(golden(py(), "f\"{d[\"k\"]}\"") == "string:f\" string:\"k\" string:\"");
    CHECK(golden(py(), "f\"{f'{x}'}\"") == "string:f\" string:f' string:' string:\"");
    CHECK(golden(py(), "f\"{ {'a': 1}['a'] }\"") == "string:f\" string:'a' number:1 string:'a' string:\"");
    CHECK(golden(py(), "f\"{x:{w}.{p}f} done\"") == "string:f\" string:. string:f string:done\"");
    // The 3.12 What's New example: a field across lines in a single-quoted f-string, with comments.
    const std::string_view playlist = "f\"This is the playlist: {\", \".join([\n"
                                      "    'Take me back to Eden',  # My, my, those eyes like fire\n"
                                      "    'Alkaline',              # Not acid nor alkaline\n"
                                      "    'Ascensionism'           # Take to the broken skies at last\n"
                                      "])}\"";
    CHECK(golden(py(), playlist) ==
          "string:f\"This is the playlist: string:\", \" function:join\n"
          "string:'Take me back to Eden' comment:# My, my, those eyes like fire\n"
          "string:'Alkaline' comment:# Not acid nor alkaline\n"
          "string:'Ascensionism' comment:# Take to the broken skies at last\n"
          "string:\"");
    const auto states = statesAfter(playlist);
    CHECK(states[0] != 0);
    CHECK(states[1] == states[0]);
    CHECK(states[3] == states[0]);
    CHECK(states[4] == 0);
    CHECK(golden(py(), "f'''{x['k']}\n'''") == "string:f''' string:'k'\nstring:'''");
    CHECK(golden(py(), "f\"{x +\n1}\" + 2") == "string:f\"\nnumber:1 string:\" number:2");
    // A format spec does not continue a single-quoted f-string across lines.
    CHECK(golden(py(), "f\"{x:abc\ny") == "string:f\" string:abc\n");
    CHECK(statesAfter("f\"{x:abc\ny") == std::vector<LexState>{0, 0});
}

TEST_CASE("python nested string frames round-trip through the lex context") {
    const std::string_view text = "x = f\"{f'{y\n}'}\" + 1";
    CHECK(golden(py(), text) == "string:f\" string:f'\nstring:' string:\" number:1");
    LexContext ctx;
    std::vector<wb::TextSpan> spans;
    const LexState open = py().lexLine("x = f\"{f'{y", 0, ctx, spans);
    CHECK((open >> 32) != 0);  // four frames: interned
    CHECK((open & wb::code::kLexStateLossy) == 0);
    CHECK(ctx.size() == 1);
    CHECK(wb::code::lexStatesMatch(open, py().lexLine("z = f\"{f'{w", 0, ctx, spans)));
    CHECK(ctx.size() == 1);
    CHECK(open != py().lexLine("z = f\"{f\"{w", 0, ctx, spans));
    CHECK(py().lexLine("}'}\" + 1", open, ctx, spans) == 0);
    // One frame packs without the context.
    LexContext other;
    const LexState one = py().lexLine("'''", 0, other, spans);
    CHECK(one != 0);
    CHECK((one >> 32) == 0);
    CHECK(other.size() == 0);
}

TEST_CASE("python nesting past the frame cap still pops its closers") {
    // 65 f-strings deep is 130 frames, past kMaxFrames: the deep part lexes as string text, and
    // its closers on the same line bring the stack back to empty.
    const std::string deep = "x = " + nestedFStrings(65, "y") + " + 1";
    // Levels 1-32 fill the 64 frames; level 33 (with everything inside it) is one string span.
    std::string expected;
    for (int i = 0; i < 32; ++i) expected += "string:f\" ";
    expected += "string:" + nestedFStrings(33, "y");
    for (int i = 0; i < 32; ++i) expected += " string:\"";
    expected += " number:1\nnumber:1\nkeyword:def function:g";
    CHECK(golden(py(), deep + "\ny = 1\ndef g(a):") == expected);
    CHECK(statesAfter(deep + "\ny = 1") == std::vector<LexState>{0, 0});
    // Left open past the cap, the state keeps the first frames and is lossy.
    LexContext ctx;
    std::vector<wb::TextSpan> spans;
    const LexState open = py().lexLine(nestedFStrings(65, "y").substr(0, 65 * 3), 0, ctx, spans);
    CHECK((open & wb::code::kLexStateLossy) != 0);
    CHECK_FALSE(wb::code::lexStatesMatch(open, open));
    checkSpans(py(), nestedFStrings(65, "y").substr(0, 65 * 3) + "\n}\"}\" + 1\nz = 2");
}

TEST_CASE("python field brackets saturating at 63 make the state lossy") {
    // 62 open brackets are counted exactly; the 63rd saturates the field's count, so the state
    // the line ends in cannot say how many closers end the field, and matches no state.
    const std::vector<LexState> exact = statesAfter("x = f\"{" + std::string(62, '(') + "\n");
    CHECK((exact[0] & wb::code::kLexStateLossy) == 0);
    CHECK(wb::code::lexStatesMatch(exact[0], exact[0]));
    const std::vector<LexState> saturated = statesAfter("x = f\"{" + std::string(63, '(') + "\n");
    CHECK((saturated[0] & wb::code::kLexStateLossy) != 0);
    CHECK_FALSE(wb::code::lexStatesMatch(saturated[0], saturated[0]));
    // Saturated on a line, then closed there: the count was lost, so whatever the line ends in
    // is lossy (as C#'s saturated holes), and the next line is lexed again whatever it held.
    for (const std::size_t closers : {std::size_t{0}, std::size_t{65}, std::size_t{70}}) {
        CAPTURE(closers);
        const std::vector<LexState> after =
            statesAfter("x = f\"{" + std::string(70, '(') + std::string(closers, ')') + "}\"\ny = 1");
        CHECK((after[0] & wb::code::kLexStateLossy) != 0);
        if (closers >= 63) CHECK(after[1] == 0);  // closed: the next line starts in code
    }
    // Below the cap nothing is lost.
    CHECK(statesAfter("x = f\"{" + std::string(62, '(') + std::string(62, ')') + "}\"")[0] == 0);
}

TEST_CASE("python doubled braces are escapes") {
    CHECK(golden(py(), "f\"{{x}}\"") == "string:f\" escape:{{ string:x escape:}} string:\"");
    CHECK(golden(py(), "\"{{x}}\"") == "string:\"{{x}}\"");
    CHECK(golden(py(), "rf\"{{\"") == "string:rf\" escape:{{ string:\"");
    CHECK(golden(py(), "f\"a}b\"") == "string:f\"a}b\"");
    // A backslash before a brace is no escape: the brace keeps its meaning (review fix round 1).
    CHECK(golden(py(), "rf\"\\{x}\"") == "string:rf\"\\ string:\"");
    CHECK(golden(py(), "f\"\\{x}\"") == "string:f\"\\ string:\"");
    CHECK(golden(py(), "re.compile(rf\"\\{{(\\w+)\\}}\")") ==
          "function:compile string:rf\"\\ escape:{{ string:(\\w+)\\ escape:}} string:\"");
    CHECK(golden(py(), "f\"{x:\\{y}}\"") == "string:f\" string:\\ string:\"");
    const std::string_view regex = "q = rf\"\\{{\"\nx: int = 1\ny = {1: 2}";
    CHECK(golden(py(), regex) == "string:rf\"\\ escape:{{ string:\"\nbuiltin:int number:1\nnumber:1 number:2");
    CHECK(statesAfter(regex) == std::vector<LexState>{0, 0, 0});
}

TEST_CASE("a backslash continues a single-quoted python string") {
    CHECK(golden(py(), "s = 'abc\\\ndef' + x") == "string:'abc escape:\\\nstring:def'");
    const auto cont = statesAfter("s = 'abc\\\ndef' + x");
    CHECK(cont[0] != 0);
    CHECK(cont[1] == 0);
    CHECK(golden(py(), "s = 'abc\nx = 1") == "string:'abc\nnumber:1");
    CHECK(statesAfter("s = 'abc\nx = 1") == std::vector<LexState>{0, 0});
    CHECK(golden(py(), "r'a\\\nb'") == "string:r'a\\\nstring:b'");
    CHECK(golden(py(), "f\"a\\\n{x}\"") == "string:f\"a escape:\\\nstring:\"");
    // A backslash in code joins lines without a state.
    CHECK(golden(py(), "x = 1 + \\\n2") == "number:1\nnumber:2");
    CHECK(statesAfter("x = 1 + \\\n2") == std::vector<LexState>{0, 0});
}

TEST_CASE("python decorators and class names") {
    CHECK(golden(py(), "@app.route(\"/\")") == "decorator:@app.route string:\"/\"");
    CHECK(golden(py(), "  @property") == "decorator:@property");
    CHECK(golden(py(), "@") == "decorator:@");
    // `@` elsewhere is the matrix-multiply operator.
    CHECK(golden(py(), "x = a @ b") == "");
    CHECK(golden(py(), "class Foo(Base):") == "keyword:class type:Foo");
    CHECK(golden(py(), "class Bar:") == "keyword:class type:Bar");
    CHECK(golden(py(), "def __init__(self, cls):") == "keyword:def function:__init__ builtin:self builtin:cls");
}

TEST_CASE("python hostile input keeps spans in bounds") {
    SUBCASE("every opener unterminated") {
        for (const std::string_view text :
             {"\"abc", "'abc", "'''abc", "\"\"\"", "f\"{", "f\"{x:", "f\"{x!", "f\"{x:{", "rb\"", "f\"{'",
             "f'{\"", "@", "0x", "1e", "\"\\N{", "\"\\x4", "\"\\", "f\"\\", "r\"\\", "f\"{{", "f\"}", "#",
             "\\", "f'''{\n", "f\"{(\n[\n{", "'''\n\"\"\"\n"}) {
            CAPTURE(text);
            hostile(text);
        }
    }
    SUBCASE("nested f-strings 50 and 10000 deep") {
        hostile(nestedFStrings(50, "x"));
        hostile(nestedFStrings(50, "x") + "\n" + nestedFStrings(50, "y"));
        hostile(nestedFStrings(10000, "x\n") + " + 1");
        // Unclosed: every line after stays inside the frames, still in bounds.
        std::string open;
        for (int i = 0; i < 10000; ++i) open += "f'{";
        hostile(open + "\nx}'\n" + open + "\n'''");
    }
    SUBCASE("control bytes, invalid UTF-8, U+FFFD and a lone backslash at the end") {
        static constexpr char kBytes[] = "a\0b\x01\x7F\xFF\xFE\xC3\x80\x80\xE2\x82 \"\xFF\\\xFF\" #\xC3 f'{\xFF}'";
        hostile(std::string_view(kBytes, sizeof kBytes - 1));
        hostile("\xEF\xBF\xBD = f\"\xEF\xBF\xBD{\xEF\xBF\xBD}\\\xEF\xBF\xBD\" # \xEF\xBF\xBD");
        hostile(std::string("x = '\0\\\0'", 9));
        hostile("x = 1\n\\");
        // The other lexer's opener: a Lua long bracket of level 10 000 read as Python.
        const std::string eq(10000, '=');
        hostile("s = [" + eq + "[\nbody ]" + eq + "]\n--[" + eq + "[");
        hostile("x = \"a\\");
        hostile("x = f'{a}\\");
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
        hostile("f\"{x:" + entered);
        hostile("'''\n" + entered);  // entered inside a triple-quoted string
    }
}

}  // namespace

TEST_CASE("python megabyte lines keep spans in bounds") {
    megabyteLines({"[", "\"", "'", "{", "}", "--[==", "\"\"\"", "'''", "\\", "f\"{", "f\""});
}

TEST_CASE("python more megabyte lines keep spans in bounds") {
    megabyteLines({"rb'", "\\N{", "#", "@", "0x", "\xEF\xBF\xBD", "a ", "\t", "{{", ":"});
    hostile(std::string(kMB, '\0'));
    hostile("f\"{" + std::string(kMB, '(') + "\n" + std::string(kMB, ')') + "}\"");
    const std::string escapes = "\"" + repeated("\\N{LATIN SMALL\\u12\\x4\\", kMB);
    hostile(escapes);
}

TEST_CASE("python UTF-8 identifiers stay whole") {
    CHECK(golden(py(), "\xC3\xA9t\xC3\xA9 = 1") == "number:1");
    CHECK(golden(py(), "print(\xC3\xA9t\xC3\xA9)") == "builtin:print");
    CHECK(golden(py(), "def \xC3\xA9" "f(): None\xC3\xA9") == "keyword:def function:\xC3\xA9" "f");
    CHECK(golden(py(), "f\"{\xC3\xA9t\xC3\xA9}\xC3\xA9\"") == "string:f\" string:\xC3\xA9\"");
    checkSpanEdges(py(), "\xC3\xA9t\xC3\xA9 = f\"\xE2\x82\xAC{x}\\x41\xE2\x82\xAC\" '''\xF0\x9F\x98\x80''' # \xF0\x9F\x98\x80");
}
