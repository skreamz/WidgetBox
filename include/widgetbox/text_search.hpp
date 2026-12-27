#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "widgetbox/text_document.hpp"

namespace wb {

/// @addtogroup text
/// @{

/// How a SearchPattern reads its pattern. Case-insensitive search folds ASCII letters only
/// (non-ASCII text matches exactly). Whole word: neither edge of a match may lie inside a word
/// (between two word characters, TextField's word class 1), so a needle may begin or end with
/// punctuation ("-foo" is found in "a -foo b"; "foo" is not found in "foobar"). Literal patterns
/// that are not valid UTF-8 have each bad byte replaced by U+FFFD, as TextDocument does.
struct SearchOptions {
    bool caseSensitive = false, wholeWord = false, regex = false;
};

/// What is wrong with a SearchPattern, for an app that words the message itself
/// (SearchPattern::error() is English).
enum class SearchError : std::uint8_t {
    NoError,                ///< The pattern is valid.
    UnbalancedParenthesis,  ///< A `(` without its `)`, or the other way round.
    NothingToRepeat,        ///< `*`, `+`, `?` or `{n}` with nothing before it.
    RepeatTooLarge,         ///< A repeat count above SearchPattern::kMaxRepeat.
    InvalidRepeatRange,     ///< `{n,m}` with m less than n.
    NestedTooDeeply,        ///< Groups and repeats deeper than SearchPattern::kMaxNesting.
    TrailingBackslash,      ///< The pattern ends in a lone backslash.
    InvalidEscape,          ///< An unknown character after a backslash, or bad hex digits.
    UnterminatedClass,      ///< A `[` without its `]`.
    InvalidRange,           ///< A range in `[...]` that runs backwards or has a class at an end.
    TooComplex              ///< More than SearchPattern::kMaxProgram instructions.
};

/// One match in a line. Offsets are bytes in the line's UTF-8. groups[0] is the whole match
/// (begin, end); groups[k] is capture group k; bit k of groupMask is set when group k took part.
struct LineMatch {
    std::size_t begin = 0, end = 0;
    std::array<std::pair<std::size_t, std::size_t>, 10> groups{};
    std::uint16_t groupMask = 0;
};

class SearchState;

/// Matches found in a document, in document order. `complete` is false when the search stopped
/// at its match limit or its step budget before reaching the last line. Then {nextLine,
/// nextColumn} is where a search continuing it starts: every match before it has been reported
/// and none was cut short (at the limit, the next match's start; at the budget, the earliest start
/// any partial match could still have, or the next line's start between lines). When complete,
/// nextLine is the last line searched plus one. `state` (at the budget, inside a line) is the
/// search's own state there: passed back to findAll with that position, it continues exactly where
/// it stopped instead of reading again from nextColumn. `steps` is what the search spent (it may
/// pass the budget by the work of one step).
struct SearchResult {
    std::vector<TextRange> matches;
    bool complete = true;
    std::size_t nextLine = 0, nextColumn = 0;
    std::uint64_t steps = 0;
    std::shared_ptr<const SearchState> state;
};

struct FindAllOptions;

/// A compiled search pattern: a literal string, or a regular expression run by a Pike VM (linear in
/// line length times program size, no backtracking, no recursion on the input).
///
/// Regex syntax (one line; nothing matches a line break): literal code points; `.` (any code
/// point); `[...]` and `[^...]` with ranges and the escapes below; `\d \D` (ASCII digits), `\w \W`
/// (word class 1), `\s \S` (word class 0: spaces and tabs); `\b \B` (word boundary); `^ $` (line
/// start and end); `( )` captures groups 1-9 (later groups do not capture); `(?: )`; `|`;
/// `* + ? {n} {n,} {n,m}` and their lazy forms with a trailing `?`; escapes `\\ \t \xHH \u{H...}`
/// and any escaped ASCII punctuation. Any other character after `\` is "Invalid escape". A `{`
/// that does not start a counted repeat is a literal. Alternation is leftmost-first (as in Perl
/// and JavaScript). Errors name the byte offset in the pattern, e.g. "Unbalanced parenthesis at 0".
///
/// Repeats whose body can match nothing: an iteration of `*`, `+` or `{n,}` that matches nothing
/// ends that loop (as in JavaScript), while the copies of a counted repeat and `?` accept an empty
/// body (as in Perl). Quantifiers may be stacked and each applies to the one before: `a*+` means
/// `(?:a*)+` (not possessive), `a{2}{3}` means `(?:a{2}){3}`.
///
/// Limits: repeat counts at most kMaxRepeat ("Repeat count too large"); groups and repeats nested
/// at most kMaxNesting deep ("Pattern nested too deeply"); at most kMaxProgram VM instructions with
/// counted repeats expanded ("Pattern too complex").
///
/// Empty matches are never results: find returns the leftmost non-empty match (at that start the
/// highest-priority non-empty one), so `^`, `$` and `a*` alone find nothing.
class SearchPattern {
public:
    static constexpr std::size_t kMaxProgram = 4000, kMaxRepeat = 1000, kMaxNesting = 100;
    /// The default match limit of findAll.
    static constexpr std::size_t kMaxMatches = 20000;
    /// The default number of steps one findAll or findNext call may take. A regex step is one VM
    /// instruction: a thread advanced over one code point, or a jump, split, save or assertion
    /// the VM walks to reach the threads of a position (so zero-width work is bounded too).
    /// Literal search counts one step per byte examined.
    static constexpr std::uint64_t kStepBudget = 20000000;

    /// Valid, empty, matches nothing.
    SearchPattern() = default;
    /// Never throws (an invalid pattern sets error()).
    SearchPattern(std::string_view pattern, SearchOptions options);

    bool valid() const { return error_.empty(); }
    /// What is wrong with the pattern, in English (empty when valid). errorCode() and
    /// errorPosition() say the same without words.
    const std::string& error() const { return error_; }
    /// What is wrong with the pattern; SearchError::NoError when it is valid.
    SearchError errorCode() const { return errorCode_; }
    /// The byte offset in pattern() that the error is about; 0 when it is about all of it
    /// (SearchError::TooComplex), and for a valid pattern.
    std::size_t errorPosition() const { return errorPosition_; }
    /// An empty pattern is valid and finds nothing.
    bool empty() const { return pattern_.empty(); }
    const std::string& pattern() const { return pattern_; }
    SearchOptions options() const { return options_; }

    /// The first non-empty match starting at or after byte `from` (rounded up to a code-point
    /// boundary). The text before `from` is still seen by `^` and `\b`. `steps`, when given, is
    /// increased by the steps taken. nullopt for an invalid or empty pattern.
    std::optional<LineMatch> find(std::string_view line, std::size_t from,
                                  std::uint64_t* steps = nullptr) const;

    /// Regex: `$0`-`$9` and `$&` insert groups of `m` (a group that did not take part inserts
    /// nothing), `$$` inserts a dollar, any other `$` is kept. Literal: `replacement` as is.
    std::string expand(std::string_view replacement, std::string_view line,
                       const LineMatch& m) const;

private:
    /// The compiled program, and where a budgeted scan stopped inside a line (both defined in
    /// text_search.cpp).
    struct Compiled;
    struct Resume;
    friend class SearchState;
    friend SearchResult findAll(const TextDocument&, const SearchPattern&, const FindAllOptions&);
    friend std::optional<TextRange> findNext(const TextDocument&, const SearchPattern&,
                                             TextPosition, bool, bool, std::uint64_t);
    struct Scratch;
    enum class Scan { Found, NotFound, OutOfSteps };
    /// Like find, but gives up (OutOfSteps) once `steps` passes `budget`, after at least one
    /// position, saving where it was in `resume` (when given); a `resume` that is active continues
    /// from there instead of `from`.
    Scan scan(std::string_view line, std::size_t from, std::uint64_t& steps, std::uint64_t budget,
              Scratch& scratch, LineMatch& out, Resume* resume = nullptr) const;

    std::string pattern_;
    SearchOptions options_{};
    std::string error_;
    std::shared_ptr<const Compiled> compiled_;
    SearchError errorCode_ = SearchError::NoError;
    std::size_t errorPosition_ = 0;
};

/// What findAll searches and how far it goes.
struct FindAllOptions {
    /// Lines firstLine..lastLine (clamped to the document), firstLine from byte firstColumn (the
    /// text before it is still seen by `^` and `\b`).
    std::size_t firstLine = 0, lastLine = SIZE_MAX, firstColumn = 0;
    /// Stop once this many matches are found and another one exists.
    std::size_t limit = SearchPattern::kMaxMatches;
    /// Stop once this many steps are spent: each line visited costs a step, besides the search's
    /// own.
    std::uint64_t budget = SearchPattern::kStepBudget;
    /// A previous result's state, to continue that search exactly (see below); null: none.
    const SearchState* resume = nullptr;
};

/// Every match of `p` in the lines `o` names, line by line in order, without overlaps. Stops with
/// `complete` false at o.limit matches or at o.budget steps; a caller may search in slices with a
/// smaller budget, each continuing from the previous result's {nextLine, nextColumn} with its
/// `state` as o.resume.
///
/// Progress inside a line needs the state: a search continued from nextColumn alone starts again
/// at the earliest place a match could still begin, which may not advance at all (`[ab]+c` over a
/// long run of a's keeps column 0 until the run ends), so a chain of small budgets without the
/// state can stall. With the state every call searches at least one more position.
///
/// A state is used only for the same document (TextDocument::id), the same compiled pattern and
/// firstColumn equal to the result's nextColumn, and only while the line it was made for is
/// unchanged: at the same line of the same revision, or, after edits elsewhere, at firstLine when
/// that line's text is still the same (the caller follows the line as lines are added or removed
/// above it). Any other state is ignored (the search starts at firstColumn). An invalid or empty
/// pattern finds nothing.
///
/// "The same text" is decided by length and a 64-bit FNV-1a hash of the line, saved with the
/// state: a state depends only on the document, the pattern, the column and the line's text, so
/// any line with that text may continue it. A hash collision (about 2^-64 for a changed line of
/// the same length) would continue over different text: wrong matches on that line, never a read
/// out of bounds (every saved column is within the length). Hashing costs one step per 64 bytes
/// of the line, and one, within o.budget: a line is hashed when a state is saved for it, unless
/// the state it continued already held its hash (a later slice of an unchanged line hashes
/// nothing), and when a state is checked after edits elsewhere.
SearchResult findAll(const TextDocument& doc, const SearchPattern& p, const FindAllOptions& o = {});

/// Forward: the first match starting at or after `from`. Backward: the last match starting before
/// `from` (within a line, matches are taken without overlaps from its start). With wrapAround the
/// search continues from the other end of the document up to `from`. nullopt when nothing is
/// found, the pattern is invalid or empty, or `budget` steps are spent.
std::optional<TextRange> findNext(const TextDocument& doc, const SearchPattern& p,
                                  TextPosition from, bool forward = true, bool wrapAround = true,
                                  std::uint64_t budget = SearchPattern::kStepBudget);

/// @}

} // namespace wb
