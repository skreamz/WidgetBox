#include "widgetbox/font.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

#include "widgetbox/detail/text_layout.hpp"
#include "widgetbox/detail/unicode_text.hpp"

namespace wb {

namespace {
bool badSize(float size, float scale) {
    return !std::isfinite(size) || size <= 0 || !std::isfinite(scale) || scale <= 0;
}
constexpr float kTabCells = 4;  // tab stops every four cells

// Control characters and direction marks take no room and have no quad.
bool noCell(char32_t cp) { return detail::isControl(cp) || detail::isBidiControl(cp); }

// Calls each(k, rtl) for the cells of one line, left to right. The k-th in text order starts at byte
// byteOf(k) of `paragraph`, and byteOf(count) is where the last one ends.
template <class ByteOf, class Fn>
void eachCell(const detail::BidiParagraph& levels, std::string_view paragraph, std::size_t count, ByteOf&& byteOf,
              Fn&& each) {
    if (levels.runs.empty()) {
        for (std::size_t k = 0; k < count; ++k) each(k, false);
        return;
    }
    const auto cellAt = [&](std::uint32_t byte) {
        std::size_t lo = 0, hi = count;
        while (lo < hi) {
            const std::size_t mid = lo + (hi - lo) / 2;
            if (byteOf(mid) < byte) lo = mid + 1;
            else hi = mid;
        }
        return lo;
    };
    const std::vector<detail::BidiRun> runs = detail::visualRuns(levels, paragraph, byteOf(0), byteOf(count));
    for (const detail::BidiRun& r : runs) {
        const std::size_t first = cellAt(r.begin), last = cellAt(r.end);
        if (r.level & 1)
            for (std::size_t k = last; k > first; --k) each(k - 1, true);
        else
            for (std::size_t k = first; k < last; ++k) each(k, false);
    }
}

std::vector<CaretStop> cellStops(std::string_view utf8, float cell, TextDirection direction, bool singleRun) {
    const auto end = static_cast<std::uint32_t>(utf8.size());
    const detail::BidiParagraph levels = detail::readingOrder(utf8, direction, singleRun);
    std::vector<CaretStop> out;
    // In text order: a tab's advance is measured from the edge the line starts at.
    float pen = 0;
    for (std::size_t i = 0; i < utf8.size();) {
        out.push_back({static_cast<std::uint32_t>(i), pen, pen, false});
        const char32_t cp = detail::decodeUtf8(utf8, i);
        pen += cp == U'\t' ? detail::tabAdvance(pen, kTabCells * cell) : noCell(cp) ? 0.0f : cell;
    }
    const std::size_t n = out.size();
    if (n == 0 || levels.runs.empty()) {
        out.push_back({end, pen, pen, levels.base == 1});
        return out;
    }
    std::vector<float> starts(n + 1);
    for (std::size_t k = 0; k < n; ++k) starts[k] = out[k].x;
    starts[n] = pen;
    out.push_back({end, 0, 0, false});
    float x = 0;
    eachCell(levels, utf8, n, [&](std::size_t k) { return out[k].byte; }, [&](std::size_t k, bool rtl) {
        const float right = x + (starts[k + 1] - starts[k]);
        out[k].x = rtl ? right : x;
        out[k].rtl = rtl;
        out[k + 1].before = rtl ? x : right;
        x = right;
    });
    out.front().before = out.front().x;
    out[n].x = out[n].before;
    out[n].rtl = out[n - 1].rtl;
    return out;
}
}  // namespace

FontMetrics MonoTestFont::metrics(std::string_view, float size, float scale) {
    if (badSize(size, scale)) return {};
    return {0.8f * size, 0.2f * size, 1.2f * size};
}

Size MonoTestFont::measure(std::string_view utf8, std::string_view family, float size, float scale,
                           const TextOptions& opts) {
    return shape(utf8, family, size, scale, opts).size;
}

GlyphRun MonoTestFont::shape(std::string_view utf8, std::string_view, float size, float scale,
                             const TextOptions& opts) {
    GlyphRun run;
    run.atlas = TextureId{1};
    run.effect = Effect::Textured;
    if (badSize(size, scale)) return run;
    const float cell = 0.6f * size, lineH = 1.2f * size;
    float y = 0, maxW = 0;
    auto emit = [&](float x, std::uint32_t byte) {
        run.dst.push_back({x, y, cell, lineH});
        run.uv.push_back({0, 0, 1, 1});
        run.clusters.push_back(byte);
    };
    for (auto para : detail::splitParagraphs(utf8)) {
        const std::string_view paragraph = utf8.substr(para.begin, para.end - para.begin);
        const detail::BidiParagraph levels = detail::readingOrder(paragraph, opts.direction, opts.singleRun);
        const bool rtl = levels.base == 1;
        std::vector<detail::Cluster> cs;
        for (std::size_t i = para.begin; i < para.end;) {
            std::size_t at = i;
            const char32_t cp = detail::decodeUtf8(utf8.substr(0, para.end), i);
            const bool tab = cp == U'\t';
            const float advance = noCell(cp) ? 0.0f : cell;  // a tab's is set per line
            cs.push_back({static_cast<std::uint32_t>(at), advance, cp == U' ' || tab, tab});
        }
        for (auto ln : detail::breakLines(cs, paragraph, static_cast<std::uint32_t>(para.begin), wordBreaker(),
                                          opts.maxWidth, opts.wrap, kTabCells * cell, opts.keepKoreanWords)) {
            std::span<detail::Cluster> line(cs.data() + ln.first, ln.last - ln.first);
            detail::setTabAdvances(line, kTabCells * cell);
            std::size_t keep = line.size();
            float width = ln.width;
            bool ellipsis = false;
            if (opts.elide && !opts.wrap && !std::isnan(opts.maxWidth) && !detail::fitsWidth(width, opts.maxWidth)) {
                keep = detail::elideKeep(line, paragraph, static_cast<std::uint32_t>(para.begin), opts.maxWidth, cell);
                run.elided = true;
                ellipsis = detail::fitsWidth(cell, opts.maxWidth);
                width = 0;
                for (std::size_t k = 0; k < keep; ++k) width += line[k].advance;
                if (ellipsis) width += cell;
            } else if (rtl && opts.singleRun) {  // its blanks keep their room, at its left
                width = 0;
                for (const detail::Cluster& c : line) width += c.advance;
            } else if (!levels.runs.empty()) {  // blanks at the line's end would shift the rest
                while (keep > 0 && line[keep - 1].space) --keep;
            }
            const auto byteOf = [&](std::size_t k) {
                const std::size_t c = ln.first + k;
                return c < cs.size() ? cs[c].byte : static_cast<std::uint32_t>(para.end);
            };
            // The ellipsis ends the line: at its left when the paragraph reads right to left.
            float x = 0;
            if (ellipsis && rtl) {
                emit(x, byteOf(keep));
                x += cell;
            }
            eachCell(levels, paragraph, keep,
                     [&](std::size_t k) { return byteOf(k) - static_cast<std::uint32_t>(para.begin); },
                     [&](std::size_t k, bool) {
                         if (!line[k].space && line[k].advance > 0) emit(x, line[k].byte);
                         x += line[k].advance;
                     });
            if (ellipsis && !rtl) emit(x, byteOf(keep));
            maxW = std::max(maxW, width);
            run.lines.push_back({width, static_cast<std::uint32_t>(run.dst.size()), rtl});
            y += lineH;
            ++run.lineCount;
        }
    }
    run.size = {maxW, y};
    return run;
}

std::vector<CaretStop> MonoTestFont::caretStops(std::string_view utf8, std::string_view, float size, float scale) {
    return cellStops(utf8, badSize(size, scale) ? 0.0f : 0.6f * size, TextDirection::Auto, false);
}

std::vector<CaretStop> MonoTestFont::caretStopsFor(std::string_view utf8, const FontKey& font, float size,
                                                   float scale, const TextOptions& opts) {
    const bool asDefault = opts.direction == TextDirection::Auto && !opts.singleRun;
    const bool leftToRight = opts.direction != TextDirection::RightToLeft && !detail::needsBidi(utf8);
    if (asDefault || leftToRight) return caretStops(utf8, font.family, size, scale);
    return cellStops(utf8, badSize(size, scale) ? 0.0f : 0.6f * size, opts.direction, opts.singleRun);
}

}  // namespace wb
