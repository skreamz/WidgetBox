// The Lua 5.4 lexer.
//
// State layout (LexState, 64 bits; 0 is code):
//   bits 0-3   kind: 0 code, 1 long string, 2 long comment, 3/4 a '"'/'\'' short string continued
//              by a backslash at the previous line's end, 5/6 a '"'/'\'' short string inside a \z
//              skip (blank lines and leading blanks are skipped until the string's text resumes)
//   bits 4-31  0
//   bits 32-62 the long bracket's level (kinds 1 and 2): the exact number of '=', so a closer one
//              level short or long never closes it (preflight P4); a level above 2^31 - 1 (a line
//              over 2 GiB) saturates and sets kLexStateLossy (bit 63)
// No LexContext is used.
//
// One forward pass per line: every loop step consumes at least one byte, and the look-aheads
// (blanks before '(', a long bracket's '=' run, a label, an attribute, an escape) consume or skip
// what they read, so each byte is read a bounded number of times.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

#include "lex_scan.hpp"
#include "widgetbox/code/lexer.hpp"

namespace wb::code {
namespace {

using detail::identEnd;
using detail::inSet;
using detail::isBlank;
using detail::isDigit;
using detail::isHexDigit;
using detail::isIdentStart;
using detail::isSortedSet;
using detail::pushSpan;
using detail::skipBlanks;

enum Cls : std::uint16_t { kKeyword = 1, kConstant, kBuiltin, kFunction, kNumber, kString, kEscape, kComment };
constexpr std::array<std::string_view, 8> kClasses{"keyword", "constant", "builtin", "function",
                                                   "number",  "string",   "escape",  "comment"};

constexpr auto kKeywords = std::to_array<std::string_view>({
    "and", "break", "do", "else", "elseif", "end", "for", "function", "goto", "if", "in", "local", "not",
    "or", "repeat", "return", "then", "until", "while"});
constexpr auto kConstants = std::to_array<std::string_view>({"false", "nil", "true"});
// The standard globals and library tables.
constexpr auto kBuiltins = std::to_array<std::string_view>({
    "_G", "_VERSION", "assert", "collectgarbage", "coroutine", "debug", "dofile", "error", "getmetatable",
    "io", "ipairs", "load", "loadfile", "math", "next", "os", "package", "pairs", "pcall", "print",
    "rawequal", "rawget", "rawlen", "rawset", "require", "select", "setmetatable", "string", "table",
    "tonumber", "tostring", "type", "utf8", "warn", "xpcall"});
static_assert(isSortedSet(kKeywords) && isSortedSet(kConstants) && isSortedSet(kBuiltins));

enum Kind : unsigned { kCode = 0, kLongString, kLongComment, kShortDq, kShortSq, kShortDqZ, kShortSqZ };
constexpr LexState kKindMask = 0xF;
constexpr std::size_t kMaxLevel = 0x7FFFFFFF;

LexState longState(Kind kind, std::size_t level) {
    if (level > kMaxLevel) return kind | (LexState{kMaxLevel} << 32) | kLexStateLossy;
    return kind | (LexState{level} << 32);
}

LexState shortState(char quote, bool zskip) {
    if (zskip) return quote == '"' ? kShortDqZ : kShortSqZ;
    return quote == '"' ? kShortDq : kShortSq;
}

// At line[pos] == '[': the level of the long bracket opening there ("[==[" is 2), with `end` just
// past it, or false (with `end` past the '=' run read) when it is not one.
bool longOpener(std::string_view line, std::size_t pos, std::size_t& level, std::size_t& end) {
    std::size_t j = pos + 1;
    while (j < line.size() && line[j] == '=') ++j;
    end = j;
    if (j >= line.size() || line[j] != '[') return false;
    level = j - pos - 1;
    end = j + 1;
    return true;
}

// From `pos`, inside a long bracket of `level`: just past its closer, or line.size() with false
// when the line has none. Each ']' starts a candidate; a mismatched run of '=' is skipped whole.
bool longCloser(std::string_view line, std::size_t pos, std::size_t level, std::size_t& end) {
    std::size_t i = pos;
    for (;;) {
        const std::size_t close = line.find(']', i);
        if (close == std::string_view::npos) {
            end = line.size();
            return false;
        }
        std::size_t j = close + 1;
        while (j < line.size() && line[j] == '=') ++j;
        if (j < line.size() && line[j] == ']' && j - close - 1 == level) {
            end = j + 1;
            return true;
        }
        i = j;  // line[j] may be the next candidate ']'
    }
}

// At line[pos] == '\\' with a byte after it: just past a valid escape, or 0.
std::size_t escapeEnd(std::string_view line, std::size_t pos) {
    const std::size_t n = line.size();
    const char d = line[pos + 1];
    switch (d) {
        case 'a': case 'b': case 'f': case 'n': case 'r': case 't': case 'v':
        case '\\': case '"': case '\'': case 'z':
            return pos + 2;
        case 'x':
            if (pos + 3 < n && isHexDigit(static_cast<unsigned char>(line[pos + 2])) &&
                isHexDigit(static_cast<unsigned char>(line[pos + 3])))
                return pos + 4;
            return 0;
        case 'u': {
            if (pos + 2 >= n || line[pos + 2] != '{') return 0;
            std::size_t j = pos + 3;
            while (j < n && isHexDigit(static_cast<unsigned char>(line[j]))) ++j;
            if (j > pos + 3 && j < n && line[j] == '}') return j + 1;
            return 0;
        }
        default:
            if (isDigit(static_cast<unsigned char>(d))) {
                std::size_t j = pos + 1;
                unsigned value = 0;
                while (j < n && j < pos + 4 && isDigit(static_cast<unsigned char>(line[j])))
                    value = value * 10 + static_cast<unsigned>(line[j++] - '0');
                return value <= 255 ? j : 0;  // above 255 is malformed, as luac says
            }
            return 0;
    }
}

// At line[pos], a digit or a '.' before one: just past the number (decimal with fraction and
// exponent, or hexadecimal with fraction and binary 'p' exponent).
std::size_t numberEnd(std::string_view line, std::size_t pos) {
    const std::size_t n = line.size();
    const auto at = [&](std::size_t k) -> unsigned char { return k < n ? static_cast<unsigned char>(line[k]) : 0; };
    const bool hex = at(pos) == '0' && (at(pos + 1) == 'x' || at(pos + 1) == 'X');
    const auto digit = [&](unsigned char c) { return hex ? isHexDigit(c) : isDigit(c); };
    std::size_t j = hex ? pos + 2 : pos;
    while (digit(at(j))) ++j;
    if (at(j) == '.') {
        ++j;
        while (digit(at(j))) ++j;
    }
    const unsigned char e = at(j);
    if (hex ? (e == 'p' || e == 'P') : (e == 'e' || e == 'E')) {
        std::size_t k = j + 1;
        if (at(k) == '+' || at(k) == '-') ++k;
        if (isDigit(at(k))) {
            j = k;
            while (isDigit(at(j))) ++j;
        }
    }
    return j;
}

// Lexes a short string's text from `i`, the string's span having started at `start`, until its
// closing `quote` (i just past it, returns 0) or the line's end (i == size; returns the state
// that continues it on the next line, or 0 when it is unterminated). `zskip`: inside a \z skip.
LexState shortString(std::string_view line, std::size_t& i, std::size_t start, char quote, bool zskip,
                     std::vector<TextSpan>& out) {
    const std::size_t n = line.size();
    std::size_t piece = start;
    while (i < n) {
        const char c = line[i];
        if (zskip) {
            if (isBlank(static_cast<unsigned char>(c))) {
                ++i;
                continue;
            }
            zskip = false;
        }
        if (c == quote) {
            ++i;
            pushSpan(out, line, piece, i, kString);
            return 0;
        }
        if (c == '\\') {
            if (i + 1 == n) {  // backslash-newline: the string goes on
                pushSpan(out, line, piece, i, kString);
                pushSpan(out, line, i, n, kEscape);
                i = n;
                return shortState(quote, false);
            }
            if (const std::size_t e = escapeEnd(line, i)) {
                pushSpan(out, line, piece, i, kString);
                pushSpan(out, line, i, e, kEscape);
                zskip = line[i + 1] == 'z';
                i = piece = e;
                continue;
            }
        }
        ++i;
    }
    pushSpan(out, line, piece, n, kString);
    return zskip ? shortState(quote, true) : 0;
}

class LuaLexer final : public Lexer {
public:
    std::string_view name() const override { return "lua"; }
    std::span<const std::string_view> extensions() const override { return kExtensions; }
    std::span<const std::string_view> classes() const override { return kClasses; }
    const LanguageConfig& config() const override { return config_; }
    LexState lexLine(std::string_view line, LexState in, LexContext& ctx, std::vector<TextSpan>& out) const override;
    int indentChange(std::string_view line, LexState in, LexContext& ctx) const override;
    bool dedentsLine(std::string_view trimmedLine) const override;

private:
    static constexpr std::array<std::string_view, 1> kExtensions{".lua"};
    LanguageConfig config_{.lineComment = "--", .blockCommentStart = "--[[", .blockCommentEnd = "]]"};
};

LexState LuaLexer::lexLine(std::string_view line, LexState in, LexContext&, std::vector<TextSpan>& out) const {
    out.clear();
    const std::size_t n = line.size();
    std::size_t i = 0;

    // Resume the construct the line is entered in.
    switch (static_cast<unsigned>(in & kKindMask)) {
        case kLongString:
        case kLongComment: {
            const std::size_t level = static_cast<std::size_t>((in >> 32) & kMaxLevel);
            const bool closed = longCloser(line, 0, level, i);
            pushSpan(out, line, 0, i, (in & kKindMask) == kLongString ? kString : kComment);
            if (!closed) return in;
            break;
        }
        case kShortDq:
        case kShortSq:
        case kShortDqZ:
        case kShortSqZ: {
            const unsigned kind = static_cast<unsigned>(in & kKindMask);
            const char quote = (kind == kShortDq || kind == kShortDqZ) ? '"' : '\'';
            if (const LexState next = shortString(line, i, 0, quote, kind >= kShortDqZ, out); next != 0) return next;
            break;
        }
        default:
            // A `#!` line: only valid as the first line, so any line starting with it is one.
            if (line.starts_with("#!")) {
                pushSpan(out, line, 0, n, kComment);
                return 0;
            }
            break;
    }

    bool afterFunction = false;  // the next name (through a dotted or method path) is defined
    // In a `local` declaration's name list, and whether the last token was one of its names: an
    // attribute (<const>, <close>) follows only a name there.
    bool localNames = false, afterLocalName = false;
    while (i < n) {
        const char c = line[i];
        const auto uc = static_cast<unsigned char>(c);
        if (isBlank(uc)) {
            ++i;
            continue;
        }
        const bool namePending = afterFunction;
        afterFunction = false;
        const bool inLocalNames = localNames, attribAllowed = afterLocalName;
        localNames = afterLocalName = false;

        if (isIdentStart(uc)) {
            const std::size_t b = i;
            i = identEnd(line, i);
            const std::string_view word = line.substr(b, i - b);
            if (inSet(kKeywords, word)) {
                pushSpan(out, line, b, i, kKeyword);
                afterFunction = word == "function";
                localNames = word == "local";
                continue;
            }
            if (inLocalNames) localNames = afterLocalName = true;
            if (inSet(kConstants, word)) {
                pushSpan(out, line, b, i, kConstant);
                continue;
            }
            // A field (after '.' or ':', not the '..' operator) is not the global of that name.
            const bool field = b > 0 && (line[b - 1] == ':' || (line[b - 1] == '.' && !(b > 1 && line[b - 2] == '.')));
            if (!field && inSet(kBuiltins, word)) {
                pushSpan(out, line, b, i, kBuiltin);
                continue;
            }
            const std::size_t next = skipBlanks(line, i);
            const char after = next < n ? line[next] : '\0';
            if (after == '(') {
                pushSpan(out, line, b, i, kFunction);
            } else if (namePending) {
                if (after == '.' || after == ':')
                    afterFunction = true;
                else
                    pushSpan(out, line, b, i, kFunction);
            }
            i = next;
            continue;
        }
        if (isDigit(uc) || (c == '.' && i + 1 < n && isDigit(static_cast<unsigned char>(line[i + 1])))) {
            const std::size_t e = numberEnd(line, i);
            pushSpan(out, line, i, e, kNumber);
            i = e;
            continue;
        }
        switch (c) {
            case '"':
            case '\'': {
                const std::size_t b = i++;
                if (const LexState next = shortString(line, i, b, c, false, out); next != 0) return next;
                continue;
            }
            case '-':
                if (i + 1 < n && line[i + 1] == '-') {
                    std::size_t level = 0, end = 0;
                    if (i + 2 < n && line[i + 2] == '[' && longOpener(line, i + 2, level, end)) {
                        const bool closed = longCloser(line, end, level, end);
                        pushSpan(out, line, i, end, kComment);
                        if (!closed) return longState(kLongComment, level);
                        i = end;
                        continue;
                    }
                    pushSpan(out, line, i, n, kComment);
                    return 0;
                }
                ++i;
                continue;
            case '[': {
                std::size_t level = 0, end = 0;
                if (longOpener(line, i, level, end)) {
                    const bool closed = longCloser(line, end, level, end);
                    pushSpan(out, line, i, end, kString);
                    if (!closed) return longState(kLongString, level);
                }
                i = end;  // past the long string, or past the '[' and its '=' run
                continue;
            }
            case '.':
                if (namePending) afterFunction = true;
                i += (i + 1 < n && line[i + 1] == '.') ? 2 : 1;
                continue;
            case ':':
                if (i + 1 < n && line[i + 1] == ':') {
                    // A label: ::name::
                    const std::size_t nameAt = skipBlanks(line, i + 2);
                    if (nameAt < n && isIdentStart(static_cast<unsigned char>(line[nameAt]))) {
                        const std::size_t close = skipBlanks(line, identEnd(line, nameAt));
                        if (close + 1 < n && line[close] == ':' && line[close + 1] == ':') {
                            pushSpan(out, line, i, close + 2, kConstant);
                            i = close + 2;
                            continue;
                        }
                    }
                    i += 2;
                    continue;
                }
                if (namePending) afterFunction = true;
                ++i;
                continue;
            case ',':
                localNames = inLocalNames;
                ++i;
                continue;
            case '<': {
                // An attribute, <const> or <close>, after a name in a local declaration.
                const std::size_t nameAt = skipBlanks(line, i + 1);
                if (attribAllowed && nameAt < n && isIdentStart(static_cast<unsigned char>(line[nameAt]))) {
                    const std::size_t nameEnd = identEnd(line, nameAt);
                    const std::string_view word = line.substr(nameAt, nameEnd - nameAt);
                    const std::size_t close = skipBlanks(line, nameEnd);
                    if ((word == "const" || word == "close") && close < n && line[close] == '>') {
                        pushSpan(out, line, i, close + 1, kKeyword);
                        localNames = true;
                        i = close + 1;
                        continue;
                    }
                }
                ++i;
                continue;
            }
            default:
                ++i;
                continue;
        }
    }
    return 0;
}

// Auto-indent (Decisions "Editing plug-ins"): block openers minus closers outside strings and
// comments. Closers before any other token of the line dedented the line itself (electric
// dedent, or the user), so they do not count again: `end)` after a `f(function()` block is 0.
int LuaLexer::indentChange(std::string_view line, LexState in, LexContext& ctx) const {
    int depth = 0;
    bool leading = true;  // no token but closers seen yet
    const auto closer = [&] {
        if (depth > 0 || !leading) --depth;
    };
    std::vector<TextSpan> spans;
    detail::forEachCodeRun(*this, detail::nonCodeClasses(*this), line, in, ctx, spans, [&](std::size_t b, std::size_t e) {
        std::size_t i = b;
        while (i < e) {
            const auto c = static_cast<unsigned char>(line[i]);
            if (isBlank(c)) {
                ++i;
                continue;
            }
            if (detail::isIdentByte(c)) {  // a word, or a number with its suffix
                const std::size_t j = std::min(identEnd(line, i), e);
                const std::string_view word = line.substr(i, j - i);
                if (word == "function" || word == "then" || word == "do" || word == "repeat") {
                    ++depth;
                    leading = false;
                } else if (word == "else") {
                    if (leading) ++depth;  // `else` opens the block after it; inside a line it is neutral
                    leading = false;
                } else if (word == "end" || word == "until") {
                    closer();
                } else {
                    leading = false;
                }
                i = j;
                continue;
            }
            if (c == '(' || c == '{') {
                ++depth;
                leading = false;
            } else if (c == ')' || c == '}') {
                closer();
            } else {
                leading = false;
            }
            ++i;
        }
    });
    return detail::sign(depth);
}

bool LuaLexer::dedentsLine(std::string_view trimmedLine) const {
    const std::size_t i = skipBlanks(trimmedLine, 0);
    if (i < trimmedLine.size() && isIdentStart(static_cast<unsigned char>(trimmedLine[i]))) {
        const std::string_view word = trimmedLine.substr(i, identEnd(trimmedLine, i) - i);
        if (word == "end" || word == "else" || word == "elseif" || word == "until") return true;
    }
    return Lexer::dedentsLine(trimmedLine);
}

}  // namespace

std::shared_ptr<const Lexer> luaLexer() {
    static const std::shared_ptr<const Lexer> lexer = std::make_shared<const LuaLexer>();
    return lexer;
}

}  // namespace wb::code
