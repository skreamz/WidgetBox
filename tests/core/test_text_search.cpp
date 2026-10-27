#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#include "widgetbox/text_document.hpp"
#include "widgetbox/text_search.hpp"

namespace {

using wb::LineMatch;
using wb::SearchOptions;
using wb::SearchPattern;
using wb::TextDocument;
using wb::TextPosition;
using wb::TextRange;

SearchOptions regexOptions(bool caseSensitive = false) {
    SearchOptions o;
    o.regex = true;
    o.caseSensitive = caseSensitive;
    return o;
}

// The text of the first match of `pattern` in `line`, or "<none>".
std::string firstMatch(const SearchPattern& p, std::string_view line, std::size_t from = 0) {
    const auto m = p.find(line, from);
    if (!m) return "<none>";
    return std::string(line.substr(m->begin, m->end - m->begin));
}

std::string regexMatch(std::string_view pattern, std::string_view line, bool caseSensitive = false) {
    const SearchPattern p(pattern, regexOptions(caseSensitive));
    REQUIRE_MESSAGE(p.valid(), p.error());
    return firstMatch(p, line);
}

std::vector<std::size_t> allBegins(const SearchPattern& p, std::string_view line) {
    std::vector<std::size_t> out;
    std::size_t from = 0;
    while (const auto m = p.find(line, from)) {
        out.push_back(m->begin);
        from = m->end;
    }
    return out;
}

std::string group(std::string_view line, const LineMatch& m, std::size_t k) {
    if (!(m.groupMask & (1u << k))) return "<unset>";
    return std::string(line.substr(m.groups[k].first, m.groups[k].second - m.groups[k].first));
}

} // namespace

TEST_CASE("literal search is case-insensitive by ASCII folding unless asked") {
    const SearchPattern p("Foo", {});
    REQUIRE(p.valid());
    CHECK_FALSE(p.empty());
    const auto m = p.find("a FOO b", 0);
    REQUIRE(m);
    CHECK(m->begin == 2);
    CHECK(m->end == 5);
    CHECK(m->groups[0] == std::pair<std::size_t, std::size_t>{2, 5});
    CHECK(m->groupMask == 1);

    SearchOptions cs;
    cs.caseSensitive = true;
    CHECK_FALSE(SearchPattern("Foo", cs).find("a FOO b", 0));
    CHECK(firstMatch(SearchPattern("Foo", cs), "FOO Foo") == "Foo");

    // Non-ASCII matches exactly: E-acute does not find e-acute.
    CHECK_FALSE(SearchPattern("\xC3\x89", {}).find("caf\xC3\xA9", 0));
    CHECK(firstMatch(SearchPattern("\xC3\xA9", {}), "caf\xC3\xA9") == "\xC3\xA9");
    // A needle that is not valid UTF-8 never matches part of a character.
    CHECK_FALSE(SearchPattern("\xC3", {}).find("\xC3\xA9", 0));
    CHECK_FALSE(SearchPattern("\xA9", {}).find("\xC3\xA9", 0));
    TextDocument eacute("\xC3\xA9 x");
    CHECK(wb::findAll(eacute, SearchPattern("\xC3", {})).matches.empty());
    // Its bad bytes become U+FFFD, as the document's do.
    TextDocument bad("a\xC3" "b");
    CHECK(wb::findAll(bad, SearchPattern("\xC3" "b", {})).matches ==
          std::vector<TextRange>{{{0, 1}, {0, 5}}});

    // Regex metacharacters are plain text in literal mode, and expand returns the text as is.
    const SearchPattern lit("a.(b)$1", {});
    CHECK(firstMatch(lit, "xa.(b)$1y") == "a.(b)$1");
    CHECK_FALSE(lit.find("xaz(b)$1y", 0));
    CHECK(lit.expand("$1 $$", "", *lit.find("a.(b)$1", 0)) == "$1 $$");

    // A search from an offset skips earlier matches.
    CHECK(SearchPattern("ab", {}).find("ab ab", 1)->begin == 3);
}

TEST_CASE("whole word matches only at word boundaries") {
    SearchOptions o;
    o.wholeWord = true;
    const SearchPattern p("foo", o);
    CHECK(allBegins(p, "foo food _foo foo.") == std::vector<std::size_t>{0, 14});
    CHECK(allBegins(p, "xfoo foox") == std::vector<std::size_t>{});
    CHECK(allBegins(p, "foobar") == std::vector<std::size_t>{});
    // A multi-byte letter is a word character.
    CHECK(allBegins(p, "\xC3\xA9" "foo foo") == std::vector<std::size_t>{6});

    // An edge is only refused inside a word: needles may start or end with punctuation.
    CHECK(allBegins(SearchPattern("-foo", o), "a -foo b") == std::vector<std::size_t>{2});
    CHECK(allBegins(SearchPattern("foo.", o), "foo. bar") == std::vector<std::size_t>{0});
    CHECK(allBegins(SearchPattern("(x)", o), "f (x) g") == std::vector<std::size_t>{2});
    CHECK(allBegins(SearchPattern("-foo", o), "a -food") == std::vector<std::size_t>{});

    // Whole word applies to regex matches as well.
    SearchOptions r = regexOptions();
    r.wholeWord = true;
    CHECK(allBegins(SearchPattern("fo+", r), "fo foo food") == std::vector<std::size_t>{0, 3});
}

TEST_CASE("regex classes, anchors, groups and alternation") {
    {
        const std::string line = "  name = 1";
        const SearchPattern p("^\\s*(\\w+)\\s*=", regexOptions());
        REQUIRE(p.valid());
        const auto m = p.find(line, 0);
        REQUIRE(m);
        CHECK(m->begin == 0);
        CHECK(m->end == 8);
        CHECK(group(line, *m, 1) == "name");
        CHECK(m->groupMask == 0b11);
        // `^` does not match after the start, even when the search starts later.
        CHECK_FALSE(p.find(line, 1));
    }
    // Leftmost-first alternation: the first alternative that matches wins, not the longest.
    CHECK(regexMatch("a|bc", "xbca") == "bc");
    CHECK(regexMatch("a|ab", "ab") == "a");
    CHECK(regexMatch("ab|a", "ab") == "ab");
    CHECK(regexMatch("[^0-9]+", "123abc456") == "abc");
    CHECK(regexMatch("[a-c-]+", "x-ab-cd") == "-ab-c");
    CHECK(regexMatch("[]x]+", "a]x]b") == "]x]");
    CHECK(regexMatch("[\\d\\s]+", "ab1 2\tc") == "1 2\t");
    CHECK(regexMatch("\\D+", "12ab3") == "ab");
    CHECK(regexMatch("\\W+", "ab, cd") == ", ");
    CHECK(regexMatch("\\S+", "  ab ") == "ab");
    CHECK(regexMatch("\\bfoo\\b", "food foo") == "foo");
    CHECK(SearchPattern("\\bfoo\\b", regexOptions()).find("food foo", 0)->begin == 5);
    CHECK(regexMatch("\\Boo\\B", "oo foox") == "oo");
    CHECK(SearchPattern("\\Boo\\B", regexOptions()).find("oo foox", 0)->begin == 4);
    CHECK(regexMatch("b$", "abab") == "b");
    CHECK(SearchPattern("b$", regexOptions()).find("abab", 0)->begin == 3);
    // `.` matches one whole code point, never part of a UTF-8 sequence.
    CHECK(regexMatch("a.b", "a\xC3\xA9" "b") == "a\xC3\xA9" "b");
    CHECK(regexMatch("a.b", "a\xF0\x9F\x98\x80" "b") == "a\xF0\x9F\x98\x80" "b");
    CHECK(regexMatch("a..b", "a\xC3\xA9" "b") == "<none>");
    CHECK(regexMatch("[^x]", "\xC3\xA9") == "\xC3\xA9");
    // Invalid UTF-8 in a raw line: each bad byte is one code point (U+FFFD).
    CHECK(regexMatch("[^a]", "aa\x82") == "\x82");
    CHECK(regexMatch("b.c", "b\xE2\x82" "c") == "<none>");
    CHECK(regexMatch("b..c", "b\xE2\x82" "c") == "b\xE2\x82" "c");
    // A search from inside a sequence starts at the next code point.
    CHECK(SearchPattern(".", regexOptions()).find("\xC3\xA9x", 1)->begin == 2);
    CHECK(regexMatch("[\\u{E0}-\\u{FF}]+", "ab\xC3\xA9\xC3\xA8z") == "\xC3\xA9\xC3\xA8");
    CHECK(regexMatch("\\x41", "zA") == "A");
    CHECK(regexMatch("\\x41", "za") == "a");
    CHECK(regexMatch("\\x41", "za", true) == "<none>");
    CHECK(regexMatch("\\u{1F600}", "x\xF0\x9F\x98\x80y") == "\xF0\x9F\x98\x80");
    CHECK(regexMatch("\\t\\.\\\\\\$\\{", "a\t.\\${") == "\t.\\${");
    CHECK(regexMatch("a{", "a{b") == "a{");
    CHECK(regexMatch("(?:ab)+", "xababc") == "abab");
    // Groups past 9 do not capture; group 1 is still the first.
    {
        const std::string line = "abcdefghijk";
        const SearchPattern p("(a)(b)(c)(d)(e)(f)(g)(h)(i)(j)(k)", regexOptions());
        REQUIRE(p.valid());
        const auto m = p.find(line, 0);
        REQUIRE(m);
        CHECK(m->end == 11);
        CHECK(group(line, *m, 1) == "a");
        CHECK(group(line, *m, 9) == "i");
        CHECK(m->groupMask == 0x3FF);
    }
    // A group in an alternative that was not taken does not take part.
    {
        const std::string line = "b";
        const auto m = SearchPattern("(a)|(b)", regexOptions()).find(line, 0);
        REQUIRE(m);
        CHECK(group(line, *m, 1) == "<unset>");
        CHECK(group(line, *m, 2) == "b");
    }
}

TEST_CASE("lazy and counted repeats") {
    CHECK(regexMatch("a+?", "aaa") == "a");
    CHECK(regexMatch("a*?b", "aab") == "aab");
    CHECK(regexMatch("a??b", "ab") == "ab");
    CHECK(regexMatch("a{2,3}", "aaaa") == "aaa");
    CHECK(regexMatch("a{2,3}?", "aaaa") == "aa");
    CHECK(regexMatch("a{2}", "a aa") == "aa");
    CHECK(regexMatch("a{2,}", "aaaaa") == "aaaaa");
    CHECK(regexMatch("a{4}", "aaa") == "<none>");
    CHECK(regexMatch("x{0}y", "xy") == "y");
    {
        const std::string line = "xababab";
        const auto m = SearchPattern("(ab){2}", regexOptions()).find(line, 0);
        REQUIRE(m);
        CHECK(m->begin == 1);
        CHECK(m->end == 5);
        CHECK(group(line, *m, 1) == "ab");
        CHECK(m->groups[1].first == 3);
    }
    CHECK(regexMatch("<.+?>", "<a><b>") == "<a>");
    CHECK(regexMatch("<.+>", "<a><b>") == "<a><b>");
}

TEST_CASE("expand inserts groups and dollars") {
    const std::string line = "mail joe@host now";
    const SearchPattern p("(\\w+)@(\\w+)", regexOptions());
    const auto m = p.find(line, 0);
    REQUIRE(m);
    CHECK(p.expand("$2 at $1 $$ $&", line, *m) == "host at joe $ joe@host");
    CHECK(p.expand("$0|$3|$x|$", line, *m) == "joe@host||$x|$");
}

TEST_CASE("empty matches are skipped") {
    CHECK_FALSE(SearchPattern("^", regexOptions()).find("bbb", 0));
    CHECK_FALSE(SearchPattern("$", regexOptions()).find("bbb", 0));
    CHECK_FALSE(SearchPattern("a*", regexOptions()).find("bbb", 0));
    CHECK_FALSE(SearchPattern("\\b", regexOptions()).find("b b", 0));
    const auto m = SearchPattern("a*", regexOptions()).find("baa", 0);
    REQUIRE(m);
    CHECK(m->begin == 1);
    CHECK(m->end == 3);
    // At one start a lower-priority non-empty match is taken over an empty one.
    CHECK(regexMatch("a*?", "aaa") == "a");
    CHECK(regexMatch("|b", "b") == "b");

    TextDocument doc("bbb\n\nab");
    const auto all = wb::findAll(doc, SearchPattern("a*", regexOptions()));
    CHECK(all.complete);
    REQUIRE(all.matches.size() == 1);
    CHECK(all.matches[0] == TextRange{{2, 0}, {2, 1}});
}

TEST_CASE("an empty pattern is valid, empty() and finds nothing") {
    for (const bool regex : {false, true}) {
        SearchOptions o;
        o.regex = regex;
        const SearchPattern p("", o);
        CHECK(p.valid());
        CHECK(p.empty());
        CHECK_FALSE(p.find("abc", 0));
        TextDocument doc("abc\ndef");
        const auto all = wb::findAll(doc, p);
        CHECK(all.matches.empty());
        CHECK(all.complete);
        CHECK_FALSE(wb::findNext(doc, p, {0, 0}));
    }
    const SearchPattern none;
    CHECK(none.valid());
    CHECK(none.empty());
    CHECK_FALSE(none.find("abc", 0));
}

TEST_CASE("case-insensitive regex folds ASCII only") {
    CHECK(regexMatch("(?:\xC3\xA9)", "\xC3\x89") == "<none>");
    CHECK(regexMatch("(?:\xC3\xA9)", "\xC3\xA9") == "\xC3\xA9");
    CHECK(regexMatch("[a-c]", "B") == "B");
    CHECK(regexMatch("[a-c]", "B", true) == "<none>");
    CHECK(regexMatch("[^a-c]", "B") == "<none>");
    CHECK(regexMatch("HeLLo", "say hello") == "hello");
    CHECK(regexMatch("[\xC3\xA0-\xC3\xBF]", "\xC3\x89") == "<none>");
}

TEST_CASE("invalid patterns report where") {
    auto errorOf = [](std::string_view pattern) {
        const SearchPattern p(pattern, regexOptions());
        CHECK_FALSE(p.valid());
        CHECK_FALSE(p.find("anything (ab [ab a\\ q", 0));
        return p.error();
    };
    CHECK(errorOf("(ab").starts_with("Unbalanced parenthesis"));
    CHECK(errorOf("(ab") == "Unbalanced parenthesis at 0");
    CHECK(errorOf("ab)") == "Unbalanced parenthesis at 2");
    CHECK(errorOf("[ab").starts_with("Unterminated character class"));
    CHECK(errorOf("*a") == "Nothing to repeat at 0");
    CHECK(errorOf("a|+") == "Nothing to repeat at 2");
    CHECK(errorOf("a\\").starts_with("Trailing backslash"));
    CHECK(errorOf("\\q").starts_with("Invalid escape"));
    CHECK(errorOf("\\x4").starts_with("Invalid escape"));
    CHECK(errorOf("\\u{110000}").starts_with("Invalid escape"));
    CHECK(errorOf("[z-a]").starts_with("Invalid range"));
    CHECK(errorOf("a{3,2}").starts_with("Invalid repeat"));

    // The same text is fine as a literal.
    const SearchPattern lit("(ab", {});
    CHECK(lit.valid());
    CHECK(lit.find("x(ab", 0));
    TextDocument doc("(ab");
    CHECK(wb::findAll(doc, SearchPattern("(ab", regexOptions())).matches.empty());
}

TEST_CASE("deep nesting and huge repeats are refused with a message") {
    const std::string deep = std::string(1000, '(') + "a" + std::string(1000, ')');
    const SearchPattern nested(deep, regexOptions());
    CHECK_FALSE(nested.valid());
    CHECK(nested.error().starts_with("Pattern nested too deeply"));

    // kMaxNesting groups are fine.
    const std::string ok = std::string(SearchPattern::kMaxNesting, '(') + "a" +
                           std::string(SearchPattern::kMaxNesting, ')');
    CHECK(SearchPattern(ok, regexOptions()).valid());

    // Stacked repeats nest as well.
    std::string stacked = "a";
    for (int i = 0; i < 200; ++i) stacked += "{1}";
    CHECK(SearchPattern(stacked, regexOptions()).error().starts_with("Pattern nested too deeply"));

    CHECK(SearchPattern("a{1001}", regexOptions()).error().starts_with("Repeat count too large"));
    CHECK(SearchPattern("a{1000}", regexOptions()).valid());
    CHECK(SearchPattern("a{1000}{1000}", regexOptions()).error().starts_with("Pattern too complex"));
    CHECK(SearchPattern("(?:a{1000}){5}", regexOptions()).error().starts_with("Pattern too complex"));
    CHECK(SearchPattern("a{99999999999999999999}", regexOptions()).error().starts_with("Repeat count too large"));
}

TEST_CASE("a catastrophic pattern runs in linear steps") {
    const std::string line(10000, 'a');
    for (const char* pattern : {"(a*)*b", "(a|a)*b", "(?:a?){30}a{30}b"}) {
        const SearchPattern p(pattern, regexOptions());
        REQUIRE_MESSAGE(p.valid(), p.error());
        std::uint64_t steps = 0;
        CHECK_FALSE(p.find(line, 0, &steps));
        CHECK(steps > 0);
        CHECK(steps <= 10001 * SearchPattern::kMaxProgram);
    }
    // Steps accumulate across calls.
    const SearchPattern p("(a*)*b", regexOptions());
    std::uint64_t first = 0;
    p.find(line, 0, &first);
    std::uint64_t twice = first;
    p.find(line, 0, &twice);
    CHECK(twice == 2 * first);
}

TEST_CASE("findAll walks lines in order and stops at the limit or the budget") {
    std::string text;
    for (int i = 0; i < 10000; ++i) text += "ab ab ab\n";
    TextDocument doc(text);
    const SearchPattern p("ab", {});

    const auto limited = wb::findAll(doc, p, {.limit = 100});
    CHECK(limited.matches.size() == 100);
    CHECK_FALSE(limited.complete);
    CHECK(limited.matches[0] == TextRange{{0, 0}, {0, 2}});
    CHECK(limited.matches[3] == TextRange{{1, 0}, {1, 2}});
    CHECK(limited.matches[99] == TextRange{{33, 0}, {33, 2}});

    const auto all = wb::findAll(doc, p);
    CHECK(all.matches.size() == 20000);
    CHECK_FALSE(all.complete);

    const auto range = wb::findAll(doc, SearchPattern("b", regexOptions()), {.firstLine = 5, .lastLine = 6});
    CHECK(range.complete);
    REQUIRE(range.matches.size() == 6);
    CHECK(range.matches.front() == TextRange{{5, 1}, {5, 2}});
    CHECK(range.matches.back() == TextRange{{6, 7}, {6, 8}});

    // Exactly `limit` matches is complete.
    TextDocument small("ab ab");
    CHECK(wb::findAll(small, p, {.limit = 2}).complete);

    // A search past its step budget stops incomplete. Literal search counts a step per byte.
    const std::string row(1000, 'a');
    std::string as;
    for (int i = 0; i < 210; ++i) as += row + "\n";
    TextDocument heavy(as);
    const auto budget = wb::findAll(heavy, SearchPattern("ab", {}), {.limit = SIZE_MAX, .budget = 200000});
    CHECK(budget.matches.empty());
    CHECK_FALSE(budget.complete);
    const auto under =
        wb::findAll(heavy, SearchPattern("ab", {}), {.lastLine = 180, .limit = SIZE_MAX, .budget = 200000});
    CHECK(under.matches.empty());
    CHECK(under.complete);
}

TEST_CASE("findAll reports the first line it did not finish and the steps it took") {
    // Literal search: one step per byte examined, so a 1000-byte line costs about 1000 steps.
    const std::string row(999, 'a');
    std::string text;
    for (int i = 0; i < 20; ++i) text += row + "b\n";
    TextDocument doc(text);
    const SearchPattern p("ab", {});
    const auto all = wb::findAll(doc, p, {.firstLine = 2, .lastLine = 5});
    CHECK(all.complete);
    CHECK(all.matches.size() == 4);
    CHECK(all.nextLine == 6);
    CHECK(all.steps >= 4 * 999);
    CHECK(all.steps <= 4 * 1001);
    // Clamped to the document: the end is the line count.
    CHECK(wb::findAll(doc, p, {.firstLine = 18}).nextLine == doc.lineCount());
    // Out of steps inside line 3 (lines 0-2 finished): their matches, and line 3 is next.
    const auto part = wb::findAll(doc, p, {.limit = SIZE_MAX, .budget = 3500});
    CHECK_FALSE(part.complete);
    CHECK(part.matches.size() == 3);
    CHECK(part.nextLine == 3);
    CHECK(part.nextColumn > 0);
    CHECK(part.nextColumn < 1000);
    CHECK(part.steps >= 3500);
    // At the limit: the line holding the next match is the one not finished, from that match.
    const auto limited = wb::findAll(doc, p, {.limit = 2});
    CHECK_FALSE(limited.complete);
    CHECK(limited.nextLine == 2);
    CHECK(limited.nextColumn == 998);
    // An empty pattern searches nothing and is complete.
    const auto none = wb::findAll(doc, SearchPattern(), {.firstLine = 3, .lastLine = 4});
    CHECK(none.complete);
    CHECK(none.nextLine == 5);
}

// Every match of p in doc, found by findAll calls of `budget` steps each, each continuing where the
// last one stopped.
std::vector<TextRange> chained(const TextDocument& doc, const SearchPattern& p, std::uint64_t budget,
                               std::size_t limit = SIZE_MAX, int* calls = nullptr) {
    std::vector<TextRange> out;
    std::size_t line = 0, column = 0;
    std::shared_ptr<const wb::SearchState> state;
    for (int i = 0; i < 1000000; ++i) {
        if (calls) ++*calls;
        const auto r = wb::findAll(doc, p,
                                   {.firstLine = line, .firstColumn = column, .limit = limit, .budget = budget,
                                    .resume = state.get()});
        out.insert(out.end(), r.matches.begin(), r.matches.end());
        if (r.complete) return out;
        REQUIRE(TextPosition{r.nextLine, r.nextColumn} >= TextPosition{line, column});
        line = r.nextLine;
        column = r.nextColumn;
        state = r.state;
    }
    FAIL("no progress");
    return out;
}

TEST_CASE("findAll continues inside a line from where it stopped") {
    std::mt19937 rng(0x2e18);
    const char* const patterns[] = {"ab",   "aab",       "abab",          "a*?b",       "[ab]{2,3}", "\\w+",
                                    "(a|b)*c", "\\bab\\b", "(?:a?){8}a{8}b", "b$",        "^a+",       "a.c"};
    for (int round = 0; round < 12; ++round) {
        std::string text;
        const int lines = 1 + static_cast<int>(rng() % 6);
        for (int l = 0; l < lines; ++l) {
            if (l) text += '\n';
            const int len = static_cast<int>(rng() % 200);
            for (int i = 0; i < len; ++i) text += "aabbc  -"[rng() % 8];
        }
        TextDocument doc(text);
        for (const char* pat : patterns) {
            for (const bool regex : {false, true}) {
                const SearchPattern p(pat, {.wholeWord = round % 3 == 0, .regex = regex});
                if (!p.valid()) continue;
                const auto all = wb::findAll(doc, p, {.limit = SIZE_MAX, .budget = UINT64_MAX}).matches;
                for (const std::uint64_t budget : {1u, 9u, 120u}) {
                    int calls = 0;
                    CHECK_MESSAGE(chained(doc, p, budget, SIZE_MAX, &calls) == all, pat, " budget ", budget);
                    CHECK(calls > 0);
                }
                // In limited pieces too.
                CHECK(chained(doc, p, UINT64_MAX, 3) == all);
                // Without the state, from nextColumn: nothing lost or found twice.
                for (const std::uint64_t budget : {9u, 120u}) {
                    const auto head = wb::findAll(doc, p, {.limit = SIZE_MAX, .budget = budget});
                    if (head.complete) continue;
                    auto both = head.matches;
                    const auto tail = wb::findAll(doc, p,
                                                  {.firstLine = head.nextLine, .firstColumn = head.nextColumn,
                                                   .limit = SIZE_MAX, .budget = UINT64_MAX});
                    both.insert(both.end(), tail.matches.begin(), tail.matches.end());
                    CHECK_MESSAGE(both == all, pat, " restart ", budget);
                }
            }
        }
    }
    // A megabyte line is searched in bounded pieces.
    TextDocument big(std::string(1000000, 'a') + "c");
    const SearchPattern heavy("(a|b)*c", regexOptions());
    int calls = 0;
    const auto found = chained(big, heavy, 2000000, SIZE_MAX, &calls);
    REQUIRE(found.size() == 1);
    CHECK(found[0] == TextRange{{0, 0}, {0, 1000001}});
    CHECK(calls > 2);
}

TEST_CASE("every line and every byte read costs a step") {
    // Lines shorter than the needle, and empty lines, are still charged.
    std::string text;
    for (int i = 0; i < 10000; ++i) text += "abc\n";
    TextDocument doc(text);
    const auto r = wb::findAll(doc, SearchPattern("abcd", {}), {.limit = SIZE_MAX, .budget = 4000});
    CHECK_FALSE(r.complete);
    CHECK(r.nextLine <= 1000);
    CHECK(r.nextLine >= 500);
    TextDocument empty(std::string(10000, '\n'));
    const auto e = wb::findAll(empty, SearchPattern("x", {}), {.limit = SIZE_MAX, .budget = 4000});
    CHECK_FALSE(e.complete);
    CHECK(e.nextLine <= 4000);
    // A regex skipping bytes that cannot start a match counts them.
    TextDocument wide(std::string(100000, 'q'));
    const auto w = wb::findAll(wide, SearchPattern("z+", regexOptions()), {.limit = SIZE_MAX, .budget = 1000});
    CHECK_FALSE(w.complete);
    CHECK(w.nextColumn <= 1001);
}

TEST_CASE("zero-width work counts against the step budget") {
    // Each position walks about two thousand assertions and splits before every path dies, while
    // hardly any thread consumes a code point: those instructions are steps too. On blanks `\b`
    // never holds, so neither pattern matches.
    const std::string line(20000, ' ');
    TextDocument doc(line);
    for (const char* pattern : {"(?:\\B?){1000}\\b.", "(?:$?){1000}\\b\\B."}) {
        const SearchPattern p(pattern, regexOptions());
        REQUIRE_MESSAGE(p.valid(), p.error());
        std::uint64_t steps = 0;
        CHECK_FALSE(p.find(std::string_view(line).substr(0, 100), 0, &steps));
        CHECK(steps >= 100 * 1000);
        CHECK(steps <= 101 * SearchPattern::kMaxProgram);

        const auto all = wb::findAll(doc, p, {.limit = wb::SearchPattern::kMaxMatches, .budget = 1000000});
        CHECK(all.matches.empty());
        CHECK_FALSE(all.complete);
        CHECK_FALSE(wb::findNext(doc, p, {0, 0}, true, true, 1000000));
        CHECK_FALSE(wb::findNext(doc, p, {0, 0}, false, true, 1000000));
    }
    // A thread-heavy regex stops at the budget as well, and a large enough budget completes.
    const SearchPattern heavy("(?:a?){30}a{30}b", regexOptions());
    TextDocument rows("aaaaaaaaaa\naaaaaaaaaa\naaaaaaaaaa");
    CHECK_FALSE(wb::findAll(rows, heavy, {.limit = wb::SearchPattern::kMaxMatches, .budget = 500}).complete);
    CHECK(wb::findAll(rows, heavy, {.limit = wb::SearchPattern::kMaxMatches, .budget = 1000000}).complete);
    // findNext finds within a sufficient budget.
    TextDocument ab("xx\nab");
    CHECK(wb::findNext(ab, SearchPattern("a.", regexOptions()), {0, 0}, true, true, 1000) ==
          TextRange{{1, 0}, {1, 2}});
}

TEST_CASE("findNext wraps around in both directions") {
    TextDocument doc("foo x\nbar foo\nbaz\nfoo");
    const SearchPattern p("foo", {});
    using wb::findNext;

    CHECK(findNext(doc, p, {0, 0}) == TextRange{{0, 0}, {0, 3}});
    CHECK(findNext(doc, p, {0, 1}) == TextRange{{1, 4}, {1, 7}});
    CHECK(findNext(doc, p, {1, 4}) == TextRange{{1, 4}, {1, 7}});
    CHECK(findNext(doc, p, {1, 5}) == TextRange{{3, 0}, {3, 3}});
    CHECK(findNext(doc, p, {3, 1}) == TextRange{{0, 0}, {0, 3}});
    CHECK_FALSE(findNext(doc, p, {3, 1}, true, false));

    CHECK(findNext(doc, p, {3, 3}, false) == TextRange{{3, 0}, {3, 3}});
    CHECK(findNext(doc, p, {3, 0}, false) == TextRange{{1, 4}, {1, 7}});
    CHECK(findNext(doc, p, {1, 4}, false) == TextRange{{0, 0}, {0, 3}});
    CHECK(findNext(doc, p, {0, 0}, false) == TextRange{{3, 0}, {3, 3}});
    CHECK_FALSE(findNext(doc, p, {0, 0}, false, false));

    // Two matches on one line, backward from its end takes the later one.
    TextDocument two("ab ab");
    CHECK(findNext(two, SearchPattern("ab", {}), {0, 5}, false) == TextRange{{0, 3}, {0, 5}});
    // With one match only, wrapping finds it again.
    TextDocument one("x ab");
    CHECK(findNext(one, SearchPattern("ab", {}), {0, 3}) == TextRange{{0, 2}, {0, 4}});
    CHECK(findNext(one, SearchPattern("ab", {}), {0, 2}, false) == TextRange{{0, 2}, {0, 4}});
    CHECK_FALSE(findNext(one, SearchPattern("zz", {}), {0, 2}));
}

TEST_CASE("documents have unique ids and a state is refused by another document at the same address") {
    TextDocument a("x"), b("x");
    CHECK(a.id() != 0);
    CHECK(a.id() != b.id());
    const SearchPattern p("[ab]+c", regexOptions());
    alignas(TextDocument) unsigned char storage[sizeof(TextDocument)];
    auto* first = new (storage) TextDocument(std::string(5000, 'a') + "c");
    const auto r = wb::findAll(*first, p, {.limit = SIZE_MAX, .budget = 100});
    REQUIRE_FALSE(r.complete);
    REQUIRE(r.state);
    const std::uint64_t firstId = first->id();
    first->~TextDocument();
    // A new document in the same storage, its revision starting over: the old state does not apply.
    auto* second = new (storage) TextDocument("x" + std::string(4999, 'a') + "c");
    CHECK(static_cast<void*>(second) == static_cast<void*>(first));
    CHECK(second->id() != firstId);
    const auto resumed = wb::findAll(*second, p,
                                     {.firstLine = r.nextLine, .firstColumn = r.nextColumn, .limit = SIZE_MAX,
                                      .budget = UINT64_MAX, .resume = r.state.get()});
    CHECK(resumed.matches == std::vector<TextRange>{{{0, 1}, {0, 5001}}});
    second->~TextDocument();
}

TEST_CASE("a state survives edits on other lines and is refused after an edit on its own line") {
    const SearchPattern p("[ab]+c", regexOptions());
    TextDocument doc("top\n" + std::string(100000, 'a') + "c");
    auto r = wb::findAll(doc, p, {.firstLine = 1, .limit = SIZE_MAX, .budget = 1000});
    REQUIRE_FALSE(r.complete);
    REQUIRE(r.nextColumn == 0);  // a run of a's: only the state makes progress
    // Lines added above it: the caller follows the line, and the state still continues it.
    doc.replace({{0, 0}, {0, 0}}, "new\n");
    std::size_t line = 2, calls = 0;
    std::shared_ptr<const wb::SearchState> state = r.state;
    std::vector<TextRange> found;
    while (true) {
        ++calls;
        // Each call hashes the line to accept the state (an edit came between): about 1600 steps
        // of a 100 000-byte line, so the budget leaves room for the scan.
        r = wb::findAll(doc, p, {.firstLine = line, .firstColumn = 0, .limit = SIZE_MAX, .budget = 5000,
                                 .resume = state.get()});
        found.insert(found.end(), r.matches.begin(), r.matches.end());
        if (r.complete) break;
        REQUIRE(calls < 2000);
        state = r.state;
        // An edit on another line between every call.
        doc.replace({{0, 0}, {0, 0}}, "z");
    }
    CHECK(found == std::vector<TextRange>{{{2, 0}, {2, 100001}}});
    // An edit on its own line: the state is refused (applied, it would report the match from 0).
    TextDocument own(std::string(5000, 'a') + "c");
    const auto part = wb::findAll(own, p, {.limit = SIZE_MAX, .budget = 100});
    REQUIRE(part.state);
    own.replace({{0, 0}, {0, 1}}, "x");
    const auto after = wb::findAll(own, p, {.firstColumn = part.nextColumn, .limit = SIZE_MAX, .budget = UINT64_MAX,
                                            .resume = part.state.get()});
    CHECK(after.matches == std::vector<TextRange>{{{0, 1}, {0, 5001}}});
}

TEST_CASE("a state carries its line's hash across slices and hashing is charged to steps") {
    // A megabyte of a's: "[ab]+c" never matches, so every slice runs out inside the line. A
    // budget of 10 is smaller than hashing the line: a slice that hashes it spends the hash and
    // scans one position; one that carries the hash spends about the budget.
    const SearchPattern p("[ab]+c", regexOptions());
    TextDocument doc("top\n" + std::string(std::size_t{1} << 20, 'a'));
    // Hashing the line: one step per 64 bytes, and one. One scan step's work past the budget.
    constexpr std::uint64_t kHash = (std::uint64_t{1} << 20) / 64 + 1;
    constexpr std::uint64_t kSlack = 4 * SearchPattern::kMaxProgram + 16;
    auto slice = [&](const wb::SearchResult& prev, std::uint64_t budget) {
        return wb::findAll(doc, p, {.firstLine = 1, .firstColumn = prev.nextColumn, .limit = SIZE_MAX,
                                    .budget = budget, .resume = prev.state.get()});
    };
    // The first slice hashes the line once, for the state it saves.
    auto r = wb::findAll(doc, p, {.firstLine = 1, .limit = SIZE_MAX, .budget = 10});
    REQUIRE_FALSE(r.complete);
    REQUIRE(r.state);
    CHECK(r.steps >= kHash);
    CHECK(r.steps <= kHash + kSlack);
    // Slices at the same revision carry the hash: none is charged.
    for (int k = 0; k < 5; ++k) {
        CAPTURE(k);
        r = slice(r, 10);
        REQUIRE_FALSE(r.complete);
        REQUIRE(r.state);
        CHECK(r.steps <= 10 + kSlack);
    }
    // After an edit elsewhere the line is hashed once, to accept the state, and the state saved
    // carries that hash.
    doc.replace({{0, 0}, {0, 0}}, "x");
    r = slice(r, 10);
    REQUIRE_FALSE(r.complete);
    REQUIRE(r.state);
    CHECK(r.steps >= kHash);
    CHECK(r.steps <= kHash + kSlack);
    r = slice(r, 10);
    CHECK(r.steps <= 10 + kSlack);
    // With a larger budget the hash is part of it: a slice that hashes stays within the budget.
    doc.replace({{0, 0}, {0, 0}}, "x");
    r = slice(r, 100000);
    CHECK(r.steps >= 100000);
    CHECK(r.steps <= 100000 + kSlack);
    TextDocument fresh(std::string(std::size_t{1} << 20, 'a'));
    const auto first = wb::findAll(fresh, p, {.limit = SIZE_MAX, .budget = 100000});
    REQUIRE(first.state);
    CHECK(first.steps >= 100000);
    CHECK(first.steps <= 100000 + kSlack);
}
