#pragma once
// Whole-document reference lexers for the oracle test (test_lexer_oracle.cpp). Each one scans the
// whole text as one stream (strings, holes and fields nest on the call stack), so it sees every
// byte of cross-line context, and gives each byte a coarse class: 'C' comment, 'S' string (or
// escape), 'O' anything else. The line lexers, threaded through their LexState, must give the
// same classes on every non-blank byte; a difference means their state lost something that
// affects later lines (or the two disagree on the grammar). They follow the line lexers' own
// documented grammar (Decisions "Lexers" and the rulings), not the languages' full one.

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace wb::code::test::ref {

constexpr bool isBlank(unsigned char c) { return c == ' ' || c == '\t'; }
constexpr bool isDigit(unsigned char c) { return c >= '0' && c <= '9'; }
constexpr bool isIdentStart(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c >= 0x80;
}
constexpr bool isIdentByte(unsigned char c) { return isIdentStart(c) || isDigit(c); }
constexpr bool isHex(unsigned char c) { return isDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }

// What a nested construct ended on.
enum class End { Closed, Eol, Eof, StringEnd };

struct Base {
    const std::string& s;
    std::vector<char>& k;
    std::size_t N;
    bool bad = false;  // nested past what the line lexer's state carries: the document is skipped
    Base(const std::string& text, std::vector<char>& classes) : s(text), k(classes), N(text.size()) {
        k.assign(N, 'O');
    }
    unsigned char at(std::size_t p) const { return p < N ? static_cast<unsigned char>(s[p]) : 0; }
    void mark(std::size_t a, std::size_t b, char c) {
        for (; a < b && a < N; ++a) k[a] = c;
    }
    std::size_t eol(std::size_t p) const {
        while (p < N && s[p] != '\n') ++p;
        return p;
    }
    std::size_t identEnd(std::size_t p) const {
        while (p < N && isIdentByte(at(p))) ++p;
        return p;
    }
    std::size_t skipBlanks(std::size_t p) const {
        while (p < N && isBlank(at(p))) ++p;
        return p;
    }
    std::size_t runOf(std::size_t p, char c) const {
        while (p < N && s[p] == c) ++p;
        return p;
    }
    std::string_view word(std::size_t b, std::size_t e) const { return std::string_view(s).substr(b, e - b); }
};

// ---------------------------------------------------------------------------------------- C++
struct CppRef : Base {
    using Base::Base;
    bool firstTok = true;

    std::size_t escapeEnd(std::size_t pos) const {
        const auto braced = [&](std::size_t q) -> std::size_t {
            if (at(q) != '{') return 0;
            std::size_t j = q + 1;
            while (j < N && j < q + 1 + 128) {
                const unsigned char c = at(j);
                if (c == '}') return j > q + 1 ? j + 1 : 0;
                if (!((isIdentStart(c) && c < 0x80) || isDigit(c) || c == ' ' || c == '-')) return 0;
                ++j;
            }
            return 0;
        };
        const auto hexRun = [&](std::size_t q, std::size_t n) -> std::size_t {
            for (std::size_t m = 0; m < n; ++m)
                if (!isHex(at(q + m))) return 0;
            return q + n;
        };
        switch (at(pos + 1)) {
            case '\'': case '"': case '?': case '\\': case 'a': case 'b': case 'f': case 'n': case 'r': case 't':
            case 'v':
                return pos + 2;
            case 'x': {
                if (at(pos + 2) == '{') return braced(pos + 2);
                std::size_t j = pos + 2;
                while (isHex(at(j))) ++j;
                return j > pos + 2 ? j : 0;
            }
            case 'o':
            case 'N':
                return braced(pos + 2);
            case 'u':
                return at(pos + 2) == '{' ? braced(pos + 2) : hexRun(pos + 2, 4);
            case 'U':
                return hexRun(pos + 2, 8);
            default: {
                std::size_t j = pos + 1;
                while (j < pos + 4 && at(j) >= '0' && at(j) <= '7') ++j;
                return j > pos + 1 ? j : 0;
            }
        }
    }
    std::size_t numberEnd(std::size_t p) const {
        std::size_t j = p + 1;
        while (j < N) {
            const unsigned char c = at(j);
            if ((c == 'e' || c == 'E' || c == 'p' || c == 'P') && (at(j + 1) == '+' || at(j + 1) == '-'))
                j += 2;
            else if (isIdentByte(c) || c == '.')
                ++j;
            else if (c == '\'' && isIdentByte(at(j + 1)))
                j += 2;
            else
                break;
        }
        return j;
    }
    std::size_t suffix(std::size_t p) const { return isIdentStart(at(p)) ? identEnd(p) : p; }

    // A literal from `begin`, quote at q: a backslash before a newline splices.
    std::size_t literal(std::size_t begin, std::size_t q) {
        const char quote = s[q];
        std::size_t p = q + 1;
        while (p < N) {
            const char c = s[p];
            if (c == '\n') break;
            if (c == '\\') {
                if (p + 1 >= N || s[p + 1] == '\n') {
                    p += 2;
                    continue;
                }
                if (const std::size_t e = escapeEnd(p)) {
                    p = e;
                    continue;
                }
                p += at(p + 1) < 0x80 ? 2 : 1;
                continue;
            }
            ++p;
            if (c == quote) {
                p = suffix(p);
                break;
            }
        }
        if (p > N) p = N;
        mark(begin, p, 'S');
        return p;
    }
    std::size_t raw(std::size_t begin, std::size_t q) {
        const std::size_t d = q + 1;
        std::size_t j = d;
        while (j < N && j - d <= 16 && at(j) > 0x20 && at(j) < 0x7f && at(j) != '(' && at(j) != ')' && at(j) != '\\')
            ++j;
        if (j >= N || s[j] != '(' || j - d > 16) {
            const std::size_t e = eol(begin);
            mark(begin, e, 'S');
            return e;
        }
        const std::string closer = ")" + s.substr(d, j - d) + "\"";
        const std::size_t f = s.find(closer, j + 1);
        const std::size_t e = f == std::string::npos ? N : suffix(f + closer.size());
        mark(begin, e, 'S');
        return e;
    }
    std::size_t blockComment(std::size_t p) {
        const std::size_t f = s.find("*/", p + 2);
        const std::size_t e = f == std::string::npos ? N : f + 2;
        mark(p, e, 'C');
        return e;
    }
    std::size_t lineComment(std::size_t p) {
        std::size_t b = p;
        for (;;) {
            const std::size_t e = eol(p);
            mark(b, e, 'C');
            if (e < N && e > p && s[e - 1] == '\\') {
                p = e + 1;
                b = p;
                if (p >= N) return N;
                if (s[p] == '\n') return p;  // an empty line ends it
                continue;
            }
            return e;
        }
    }
    std::size_t token(std::size_t p, bool header) {
        const char c = s[p];
        if (c == '/' && at(p + 1) == '/') return lineComment(p);
        if (c == '/' && at(p + 1) == '*') return blockComment(p);
        if (c == '"' || c == '\'') return literal(p, p);
        if (c == '<' && header) {
            std::size_t e = p + 1;
            while (e < N && s[e] != '\n' && s[e] != '>') ++e;
            e = (e < N && s[e] == '>') ? e + 1 : e;
            mark(p, e, 'S');
            return e;
        }
        if (isIdentStart(at(p))) {
            const std::size_t e = identEnd(p);
            const std::string_view w = word(p, e);
            if (at(e) == '"' || at(e) == '\'') {
                if (w == "L" || w == "u" || w == "U" || w == "u8") return literal(p, e);
                if ((w == "R" || w == "LR" || w == "uR" || w == "UR" || w == "u8R") && at(e) == '"') return raw(p, e);
            }
            return e;
        }
        if (isDigit(at(p)) || (c == '.' && isDigit(at(p + 1)))) return numberEnd(p);
        return p + 1;
    }
    // Whether the text after a directive name at `from` is the literal 0 (or false) alone.
    bool deadExpression(std::size_t from, bool orFalse) const {
        const std::size_t z = skipBlanks(from);
        if (z == from) return false;
        std::size_t e = 0;
        if (at(z) == '0')
            e = z + 1;
        else if (orFalse && isIdentStart(at(z)) && word(z, identEnd(z)) == "false")
            e = z + 5;
        else
            return false;
        const std::size_t r = skipBlanks(e);
        return r >= N || s[r] == '\n' || (at(r) == '/' && (at(r + 1) == '/' || at(r + 1) == '*'));
    }
    std::size_t directive(std::size_t p) {
        const std::size_t b = skipBlanks(p + 1);
        const std::size_t ne = isIdentStart(at(b)) ? identEnd(b) : b;
        const std::string_view name = word(b, ne);
        if (name == "if" && deadExpression(ne, false)) return region(p);
        bool header = name == "include" || name == "include_next" || name == "import" || name == "embed";
        p = ne;
        while (p < N) {
            const char c = s[p];
            if (c == '\n') return p;
            if (isBlank(static_cast<unsigned char>(c))) {
                ++p;
                continue;
            }
            if (c == '\\' && at(p + 1) == '\n') {  // a splice: the operand may still follow
                p += 2;
                continue;
            }
            const bool h = header;
            header = false;
            p = token(p, h);
        }
        return p;
    }
    // From an `#if 0` line's '#'.
    std::size_t region(std::size_t p) {
        std::size_t ls = p;
        std::size_t e = eol(p);
        mark(ls, e, 'C');
        std::size_t depth = 1;
        p = e;
        while (p < N) {
            ++p;  // the newline
            ls = p;
            e = eol(p);
            const std::size_t h = skipBlanks(ls);
            if (h < e && at(h) == '#') {
                const std::size_t b = skipBlanks(h + 1);
                const std::size_t ne = isIdentStart(at(b)) ? identEnd(b) : b;
                const std::string_view name = word(b, ne);
                if (name == "if" || name == "ifdef" || name == "ifndef") {
                    ++depth;
                } else if (name == "else" || name == "elifdef" || name == "elifndef" ||
                           (name == "elif" && !deadExpression(ne, true))) {
                    if (depth == 1) {
                        firstTok = true;
                        return ls;  // lexed as code by the caller
                    }
                } else if (name == "endif") {
                    --depth;
                }
            }
            mark(ls, e, 'C');
            p = e;
            if (depth == 0) return p;
        }
        return p;
    }
    void run() {
        std::size_t p = 0;
        while (p < N) {
            const char c = s[p];
            if (c == '\n') {
                firstTok = true;
                ++p;
                continue;
            }
            if (isBlank(static_cast<unsigned char>(c))) {
                ++p;
                continue;
            }
            const bool first = firstTok;
            firstTok = false;
            p = c == '#' && first ? directive(p) : token(p, false);
        }
    }
};

// ----------------------------------------------------------------------------------------- C#
struct CsRef : Base {
    using Base::Base;
    enum Kind { kReg, kVerb, kRaw };
    bool firstTok = true;
    int frames = 0;

    std::size_t escapeEnd(std::size_t pos) const {
        const auto hexRun = [&](std::size_t from, std::size_t mn, std::size_t mx) -> std::size_t {
            std::size_t j = from;
            while (j < N && j < from + mx && isHex(at(j))) ++j;
            return j - from >= mn ? j : 0;
        };
        switch (at(pos + 1)) {
            case '\'': case '"': case '\\': case '0': case 'a': case 'b': case 'e': case 'f': case 'n': case 'r':
            case 't': case 'v':
                return pos + 2;
            case 'x': return hexRun(pos + 2, 1, 4);
            case 'u': return hexRun(pos + 2, 4, 4);
            case 'U': return hexRun(pos + 2, 8, 8);
            default: return 0;
        }
    }
    std::size_t numberEnd(std::size_t pos) const {
        const auto digits = [&](std::size_t j, bool hex) {
            while (at(j) == '_' || (hex ? isHex(at(j)) : isDigit(at(j)))) ++j;
            return j;
        };
        std::size_t j = 0;
        const auto b = static_cast<unsigned char>(at(pos + 1) | 0x20);
        if (at(pos) == '0' && (b == 'x' || b == 'b')) {
            j = digits(pos + 2, b == 'x');
        } else {
            j = digits(pos, false);
            if (at(j) == '.' && isDigit(at(j + 1))) j = digits(j + 1, false);
            if ((at(j) | 0x20) == 'e') {
                std::size_t q = j + 1;
                if (at(q) == '+' || at(q) == '-') ++q;
                if (isDigit(at(q))) j = digits(q, false);
            }
        }
        while (isIdentByte(at(j))) ++j;
        return j;
    }
    End str(std::size_t& p, Kind kind, bool interp, std::size_t quotes, std::size_t braces) {
        if (++frames > 30) bad = true;
        const End r = strBody(p, kind, interp, quotes, braces);
        --frames;
        return r;
    }
    End strBody(std::size_t& p, Kind kind, bool interp, std::size_t quotes, std::size_t braces) {
        while (p < N) {
            const char c = s[p];
            if (c == '\n') {
                if (kind == kReg) return End::Eol;
                ++p;
                continue;
            }
            if (c == '\\' && kind == kReg) {
                if (p + 1 >= N || s[p + 1] == '\n') {
                    mark(p, p + 1, 'S');
                    ++p;
                    continue;
                }
                if (const std::size_t e = escapeEnd(p)) {
                    mark(p, e, 'S');
                    p = e;
                    continue;
                }
                const char nx = s[p + 1];
                const std::size_t step =
                    static_cast<unsigned char>(nx) < 0x80 && !(interp && (nx == '{' || nx == '}')) ? 2 : 1;
                mark(p, p + step, 'S');
                p += step;
                continue;
            }
            if (c == '"') {
                if (kind == kRaw) {
                    const std::size_t e = runOf(p, '"');
                    mark(p, e, 'S');
                    const bool closes = e - p >= quotes;
                    p = e;
                    if (closes) return close(p);
                    continue;
                }
                if (kind == kVerb && at(p + 1) == '"') {
                    mark(p, p + 2, 'S');
                    p += 2;
                    continue;
                }
                mark(p, p + 1, 'S');
                ++p;
                return close(p);
            }
            if (interp && (c == '{' || c == '}')) {
                if (kind != kRaw) {
                    if (at(p + 1) == static_cast<unsigned char>(c)) {
                        mark(p, p + 2, 'S');
                        p += 2;
                        continue;
                    }
                    if (c == '{') {
                        ++p;
                        const End r = hole(p, kind, quotes, braces);
                        if (r == End::Eof || r == End::Eol) return r;
                        continue;  // closed, or the string ends at p
                    }
                } else if (c == '{') {
                    const std::size_t e = runOf(p, '{');
                    if (e - p >= braces) {
                        mark(p, e - braces, 'S');
                        p = e;
                        const End r = hole(p, kind, quotes, braces);
                        if (r == End::Eof || r == End::Eol) return r;
                        continue;
                    }
                    mark(p, e, 'S');
                    p = e;
                    continue;
                }
            }
            mark(p, p + 1, 'S');
            ++p;
        }
        return End::Eof;
    }
    End close(std::size_t& p) {
        if ((at(p) == 'u' || at(p) == 'U') && at(p + 1) == '8' && !isIdentByte(at(p + 2))) {
            mark(p, p + 2, 'S');
            p += 2;
        }
        return End::Closed;
    }
    End hole(std::size_t& p, Kind ownerKind, std::size_t quotes, std::size_t braces) {
        if (++frames > 30) bad = true;
        const End r = holeBody(p, ownerKind, quotes, braces);
        --frames;
        return r;
    }
    End holeBody(std::size_t& p, Kind ownerKind, std::size_t quotes, std::size_t braces) {
        std::size_t depth = 0;
        bool spec = false;
        while (p < N) {
            const char c = s[p];
            if (spec) {
                if (c == '\n') {
                    if (ownerKind == kReg) return End::Eol;
                    ++p;
                    continue;
                }
                if (c == '}') {
                    std::size_t e = p;
                    while (e < N && e < p + braces && s[e] == '}') ++e;
                    if (e - p >= braces) {
                        p = e;
                        return End::Closed;
                    }
                    mark(p, p + 1, 'S');
                    ++p;
                    continue;
                }
                if (c == '"') {
                    if (ownerKind == kRaw) {
                        const std::size_t e = runOf(p, '"');
                        if (e - p < quotes) {
                            mark(p, e, 'S');
                            p = e;
                            continue;
                        }
                    } else if (ownerKind == kVerb && at(p + 1) == '"') {
                        mark(p, p + 2, 'S');
                        p += 2;
                        continue;
                    }
                    return End::StringEnd;
                }
                mark(p, p + 1, 'S');
                ++p;
                continue;
            }
            if (c == '\n' || isBlank(static_cast<unsigned char>(c))) {
                ++p;
                continue;
            }
            switch (c) {
                case '(': case '[': case '{':
                    ++depth;
                    ++p;
                    continue;
                case ')': case ']':
                    if (depth) --depth;
                    ++p;
                    continue;
                case '}': {
                    if (depth) {
                        --depth;
                        ++p;
                        continue;
                    }
                    std::size_t e = p;
                    while (e < N && e < p + braces && s[e] == '}') ++e;
                    if (e - p < braces) {
                        ++p;
                        continue;
                    }
                    p = e;
                    return End::Closed;
                }
                case ':':
                    if (at(p + 1) == ':') {
                        p += 2;
                        continue;
                    }
                    ++p;
                    if (depth == 0) spec = true;
                    continue;
                default:
                    break;
            }
            if (token(p, false) == End::Eof) return End::Eof;
        }
        return End::Eof;
    }
    End token(std::size_t& p, bool top) {
        const char c = s[p];
        const bool first = firstTok && top;
        firstTok = false;
        if (c == '#' && first) {
            const std::size_t e = eol(p);
            const std::size_t b = skipBlanks(p + 1);
            const std::size_t ne = isIdentStart(at(b)) ? identEnd(b) : b;
            const std::string_view name = word(b, ne);
            if (name == "region" || name == "endregion" || name == "error" || name == "warning" || name == "pragma") {
                p = e;  // a message: no strings or comments in it
                return End::Closed;
            }
            std::size_t q = ne;
            while (q < e) {
                if (s[q] == '/' && at(q + 1) == '/') {
                    mark(q, e, 'C');
                    break;
                }
                if (s[q] == '"') {
                    std::size_t r = q + 1;
                    while (r < e && s[r] != '"') ++r;
                    r = r < e ? r + 1 : e;
                    mark(q, r, 'S');
                    q = r;
                    continue;
                }
                ++q;
            }
            p = e;
            return End::Closed;
        }
        if (isIdentStart(at(p))) {
            p = identEnd(p);
            return End::Closed;
        }
        if (c == '@') {
            if (at(p + 1) == '"') return openStr(p, p + 2, kVerb, false, 0, 1);
            if (at(p + 1) == '$' && at(p + 2) == '"') return openStr(p, p + 3, kVerb, true, 0, 1);
            if (isIdentStart(at(p + 1))) {
                p = identEnd(p + 1);
                return End::Closed;
            }
        }
        if (c == '$') {
            const std::size_t e = runOf(p, '$');
            if (at(e) == '@' && at(e + 1) == '"') return openStr(p, e + 2, kVerb, true, 0, 1);
            if (at(e) == '"') return quotesAt(p, e, e - p);
            p = e;
            return End::Closed;
        }
        if (c == '"') return quotesAt(p, p, 0);
        if (c == '\'') {
            const std::size_t b = p;
            ++p;
            while (p < N && s[p] != '\n') {
                const char d = s[p];
                if (d == '\\' && p + 1 < N && s[p + 1] != '\n') {
                    if (const std::size_t e = escapeEnd(p)) {
                        p = e;
                        continue;
                    }
                    p += static_cast<unsigned char>(s[p + 1]) < 0x80 ? 2 : 1;
                    continue;
                }
                ++p;
                if (d == '\'') break;
            }
            mark(b, p, 'S');
            return End::Closed;
        }
        if (isDigit(at(p)) || (c == '.' && isDigit(at(p + 1)) && !(p > 0 && s[p - 1] == '.'))) {
            p = numberEnd(p);
            return End::Closed;
        }
        if (c == '/' && at(p + 1) == '/') {
            const std::size_t e = eol(p);
            mark(p, e, 'C');
            p = e;
            return End::Closed;
        }
        if (c == '/' && at(p + 1) == '*') {
            const std::size_t f = s.find("*/", p + 2);
            const std::size_t e = f == std::string::npos ? N : f + 2;
            mark(p, e, 'C');
            p = e;
            return f == std::string::npos ? End::Eof : End::Closed;
        }
        ++p;
        return End::Closed;
    }
    End quotesAt(std::size_t& p, std::size_t quoteAt, std::size_t dollars) {
        const std::size_t q = runOf(quoteAt, '"') - quoteAt;
        if (q < 3) return openStr(p, quoteAt + 1, kReg, dollars > 0, 0, 1);
        if (q > 15 || dollars > 15) {
            const std::size_t e = eol(p);
            mark(p, e, 'S');
            p = e;
            return End::Closed;
        }
        return openStr(p, quoteAt + q, kRaw, dollars > 0, q, dollars > 0 ? dollars : 1);
    }
    End openStr(std::size_t& p, std::size_t textAt, Kind kind, bool interp, std::size_t q, std::size_t braces) {
        mark(p, textAt, 'S');
        p = textAt;
        return str(p, kind, interp, q, braces) == End::Eof ? End::Eof : End::Closed;
    }
    void run() {
        std::size_t p = 0;
        while (p < N) {
            const char c = s[p];
            if (c == '\n') {
                firstTok = true;
                ++p;
                continue;
            }
            if (isBlank(static_cast<unsigned char>(c))) {
                ++p;
                continue;
            }
            token(p, true);
        }
    }
};

// ---------------------------------------------------------------------------------------- Lua
struct LuaRef : Base {
    using Base::Base;

    std::size_t escapeEnd(std::size_t pos) const {
        const unsigned char d = at(pos + 1);
        switch (d) {
            case 'a': case 'b': case 'f': case 'n': case 'r': case 't': case 'v': case '\\': case '"': case '\'':
            case 'z':
                return pos + 2;
            case 'x':
                return isHex(at(pos + 2)) && isHex(at(pos + 3)) ? pos + 4 : 0;
            case 'u': {
                if (at(pos + 2) != '{') return 0;
                std::size_t j = pos + 3;
                while (isHex(at(j))) ++j;
                return j > pos + 3 && at(j) == '}' ? j + 1 : 0;
            }
            default:
                if (isDigit(d)) {
                    std::size_t j = pos + 1;
                    unsigned value = 0;
                    while (j < pos + 4 && isDigit(at(j))) value = value * 10 + static_cast<unsigned>(at(j++) - '0');
                    return value <= 255 ? j : 0;
                }
                return 0;
        }
    }
    std::size_t numberEnd(std::size_t pos) const {
        const bool hex = at(pos) == '0' && (at(pos + 1) == 'x' || at(pos + 1) == 'X');
        const auto digit = [&](unsigned char c) { return hex ? isHex(c) : isDigit(c); };
        std::size_t j = hex ? pos + 2 : pos;
        while (digit(at(j))) ++j;
        if (at(j) == '.') {
            ++j;
            while (digit(at(j))) ++j;
        }
        const unsigned char e = at(j);
        if (hex ? (e == 'p' || e == 'P') : (e == 'e' || e == 'E')) {
            std::size_t q = j + 1;
            if (at(q) == '+' || at(q) == '-') ++q;
            if (isDigit(at(q))) {
                j = q;
                while (isDigit(at(j))) ++j;
            }
        }
        return j;
    }
    // At '[': the level of a long bracket opening there (end just past it), or false (end past
    // the '[' and its '=' run).
    bool longOpener(std::size_t p, std::size_t& level, std::size_t& end) const {
        const std::size_t j = runOf(p + 1, '=');
        end = j;
        if (at(j) != '[') return false;
        level = j - p - 1;
        end = j + 1;
        return true;
    }
    std::size_t longBody(std::size_t from, std::size_t level) const {
        const std::string closer = "]" + std::string(level, '=') + "]";
        const std::size_t f = s.find(closer, from);
        return f == std::string::npos ? N : f + closer.size();
    }
    std::size_t shortString(std::size_t b) {
        const char quote = s[b];
        std::size_t p = b + 1;
        bool zskip = false;
        while (p < N) {
            const char c = s[p];
            if (zskip) {
                if (isBlank(static_cast<unsigned char>(c)) || c == '\n') {
                    ++p;
                    continue;
                }
                zskip = false;
            }
            if (c == '\n') break;  // unterminated
            if (c == quote) {
                ++p;
                break;
            }
            if (c == '\\') {
                if (p + 1 >= N || s[p + 1] == '\n') {  // a backslash-newline: the string goes on
                    p += 2;
                    continue;
                }
                if (const std::size_t e = escapeEnd(p)) {
                    zskip = s[p + 1] == 'z';
                    p = e;
                    continue;
                }
            }
            ++p;
        }
        if (p > N) p = N;
        mark(b, p, 'S');
        return p;
    }
    void run() {
        std::size_t p = 0;
        bool lineStart = true;
        while (p < N) {
            if (lineStart) {
                lineStart = false;
                if (at(p) == '#' && at(p + 1) == '!') {
                    const std::size_t e = eol(p);
                    mark(p, e, 'C');
                    p = e;
                    continue;
                }
            }
            const char c = s[p];
            const auto uc = static_cast<unsigned char>(c);
            if (c == '\n') {
                lineStart = true;
                ++p;
                continue;
            }
            if (isBlank(uc)) {
                ++p;
                continue;
            }
            if (isIdentStart(uc)) {
                p = identEnd(p);
                continue;
            }
            if (isDigit(uc) || (c == '.' && isDigit(at(p + 1)))) {
                p = numberEnd(p);
                continue;
            }
            switch (c) {
                case '"':
                case '\'':
                    p = shortString(p);
                    continue;
                case '-':
                    if (at(p + 1) == '-') {
                        std::size_t level = 0, end = 0;
                        if (at(p + 2) == '[' && longOpener(p + 2, level, end)) {
                            const std::size_t e = longBody(end, level);
                            mark(p, e, 'C');
                            p = e;
                            continue;
                        }
                        const std::size_t e = eol(p);
                        mark(p, e, 'C');
                        p = e;
                        continue;
                    }
                    ++p;
                    continue;
                case '[': {
                    std::size_t level = 0, end = 0;
                    if (longOpener(p, level, end)) {
                        const std::size_t e = longBody(end, level);
                        mark(p, e, 'S');
                        p = e;
                        continue;
                    }
                    p = end;
                    continue;
                }
                case '.':
                    p += at(p + 1) == '.' ? 2 : 1;
                    continue;
                default:
                    ++p;
                    continue;
            }
        }
    }
};

// ------------------------------------------------------------------------------------- Python
struct PyRef : Base {
    using Base::Base;
    static constexpr int kMaxFrames = 64;
    int frames = 0;
    bool firstTok = true;

    // A string's frame.
    struct Str {
        char quote;
        bool triple, raw, f, bytes;
    };

    static bool stringPrefix(std::string_view w, bool& raw, bool& f, bool& bytes) {
        raw = f = bytes = false;
        const auto flag = [](char c) -> int {
            switch (c | 0x20) {
                case 'r': return 1;
                case 'b': return 2;
                case 'f': return 4;
                case 'u': return 0;
                default: return -1;
            }
        };
        int flags = 0;
        if (w.size() == 1) {
            flags = flag(w[0]);
            if (flags < 0) return false;
        } else if (w.size() == 2) {
            const int a = flag(w[0]), b = flag(w[1]);
            if (a < 0 || b < 0 || a == b || (a != 1 && b != 1) || a + b == 1) return false;
            flags = a | b;
        } else {
            return false;
        }
        raw = (flags & 1) != 0;
        bytes = (flags & 2) != 0;
        f = (flags & 4) != 0;
        return true;
    }
    std::size_t escapeEnd(std::size_t pos, bool bytes) const {
        const auto hexRun = [&](std::size_t count) -> std::size_t {
            for (std::size_t m = 0; m < count; ++m)
                if (!isHex(at(pos + 2 + m))) return 0;
            return pos + 2 + count;
        };
        const unsigned char d = at(pos + 1);
        switch (d) {
            case '\\': case '\'': case '"': case 'a': case 'b': case 'f': case 'n': case 'r': case 't': case 'v':
                return pos + 2;
            case 'x': return hexRun(2);
            case 'u': return bytes ? 0 : hexRun(4);
            case 'U': return bytes ? 0 : hexRun(8);
            case 'N': {
                if (bytes || at(pos + 2) != '{') return 0;
                std::size_t j = pos + 3;
                while (j < N && j < pos + 3 + 128) {
                    const unsigned char c = at(j);
                    if (!((isIdentStart(c) && c < 0x80 && c != '_') || isDigit(c) || c == ' ' || c == '-')) break;
                    ++j;
                }
                return j > pos + 3 && at(j) == '}' ? j + 1 : 0;
            }
            default:
                if (d >= '0' && d <= '7') {
                    std::size_t j = pos + 1;
                    while (j < pos + 4 && at(j) >= '0' && at(j) <= '7') ++j;
                    return j;
                }
                return 0;
        }
    }
    std::size_t numberEnd(std::size_t pos) const {
        const auto digits = [&](std::size_t j, unsigned base) {
            for (;; ++j) {
                const unsigned char c = at(j);
                if (c == '_') continue;
                if (base == 16 ? isHex(c) : (isDigit(c) && static_cast<unsigned>(c - '0') < base)) continue;
                return j;
            }
        };
        if (at(pos) == '0') {
            const auto b = static_cast<unsigned char>(at(pos + 1) | 0x20);
            if (b == 'x') return digits(pos + 2, 16);
            if (b == 'o') return digits(pos + 2, 8);
            if (b == 'b') return digits(pos + 2, 2);
        }
        std::size_t j = digits(pos, 10);
        if (at(j) == '.') j = digits(j + 1, 10);
        if ((at(j) | 0x20) == 'e') {
            std::size_t q = j + 1;
            if (at(q) == '+' || at(q) == '-') ++q;
            if (isDigit(at(q))) j = digits(q, 10);
        }
        if ((at(j) | 0x20) == 'j') ++j;
        return j;
    }
    bool closesAt(std::size_t p, const Str& st) const {
        return at(p) == static_cast<unsigned char>(st.quote) &&
               (!st.triple || (at(p + 1) == static_cast<unsigned char>(st.quote) &&
                               at(p + 2) == static_cast<unsigned char>(st.quote)));
    }
    // A string from `begin` with its quote at `q`; p ends past it (or at the line's end when it
    // is unterminated there).
    End string(std::size_t& p, std::size_t begin, std::size_t q, bool raw, bool f, bool bytes) {
        if (++frames > kMaxFrames) bad = true;
        Str st{s[q], at(q + 1) == at(q) && at(q + 2) == at(q), raw, f, bytes};
        p = q + (st.triple ? 3 : 1);
        mark(begin, p, 'S');
        const End r = stringBody(p, st);
        --frames;
        return r;
    }
    End stringBody(std::size_t& p, const Str& st) {
        while (p < N) {
            const char c = s[p];
            if (c == '\n') {
                if (!st.triple) return End::Eol;
                ++p;
                continue;
            }
            if (c == '\\') {
                if (p + 1 >= N || s[p + 1] == '\n') {  // a backslash-newline: the string goes on
                    mark(p, p + 1, 'S');
                    p += 2;
                    continue;
                }
                if (!st.raw) {
                    if (const std::size_t e = escapeEnd(p, st.bytes)) {
                        mark(p, e, 'S');
                        p = e;
                        continue;
                    }
                }
                const unsigned char nx = at(p + 1);
                const std::size_t step = nx < 0x80 && !(st.f && (nx == '{' || nx == '}')) ? 2 : 1;
                mark(p, p + step, 'S');
                p += step;
                continue;
            }
            if (closesAt(p, st)) {
                const std::size_t e = p + (st.triple ? 3 : 1);
                mark(p, e, 'S');
                p = e;
                return End::Closed;
            }
            if (st.f && (c == '{' || c == '}')) {
                if (at(p + 1) == static_cast<unsigned char>(c)) {
                    mark(p, p + 2, 'S');
                    p += 2;
                    continue;
                }
                if (c == '{') {
                    ++p;
                    const End r = field(p, st);
                    if (r == End::Eof || r == End::Eol) return r;
                    continue;  // closed, or the string ends at p
                }
            }
            mark(p, p + 1, 'S');
            ++p;
        }
        return End::Eof;
    }
    End field(std::size_t& p, const Str& owner) {
        if (++frames > kMaxFrames) bad = true;
        const End r = fieldBody(p, owner);
        --frames;
        return r;
    }
    End fieldBody(std::size_t& p, const Str& owner) {
        std::size_t depth = 0;
        bool spec = false;
        while (p < N) {
            const char c = s[p];
            if (spec) {
                if (c == '{') {
                    ++p;
                    const End r = field(p, owner);
                    if (r == End::Eof || r == End::Eol) return r;
                    continue;
                }
                if (c == '}') {
                    ++p;
                    return End::Closed;
                }
                if (closesAt(p, owner)) return End::StringEnd;
                if (c == '\n') {
                    if (!owner.triple) return End::Eol;
                    ++p;
                    continue;
                }
                const unsigned char nx = at(p + 1);
                const std::size_t step = c == '\\' && p + 1 < N && nx != '\n' && nx < 0x80 && nx != '{' && nx != '}' ? 2 : 1;
                mark(p, p + step, 'S');
                p += step;
                continue;
            }
            if (c == '\n' || isBlank(static_cast<unsigned char>(c))) {
                ++p;
                continue;
            }
            switch (c) {
                case '(': case '[': case '{':
                    if (depth < 63) ++depth;
                    ++p;
                    continue;
                case ')': case ']':
                    if (depth) --depth;
                    ++p;
                    continue;
                case '}':
                    ++p;
                    if (depth) {
                        --depth;
                        continue;
                    }
                    return End::Closed;
                case ':':
                    ++p;
                    if (depth == 0) spec = true;
                    continue;
                default:
                    break;
            }
            if (code(p, false) == End::Eof) return End::Eof;
        }
        return End::Eof;
    }
    // One token of code at p (not a blank or newline; in a field, not a bracket or ':').
    End code(std::size_t& p, bool top) {
        const char c = s[p];
        const auto uc = static_cast<unsigned char>(c);
        const bool first = firstTok && top;
        firstTok = false;
        if (isIdentStart(uc)) {
            const std::size_t e = identEnd(p);
            bool raw = false, f = false, bytes = false;
            if ((at(e) == '"' || at(e) == '\'') && stringPrefix(word(p, e), raw, f, bytes)) {
                const End r = string(p, p, e, raw, f, bytes);
                return r == End::Eof ? End::Eof : End::Closed;
            }
            p = e;
            return End::Closed;
        }
        if (isDigit(uc) || (c == '.' && isDigit(at(p + 1)))) {
            p = numberEnd(p);
            return End::Closed;
        }
        if (c == '"' || c == '\'') {
            const End r = string(p, p, p, false, false, false);
            return r == End::Eof ? End::Eof : End::Closed;
        }
        if (c == '#') {
            const std::size_t e = eol(p);
            mark(p, e, 'C');
            p = e;
            return End::Closed;
        }
        if (c == '@' && first) {
            std::size_t e = skipBlanks(p + 1);
            if (isIdentStart(at(e))) {
                e = identEnd(e);
                while (at(e) == '.' && isIdentStart(at(e + 1))) e = identEnd(e + 1);
            } else {
                e = p + 1;
            }
            p = e;
            return End::Closed;
        }
        ++p;
        return End::Closed;
    }
    void run() {
        std::size_t p = 0;
        while (p < N) {
            const char c = s[p];
            if (c == '\n') {
                firstTok = true;
                ++p;
                continue;
            }
            if (isBlank(static_cast<unsigned char>(c))) {
                ++p;
                continue;
            }
            code(p, true);
        }
    }
};

}  // namespace wb::code::test::ref
