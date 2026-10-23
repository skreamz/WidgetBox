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
    bool rtl = false;  // the glyph's run is shaped right-to-left
};

// Shapes text[begin, end) at `px` pixels per em.
// - Itemization: the range is split into script runs (hb_unicode_script). Common and Unknown
//   code points join the preceding run (or the following one at the start), except between an
//   RTL run and a following non-RTL run, where they join the following run. Combining marks
//   (Inherited, or general category M of any script) stay with what precedes them. Each run's
//   script and direction are set from its strong characters (Common/LTR if it has none), never
//   guessed, so a leading RTL mark cannot reverse an LTR run.
// - Order: runs come out in logical order, each in visual order. There is no UAX #9, so e.g.
//   digits inside an RTL run are reversed with it ("ש 12" shows "21"), and a trailing neutral
//   after an RTL run at the end of the range stays in that run ("a ש." puts "." left of "ש").
// - Fallback is per cluster (a base plus its marks): a cluster that the primary maps to any
//   .notdef is reshaped, together with adjacent such clusters, by the next face; clusters that
//   face covers keep its glyphs and the rest go further down the chain. A cluster that no face
//   covers whole goes to the first face that covers its base (a mark that face lacks shows as
//   that face's .notdef); if no face covers the base, the primary's .notdef shows. Each cluster
//   comes from exactly one face and no glyph is emitted twice.
// - An invalid UTF-8 byte is one U+FFFD (the same as wb::detail::decodeUtf8).
// - Control characters (Cc) never show .notdef: each is a space glyph with no quad. A tab
//   advances to the next multiple of tabStepPx strictly greater than its pen x, with the pen
//   measured in logical (byte) order from `begin`; any other control has a zero advance. Callers
//   that wrap re-measure tabs from each line's start (see layout.hpp).
std::vector<ShapedGlyphPx> shapeParagraph(std::span<Face* const> chain, std::string_view text, std::size_t begin,
                                          std::size_t end, float px);

// The tab stop interval at `px`: four times the space advance of the first face in `chain` that
// has a space glyph, or 0 if none has one.
float tabStepPx(std::span<Face* const> chain, float px);

}  // namespace wb::text::detail
