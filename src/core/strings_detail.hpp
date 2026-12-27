#pragma once
// Shared by strings.cpp, plural_rules.cpp and strings_file.cpp (not installed).
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>

#include "widgetbox/strings.hpp"

namespace wb::detail {

// Languages with the same CLDR rule for whole numbers. The rules are in plural_rules.cpp.
enum class PluralGroup : std::uint8_t {
    One,  // English; 0 because Strings starts with it
    NoForms,
    ZeroOrOne,
    OneMillion,
    ZeroOrOneMillion,
    ZeroOne,
    OneTwo,
    Arabic,
    Breton,
    Cornish,
    Czech,
    EastSlavic,
    Filipino,
    Gaelic,
    Icelandic,
    Irish,
    Latvian,
    Lithuanian,
    Maltese,
    Manx,
    Polish,
    Romanian,
    Samogitian,
    SerboCroatian,
    Slovenian,
    Tachelhit,
    Tamazight,
    Welsh,
};

// The group of a language tag ("pl", "pt-BR", "pl_PL.UTF-8", any case); One when it is unknown.
PluralGroup pluralGroupFor(std::string_view tag);
PluralForm pluralFormFor(PluralGroup group, std::uint64_t n);

// "zero", "one" and so on, as a key ends in a strings file.
std::string_view pluralFormName(PluralForm form);

// Strings::format and plural written into a string that the caller uses again, so a text that is made
// at every description allocates nothing once `out` has grown. Only for a text with placeholders. The
// count is given in `args`, under the text's own name for it.
struct StringsInto {
    static void format(std::string& out, const Strings& s, StringId id, std::initializer_list<StringArg> args);
    static void plural(std::string& out, const Strings& s, StringId id, std::uint64_t count,
                       std::initializer_list<StringArg> args);
};

// Whether the text has plural forms.
bool isCounted(StringId id);

// Text quoted in a message, cut when it is long: it can be most of a broken file.
std::string clip(std::string_view s);

}  // namespace wb::detail
