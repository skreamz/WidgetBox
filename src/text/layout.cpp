#include "layout.hpp"

#include <algorithm>
#include <cmath>

#include "shaper.hpp"
#include "widgetbox/detail/text_layout.hpp"

namespace wb::text::detail {
namespace {

bool unbounded(float w) { return std::isnan(w) || w == HUGE_VALF; }

struct Paragraph {
    std::vector<ShapedGlyphPx> glyphs;      // shaped order
    std::vector<wb::detail::Cluster> cs;    // logical order
    std::vector<std::size_t> clusterOfGlyph;  // glyph index -> index into cs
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
        p.cs.push_back({b, 0.0f, c == ' ' || c == '\t'});
    }
    p.clusterOfGlyph.reserve(p.glyphs.size());
    for (const auto& g : p.glyphs) {
        const auto idx = static_cast<std::size_t>(std::lower_bound(bytes.begin(), bytes.end(), g.cluster) - bytes.begin());
        p.clusterOfGlyph.push_back(idx);
        p.cs[idx].advance += g.advance;
    }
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

    for (const auto para : wb::detail::splitParagraphs(utf8)) {
        const Paragraph p = shapeClusters(chain, utf8, para, px);
        for (const auto& ln : wb::detail::breakLines(p.cs, maxWidthPx, wrap)) {
            const int baseline = out.lineCount * out.metrics.lineHeight + out.metrics.ascent;
            std::size_t keep = ln.last - ln.first;
            float width = ln.width;
            bool addEllipsis = false;
            if (doElide && width > maxWidthPx) {
                const std::span<const wb::detail::Cluster> line(p.cs.data() + ln.first, keep);
                keep = wb::detail::elideKeep(line, maxWidthPx, ellipsisWidth);
                out.elided = true;
                addEllipsis = ellipsisWidth <= maxWidthPx;
                width = 0;
                for (std::size_t k = 0; k < keep; ++k) width += line[k].advance;
                if (addEllipsis) width += ellipsisWidth;
            }
            const std::size_t keepEnd = ln.first + keep;
            float pen = 0;
            for (std::size_t i = 0; i < p.glyphs.size(); ++i) {
                const std::size_t c = p.clusterOfGlyph[i];
                if (c < ln.first || c >= keepEnd) continue;
                const auto& g = p.glyphs[i];
                out.glyphs.push_back({g.chainIndex, g.glyph, g.cluster, pen + g.dx, baseline, g.dy});
                pen += g.advance;
            }
            if (addEllipsis) {
                const std::uint32_t at = keepEnd < p.cs.size() ? p.cs[keepEnd].byte : static_cast<std::uint32_t>(para.end);
                for (const auto& g : ellipsis) {
                    out.glyphs.push_back({g.chainIndex, g.glyph, at, pen + g.dx, baseline, g.dy});
                    pen += g.advance;
                }
            }
            out.width = std::max(out.width, width);
            ++out.lineCount;
        }
    }
    return out;
}

}  // namespace wb::text::detail
