#pragma once
// Private: script itemization and fallback-chain shaping of one paragraph.
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

#include "face.hpp"
#include "widgetbox/detail/unicode_text.hpp"

namespace wb::text::detail {

// In px. `chainIndex` indexes the chain passed to shapeParagraph. `dy` is y-down (HarfBuzz's
// y_offset negated). `cluster` is a byte offset into the whole `text`.
struct ShapedGlyphPx {
    int chainIndex;
    std::uint32_t glyph, cluster;
    float advance, dx, dy;
    bool rtl = false;  // the glyph's cluster reads right to left
};

// How a paragraph's order is found: TextOptions::direction and TextOptions::singleRun.
struct ReadingOrder {
    TextDirection direction = TextDirection::Auto;
    bool singleRun = false;
};

struct ShapedParagraph {
    std::vector<ShapedGlyphPx> glyphs;  // the paragraph as one line, left to right
    bool rtl = false;                   // the paragraph reads right to left
    // For lineOrder, with offsets from the paragraph's begin. No runs: all of it reads left to right,
    // so the glyphs of any part of it stand in the order of `glyphs`, and `clusters` is empty.
    wb::detail::BidiParagraph levels;
    struct Cluster {
        std::uint32_t byte, firstGlyph, glyphCount;
    };
    std::vector<Cluster> clusters;  // logical order
};

// Shapes text[begin, end) at `px` pixels per em, as one line.
// - Itemization: the range is split into the runs of one level that UAX #9 gives (resolveBidi, or
//   all of it in one direction for `singleRun`), and those into script runs (hb_unicode_script).
//   Common and Unknown code points join the preceding script run (or the following one at the
//   start). Combining marks (Inherited, or general category M of any script) stay with what
//   precedes them. A run's direction is its level's, never its script's.
// - Order: glyphs come out left to right as the line shows them, trailing blanks at the paragraph's
//   end. A part of the paragraph on a line of its own is ordered by lineOrder.
// - Which face: a character that wants to be an emoji in colour (see wantsColor) comes from the first face
//   that has it as one picture. If none has, a joined sequence is shown in parts, each from the first face
//   with a picture for it, all in one cluster. Everything else, and an emoji that no face has in colour,
//   is plain text: it tries the faces that are not emoji fonts first, then the emoji fonts, both in
//   chain order, and neighbours of one face are shaped together. `The primary` below is the first in
//   that order (primaryFace).
// - Fallback is per cluster (a base plus its marks): a cluster that the primary maps to any
//   .notdef is reshaped, together with adjacent such clusters, by the next face; clusters that
//   face covers keep its glyphs and the rest go further down the chain. A cluster that no face
//   covers whole goes to the first face that covers its base (a mark that face lacks shows as
//   that face's .notdef); if no face covers the base, the primary's .notdef shows. Each cluster
//   comes from exactly one face and no glyph is emitted twice. In a font with colour glyphs, one
//   whose picture cannot be made counts as .notdef, and so does a visible character without any ink.
// - An invalid UTF-8 byte is one U+FFFD (the same as wb::detail::decodeUtf8).
// - Control characters (Cc) never show .notdef: each is a space glyph with no quad. A tab
//   advances to the next multiple of tabStepPx strictly greater than its pen x, with the pen
//   measured in logical (byte) order from `begin`. As a tab always stands in the paragraph's own
//   direction, that is its distance from the edge the line starts at. Any other control has a zero advance. Callers
//   that wrap re-measure tabs from each line's start (see layout.hpp).
ShapedParagraph shapeParagraph(std::span<Face* const> chain, std::string_view text, std::size_t begin,
                               std::size_t end, float px, ReadingOrder order = {});

// The index in `chain`, which is not empty, of the face that gives a line its metrics: the first that is not
// an emoji font, or the first when all are.
std::size_t primaryFace(std::span<Face* const> chain);

// Whether `character`, an extended grapheme cluster, is to be shown in colour: an emoji by default without
// U+FE0E after it, one with U+FE0F, one with a skin tone, a flag, a keycap, or emoji joined by U+200D. A
// digit, '#' or '*' never is but in a keycap.
bool wantsColor(std::string_view character);

// Sets `out` to the indices in p.glyphs of the clusters that start in [from, to) (offsets from the
// paragraph's begin), in the order one line of them has from left to right. `paragraph` is the text
// `p` was shaped from. Only for a `p` with levels.
void lineOrder(const ShapedParagraph& p, std::string_view paragraph, std::size_t from, std::size_t to,
               std::vector<std::size_t>& out);

// Letter spacing moves the pen but not the tab stops: gives every tab of `p`, all of `text` shaped as
// one line, the advance that ends it at its stop with `spacing` px after each cluster with width before it.
// shapeParagraph measures tabs without any. `step` is tabStepPx.
void spaceTabs(ShapedParagraph& p, std::string_view text, float spacing, float step);

// Whether letter spacing goes between two clusters that stand side by side: after each cluster in
// reading order but a tab, which ends at its stop. A tab stands in the paragraph's direction. A cluster
// without a width of its own (a direction mark, say) has no part in it: the ones around it count.
inline bool spacedApart(bool leftIsTab, bool rightIsTab, bool rtlParagraph) {
    return rtlParagraph ? !rightIsTab : !leftIsTab;
}

// Each glyph's pen x with `spacing` px between the clusters of `p`, all of `text` shaped as one line.
// A cluster without width stands before the spacing.
std::vector<float> spacedPens(const ShapedParagraph& p, std::string_view text, float spacing);

// The tab stop interval at `px`: four times the space advance of the first face in `chain` that
// has a space glyph, an emoji font only if no other has one, or 0 if none has one.
float tabStepPx(std::span<Face* const> chain, float px);

}  // namespace wb::text::detail
