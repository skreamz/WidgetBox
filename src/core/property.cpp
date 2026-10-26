#include "widgetbox/property.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "number_detail.hpp"
#include "widgetbox/color_picker.hpp"  // parseHexColor, formatHexColor

namespace wb {

namespace {

bool isUpper(char c) { return c >= 'A' && c <= 'Z'; }
bool isLower(char c) { return c >= 'a' && c <= 'z'; }
bool isDigit(char c) { return c >= '0' && c <= '9'; }
bool isLetter(char c) { return isUpper(c) || isLower(c); }

std::string_view trim(std::string_view s) {
    auto space = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (!s.empty() && space(s.front())) s.remove_prefix(1);
    while (!s.empty() && space(s.back())) s.remove_suffix(1);
    return s;
}

// An integer written as an optional sign and decimal digits, read exactly; nullopt outside the
// range of std::int64_t.
std::optional<std::int64_t> parseInteger(std::string_view s) {
    bool negative = false;
    if (!s.empty() && (s.front() == '+' || s.front() == '-')) {
        negative = s.front() == '-';
        s.remove_prefix(1);
    }
    if (s.empty()) return std::nullopt;
    // The magnitude, at most 2^63 (INT64_MIN's).
    constexpr std::uint64_t kLimit = std::uint64_t{1} << 63;
    std::uint64_t m = 0;
    for (char c : s) {
        if (!isDigit(c)) return std::nullopt;
        const auto digit = static_cast<std::uint64_t>(c - '0');
        if (m > (kLimit - digit) / 10) return std::nullopt;
        m = m * 10 + digit;
    }
    if (negative) return m == kLimit ? std::numeric_limits<std::int64_t>::min() : -static_cast<std::int64_t>(m);
    if (m == kLimit) return std::nullopt;
    return static_cast<std::int64_t>(m);
}

bool equalsIgnoringCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const char x = isUpper(a[i]) ? static_cast<char>(a[i] - 'A' + 'a') : a[i];
        if (x != b[i]) return false;
    }
    return true;
}

// A decimal number, or what formatDecimal writes for the non-finite values ("nan", "inf",
// "-inf"; any case, "+inf" too).
std::optional<double> parseFloat(std::string_view s) {
    if (equalsIgnoringCase(s, "nan")) return std::numeric_limits<double>::quiet_NaN();
    const bool negative = !s.empty() && s.front() == '-';
    if (equalsIgnoringCase(!s.empty() && (s.front() == '+' || s.front() == '-') ? s.substr(1) : s, "inf"))
        return negative ? -std::numeric_limits<double>::infinity() : std::numeric_limits<double>::infinity();
    return detail::parseDecimal(s);
}

// Decimal numbers separated by commas, optionally in parentheses: "(1, 2.5, -3)" or "1, 2".
std::optional<std::vector<double>> parseTuple(std::string_view s) {
    s = trim(s);
    const bool open = !s.empty() && s.front() == '(';
    const bool close = !s.empty() && s.back() == ')';
    if (open != close || (open && s.size() < 2)) return std::nullopt;
    if (open) s = s.substr(1, s.size() - 2);
    std::vector<double> out;
    while (true) {
        const std::size_t comma = s.find(',');
        const std::optional<double> v = detail::parseDecimal(s.substr(0, comma));
        if (!v) return std::nullopt;
        out.push_back(*v);
        if (comma == std::string_view::npos) return out;
        s.remove_prefix(comma + 1);
    }
}

bool sameNumber(double a, double b) { return a == b || (std::isnan(a) && std::isnan(b)); }

const EnumItem* itemNamed(const PropertyMeta& m, std::string_view name) {
    for (const EnumItem& item : m.enumItems)
        if (item.name == name) return &item;
    return nullptr;
}

std::string flagsText(const PropertyMeta& m, std::int64_t v) {
    if (v == 0) return "0";
    std::string out;
    std::int64_t covered = 0;
    for (const EnumItem& item : m.enumItems) {
        // An item whose bits are all set and that adds at least one bit not named yet.
        if (item.value == 0 || (v & item.value) != item.value || (covered & item.value) == item.value) continue;
        if (!out.empty()) out += '|';
        out += item.name;
        covered |= item.value;
    }
    if (const std::int64_t rest = v & ~covered; rest != 0) {
        if (!out.empty()) out += '|';
        out += std::to_string(rest);
    }
    return out;
}

std::optional<std::int64_t> parseFlags(const PropertyMeta& m, std::string_view s) {
    std::int64_t v = 0;
    while (true) {
        const std::size_t bar = s.find('|');
        const std::string_view part = trim(s.substr(0, bar));
        if (const EnumItem* item = itemNamed(m, part)) {
            v |= item->value;
        } else if (const std::optional<std::int64_t> n = parseInteger(part)) {
            v |= *n;
        } else {
            return std::nullopt;
        }
        if (bar == std::string_view::npos) return v;
        s.remove_prefix(bar + 1);
    }
}

std::optional<ColorF> parseColor(const PropertyMeta& m, std::string_view s) {
    std::optional<ColorF> c = parseHexColor(s);
    if (!c && m.hdr) {
        const std::optional<std::vector<double>> t = parseTuple(s);
        if (!t || t->size() < 3 || t->size() > 4) return std::nullopt;
        const double a = t->size() == 4 ? (*t)[3] : 1.0;
        if ((*t)[0] < 0 || (*t)[1] < 0 || (*t)[2] < 0 || a < 0 || a > 1) return std::nullopt;
        c = ColorF{static_cast<float>((*t)[0]), static_cast<float>((*t)[1]), static_cast<float>((*t)[2]),
                   static_cast<float>(a)};
    }
    if (c && !m.alpha) c->a = 1;
    return c;
}

std::string colorText(const PropertyMeta& m, const ColorF& c) {
    if (!m.hdr) return formatHexColor(c, m.alpha);
    auto component = [](float x) { return detail::formatDecimal(x, 4, /*trimZeros*/ false); };
    std::string out = "(" + component(c.r) + ", " + component(c.g) + ", " + component(c.b);
    if (m.alpha) out += ", " + component(c.a);
    return out + ")";
}

std::string vectorText(const PropertyVector& v) {
    if (v.size < 2 || v.size > 4) return {};
    std::string out = "(";
    for (std::size_t i = 0; i < v.size; ++i) {
        if (i > 0) out += ", ";
        out += detail::formatDecimal(v.v[i], 6);
    }
    return out + ")";
}

}  // namespace

std::string nicifyPropertyName(std::string_view id) {
    const std::string_view original = id;
    if (id.starts_with("m_")) id.remove_prefix(2);
    std::vector<std::string> words;
    std::string word;
    auto endWord = [&] {
        if (!word.empty()) words.push_back(std::move(word));
        word.clear();
    };
    for (std::size_t i = 0; i < id.size(); ++i) {
        const char c = id[i];
        if (c == '_' || c == ' ') {
            endWord();
            continue;
        }
        if (!word.empty()) {
            const char p = word.back();
            // c is a capital that starts a word of lower case letters.
            const bool startsWord = isUpper(c) && i + 1 < id.size() && isLower(id[i + 1]);
            if ((isUpper(c) && isLower(p)) || (startsWord && (isUpper(p) || isDigit(p))) ||
                (isDigit(c) && isLetter(p)))
                endWord();
        }
        word += c;
    }
    endWord();
    if (words.empty()) return std::string(original);  // no word: "m_", "_"
    std::string out;
    for (std::string& w : words) {
        if (isLower(w[0])) w[0] = static_cast<char>(w[0] - 'a' + 'A');
        if (!out.empty()) out += ' ';
        out += w;
    }
    return out;
}

std::string propertyValueToText(const PropertyDesc& d, const PropertyValue& v) {
    const PropertyMeta& m = d.meta;
    switch (d.type) {
    case PropertyType::Bool:
        if (const bool* b = std::get_if<bool>(&v)) return *b ? "true" : "false";
        break;
    case PropertyType::Int:
        if (const std::int64_t* i = std::get_if<std::int64_t>(&v)) return std::to_string(*i);
        break;
    case PropertyType::Float:
        if (const double* f = std::get_if<double>(&v)) return detail::formatDecimal(*f, 9);
        break;
    case PropertyType::String:
    case PropertyType::Path:
        if (const std::string* s = std::get_if<std::string>(&v)) return *s;
        break;
    case PropertyType::Enum:
        if (const std::int64_t* i = std::get_if<std::int64_t>(&v)) {
            for (const EnumItem& item : m.enumItems)
                if (item.value == *i) return item.name;
            return std::to_string(*i);
        }
        break;
    case PropertyType::Flags:
        if (const std::int64_t* i = std::get_if<std::int64_t>(&v)) return flagsText(m, *i);
        break;
    case PropertyType::Color:
        if (const ColorF* c = std::get_if<ColorF>(&v)) return colorText(m, *c);
        break;
    case PropertyType::Vector:
        if (const PropertyVector* p = std::get_if<PropertyVector>(&v)) return vectorText(*p);
        break;
    case PropertyType::Object:
    case PropertyType::Array:
    case PropertyType::Custom:
        break;
    }
    return {};
}

std::optional<PropertyValue> propertyValueFromText(const PropertyDesc& d, std::string_view text) {
    const PropertyMeta& m = d.meta;
    const std::string_view t = trim(text);
    switch (d.type) {
    case PropertyType::Bool:
        if (t == "true") return PropertyValue{true};
        if (t == "false") return PropertyValue{false};
        return std::nullopt;
    case PropertyType::Int:
        if (const std::optional<std::int64_t> i = parseInteger(t)) return PropertyValue{*i};
        return std::nullopt;
    case PropertyType::Float:
        if (const std::optional<double> f = parseFloat(t)) return PropertyValue{*f};
        return std::nullopt;
    case PropertyType::String:
    case PropertyType::Path:
        return PropertyValue{std::string(text)};
    case PropertyType::Enum:
        if (const EnumItem* item = itemNamed(m, t)) return PropertyValue{item->value};
        if (const std::optional<std::int64_t> i = parseInteger(t))
            for (const EnumItem& item : m.enumItems)
                if (item.value == *i) return PropertyValue{*i};
        return std::nullopt;
    case PropertyType::Flags:
        if (const std::optional<std::int64_t> i = parseFlags(m, t)) return PropertyValue{*i};
        return std::nullopt;
    case PropertyType::Color:
        if (const std::optional<ColorF> c = parseColor(m, t)) return PropertyValue{*c};
        return std::nullopt;
    case PropertyType::Vector: {
        const std::optional<std::vector<double>> c = parseTuple(t);
        if (!c || c->size() < 2 || c->size() > 4) return std::nullopt;
        PropertyVector p;
        for (double x : *c) p.v[p.size++] = x;
        return PropertyValue{p};
    }
    case PropertyType::Object:
    case PropertyType::Array:
    case PropertyType::Custom:
        break;
    }
    return std::nullopt;
}

bool propertyValuesEqual(const PropertyDesc& d, const PropertyValue& a, const PropertyValue& b) {
    if (a.index() != b.index()) return false;
    return std::visit(
        [&](const auto& x) -> bool {
            using T = std::decay_t<decltype(x)>;
            const T& y = std::get<T>(b);
            if constexpr (std::is_same_v<T, std::monostate>) {
                return true;
            } else if constexpr (std::is_same_v<T, double>) {
                return sameNumber(x, y);
            } else if constexpr (std::is_same_v<T, ColorF>) {
                return sameNumber(x.r, y.r) && sameNumber(x.g, y.g) && sameNumber(x.b, y.b) && sameNumber(x.a, y.a);
            } else if constexpr (std::is_same_v<T, PropertyVector>) {
                if (x.size != y.size) return false;
                for (std::size_t i = 0; i < x.size && i < x.v.size(); ++i)
                    if (!sameNumber(x.v[i], y.v[i])) return false;
                return true;
            } else if constexpr (std::is_same_v<T, PropertyCustom>) {
                return d.meta.equals && d.meta.equals(x.value, y.value);
            } else {
                return x == y;
            }
        },
        a);
}

}  // namespace wb
