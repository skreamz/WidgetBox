#pragma once
// Unicode's rules for direction (UAX #9), line breaking (UAX #14) and characters (UAX #29), version
// 17.0.0. Every function takes any bytes: an invalid byte counts as one U+FFFD (see decodeUtf8). Offsets
// are in bytes and texts are shorter than 4 GiB.
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

#include "widgetbox/font.hpp"

namespace wb::detail {

/// Bytes [begin, end) of a paragraph at one level: odd levels read right to left, even ones left to
/// right.
struct BidiRun {
    std::uint32_t begin, end;
    std::uint8_t level;
    friend bool operator==(const BidiRun&, const BidiRun&) = default;
};

/// A paragraph's direction. `runs` are in logical order, cover all of its bytes, and neighbours
/// differ in level. `base` is 1 for a right-to-left paragraph, else 0.
struct BidiParagraph {
    std::uint8_t base = 0;
    std::vector<BidiRun> runs;
    bool obeyControls = true;  ///< as given to resolveBidi, for visualRuns
    friend bool operator==(const BidiParagraph&, const BidiParagraph&) = default;
};

/// Whether `text` holds a right-to-left letter, an Arabic number or a direction mark (isBidiControl).
/// Without any, and unless the direction is RightToLeft, every byte is at level 0 and nothing of
/// resolveBidi is needed. One pass, quick for the other scripts.
bool needsBidi(std::string_view text);

/// Unicode's twelve invisible direction marks: U+061C, 200E, 200F, 202A-202E, 2066-2069.
bool isBidiControl(char32_t cp);

/// The levels of one paragraph (rules P2 to I2). A paragraph separator inside it, such as U+2029, ends
/// embeddings and isolates; the text after it keeps the paragraph's direction. With `obeyControls`
/// off, the twelve marks are neutral characters that change nothing around them, as for a view
/// that shows them. An invisible character without a level of its own gets that of the character before
/// it. Time and memory are linear in the length.
BidiParagraph resolveBidi(std::string_view paragraph, TextDirection base, bool obeyControls = true);

/// Whether resolveBidi would make `paragraph` a right-to-left one (its base is 1). It stops at the first
/// letter that decides and allocates nothing.
bool readsRightToLeft(std::string_view paragraph, TextDirection base);

/// The same for a paragraph that comes in pieces: whether its first letter that decides reads right to left,
/// or nothing when `text` has none. `open` counts the isolates left open, whose letters do not count: 0 for
/// the first piece, and passed on to the next.
std::optional<bool> firstLetterRightToLeft(std::string_view text, std::size_t& open);

/// The runs of [begin, end) as one line, left to right: rule L1 (trailing blanks go to the
/// paragraph's end), then L2. `p` is resolveBidi's answer for `paragraph`. The time is linear in the
/// line's length plus the logarithm of the paragraph's runs. A range outside the paragraph is cut
/// to it, and an empty one gives no runs.
std::vector<BidiRun> visualRuns(const BidiParagraph& p, std::string_view paragraph, std::uint32_t begin,
                                std::uint32_t end);

/// What lineBreaks remembers of the line before a byte: a value to keep and compare, with fields for
/// lineBreaks alone. A fresh one stands at a line's start. Two equal states followed by the same text give the
/// same breaks, wherever they are in a line, when lineBreaks is given the same settings. For a run that a
/// WordBreaker splits, the state holds the bytes of the run so far as their number and a 32-bit hash.
struct LineBreakState {
    std::uint8_t base = 0;        ///< the class of the last character that is no mark or space, plus 1
    std::uint16_t wordBytes = 0;  ///< with a WordBreaker: bytes since the start of the run given to it
    std::uint32_t flags = 0;
    std::uint32_t wordHash = 0;
    friend bool operator==(const LineBreakState&, const LineBreakState&) = default;
};

/// How far lineBreaks reads: whether a line may start at byte `b` depends on the state and on the
/// bytes before `b + kLineBreakReach` only. Marks beyond that, piled on one character, are not
/// looked past.
inline constexpr std::size_t kLineBreakReach = 256;
/// The longest run given to a WordBreaker. Inside such a run the reach is this instead: a run is
/// read to its end, at most this many bytes from its start.
inline constexpr std::size_t kMaxWordBytes = 2048;

/// Appends each byte in (from, to] where a line may start, never text.size(). Mandatory breaks (after
/// U+2028, say) are among them. `text` is the whole line, `state` the one a call that ended at `from`
/// left behind, or a fresh one when `from` is 0; it is moved on to `to`. A line classified in
/// pieces, cut at any byte, so breaks as in one call.
///
/// Reads `text` past `to` where a rule looks ahead, up to `to + kLineBreakReach`, and with `words` up to
/// `to + kMaxWordBytes`; so after an edit, a piece is still right when its entry state and the bytes from
/// its start to that end are the same, provided it starts where a code point does both before and
/// after the edit (a piece that starts inside one skips the rest of it). With `words` it also reads back, at most kMaxWordBytes before
/// `from`, to the start of a run.
///
/// A break may fall inside a character (extended grapheme cluster): UAX #14 allows one between "a"
/// and the skin tone U+1F3FD, say. A caller that keeps characters whole must skip the breaks that are no
/// character's start.
///
/// Thai, Lao, Khmer, Burmese and their relatives break where `words` says. Without it (null or
/// empty) they may break between characters, but not before a vowel sign or a tone mark. A run over
/// kMaxWordBytes comes in parts, with no break between two parts. `words` may be called again
/// for a run that `from` or `to` cuts. When it throws, `state` and `out` are as before the call.
///
/// With `keepKoreanWords` the Korean letters break as Latin ones do (TextOptions::keepKoreanWords). The state
/// does not hold it: one left by a call with another value is of no use.
void lineBreaks(std::string_view text, std::size_t from, std::size_t to, LineBreakState& state,
                const WordBreaker* words, std::vector<std::uint32_t>& out, bool keepKoreanWords = false);

/// The end of the character (extended grapheme cluster) that starts at byte `from`, or text.size().
/// Reads no further than the code point after it. `from` is taken as a character's start.
std::size_t nextGrapheme(std::string_view text, std::size_t from);

/// Whether a character starts at byte `at`; both ends of `text` count, a byte inside a code point does not.
/// Reads back over the marks or flag letters before `at`, however many: to walk a text use
/// nextGrapheme, which is linear over all of it.
bool graphemeBoundary(std::string_view text, std::size_t at);

/// How a character shows by default: not an emoji, an emoji drawn as text unless U+FE0F follows
/// (digits, '#' and '*' are among these), or an emoji drawn as a picture.
enum class EmojiKind : std::uint8_t { None, Text, Emoji };
EmojiKind emojiKind(char32_t cp);

}  // namespace wb::detail
