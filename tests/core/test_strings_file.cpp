#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "widgetbox/strings.hpp"

namespace {

using wb::PluralForm;
using wb::StringId;
using wb::Strings;

// The template with its texts put in force: "#key" loses its '#', "# note" stays.
std::string uncommented(const std::string& file) {
    std::string out;
    for (std::size_t i = 0; i < file.size(); ++i) {
        const bool lineStart = i == 0 || file[i - 1] == '\n';
        if (lineStart && file[i] == '#' && i + 1 < file.size() && file[i + 1] != ' ' && file[i + 1] != '\n') continue;
        out += file[i];
    }
    return out;
}

// The only diagnostic of a file with one line.
std::string problem(std::string_view line) {
    const wb::StringsParseResult r = wb::parseStrings(line);
    CAPTURE(std::string(line));
    REQUIRE(r.diagnostics.size() == 1);
    CHECK(r.diagnostics[0].line == 1);
    CHECK(r.strings.missing().size() == Strings::all().size());
    return r.diagnostics[0].message;
}

bool has(const std::string& text, std::string_view part) { return text.find(part) != std::string::npos; }

// Every id but these, in order: what is still English after they were set.
std::vector<StringId> allBut(const std::vector<StringId>& set) {
    std::vector<StringId> out;
    for (const StringId id : Strings::all())
        if (std::ranges::find(set, id) == set.end()) out.push_back(id);
    return out;
}

}  // namespace

TEST_CASE("strings file: round trip of the template") {
    const std::string file = wb::stringsTemplate();
    const wb::StringsParseResult asIs = wb::parseStrings(file);
    CHECK(asIs.diagnostics.empty());
    CHECK(asIs.strings.missing().size() == Strings::all().size());

    const wb::StringsParseResult full = wb::parseStrings(uncommented(file));
    for (const wb::StringsDiagnostic& d : full.diagnostics) MESSAGE(d.format());
    CHECK(full.diagnostics.empty());
    CHECK(full.strings.missing().empty());
    CHECK(full.strings.language() == "en");
    const Strings english;
    for (const StringId id : Strings::all()) {
        CHECK(full.strings.get(id) == Strings::english(id));
        CHECK(full.strings.get(id, PluralForm::One) == english.get(id, PluralForm::One));
        CHECK(has(file, "# " + std::string(Strings::note(id)) + "\n"));
    }
    CHECK(has(file, "\n#edit.select_all = \"Select All\"\n"));
    CHECK(has(file, "\n#find.results.one = \"{count} result\"\n#find.results.other = \"{count} results\"\n"));
}

TEST_CASE("strings file: texts, forms, escapes and comments") {
    const wb::StringsParseResult r = wb::parseStrings(
        "\xEF\xBB\xBF# a comment\r\n"
        "\r\n"
        "  \t# another, indented\r\n"
        "edit.cut=\"Wytnij\"\r\n"
        "\t edit.copy \t = \t \"a \\\"b\\\" \\\\ \\n \\u{1F600}\\u{e9}\" \t # after a text, \"quoted\"\r\n"
        "edit.paste = \"\"\r\n"
        "find.results.one = \"{count} wynik\"\r\n"
        "find.results.few = \"{count} wyniki\"\r\n"
        "find.results = \"{count} wynik\u00f3w\"\r\n"
        "language = \"pl\"");
    for (const wb::StringsDiagnostic& d : r.diagnostics) MESSAGE(d.format());
    CHECK(r.diagnostics.empty());
    CHECK(r.strings.language() == "pl");
    CHECK(r.strings.get(StringId::EditCut) == "Wytnij");
    CHECK(r.strings.get(StringId::EditCopy) == "a \"b\" \\ \n \U0001F600\u00e9");
    CHECK(r.strings.get(StringId::EditPaste).empty());
    CHECK(r.strings.missing() == allBut({StringId::EditCut, StringId::EditCopy, StringId::EditPaste,
                                           StringId::FindResults}));
    CHECK(r.strings.plural(StringId::FindResults, 1, {}) == "1 wynik");
    CHECK(r.strings.plural(StringId::FindResults, 22, {}) == "22 wyniki");
    CHECK(r.strings.plural(StringId::FindResults, 5, {}) == "5 wynik\u00f3w");
}

TEST_CASE("strings file: reports each bad line") {
    const wb::StringsParseResult r = wb::parseStrings(
        "edit.cut = \"Couper\"\n"               // 1
        "edit.cutt = \"x\"\n"                   // 2: unknown key
        "find.results = \"{nombre}\"\n"         // 3: unknown placeholder
        "edit.copy = \"Copier\n"                // 4: no closing quote
        "edit.copy = \"\\q\"\n"                 // 5: bad escape
        "edit.copy = \"\xC3\x28\"\n"            // 6: invalid UTF-8
        "edit.copy.one = \"Copier\"\n"          // 7: has no forms
        "edit.cut = \"D\u00e9couper\"\n"        // 8: twice, the last wins
        "edit.paste = \"Coller\"\n",            // 9
        "fr.strings");
    std::vector<int> lines;
    for (const wb::StringsDiagnostic& d : r.diagnostics) {
        lines.push_back(d.line);
        CHECK(d.file == "fr.strings");
    }
    REQUIRE(lines == std::vector{2, 3, 4, 5, 6, 7, 8});
    CHECK(r.diagnostics[0].format() == "fr.strings:2: error: unknown key 'edit.cutt'");
    CHECK(has(r.diagnostics[1].message, "{nombre}"));
    CHECK(has(r.diagnostics[2].message, "closing"));
    CHECK(has(r.diagnostics[3].message, "\\q"));
    CHECK(has(r.diagnostics[4].message, "UTF-8"));
    CHECK(has(r.diagnostics[5].message, "'edit.copy'"));
    CHECK(has(r.diagnostics[6].message, "line 1"));
    CHECK(r.strings.get(StringId::EditCut) == "D\u00e9couper");
    CHECK(r.strings.get(StringId::EditPaste) == "Coller");
    CHECK(r.strings.missing() == allBut({StringId::EditCut, StringId::EditPaste}));
    CHECK(wb::StringsDiagnostic{"a", 0, "b"}.format() == "a: error: b");
}

TEST_CASE("strings file: other mistakes in a line") {
    CHECK(has(problem("edit.cut"), "expected"));
    CHECK(has(problem("= \"x\""), "expected"));
    CHECK(has(problem("edit.cut = x"), "expected"));
    CHECK(has(problem("edit.cut ="), "expected"));
    CHECK(has(problem("edit.cut = \"x\" y"), "after"));
    CHECK(has(problem("Edit.Cut = \"x\""), "unknown key"));
    CHECK(has(problem("edit.cut.one.one = \"x\""), "unknown key"));
    CHECK(has(problem(".one = \"x\""), "unknown key"));
    CHECK(has(problem("language.one = \"x\""), "unknown key"));
    CHECK(has(problem("edit.cut = \"x\\"), "closing"));
    CHECK(has(problem("edit.cut = \"x\\\""), "closing"));
    for (const char* bad : {"\\u", "\\u{", "\\u{}", "\\u{g}", "\\u{0}", "\\u{D800}", "\\u{110000}",
                            "\\u{1234567890123}", "\\u00e9", "\\N"})
        CHECK(has(problem("edit.cut = \"" + std::string(bad) + "\""), "escape"));
}

TEST_CASE("strings file: braces in a text without placeholders") {
    const wb::StringsParseResult r = wb::parseStrings("edit.cut = \"A {{x}} B\"\nedit.copy = \"A {x} B\"\n");
    REQUIRE(r.diagnostics.size() == 1);
    CHECK(r.diagnostics[0].line == 2);
    CHECK(r.strings.get(StringId::EditCut) == "A {x} B");
    CHECK(r.strings.format(StringId::EditCut, {}) == "A {x} B");
}

TEST_CASE("strings file: what is in a comment does not matter") {
    using namespace std::string_view_literals;  // keeps the NULs
    const wb::StringsParseResult r = wb::parseStrings(
        "# \xFF \0\n"
        "edit.cut = \"a # b \\\" # c\" # \xFF \0 \"\n"
        "edit.copy = \"d\"# \xFF\n"sv);
    for (const wb::StringsDiagnostic& d : r.diagnostics) MESSAGE(d.format());
    CHECK(r.diagnostics.empty());
    CHECK(r.strings.get(StringId::EditCut) == "a # b \" # c");
    CHECK(r.strings.get(StringId::EditCopy) == "d");
    CHECK(has(problem("edit.cut = \"\xFF\" # c"), "UTF-8"));
    CHECK(has(problem("edit.cut = \"a # \xFF"), "UTF-8"));  // no closing quote, so no comment either
    CHECK(problem("edit.cut = \"a\" y # c") == "unexpected 'y' after the text");
}

TEST_CASE("strings file: the same form or language twice") {
    const wb::StringsParseResult r = wb::parseStrings(
        "language = \"fr\"\n"
        "find.results = \"a\"\n"
        "find.results.one = \"b\"\n"
        "find.results.other = \"c\"\n"
        "language = \"pl\"\n"
        "edit.cut = \"{bad}\"\n"
        "edit.cut = \"d\"\n");  // the first one was refused, so this is not a second one
    REQUIRE(r.diagnostics.size() == 3);
    CHECK(r.diagnostics[0].line == 4);
    CHECK(r.diagnostics[1].line == 5);
    CHECK(r.diagnostics[2].line == 6);
    CHECK(r.strings.language() == "pl");
    CHECK(r.strings.get(StringId::FindResults) == "c");
    CHECK(r.strings.get(StringId::EditCut) == "d");
}

TEST_CASE("strings file: hostile files are safe") {
    CHECK(wb::parseStrings("").diagnostics.empty());
    CHECK(wb::parseStrings("\xEF\xBB\xBF").diagnostics.empty());
    CHECK(has(problem(std::string_view("edit.cut = \"a\0b\"", 16)), "NUL"));
    CHECK(has(problem(std::string_view("\0\0\0", 3)), "NUL"));

    // Quadratic work over 10 MB would take hours.
    const std::string big(10'000'000, 'x');
    const std::string key = problem(big);
    CHECK(key.size() < 200);
    CHECK(problem(big + " = \"x\"").size() < 200);
    CHECK(problem("edit.cut = \"{" + big + "}\"").size() < 200);
    CHECK(problem("edit.cut = \"\\u{" + big + "}\"").size() < 200);
    CHECK(problem("edit.cut = \"" + big).size() < 200);
    CHECK(wb::parseStrings("edit.cut = \"" + big + "\"").strings.get(StringId::EditCut).size() == big.size());

    // The list of problems ends, and the good lines after it still load.
    std::string many;
    for (int i = 0; i < 1'000'000; ++i) many += "bad\n";
    const wb::StringsParseResult r = wb::parseStrings(many + "edit.cut = \"ok\"\n");
    REQUIRE(r.diagnostics.size() == 51);
    CHECK(r.diagnostics.back().line == 51);
    CHECK(has(r.diagnostics.back().message, "not listed"));
    CHECK(r.strings.get(StringId::EditCut) == "ok");

    const std::string file =
        "\xEF\xBB\xBF# \u00e9\r\nlanguage = \"pl\"\nedit.cut = \"\\u{1F600} \\\\ \\\" \U0001F600\" # x\n"
        "find.results.few = \"{{ {count} }}\"\n";
    for (std::size_t n = 0; n <= file.size(); ++n) {
        const wb::StringsParseResult prefix = wb::parseStrings(std::string_view(file).substr(0, n));
        CHECK(prefix.diagnostics.size() <= 1);
        if (n == file.size()) CHECK(prefix.diagnostics.empty());
        // Every line that ends before the cut has loaded; the line that is cut never loads in part.
        const auto complete = [&](std::string_view line) { return n >= file.find(line) + line.size(); };
        CAPTURE(n);
        const std::string& cut = prefix.strings.get(StringId::EditCut);
        CHECK(prefix.strings.language() == (complete("language = \"pl\"") ? "pl" : "en"));
        CHECK(cut == (complete("\\\" \U0001F600\"") ? "\U0001F600 \\ \" \U0001F600" : "Cut"));
        CHECK(prefix.strings.get(StringId::FindResults, PluralForm::Few) ==
              (complete("}}\"") ? "{{ {count} }}" : "{count} results"));
    }
}
