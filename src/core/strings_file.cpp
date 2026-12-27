// The strings file: `key = "text"` lines. One pass over the text, so a hostile file costs no more
// than its length.
#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "strings_detail.hpp"
#include "widgetbox/detail/text_layout.hpp"
#include "widgetbox/strings.hpp"

namespace wb {

namespace {

constexpr std::size_t kMaxDiagnostics = 50;
constexpr std::size_t kForms = 6;

bool isBlank(char c) { return c == ' ' || c == '\t'; }

std::string_view trimLeft(std::string_view s) {
    while (!s.empty() && isBlank(s.front())) s.remove_prefix(1);
    return s;
}

// The line without a comment at its end. A '#' inside the quotes is part of the text.
std::string_view withoutComment(std::string_view line) {
    bool inText = false;
    for (std::size_t i = 0; i < line.size(); ++i) {
        if (line[i] == '"') inText = !inText;
        else if (line[i] == '\\' && inText) ++i;  // an escaped quote does not end the text
        else if (line[i] == '#' && !inText) line = line.substr(0, i);
    }
    while (!line.empty() && isBlank(line.back())) line.remove_suffix(1);
    return line;
}

bool isUtf8(std::string_view s) {
    for (std::size_t i = 0; i < s.size();) {
        const std::size_t start = i;
        // A wrong byte reads as U+FFFD of one byte; the real U+FFFD has three.
        if (detail::decodeUtf8(s, i) == 0xFFFD && i - start == 1) return false;
    }
    return true;
}

void appendUtf8(std::string& out, char32_t cp) {
    const auto add = [&out](char32_t byte) { out += static_cast<char>(static_cast<unsigned char>(byte)); };
    if (cp < 0x80) {
        add(cp);
    } else if (cp < 0x800) {
        add(0xC0 | (cp >> 6));
        add(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        add(0xE0 | (cp >> 12));
        add(0x80 | ((cp >> 6) & 0x3F));
        add(0x80 | (cp & 0x3F));
    } else {
        add(0xF0 | (cp >> 18));
        add(0x80 | ((cp >> 12) & 0x3F));
        add(0x80 | ((cp >> 6) & 0x3F));
        add(0x80 | (cp & 0x3F));
    }
}

// The code point of "{1F600}" at the start of `s`, and the bytes it takes. Not NUL, a surrogate or
// past U+10FFFF.
std::optional<std::pair<char32_t, std::size_t>> readCodePoint(std::string_view s) {
    if (s.empty() || s[0] != '{') return std::nullopt;
    char32_t cp = 0;
    for (std::size_t i = 1; i < s.size() && i <= 7; ++i) {
        const char c = s[i];
        if (c == '}') {
            const bool valid = cp != 0 && cp <= 0x10FFFF && (cp < 0xD800 || cp > 0xDFFF);
            return valid ? std::optional(std::pair(cp, i + 1)) : std::nullopt;
        }
        int digit = 0;
        if (c >= '0' && c <= '9') digit = c - '0';
        else if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') digit = c - 'A' + 10;
        else return std::nullopt;
        cp = cp * 16 + static_cast<char32_t>(digit);
    }
    return std::nullopt;
}

struct Reader {
    StringsParseResult result;
    // The line that set each form of each text, and the language; 0 when none has.
    std::array<int, static_cast<std::size_t>(StringId::Count) * kForms> setOn{};
    int languageOn = 0;

    // What is wrong with a line; nullopt when it was fine or empty.
    std::optional<std::string> readLine(std::string_view line, int number) {
        line = withoutComment(trimLeft(line));  // first, so that nothing in a comment is an error
        if (line.empty()) return std::nullopt;
        if (line.find('\0') != std::string_view::npos) return "a NUL character";
        if (!isUtf8(line)) return "invalid UTF-8";

        const std::size_t keyEnd = std::min(line.find_first_of(" \t=\""), line.size());
        const std::string_view key = line.substr(0, keyEnd);
        line = trimLeft(line.substr(keyEnd));
        if (key.empty() || line.empty() || line[0] != '=') return "expected key = \"text\"";
        line = trimLeft(line.substr(1));
        if (line.empty() || line[0] != '"') return "expected a text in quotes after '" + detail::clip(key) + " ='";
        line.remove_prefix(1);

        std::string text;
        if (std::optional<std::string> error = readText(line, text)) return error;
        line = trimLeft(line);
        if (!line.empty()) return "unexpected '" + detail::clip(line) + "' after the text";
        return assign(key, std::move(text), number);
    }

    // Reads up to and over the closing quote.
    static std::optional<std::string> readText(std::string_view& line, std::string& out) {
        std::optional<std::string> badEscape;
        for (std::size_t i = 0; i < line.size(); ++i) {
            const char c = line[i];
            if (c == '"') {
                line.remove_prefix(i + 1);
                return badEscape;
            }
            if (c != '\\') {
                out += c;
                continue;
            }
            if (++i == line.size()) break;
            if (line[i] == '"' || line[i] == '\\') {
                out += line[i];
            } else if (line[i] == 'n') {
                out += '\n';
            } else if (line[i] == 'u') {
                if (const auto cp = readCodePoint(line.substr(i + 1))) {
                    appendUtf8(out, cp->first);
                    i += cp->second;
                } else if (!badEscape) {
                    badEscape = "bad escape '\\u' (write a code point in hex, as in \\u{1F600})";
                }
            } else {
                std::size_t end = i;
                detail::decodeUtf8(line, end);
                if (!badEscape)
                    badEscape = "unknown escape '\\" + std::string(line.substr(i, end - i)) +
                                "' (only \\\", \\\\, \\n and \\u{...} are allowed)";
                i = end - 1;
            }
        }
        return "no closing quote";
    }

    std::optional<std::string> assign(std::string_view key, std::string text, int number) {
        if (key == "language") {
            result.strings.setLanguage(text);
            return note(key, languageOn, number);
        }
        PluralForm form = PluralForm::Other;
        std::optional<StringId> id = Strings::find(key);
        const std::size_t dot = key.rfind('.');
        const bool named = !id && dot != std::string_view::npos && readForm(key.substr(dot + 1), form);
        if (named) id = Strings::find(key.substr(0, dot));
        if (!id) return "unknown key '" + detail::clip(key) + "'";
        if (std::optional<std::string> error = named ? result.strings.set(*id, form, std::move(text))
                                                     : result.strings.set(*id, std::move(text)))
            return error;
        return note(key, setOn[static_cast<std::size_t>(*id) * kForms + static_cast<std::size_t>(form)], number);
    }

    static bool readForm(std::string_view name, PluralForm& form) {
        for (std::size_t i = 0; i < kForms; ++i) {
            form = static_cast<PluralForm>(i);
            if (detail::pluralFormName(form) == name) return true;
        }
        return false;
    }

    // Remembers the line that set a text, and reports the one it replaces.
    static std::optional<std::string> note(std::string_view key, int& on, int number) {
        const int before = std::exchange(on, number);
        if (before == 0) return std::nullopt;
        return "'" + std::string(key) + "' was already set on line " + std::to_string(before) + "; this one is used";
    }
};

std::string inQuotes(std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '\n') {
            out += "\\n";
            continue;
        }
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    return out + '"';
}

}  // namespace

std::string StringsDiagnostic::format() const {
    return (line > 0 ? file + ":" + std::to_string(line) : file) + ": error: " + message;
}

StringsParseResult parseStrings(std::string_view text, std::string_view file) {
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
    Reader reader;
    std::vector<StringsDiagnostic>& problems = reader.result.diagnostics;
    for (int number = 1; !text.empty(); ++number) {
        const std::size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        if (line.ends_with('\r')) line.remove_suffix(1);
        std::optional<std::string> problem = reader.readLine(line, number);
        if (!problem || problems.size() > kMaxDiagnostics) continue;
        if (problems.size() == kMaxDiagnostics) problem = "too many problems: the ones from here on are not listed";
        problems.push_back({std::string(file), number, std::move(*problem)});
    }
    return std::move(reader.result);
}

std::string stringsTemplate() {
    std::string out =
        "# WidgetBox's own texts. To translate one, remove the '#' in front of its key and change the\n"
        "# text in quotes. What stays commented out is shown in English.\n"
        "#\n"
        "# {name} is a placeholder: keep it as it is, anywhere in the text. {{ and }} are braces.\n"
        "# In a text, \\\" is a quote, \\\\ a backslash, \\n a new line and \\u{1F600} a character by its code.\n"
        "#\n"
        "# A text with .one and .other depends on a number. Give it the forms your language has, out of\n"
        "# .zero, .one, .two, .few, .many and .other; .other is used for a form that is not there.\n"
        "\n"
        "# The language of this file, such as \"fr\" or \"pt-BR\". It decides which numbers use which form.\n"
        "#language = \"en\"\n";
    const Strings english;
    for (const StringId id : Strings::all()) {
        const std::string key(Strings::key(id));
        out += "\n# " + std::string(Strings::note(id)) + "\n";
        if (detail::isCounted(id)) {
            out += "#" + key + ".one = " + inQuotes(english.get(id, PluralForm::One)) + "\n";
            out += "#" + key + ".other = " + inQuotes(english.get(id)) + "\n";
        } else {
            out += "#" + key + " = " + inQuotes(english.get(id)) + "\n";
        }
    }
    return out;
}

}  // namespace wb
