#pragma once
// Line-layout helpers shared by MonoTestFont and the HarfBuzz text system.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

#include "widgetbox/detail/unicode_text.hpp"
#include "widgetbox/font.hpp"

namespace wb::detail {

/// Decodes the code point at `i` and advances `i` by at least 1. An invalid, overlong,
/// surrogate or truncated sequence yields U+FFFD and consumes exactly 1 byte.
/// If `i >= s.size()` it returns U+FFFD and still advances `i` by 1 (never reads `s`).
char32_t decodeUtf8(std::string_view s, std::size_t& i);

/// True for a control character (general category Cc: U+0000-U+001F and U+007F-U+009F).
/// Text renders a tab as a blank that advances to the next tab stop (see tabAdvance) and every
/// other control as nothing.
constexpr bool isControl(char32_t cp) { return cp < 0x20 || (cp >= 0x7F && cp <= 0x9F); }

/// Whether GlyphRun::lines says which of the `count` lines of `run` each glyph is in. Not when its provider
/// leaves them empty, added or dropped glyphs without them, or gives ends that go back.
inline bool tellsLines(const GlyphRun& run, std::size_t count) {
    return count > 0 && run.lines.size() == count && run.lines.back().glyphEnd == run.dst.size() &&
           std::ranges::is_sorted(run.lines, {}, &RichLine::glyphEnd);
}

struct ByteRange { std::size_t begin, end; };

/// Splits at '\n' (a preceding '\r' is excluded). Always returns at least one range.
std::vector<ByteRange> splitParagraphs(std::string_view s);

/// The levels of one paragraph as TextOptions::direction and TextOptions::singleRun ask for them. No
/// runs when all of it reads left to right (or it is empty): nothing has to be ordered then, and
/// nothing was allocated.
BidiParagraph readingOrder(std::string_view paragraph, TextDirection direction, bool singleRun);

/// The advance that takes a tab at pen x `pen` to the next multiple of `step` strictly greater
/// than `pen` (both measured from the line start). 0 when `step` is not a positive finite number.
float tabAdvance(float pen, float step);

/// Whether a cluster shows nothing but room: a space or a tab, and more of them or invisible characters
/// after it. A space that carries an accent or a skin tone is no blank.
bool isBlank(std::string_view cluster);

/// One shaped cluster in logical order. `space` is set for a blank (isBlank), `tab` for U+0009.
/// markBreaks sets the last two, from the whole text, and elideKeep `joined` of the line it cuts.
struct Cluster {
    std::uint32_t byte;
    float advance;
    bool space;
    bool tab = false;
    bool breakBefore = false;  ///< a line may start here (UAX #14)
    bool joined = false;       ///< it continues the character before it, so no line ever starts here
};

/// Tells which bytes of a text start a character, asked for in ascending order. All the answers
/// together take time linear in the text.
class CharacterStarts {
public:
    /// `from` starts a character.
    explicit CharacterStarts(std::string_view text, std::size_t from = 0) : text_(text), start_(from) {}
    /// The end of the text counts as a start.
    bool at(std::size_t byte);

private:
    std::string_view text_;
    std::size_t start_;
};

/// Sets breakBefore and joined of `c`, the clusters of `paragraph`, whose first byte is `begin` in their
/// numbering. A break inside a cluster (a ligature) or inside a character is left out. What `words`
/// throws leaves `c` as it was. `keepKoreanWords` is TextOptions::keepKoreanWords.
void markBreaks(std::span<Cluster> c, std::string_view paragraph, std::uint32_t begin, const WordBreaker* words,
                bool keepKoreanWords = false);

/// Sets the advance of every tab cluster in `line` from its pen x, measured from line[0].
/// Does nothing when `tabStep` is not a positive finite number.
void setTabAdvances(std::span<Cluster> line, float tabStep);

/// Cluster index range [first, last); `width` excludes trailing spaces.
struct Line { std::size_t first, last; float width; };

/// True when `w` fits `maxWidth` up to a small relative tolerance (1e-3 * max(1, maxWidth)), so
/// text laid out at its own measured width still fits after a layout/physical px round trip.
/// False for a NaN `maxWidth`.
bool fitsWidth(float w, float maxWidth);

/// Greedy line breaking (fits are tested with fitsWidth). Always returns at least one line ({0,0,0} for empty input).
/// A line ends before the last cluster that has breakBefore and after which it would be too wide; a
/// piece too wide for a line of its own is cut before any cluster that is not joined. Blanks at a
/// line's end hang over its edge.
/// NaN/+inf maxWidth or !wrap gives one line; maxWidth <= 0 gives one line per unbreakable piece, never
/// cutting one, so the widest line is the widest piece. Blanks there stay with the piece before them, and
/// the line's leading ones with the first.
/// With a positive `tabStep`, a tab cluster's advance is not read: it is tabAdvance(pen, tabStep)
/// with the pen measured from the start of the line being built. Call setTabAdvances on each
/// returned line before using its clusters' advances.
std::vector<Line> breakLines(std::span<const Cluster> c, float maxWidth, bool wrap, float tabStep = 0);

/// breakLines for clusters that markBreaks has not seen: marks them first, but only when they do not
/// all fit on one line. The arguments are those of the two.
std::vector<Line> breakLines(std::span<Cluster> c, std::string_view paragraph, std::uint32_t begin,
                             const WordBreaker* words, float maxWidth, bool wrap, float tabStep = 0,
                             bool keepKoreanWords = false);

/// How far right the quads that shapeFor gives for `text`, one line, must be moved to stand under
/// `stops`, its caretStopsFor with the same `opts`. At the end of a right-to-left line the stops give
/// blanks room at its left edge, while the quads start at the visible text: this is the x of the
/// first of those blanks' stops, and the letter spacing between it and the text. 0 when the line does
/// not end in blanks at its left edge, for a TextOptions::singleRun, and for a provider that leaves
/// CaretStop::rtl out. A blank is what layout takes for one (isBlank). For a provider without
/// letter spacing (MonoTestFont), leave it out of `opts`.
float trailingBlankRoom(std::string_view text, std::span<const CaretStop> stops, const TextOptions& opts);

/// Number of leading clusters to keep so that the kept text plus an ellipsis fits
/// maxWidth (tested with fitsWidth), never cutting before a cluster that is joined; trailing spaces are
/// removed. Returns 0 if nothing fits. NaN or +inf maxWidth is unbounded: everything is kept (trailing
/// spaces trimmed).
std::size_t elideKeep(std::span<const Cluster> line, float maxWidth, float ellipsisWidth);

/// elideKeep for a line of `paragraph`, whose first byte is `begin` in the clusters' numbering: sets
/// joined first, which markBreaks does only for text that wraps. The line starts a character.
std::size_t elideKeep(std::span<Cluster> line, std::string_view paragraph, std::uint32_t begin, float maxWidth,
                      float ellipsisWidth);

} // namespace wb::detail
