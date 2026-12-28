#pragma once
// Rich text line layout shared by FontProvider::shapeRunsFor's default and FontSystem's override
// (internal). Both give the engine caret stops in layout units, so they break lines the same way;
// they differ only in where the glyph quads come from.
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include "widgetbox/font.hpp"

namespace wb::detail {

/// What a segment of rich text holds: a run's text between line breaks (no '\n') or, in a paragraph
/// with right-to-left text, a part of it that reads one way and holds no tab.
struct RichPiece {
    std::string_view text;    ///< the segment's own text
    std::string_view around;  ///< the text it stands in, runs laid end to end (`text` alone without bidi)
    std::uint32_t at = 0;     ///< where `text` starts in `around`: Arabic letters join over its edges
    bool rtl = false;         ///< it reads right to left, all of it (TextOptions::singleRun)
};

/// Where a backend's glyphs come from. Segments are numbered in text order; the engine asks for each
/// one's stops once, before any emit. A tab in a paragraph with right-to-left text is a segment that no
/// backend sees.
class RichShaper {
public:
    virtual ~RichShaper() = default;
    /// The run's font metrics, in layout units.
    virtual FontMetrics metrics(const TextRun& run) = 0;
    /// Caret stops of the piece (bytes relative to its text, x in layout units), letter spacing
    /// `spacing` between clusters with width, as FontProvider::caretStopsFor gives them for a single run, but
    /// only those at cluster boundaries (clusterStops): the units lines break between and an
    /// ellipsis cuts at. Every `before` is set and equals `x`, and all have the same `rtl`: the way the
    /// clusters follow each other, which is the piece's unless the provider places it otherwise.
    virtual std::vector<CaretStop> stops(std::size_t segment, const TextRun& run, const RichPiece& piece,
                                         float spacing) = 0;
    /// The letter spacing that stops() really puts between clusters when asked for `asked`: 0 for a
    /// provider that ignores it. `run` is one of the paragraph's: its font is the one to ask in.
    virtual float spacingFor(float asked, const TextRun& run) = 0;
    /// The distance between tab stops in the run's font, in layout units.
    virtual float tabStep(const TextRun& run) = 0;
    /// Appends to `out` (dst, uv, pages, clusters) the glyphs of `segment` whose cluster is in
    /// [from, to): each moved right by `dx` from where it sits in the segment laid out alone,
    /// with its baseline at `baseline` (layout units from the text top), and its cluster plus
    /// `clusterBase`.
    virtual void emit(std::size_t segment, const TextRun& run, const RichPiece& piece, std::uint32_t from,
                      std::uint32_t to, float dx, float baseline, std::uint32_t clusterBase, GlyphRun& out) = 0;
    /// The width of an ellipsis in the run's font, in layout units (the last of its caret stops).
    virtual float ellipsisWidth(const TextRun& run) = 0;
    /// Appends the ellipsis in the run's font with its pen at `x` and its baseline at `baseline`,
    /// every glyph with cluster `cluster`.
    virtual void emitEllipsis(const TextRun& run, float x, float baseline, std::uint32_t cluster, GlyphRun& out) = 0;
};

/// The stops of `stops` that may end a line or an elided prefix: the first and the last, each one
/// where a glyph's cluster starts (`clusterStarts`, in any order), and each one next to a blank or
/// control character (which may have no glyph quad). The stops inside a ligature are left out.
std::vector<CaretStop> clusterStops(std::string_view text, const std::vector<CaretStop>& stops,
                                    std::span<const std::uint32_t> clusterStarts);

/// Which of `count` glyphs that read one way have their cluster in [from, to): the indices [first, last),
/// found without looking at them all. `clusterOf(i)` never falls from one glyph to the next, or with `rtl`
/// never rises.
template <class ClusterOf>
std::pair<std::size_t, std::size_t> glyphsIn(std::uint32_t from, std::uint32_t to, std::size_t count, bool rtl,
                                             ClusterOf&& clusterOf) {
    // The first glyph past `byte`, the way they read.
    const auto past = [&](std::uint32_t byte) {
        std::size_t lo = 0, hi = count;
        while (lo < hi) {
            const std::size_t mid = lo + (hi - lo) / 2;
            if ((clusterOf(mid) < byte) != rtl) lo = mid + 1;
            else hi = mid;
        }
        return lo;
    };
    return rtl ? std::pair{past(to), past(from)} : std::pair{past(from), past(to)};
}

/// The layout FontProvider::shapeRunsFor documents. An unusable scale gives an empty run. `words` is the
/// provider's word breaker, or null.
GlyphRun layoutRuns(std::span<const TextRun> runs, float scale, const TextOptions& opts, RichShaper& shaper,
                    const WordBreaker* words);

}  // namespace wb::detail
