#pragma once
// The hand of the sbix font drawn as text and as a plain image of the same pixels, for the GPU tests
// of both renderers.
#include <cstddef>
#include <cstdint>
#include <span>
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

}  // namespace wb::test
