#pragma once
// Private: paragraph layout (newlines, wrapping, eliding) over shaped HarfBuzz clusters.
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

#include "face.hpp"
#include "shaper.hpp"
#include "widgetbox/font.hpp"

namespace wb::text::detail {

// `x` is the pen x plus dx in px (possibly fractional). `baseline` is the whole-px y of the
// line's baseline from the text top. `dy` is y-down.
struct PlacedGlyph {
    int chainIndex;
    std::uint32_t glyph, cluster;
    float x;
    int baseline;
    float dy;
};

// One line: its width, and the index after its last glyph.
struct LinePx {
    float width;
    std::size_t glyphEnd;
    bool rtl;  // its paragraph reads right to left
};

struct TextLayoutPx {
    std::vector<PlacedGlyph> glyphs;
    std::vector<LinePx> lines;  // lineCount of them
    float width = 0;
    int lineCount = 0;
    bool elided = false;
    LineMetricsPx metrics{};
    int linePitch = 0;  // whole px from one line's top to the next's: metrics.lineHeight unless scaled
};

// The TextOptions extras, in px. `spacingPx` goes after each cluster that has a width of its own but the
// last such one on a line (a tab still advances to its stop; NaN or an infinity is 0). `lineMult` > 0
// scales the line pitch, rounded to whole px (at least 1), with the difference from the font's line
// height split above and below each line (the extra above rounded down). `maxLines` > 0 stops after that many lines.
// `order` is how each paragraph finds its direction. `words`, or null, finds where lines may break in
// Thai and the like. `keepKoreanWords` is TextOptions::keepKoreanWords.
struct LayoutExtras {
    float spacingPx = 0;
    float lineMult = 0;
    int maxLines = 0;
    ReadingOrder order{};
    const WordBreaker* words = nullptr;
    bool keepKoreanWords = false;
};

// Lays out `utf8` at `px` pixels per em. Paragraphs split at '\n'. Clusters (glyphs sharing a
// cluster value) are the break unit, taken in logical (byte) order, and lines break between them by UAX
// #14 (wb::detail::breakLines); each line is then ordered on its own (lineOrder), its glyphs listed
// from left to right. A line's trailing blanks (wb::detail::isBlank) are not emitted (they are
// invisible and would shift a right-to-left line), and its width excludes them; with order.singleRun a
// right-to-left line keeps both. `elide` applies only when !wrap and maxWidthPx is finite: an over-wide
// line keeps a prefix of clusters plus "…" at the LOGICAL end in the paragraph's direction: right of
// the line, or left of it (at x = 0) in a right-to-left paragraph. A tab advances to the next tab stop
// (tabStepPx) after its pen x, measured from the start of its line in logical order, so a tab on a
// wrapped line aligns from that line's start. NaN or +inf maxWidthPx is unbounded. With wrap,
// maxWidthPx <= 0 gives one unbreakable piece per line, so the text is as wide as its widest piece.
// `chain` must be non-empty; otherwise the result is empty with lineCount 0. With extras.maxLines, the
// last line shown ends in "…" when lines were dropped after it (kept clusters chosen as for elide, so
// it fits maxWidthPx), and without wrap it is elided as elide does when it overflows.
TextLayoutPx layoutText(std::span<Face* const> chain, std::string_view utf8, float px, float maxWidthPx, bool wrap,
                        bool elide, const LayoutExtras& extras = {});

}  // namespace wb::text::detail
