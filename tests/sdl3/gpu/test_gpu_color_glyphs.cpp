// Colour glyphs on the SDL3 renderer: text with a picture is the plain image of the same pixels, on an
// encoded target, on one that blends in linear light, on one of 10 bits a channel and on a float one.
// The Vulkan twin is tests/vulkan/gpu/test_vk_color_glyphs.cpp.
#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <vector>

#include "gpu_support.hpp"
#if defined(WB_SDL3_HAS_TEXT) && WB_SDL3_HAS_TEXT
#include "color_glyph_scene.hpp"

using wb::sdl3::test::GpuFixture;
using wb::test::HandScene;
using wb::test::ScaledScene;

TEST_CASE("a colour glyph looks as the plain image of it") {
  GpuFixture f;
  constexpr int kSize = HandScene::kSize;
  for (const std::uint8_t alpha : {std::uint8_t{255}, std::uint8_t{128}}) {
    CAPTURE(alpha);
    const HandScene s(f.renderer.get(), alpha);
    for (const SDL_GPUTextureFormat fmt :
         {SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB,
          SDL_GPU_TEXTUREFORMAT_R10G10B10A2_UNORM}) {
      CAPTURE(fmt);
      if (!SDL_GPUTextureSupportsFormat(f.device, fmt, SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET)) {
        MESSAGE("the device has no target of this format: not checked");
        continue;
      }
      const std::vector<std::uint8_t> text = f.renderList(s.text, fmt, {0, 0, 0, 1}, kSize, kSize);
      const std::vector<std::uint8_t> image = f.renderList(s.image, fmt, {0, 0, 0, 1}, kSize, kSize);
      CHECK(text == image);
      if (fmt == SDL_GPU_TEXTUREFORMAT_R10G10B10A2_UNORM || alpha != 255) continue;
      const auto p = f.px(text, HandScene::kPixelX, HandScene::kPixelY);
      for (std::size_t c = 0; c < 3; ++c) CHECK(std::abs(p[c] - s.expected(c)) <= 1);
    }
  }
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("a colour glyph looks as the plain image of it on a float target") {
  GpuFixture f;
  constexpr int kSize = HandScene::kSize;
  for (const std::uint8_t alpha : {std::uint8_t{255}, std::uint8_t{128}}) {
    CAPTURE(alpha);
    const HandScene s(f.renderer.get(), alpha);
    constexpr auto kFloat = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
    CHECK(f.renderScaled(s.text, kFloat, 2.5f, {0, 0, 0, 1}, kSize, kSize) ==
          f.renderScaled(s.image, kFloat, 2.5f, {0, 0, 0, 1}, kSize, kSize));
  }
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("a scaled colour glyph has no fringe") {
  GpuFixture f;
  constexpr int kSize = ScaledScene::kSize;
  for (const bool hand : {false, true}) {
    CAPTURE(hand);
    // One at a time: two contexts give their textures the same ids.
    const ScaledScene s =
        hand ? ScaledScene(f.renderer.get(), wb::test::greyHand(), wb::test::kHand, {128, 128, 128, 255})
             : ScaledScene(f.renderer.get(), wb::test::colorFont(wb::test::kCbdt), wb::test::kSquare,
                           {30, 136, 229, 255});
    if (hand && !s.drawn) continue;  // no COLR glyphs in this build
    REQUIRE(s.drawn);
    for (const SDL_GPUTextureFormat fmt :
         {SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB}) {
      CAPTURE(fmt);
      s.check(f.renderList(s.list, fmt, {0, 0, 0, 1}, kSize, kSize),
               fmt == SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB);
    }
  }
  CHECK(f.gpuWarnings == 0);
}
#endif
