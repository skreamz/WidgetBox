#pragma once
// Scanning helpers shared by the lexers and the default indent rules (internal to
// widgetbox::code).

#include <cstddef>
#include <memory>
#include <span>
#include <string_view>

#include "widgetbox/code/lexer.hpp"

namespace wb::code::detail {

// The built-in lexers, in lookup order (lexerForName and lexerForPath search them).
std::span<const std::shared_ptr<const Lexer>> builtinLexers();

constexpr bool isAsciiLetter(unsigned char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
constexpr bool isDigit(unsigned char c) { return c >= '0' && c <= '9'; }
constexpr bool isBlank(unsigned char c) { return c == ' ' || c == '\t'; }

// Identifiers: ASCII letters, '_' and every byte >= 0x80 (so UTF-8 identifiers stay whole) start
// one; digits may follow.
constexpr bool isIdentStart(unsigned char c) { return isAsciiLetter(c) || c == '_' || c >= 0x80; }
constexpr bool isIdentByte(unsigned char c) { return isIdentStart(c) || isDigit(c); }

constexpr char asciiLower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

constexpr bool equalsIgnoreAsciiCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (asciiLower(a[i]) != asciiLower(b[i])) return false;
    return true;
}

// `line` from `pos`, where line[pos] opens a run quoted by itself: the position just past the
// closing quote, skipping backslash escapes, or line.size() when the run is unterminated.
constexpr std::size_t skipQuoted(std::string_view line, std::size_t pos) {
    const char quote = line[pos];
    std::size_t i = pos + 1;
    while (i < line.size()) {
        const char c = line[i];
        if (c == '\\') {
            i += 2;
            continue;
        }
        ++i;
        if (c == quote) return i;
    }
    return line.size();
}

}  // namespace wb::code::detail
