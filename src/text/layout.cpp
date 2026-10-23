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

Paragraph shapeClusters(std::span<Face* const> chain, std::string_view text, wb::detail::ByteRange r, float px) {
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
    return p;
}

}  // namespace

TextLayoutPx layoutText(std::span<Face* const> chain, std::string_view utf8, float px, float maxWidthPx, bool wrap,
                        bool elide) {
    TextLayoutPx out;
    if (chain.empty()) return out;
    out.metrics = lineMetrics(*chain.front(), px);
    const bool doElide = elide && !wrap && !unbounded(maxWidthPx);

    std::vector<ShapedGlyphPx> ellipsis;
    float ellipsisWidth = 0;
    if (doElide) {
        static constexpr std::string_view kEllipsis = "\xE2\x80\xA6";
        ellipsis = shapeParagraph(chain, kEllipsis, 0, kEllipsis.size(), px);
        for (const auto& g : ellipsis) ellipsisWidth += g.advance;
    }

    const float tabStep = tabStepPx(chain, px);
    for (const auto para : wb::detail::splitParagraphs(utf8)) {
        Paragraph p = shapeClusters(chain, utf8, para, px);
        const auto lines = wb::detail::breakLines(p.cs, maxWidthPx, wrap, tabStep);
        // Bucket glyph indices by line in one pass (shaped order kept within each line).
        std::vector<std::size_t> lineOfCluster(p.cs.size(), 0);
        for (std::size_t l = 0; l < lines.size(); ++l)
            for (std::size_t c = lines[l].first; c < lines[l].last; ++c) lineOfCluster[c] = l;
        std::vector<std::vector<std::size_t>> lineGlyphs(lines.size());
        for (std::size_t i = 0; i < p.glyphs.size(); ++i) lineGlyphs[lineOfCluster[p.clusterOfGlyph[i]]].push_back(i);

        for (std::size_t l = 0; l < lines.size(); ++l) {
            const auto& ln = lines[l];
            // Tab stops are measured from this line's start: a tab on a wrapped line gets a new
            // advance, which its first glyph (the one that carries a tab's advance) takes on.
            wb::detail::setTabAdvances(std::span(p.cs.data() + ln.first, ln.last - ln.first), tabStep);
            const long long b = static_cast<long long>(out.lineCount) * out.metrics.lineHeight + out.metrics.ascent;
            const int baseline = static_cast<int>(std::min<long long>(b, INT_MAX));
            std::size_t keep = ln.last - ln.first;
            float width = ln.width;
            bool addEllipsis = false;
            // 1/128 px of slack: a Label laid out at its own measured width gets back a maxWidth
            // that went through layout units and may be a float ulp short of `width`.
            if (doElide && width > maxWidthPx + 1.0f / 128) {
                const std::span<const wb::detail::Cluster> line(p.cs.data() + ln.first, keep);
                keep = wb::detail::elideKeep(line, maxWidthPx, ellipsisWidth);
                out.elided = true;
                addEllipsis = wb::detail::fitsWidth(ellipsisWidth, maxWidthPx);
                width = 0;
                for (std::size_t k = 0; k < keep; ++k) width += line[k].advance;
                if (addEllipsis) width += ellipsisWidth;
            } else {
                while (keep > 0 && p.cs[ln.first + keep - 1].space) --keep;  // invisible trailing spaces
            }
            const std::size_t keepEnd = ln.first + keep;
            const std::size_t base = out.glyphs.size();
            std::vector<float> pens;
            float pen = 0;
            std::size_t lastTab = SIZE_MAX;
            for (std::size_t i : lineGlyphs[l]) {
                const std::size_t c = p.clusterOfGlyph[i];
                if (c >= keepEnd) continue;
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
                const float x0 = at < pens.size() ? pens[at] : pen;
                for (std::size_t j = base + at; j < out.glyphs.size(); ++j) out.glyphs[j].x += ellipsisWidth;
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
