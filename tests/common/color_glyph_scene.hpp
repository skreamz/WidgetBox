#pragma once
// The hand of the sbix font drawn as text and as a plain image of the same pixels, for the GPU tests
// of both renderers.
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

#include <doctest/doctest.h>

#include "color_fonts.hpp"
#include "widgetbox/text.hpp"
#include "widgetbox/widgetbox.hpp"

namespace wb::test {

struct HandScene {
    static constexpr int kSize = 160;       // the target's side in px
    static constexpr float kFontPx = 109;   // the font's own bitmap size: one texel per px
    static constexpr int kPixelX = 80, kPixelY = 90;  // a pixel inside the hand

    wb::Context ctx;
    wb::DecodedImage png;
    wb::Rect at;            // where the hand is, in px
    wb::DrawList text, image;  // over the same background

    // `alpha` is the text colour's.
    HandScene(wb::RendererBackend* renderer, std::uint8_t alpha) {
        ctx.setRenderer(renderer);
        auto font = colorFont(kSbix);
        auto decoded = wb::decodeImage(handPng(font));
        REQUIRE(decoded);
        png = std::move(*decoded);
        auto& fonts = wb::text::install(ctx, {.embeddedInter = false});
        REQUIRE(fonts.addFont("F", font) == 0);
        const wb::GlyphRun run = fonts.shapeFor(kHand, {"F"}, kFontPx, 1, {});
        REQUIRE(run.dst.size() == 1);
        REQUIRE(run.colorGlyphs == std::vector<std::uint8_t>{1});
        at = {run.dst[0].x + 8, run.dst[0].y + 8, run.dst[0].w, run.dst[0].h};
        REQUIRE(at.w == static_cast<float>(png.width));
        REQUIRE(at.h == static_cast<float>(png.height));

        const wb::Rect full{0, 0, kSize, kSize};
        const wb::Color back{40, 90, 60, 255};
        wb::Painter t(text, 1, full);
        t.fillRect(full, back);
        t.glyphRun(run, {8, 8}, wb::Color{200, 30, 90, alpha});
        const wb::TextureId tex = ctx.createTexture({png.width, png.height, wb::PixelFormat::RGBA8}, png.rgba);
        wb::Painter i(image, 1, full);
        i.fillRect(full, back);
        i.image(tex, at, {0, 0, 1, 1}, {255, 255, 255, alpha});
    }
    ~HandScene() { ctx.setRenderer(nullptr); }
    HandScene(const HandScene&) = delete;
    HandScene& operator=(const HandScene&) = delete;

    // Channel `c` of the PNG at the pixel (kPixelX, kPixelY) of the target.
    int expected(std::size_t c) const {
        const int x = kPixelX - static_cast<int>(at.x), y = kPixelY - static_cast<int>(at.y);
        return std::to_integer<int>(png.rgba[static_cast<std::size_t>(y * png.width + x) * 4 + c]);
    }
};

// A picture of one colour drawn 2.5 times as large as its raster, so that the edges are filtered.
struct ScaledScene {
    static constexpr int kSize = 160;
    static constexpr wb::Color kBack{250, 40, 90, 255};

    wb::Context ctx;
    wb::Color ink;
    wb::DrawList list;
    bool drawn = false;  // false when the build has no COLR glyphs

    ScaledScene(wb::RendererBackend* renderer, const std::vector<std::byte>& font, std::string_view text, wb::Color c)
        : ink(c) {
        ctx.setRenderer(renderer);
        auto& fonts = wb::text::install(ctx, {.maxRasterPx = 40, .embeddedInter = false});
        REQUIRE(fonts.addFont("F", font) == 0);
        const wb::GlyphRun run = fonts.shapeFor(text, {"F"}, 100, 1, {});
        if (run.colorGlyphs != std::vector<std::uint8_t>{1}) return;
        drawn = true;
        const wb::Rect full{0, 0, kSize, kSize};
        wb::Painter p(list, 1, full);
        p.fillRect(full, kBack);
        p.glyphRun(run, {8, 8}, wb::Color{0, 0, 0, 255});
    }
    ~ScaledScene() { ctx.setRenderer(nullptr); }
    ScaledScene(const ScaledScene&) = delete;
    ScaledScene& operator=(const ScaledScene&) = delete;

    // Every pixel of `rgba` (kSize x kSize) is the background, the ink or a mix of the two: a fringe of
    // another colour has different shares in red and in green. `linear` when the target blends so.
    void check(std::span<const std::uint8_t> rgba, bool linear) const {
        const auto light = [&](int v) {
            const double x = v / 255.0;
            if (!linear) return x;
            return x <= 0.04045 ? x / 12.92 : std::pow((x + 0.055) / 1.055, 2.4);
        };
        int mixed = 0, full = 0, wrong = 0;
        for (std::size_t i = 0; i < rgba.size(); i += 4) {
            const double r = (light(rgba[i]) - light(kBack.r)) / (light(ink.r) - light(kBack.r));
            const double g = (light(rgba[i + 1]) - light(kBack.g)) / (light(ink.g) - light(kBack.g));
            // Rounding alone parts the two by up to 0.06 (lavapipe; 0.04 on AMD and NVIDIA): three steps of 255.
            if (std::abs(r - g) > 0.08 || r < -0.03 || r > 1.03) ++wrong;
            if (r > 0.1 && r < 0.9) ++mixed;
            if (r > 0.97) ++full;
        }
        CHECK(wrong == 0);
        CHECK(mixed > 100);
        CHECK(full > 1000);
    }
};

}  // namespace wb::test
