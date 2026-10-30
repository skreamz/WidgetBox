// The C# 12 lexer.
//
// Strings nest: an interpolated string's hole is code, which may open strings of any kind, and
// since C# 11 a hole of a regular interpolated string may span lines. The lexer keeps a stack of
// frames (preflight P5), two bytes each:
//   a string frame (bit 15 clear): bits 0-1 the kind (0 regular, 1 verbatim, 2 raw, 3 a block
//     comment), bit 2 interpolated, bits 3-6 a raw string's quote count (3-15), bits 7-10 a raw
//     interpolated string's '$' count (1-15: the braces that open and close a hole)
//   a hole (bit 15 set): bit 14 in the format spec (after the top-level ':'), bits 0-13 the open
//     brackets of the hole's code (exact up to 16 382; 16 383 means saturated, and a state with a
//     saturated hole, or from a line where one saturated, is lossy)
// A hole sits on the string it was opened in; a block comment opened in a hole is a frame too.
//
// State layout (LexState, 64 bits; 0 is code outside every string and comment):
//   bits 0-15  the top frame
//   bits 16-23 the number of frames, 1 to kMaxFrames (32: a stack of 64 bytes, the most a
//              LexContext interns)
//   bits 32-62 with two or more frames, the LexContext id of the whole stack (bottom first)
//   bit 63     kLexStateLossy, set when the line ends nested deeper than kMaxFrames (the state
//              keeps the bottom kMaxFrames frames), or the context refuses the stack, or the id
//              does not fit in 31 bits, or a hole's bracket depth saturated
// Nesting deeper than kMaxFrames is lexed as one string span: the frames past the cap are kept
// for the rest of the line only, so its closers on that line still pop them.
//
// At a line's end, a regular string (interpolated or not) and the format spec of a hole in one
// are unterminated and closed; verbatim and raw strings, holes' code and block comments stay
// open. A raw string of more than 15 quotes, or with more than 15 '$', lexes as a string to the
// line's end, leaving state 0.
//
// Preprocessor lines (preflight P8): the span covers '#', any blanks and the directive's name;
// after #region, #endregion, #error, #warning and #pragma the rest is one preprocessor span (a
// message); after the others it is lexed as tokens: "..." as string, `//` comments as comment,
// and each identifier, number or run of other punctuation as preprocessor.
//
// One forward pass per line: every step consumes at least one byte; the look-aheads (blanks
// before '(', a run of '$', '"', '{' or '}', an escape) consume what they read or read at most 15
// bytes (a hole's closing braces).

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
using detail::runEnd;
using detail::skipBlanks;

enum Cls : std::uint16_t {
    kKeyword = 1, kType, kConstant, kFunction, kNumber, kString, kEscape, kComment, kPreprocessor
};
constexpr std::array<std::string_view, 9> kClasses{"keyword", "type",   "constant", "function",    "number",
                                                   "string",  "escape", "comment",  "preprocessor"};

// Reserved keywords, without the built-in type aliases (kTypes) and literals (kConstants).
constexpr auto kKeywords = std::to_array<std::string_view>({
    "abstract", "as", "base", "break", "case", "catch", "checked", "class", "const", "continue", "default",
    "delegate", "do", "else", "enum", "event", "explicit", "extern", "finally", "fixed", "for", "foreach",
    "goto", "if", "implicit", "in", "interface", "internal", "is", "lock", "namespace", "new", "operator",
    "out", "override", "params", "private", "protected", "public", "readonly", "ref", "return", "sealed",
    "sizeof", "stackalloc", "static", "struct", "switch", "this", "throw", "try", "typeof", "unchecked",
    "unsafe", "using", "virtual", "volatile", "while"});
// Contextual keywords coloured as keywords (not after a '.', where they are member names; file
// only as a type modifier, and the accessors only before ';', '{' or '=>': see contextualApplies).
constexpr auto kContextual = std::to_array<std::string_view>({
    "add", "and", "async", "await", "dynamic", "file", "get", "global", "init", "nameof", "not", "or", "partial",
    "record", "remove", "required", "scoped", "set", "var", "when", "where", "with", "yield"});
// What may follow `file` as a type modifier: a type keyword or another modifier.
constexpr auto kFileFollowers = std::to_array<std::string_view>({
    "abstract", "class", "delegate", "enum", "extern", "file", "interface", "internal", "new", "override",
    "partial", "private", "protected", "public", "readonly", "record", "ref", "required", "sealed", "static",
    "struct", "unsafe", "virtual", "volatile"});
// Directives whose text after the name is a message, one span.
constexpr auto kMessageDirectives =
    std::to_array<std::string_view>({"endregion", "error", "pragma", "region", "warning"});
constexpr auto kTypes = std::to_array<std::string_view>({
    "bool", "byte", "char", "decimal", "double", "float", "int", "long", "nint", "nuint", "object", "sbyte",
    "short", "string", "uint", "ulong", "ushort", "void"});
constexpr auto kConstants = std::to_array<std::string_view>({"false", "null", "true"});
static_assert(isSortedSet(kKeywords) && isSortedSet(kContextual) && isSortedSet(kTypes) &&
              isSortedSet(kConstants) && isSortedSet(kFileFollowers) && isSortedSet(kMessageDirectives));

// Frame bits.
using Frame = std::uint16_t;
constexpr Frame kRegular = 0, kVerbatim = 1, kRawString = 2, kBlockComment = 3, kKindMask = 0x3;
constexpr Frame kInterpolated = 0x4;
constexpr Frame kHole = 0x8000, kSpec = 0x4000, kDepthMask = 0x3FFF;
constexpr std::size_t kMaxFrames = LexContext::kMaxInterned / sizeof(Frame);
constexpr std::size_t kMaxRawCount = 15;

constexpr bool isHole(Frame f) { return (f & kHole) != 0; }
constexpr Frame kindOf(Frame f) { return f & kKindMask; }
constexpr std::size_t quotesOf(Frame f) { return (f >> 3) & 0xF; }
constexpr std::size_t dollarsOf(Frame f) { return (f >> 7) & 0xF; }
constexpr Frame rawFrame(std::size_t quotes, std::size_t dollars) {
    return static_cast<Frame>(kRawString | (dollars > 0 ? kInterpolated : 0) | (quotes << 3) | (dollars << 7));
}
// The braces that open and close a hole of string frame `f` (1 unless it is raw).
constexpr std::size_t holeBraces(Frame f) {
    return kindOf(f) == kRawString && dollarsOf(f) > 0 ? dollarsOf(f) : 1;
}

// At line[pos] == '\\' with a byte after it, in a regular literal: just past a valid escape, or 0.
std::size_t escapeEnd(std::string_view line, std::size_t pos) {
    const std::size_t n = line.size();
    const auto hexRun = [&](std::size_t from, std::size_t minCount, std::size_t maxCount) -> std::size_t {
        std::size_t j = from;
        while (j < n && j < from + maxCount && isHexDigit(static_cast<unsigned char>(line[j]))) ++j;
        return j - from >= minCount ? j : 0;
    };
    switch (line[pos + 1]) {
        case '\'': case '"': case '\\': case '0': case 'a': case 'b': case 'e': case 'f': case 'n': case 'r':
        case 't': case 'v':
            return pos + 2;
        case 'x':
            return hexRun(pos + 2, 1, 4);
        case 'u':
            return hexRun(pos + 2, 4, 4);
        case 'U':
            return hexRun(pos + 2, 8, 8);
        default:
            return 0;
    }
}

// At line[pos], a digit or a '.' before one: just past the number (underscores, 0x/0b, fraction,
// exponent, and the suffix letters).
std::size_t numberEnd(std::string_view line, std::size_t pos) {
    const std::size_t n = line.size();
    const auto at = [&](std::size_t k) -> unsigned char { return k < n ? static_cast<unsigned char>(line[k]) : 0; };
    const auto digits = [&](std::size_t j, bool hex) {
        while (at(j) == '_' || (hex ? isHexDigit(at(j)) : isDigit(at(j)))) ++j;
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
            std::size_t k = j + 1;
            if (at(k) == '+' || at(k) == '-') ++k;
            if (isDigit(at(k))) j = digits(k, false);
        }
    }
    while (isIdentByte(at(j))) ++j;  // u, l, ul, m, f, d (and anything else glued on)
    return j;
}

class CsharpLine {
public:
    CsharpLine(std::string_view line, std::vector<TextSpan>& out) : line_(line), n_(line.size()), out_(out) {}

    LexState run(LexState in, LexContext& ctx) {
        decode(in, ctx);
        firstToken_ = in == 0;
        while (i_ < n_) {
            if (frames_.empty()) {
                codeToken();
                continue;
            }
            const Frame top = frames_.top();
            if (isHole(top))
                (top & kSpec) ? specText() : codeToken();
            else if (kindOf(top) == kBlockComment)
                commentText();
            else
                stringText();
        }
        closeAtLineEnd();
        if (frames_.overCap()) pushSpan(out_, line_, deepStart_, n_, kString);
        return encode(ctx);
    }

private:
    void decode(LexState in, LexContext& ctx) {
        const std::size_t count = static_cast<std::size_t>((in >> 16) & 0xFF);
        if (count == 0 || count > kMaxFrames) return;
        if (count >= 2) {
            const std::string_view bytes = ctx.text(static_cast<std::uint32_t>((in >> 32) & 0x7FFFFFFF));
            if (bytes.size() == count * 2) {
                for (std::size_t k = 0; k < count; ++k)
                    frames_.push(static_cast<Frame>(static_cast<unsigned char>(bytes[2 * k]) |
                                                    static_cast<unsigned char>(bytes[2 * k + 1]) << 8));
                return;
            }
        }
        // One frame, or a stack the context does not hold: resume in the top frame.
        frames_.push(static_cast<Frame>(in & 0xFFFF));
    }

    LexState encode(LexContext& ctx) const {
        const LexState saturated = saturated_ ? kLexStateLossy : 0;
        if (frames_.empty()) return saturated;
        // Past the cap, the bottom kMaxFrames frames are kept and the state is lossy.
        const std::size_t kept = frames_.overCap() ? kMaxFrames : frames_.n;
        LexState state = frames_.f[kept - 1] | (LexState{kept} << 16) | saturated;
        if (frames_.overCap()) state |= kLexStateLossy;
        for (std::size_t k = 0; k < kept; ++k)
            if (isHole(frames_.f[k]) && (frames_.f[k] & kDepthMask) == kDepthMask) state |= kLexStateLossy;
        if (kept == 1) return state;
        std::array<char, kMaxFrames * 2> bytes{};
        for (std::size_t k = 0; k < kept; ++k) {
            bytes[2 * k] = static_cast<char>(frames_.f[k] & 0xFF);
            bytes[2 * k + 1] = static_cast<char>(frames_.f[k] >> 8);
        }
        const std::uint32_t id = ctx.intern(std::string_view(bytes.data(), kept * 2));
        if (id == 0 || id > 0x7FFFFFFF) return state | kLexStateLossy;
        return state | (LexState{id} << 32);
    }

    // The string frame a hole at the top sits on (a regular interpolated one when there is none,
    // which only a forged state gives).
    Frame owner() const {
        if (frames_.n >= 2) {
            const Frame below = frames_.at(frames_.n - 2);
            if (!isHole(below) && kindOf(below) != kBlockComment) return below;
        }
        return kRegular | kInterpolated;
    }

    // Spans are dropped while the stack is past the cap; the deep part becomes one string span
    // from `deepStart_` when its last frame pops (or at the line's end).
    void span(std::size_t begin, std::size_t end, std::uint16_t cls) {
        if (!frames_.overCap()) pushSpan(out_, line_, begin, end, cls);
    }
    // Pushes a frame whose construct starts at `start`.
    void pushFrame(Frame frame, std::size_t start) {
        frames_.push(frame);
        if (frames_.n == kMaxFrames + 1) deepStart_ = start;
    }
    // Pops the top frame, with i_ just past its closer (or at what ends it).
    void popFrame() {
        frames_.pop();
        if (frames_.n == kMaxFrames) pushSpan(out_, line_, deepStart_, i_, kString);
    }

    // Opens a string frame whose prefix starts at `begin`, with its text from `textAt`, and lexes
    // the text (so an opener at the line's end has its span).
    void openString(Frame frame, std::size_t begin, std::size_t textAt) {
        pushFrame(frame, begin);
        pieceStart_ = begin;
        i_ = textAt;
        stringText();
    }

    // At `begin`, a prefix of `dollars` '$' (0 for none) and a run of quotes from `quoteAt`.
    void openQuotes(std::size_t begin, std::size_t quoteAt, std::size_t dollars) {
        const std::size_t quotes = runEnd(line_, quoteAt, '"') - quoteAt;
        if (quotes < 3) {
            // A regular string ("" is an empty one, closed at once).
            return openString(static_cast<Frame>(dollars > 0 ? kRegular | kInterpolated : kRegular), begin, quoteAt + 1);
        }
        if (quotes > kMaxRawCount || dollars > kMaxRawCount) {
            span(begin, n_, kString);
            i_ = n_;
            return;
        }
        openString(rawFrame(quotes, dollars), begin, quoteAt + quotes);
    }

    // One token of code (outside strings, or in a hole).
    void codeToken() {
        const char c = line_[i_];
        const auto uc = static_cast<unsigned char>(c);
        if (isBlank(uc)) {
            ++i_;
            return;
        }
        const bool first = firstToken_ && frames_.empty();
        firstToken_ = false;
        const bool pendingType = afterTypeKeyword_;
        afterTypeKeyword_ = false;
        if (c == '#' && first) return directive();
        if (isIdentStart(uc)) return identifier(i_, identEnd(line_, i_), pendingType, false);
        if (c == '@' && i_ + 1 < n_) {
            const char next = line_[i_ + 1];
            if (next == '"') return openString(kVerbatim, i_, i_ + 2);
            if (next == '$' && i_ + 2 < n_ && line_[i_ + 2] == '"')
                return openString(kVerbatim | kInterpolated, i_, i_ + 3);
            if (isIdentStart(static_cast<unsigned char>(next)))
                return identifier(i_, identEnd(line_, i_ + 1), pendingType, true);
        }
        if (c == '$') {
            const std::size_t e = runEnd(line_, i_, '$');
            if (e + 1 < n_ && line_[e] == '@' && line_[e + 1] == '"')
                return openString(kVerbatim | kInterpolated, i_, e + 2);
            if (e < n_ && line_[e] == '"') return openQuotes(i_, e, e - i_);
            i_ = e;
            return;
        }
        if (c == '"') return openQuotes(i_, i_, 0);
        if (c == '\'') return charLiteral();
        if (isDigit(uc) ||
            (c == '.' && i_ + 1 < n_ && isDigit(static_cast<unsigned char>(line_[i_ + 1])) &&
             !(i_ > 0 && line_[i_ - 1] == '.'))) {
            const std::size_t e = numberEnd(line_, i_);
            span(i_, e, kNumber);
            i_ = e;
            return;
        }
        if (c == '/' && i_ + 1 < n_ && line_[i_ + 1] == '/') {
            span(i_, n_, kComment);
            i_ = n_;
            return;
        }
        if (c == '/' && i_ + 1 < n_ && line_[i_ + 1] == '*') {
            pushFrame(kBlockComment, i_);
            pieceStart_ = i_;
            i_ += 2;
            return commentText();
        }
        if (frames_.empty()) {
            ++i_;
            return;
        }
        // In a hole: track its brackets; its closing braces and a top-level ':' end the code.
        Frame& hole = frames_.top();
        const Frame depth = hole & kDepthMask;
        switch (c) {
            case '(':
            case '[':
            case '{':
                if (depth + 1 < kDepthMask) {
                    ++hole;
                } else {
                    hole |= kDepthMask;
                    saturated_ = true;
                }
                ++i_;
                return;
            case ')':
            case ']':
                if (depth > 0) --hole;
                ++i_;
                return;
            case '}': {
                if (depth > 0) {
                    --hole;
                    ++i_;
                    return;
                }
                const std::size_t braces = holeBraces(owner());
                if (runEnd(line_, i_, '}', braces) - i_ < braces) {
                    ++i_;
                    return;
                }
                i_ += braces;
                popFrame();
                pieceStart_ = i_;
                return;
            }
            case ':':
                if (i_ + 1 < n_ && line_[i_ + 1] == ':') {  // an alias qualifier, global::X
                    i_ += 2;
                    return;
                }
                ++i_;
                if (depth == 0) {
                    hole |= kSpec;
                    pieceStart_ = i_;
                }
                return;
            default:
                ++i_;
                return;
        }
    }

    // An identifier [b, e) (`verbatim`: an @identifier, never a keyword).
    void identifier(std::size_t b, std::size_t e, bool pendingType, bool verbatim) {
        i_ = e;
        const std::string_view word = line_.substr(b, e - b);
        if (!verbatim) {
            if (inSet(kKeywords, word)) {
                span(b, e, kKeyword);
                afterTypeKeyword_ = word == "class" || word == "struct" || word == "interface" || word == "enum";
                return;
            }
            if (inSet(kContextual, word) && !(b > 0 && line_[b - 1] == '.') && contextualApplies(word, e)) {
                span(b, e, kKeyword);
                afterTypeKeyword_ = word == "record";
                return;
            }
            if (inSet(kConstants, word)) {
                span(b, e, kConstant);
                return;
            }
            if (inSet(kTypes, word)) {
                span(b, e, kType);
                return;
            }
        }
        const std::size_t next = skipBlanks(line_, e);
        if (pendingType)
            span(b, e, kType);
        else if (next < n_ && line_[next] == '(')
            span(b, e, kFunction);
        i_ = next;
    }

    // Whether contextual keyword `word`, ending at `e`, is a keyword here: `file` before a type
    // keyword or modifier, an accessor before ';', '{' or '=>'. (The look-ahead reads the next
    // token once more.)
    bool contextualApplies(std::string_view word, std::size_t e) const {
        const std::size_t next = skipBlanks(line_, e);
        if (word == "file") {
            if (next >= n_ || !isIdentStart(static_cast<unsigned char>(line_[next]))) return false;
            return inSet(kFileFollowers, line_.substr(next, identEnd(line_, next) - next));
        }
        if (word == "get" || word == "set" || word == "init" || word == "add" || word == "remove")
            return next < n_ && (line_[next] == ';' || line_[next] == '{' ||
                                 (line_[next] == '=' && next + 1 < n_ && line_[next + 1] == '>'));
        return true;
    }

    // A preprocessor line, '#' at i_.
    void directive() {
        const std::size_t b = skipBlanks(line_, i_ + 1);
        const std::size_t e = b < n_ && isIdentStart(static_cast<unsigned char>(line_[b])) ? identEnd(line_, b) : b;
        span(i_, e, kPreprocessor);
        if (inSet(kMessageDirectives, line_.substr(b, e - b))) {
            span(e, n_, kPreprocessor);
            i_ = n_;
            return;
        }
        i_ = e;
        while (i_ < n_) {
            const auto c = static_cast<unsigned char>(line_[i_]);
            if (isBlank(c)) {
                ++i_;
            } else if (c == '/' && i_ + 1 < n_ && line_[i_ + 1] == '/') {
                span(i_, n_, kComment);
                i_ = n_;
            } else if (c == '"') {
                std::size_t q = i_ + 1;
                while (q < n_ && line_[q] != '"') ++q;
                q = q < n_ ? q + 1 : n_;
                span(i_, q, kString);
                i_ = q;
            } else {
                const std::size_t t = i_;
                if (isIdentByte(c)) {
                    i_ = identEnd(line_, i_);
                } else {
                    while (i_ < n_) {
                        const auto p = static_cast<unsigned char>(line_[i_]);
                        if (isBlank(p) || isIdentByte(p) || p == '"' ||
                            (p == '/' && i_ + 1 < n_ && line_[i_ + 1] == '/'))
                            break;
                        ++i_;
                    }
                }
                span(t, i_, kPreprocessor);
            }
        }
    }

    // A character literal, '\'' at i_, to its end or the line's end.
    void charLiteral() {
        std::size_t piece = i_;
        ++i_;
        while (i_ < n_) {
            const char c = line_[i_];
            if (c == '\\' && i_ + 1 < n_) {
                if (const std::size_t e = escapeEnd(line_, i_)) {
                    span(piece, i_, kString);
                    span(i_, e, kEscape);
                    i_ = piece = e;
                    continue;
                }
                i_ += static_cast<unsigned char>(line_[i_ + 1]) < 0x80 ? 2 : 1;
                continue;
            }
            ++i_;
            if (c == '\'') break;
        }
        span(piece, i_, kString);
    }

    // Closes the string at the top, with i_ just past its closing quotes (and a u8 suffix).
    void closeString() {
        if (i_ + 1 < n_ && (line_[i_] == 'u' || line_[i_] == 'U') && line_[i_ + 1] == '8' &&
            !(i_ + 2 < n_ && isIdentByte(static_cast<unsigned char>(line_[i_ + 2]))))
            i_ += 2;
        span(pieceStart_, i_, kString);
        pieceStart_ = i_;
        popFrame();
    }

    // String text up to the string's end, a hole, or the line's end.
    void stringText() {
        const Frame frame = frames_.top();
        const Frame kind = kindOf(frame);
        const bool interpolated = (frame & kInterpolated) != 0;
        const std::size_t quotes = quotesOf(frame);
        const std::size_t braces = holeBraces(frame);
        while (i_ < n_) {
            const char c = line_[i_];
            if (c == '\\' && kind == kRegular) {
                if (i_ + 1 == n_) {
                    ++i_;
                    break;
                }
                if (const std::size_t e = escapeEnd(line_, i_)) {
                    span(pieceStart_, i_, kString);
                    span(i_, e, kEscape);
                    i_ = pieceStart_ = e;
                    continue;
                }
                // Any other backslash keeps an ASCII byte after it, except an interpolated
                // string's brace, which keeps its meaning; a non-ASCII byte is left to the loop
                // so the step stays on a code point boundary.
                const char next = line_[i_ + 1];
                i_ += static_cast<unsigned char>(next) < 0x80 && !(interpolated && (next == '{' || next == '}')) ? 2 : 1;
                continue;
            }
            if (c == '"') {
                if (kind == kRawString) {
                    // A run of at least `quotes` closes the string at its end; a shorter one is text.
                    const std::size_t e = runEnd(line_, i_, '"');
                    const bool closes = e - i_ >= quotes;
                    i_ = e;
                    if (closes) return closeString();
                    continue;
                }
                if (kind == kVerbatim && i_ + 1 < n_ && line_[i_ + 1] == '"') {
                    span(pieceStart_, i_, kString);
                    span(i_, i_ + 2, kEscape);
                    i_ = pieceStart_ = i_ + 2;
                    continue;
                }
                ++i_;
                return closeString();
            }
            if (interpolated && (c == '{' || c == '}')) {
                if (kind != kRawString) {
                    if (i_ + 1 < n_ && line_[i_ + 1] == c) {  // {{ and }}
                        span(pieceStart_, i_, kString);
                        span(i_, i_ + 2, kEscape);
                        i_ = pieceStart_ = i_ + 2;
                        continue;
                    }
                    if (c == '{') {
                        span(pieceStart_, i_, kString);
                        pushFrame(kHole, i_);
                        ++i_;
                        return;
                    }
                } else if (c == '{') {
                    // A run of at least `braces` opens a hole with its last `braces`; the rest is
                    // text.
                    const std::size_t e = runEnd(line_, i_, '{');
                    if (e - i_ >= braces) {
                        span(pieceStart_, e - braces, kString);
                        pushFrame(kHole, e - braces);
                        i_ = e;
                        return;
                    }
                    i_ = e;
                    continue;
                }
            }
            ++i_;
        }
        span(pieceStart_, n_, kString);
    }

    // A format spec's text up to the hole's closing braces, the string's end, or the line's end.
    void specText() {
        const Frame str = owner();
        const std::size_t braces = holeBraces(str);
        while (i_ < n_) {
            const char c = line_[i_];
            if (c == '}') {
                const std::size_t e = runEnd(line_, i_, '}', braces);
                if (e - i_ >= braces) {
                    span(pieceStart_, i_, kString);
                    i_ = e;
                    popFrame();
                    pieceStart_ = i_;
                    return;
                }
                ++i_;
                continue;
            }
            if (c == '"') {
                // The string ends inside the hole: close the hole and let the string close.
                if (kindOf(str) == kRawString) {
                    const std::size_t e = runEnd(line_, i_, '"');
                    if (e - i_ < quotesOf(str)) {
                        i_ = e;
                        continue;
                    }
                } else if (kindOf(str) == kVerbatim && i_ + 1 < n_ && line_[i_ + 1] == '"') {
                    i_ += 2;
                    continue;
                }
                span(pieceStart_, i_, kString);
                pieceStart_ = i_;
                popFrame();
                return;
            }
            ++i_;
        }
        span(pieceStart_, n_, kString);
    }

    // A block comment's text up to "*/" or the line's end.
    void commentText() {
        while (i_ + 1 < n_) {
            if (line_[i_] == '*' && line_[i_ + 1] == '/') {
                i_ += 2;
                span(pieceStart_, i_, kComment);
                pieceStart_ = i_;
                popFrame();
                return;
            }
            ++i_;
        }
        i_ = n_;
        span(pieceStart_, n_, kComment);
    }

    void closeAtLineEnd() {
        while (!frames_.empty()) {
            const Frame top = frames_.top();
            if (isHole(top)) {
                if (!(top & kSpec) || kindOf(owner()) != kRegular) return;
            } else if (kindOf(top) != kRegular) {
                return;
            }
            popFrame();
        }
    }

    std::string_view line_;
    std::size_t n_;
    std::vector<TextSpan>& out_;
    detail::FrameStack<Frame, kMaxFrames> frames_;
    std::size_t i_ = 0;
    std::size_t pieceStart_ = 0;     // where the current run of string or comment text began
    bool firstToken_ = false;        // no token yet on a line entered in state 0
    bool afterTypeKeyword_ = false;  // the last token was class, struct, interface, enum or record
    std::size_t deepStart_ = 0;      // where the construct that went past kMaxFrames began
    bool saturated_ = false;         // a hole's bracket depth saturated on this line
};

class CsharpLexer final : public Lexer {
public:
    std::string_view name() const override { return "csharp"; }
    std::span<const std::string_view> extensions() const override { return kExtensions; }
    std::span<const std::string_view> classes() const override { return kClasses; }
    const LanguageConfig& config() const override { return config_; }
    LexState lexLine(std::string_view line, LexState in, LexContext& ctx, std::vector<TextSpan>& out) const override {
        out.clear();
        return CsharpLine(line, out).run(in, ctx);
    }

private:
    static constexpr std::array<std::string_view, 1> kExtensions{".cs"};
    LanguageConfig config_{
        .lineComment = "//", .blockCommentStart = "/*", .blockCommentEnd = "*/", .tripleQuotes = true};
};

}  // namespace

std::shared_ptr<const Lexer> csharpLexer() {
    static const std::shared_ptr<const Lexer> lexer = std::make_shared<const CsharpLexer>();
    return lexer;
}

}  // namespace wb::code
