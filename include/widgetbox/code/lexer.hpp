#pragma once
/// @file
/// widgetbox::code lexers: the public interface of a line-at-a-time incremental lexer, the
/// per-language editing configuration, and the built-in lexer lookup.
///
/// A Lexer is a stateless const object. lexLine lexes one line from the state the line is entered
/// with and returns the state the next line is entered with, so a highlighter re-lexes from an
/// edited line only until a line's entering state matches the one it was lexed with before.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "widgetbox/text_edit_hooks.hpp"

namespace wb::code {

/// @addtogroup editor
/// @{

/// A lexer's state between lines. 0 is the start state (the first line, and any line outside
/// every multi-line construct); a lexer packs its own kind, depth and level bits, and the high 32
/// bits may hold a LexContext id (below 2^31: bit 63 is kLexStateLossy).
using LexState = std::uint64_t;

/// The bit a lexer sets in a state that cannot carry everything that affects later lines: most
/// often a string LexContext::intern refused (it returns 0 for a string over kMaxInterned bytes,
/// so two different over-long raw-string delimiters or frame stacks would otherwise pack the same
/// state). A lexer entered in a lossy state must still lex sensibly (say, as an unterminated
/// plain string), and it must never pack id 0 as if it were exact.
inline constexpr LexState kLexStateLossy = LexState{1} << 63;

/// Whether a line entered in `a` is known to lex exactly as one entered in `b`: the states are
/// equal and not lossy. A lossy state matches no state, not even itself, so a highlighter that
/// re-lexes until a line's entering state matches the one it was lexed with never stops at one.
/// Compare states with this, not ==.
constexpr bool lexStatesMatch(LexState a, LexState b) { return a == b && (a & kLexStateLossy) == 0; }

/// Strings a lexer needs to carry across lines but cannot pack into a LexState (a C++ raw-string
/// delimiter, a stack of open string frames), interned to 32-bit ids. Ids start at 1 and stay
/// valid until clear() or the context's end; interning the same text again returns the same id.
/// One context serves one highlighted document (Highlighter owns one), so states round-trip
/// exactly.
class LexContext {
public:
    /// The longest string intern() accepts, in bytes.
    static constexpr std::size_t kMaxInterned = 64;

    LexContext();
    ~LexContext();
    LexContext(LexContext&&) noexcept;
    LexContext& operator=(LexContext&&) noexcept;
    LexContext(const LexContext&) = delete;
    LexContext& operator=(const LexContext&) = delete;

    /// The id of `s` (from 1), interning it if it is new; 0 (nothing stored) when `s` is longer
    /// than kMaxInterned bytes, in which case the lexer's state is lossy (kLexStateLossy).
    std::uint32_t intern(std::string_view s);
    /// The text of an id intern() returned; empty for 0 and for ids this context never returned.
    /// The view stays valid until clear() or the context's end.
    std::string_view text(std::uint32_t id) const;
    /// The number of interned strings.
    std::size_t size() const;
    /// Forgets every interned string: ids start from 1 again, and every id and text() view handed
    /// out before is invalid (so are the states holding them). A Highlighter clears its context
    /// whenever it starts over (a new text, document or lexer), so the context holds only what the
    /// current document's states need.
    void clear();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// What editing plug-ins need to know about a language. `brackets` are (open, close) pairs;
/// `quotes` the characters that delimit strings; an empty comment string means the language has
/// no such comment. `stringPrefixes` are the identifiers that may stand right before a quote and
/// still open a string (Python's f, rb; C++'s u8, L), so a quote typed after one of them pairs
/// although it follows an identifier byte (case-sensitive: list each spelling). `tripleQuotes`:
/// a quote typed after two of it opens a triple-quoted string (Python, C# raw strings), which
/// pairing closes with three. `compoundKeywords` are the words that start a statement whose
/// block may follow on the same line (Python's `if a: pass`): a dedenting line typed after a line
/// starting with one belongs at that line's indent, as after a line that opens a block.
struct LanguageConfig {
    std::string lineComment{}, blockCommentStart{}, blockCommentEnd{};
    std::vector<std::pair<char, char>> brackets{{'(', ')'}, {'[', ']'}, {'{', '}'}};
    std::string quotes{"\"'"};
    std::vector<std::string> stringPrefixes{};
    bool tripleQuotes = false;
    std::vector<std::string> compoundKeywords{};
};

/// A language's lexer. The common span classes, themed as `TextSpan.<class>` by the built-in
/// themes, are keyword, type, builtin, constant, function, number, string, escape, comment,
/// preprocessor and decorator; a lexer may use any subset, and a host lexer any names (classes no
/// theme rule styles paint as plain text).
class Lexer {
public:
    virtual ~Lexer() = default;

    /// The language id (the LSP languageId of the built-ins: "lua", "python", "cpp", "csharp").
    virtual std::string_view name() const = 0;
    /// The file extensions this lexer is picked for by lexerForPath, each with its leading '.'
    /// (".lua"), in lower case.
    virtual std::span<const std::string_view> extensions() const = 0;
    /// The span class names; a span's cls is a 1-based index into this list.
    virtual std::span<const std::string_view> classes() const = 0;
    /// Lexes `line` (one line, without its '\n') entered in state `in`: clears `out`, fills it
    /// with spans whose cls is a 1-based index into classes(), sorted by begin, non-overlapping
    /// and inside the line, and returns the state the next line is entered with. It is a single
    /// forward pass over the bytes (linear in the line's length) and accepts any bytes.
    virtual LexState lexLine(std::string_view line, LexState in, LexContext& ctx,
                             std::vector<TextSpan>& out) const = 0;
    virtual const LanguageConfig& config() const = 0;

    /// Auto-indent: the indent levels the line after `line` (entered in state `in`, interning into
    /// `ctx` as lexLine does) gains; only its sign is used. The default, outside strings and
    /// comments: +1 when the last non-blank byte is an opening bracket of config().brackets, else
    /// the sign of the brackets the line leaves open (`f(a,` +1) or closes from earlier lines
    /// (`    b);` -1), where closers before any other byte (the ones that dedented the line
    /// itself: `} else {`, `});`) do not count. Strings and comments are what lexLine spans with the classes "string", "escape"
    /// and "comment" when classes() names any of them (so block comments, and a line entered
    /// inside one, count); otherwise quoted runs (config().quotes, with backslash escapes) and
    /// the rest of the line from config().lineComment. The built-in Lua and Python lexers
    /// override it (see luaLexer, pythonLexer).
    virtual int indentChange(std::string_view line, LexState in, LexContext& ctx) const;
    /// Auto-indent: whether a line reading `trimmedLine` (leading blanks are skipped) belongs one
    /// level left of the line before it. The default is true when it starts with a closing bracket
    /// of config().brackets. The Lua and Python lexers add their block keywords (whole words).
    virtual bool dedentsLine(std::string_view trimmedLine) const;
};

/// The built-in Lua 5.4 lexer: name() "lua", extensions {".lua"}, config {"--", "--[[", "]]",
/// the default brackets, quotes "\"'"}. One shared instance. indentChange: the sign of the block
/// openers (function, then, do, repeat, a leading else, '(' and '{') minus the closers (end,
/// until, ')' and '}') outside strings and comments, where closers before any other token (the
/// ones that dedented the line itself) do not count; dedentsLine: also a leading end, else,
/// elseif or until.
std::shared_ptr<const Lexer> luaLexer();
/// The built-in Python 3.12 lexer: name() "python", extensions {".py", ".pyi"}, config {"#", "",
/// "", the default brackets, quotes "\"'", the string prefixes (r, u, b, f and rb, br, fr, rf in
/// any case), triple quotes, the compound keywords (if, elif, else, for, while, try, except,
/// finally, with, def, class, async, match, case)}. One shared instance. indentChange (outside strings and comments):
/// +1 after a line ending in ':' or leaving a bracket open, -1 after one closing a bracket opened
/// above (not at its start) or whose first token is return, pass, raise, break or continue;
/// dedentsLine: also a leading else, elif, except or finally.
std::shared_ptr<const Lexer> pythonLexer();
/// The built-in C and C++26 lexer: name() "cpp", extensions {".c", ".cc", ".cpp", ".cxx", ".h",
/// ".hh", ".hpp", ".hxx", ".inl", ".ipp"}, config {"//", "/*", "*/", the default brackets, quotes
/// "\"'", the string prefixes L, u, U, u8, R, LR, uR, UR, u8R}. One shared instance.
std::shared_ptr<const Lexer> cppLexer();
/// The built-in C# 12 lexer: name() "csharp", extensions {".cs"}, config {"//", "/*", "*/", the
/// default brackets, quotes "\"'", triple quotes (raw strings)}. One shared instance.
std::shared_ptr<const Lexer> csharpLexer();

/// The built-in lexer for a language name ("lua", "python", "cpp" (also "c", "c++"), "csharp"
/// (also "cs", "c#"), ASCII case-insensitive), or null.
std::shared_ptr<const Lexer> lexerForName(std::string_view name);
/// The built-in lexer for a file path by its extension (ASCII case-insensitive), or null.
std::shared_ptr<const Lexer> lexerForPath(std::string_view path);

/// @}

}  // namespace wb::code
