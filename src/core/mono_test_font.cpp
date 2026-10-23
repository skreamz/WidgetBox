#include "widgetbox/font.hpp"

#include <algorithm>
#include <cmath>
#include <span>

#include "widgetbox/detail/text_layout.hpp"

namespace wb {

namespace {
bool badSize(float size, float scale) {
    return !std::isfinite(size) || size <= 0 || !std::isfinite(scale) || scale <= 0;
}
constexpr float kTabCells = 4;  // tab stops every four cells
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
        std::vector<detail::Cluster> cs;
        for (std::size_t i = para.begin; i < para.end;) {
            std::size_t at = i;
            const char32_t cp = detail::decodeUtf8(utf8.substr(0, para.end), i);
            const bool tab = cp == U'\t';
            const float advance = detail::isControl(cp) ? 0.0f : cell;  // a tab's is set per line
            cs.push_back({static_cast<std::uint32_t>(at), advance, cp == U' ' || tab, tab});
        }
        for (auto ln : detail::breakLines(cs, opts.maxWidth, opts.wrap, kTabCells * cell)) {
            std::span<detail::Cluster> line(cs.data() + ln.first, ln.last - ln.first);
            detail::setTabAdvances(line, kTabCells * cell);
            std::size_t keep = line.size();
            float width = ln.width;
            bool ellipsis = false;
            if (opts.elide && !opts.wrap && !std::isnan(opts.maxWidth) && !detail::fitsWidth(width, opts.maxWidth)) {
                keep = detail::elideKeep(line, opts.maxWidth, cell);
                run.elided = true;
                ellipsis = detail::fitsWidth(cell, opts.maxWidth);
                width = 0;
                for (std::size_t k = 0; k < keep; ++k) width += line[k].advance;
                if (ellipsis) width += cell;
            }
            float x = 0;
            for (std::size_t k = 0; k < keep; ++k) {
                if (!line[k].space && line[k].advance > 0) emit(x, line[k].byte);  // controls: no quad
                x += line[k].advance;
            }
            if (ellipsis) {
                std::uint32_t byte = keep < line.size() ? line[keep].byte : static_cast<std::uint32_t>(para.end);
                emit(x, byte);
            }
            maxW = std::max(maxW, width);
            y += lineH;
            ++run.lineCount;
        }
    }
    run.size = {maxW, y};
    return run;
}

std::vector<CaretStop> MonoTestFont::caretStops(std::string_view utf8, std::string_view, float size, float scale) {
    const bool bad = badSize(size, scale);
    const float cell = bad ? 0.0f : 0.6f * size;
    std::vector<CaretStop> out;
    float x = 0;
    for (std::size_t i = 0; i < utf8.size();) {
        out.push_back({static_cast<std::uint32_t>(i), x});
        const char32_t cp = detail::decodeUtf8(utf8, i);
        x += cp == U'\t' ? detail::tabAdvance(x, kTabCells * cell) : detail::isControl(cp) ? 0.0f : cell;
    }
    out.push_back({static_cast<std::uint32_t>(utf8.size()), x});
    return out;
}

}  // namespace wb
