#include "layout.hpp"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <span>

#include "shaper.hpp"
#include "widgetbox/detail/text_layout.hpp"

namespace wb::text::detail {
namespace {

bool unbounded(float w) { return std::isnan(w) || w == HUGE_VALF; }

struct Paragraph {
    std::vector<ShapedGlyphPx> glyphs;      // shaped order
    std::vector<wb::detail::Cluster> cs;    // logical order
    std::vector<std::size_t> clusterOfGlyph;  // glyph index -> index into cs
    std::vector<float> shapedAdvance;       // per cluster, as shaped (tabs paragraph-relative)
};

// `spacing` is added to every cluster's advance but a tab's (whose advance is its tab stop's).
Paragraph shapeClusters(std::span<Face* const> chain, std::string_view text, wb::detail::ByteRange r, float px,
                        float spacing) {
    Paragraph p;
    p.glyphs = shapeParagraph(chain, text, r.begin, r.end, px);
    // A cluster's glyphs are contiguous; distinct cluster values in byte order are logical order.
    std::vector<std::uint32_t> bytes;
    for (const auto& g : p.glyphs) bytes.push_back(g.cluster);
    std::sort(bytes.begin(), bytes.end());
    bytes.erase(std::unique(bytes.begin(), bytes.end()), bytes.end());
    p.cs.reserve(bytes.size());
    for (auto b : bytes) {
        const char c = b < text.size() ? text[b] : '\0';
        p.cs.push_back({b, 0.0f, c == ' ' || c == '\t', c == '\t'});
    }
    p.clusterOfGlyph.reserve(p.glyphs.size());
    for (const auto& g : p.glyphs) {
        const auto idx = static_cast<std::size_t>(std::lower_bound(bytes.begin(), bytes.end(), g.cluster) - bytes.begin());
        p.clusterOfGlyph.push_back(idx);
        p.cs[idx].advance += g.advance;
    }
    p.shapedAdvance.reserve(p.cs.size());
    for (const auto& c : p.cs) p.shapedAdvance.push_back(c.advance);
    if (spacing != 0)
        for (auto& c : p.cs)
            if (!c.tab) c.advance += spacing;
    return p;
}

}  // namespace

TextLayoutPx layoutText(std::span<Face* const> chain, std::string_view utf8, float px, float maxWidthPx, bool wrap,
                        bool elide, const LayoutExtras& extras) {
    TextLayoutPx out;
    if (chain.empty()) return out;
    out.metrics = lineMetrics(*chain.front(), px);
    const bool doElide = elide && !wrap && !unbounded(maxWidthPx);
    const int maxLines = std::max(extras.maxLines, 0);
    const float spacing = std::isfinite(extras.spacingPx) ? extras.spacingPx : 0.0f;
    // The line pitch, and the room above each line's ascent (half the difference, rounded down).
    const int fontLine = out.metrics.lineHeight;
    int pitch = fontLine;
    if (extras.lineMult > 0 && std::isfinite(extras.lineMult))
        pitch = static_cast<int>(
            std::lround(std::clamp(static_cast<float>(fontLine) * extras.lineMult, 1.0f, 1048576.0f)));
    const int lead = static_cast<int>(std::floor(static_cast<float>(pitch - fontLine) / 2.0f));
    out.linePitch = pitch;
    // Every cluster's advance carries the spacing after it, so a line that fits maxWidthPx without
    // the spacing after its last cluster fits maxWidthPx + spacing with it.
    // A negative spacing larger than the width would leave nothing to break at (a width <= 0 means
    // one cluster per line): a sliver keeps zero-width clusters together instead.
    float breakWidth = spacing != 0 && maxWidthPx > 0 && !unbounded(maxWidthPx) ? maxWidthPx + spacing : maxWidthPx;
    if (maxWidthPx > 0 && !(breakWidth > 0)) breakWidth = 1.0f / 1024;

    std::vector<ShapedGlyphPx> ellipsis;
    float ellipsisWidth = 0;
    if (doElide || maxLines > 0) {
        static constexpr std::string_view kEllipsis = "\xE2\x80\xA6";
        ellipsis = shapeParagraph(chain, kEllipsis, 0, kEllipsis.size(), px);
        for (const auto& g : ellipsis) ellipsisWidth += g.advance;
    }

    const float tabStep = tabStepPx(chain, px);
    const auto paragraphs = wb::detail::splitParagraphs(utf8);
    for (std::size_t pi = 0; pi < paragraphs.size(); ++pi) {
        if (maxLines > 0 && out.lineCount >= maxLines) break;
        const auto para = paragraphs[pi];
        Paragraph p = shapeClusters(chain, utf8, para, px, spacing);
        // Wrapping counts no cluster as narrower than nothing (a negative spacing can make one so).
        std::vector<wb::detail::Cluster> breakCs;
        if (spacing < 0) {
            breakCs = p.cs;
            for (auto& c : breakCs) c.advance = std::max(c.advance, 0.0f);
        }
        const auto lines = wb::detail::breakLines(spacing < 0 ? breakCs : p.cs, breakWidth, wrap, tabStep);
        // Bucket glyph indices by line in one pass (shaped order kept within each line).
        std::vector<std::size_t> lineOfCluster(p.cs.size(), 0);
        for (std::size_t l = 0; l < lines.size(); ++l)
            for (std::size_t c = lines[l].first; c < lines[l].last; ++c) lineOfCluster[c] = l;
        std::vector<std::vector<std::size_t>> lineGlyphs(lines.size());
        for (std::size_t i = 0; i < p.glyphs.size(); ++i) lineGlyphs[lineOfCluster[p.clusterOfGlyph[i]]].push_back(i);

        for (std::size_t l = 0; l < lines.size(); ++l) {
            if (maxLines > 0 && out.lineCount >= maxLines) break;
            const auto& ln = lines[l];
            // Tab stops are measured from this line's start: a tab on a wrapped line gets a new
            // advance, which its first glyph (the one that carries a tab's advance) takes on.
            wb::detail::setTabAdvances(std::span(p.cs.data() + ln.first, ln.last - ln.first), tabStep);
            const long long b =
                static_cast<long long>(out.lineCount) * pitch + lead + out.metrics.ascent;
            const int baseline = static_cast<int>(std::clamp<long long>(b, INT_MIN, INT_MAX));
            std::size_t keep = ln.last - ln.first;
            // The width without the spacing after the last cluster (trailing spaces never count).
            float width = ln.width;
            for (std::size_t c = ln.last; c > ln.first; --c)
                if (!p.cs[c - 1].space) {
                    width -= spacing;
                    break;
                }
            bool addEllipsis = false;
            // The last line shown: lines were dropped after it, or (no wrap) it overflows.
            const bool lastShown = maxLines > 0 && out.lineCount == maxLines - 1;
            const bool cutAfter = lastShown && (l + 1 < lines.size() || pi + 1 < paragraphs.size());
            // 1/128 px of slack: a Label laid out at its own measured width gets back a maxWidth
            // that went through layout units and may be a float ulp short of `width`.
            const bool overflows = !unbounded(maxWidthPx) && width > maxWidthPx + 1.0f / 128;
            if (cutAfter || ((doElide || (lastShown && !wrap)) && overflows)) {
                const std::span<const wb::detail::Cluster> line(p.cs.data() + ln.first, keep);
                keep = wb::detail::elideKeep(line, maxWidthPx, ellipsisWidth);
                out.elided = true;
                addEllipsis = unbounded(maxWidthPx) || wb::detail::fitsWidth(ellipsisWidth, maxWidthPx);
                width = 0;
                for (std::size_t k = 0; k < keep; ++k) width += line[k].advance;
                if (addEllipsis) width += ellipsisWidth;
                else if (keep > 0) width -= spacing;
            } else {
                while (keep > 0 && p.cs[ln.first + keep - 1].space) --keep;  // invisible trailing spaces
            }
            const std::size_t keepEnd = ln.first + keep;
            const std::size_t base = out.glyphs.size();
            std::vector<float> pens;
            float pen = 0;
            std::size_t lastTab = SIZE_MAX;
            std::size_t prevCluster = SIZE_MAX;
            for (std::size_t i : lineGlyphs[l]) {
                const std::size_t c = p.clusterOfGlyph[i];
                if (c >= keepEnd) continue;
                // The spacing between clusters (none after a tab, which ends at its stop).
                if (prevCluster != SIZE_MAX && c != prevCluster && !p.cs[prevCluster].tab) pen += spacing;
                prevCluster = c;
                const auto& g = p.glyphs[i];
                out.glyphs.push_back({g.chainIndex, g.glyph, g.cluster, pen + g.dx, baseline, g.dy});
                pens.push_back(pen);
                pen += g.advance;
                if (p.cs[c].tab && c != lastTab) {
                    lastTab = c;
                    pen += p.cs[c].advance - p.shapedAdvance[c];
                }
            }
            if (addEllipsis) {
                // Insert before the glyphs of the last kept cluster when it is RTL, else at the end.
                std::size_t at = pens.size();
                if (keep > 0) {
                    const std::size_t last = keepEnd - 1;
                    std::size_t n = 0;
                    for (std::size_t i : lineGlyphs[l]) {
                        if (p.clusterOfGlyph[i] >= keepEnd) continue;
                        if (p.clusterOfGlyph[i] == last && p.glyphs[i].rtl) {
                            at = n;
                            break;
                        }
                        ++n;
                    }
                }
                // The ellipsis is a cluster too: spacing between it and the last kept one.
                const float gap = keep > 0 ? spacing : 0.0f;
                const float x0 = at < pens.size() ? pens[at] : pen + gap;
                for (std::size_t j = base + at; j < out.glyphs.size(); ++j) out.glyphs[j].x += ellipsisWidth + gap;
                const std::uint32_t cb = keepEnd < p.cs.size() ? p.cs[keepEnd].byte : static_cast<std::uint32_t>(para.end);
                std::vector<PlacedGlyph> ell;
                float ep = x0;
                for (const auto& g : ellipsis) {
                    ell.push_back({g.chainIndex, g.glyph, cb, ep + g.dx, baseline, g.dy});
                    ep += g.advance;
                }
                out.glyphs.insert(out.glyphs.begin() + static_cast<std::ptrdiff_t>(base + at), ell.begin(), ell.end());
            }
            out.width = std::max(out.width, width);
            ++out.lineCount;
        }
    }
    return out;
}

}  // namespace wb::text::detail
