// The Python 3.12 lexer.
//
// Strings nest (PEP 701): an f-string's replacement field is code, which may open strings of any
// quote, f-strings among them, and a field may span lines even in a single-quoted f-string. The
// lexer keeps a stack of frames (preflight P5), one byte each:
//   a string frame (bit 7 clear): bit 0 '"' (else '\''), bit 1 triple-quoted, bit 2 raw, bit 3 f,
//     bit 4 bytes
//   a replacement field (bit 7 set): bit 6 in the format spec (after the top-level ':'), bits 0-5
//     the open brackets of the field's code (exact up to 62; 63 means saturated, and a state
//     with a saturated field, or from a line where one saturated, is lossy)
// A field frame sits on the string frame (or format-spec field) it was opened in; a string frame
// sits on a field (or is the bottom frame).
//
// State layout (LexState, 64 bits; 0 is code outside every string):
//   bits 0-7   the top frame
//   bits 8-15  the number of frames, 1 to kMaxFrames
//   bits 16-31 0
//   bits 32-62 with two or more frames, the LexContext id of the whole stack (bottom first)
//   bit 63     kLexStateLossy, set when the line ends nested deeper than kMaxFrames (the state
//              keeps the bottom kMaxFrames frames), a field's bracket count saturated (on the
//              line, or in a frame the state keeps), the context refuses the stack (it cannot:
//              kMaxFrames is LexContext::kMaxInterned) or the id does not fit in 31 bits
// Nesting deeper than kMaxFrames is lexed as one string span: the frames past the cap are kept
// for the rest of the line only, so its closers on that line still pop them.
//
// At a line's end, a single-quoted string (not continued by a backslash) and a format spec of a
// single-quoted f-string are unterminated and closed; triple-quoted strings and fields stay open.
//
// One forward pass per line: every step consumes at least one byte, and the look-aheads (blanks
// before '(', a soft keyword's next token, an escape, a decorator's name) consume or skip what
// they read. Walking the stack for a format spec's string is bounded by kMaxFrames.
//
// The soft keywords match and case are keywords only on a line whose first token they are and
// whose last code token is a ':' outside brackets; the span is pushed as a keyword and settled
// (kept, re-classed or removed) at the line's end.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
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

enum Cls : std::uint16_t {
    kKeyword = 1, kType, kBuiltin, kConstant, kFunction, kNumber, kString, kEscape, kComment, kDecorator
};
constexpr std::array<std::string_view, 10> kClasses{"keyword", "type",   "builtin", "constant", "function",
                                                    "number",  "string", "escape",  "comment",  "decorator"};

constexpr auto kKeywords = std::to_array<std::string_view>({
    "and", "as", "assert", "async", "await", "break", "class", "continue", "def", "del", "elif", "else",
    "except", "finally", "for", "from", "global", "if", "import", "in", "is", "lambda", "nonlocal", "not",
    "or", "pass", "raise", "return", "try", "while", "with", "yield"});
constexpr auto kSoftKeywords = std::to_array<std::string_view>({"case", "match", "type"});
constexpr auto kConstants = std::to_array<std::string_view>({"False", "None", "True"});
// Built-in functions, types and exceptions, plus self and cls.
constexpr auto kBuiltins = std::to_array<std::string_view>({
    "ArithmeticError", "AssertionError", "AttributeError", "BaseException", "BaseExceptionGroup",
    "BlockingIOError", "BrokenPipeError", "BufferError", "BytesWarning", "ChildProcessError",
    "ConnectionAbortedError", "ConnectionError", "ConnectionRefusedError", "ConnectionResetError",
    "DeprecationWarning", "EOFError", "Ellipsis", "EncodingWarning", "EnvironmentError", "Exception",
    "ExceptionGroup", "FileExistsError", "FileNotFoundError", "FloatingPointError", "FutureWarning",
    "GeneratorExit", "IOError", "ImportError", "ImportWarning", "IndentationError", "IndexError",
    "InterruptedError", "IsADirectoryError", "KeyError", "KeyboardInterrupt", "LookupError", "MemoryError",
    "ModuleNotFoundError", "NameError", "NotADirectoryError", "NotImplemented", "NotImplementedError",
    "OSError", "OverflowError", "PendingDeprecationWarning", "PermissionError", "ProcessLookupError",
    "RecursionError", "ReferenceError", "ResourceWarning", "RuntimeError", "RuntimeWarning",
    "StopAsyncIteration", "StopIteration", "SyntaxError", "SyntaxWarning", "SystemError", "SystemExit",
    "TabError", "TimeoutError", "TypeError", "UnboundLocalError", "UnicodeDecodeError", "UnicodeEncodeError",
    "UnicodeError", "UnicodeTranslateError", "UnicodeWarning", "UserWarning", "ValueError", "Warning",
    "ZeroDivisionError", "__import__", "abs", "aiter", "all", "anext", "any", "ascii", "bin", "bool",
    "breakpoint", "bytearray", "bytes", "callable", "chr", "classmethod", "cls", "compile", "complex",
    "copyright", "credits", "delattr", "dict", "dir", "divmod", "enumerate", "eval", "exec", "exit",
    "filter", "float", "format", "frozenset", "getattr", "globals", "hasattr", "hash", "help", "hex", "id",
    "input", "int", "isinstance", "issubclass", "iter", "len", "license", "list", "locals", "map", "max",
    "memoryview", "min", "next", "object", "oct", "open", "ord", "pow", "print", "property", "quit", "range",
    "repr", "reversed", "round", "self", "set", "setattr", "slice", "sorted", "staticmethod", "str", "sum",
    "super", "tuple", "type", "vars", "zip"});
static_assert(isSortedSet(kKeywords) && isSortedSet(kSoftKeywords) && isSortedSet(kConstants) &&
              isSortedSet(kBuiltins));

// Frame bits.
constexpr std::uint8_t kDq = 0x01, kTriple = 0x02, kRaw = 0x04, kF = 0x08, kBytes = 0x10;
constexpr std::uint8_t kField = 0x80, kSpec = 0x40, kDepthMask = 0x3F;
constexpr std::size_t kMaxFrames = LexContext::kMaxInterned;

constexpr bool isField(std::uint8_t f) { return (f & kField) != 0; }
constexpr char quoteOf(std::uint8_t f) { return (f & kDq) ? '"' : '\''; }

// The string-prefix flags of `word` (r, b, u, f in either case; at most two, of the valid pairs
// rb, br, rf, fr), or false when it is not a prefix.
bool stringPrefix(std::string_view word, std::uint8_t& flags) {
    const auto flag = [](char c) -> int {
        switch (detail::asciiLower(c)) {
            case 'r': return kRaw;
            case 'b': return kBytes;
            case 'f': return kF;
            case 'u': return 0;
            default: return -1;
        }
    };
    if (word.size() == 1) {
        const int f = flag(word[0]);
        if (f < 0) return false;
        flags = static_cast<std::uint8_t>(f);
        return true;
    }
    if (word.size() != 2) return false;
    const int a = flag(word[0]), b = flag(word[1]);
    // r with b or f, in either order.
    if (a < 0 || b < 0 || a == b || (a != kRaw && b != kRaw) || a + b == kRaw) return false;
    flags = static_cast<std::uint8_t>(a | b);
    return true;
}

// At line[pos] == '\\' with a byte after it, in a non-raw string: just past a valid escape, or 0.
std::size_t escapeEnd(std::string_view line, std::size_t pos, bool bytes) {
    const std::size_t n = line.size();
    const auto hexRun = [&](std::size_t count) -> std::size_t {
        if (pos + 2 + count > n) return 0;
        for (std::size_t k = 0; k < count; ++k)
            if (!isHexDigit(static_cast<unsigned char>(line[pos + 2 + k]))) return 0;
        return pos + 2 + count;
    };
    const char d = line[pos + 1];
    switch (d) {
        case '\\': case '\'': case '"': case 'a': case 'b': case 'f': case 'n': case 'r': case 't': case 'v':
            return pos + 2;
        case 'x':
            return hexRun(2);
        case 'u':
            return bytes ? 0 : hexRun(4);
        case 'U':
            return bytes ? 0 : hexRun(8);
        case 'N': {
            // \N{NAME}: names are letters, digits, spaces and hyphens, well under 128 bytes.
            if (bytes || pos + 2 >= n || line[pos + 2] != '{') return 0;
            std::size_t j = pos + 3;
            while (j < n && j < pos + 3 + 128) {
                const auto c = static_cast<unsigned char>(line[j]);
                if (!(detail::isAsciiLetter(c) || isDigit(c) || c == ' ' || c == '-')) break;
                ++j;
            }
            if (j > pos + 3 && j < n && line[j] == '}') return j + 1;
            return 0;
        }
        default:
            if (d >= '0' && d <= '7') {
                std::size_t j = pos + 1;
                while (j < n && j < pos + 4 && line[j] >= '0' && line[j] <= '7') ++j;
                return j;
            }
            return 0;
    }
}

// At line[pos], a digit or a '.' before one: just past the number (underscores, 0x/0o/0b,
// fraction, exponent, the imaginary 'j').
std::size_t numberEnd(std::string_view line, std::size_t pos) {
    const std::size_t n = line.size();
    const auto at = [&](std::size_t k) -> unsigned char { return k < n ? static_cast<unsigned char>(line[k]) : 0; };
    // Digits of `base` (2, 8, 10 or 16) and underscores.
    const auto digits = [&](std::size_t j, unsigned base) {
        for (;; ++j) {
            const unsigned char c = at(j);
            if (c == '_') continue;
            if (base == 16 ? isHexDigit(c) : (isDigit(c) && static_cast<unsigned>(c - '0') < base)) continue;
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
        std::size_t k = j + 1;
        if (at(k) == '+' || at(k) == '-') ++k;
        if (isDigit(at(k))) j = digits(k, 10);
    }
    if ((at(j) | 0x20) == 'j') ++j;
    return j;
}

// The frame stack of one line (detail::FrameStack: the first kMaxFrames frames, which a state can
// carry, and the frames past them for this line only).
struct Frames : detail::FrameStack<std::uint8_t, kMaxFrames> {
    // The string frame a format spec at the top belongs to (the nearest string frame below it,
    // looking at most kMaxFrames down), or a plain '"' frame when there is none in reach.
    std::uint8_t ownerString() const {
        for (std::size_t k = n; k > 0 && k + kMaxFrames > n; --k)
            if (!isField(at(k - 1))) return at(k - 1);
        return kDq;
    }
};

class PythonLine {
public:
    PythonLine(std::string_view line, std::vector<TextSpan>& out) : line_(line), n_(line.size()), out_(out) {}

    LexState run(LexState in, LexContext& ctx) {
        decode(in, ctx);
        firstToken_ = in == 0;
        pieceStart_ = 0;
        while (i_ < n_) {
            if (frames_.empty() || (isField(frames_.top()) && !(frames_.top() & kSpec)))
                codeToken();
            else if (!isField(frames_.top()))
                stringText();
            else
                specText();
        }
        closeAtLineEnd();
        if (frames_.overCap()) pushSpan(out_, line_, deepStart_, n_, kString);
        settleSoftKeyword();
        return encode(ctx);
    }

private:
    void decode(LexState in, LexContext& ctx) {
        const std::size_t count = static_cast<std::size_t>((in >> 8) & 0xFF);
        if (count == 0 || count > kMaxFrames) return;
        if (count >= 2) {
            const std::string_view bytes = ctx.text(static_cast<std::uint32_t>((in >> 32) & 0x7FFFFFFF));
            if (bytes.size() == count) {
                for (const char b : bytes) frames_.push(static_cast<std::uint8_t>(b));
                return;
            }
        }
        // One frame, or a stack the context does not hold: resume in the top frame.
        frames_.push(static_cast<std::uint8_t>(in & 0xFF));
    }

    LexState encode(LexContext& ctx) const {
        const LexState saturated = saturated_ ? kLexStateLossy : 0;
        if (frames_.empty()) return saturated;
        // Past the cap, the bottom kMaxFrames frames are kept and the state is lossy.
        const std::size_t kept = frames_.overCap() ? kMaxFrames : frames_.n;
        LexState state = frames_.f[kept - 1] | (LexState{kept} << 8) | saturated;
        if (frames_.overCap()) state |= kLexStateLossy;
        for (std::size_t k = 0; k < kept; ++k)
            if (isField(frames_.f[k]) && (frames_.f[k] & kDepthMask) == kDepthMask) state |= kLexStateLossy;
        if (kept == 1) return state;
        const std::string_view bytes(reinterpret_cast<const char*>(frames_.f.data()), kept);
        const std::uint32_t id = ctx.intern(bytes);
        if (id == 0 || id > 0x7FFFFFFF) return state | kLexStateLossy;
        return state | (LexState{id} << 32);
    }

    // Spans are dropped while the stack is past the cap; the deep part becomes one string span
    // from `deepStart_` when its last frame pops (or at the line's end).
    void span(std::size_t begin, std::size_t end, std::uint16_t cls) {
        if (!frames_.overCap()) pushSpan(out_, line_, begin, end, cls);
    }
    // Pushes a frame whose construct starts at `start`.
    void pushFrame(std::uint8_t frame, std::size_t start) {
        frames_.push(frame);
        if (frames_.n == kMaxFrames + 1) deepStart_ = start;
    }
    // Pops the top frame, with i_ just past its closer (or at what ends it).
    void popFrame() {
        frames_.pop();
        if (frames_.n == kMaxFrames) pushSpan(out_, line_, deepStart_, i_, kString);
    }

    // match/case pushed as a keyword: kept when the line's last code token is a top-level ':',
    // else given the class it would have had (or removed).
    void settleSoftKeyword() {
        if (softAt_ == kNoSoft || lastTopColon_) return;
        if (softFallback_ != 0)
            out_[softAt_].cls = softFallback_;
        else
            out_.erase(out_.begin() + static_cast<std::ptrdiff_t>(softAt_));
    }

    // Opens a string whose prefix starts at `begin` and whose quote is at `quoteAt`, and lexes its
    // text.
    void openString(std::size_t begin, std::size_t quoteAt, std::uint8_t flags) {
        const char q = line_[quoteAt];
        std::uint8_t frame = flags | (q == '"' ? kDq : 0);
        std::size_t textAt = quoteAt + 1;
        if (quoteAt + 2 < n_ && line_[quoteAt + 1] == q && line_[quoteAt + 2] == q) {
            frame |= kTriple;
            textAt = quoteAt + 3;
        }
        pushFrame(frame, begin);
        pieceStart_ = begin;
        i_ = textAt;
        stringText();  // so an opener at the line's end has its span
    }

    // One token of code (outside strings, or in a replacement field).
    void codeToken() {
        const char c = line_[i_];
        const auto uc = static_cast<unsigned char>(c);
        if (isBlank(uc)) {
            ++i_;
            return;
        }
        const bool first = firstToken_ && frames_.empty();
        firstToken_ = false;
        if (c != '#') lastTopColon_ = false;
        const bool pendingDef = afterDef_, pendingClass = afterClass_;
        afterDef_ = afterClass_ = false;

        if (isIdentStart(uc)) {
            const std::size_t b = i_;
            const std::size_t e = identEnd(line_, b);
            const std::string_view word = line_.substr(b, e - b);
            if (std::uint8_t flags = 0; e < n_ && (line_[e] == '"' || line_[e] == '\'') && stringPrefix(word, flags))
                return openString(b, e, flags);
            identifier(b, e, word, first, pendingDef, pendingClass);
            return;
        }
        if (isDigit(uc) || (c == '.' && i_ + 1 < n_ && isDigit(static_cast<unsigned char>(line_[i_ + 1])))) {
            const std::size_t e = numberEnd(line_, i_);
            span(i_, e, kNumber);
            i_ = e;
            return;
        }
        if (c == '"' || c == '\'') return openString(i_, i_, 0);
        if (c == '#') {
            span(i_, n_, kComment);
            i_ = n_;
            return;
        }
        if (c == '@' && first) {
            // A decorator: '@' and the dotted name after it.
            std::size_t e = skipBlanks(line_, i_ + 1);
            if (e < n_ && isIdentStart(static_cast<unsigned char>(line_[e]))) {
                e = identEnd(line_, e);
                while (e + 1 < n_ && line_[e] == '.' && isIdentStart(static_cast<unsigned char>(line_[e + 1])))
                    e = identEnd(line_, e + 1);
            } else {
                e = i_ + 1;
            }
            span(i_, e, kDecorator);
            i_ = e;
            return;
        }
        ++i_;
        if (frames_.empty()) {
            // Top-level code: its brackets, and whether this ':' could end a match/case line.
            if (c == '(' || c == '[' || c == '{') ++topDepth_;
            if ((c == ')' || c == ']' || c == '}') && topDepth_ > 0) --topDepth_;
            lastTopColon_ = c == ':' && topDepth_ == 0;
            return;
        }
        // In a replacement field: track its brackets; '}' and ':' at its top level end the code.
        std::uint8_t& field = frames_.top();
        const std::uint8_t depth = field & kDepthMask;
        switch (c) {
            case '(':
            case '[':
            case '{':
                if (depth + 1 < kDepthMask) {
                    ++field;
                } else {
                    field |= kDepthMask;
                    saturated_ = true;
                }
                break;
            case ')':
            case ']':
                if (depth > 0) --field;
                break;
            case '}':
                if (depth > 0) {
                    --field;
                } else {
                    popFrame();
                    pieceStart_ = i_;
                }
                break;
            case ':':
                if (depth == 0) {
                    field |= kSpec;
                    pieceStart_ = i_;
                }
                break;
            default:
                break;
        }
    }

    void identifier(std::size_t b, std::size_t e, std::string_view word, bool first, bool pendingDef,
                    bool pendingClass) {
        i_ = e;
        if (inSet(kKeywords, word)) {
            span(b, e, kKeyword);
            afterDef_ = word == "def";
            afterClass_ = word == "class";
            return;
        }
        const std::size_t next = skipBlanks(line_, e);
        const char after = next < n_ ? line_[next] : '\0';
        // match/case as a line's first token: a keyword when the line ends in a top-level ':'
        // (settled at the line's end); a call otherwise when '(' follows.
        if (first && (word == "match" || word == "case")) {
            span(b, e, kKeyword);
            softAt_ = out_.size() - 1;
            softFallback_ = after == '(' ? kFunction : 0;
            i_ = next;
            return;
        }
        // type: a line's first token, then a space, then neither '=', '.' nor '('.
        if (first && word == "type" && next > e && next < n_ && after != '=' && after != '.' && after != '(') {
            span(b, e, kKeyword);
            i_ = next;
            return;
        }
        if (inSet(kConstants, word)) {
            span(b, e, kConstant);
        } else if (!(b > 0 && line_[b - 1] == '.') && inSet(kBuiltins, word)) {
            span(b, e, kBuiltin);
        } else if (pendingClass) {
            span(b, e, kType);
        } else if (pendingDef || after == '(') {
            span(b, e, kFunction);
        }
        i_ = next;
    }

    // String text up to the string's end, a replacement field, or the line's end.
    void stringText() {
        const std::uint8_t frame = frames_.top();
        const char q = quoteOf(frame);
        const bool triple = frame & kTriple, raw = frame & kRaw, f = frame & kF;
        while (i_ < n_) {
            const char c = line_[i_];
            if (c == '\\') {
                if (i_ + 1 == n_) {  // backslash-newline: the string goes on
                    if (!raw) {
                        span(pieceStart_, i_, kString);
                        span(i_, n_, kEscape);
                        pieceStart_ = n_;
                    }
                    i_ = n_;
                    continued_ = true;
                    break;
                }
                if (!raw) {
                    if (const std::size_t e = escapeEnd(line_, i_, frame & kBytes)) {
                        span(pieceStart_, i_, kString);
                        span(i_, e, kEscape);
                        i_ = pieceStart_ = e;
                        continue;
                    }
                }
                // Any other backslash keeps the next byte (a quote among them) in the string; a
                // non-ASCII byte is left to the loop so the step stays on a code point boundary,
                // and so is an f-string's brace, which keeps its meaning after a backslash.
                const char next = line_[i_ + 1];
                i_ += static_cast<unsigned char>(next) < 0x80 && !(f && (next == '{' || next == '}')) ? 2 : 1;
                continue;
            }
            if (c == q && (!triple || (i_ + 2 < n_ && line_[i_ + 1] == q && line_[i_ + 2] == q))) {
                i_ += triple ? 3 : 1;
                span(pieceStart_, i_, kString);
                pieceStart_ = i_;
                popFrame();
                return;
            }
            if (f && (c == '{' || c == '}')) {
                if (i_ + 1 < n_ && line_[i_ + 1] == c) {  // {{ and }}
                    span(pieceStart_, i_, kString);
                    span(i_, i_ + 2, kEscape);
                    i_ = pieceStart_ = i_ + 2;
                    continue;
                }
                if (c == '{') {
                    span(pieceStart_, i_, kString);
                    pushFrame(kField, i_);
                    ++i_;
                    return;
                }
            }
            ++i_;
        }
        span(pieceStart_, n_, kString);
    }

    // A format spec's text up to a nested field, the field's '}', or the line's end.
    void specText() {
        const std::uint8_t owner = frames_.ownerString();
        const char q = quoteOf(owner);
        const bool triple = owner & kTriple;
        while (i_ < n_) {
            const char c = line_[i_];
            if (c == '{' || c == '}') {
                span(pieceStart_, i_, kString);
                ++i_;
                if (c == '{')
                    pushFrame(kField, i_ - 1);
                else
                    popFrame();
                pieceStart_ = i_;
                return;
            }
            if (c == q && (!triple || (i_ + 2 < n_ && line_[i_ + 1] == q && line_[i_ + 2] == q))) {
                // The string ends inside the field: close the field and let the string close.
                span(pieceStart_, i_, kString);
                pieceStart_ = i_;
                popFrame();
                return;
            }
            // A backslash keeps an ASCII byte other than a brace in the spec.
            if (c == '\\' && i_ + 1 < n_ && static_cast<unsigned char>(line_[i_ + 1]) < 0x80 &&
                line_[i_ + 1] != '{' && line_[i_ + 1] != '}')
                i_ += 2;
            else
                ++i_;
        }
        span(pieceStart_, n_, kString);
    }

    void closeAtLineEnd() {
        while (!frames_.empty()) {
            const std::uint8_t top = frames_.top();
            if (!isField(top)) {
                if ((top & kTriple) || continued_) return;
            } else if (!(top & kSpec) || (frames_.ownerString() & kTriple)) {
                return;
            }
            popFrame();
            continued_ = false;
        }
    }

    std::string_view line_;
    std::size_t n_;
    std::vector<TextSpan>& out_;
    Frames frames_;
    std::size_t i_ = 0;
    std::size_t pieceStart_ = 0;  // where the current run of string text began
    bool firstToken_ = false;     // no token yet on a line entered in state 0
    bool afterDef_ = false, afterClass_ = false;
    bool continued_ = false;      // the line ended in a string with a backslash
    std::size_t deepStart_ = 0;   // where the construct that went past kMaxFrames began
    static constexpr std::size_t kNoSoft = static_cast<std::size_t>(-1);
    std::size_t softAt_ = kNoSoft;  // index in out_ of a provisional match/case keyword
    std::uint16_t softFallback_ = 0;
    std::size_t topDepth_ = 0;      // open brackets of top-level code on this line
    bool lastTopColon_ = false;     // the last code token was a top-level ':'
    bool saturated_ = false;        // a field's bracket count saturated on this line
};

class PythonLexer final : public Lexer {
public:
    std::string_view name() const override { return "python"; }
    std::span<const std::string_view> extensions() const override { return kExtensions; }
    std::span<const std::string_view> classes() const override { return kClasses; }
    const LanguageConfig& config() const override { return config_; }
    LexState lexLine(std::string_view line, LexState in, LexContext& ctx, std::vector<TextSpan>& out) const override {
        out.clear();
        return PythonLine(line, out).run(in, ctx);
    }
    int indentChange(std::string_view line, LexState in, LexContext& ctx) const override;
    bool dedentsLine(std::string_view trimmedLine) const override;

private:
    static constexpr std::array<std::string_view, 2> kExtensions{".py", ".pyi"};
    // r, u, b, f and the two-letter rb, br, fr, rf, in every spelling of case.
    static std::vector<std::string> stringPrefixes() {
        std::vector<std::string> out;
        for (const char* one : {"r", "u", "b", "f"}) {
            out.emplace_back(one);
            out.back()[0] = static_cast<char>(out.back()[0] - 'a' + 'A');
            out.emplace_back(one);
        }
        for (const char* two : {"rb", "br", "fr", "rf"})
            for (int mask = 0; mask < 4; ++mask) {
                std::string p = two;
                for (int k = 0; k < 2; ++k)
                    if (mask & (1 << k)) p[k] = static_cast<char>(p[k] - 'a' + 'A');
                out.push_back(std::move(p));
            }
        return out;
    }
    LanguageConfig config_{.lineComment = "#",
                           .stringPrefixes = stringPrefixes(),
                           .tripleQuotes = true,
                           .compoundKeywords = {"if", "elif", "else", "for", "while", "try", "except", "finally",
                                                "with", "def", "class", "async", "match", "case"}};
};

// Auto-indent (Decisions "Editing plug-ins"), outside strings and comments: +1 after a line ending
// in ':' or leaving a bracket open; -1 after one closing a bracket opened on an earlier line
// (closers before any other token dedented the line itself and do not count) or whose first
// token is return, pass, raise, break or continue.
int PythonLexer::indentChange(std::string_view line, LexState in, LexContext& ctx) const {
    int depth = 0;
    bool leading = true;  // no token but closers seen yet
    char last = 0;        // the last non-blank code byte
    std::string_view first;  // the line's first token, when it is a word
    bool firstSeen = false;
    std::vector<TextSpan> spans;
    detail::forEachCodeRun(*this, detail::nonCodeClasses(*this), line, in, ctx, spans, [&](std::size_t b, std::size_t e) {
        std::size_t i = b;
        while (i < e) {
            const auto c = static_cast<unsigned char>(line[i]);
            if (isBlank(c)) {
                ++i;
                continue;
            }
            if (detail::isIdentByte(c)) {
                const std::size_t j = std::min(identEnd(line, i), e);
                if (!firstSeen && i == skipBlanks(line, 0)) first = line.substr(i, j - i);
                firstSeen = true;
                leading = false;
                last = line[j - 1];
                i = j;
                continue;
            }
            firstSeen = true;
            last = static_cast<char>(c);
            if (c == '(' || c == '[' || c == '{') {
                ++depth;
                leading = false;
            } else if (c == ')' || c == ']' || c == '}') {
                if (depth > 0 || !leading) --depth;
            } else {
                leading = false;
            }
            ++i;
        }
    });
    if (last == ':' || depth > 0) return 1;
    if (depth < 0) return -1;
    if (first == "return" || first == "pass" || first == "raise" || first == "break" || first == "continue") return -1;
    return 0;
}

bool PythonLexer::dedentsLine(std::string_view trimmedLine) const {
    const std::size_t i = skipBlanks(trimmedLine, 0);
    if (i < trimmedLine.size() && isIdentStart(static_cast<unsigned char>(trimmedLine[i]))) {
        const std::string_view word = trimmedLine.substr(i, identEnd(trimmedLine, i) - i);
        if (word == "else" || word == "elif" || word == "except" || word == "finally") return true;
    }
    return Lexer::dedentsLine(trimmedLine);
}

}  // namespace

std::shared_ptr<const Lexer> pythonLexer() {
    static const std::shared_ptr<const Lexer> lexer = std::make_shared<const PythonLexer>();
    return lexer;
}

}  // namespace wb::code
