#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "widgetbox/strings.hpp"

namespace {

using wb::PluralForm;
using wb::StringId;
using wb::Strings;

constexpr PluralForm kForms[] = {PluralForm::Zero, PluralForm::One,  PluralForm::Two,
                                 PluralForm::Few,  PluralForm::Many, PluralForm::Other};
constexpr std::string_view kFormNames[] = {"zero", "one", "two", "few", "many", "other"};

// The form `language` uses for each count, seen through the public class: each form's text is its
// own name.
std::string forms(std::string_view language, std::initializer_list<std::uint64_t> counts) {
    Strings s;
    s.setLanguage(language);
    for (std::size_t i = 0; i < 6; ++i)
        CHECK_FALSE(s.set(StringId::FindResults, kForms[i], std::string(kFormNames[i])));
    std::string out;
    for (const std::uint64_t n : counts) out += (out.empty() ? "" : " ") + s.plural(StringId::FindResults, n, {});
    return out;
}

bool isKeyByte(char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.'; }

// Every id but these, in order: what is still English after they were set.
std::vector<StringId> allBut(const std::vector<StringId>& set) {
    std::vector<StringId> out;
    for (const StringId id : Strings::all())
        if (std::ranges::find(set, id) == set.end()) out.push_back(id);
    return out;
}

}  // namespace

TEST_CASE("strings: every string has a unique key, English and valid placeholders") {
    CHECK(Strings::all().size() == static_cast<std::size_t>(StringId::Count));
    std::set<std::string_view> keys;
    for (const StringId id : Strings::all()) {
        const std::string_view key = Strings::key(id);
        CAPTURE(key);
        CHECK_FALSE(key.empty());
        for (const char c : key) CHECK(isKeyByte(c));
        CHECK(keys.insert(key).second);
        CHECK(key != "language");
        const std::string_view last = key.substr(key.rfind('.') + 1);
        for (const std::string_view form : kFormNames) CHECK(last != form);
        CHECK(Strings::find(key) == id);
        CHECK_FALSE(Strings::note(id).empty());
        CHECK(Strings::note(id).find('\n') == std::string_view::npos);
        CHECK_FALSE(Strings::english(id).empty());

        // The English passes the check that a translation has to pass.
        Strings s;
        CHECK(s.get(id) == Strings::english(id));
        CHECK_FALSE(s.set(id, std::string(Strings::english(id))));
        CHECK_FALSE(s.set(id, Strings().get(id, PluralForm::One)));
    }
    CHECK_FALSE(Strings::find("edit"));
    CHECK_FALSE(Strings::find(""));
    CHECK_FALSE(Strings::find("find.results.one"));
}

TEST_CASE("strings: a new Strings is English and set replaces one text") {
    Strings s;
    CHECK(s.language() == "en");
    CHECK(s.get(StringId::EditSelectAll) == "Select All");
    CHECK(s.missing().size() == Strings::all().size());

    CHECK_FALSE(s.set(StringId::EditSelectAll, "Tout s\u00e9lectionner"));
    CHECK_FALSE(s.set(StringId::EditCut, "Cut"));  // the English text counts as set
    CHECK(s.get(StringId::EditSelectAll) == "Tout s\u00e9lectionner");
    CHECK(s.get(StringId::EditCopy) == "Copy");
    CHECK(s.missing() == allBut({StringId::EditSelectAll, StringId::EditCut}));

    const Strings copy = s;
    CHECK_FALSE(s.set(StringId::EditSelectAll, ""));  // empty is allowed
    CHECK(s.get(StringId::EditSelectAll).empty());
    CHECK(copy.get(StringId::EditSelectAll) == "Tout s\u00e9lectionner");
}

TEST_CASE("strings: set refuses an unknown placeholder") {
    Strings s;
    CHECK_FALSE(s.set(StringId::FindResults, "{count} hits"));
    const std::optional<std::string> error = s.set(StringId::FindResults, "{number} hits");
    REQUIRE(error);
    CHECK(error->find("{number}") != std::string::npos);
    CHECK(error->find("{count}") != std::string::npos);  // what it could have been
    CHECK(s.get(StringId::FindResults) == "{count} hits");
    CHECK(s.set(StringId::EditCut, "Cut {count}"));  // this text takes none
    CHECK(s.get(StringId::EditCut) == "Cut");

    // A brace on its own.
    for (const char* bad : {"{", "}", "{count", "count}", "{}", "{{count}", "{count}}", "{ count }", "{co{unt}"}) {
        CAPTURE(bad);
        CHECK(s.set(StringId::FindResults, bad));
    }
    // Left out, or used twice.
    CHECK_FALSE(s.set(StringId::FindResults, "hits"));
    CHECK_FALSE(s.set(StringId::FindResults, "{count} hits, {count}"));
    CHECK_FALSE(s.set(StringId::FindResults, "{{{count}}}"));
}

TEST_CASE("strings: only a counted text has forms") {
    Strings s;
    const std::optional<std::string> error = s.set(StringId::EditCut, PluralForm::One, "Cut");
    REQUIRE(error);
    CHECK(error->find("edit.cut") != std::string::npos);
    CHECK(s.set(StringId::EditCut, PluralForm::Other, "Cut"));
    CHECK(s.missing().size() == Strings::all().size());
    CHECK(s.get(StringId::EditCut, PluralForm::Few) == "Cut");  // reading one is harmless
}

TEST_CASE("strings: a value that is not an id is harmless") {
    Strings s;
    CHECK(s.set(StringId::Count, "x"));
    CHECK(s.set(StringId::Count, PluralForm::One, "x"));
    CHECK(s.get(StringId::Count).empty());
    CHECK(s.plural(StringId::Count, 1, {}).empty());
    CHECK(Strings::key(StringId::Count).empty());
    CHECK(s.missing().size() == Strings::all().size());
}

TEST_CASE("strings: format fills placeholders once") {
    Strings s;
    CHECK_FALSE(s.set(StringId::FindResults, "{{{count}}} {{count}} {count}"));
    CHECK(s.format(StringId::FindResults, {{"count", "{count}{{"}}) == "{{count}{{} {count} {count}{{");
    CHECK(s.format(StringId::FindResults, {{"other", "x"}}) == "{{count}} {count} {count}");  // not given
    CHECK(s.format(StringId::EditCut, {}) == "Cut");
}

TEST_CASE("strings: braces of a text without placeholders are ready to show") {
    Strings s;
    CHECK_FALSE(s.set(StringId::EditCut, "A {{x}} B {{{{"));
    CHECK(s.get(StringId::EditCut) == "A {x} B {{");
    CHECK(s.format(StringId::EditCut, {}) == "A {x} B {{");  // not undoubled again
    CHECK(s.format(StringId::EditCut, {{"x", "y"}}) == "A {x} B {{");
    CHECK(s.plural(StringId::EditCut, 1, {{"x", "y"}}) == "A {x} B {{");
    CHECK(s.set(StringId::EditCut, "A {x} B"));  // a lone brace is still refused
    CHECK(s.get(StringId::EditCut) == "A {x} B {{");

    // With placeholders the text stays raw until it is filled in.
    CHECK_FALSE(s.set(StringId::FindResults, "{{{count}}}"));
    CHECK(s.get(StringId::FindResults) == "{{{count}}}");
    CHECK(s.plural(StringId::FindResults, 2, {}) == "{2}");
}

TEST_CASE("strings: a counted text is missing while a count would show English") {
    const auto missing = [](const Strings& s) {
        for (const StringId id : s.missing())
            if (id == StringId::FindResults) return true;
        return false;
    };
    const auto set = [](Strings& s, PluralForm form) { CHECK_FALSE(s.set(StringId::FindResults, form, "x")); };

    Strings polish;
    polish.setLanguage("pl");
    set(polish, PluralForm::One);
    CHECK(polish.plural(StringId::FindResults, 5, {}) == "5 results");
    CHECK(missing(polish));
    set(polish, PluralForm::Few);
    CHECK(missing(polish));
    set(polish, PluralForm::Many);
    CHECK_FALSE(missing(polish));  // whole numbers never use Other

    Strings other;
    other.setLanguage("pl");
    set(other, PluralForm::Other);
    CHECK_FALSE(missing(other));  // Other stands in for every form

    // Spanish uses Many from a million, Breton too.
    Strings spanish;
    spanish.setLanguage("es");
    set(spanish, PluralForm::One);
    set(spanish, PluralForm::Many);
    CHECK(missing(spanish));
    Strings breton;
    breton.setLanguage("br");
    for (const PluralForm form : {PluralForm::One, PluralForm::Two, PluralForm::Few}) set(breton, form);
    CHECK(missing(breton));

    // The app's own rule is tried out in the same way.
    Strings own;
    own.setPluralRule([](std::uint64_t n) { return n == 7 ? PluralForm::Few : PluralForm::One; });
    set(own, PluralForm::One);
    CHECK(missing(own));
    set(own, PluralForm::Few);
    CHECK_FALSE(missing(own));
    own.setPluralRule([](std::uint64_t) { return static_cast<PluralForm>(200); });  // shown as Other
    CHECK(missing(own));
}

TEST_CASE("strings: a count picks its form") {
    Strings s;
    CHECK(s.plural(StringId::FindResults, 0, {}) == "0 results");
    CHECK(s.plural(StringId::FindResults, 1, {}) == "1 result");
    CHECK(s.plural(StringId::FindResults, 18446744073709551615u, {}) == "18446744073709551615 results");
    CHECK(s.plural(StringId::FindResults, 1000, {{"count", "1000+"}}) == "1000+ results");

    // English shown in another language still follows the English rule.
    s.setLanguage("fr");
    CHECK(s.plural(StringId::FindResults, 0, {}) == "0 results");

    // A form that was not set falls back to Other, never to an English One.
    CHECK_FALSE(s.set(StringId::FindResults, "{count} r\u00e9sultats"));
    CHECK(s.get(StringId::FindResults, PluralForm::One) == "{count} r\u00e9sultats");
    CHECK(s.plural(StringId::FindResults, 1, {}) == "1 r\u00e9sultats");
    CHECK_FALSE(s.set(StringId::FindResults, PluralForm::One, "{count} r\u00e9sultat"));
    CHECK(s.plural(StringId::FindResults, 0, {}) == "0 r\u00e9sultat");
    CHECK(s.plural(StringId::FindResults, 2, {}) == "2 r\u00e9sultats");
    CHECK(s.get(StringId::FindResults) == "{count} r\u00e9sultats");
}

TEST_CASE("strings: the max length of a field has both forms") {
    Strings s;
    CHECK(s.plural(StringId::AccessMaxLength, 1, {}) == "At most 1 character");
    CHECK(s.plural(StringId::AccessMaxLength, 12, {}) == "At most 12 characters");
}

TEST_CASE("strings: the app's plural rule") {
    Strings s;
    CHECK_FALSE(s.set(StringId::FindResults, PluralForm::Two, "a pair"));
    s.setPluralRule([](std::uint64_t n) { return n == 2 ? PluralForm::Two : PluralForm::Other; });
    CHECK(s.plural(StringId::FindResults, 2, {}) == "a pair");
    s.setPluralRule({});
    CHECK(s.plural(StringId::FindResults, 2, {}) == "2 results");
    s.setPluralRule([](std::uint64_t) { return PluralForm::Two; });
    s.setLanguage("de");
    CHECK(s.plural(StringId::FindResults, 2, {}) == "2 results");
}

TEST_CASE("strings: plural rules follow CLDR") {
    CHECK(forms("en", {0, 1, 2, 1000000}) == "other one other other");
    CHECK(forms("ja", {0, 1, 2}) == "other other other");
    CHECK(forms("hi", {0, 1, 2}) == "one one other");
    CHECK(forms("es", {0, 1, 2, 1000000, 1000001}) == "other one other many other");
    CHECK(forms("fr", {0, 1, 2, 1000000}) == "one one other many");
    CHECK(forms("ksh", {0, 1, 2}) == "zero one other");
    CHECK(forms("he", {0, 1, 2, 3}) == "other one two other");
    CHECK(forms("ar", {0, 1, 2, 3, 10, 11, 99, 100, 102, 103, 111}) ==
          "zero one two few few many many other other few many");
    CHECK(forms("br", {0, 1, 2, 3, 9, 11, 21, 71, 92, 1000000}) == "other one two few few other one other other many");
    CHECK(forms("kw", {0, 1, 2, 3, 21, 22, 1000, 21000, 40000, 100000, 1000000}) ==
          "zero one two few many two two other two two other");
    CHECK(forms("cs", {0, 1, 2, 4, 5, 22}) == "other one few few other other");
    CHECK(forms("ru", {0, 1, 2, 5, 11, 12, 21, 22, 111}) == "many one few many many many one few many");
    CHECK(forms("fil", {0, 1, 4, 6, 9, 10, 14}) == "one one other other other one other");
    CHECK(forms("gd", {0, 1, 2, 3, 11, 12, 19, 20}) == "other one two few one two few other");
    CHECK(forms("is", {0, 1, 11, 21, 111}) == "other one other one other");
    CHECK(forms("ga", {0, 1, 2, 3, 6, 7, 10, 11}) == "other one two few few many many other");
    CHECK(forms("lv", {0, 1, 2, 10, 11, 21, 111}) == "zero one other zero zero one zero");
    CHECK(forms("lt", {0, 1, 2, 10, 11, 21, 22}) == "other one few other other one few");
    CHECK(forms("mt", {0, 1, 2, 3, 11, 20, 103}) == "few one two few many other few");
    CHECK(forms("gv", {0, 1, 2, 3, 20, 30, 100}) == "few one two other few other few");
    CHECK(forms("pl", {0, 1, 2, 5, 12, 21, 22}) == "many one few many many many few");
    CHECK(forms("ro", {0, 1, 2, 19, 20, 100, 101}) == "few one few few other other few");
    CHECK(forms("sgs", {0, 1, 2, 3, 11, 21, 22}) == "other one two few other one few");
    CHECK(forms("sr", {0, 1, 2, 5, 11, 12, 21, 22}) == "other one few other other other one few");
    CHECK(forms("sl", {0, 1, 2, 3, 5, 101, 102}) == "other one two few other one two");
    CHECK(forms("shi", {0, 1, 2, 10, 11}) == "one one few few other");
    CHECK(forms("tzm", {0, 1, 2, 10, 11, 99, 100}) == "one one other other one one other");
    CHECK(forms("cy", {0, 1, 2, 3, 4, 6}) == "zero one two few other many");
}

TEST_CASE("strings: a language tag in any spelling") {
    for (const char* tag : {"pt", "PT", "pt-BR", "pt_BR", "pt_BR.UTF-8"}) {
        CAPTURE(tag);
        CHECK(forms(tag, {0, 1, 2}) == "one one other");
    }
    CHECK(forms("pt-PT", {0, 1, 2}) == "other one other");  // Portugal has its own rule
    CHECK(forms("PL", {5}) == "many");
    CHECK(forms("pl_PL@euro", {5}) == "many");
    CHECK(forms("sr-Latn-RS", {2}) == "few");
    CHECK(forms("iw", {2}) == "two");
    for (const char* unknown : {"", "-", "x", "tlh", "plx", "C", "zz-ZZ", "\xff"}) {
        CAPTURE(unknown);
        CHECK(forms(unknown, {0, 1, 2}) == "other one other");
    }
    Strings s;
    s.setLanguage("pt_BR");
    CHECK(s.language() == "pt_BR");
}
