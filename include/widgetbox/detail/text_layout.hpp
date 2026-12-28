#pragma once
// Line-layout helpers shared by MonoTestFont and the HarfBuzz text system.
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

/// One shaped cluster in logical order. `space` is set for U+0020 and U+0009, `tab` for U+0009.
struct Cluster { std::uint32_t byte; float advance; bool space; bool tab = false; };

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
/// NaN/+inf maxWidth or !wrap gives one line; maxWidth <= 0 gives one line per word (a line ends
/// after each run of spaces, never inside a word), so the widest line is the widest word.
/// With a positive `tabStep`, a tab cluster's advance is not read: it is tabAdvance(pen, tabStep)
/// with the pen measured from the start of the line being built. Call setTabAdvances on each
/// returned line before using its clusters' advances.
std::vector<Line> breakLines(std::span<const Cluster> c, float maxWidth, bool wrap, float tabStep = 0);

/// How far right the quads that shapeFor gives for `text`, one line, must be moved to stand under
/// `stops`, its caretStopsFor with the same `opts`. At the end of a right-to-left line the stops give
/// blanks room at its left edge, while the quads start at the visible text: this is the x of the
/// first of those blanks' stops, and the letter spacing between it and the text. 0 when the line does
/// not end in blanks at its left edge, for a TextOptions::singleRun, and for a provider that leaves
/// CaretStop::rtl out. A blank is what layout takes for one (Cluster::space). For a provider without
/// letter spacing (MonoTestFont), leave it out of `opts`.
float trailingBlankRoom(std::string_view text, std::span<const CaretStop> stops, const TextOptions& opts);

/// Number of leading clusters to keep so that the kept text plus an ellipsis fits
/// maxWidth (tested with fitsWidth); trailing spaces are removed. Returns 0 if nothing fits. NaN or +inf maxWidth is
/// unbounded: everything is kept (trailing spaces trimmed).
std::size_t elideKeep(std::span<const Cluster> line, float maxWidth, float ellipsisWidth);

} // namespace wb::detail
