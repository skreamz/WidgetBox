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

// How a SearchPattern reads its pattern. Case-insensitive search folds ASCII letters only
// (non-ASCII text matches exactly). Whole word: neither edge of a match may lie inside a word
// (between two word characters, TextField's word class 1), so a needle may begin or end with
// punctuation ("-foo" is found in "a -foo b"; "foo" is not found in "foobar"). Literal patterns
// that are not valid UTF-8 have each bad byte replaced by U+FFFD, as TextDocument does.
struct SearchOptions {
    bool caseSensitive = false, wholeWord = false, regex = false;
};

// One match in a line. Offsets are bytes in the line's UTF-8. groups[0] is the whole match
// (begin, end); groups[k] is capture group k; bit k of groupMask is set when group k took part.
struct LineMatch {
    std::size_t begin = 0, end = 0;
    std::array<std::pair<std::size_t, std::size_t>, 10> groups{};
    std::uint16_t groupMask = 0;
};

// Matches found in a document, in document order. `complete` is false when the search stopped
// at its match limit or its step budget before reaching the last line. `nextLine` is the first
// line not searched to its end (the last line searched plus one when complete), so a caller
// searching in slices continues there; `steps` is what the search spent (it may pass the budget
// by the work of one step).
struct SearchResult {
    std::vector<TextRange> matches;
    bool complete = true;
    std::size_t nextLine = 0;
    std::uint64_t steps = 0;
};

// The default match limit of findAll.
inline constexpr std::size_t kMaxMatches = 20000;
// The default number of steps one findAll or findNext call may take. A regex step is one VM
// instruction: a thread advanced over one code point, or a jump, split, save or assertion the VM
// walks to reach the threads of a position (so zero-width work is bounded too). Literal search
// counts one step per byte examined.
inline constexpr std::uint64_t kStepBudget = 20000000;

class SearchPattern;

// Every match of `p` on lines firstLine..lastLine (clamped to the document), line by line in
// order, without overlaps. Stops with `complete` false once `limit` matches are found and another
// one exists, or once `budget` steps are spent (a caller may search in slices of lines with a
// smaller budget). An invalid or empty pattern finds nothing.
SearchResult findAll(const TextDocument& doc, const SearchPattern& p, std::size_t firstLine = 0,
                     std::size_t lastLine = SIZE_MAX, std::size_t limit = kMaxMatches,
                     std::uint64_t budget = kStepBudget);

// Forward: the first match starting at or after `from`. Backward: the last match starting before
// `from` (within a line, matches are taken without overlaps from its start). With wrapAround the
// search continues from the other end of the document up to `from`. nullopt when nothing is
// found, the pattern is invalid or empty, or `budget` steps are spent.
std::optional<TextRange> findNext(const TextDocument& doc, const SearchPattern& p, TextPosition from,
                                  bool forward = true, bool wrapAround = true,
                                  std::uint64_t budget = kStepBudget);

// A compiled search pattern: a literal string, or a regular expression run by a Pike VM (linear in
// line length times program size, no backtracking, no recursion on the input).
//
// Regex syntax (one line; nothing matches a line break): literal code points; `.` (any code
// point); `[...]` and `[^...]` with ranges and the escapes below; `\d \D` (ASCII digits), `\w \W`
// (word class 1), `\s \S` (word class 0: spaces and tabs); `\b \B` (word boundary); `^ $` (line
// start and end); `( )` captures groups 1-9 (later groups do not capture); `(?: )`; `|`;
// `* + ? {n} {n,} {n,m}` and their lazy forms with a trailing `?`; escapes `\\ \t \xHH \u{H...}`
// and any escaped ASCII punctuation. Any other character after `\` is "Invalid escape". A `{`
// that does not start a counted repeat is a literal. Alternation is leftmost-first (as in Perl
// and JavaScript). Errors name the byte offset in the pattern, e.g. "Unbalanced parenthesis at 0".
//
// Repeats whose body can match nothing: an iteration of `*`, `+` or `{n,}` that matches nothing
// ends that loop (as in JavaScript), while the copies of a counted repeat and `?` accept an empty
// body (as in Perl). Quantifiers may be stacked and each applies to the one before: `a*+` means
// `(?:a*)+` (not possessive), `a{2}{3}` means `(?:a{2}){3}`.
//
// Limits: repeat counts at most kMaxRepeat ("Repeat count too large"); groups and repeats nested
// at most kMaxNesting deep ("Pattern nested too deeply"); at most kMaxProgram VM instructions with
// counted repeats expanded ("Pattern too complex").
//
// Empty matches are never results: find returns the leftmost non-empty match (at that start the
// highest-priority non-empty one), so `^`, `$` and `a*` alone find nothing.
class SearchPattern {
public:
    static constexpr std::size_t kMaxProgram = 4000, kMaxRepeat = 1000, kMaxNesting = 100;

    // Valid, empty, matches nothing.
    SearchPattern() = default;
    // Never throws (an invalid pattern sets error()).
    SearchPattern(std::string_view pattern, SearchOptions options);

    bool valid() const { return error_.empty(); }
    const std::string& error() const { return error_; }
    // An empty pattern is valid and finds nothing.
    bool empty() const { return pattern_.empty(); }
    const std::string& pattern() const { return pattern_; }
    SearchOptions options() const { return options_; }

    // The first non-empty match starting at or after byte `from` (rounded up to a code-point
    // boundary). The text before `from` is still seen by `^` and `\b`. `steps`, when given, is
    // increased by the steps taken. nullopt for an invalid or empty pattern.
    std::optional<LineMatch> find(std::string_view line, std::size_t from,
                                  std::uint64_t* steps = nullptr) const;

    // Regex: `$0`-`$9` and `$&` insert groups of `m` (a group that did not take part inserts
    // nothing), `$$` inserts a dollar, any other `$` is kept. Literal: `replacement` as is.
    std::string expand(std::string_view replacement, std::string_view line, const LineMatch& m) const;

    struct Compiled;

private:
    friend SearchResult findAll(const TextDocument&, const SearchPattern&, std::size_t, std::size_t,
                                std::size_t, std::uint64_t);
    friend std::optional<TextRange> findNext(const TextDocument&, const SearchPattern&, TextPosition,
                                             bool, bool, std::uint64_t);
    struct Scratch;
    enum class Scan { Found, NotFound, OutOfSteps };
    // Like find, but gives up (OutOfSteps) once `steps` passes `budget`.
    Scan scan(std::string_view line, std::size_t from, std::uint64_t& steps, std::uint64_t budget,
              Scratch& scratch, LineMatch& out) const;

    std::string pattern_;
    SearchOptions options_{};
    std::string error_;
    std::shared_ptr<const Compiled> compiled_;
};

} // namespace wb
