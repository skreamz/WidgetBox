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

// Shapes text[begin, end) at `px` pixels per em. The range is split into script runs
// (hb_unicode_script; Common, Inherited and Unknown join the preceding run, or the following one
// at the start). Runs come out in logical order, each in visual order. Glyphs a face maps to
// .notdef are reshaped with the next face in `chain`; a range that no face covers keeps the
// primary's .notdef. An invalid UTF-8 byte is one U+FFFD (the same as wb::detail::decodeUtf8).
std::vector<ShapedGlyphPx> shapeParagraph(std::span<Face* const> chain, std::string_view text, std::size_t begin,
                                          std::size_t end, float px);

}  // namespace wb::text::detail
