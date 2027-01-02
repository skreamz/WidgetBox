#include "layout.hpp"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

#include "shaper.hpp"
#include "widgetbox/detail/text_layout.hpp"
#include "widgetbox/detail/unicode_text.hpp"

namespace wb::text::detail {
namespace {

bool unbounded(float w) { return std::isnan(w) || w == HUGE_VALF; }

struct Paragraph {
    ShapedParagraph shaped;
    std::vector<wb::detail::Cluster> cs;    // logical order
    std::vector<std::size_t> clusterOfGlyph;  // glyph index -> index into cs
    std::vector<float> shapedAdvance;       // per cluster, as shaped (tabs paragraph-relative)

    // Whether letter spacing sees the cluster: a direction mark, say, has no width.
    bool hasWidth(std::size_t c) const { return cs[c].tab || shapedAdvance[c] != 0; }
    // Whether the last cluster with width in [first, last) carries letter spacing after it.
    bool endsSpaced(std::size_t first, std::size_t last) const {
        while (last > first && !hasWidth(last - 1)) --last;
        return last > first && !cs[last - 1].tab;
    }
};

// `spacing` is added to every cluster's advance but a tab's (whose advance is its tab stop's) and that
// of one without width.
Paragraph shapeClusters(std::span<Face* const> chain, std::string_view text, wb::detail::ByteRange r, float px,
                        float spacing, ReadingOrder order) {
    Paragraph p;
    p.shaped = shapeParagraph(chain, text, r.begin, r.end, px, order);
    const auto& glyphs = p.shaped.glyphs;
    // A cluster's glyphs are contiguous; distinct cluster values in byte order are logical order.
    std::vector<std::uint32_t> bytes;
    for (const auto& g : glyphs) bytes.push_back(g.cluster);
    std::sort(bytes.begin(), bytes.end());
    bytes.erase(std::unique(bytes.begin(), bytes.end()), bytes.end());
    p.cs.reserve(bytes.size());
    std::size_t blankEnd = r.begin;  // the end of the last blank's character, when all of it is blank
    for (std::size_t k = 0; k < bytes.size(); ++k) {
        const std::size_t end = k + 1 < bytes.size() ? bytes[k + 1] : r.end;
        const std::string_view cluster = text.substr(bytes[k], end - bytes[k]);
        bool blank = wb::detail::isBlank(cluster);
        if (blank && end < r.end && static_cast<unsigned char>(text[end]) >= 0x80) {
            // A joiner after a space can be a cluster of its own; the caret stops have it in the space.
            const std::string_view rest = text.substr(bytes[k], r.end - bytes[k]);
            const std::size_t length = wb::detail::nextGrapheme(rest, 0);
            if (wb::detail::isBlank(rest.substr(0, length))) blankEnd = bytes[k] + length;
        }
        blank = blank || end <= blankEnd;
        p.cs.push_back({bytes[k], 0.0f, blank, cluster.starts_with('\t')});
    }
    p.clusterOfGlyph.reserve(glyphs.size());
    for (const auto& g : glyphs) {
        const auto idx = static_cast<std::size_t>(std::lower_bound(bytes.begin(), bytes.end(), g.cluster) - bytes.begin());
        p.clusterOfGlyph.push_back(idx);
        p.cs[idx].advance += g.advance;
    }
    p.shapedAdvance.reserve(p.cs.size());
    for (const auto& c : p.cs) p.shapedAdvance.push_back(c.advance);
    if (spacing != 0)
        for (std::size_t c = 0; c < p.cs.size(); ++c)
            if (!p.cs[c].tab && p.hasWidth(c)) p.cs[c].advance += spacing;
    return p;
}

}  // namespace

TextLayoutPx layoutText(std::span<Face* const> chain, std::string_view utf8, float px, float maxWidthPx, bool wrap,
                        bool elide, const LayoutExtras& extras) {
    TextLayoutPx out;
    if (chain.empty()) return out;
    out.metrics = lineMetrics(*chain[primaryFace(chain)], px);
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
    // A cluster's advance carries the spacing after it, so a line that fits maxWidthPx without
    // the spacing after its last cluster fits maxWidthPx + spacing with it.
    // A negative spacing larger than the width would leave nothing to break at (a width <= 0 means
    // one piece per line): a sliver keeps zero-width clusters together instead.
    float breakWidth = spacing != 0 && maxWidthPx > 0 && !unbounded(maxWidthPx) ? maxWidthPx + spacing : maxWidthPx;
    if (maxWidthPx > 0 && !(breakWidth > 0)) breakWidth = 1.0f / 1024;

    std::vector<ShapedGlyphPx> ellipsis;
    float ellipsisWidth = 0;
    if (doElide || maxLines > 0) {
        static constexpr std::string_view kEllipsis = "\xE2\x80\xA6";
        ellipsis = shapeParagraph(chain, kEllipsis, 0, kEllipsis.size(), px).glyphs;
        for (const auto& g : ellipsis) ellipsisWidth += g.advance;
    }

    const float tabStep = tabStepPx(chain, px);
    const auto paragraphs = wb::detail::splitParagraphs(utf8);
    for (std::size_t pi = 0; pi < paragraphs.size(); ++pi) {
        if (maxLines > 0 && out.lineCount >= maxLines) break;
        const auto para = paragraphs[pi];
        Paragraph p = shapeClusters(chain, utf8, para, px, spacing, extras.order);
        const auto& glyphs = p.shaped.glyphs;
        const bool rtl = p.shaped.rtl;
        const bool ltrOnly = p.shaped.levels.runs.empty();
        const bool keepBlanks = extras.order.singleRun && rtl;
        // Wrapping counts no cluster as narrower than nothing (a negative spacing can make one so).
        std::vector<wb::detail::Cluster> breakCs;
        if (spacing < 0) {
            breakCs = p.cs;
            for (auto& c : breakCs) c.advance = std::max(c.advance, 0.0f);
        }
        const auto lines = wb::detail::breakLines(spacing < 0 ? breakCs : p.cs, utf8.substr(para.begin, para.end - para.begin),
                                                   static_cast<std::uint32_t>(para.begin), extras.words, breakWidth,
                                                   wrap, tabStep, extras.keepKoreanWords);
        // Without right-to-left text a line shows its glyphs in the paragraph's order: bucket them by
        // line in one pass.
        std::vector<std::size_t> lineOfCluster(p.cs.size(), 0);
        for (std::size_t l = 0; l < lines.size(); ++l)
            for (std::size_t c = lines[l].first; c < lines[l].last; ++c) lineOfCluster[c] = l;
        std::vector<std::vector<std::size_t>> lineGlyphs(lines.size());
        if (ltrOnly)
            for (std::size_t i = 0; i < glyphs.size(); ++i) lineGlyphs[lineOfCluster[p.clusterOfGlyph[i]]].push_back(i);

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
            std::size_t visibleEnd = ln.last;
            while (visibleEnd > ln.first && p.cs[visibleEnd - 1].space) --visibleEnd;
            if (p.endsSpaced(ln.first, visibleEnd)) width -= spacing;
            bool addEllipsis = false;
            // The last line shown: lines were dropped after it, or (no wrap) it overflows.
            const bool textEnd = l + 1 == lines.size() && pi + 1 == paragraphs.size();
            const bool lastShown = maxLines > 0 && (textEnd || out.lineCount == maxLines - 1);
            const bool cutAfter = lastShown && !textEnd;
            // 1/128 px of slack: a Label laid out at its own measured width gets back a maxWidth
            // that went through layout units and may be a float ulp short of `width`.
            const bool overflows = !unbounded(maxWidthPx) && width > maxWidthPx + 1.0f / 128;
            if (cutAfter || ((doElide || (lastShown && !wrap)) && overflows)) {
                const std::span<wb::detail::Cluster> line(p.cs.data() + ln.first, keep);
                keep = wb::detail::elideKeep(line, utf8.substr(para.begin, para.end - para.begin),
                                             static_cast<std::uint32_t>(para.begin), maxWidthPx, ellipsisWidth);
                out.elided = true;
                addEllipsis = unbounded(maxWidthPx) || wb::detail::fitsWidth(ellipsisWidth, maxWidthPx);
                width = 0;
                for (std::size_t k = 0; k < keep; ++k) width += line[k].advance;
                if (addEllipsis) width += ellipsisWidth;
                else if (p.endsSpaced(ln.first, ln.first + keep)) width -= spacing;
            } else if (keepBlanks) {
                width = 0;
                for (std::size_t c = ln.first; c < ln.last; ++c) width += p.cs[c].advance;
                if (p.endsSpaced(ln.first, ln.last)) width -= spacing;
            } else {
                keep = visibleEnd - ln.first;  // without the invisible trailing spaces
            }
            const std::size_t keepEnd = ln.first + keep;
            // The byte after the kept text: that of the first cluster dropped, if any.
            const auto endByte = keepEnd < p.cs.size() ? p.cs[keepEnd].byte : static_cast<std::uint32_t>(para.end);
            if (!ltrOnly) {
                const std::size_t from = keep > 0 ? p.cs[ln.first].byte : endByte;
                lineOrder(p.shaped, utf8.substr(para.begin, para.end - para.begin), from - para.begin,
                          endByte - para.begin, lineGlyphs[l]);
            }
            // The ellipsis ends the line: at its left in a right-to-left paragraph, else at its right.
            // It is a cluster too: spacing between it and the last kept one.
            const auto placeEllipsis = [&](float x) {
                for (const auto& g : ellipsis) {
                    out.glyphs.push_back({g.chainIndex, g.glyph, endByte, x + g.dx, baseline, g.dy});
                    x += g.advance;
                }
            };
            const float ellipsisGap = p.endsSpaced(ln.first, keepEnd) ? spacing : 0.0f;
            float pen = 0;
            if (addEllipsis && rtl) {
                placeEllipsis(0);
                pen = ellipsisWidth + ellipsisGap;
            }
            std::size_t lastTab = SIZE_MAX;
            std::size_t prevCluster = SIZE_MAX;  // the last one with width
            for (std::size_t i : lineGlyphs[l]) {
                const std::size_t c = p.clusterOfGlyph[i];
                if (c >= keepEnd) continue;
                if (c != prevCluster && p.hasWidth(c)) {
                    if (prevCluster != SIZE_MAX && spacedApart(p.cs[prevCluster].tab, p.cs[c].tab, rtl)) pen += spacing;
                    prevCluster = c;
                }
                const auto& g = glyphs[i];
                out.glyphs.push_back({g.chainIndex, g.glyph, g.cluster, pen + g.dx, baseline, g.dy});
                pen += g.advance;
                if (p.cs[c].tab && c != lastTab) {
                    lastTab = c;
                    pen += p.cs[c].advance - p.shapedAdvance[c];
                }
            }
            if (addEllipsis && !rtl) placeEllipsis(pen + ellipsisGap);
            out.width = std::max(out.width, width);
            out.lines.push_back({width, out.glyphs.size(), rtl});
            ++out.lineCount;
        }
    }
    return out;
}

}  // namespace wb::text::detail
