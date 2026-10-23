#pragma once
// Private: paragraph layout (newlines, wrapping, eliding) over shaped HarfBuzz clusters.
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

#include "face.hpp"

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

struct TextLayoutPx {
    std::vector<PlacedGlyph> glyphs;
    float width = 0;
    int lineCount = 0;
    bool elided = false;
    LineMetricsPx metrics{};
};

// Lays out `utf8` at `px` pixels per em. Paragraphs split at '\n'. Clusters (glyphs sharing a
// cluster value) are the break unit, taken in logical (byte) order, so RTL runs wrap correctly;
// each line's glyphs keep shaped order. A line's trailing space clusters are not emitted (they
// are invisible and would shift RTL text), and its width excludes them. `elide` applies only when
// !wrap and maxWidthPx is finite: an over-wide line keeps a prefix of clusters plus "…" at the
// LOGICAL end. If the last kept cluster is in an RTL run, the "…" goes at that run's visual left
// edge and the glyphs from there to the right shift by its width (all-RTL line: "…" at x = 0).
// A tab advances to the next tab stop (tabStepPx) after its pen x, measured from the start of
// its line in logical order, so a tab on a wrapped line aligns from that line's start.
// NaN or +inf maxWidthPx is unbounded. With wrap, maxWidthPx <= 0 gives one cluster per line. `chain` must be non-empty; otherwise the result is empty with lineCount 0.
TextLayoutPx layoutText(std::span<Face* const> chain, std::string_view utf8, float px, float maxWidthPx, bool wrap,
                        bool elide);

}  // namespace wb::text::detail
