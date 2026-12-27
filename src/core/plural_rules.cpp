// The plural rules for whole numbers from Unicode's CLDR 48 (supplemental/plurals.xml). Only the
// parts about integers: a count here never has decimals.
#include <algorithm>
#include <array>
#include <cstddef>
#include <string>

#include "strings_detail.hpp"

namespace wb::detail {

namespace {

struct LanguageRule {
    std::string_view language;
    PluralGroup group;
};

using enum PluralGroup;

// Every language CLDR has a rule for, by its shortest code, and the old two-letter codes some
// systems still give (in, iw, ji, jw, mo, sh, tl). Sorted.
constexpr auto kLanguages = std::to_array<LanguageRule>({
    {"af", One}, {"ak", ZeroOrOne}, {"am", ZeroOrOne}, {"an", One}, {"ar", Arabic}, {"ars", Arabic},
    {"as", ZeroOrOne}, {"asa", One}, {"ast", One}, {"az", One}, {"bal", One}, {"be", EastSlavic},
    {"bem", One}, {"bez", One}, {"bg", One}, {"bho", ZeroOrOne}, {"blo", ZeroOne}, {"bm", NoForms},
    {"bn", ZeroOrOne}, {"bo", NoForms}, {"br", Breton}, {"brx", One}, {"bs", SerboCroatian},
    {"ca", OneMillion}, {"ce", One}, {"ceb", Filipino}, {"cgg", One}, {"chr", One}, {"ckb", One},
    {"cs", Czech}, {"csw", ZeroOrOne}, {"cv", ZeroOne}, {"cy", Welsh}, {"da", One}, {"de", One},
    {"doi", ZeroOrOne}, {"dsb", Slovenian}, {"dv", One}, {"dz", NoForms}, {"ee", One}, {"el", One},
    {"en", One}, {"eo", One}, {"es", OneMillion}, {"et", One}, {"eu", One}, {"fa", ZeroOrOne},
    {"ff", ZeroOrOne}, {"fi", One}, {"fil", Filipino}, {"fo", One}, {"fr", ZeroOrOneMillion}, {"fur", One},
    {"fy", One}, {"ga", Irish}, {"gd", Gaelic}, {"gl", One}, {"gsw", One}, {"gu", ZeroOrOne},
    {"guw", ZeroOrOne}, {"gv", Manx}, {"ha", One}, {"haw", One}, {"he", OneTwo}, {"hi", ZeroOrOne},
    {"hnj", NoForms}, {"hr", SerboCroatian}, {"hsb", Slovenian}, {"hu", One}, {"hy", ZeroOrOne},
    {"ia", One}, {"id", NoForms}, {"ie", One}, {"ig", NoForms}, {"ii", NoForms}, {"in", NoForms},
    {"io", One}, {"is", Icelandic}, {"it", OneMillion}, {"iu", OneTwo}, {"iw", OneTwo}, {"ja", NoForms},
    {"jbo", NoForms}, {"jgo", One}, {"ji", One}, {"jmc", One}, {"jv", NoForms}, {"jw", NoForms},
    {"ka", One}, {"kab", ZeroOrOne}, {"kaj", One}, {"kcg", One}, {"kde", NoForms}, {"kea", NoForms},
    {"kk", One}, {"kkj", One}, {"kl", One}, {"km", NoForms}, {"kn", ZeroOrOne}, {"ko", NoForms},
    {"kok", ZeroOrOne}, {"ks", One}, {"ksb", One}, {"ksh", ZeroOne}, {"ku", One}, {"kw", Cornish},
    {"ky", One}, {"lag", ZeroOne}, {"lb", One}, {"lg", One}, {"lij", One}, {"lkt", NoForms},
    {"lld", OneMillion}, {"ln", ZeroOrOne}, {"lo", NoForms}, {"lt", Lithuanian}, {"lv", Latvian},
    {"mas", One}, {"mg", ZeroOrOne}, {"mgo", One}, {"mk", Icelandic}, {"ml", One}, {"mn", One},
    {"mo", Romanian}, {"mr", One}, {"ms", NoForms}, {"mt", Maltese}, {"my", NoForms}, {"nah", One},
    {"naq", OneTwo}, {"nb", One}, {"nd", One}, {"ne", One}, {"nl", One}, {"nn", One}, {"nnh", One},
    {"no", One}, {"nqo", NoForms}, {"nr", One}, {"nso", ZeroOrOne}, {"ny", One}, {"nyn", One}, {"om", One},
    {"or", One}, {"os", One}, {"osa", NoForms}, {"pa", ZeroOrOne}, {"pap", One}, {"pcm", ZeroOrOne},
    {"pl", Polish}, {"prg", Latvian}, {"ps", One}, {"pt", ZeroOrOneMillion}, {"rm", One}, {"ro", Romanian},
    {"rof", One}, {"ru", EastSlavic}, {"rwk", One}, {"sah", NoForms}, {"saq", One}, {"sat", OneTwo},
    {"sc", One}, {"scn", OneMillion}, {"sd", One}, {"sdh", One}, {"se", OneTwo}, {"seh", One},
    {"ses", NoForms}, {"sg", NoForms}, {"sgs", Samogitian}, {"sh", SerboCroatian}, {"shi", Tachelhit},
    {"si", ZeroOrOne}, {"sk", Czech}, {"sl", Slovenian}, {"sma", OneTwo}, {"smi", OneTwo}, {"smj", OneTwo},
    {"smn", OneTwo}, {"sms", OneTwo}, {"sn", One}, {"so", One}, {"sq", One}, {"sr", SerboCroatian},
    {"ss", One}, {"ssy", One}, {"st", One}, {"su", NoForms}, {"sv", One}, {"sw", One}, {"syr", One},
    {"ta", One}, {"te", One}, {"teo", One}, {"th", NoForms}, {"ti", ZeroOrOne}, {"tig", One}, {"tk", One},
    {"tl", Filipino}, {"tn", One}, {"to", NoForms}, {"tpi", NoForms}, {"tr", One}, {"ts", One},
    {"tzm", Tamazight}, {"ug", One}, {"uk", EastSlavic}, {"ur", One}, {"uz", One}, {"ve", One},
    {"vec", OneMillion}, {"vi", NoForms}, {"vo", One}, {"vun", One}, {"wa", ZeroOrOne}, {"wae", One},
    {"wo", NoForms}, {"xh", One}, {"xog", One}, {"yi", One}, {"yo", NoForms}, {"yue", NoForms},
    {"zh", NoForms}, {"zu", ZeroOrOne},
});
static_assert(std::ranges::is_sorted(kLanguages, {}, &LanguageRule::language));

constexpr bool between(std::uint64_t n, std::uint64_t first, std::uint64_t last) { return n >= first && n <= last; }

// The tag's first two parts in lower case: "pt_BR.UTF-8" is "pt" and "br".
struct Tag {
    std::string language, region;
};
Tag splitTag(std::string_view tag) {
    const auto part = [&tag] {
        std::string out;
        std::size_t i = 0;
        for (; i < tag.size() && tag[i] != '-' && tag[i] != '_' && tag[i] != '.' && tag[i] != '@'; ++i)
            out += tag[i] >= 'A' && tag[i] <= 'Z' ? static_cast<char>(tag[i] - 'A' + 'a') : tag[i];
        tag.remove_prefix(i);
        return out;
    };
    Tag out;
    out.language = part();
    if (!tag.empty() && (tag[0] == '-' || tag[0] == '_')) {
        tag.remove_prefix(1);
        out.region = part();
    }
    return out;
}

}  // namespace

PluralGroup pluralGroupFor(std::string_view tag) {
    const Tag t = splitTag(tag);
    // The one region with a rule of its own.
    if (t.language == "pt" && t.region == "pt") return OneMillion;
    const auto it = std::ranges::lower_bound(kLanguages, std::string_view(t.language), {}, &LanguageRule::language);
    return it != kLanguages.end() && it->language == t.language ? it->group : One;
}

PluralForm pluralFormFor(PluralGroup group, std::uint64_t n) {
    using F = PluralForm;
    const std::uint64_t n10 = n % 10, n100 = n % 100;
    const bool teen = between(n100, 11, 19);
    const bool millions = n != 0 && n % 1000000 == 0;
    switch (group) {
    case One: return n == 1 ? F::One : F::Other;
    case NoForms: return F::Other;
    case ZeroOrOne: return n <= 1 ? F::One : F::Other;
    case OneMillion: return n == 1 ? F::One : millions ? F::Many : F::Other;
    case ZeroOrOneMillion: return n <= 1 ? F::One : millions ? F::Many : F::Other;
    case ZeroOne: return n == 0 ? F::Zero : n == 1 ? F::One : F::Other;
    case OneTwo: return n == 1 ? F::One : n == 2 ? F::Two : F::Other;
    case Arabic:
        if (n <= 2) return n == 0 ? F::Zero : n == 1 ? F::One : F::Two;
        return between(n100, 3, 10) ? F::Few : n100 >= 11 ? F::Many : F::Other;
    case Breton: {
        const std::uint64_t tens = n100 / 10;
        const bool irregular = tens == 1 || tens == 7 || tens == 9;
        if (!irregular && n10 == 1) return F::One;
        if (!irregular && n10 == 2) return F::Two;
        if (!irregular && (n10 == 3 || n10 == 4 || n10 == 9)) return F::Few;
        return millions ? F::Many : F::Other;
    }
    case Cornish: {
        if (n <= 1) return n == 0 ? F::Zero : F::One;
        const std::uint64_t n20 = n100 % 20, n100000 = n % 100000;
        const bool thousands = n % 1000 == 0 && (between(n100000, 1000, 20000) || n100000 == 40000 ||
                                                 n100000 == 60000 || n100000 == 80000);
        if (n20 == 2 || thousands || n % 1000000 == 100000) return F::Two;
        return n20 == 3 ? F::Few : n20 == 1 ? F::Many : F::Other;
    }
    case Czech: return n == 1 ? F::One : between(n, 2, 4) ? F::Few : F::Other;
    case EastSlavic:
        if (n10 == 1 && n100 != 11) return F::One;
        return between(n10, 2, 4) && !teen ? F::Few : F::Many;
    case Filipino: return n10 != 4 && n10 != 6 && n10 != 9 ? F::One : F::Other;
    case Gaelic:
        if (n == 1 || n == 11) return F::One;
        if (n == 2 || n == 12) return F::Two;
        return between(n, 3, 19) ? F::Few : F::Other;
    case Icelandic: return n10 == 1 && n100 != 11 ? F::One : F::Other;
    case Irish:
        if (n == 1 || n == 2) return n == 1 ? F::One : F::Two;
        return between(n, 3, 6) ? F::Few : between(n, 7, 10) ? F::Many : F::Other;
    case Latvian: return n10 == 0 || teen ? F::Zero : n10 == 1 ? F::One : F::Other;
    case Lithuanian: return n10 == 0 || teen ? F::Other : n10 == 1 ? F::One : F::Few;
    case Maltese:
        if (n == 1 || n == 2) return n == 1 ? F::One : F::Two;
        return n == 0 || between(n100, 3, 10) ? F::Few : teen ? F::Many : F::Other;
    case Manx: return n10 == 1 ? F::One : n10 == 2 ? F::Two : n100 % 20 == 0 ? F::Few : F::Other;
    case Polish:
        if (n == 1) return F::One;
        return between(n10, 2, 4) && !teen ? F::Few : F::Many;
    case Romanian: return n == 1 ? F::One : n == 0 || between(n100, 1, 19) ? F::Few : F::Other;
    case Samogitian:
        if (n == 2) return F::Two;
        return n10 == 0 || teen ? F::Other : n10 == 1 ? F::One : F::Few;
    case SerboCroatian:
        if (n10 == 1 && n100 != 11) return F::One;
        return between(n10, 2, 4) && !teen ? F::Few : F::Other;
    case Slovenian: return n100 == 1 ? F::One : n100 == 2 ? F::Two : n100 == 3 || n100 == 4 ? F::Few : F::Other;
    case Tachelhit: return n <= 1 ? F::One : n <= 10 ? F::Few : F::Other;
    case Tamazight: return n <= 1 || between(n, 11, 99) ? F::One : F::Other;
    case Welsh:
        switch (n) {
        case 0: return F::Zero;
        case 1: return F::One;
        case 2: return F::Two;
        case 3: return F::Few;
        case 6: return F::Many;
        default: return F::Other;
        }
    }
    return F::Other;
}

std::string_view pluralFormName(PluralForm form) {
    switch (form) {
    case PluralForm::Zero: return "zero";
    case PluralForm::One: return "one";
    case PluralForm::Two: return "two";
    case PluralForm::Few: return "few";
    case PluralForm::Many: return "many";
    case PluralForm::Other: break;
    }
    return "other";
}

}  // namespace wb::detail
