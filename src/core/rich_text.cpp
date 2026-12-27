// RichText: the BBCode markup parser and the plain (accessible) text.
#include "widgetbox/rich_text.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <utility>

#include "own_text.hpp"
#include "prompt_glyphs.hpp"
#include "widgetbox/input_capture.hpp"

namespace wb {
namespace {

constexpr float kMinSize = 1.0f, kMaxSize = 512.0f;
constexpr std::size_t kMaxFontName = 256;  // longer is not a family name: shown as text

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

bool equalsNoCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (lower(a[i]) != lower(b[i])) return false;
    return true;
}

int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    c = lower(c);
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

// #rgb, #rrggbb or #rrggbbaa.
std::optional<Color> parseColor(std::string_view v) {
    if (v.size() < 2 || v[0] != '#') return std::nullopt;
    v.remove_prefix(1);
    if (v.size() != 3 && v.size() != 6 && v.size() != 8) return std::nullopt;
    int d[8] = {};
    for (std::size_t i = 0; i < v.size(); ++i)
        if ((d[i] = hexDigit(v[i])) < 0) return std::nullopt;
    const auto u8 = [](int x) { return static_cast<std::uint8_t>(x); };
    if (v.size() == 3) return Color{u8(d[0] * 17), u8(d[1] * 17), u8(d[2] * 17), 255};
    const auto byte = [&](int i) { return u8(d[i] * 16 + d[i + 1]); };
    return Color{byte(0), byte(2), byte(4), v.size() == 8 ? byte(6) : u8(255)};
}

// A plain decimal number ("12", "12.5", ".5"); nothing else (no sign, no exponent).
std::optional<float> parseNumber(std::string_view v) {
    if (v.empty() || v.size() > 32) return std::nullopt;
    double whole = 0, frac = 0, scale = 1;
    bool digits = false, dot = false;
    for (char c : v) {
        if (c == '.' && !dot) {
            dot = true;
        } else if (c >= '0' && c <= '9') {
            digits = true;
            if (dot) frac += static_cast<double>(c - '0') * (scale /= 10);
            else whole = whole * 10 + static_cast<double>(c - '0');
        } else {
            return std::nullopt;
        }
    }
    if (!digits) return std::nullopt;
    const double r = whole + frac;
    return std::isfinite(r) ? std::optional<float>(static_cast<float>(std::min(r, 1.0e9))) : std::nullopt;
}

std::string_view trim(std::string_view v) {
    while (!v.empty() && v.front() == ' ') v.remove_prefix(1);
    while (!v.empty() && v.back() == ' ') v.remove_suffix(1);
    return v;
}

enum class Attr { Bold, Italic, Underline, Color, Size, Font };

std::optional<Attr> attrNamed(std::string_view n) {
    if (equalsNoCase(n, "b")) return Attr::Bold;
    if (equalsNoCase(n, "i")) return Attr::Italic;
    if (equalsNoCase(n, "u")) return Attr::Underline;
    if (equalsNoCase(n, "color")) return Attr::Color;
    if (equalsNoCase(n, "size")) return Attr::Size;
    if (equalsNoCase(n, "font")) return Attr::Font;
    return std::nullopt;
}

struct Token {
    enum class Kind { Text, Open, Close, Item } kind = Kind::Text;
    std::string_view raw;  // the source (a tag's brackets included)
    std::string text;      // Text: the literal text
    Attr attr = Attr::Bold;
    std::optional<Color> color;
    float size = 0;
    std::string font;
    std::optional<RichText::Item> item;
    bool matched = false;  // Open and Close: paired; otherwise shown as text
};

// The tag `body` (between the brackets) as a token, or nullopt when it is not a valid tag.
std::optional<Token> parseTag(std::string_view body) {
    Token t;
    if (!body.empty() && body.front() == '/') {
        const auto a = attrNamed(body.substr(1));
        if (!a) return std::nullopt;
        t.kind = Token::Kind::Close;
        t.attr = *a;
        return t;
    }
    const std::size_t eq = body.find('=');
    const std::string_view name = body.substr(0, eq);
    const std::string_view value = eq == std::string_view::npos ? std::string_view{} : body.substr(eq + 1);
    const bool hasValue = eq != std::string_view::npos;
    if (equalsNoCase(name, "prompt")) {
        const std::string_view v = trim(value);
        if (v.empty()) return std::nullopt;
        t.kind = Token::Kind::Item;
        // button|key: both halves must be valid. A '|' first or last is part of a Shortcut name.
        if (const std::size_t bar = v.find('|'); bar != std::string_view::npos && bar > 0 && bar + 1 < v.size()) {
            const auto b = parseGamepadButton(trim(v.substr(0, bar)));
            const auto k = Shortcut::parse(trim(v.substr(bar + 1)));
            if (!b || !k) return std::nullopt;
            t.item = InlinePrompt{*b, *k};
            return t;
        }
        if (const auto b = parseGamepadButton(v)) t.item = InlinePrompt{*b};
        else if (const auto k = Shortcut::parse(v)) t.item = InlinePrompt{*k};
        else return std::nullopt;
        return t;
    }
    if (equalsNoCase(name, "img")) {
        // name w h
        std::string_view parts[3];
        std::size_t n = 0;
        std::string_view rest = trim(value);
        while (!rest.empty()) {
            if (n == 3) return std::nullopt;
            const std::size_t sp = rest.find(' ');
            parts[n++] = rest.substr(0, sp);
            rest = sp == std::string_view::npos ? std::string_view{} : trim(rest.substr(sp));
        }
        if (n != 3) return std::nullopt;
        const auto w = parseNumber(parts[1]), h = parseNumber(parts[2]);
        if (!w || !h) return std::nullopt;
        t.kind = Token::Kind::Item;
        t.item = InlineImage{std::string(parts[0]), {*w, *h}};
        return t;
    }
    const auto a = attrNamed(name);
    if (!a) return std::nullopt;
    t.kind = Token::Kind::Open;
    t.attr = *a;
    switch (*a) {
    case Attr::Bold:
    case Attr::Italic:
    case Attr::Underline:
        if (hasValue) return std::nullopt;
        return t;
    case Attr::Color:
        t.color = parseColor(trim(value));
        if (!t.color) return std::nullopt;
        return t;
    case Attr::Size: {
        const auto s = parseNumber(trim(value));
        if (!s) return std::nullopt;
        t.size = std::clamp(*s, kMinSize, kMaxSize);
        return t;
    }
    case Attr::Font: {
        const std::string_view f = trim(value);
        if (f.empty() || f.size() > kMaxFontName) return std::nullopt;
        t.font.assign(f);
        return t;
    }
    }
    return std::nullopt;
}

std::vector<Token> tokenize(std::string_view m) {
    std::vector<Token> out;
    const auto literal = [&](std::string_view s, std::string_view raw) {
        if (out.empty() || out.back().kind != Token::Kind::Text) {
            out.push_back({});
            out.back().raw = raw;
        }
        out.back().text.append(s);
    };
    std::size_t i = 0;
    while (i < m.size()) {
        if (m[i] != '[') {
            const std::size_t j = std::min(m.find('[', i), m.size());
            literal(m.substr(i, j - i), m.substr(i, j - i));
            i = j;
            continue;
        }
        if (i + 1 < m.size() && m[i + 1] == '[') {  // [[ is a literal [
            literal("[", m.substr(i, 2));
            i += 2;
            continue;
        }
        // The tag ends at the first ']'; a '[' or a line break before it means no tag here.
        const std::size_t close = m.find_first_of("[]\n", i + 1);
        if (close == std::string_view::npos || m[close] != ']') {
            literal("[", m.substr(i, 1));
            ++i;
            continue;
        }
        const std::string_view raw = m.substr(i, close + 1 - i);
        if (auto t = parseTag(m.substr(i + 1, close - i - 1))) {
            t->raw = raw;
            out.push_back(std::move(*t));
        } else {
            literal(raw, raw);
        }
        i = close + 1;
    }
    return out;
}

// Pairs each close tag with the latest open tag of its kind still open. Open tags above that
// one (opened later, never closed before it) stay unpaired, as do unmatched close tags. One stack
// per kind, and every open tag is pushed and dropped once, so this is linear.
void match(std::vector<Token>& tokens) {
    constexpr std::size_t kKinds = 6;
    std::vector<std::size_t> open[kKinds];
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        Token& t = tokens[i];
        const auto kind = static_cast<std::size_t>(t.attr);
        if (t.kind == Token::Kind::Open) {
            open[kind].push_back(i);
        } else if (t.kind == Token::Kind::Close && !open[kind].empty()) {
            const std::size_t o = open[kind].back();
            open[kind].pop_back();
            tokens[o].matched = true;
            t.matched = true;
            for (auto& stack : open)  // opened after it and still open: never paired
                while (!stack.empty() && stack.back() > o) stack.pop_back();
        }
    }
}

}  // namespace

RichText RichText::parse(std::string_view markup) {
    std::vector<Token> tokens = tokenize(markup);
    match(tokens);
    RichText out;
    int bold = 0, italic = 0, underline = 0;
    std::vector<Color> colors;
    std::vector<float> sizes;
    std::vector<std::string> fonts;
    const auto style = [&] {
        RichSpan s;
        if (bold > 0) s.weight = 700;
        if (italic > 0) s.italic = true;
        s.underline = underline > 0;
        if (!colors.empty()) s.color = colors.back();
        if (!sizes.empty()) s.size = sizes.back();
        if (!fonts.empty()) s.family = fonts.back();
        return s;
    };
    // Whether `last` has the current style (compared field by field, never copying its text, so
    // merging stays linear).
    const auto sameStyle = [&](const RichSpan& last) {
        return last.weight == (bold > 0 ? std::optional<int>(700) : std::nullopt) &&
               last.italic == (italic > 0 ? std::optional<bool>(true) : std::nullopt) &&
               last.underline == (underline > 0) &&
               last.color == (colors.empty() ? std::nullopt : std::optional<Color>(colors.back())) &&
               last.size == (sizes.empty() ? std::nullopt : std::optional<float>(sizes.back())) &&
               (fonts.empty() ? !last.family.has_value() : last.family == fonts.back());
    };
    const auto addText = [&](std::string_view text) {
        if (text.empty()) return;
        if (!out.items.empty())
            if (auto* last = std::get_if<RichSpan>(&out.items.back()); last && sameStyle(*last)) {
                last->text.append(text);
                return;
            }
        RichSpan s = style();
        s.text.assign(text);
        out.items.emplace_back(std::move(s));
    };
    for (Token& t : tokens) {
        switch (t.kind) {
        case Token::Kind::Text: addText(t.text); break;
        case Token::Kind::Item: out.items.push_back(std::move(*t.item)); break;
        case Token::Kind::Open:
        case Token::Kind::Close: {
            if (!t.matched) {
                addText(t.raw);
                break;
            }
            const int d = t.kind == Token::Kind::Open ? 1 : -1;
            switch (t.attr) {
            case Attr::Bold: bold += d; break;
            case Attr::Italic: italic += d; break;
            case Attr::Underline: underline += d; break;
            case Attr::Color:
                if (d > 0) colors.push_back(*t.color);
                else colors.pop_back();
                break;
            case Attr::Size:
                if (d > 0) sizes.push_back(t.size);
                else sizes.pop_back();
                break;
            case Attr::Font:
                if (d > 0) fonts.push_back(t.font);
                else fonts.pop_back();
                break;
            }
            break;
        }
        }
    }
    return out;
}

std::string RichText::plainText() const { return detail::plainText(*this, detail::englishStrings()); }

std::string detail::plainText(const RichText& text, const Strings& strings) {
    std::string out, name;
    for (const RichText::Item& item : text.items) {
        if (const auto* s = std::get_if<RichSpan>(&item)) {
            out += s->text;
        } else if (const auto* p = std::get_if<InlinePrompt>(&item)) {
            if (const auto* b = std::get_if<GamepadButton>(&p->input)) {
                detail::promptButtonName(strings, InputFamily::Gamepad, *b, name);
                out += name;
            } else {
                out += std::get<Shortcut>(p->input).text(false, strings);
            }
        }
    }
    return out;
}

}  // namespace wb
