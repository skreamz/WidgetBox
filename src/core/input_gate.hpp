#pragma once
// The edit gate TextField and TextEdit run every user edit through before it lands (not
// installed): the character filter, then the max length, then the validator.
#include <cstddef>
#include <functional>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace wb::detail {

// A field's input rules, as references to its own. All unset: every edit passes untouched.
struct InputRules {
    std::size_t maxLength;  // in clusters; 0: no limit
    const std::function<bool(char32_t)>& filter;
    const std::function<bool(std::string_view)>& validator;
    bool active() const { return maxLength > 0 || filter || validator; }
};

// One replacement of the bytes [start, end) of a span with `text`.
struct GateEdit {
    std::size_t start = 0, end = 0;
    std::string text;
};

// A max length in clusters (0: no limit) as AccessInfo::maxLength has it.
constexpr int accessMaxLength(std::size_t clusters) {
    constexpr int most = std::numeric_limits<int>::max();
    if (clusters == 0) return -1;
    return clusters < static_cast<std::size_t>(most) ? static_cast<int>(clusters) : most;
}

enum class GateResult { Accepted, Trimmed, Refused };

// The span with `edits` (sorted by start, not overlapping) applied.
std::string applyGateEdits(std::string_view span, const std::vector<GateEdit>& edits);

// Runs `edits` of `span` through `rules`:
// - An edit set that inserts nothing (a deletion) is Accepted untouched: deletions are never
//   refused.
// - The filter drops the code points it fails from each inserted text (Trimmed). An edit whose
//   non-empty text loses every code point refuses the whole set (it would only delete).
// - With a max length, `stops(s)` gives the caret stops (byte offsets, ascending, 0 and s.size()
//   included) of a span text s, whose clusters number stops.size() - 1, and `outside` is the count
//   of the clusters outside the span. Over the limit, a single edit's text is cut at the last
//   cluster boundary that fits (Trimmed), and refused when no cluster fits; several edits are
//   refused as a whole (an edit at several carets is atomic).
// - The validator sees `whole(candidate span)`, the whole text the edits would make; false
//   refuses.
// Trimming changes the texts in `edits`; Refused leaves them unspecified.
// `structured` (an edit that rearranges or re-inserts text, with result selections of its own: a
// plug-in's applyEdits, a formatter, a completion) is atomic: never filtered and never trimmed.
// It is refused when the result has more clusters than the max length and more than before the
// edit (one that does not grow the text always passes the max length), or when the validator
// refuses the result.
GateResult gateEdits(const InputRules& rules, std::string_view span, std::vector<GateEdit>& edits,
                     const std::function<std::vector<std::size_t>(std::string_view)>& stops, std::size_t outside,
                     const std::function<std::string(std::string)>& whole, bool structured = false);

}  // namespace wb::detail
