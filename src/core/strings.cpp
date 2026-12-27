#include "widgetbox/strings.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>

#include "strings_detail.hpp"

namespace wb {

namespace {

// One text. To add one: its id in StringId (strings.hpp), and its row here in the same place.
struct Row {
    StringId id;
    std::string_view key;
    std::string_view english;       // the Other form of a counted text
    std::string_view one;           // the One form; empty for a text without forms
    std::string_view placeholders;  // the names a translation may use, separated by spaces
    std::string_view note;          // for the translator: where it is shown; one line
};

constexpr std::array<Row, static_cast<std::size_t>(StringId::Count)> kTable{{
    {StringId::EditCut, "edit.cut", "Cut", "", "", "Menu item and button: moves the selected text to the clipboard."},
    {StringId::EditCopy, "edit.copy", "Copy", "", "", "Menu item and button: copies the selected text."},
    {StringId::EditPaste, "edit.paste", "Paste", "", "", "Menu item and button: inserts the clipboard's text."},
    {StringId::EditSelectAll, "edit.select_all", "Select All", "", "", "Menu item and button: selects the whole text."},
    {StringId::FindResults, "find.results", "{count} results", "{count} result", "count",
     "Find bar: how many matches were found."},
}};

// Every row is there, in the order of the ids.
static_assert([] {
    for (std::size_t i = 0; i < kTable.size(); ++i)
        if (static_cast<std::size_t>(kTable[i].id) != i || kTable[i].key.empty()) return false;
    return true;
}(), "the table has a row for each StringId, in the same order");

constexpr auto kIds = [] {
    std::array<StringId, kTable.size()> ids{};
    for (std::size_t i = 0; i < ids.size(); ++i) ids[i] = kTable[i].id;
    return ids;
}();

// An empty row for a value that is not an id.
const Row& row(StringId id) {
    static constexpr Row none{};
    const auto i = static_cast<std::size_t>(id);
    return i < kTable.size() ? kTable[i] : none;
}

// The English as strings, because get() returns a reference to one. Built at the first call.
const std::string& englishString(StringId id, PluralForm form) {
    struct Forms {
        std::string other, one;
    };
    static const std::vector<Forms> texts = [] {
        std::vector<Forms> out;
        out.reserve(kTable.size() + 1);
        for (const Row& r : kTable) out.push_back({std::string(r.english), std::string(r.one)});
        out.emplace_back();  // for a value that is not an id
        return out;
    }();
    const Forms& t = texts[std::min(static_cast<std::size_t>(id), kTable.size())];
    return form == PluralForm::One && !t.one.empty() ? t.one : t.other;
}

bool takes(const Row& r, std::string_view name) {
    std::string_view rest = r.placeholders;
    while (!rest.empty()) {
        const std::size_t end = std::min(rest.find(' '), rest.size());
        if (rest.substr(0, end) == name) return true;
        rest.remove_prefix(std::min(end + 1, rest.size()));
    }
    return false;
}

// What is wrong with a text for this row.
std::optional<std::string> check(const Row& r, std::string_view text) {
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c != '{' && c != '}') continue;
        if (i + 1 < text.size() && text[i + 1] == c) {
            ++i;
            continue;
        }
        const std::size_t end = c == '{' ? text.find_first_of("{}", i + 1) : std::string_view::npos;
        if (end == std::string_view::npos || text[end] == '{')
            return std::string("a '") + c + "' on its own in '" + std::string(r.key) + "' (write " + c + c +
                   " for a brace)";
        const std::string_view name = text.substr(i + 1, end - i - 1);
        if (!takes(r, name)) {
            std::string known;
            for (const char p : r.placeholders) known += p == ' ' ? std::string("}, {") : std::string(1, p);
            return "unknown placeholder '{" + detail::clip(name) + "}' in '" + std::string(r.key) + "' (" +
                   (known.empty() ? "it takes none" : "it takes {" + known + "}") + ")";
        }
        i = end;
    }
    return std::nullopt;
}

// Fills in a text that passed check(). The arguments are not looked at again.
std::string fill(std::string_view text, std::initializer_list<StringArg> args, const StringArg* last = nullptr) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c != '{' && c != '}') {
            out += c;
            continue;
        }
        if (i + 1 < text.size() && text[i + 1] == c) {
            out += c;
            ++i;
            continue;
        }
        const std::size_t end = std::min(text.find('}', i), text.size() - 1);
        const std::string_view name = text.substr(i + 1, end - i - 1);
        const StringArg* arg = std::ranges::find(args, name, &StringArg::name);
        if (arg == args.end()) arg = last && last->name == name ? last : nullptr;
        out += arg ? arg->text : text.substr(i, end - i + 1);
        i = end;
    }
    return out;
}

}  // namespace

std::string detail::clip(std::string_view s) {
    constexpr std::size_t kMax = 64;
    if (s.size() <= kMax) return std::string(s);
    std::size_t n = kMax;
    while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0u) == 0x80u) --n;  // not inside a character
    return std::string(s.substr(0, n)) + "...";
}

bool detail::isCounted(StringId id) { return !row(id).one.empty(); }

const std::string* Strings::findSet(StringId id, PluralForm form) const {
    const auto it = std::ranges::lower_bound(set_, std::pair(id, form), {}, &Entry::place);
    return it != set_.end() && it->place() == std::pair(id, form) ? &it->text : nullptr;
}

const std::string& Strings::get(StringId id) const { return get(id, PluralForm::Other); }

const std::string& Strings::get(StringId id, PluralForm form) const {
    if (const std::string* s = findSet(id, form)) return *s;
    if (const std::string* s = findSet(id, PluralForm::Other)) return *s;
    return englishString(id, form);
}

std::optional<std::string> Strings::set(StringId id, std::string text) {
    return store(id, PluralForm::Other, std::move(text));
}

std::optional<std::string> Strings::set(StringId id, PluralForm form, std::string text) {
    const Row& r = row(id);
    if (!r.key.empty() && r.one.empty()) return "'" + std::string(r.key) + "' has no plural forms";
    return store(id, form, std::move(text));
}

std::optional<std::string> Strings::store(StringId id, PluralForm form, std::string text) {
    const Row& r = row(id);
    if (r.key.empty()) return "not a string id";
    if (std::optional<std::string> error = check(r, text)) return error;
    const auto it = std::ranges::lower_bound(set_, std::pair(id, form), {}, &Entry::place);
    if (it != set_.end() && it->place() == std::pair(id, form)) it->text = std::move(text);
    else set_.insert(it, Entry{id, form, std::move(text)});
    return std::nullopt;
}

std::string Strings::format(StringId id, std::initializer_list<StringArg> args) const { return fill(get(id), args); }

std::string Strings::plural(StringId id, std::uint64_t count, std::initializer_list<StringArg> args) const {
    const std::string digits = std::to_string(count);
    const StringArg own{"count", digits};
    const auto group = static_cast<detail::PluralGroup>(ruleGroup_);
    const PluralForm form = rule_ ? rule_(count) : detail::pluralFormFor(group, count);
    const std::string* text = findSet(id, form);
    if (!text) text = findSet(id, PluralForm::Other);
    // English needs its own rule: French counts 0 as One, and "0 result" is wrong.
    if (!text) text = &englishString(id, detail::pluralFormFor(detail::PluralGroup::One, count));
    return fill(*text, args, &own);
}

void Strings::setLanguage(std::string_view tag) {
    language_ = tag;
    ruleGroup_ = static_cast<std::uint8_t>(detail::pluralGroupFor(tag));
    rule_ = nullptr;
}

void Strings::setPluralRule(std::function<PluralForm(std::uint64_t)> rule) { rule_ = std::move(rule); }

std::vector<StringId> Strings::missing() const {
    std::vector<StringId> out;
    auto it = set_.begin();
    for (const StringId id : kIds) {
        if (it == set_.end() || it->id != id) out.push_back(id);
        while (it != set_.end() && it->id == id) ++it;
    }
    return out;
}

std::span<const StringId> Strings::all() { return kIds; }

std::string_view Strings::key(StringId id) { return row(id).key; }

std::optional<StringId> Strings::find(std::string_view name) {
    const auto it = std::ranges::find(kTable, name, &Row::key);
    return it != kTable.end() ? std::optional(it->id) : std::nullopt;
}

std::string_view Strings::english(StringId id) { return row(id).english; }

std::string_view Strings::note(StringId id) { return row(id).note; }

}  // namespace wb
