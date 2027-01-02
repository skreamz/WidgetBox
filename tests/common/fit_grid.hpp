#pragma once
// The font size that shrinks a text to fit (wb::detail::fittedSize) against trying every size, in boxes that
// are a pixel apart in both directions.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "widget_text.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/text_cache.hpp"
#include "widgetbox/widgets.hpp"

namespace wb::test {

struct FitGrid {
    std::string text;
    float full = 48, least = 12;
    int maxLines = 0;
    int width0 = 0, width1 = 0, height0 = 0, height1 = 0;  // the first box, and past the last one
};

struct FitCounts {
    std::uint64_t boxes = 0, layouts = 0, most = 0;
    std::size_t wrong = 0;    // not the largest size that fits
    std::size_t falling = 0;  // smaller than in the box a pixel lower or narrower
};

// `l` is a wrapping Label without padding, in a window.
inline FitCounts checkFitGrid(Context& ctx, Label& l, const FitGrid& g) {
    l.setStylePatch(StylePatch{.padding = Insets{}, .fontSize = g.full});
    ctx.update(0);
    REQUIRE(l.style().fontSize == g.full);
    const float scale = detail::textScaleOf(l, ctx);
    const FontKey font = detail::fontKeyOf(l);
    std::vector<float> sizes;
    for (float s = g.full; s > g.least; s -= 0.5f) sizes.push_back(s);
    std::vector<float> widest;
    for (const float s : sizes)
        widest.push_back(ctx.fonts().measureFor(g.text, font, s, scale, {.maxWidth = 0, .wrap = true}).w);

    detail::TextFit fit;
    fit.least = g.least;
    FitCounts out;
    std::vector<float> narrower(static_cast<std::size_t>(g.height1 - g.height0), 0.0f);
    for (int w = g.width0; w < g.width1; ++w) {
        const auto width = static_cast<float>(w);
        // The height that each size needs here: more than any box when a word or the line limit is broken.
        std::vector<float> needs;
        for (std::size_t i = 0; i < sizes.size(); ++i) {
            TextOptions o{.maxWidth = width, .wrap = true};
            const float h = ctx.fonts().measureFor(g.text, font, sizes[i], scale, o).h;
            const float line = ctx.fonts().metricsFor(font, sizes[i], scale).lineHeight;
            const bool many = g.maxLines > 0 && std::lround(h / line) > g.maxLines;
            needs.push_back(widest[i] > width + 1e-3f || many ? 1e9f : h);
        }
        float lower = 0;
        for (int h = g.height0; h < g.height1; ++h) {
            const auto height = static_cast<float>(h);
            float want = g.least;
            for (std::size_t i = 0; i < sizes.size() && want == g.least; ++i)
                if (needs[i] <= height + 1e-3f) want = sizes[i];
            const std::uint64_t before = ctx.textCache().hits() + ctx.textCache().misses();
            const float got = detail::fittedSize(
                fit, l, g.text, {.maxWidth = width, .wrap = true, .maxLines = g.maxLines}, {width, height});
            const std::uint64_t layouts = ctx.textCache().hits() + ctx.textCache().misses() - before;
            ++out.boxes;
            out.layouts += layouts;
            out.most = std::max(out.most, layouts);
            if (got != want) ++out.wrong;
            float& left = narrower[static_cast<std::size_t>(h - g.height0)];
            if (got < lower || got < left) ++out.falling;
            lower = left = got;
        }
    }
    return out;
}

inline const std::vector<FitGrid>& fitGrids() {
    static const std::vector<FitGrid> grids{
        {"Victory", 48, 12, 0, 120, 230, 12, 90},
        {"Victory", 72, 12, 0, 120, 220, 12, 110},
        {"Quest complete", 48, 12, 0, 150, 260, 20, 130},
        {"Quest complete", 72, 12, 0, 300, 380, 60, 160},
        {"Return to the harbour before the storm breaks", 48, 12, 0, 180, 250, 50, 150},
        {"Return to the harbour before the storm breaks", 72, 12, 2, 180, 250, 20, 120},
        {"Return to the harbour before the storm breaks", 24, 9, 0, 60, 150, 20, 110},
        {"Quest complete", 20, 14, 0, 40, 150, 10, 60},
        {"Quest complete", 14.5f, 14, 0, 40, 150, 10, 60},
    };
    return grids;
}

// Every grid, or the first `share`-th of its widths. doctest's --success shows the numbers of layouts.
inline void checkFitGrids(Context& ctx, Label& l, int share = 1) {
    for (FitGrid g : fitGrids()) {
        g.width1 = g.width0 + (g.width1 - g.width0) / share;
        CAPTURE(g.text);
        CAPTURE(g.full);
        CAPTURE(g.least);
        CAPTURE(g.maxLines);
        const FitCounts c = checkFitGrid(ctx, l, g);
        CHECK(c.wrong == 0);
        CHECK(c.falling == 0);
        // The halvings of the steps and one at the start, for the width and the height, and three guesses.
        const double steps = std::ceil(static_cast<double>(g.full - g.least) * 2);
        CHECK(static_cast<double>(c.most) <= 2 * (std::ceil(std::log2(steps)) + 1) + 3);
        INFO("layouts: most ", c.most, ", mean ", static_cast<double>(c.layouts) / static_cast<double>(c.boxes));
        CHECK(c.boxes > 1000);
    }
}

}  // namespace wb::test
