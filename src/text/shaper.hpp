#pragma once
// Private: script itemization and fallback-chain shaping of one paragraph.
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

#include "face.hpp"

namespace wb::text::detail {

// In px. `chainIndex` indexes the chain passed to shapeParagraph. `dy` is y-down (HarfBuzz's
// y_offset negated). `cluster` is a byte offset into the whole `text`.
struct ShapedGlyphPx {
    int chainIndex;
    std::uint32_t glyph, cluster;
    float advance, dx, dy;
};

// Shapes text[begin, end) at `px` pixels per em.
// - Itemization: the range is split into script runs (hb_unicode_script). Common and Unknown
//   code points join the preceding run (or the following one at the start), except between an
//   RTL run and a following non-RTL run, where they join the following run. Combining marks
//   (Inherited, or general category M of any script) stay with what precedes them.
// - Order: runs come out in logical order, each in visual order. There is no UAX #9, so e.g.
//   digits inside an RTL run are reversed with it ("ש 12" shows "21").
// - Fallback is per cluster (a base plus its marks): a cluster that the primary maps to any
//   .notdef is reshaped, together with adjacent such clusters, by the next face; clusters that
//   face covers keep its glyphs and the rest go further down the chain. A cluster no face
//   covers is shaped by the primary, so it shows the primary's .notdef. Each cluster comes
//   from exactly one face and no glyph is emitted twice.
// - An invalid UTF-8 byte is one U+FFFD (the same as wb::detail::decodeUtf8).
std::vector<ShapedGlyphPx> shapeParagraph(std::span<Face* const> chain, std::string_view text, std::size_t begin,
                                          std::size_t end, float px);

}  // namespace wb::text::detail
