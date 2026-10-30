// The C and C++26 lexer.
//
// State layout (LexState, 64 bits; 0 is code outside every construct):
//   bits 0-2   kind: 0 code, 1 block comment, 2 a line comment continued by a backslash at the
//              previous line's end, 3 raw string, 4/5 a '"'/'\'' literal continued by a backslash
//   bit 3      inside a preprocessor directive (continued by a backslash, or by a comment or
//              literal the directive line left open)
//   bit 4      inside an `#if 0` region (kind is then 0): every line is a comment
//   bit 5      with bit 3: the directive's next token may still be a <header-name> (an include
//              whose operand follows on the continuation line)
//   bits 32-62 kind 3: the LexContext id of the raw string's delimiter (0 for the empty one);
//              bit 4: the region's #if nesting depth, exact up to 2^31 - 1 (deeper saturates and
//              sets kLexStateLossy, which then stays set until the region ends)
//   bit 63     kLexStateLossy
// A raw-string delimiter is at most 16 characters, so the context never refuses it; an id that
// does not fit in 31 bits sets kLexStateLossy, and a lossy raw string lexes as string text until
// a line leaves it.
//
// Preprocessor lines (preflight P8): the span covers '#', any blanks and the directive's name;
// the rest of the directive is lexed as tokens: literals as string (and `<...>` after an
// include-like directive), comments as comment, and each identifier, number or run of other
// punctuation as preprocessor. A directive is the first token of a line entered in state 0.
// `#if 0` starts a region that `#else`, `#elifdef`, `#elifndef`, `#elif` (at depth 1, unless its
// expression is the literal 0 or false, which keeps the region) or the matching `#endif` ends;
// nested `#if...` lines only count depth (preflight P7 as amended). The `#if 0` and `#endif` lines
// are part of the region; an `#else`/`#elif` line ending it is lexed as a directive.
//
// override and final are keywords where they are contextual: after a declarator's ')' (and the
// const, volatile, noexcept, '&' or '&&' after it), and final after the name in a class head.
//
// A raw string's delimiter is at most 16 characters of the basic character set other than
// space, '(', ')', '\\' and controls; an invalid one (longer, or with a forbidden byte, or with no
// '(' on the line) lexes as a string to the line's end, leaving state 0.
//
// Line splicing is honoured where it changes later lines: a backslash as a line's last byte
// continues a line comment, a '"' or '\'' literal and a directive.
//
// One forward pass per line: every step consumes at least one byte; the look-aheads (blanks
// before '(', a raw delimiter (at most 17 bytes), a raw closer (at most 18 bytes per ')'), a
// braced escape (at most 128 bytes per backslash), `#if 0`) are bounded or consume what they read.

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
using detail::isIdentByte;
using detail::isIdentStart;
using detail::isSortedSet;
using detail::pushSpan;
using detail::skipBlanks;

enum Cls : std::uint16_t {
    kKeyword = 1, kType, kConstant, kFunction, kNumber, kString, kEscape, kComment, kPreprocessor
};
constexpr std::array<std::string_view, 9> kClasses{"keyword", "type",   "constant", "function",    "number",
                                                   "string",  "escape", "comment",  "preprocessor"};

// C++26 keywords (contextual identifiers such as override, final, import, module, pre and post
// are not), plus C's own spellings for .c and .h files.
constexpr auto kKeywords = std::to_array<std::string_view>({
    "_Alignas", "_Alignof", "_Atomic", "_Generic", "_Noreturn", "_Static_assert", "_Thread_local", "alignas",
    "alignof", "and", "and_eq", "asm", "bitand", "bitor", "break", "case", "catch", "class", "co_await",
    "co_return", "co_yield", "compl", "concept", "const", "const_cast", "consteval", "constexpr", "constinit",
    "continue", "contract_assert", "decltype", "default", "delete", "do", "dynamic_cast", "else", "enum",
    "explicit", "export", "extern", "for", "friend", "goto", "if", "inline", "mutable", "namespace", "new",
    "noexcept", "not", "not_eq", "operator", "or", "or_eq", "private", "protected", "public", "register",
    "reinterpret_cast", "requires", "restrict", "return", "sizeof", "static", "static_assert", "static_cast",
    "struct", "switch", "template", "this", "thread_local", "throw", "try", "typedef", "typeid", "typename",
    "union", "using", "virtual", "volatile", "while", "xor", "xor_eq"});
constexpr auto kTypes = std::to_array<std::string_view>({
    "_Bool", "_Complex", "auto", "bool", "char", "char16_t", "char32_t", "char8_t", "double", "float", "int",
    "long", "short", "signed", "unsigned", "void", "wchar_t"});
constexpr auto kConstants = std::to_array<std::string_view>({"false", "nullptr", "true"});
// Directives whose operand may be a <header-name>.
constexpr auto kIncludeLike = std::to_array<std::string_view>({"embed", "import", "include", "include_next"});
static_assert(isSortedSet(kKeywords) && isSortedSet(kTypes) && isSortedSet(kConstants) &&
              isSortedSet(kIncludeLike));

enum Kind : unsigned { kCode = 0, kBlockComment, kLineComment, kRaw, kDqLiteral, kSqLiteral };
constexpr LexState kKindMask = 0x7, kDirectiveBit = 0x8, kRegionBit = 0x10, kIncludeBit = 0x20;
constexpr std::uint32_t kMaxHigh = 0x7FFFFFFF;
constexpr std::size_t kMaxRawDelimiter = 16;
constexpr std::size_t kMaxBracedEscape = 128;

// At line[pos] == '\\' with a byte after it, in a literal: just past a valid escape, or 0.
std::size_t escapeEnd(std::string_view line, std::size_t pos) {
    const std::size_t n = line.size();
    const auto at = [&](std::size_t k) -> unsigned char { return k < n ? static_cast<unsigned char>(line[k]) : 0; };
    // A braced escape's "{...}" at k whose bytes satisfy `allowed`: just past it, or 0 (at most
    // kMaxBracedEscape bytes).
    const auto braced = [&](std::size_t k, auto allowed) -> std::size_t {
        if (at(k) != '{') return 0;
        std::size_t j = k + 1;
        while (j < n && j < k + 1 + kMaxBracedEscape) {
            const unsigned char c = at(j);
            if (c == '}') return j > k + 1 ? j + 1 : 0;
            if (!allowed(c)) return 0;
            ++j;
        }
        return 0;
    };
    const auto hex = [](unsigned char c) { return isHexDigit(c); };
    const auto octal = [](unsigned char c) { return c >= '0' && c <= '7'; };
    // \N{name}: letters, digits, spaces, hyphens (and '_' in aliases).
    const auto nameByte = [](unsigned char c) {
        return detail::isAsciiLetter(c) || isDigit(c) || c == ' ' || c == '-' || c == '_';
    };
    const auto hexRun = [&](std::size_t k, std::size_t count) -> std::size_t {
        for (std::size_t m = 0; m < count; ++m)
            if (!isHexDigit(at(k + m))) return 0;
        return k + count;
    };
    switch (at(pos + 1)) {
        case '\'': case '"': case '?': case '\\': case 'a': case 'b': case 'f': case 'n': case 'r': case 't':
        case 'v':
            return pos + 2;
        case 'x': {
            if (at(pos + 2) == '{') return braced(pos + 2, hex);
            std::size_t j = pos + 2;
            while (isHexDigit(at(j))) ++j;
            return j > pos + 2 ? j : 0;
        }
        case 'o':
            return braced(pos + 2, octal);
        case 'N':
            return braced(pos + 2, nameByte);
        case 'u':
            return at(pos + 2) == '{' ? braced(pos + 2, hex) : hexRun(pos + 2, 4);
        case 'U':
            return hexRun(pos + 2, 8);
        default: {
            std::size_t j = pos + 1;
            while (j < pos + 4 && at(j) >= '0' && at(j) <= '7') ++j;
            return j > pos + 1 ? j : 0;
        }
    }
}

// At line[pos], a digit or a '.' before one: just past the pp-number (digits, identifier bytes,
// '.', a '\'' separator before a digit or letter, and a sign after e, E, p or P), which covers
// separators, every base, hex floats and (user-defined) suffixes.
std::size_t numberEnd(std::string_view line, std::size_t pos) {
    const std::size_t n = line.size();
    std::size_t j = pos + 1;
    while (j < n) {
        const auto c = static_cast<unsigned char>(line[j]);
        if ((c == 'e' || c == 'E' || c == 'p' || c == 'P') && j + 1 < n && (line[j + 1] == '+' || line[j + 1] == '-')) {
            j += 2;
        } else if (isIdentByte(c) || c == '.') {
            ++j;
        } else if (c == '\'' && j + 1 < n && isIdentByte(static_cast<unsigned char>(line[j + 1]))) {
            j += 2;
        } else {
            break;
        }
    }
    return j;
}

// Whether `byte` may appear in a raw string's delimiter.
constexpr bool isDelimiterByte(unsigned char c) {
    return c > 0x20 && c < 0x7F && c != '(' && c != ')' && c != '\\';
}

// Where the last token left a class head: after class/struct/union (the name is next), or after
// the name (final may be next).
enum class ClassHead : std::uint8_t { kNone, kName, kAfterName };

class CppLine {
public:
    CppLine(std::string_view line, std::vector<TextSpan>& out) : line_(line), n_(line.size()), out_(out) {}

    LexState run(LexState in, LexContext& ctx) {
        decode(in, ctx);
        if (regionDepth_ > 0 && !regionLine()) return encode(ctx);
        while (i_ < n_) {
            switch (kind_) {
                case kCode: codeToken(); break;
                case kBlockComment: blockComment(); break;
                case kLineComment: lineComment(); break;
                case kRaw: rawText(); break;
                case kDqLiteral: literalText('"'); break;
                case kSqLiteral: literalText('\''); break;
                default: kind_ = kCode; break;
            }
        }
        return encode(ctx);
    }

private:
    void decode(LexState in, LexContext& ctx) {
        const auto high = static_cast<std::uint32_t>((in >> 32) & kMaxHigh);
        lossy_ = (in & kLexStateLossy) != 0;
        if (in & kRegionBit) {
            regionDepth_ = high == 0 ? 1 : high;
            return;
        }
        lossy_ = false;
        const auto kind = static_cast<unsigned>(in & kKindMask);
        kind_ = kind <= kSqLiteral ? static_cast<Kind>(kind) : kCode;
        directive_ = (in & kDirectiveBit) != 0;
        includeOperand_ = directive_ && kind_ == kCode && (in & kIncludeBit) != 0;
        firstToken_ = in == 0;
        if (kind_ == kRaw) {
            // A lossy state, or an id this context never returned: the delimiter is unknown.
            rawUnknown_ = (in & kLexStateLossy) != 0 || (high != 0 && ctx.text(high).empty());
            delimiter_ = ctx.text(high);
        }
    }

    LexState encode(LexContext& ctx) const {
        if (regionDepth_ > 0)
            return kRegionBit | (LexState{regionDepth_} << 32) | (lossy_ ? kLexStateLossy : 0);
        const LexState dir = directive_ ? kDirectiveBit : 0;
        switch (kind_) {
            case kCode:
                if (!directive_ || !continued_) return 0;
                return kDirectiveBit | (includeContinues_ ? kIncludeBit : 0);
            case kBlockComment:
                return kBlockComment | dir;
            case kLineComment:
            case kDqLiteral:
            case kSqLiteral:
                return continued_ ? kind_ | dir : 0;
            case kRaw: {
                if (rawUnknown_) return kRaw | dir | kLexStateLossy;
                if (delimiter_.empty()) return kRaw | dir;
                const std::uint32_t id = ctx.intern(delimiter_);
                if (id == 0 || id > kMaxHigh) return kRaw | dir | kLexStateLossy;
                return kRaw | dir | (LexState{id} << 32);
            }
            default:
                return 0;
        }
    }

    // A line inside an `#if 0` region: a comment, unless it is an #else/#elif ending the region
    // at depth 1 (then the line is lexed as code and this returns true).
    bool regionLine() {
        const std::size_t hash = skipBlanks(line_, 0);
        if (hash < n_ && line_[hash] == '#') {
            const std::string_view name = directiveName(hash);
            if (name == "if" || name == "ifdef" || name == "ifndef") {
                if (regionDepth_ == kMaxHigh)
                    lossy_ = true;
                else
                    ++regionDepth_;
            } else if (name == "else" || name == "elifdef" || name == "elifndef" ||
                       (name == "elif" && !deadExpression(nameEnd_, true))) {
                if (regionDepth_ == 1) {
                    regionDepth_ = 0;
                    lossy_ = false;
                    firstToken_ = true;
                    return true;
                }
            } else if (name == "endif") {
                if (--regionDepth_ == 0) lossy_ = false;
            }
        }
        pushSpan(out_, line_, 0, n_, kComment);
        i_ = n_;
        return false;
    }

    // At line[hash] == '#': the directive's name (empty when no identifier follows), with
    // nameEnd_ just past it.
    std::string_view directiveName(std::size_t hash) {
        const std::size_t b = skipBlanks(line_, hash + 1);
        nameEnd_ = b < n_ && isIdentStart(static_cast<unsigned char>(line_[b])) ? identEnd(line_, b) : b;
        return line_.substr(b, nameEnd_ - b);
    }

    // Whether a directive's expression from `from` (just past its name) is the literal 0 (or,
    // with `orFalse`, false) alone: blanks, the literal, then blanks and nothing or a comment.
    bool deadExpression(std::size_t from, bool orFalse) const {
        const std::size_t at = skipBlanks(line_, from);
        if (at == from || at >= n_) return false;
        std::size_t end = at;
        if (line_[at] == '0')
            end = at + 1;
        else if (orFalse && isIdentStart(static_cast<unsigned char>(line_[at])) && line_.substr(at, identEnd(line_, at) - at) == "false")
            end = at + 5;
        else
            return false;
        const std::size_t rest = skipBlanks(line_, end);
        return rest == n_ ||
               (rest + 1 < n_ && line_[rest] == '/' && (line_[rest + 1] == '/' || line_[rest + 1] == '*'));
    }

    // A directive's first token, '#' at i_.
    void directive() {
        const std::size_t hash = i_;
        const std::string_view name = directiveName(hash);
        if (name == "if" && deadExpression(nameEnd_, false)) {
            // `#if 0`: a region.
            regionDepth_ = 1;
            pushSpan(out_, line_, 0, n_, kComment);
            i_ = n_;
            return;
        }
        pushSpan(out_, line_, hash, nameEnd_, kPreprocessor);
        directive_ = true;
        includeOperand_ = inSet(kIncludeLike, name);
        i_ = nameEnd_;
    }

    // One token of code, or of a directive's operands.
    void codeToken() {
        const char c = line_[i_];
        const auto uc = static_cast<unsigned char>(c);
        if (isBlank(uc)) {
            ++i_;
            return;
        }
        const bool first = firstToken_;
        firstToken_ = false;
        const bool headerName = includeOperand_;
        includeOperand_ = false;
        const bool declarator = afterDeclarator_;
        afterDeclarator_ = false;
        const ClassHead head = classHead_;
        classHead_ = ClassHead::kNone;
        if (c == '#' && first) return directive();
        if (c == '/' && i_ + 1 < n_ && line_[i_ + 1] == '/') {
            pieceStart_ = i_;
            kind_ = kLineComment;
            return lineComment();
        }
        if (c == '/' && i_ + 1 < n_ && line_[i_ + 1] == '*') {
            pieceStart_ = i_;
            i_ += 2;
            kind_ = kBlockComment;
            return blockComment();
        }
        if (c == '"' || c == '\'') return openLiteral(i_, i_);
        if (c == '<' && headerName) {
            std::size_t e = i_ + 1;
            while (e < n_ && line_[e] != '>') ++e;
            e = e < n_ ? e + 1 : n_;
            pushSpan(out_, line_, i_, e, kString);
            i_ = e;
            return;
        }
        if (isIdentStart(uc)) return identifier(declarator, head);
        if (isDigit(uc) || (c == '.' && i_ + 1 < n_ && isDigit(static_cast<unsigned char>(line_[i_ + 1])))) {
            const std::size_t e = numberEnd(line_, i_);
            pushSpan(out_, line_, i_, e, directive_ ? kPreprocessor : kNumber);
            i_ = e;
            return;
        }
        if (!directive_) {
            // A qualified class name (struct A::B final): the name goes on after "::".
            if (head == ClassHead::kAfterName && c == ':' && i_ + 1 < n_ && line_[i_ + 1] == ':') {
                classHead_ = ClassHead::kName;
                i_ += 2;
                return;
            }
            // A declarator's ')' (and '&', '&&' after it) may be followed by override or final.
            if (c == ')') afterDeclarator_ = true;
            if (c == '&') afterDeclarator_ = declarator;
            ++i_;
            return;
        }
        // A directive's punctuation: one span per run.
        const std::size_t b = i_;
        while (i_ < n_) {
            const auto p = static_cast<unsigned char>(line_[i_]);
            if (isBlank(p) || isIdentByte(p) || p == '"' || p == '\'') break;
            if (p == '/' && i_ + 1 < n_ && (line_[i_ + 1] == '/' || line_[i_ + 1] == '*')) break;
            ++i_;
        }
        pushSpan(out_, line_, b, i_, kPreprocessor);
        if (i_ == n_ && line_[n_ - 1] == '\\') {
            continued_ = true;
            // A lone '\\' where a <header-name> may stand: it may stand on the next line.
            includeContinues_ = headerName && b == n_ - 1;
        }
    }

    void identifier(bool declarator, ClassHead head) {
        const std::size_t b = i_;
        const std::size_t e = identEnd(line_, b);
        const std::string_view word = line_.substr(b, e - b);
        if (e < n_ && (line_[e] == '"' || line_[e] == '\'')) {
            const bool encoding = word == "L" || word == "u" || word == "U" || word == "u8";
            const bool raw = word == "R" || word == "LR" || word == "uR" || word == "UR" || word == "u8R";
            if (encoding) return openLiteral(b, e);
            if (raw && line_[e] == '"') return openRaw(b, e);
        }
        i_ = e;
        if (directive_) {
            pushSpan(out_, line_, b, e, kPreprocessor);
            return;
        }
        if (inSet(kKeywords, word)) {
            pushSpan(out_, line_, b, e, kKeyword);
            if (declarator && (word == "const" || word == "volatile" || word == "noexcept")) afterDeclarator_ = true;
            if (word == "class" || word == "struct" || word == "union") classHead_ = ClassHead::kName;
        } else if (head == ClassHead::kName) {
            // The class's name (final and override among the possible ones).
            classHead_ = ClassHead::kAfterName;
        } else if ((declarator && (word == "override" || word == "final")) ||
                   (head == ClassHead::kAfterName && word == "final")) {
            pushSpan(out_, line_, b, e, kKeyword);
            afterDeclarator_ = declarator;
        } else if (inSet(kConstants, word)) {
            pushSpan(out_, line_, b, e, kConstant);
        } else if (inSet(kTypes, word)) {
            pushSpan(out_, line_, b, e, kType);
        } else {
            const std::size_t next = skipBlanks(line_, e);
            if (next < n_ && line_[next] == '(') pushSpan(out_, line_, b, e, kFunction);
            i_ = next;
        }
    }

    // A '"' or '\'' literal whose prefix starts at `begin` and whose quote is at `quoteAt`.
    void openLiteral(std::size_t begin, std::size_t quoteAt) {
        const char quote = line_[quoteAt];
        kind_ = quote == '"' ? kDqLiteral : kSqLiteral;
        pieceStart_ = begin;
        i_ = quoteAt + 1;
        literalText(quote);
    }

    // A raw string whose prefix starts at `begin` and whose '"' is at `quoteAt`.
    void openRaw(std::size_t begin, std::size_t quoteAt) {
        const std::size_t d = quoteAt + 1;
        std::size_t j = d;
        while (j < n_ && j - d <= kMaxRawDelimiter && isDelimiterByte(static_cast<unsigned char>(line_[j]))) ++j;
        if (j >= n_ || line_[j] != '(' || j - d > kMaxRawDelimiter) {
            // An invalid delimiter: a string to the line's end.
            pushSpan(out_, line_, begin, n_, kString);
            i_ = n_;
            return;
        }
        delimiter_ = line_.substr(d, j - d);
        rawUnknown_ = false;
        kind_ = kRaw;
        pieceStart_ = begin;
        i_ = j + 1;
        rawText();
    }

    // Just past a user-defined-literal suffix at `pos` (pos itself when there is none).
    std::size_t suffixEnd(std::size_t pos) const {
        return pos < n_ && isIdentStart(static_cast<unsigned char>(line_[pos])) ? identEnd(line_, pos) : pos;
    }

    // Ends the literal or raw string being lexed, with i_ just past its closing quote.
    void closeLiteral() {
        i_ = suffixEnd(i_);
        pushSpan(out_, line_, pieceStart_, i_, kString);
        kind_ = kCode;
    }

    // A '"' or '\'' literal's text up to its end or the line's end.
    void literalText(char quote) {
        while (i_ < n_) {
            const char c = line_[i_];
            if (c == '\\') {
                if (i_ + 1 == n_) {  // backslash-newline: the literal goes on
                    pushSpan(out_, line_, pieceStart_, i_, kString);
                    pushSpan(out_, line_, i_, n_, kEscape);
                    i_ = n_;
                    continued_ = true;
                    return;
                }
                if (const std::size_t e = escapeEnd(line_, i_)) {
                    pushSpan(out_, line_, pieceStart_, i_, kString);
                    pushSpan(out_, line_, i_, e, kEscape);
                    i_ = pieceStart_ = e;
                    continue;
                }
                // Any other backslash keeps an ASCII byte after it; a non-ASCII one is left to
                // the loop, so the step stays on a code point boundary.
                i_ += static_cast<unsigned char>(line_[i_ + 1]) < 0x80 ? 2 : 1;
                continue;
            }
            ++i_;
            if (c == quote) return closeLiteral();
        }
        // Unterminated: it ends with the line.
        pushSpan(out_, line_, pieceStart_, n_, kString);
        kind_ = kCode;
    }

    // A raw string's text up to `)delimiter"` or the line's end.
    void rawText() {
        if (!rawUnknown_) {
            const std::size_t d = delimiter_.size();
            while (i_ < n_) {
                if (line_[i_] == ')' && i_ + d + 1 < n_ && line_[i_ + d + 1] == '"' &&
                    line_.substr(i_ + 1, d) == delimiter_) {
                    i_ += d + 2;
                    return closeLiteral();
                }
                ++i_;
            }
        }
        pushSpan(out_, line_, pieceStart_, n_, kString);
        i_ = n_;
    }

    void blockComment() {
        while (i_ + 1 < n_) {
            if (line_[i_] == '*' && line_[i_ + 1] == '/') {
                i_ += 2;
                pushSpan(out_, line_, pieceStart_, i_, kComment);
                kind_ = kCode;
                return;
            }
            ++i_;
        }
        pushSpan(out_, line_, pieceStart_, n_, kComment);
        i_ = n_;
    }

    void lineComment() {
        pushSpan(out_, line_, pieceStart_, n_, kComment);
        continued_ = line_[n_ - 1] == '\\';
        i_ = n_;
    }

    std::string_view line_;
    std::size_t n_;
    std::vector<TextSpan>& out_;
    std::size_t i_ = 0;
    std::size_t pieceStart_ = 0;   // where the current literal or comment (or its piece) began
    Kind kind_ = kCode;
    bool directive_ = false;       // lexing a directive's operands
    bool includeOperand_ = false;  // the next token may be a <header-name>
    bool firstToken_ = false;      // no token yet on a line entered in state 0
    bool continued_ = false;       // the line ends in a backslash continuing the construct
    bool includeContinues_ = false;  // ...a directive whose <header-name> may follow
    bool afterDeclarator_ = false; // after a declarator's ')' (override and final may follow)
    ClassHead classHead_ = ClassHead::kNone;
    std::string_view delimiter_;   // the open raw string's delimiter
    bool rawUnknown_ = false;      // the open raw string's delimiter is unknown (a lossy state)
    std::uint32_t regionDepth_ = 0;  // inside an #if 0 region: its nesting depth
    bool lossy_ = false;
    std::size_t nameEnd_ = 0;      // just past the name directiveName() read
};

class CppLexer final : public Lexer {
public:
    std::string_view name() const override { return "cpp"; }
    std::span<const std::string_view> extensions() const override { return kExtensions; }
    std::span<const std::string_view> classes() const override { return kClasses; }
    const LanguageConfig& config() const override { return config_; }
    LexState lexLine(std::string_view line, LexState in, LexContext& ctx, std::vector<TextSpan>& out) const override {
        out.clear();
        return CppLine(line, out).run(in, ctx);
    }

private:
    static constexpr std::array<std::string_view, 10> kExtensions{".c",   ".cc",  ".cpp", ".cxx", ".h",
                                                                  ".hh",  ".hpp", ".hxx", ".inl", ".ipp"};
    LanguageConfig config_{.lineComment = "//",
                           .blockCommentStart = "/*",
                           .blockCommentEnd = "*/",
                           .stringPrefixes = {"L", "u", "U", "u8", "R", "LR", "uR", "UR", "u8R"}};
};

}  // namespace

std::shared_ptr<const Lexer> cppLexer() {
    static const std::shared_ptr<const Lexer> lexer = std::make_shared<const CppLexer>();
    return lexer;
}

}  // namespace wb::code
