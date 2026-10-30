#pragma once
// Scanning helpers shared by the lexers and the default indent rules (internal to
// widgetbox::code).

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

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

constexpr bool isHexDigit(unsigned char c) {
    return isDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

// `line` from `pos`: the first position at or after it that is not a space or tab.
constexpr std::size_t skipBlanks(std::string_view line, std::size_t pos) {
    while (pos < line.size() && isBlank(static_cast<unsigned char>(line[pos]))) ++pos;
    return pos;
}

// `line` from `pos`, where line[pos] starts an identifier: the position just past it.
constexpr std::size_t identEnd(std::string_view line, std::size_t pos) {
    while (pos < line.size() && isIdentByte(static_cast<unsigned char>(line[pos]))) ++pos;
    return pos;
}

// A keyword set: sorted (static_assert(isSortedSet(set)) where it is defined), searched with
// std::binary_search.
template <std::size_t N>
constexpr bool isSortedSet(const std::array<std::string_view, N>& set) {
    return std::is_sorted(set.begin(), set.end()) && std::adjacent_find(set.begin(), set.end()) == set.end();
}
template <std::size_t N>
bool inSet(const std::array<std::string_view, N>& set, std::string_view word) {
    return std::binary_search(set.begin(), set.end(), word);
}

// Appends the span [begin, end) of class `cls` to `out`, trimmed of leading and trailing spaces
// and tabs (no lexer span starts or ends with one); an empty or all-blank range adds nothing.
// Lexers emit spans in order, so `out` stays sorted and non-overlapping.
inline void pushSpan(std::vector<TextSpan>& out, std::string_view line, std::size_t begin, std::size_t end,
                     std::uint16_t cls) {
    while (begin < end && isBlank(static_cast<unsigned char>(line[begin]))) ++begin;
    while (end > begin && isBlank(static_cast<unsigned char>(line[end - 1]))) --end;
    if (begin >= end || end > std::numeric_limits<std::uint32_t>::max()) return;
    out.push_back({static_cast<std::uint32_t>(begin), static_cast<std::uint32_t>(end), cls});
}

// `line` from `pos`: the position just past the run of `c` starting there (pos itself when
// line[pos] is not `c`).
constexpr std::size_t runEnd(std::string_view line, std::size_t pos, char c) {
    while (pos < line.size() && line[pos] == c) ++pos;
    return pos;
}

// `line` from `pos`: the position just past the run of `c` starting there, reading at most `max`
// bytes (so a look-ahead for a closer of bounded length stays bounded).
constexpr std::size_t runEnd(std::string_view line, std::size_t pos, char c, std::size_t max) {
    const std::size_t stop = pos + std::min(max, line.size() - std::min(pos, line.size()));
    while (pos < stop && line[pos] == c) ++pos;
    return pos;
}

// A stack of string frames for one line (preflight P5): the first Cap frames, which a LexState
// can carry (interned), and the frames past them, allocated only on a line nested that deep and
// never carried in a state, so the closers on that line still pop them.
template <class Frame, std::size_t Cap>
struct FrameStack {
    std::array<Frame, Cap> f{};
    std::vector<Frame> deeper;
    std::size_t n = 0;

    bool empty() const { return n == 0; }
    bool overCap() const { return n > Cap; }
    Frame at(std::size_t k) const { return k < Cap ? f[k] : deeper[k - Cap]; }
    Frame& top() { return n > Cap ? deeper.back() : f[n - 1]; }
    void push(Frame frame) {
        if (n < Cap)
            f[n] = frame;
        else
            deeper.push_back(frame);
        ++n;
    }
    void pop() {
        if (n > Cap) deeper.pop_back();
        --n;
    }
};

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

// The 1-based classes() indices of a lexer's "string", "escape" and "comment" classes (0 when it
// has no such class): the spans that are not code, for the indent rules and pairing.
struct NonCodeClasses {
    std::uint16_t string = 0, escape = 0, comment = 0;
    bool any() const { return string != 0 || escape != 0 || comment != 0; }
    bool contains(std::uint16_t cls) const { return cls != 0 && (cls == string || cls == escape || cls == comment); }
};

inline NonCodeClasses nonCodeClasses(const Lexer& lexer) {
    NonCodeClasses nc;
    const auto classes = lexer.classes();
    for (std::size_t i = 0; i < classes.size() && i < 0xFFFF; ++i) {
        const auto cls = static_cast<std::uint16_t>(i + 1);
        if (classes[i] == "string") nc.string = cls;
        else if (classes[i] == "escape") nc.escape = cls;
        else if (classes[i] == "comment") nc.comment = cls;
    }
    return nc;
}

// Lexes `line` entered in `in` (into `spans`) and calls fn(begin, end) for each maximal run of
// bytes outside the spans of the classes in `nc`, in order; one pass over the line.
template <class Fn>
void forEachCodeRun(const Lexer& lexer, const NonCodeClasses& nc, std::string_view line, LexState in, LexContext& ctx,
                    std::vector<TextSpan>& spans, Fn&& fn) {
    lexer.lexLine(line, in, ctx, spans);
    std::size_t pos = 0;
    for (const TextSpan& sp : spans) {
        if (!nc.contains(sp.cls)) continue;
        const std::size_t b = std::min<std::size_t>(sp.begin, line.size());
        const std::size_t e = std::min<std::size_t>(sp.end, line.size());
        if (b > pos) fn(pos, b);
        pos = std::max(pos, e);
    }
    if (pos < line.size()) fn(pos, line.size());
}

// The sign of n: -1, 0 or 1.
constexpr int sign(int n) { return (n > 0) - (n < 0); }

}  // namespace wb::code::detail
