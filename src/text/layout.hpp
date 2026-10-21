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
// each line's glyphs keep shaped order. `elide` applies only when !wrap and maxWidthPx is finite:
// an over-wide line keeps a prefix of clusters plus "…", which is appended after the kept glyphs
// (so in an RTL line it sits at the visual end, not the logical end). NaN or +inf maxWidthPx is
// unbounded. With wrap, maxWidthPx <= 0 gives one cluster per line. A line's width excludes its
// trailing spaces. `chain` must be non-empty; otherwise the result is empty with lineCount 0.
TextLayoutPx layoutText(std::span<Face* const> chain, std::string_view utf8, float px, float maxWidthPx, bool wrap,
                        bool elide);

}  // namespace wb::text::detail
