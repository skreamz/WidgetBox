#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <initializer_list>
#include <limits>
#include <memory>
#include <vector>

#include "float_texels.hpp"
#include "gpu_support.hpp"
#if defined(WB_SDL3_HAS_TEXT) && WB_SDL3_HAS_TEXT
#include "widgetbox/text.hpp"
#endif

using wb::sdl3::test::GpuFixture;
using wb::sdl3::test::pxNear;
using wb::sdl3::test::Px;

namespace {

constexpr wb::Rect kFull{0, 0, 64, 64};
constexpr wb::Rect kUnitUv{0, 0, 1, 1};

std::vector<std::byte> bytes(std::initializer_list<int> v) {
  std::vector<std::byte> out;
  for (int b : v) out.push_back(static_cast<std::byte>(b));
  return out;
}

}  // namespace

#define WB_CHECK_PX(actual, expected, tolerance) \
  CHECK_MESSAGE(pxNear((actual), (expected), (tolerance)), "got " << (actual) << ", want " << (expected))

TEST_CASE("solid fill: exact colour inside, clear colour outside") {
  GpuFixture f;
  wb::DrawList dl;
  wb::Painter p(dl, 1, kFull);
  p.fillRect({8, 8, 16, 16}, {255, 0, 0, 255});
  const auto img = f.renderList(dl);
  CHECK(f.px(img, 10, 10) == Px{255, 0, 0, 255});
  CHECK(f.px(img, 30, 30) == Px{0, 0, 0, 255});
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("a gradient fill interpolates its corner colours") {
  GpuFixture f;
  wb::DrawList dl;
  wb::Painter p(dl, 1, kFull);
  // Red on the left, blue on the right: adjacent corners equal, so the ramp is exact.
  p.fillGradient(kFull, {255, 0, 0, 255}, {0, 0, 255, 255}, {255, 0, 0, 255}, {0, 0, 255, 255});
  const auto img = f.renderList(dl);
  WB_CHECK_PX(f.px(img, 0, 32), (Px{251, 0, 4, 255}), 4);
  WB_CHECK_PX(f.px(img, 63, 32), (Px{4, 0, 251, 255}), 4);
  WB_CHECK_PX(f.px(img, 32, 10), (Px{126, 0, 129, 255}), 4);
  WB_CHECK_PX(f.px(img, 32, 54), (Px{126, 0, 129, 255}), 4);
  // Transparent to opaque black over white: white at the top, black at the bottom.
  wb::DrawList dl2;
  wb::Painter q(dl2, 1, kFull);
  q.fillRect(kFull, {255, 255, 255, 255});
  q.fillGradient(kFull, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 255}, {0, 0, 0, 255});
  const auto img2 = f.renderList(dl2);
  CHECK(f.px(img2, 32, 0)[0] >= 248);
  CHECK(f.px(img2, 32, 63)[0] <= 8);
  WB_CHECK_PX(f.px(img2, 32, 32), (Px{126, 126, 126, 255}), 6);
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("50 percent white over black blends to 128") {
  GpuFixture f;
  wb::DrawList dl;
  wb::Painter p(dl, 1, kFull);
  p.fillRect(kFull, {255, 255, 255, 128});
  const auto img = f.renderList(dl);
  WB_CHECK_PX(f.px(img, 32, 32), (Px{128, 128, 128, 255}), 1);
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("rounded rect: centre opaque, the pixel outside the arc keeps the clear colour") {
  GpuFixture f;
  wb::DrawList dl;
  wb::Painter p(dl, 1, kFull);
  p.fillRoundedRect({8, 8, 48, 48}, 12, {255, 255, 255, 255});
  const auto img = f.renderList(dl);
  CHECK(f.px(img, 32, 32) == Px{255, 255, 255, 255});
  CHECK(f.px(img, 8, 8)[0] <= 8);    // 4 px outside the arc
  CHECK(f.px(img, 32, 10)[0] >= 250);  // 2 px inside the straight top edge
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("R8 coverage texture tints by the vertex colour") {
  GpuFixture f;
  f.renderer->createTexture(wb::TextureId{2}, {2, 1, wb::PixelFormat::R8}, bytes({255, 128}));
  wb::DrawList dl;
  wb::Painter p(dl, 1, kFull);
  // Zero-width uv rects at the texel centres sample each texel exactly, even with linear filtering.
  const wb::Rect dst[]{{0, 0, 32, 64}, {32, 0, 32, 64}};
  const wb::Rect uv[]{{0.25f, 0, 0, 1}, {0.75f, 0, 0, 1}};
  p.glyphs(wb::TextureId{2}, dst, uv, {255, 0, 0, 255});
  const auto img = f.renderList(dl);
  WB_CHECK_PX(f.px(img, 16, 32), (Px{255, 0, 0, 255}), 2);
  WB_CHECK_PX(f.px(img, 48, 32), (Px{128, 0, 0, 255}), 2);
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("RGBA8 straight-alpha texture is premultiplied on upload") {
  GpuFixture f;
  f.renderer->createTexture(wb::TextureId{2}, {1, 1, wb::PixelFormat::RGBA8}, bytes({255, 0, 0, 128}));
  wb::DrawList dl;
  wb::Painter p(dl, 1, kFull);
  p.image(wb::TextureId{2}, kFull, kUnitUv);
  const auto img = f.renderList(dl);
  WB_CHECK_PX(f.px(img, 32, 32), (Px{128, 0, 0, 255}), 2);
  CHECK(f.gpuWarnings == 0);
}

// Controller ruling (Task 5): draws whose texture is unknown or Invalid are skipped, not drawn
// with the white texture.
TEST_CASE("Textured with an unknown texture is skipped and later draws still render") {
  GpuFixture f;
  wb::DrawList dl;
  wb::Painter p(dl, 1, kFull);
  p.image(wb::TextureId{99}, {0, 0, 32, 64}, kUnitUv, {0, 255, 0, 255});
  p.fillRect({32, 0, 32, 64}, {0, 0, 255, 255});
  const auto img = f.renderList(dl);
  CHECK(f.px(img, 16, 32) == Px{0, 0, 0, 255});
  CHECK(f.px(img, 48, 32) == Px{0, 0, 255, 255});
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("SdfText: distance 1 is opaque, 0 is clear, the 0.5 crossing is a sharp edge") {
  GpuFixture f;
  auto sdf = [&](wb::TextureId id) {
    wb::DrawList dl;
    wb::Painter p(dl, 1, kFull);
    p.glyphs(id, {&kFull, 1}, {&kUnitUv, 1}, {255, 255, 255, 255}, wb::Effect::SdfText);
    return f.renderList(dl);
  };
  f.renderer->createTexture(wb::TextureId{2}, {1, 1, wb::PixelFormat::R8}, bytes({255}));
  f.renderer->createTexture(wb::TextureId{3}, {1, 1, wb::PixelFormat::R8}, bytes({0}));
  f.renderer->createTexture(wb::TextureId{4}, {2, 1, wb::PixelFormat::R8}, bytes({0, 255}));
  CHECK(f.px(sdf(wb::TextureId{2}), 32, 32)[0] == 255);
  CHECK(f.px(sdf(wb::TextureId{3}), 32, 32)[0] == 0);
  // Linear filtering stretches the 0 -> 1 ramp over the middle 32 px; 0.5 is at x = 32.
  const auto ramp = sdf(wb::TextureId{4});
  CHECK(f.px(ramp, 24, 32)[0] <= 8);
  CHECK(f.px(ramp, 40, 32)[0] >= 247);
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("shadow matches the analytic blurred rect") {
  GpuFixture f;
  const SDL_FColor white{1, 1, 1, 1};
  wb::DrawList dl;
  wb::Painter p(dl, 1, kFull);
  p.shadow({16, 16, 32, 32}, 0, 8, {0, 0}, {0, 0, 0, 255});
  const auto img = f.renderList(dl, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, white);
  CHECK(std::abs(f.px(img, 16, 32)[0] - 115) <= 4);
  CHECK(std::abs(f.px(img, 15, 32)[0] - 140) <= 4);
  CHECK(f.px(img, 4, 32)[0] >= 252);
  CHECK(f.px(img, 32, 32)[0] <= 2);
  CHECK(std::abs(f.px(img, 16, 16)[0] - 178) <= 4);

  wb::DrawList rounded;
  wb::Painter q(rounded, 1, kFull);
  q.shadow({16, 16, 32, 32}, 8, 8, {0, 0}, {0, 0, 0, 255});
  const auto img2 = f.renderList(rounded, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, white);
  CHECK(std::abs(f.px(img2, 16, 16)[0] - 204) <= 4);
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("shadow with blur 0 is a crisp rect without NaN") {
  GpuFixture f;
  wb::DrawList dl;
  wb::Painter p(dl, 1, kFull);
  p.shadow({16, 16, 32, 32}, 0, 0, {0, 0}, {0, 0, 0, 255});
  const auto img = f.renderList(dl, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, {1, 1, 1, 1});
  CHECK(f.px(img, 32, 32)[0] <= 1);
  CHECK(f.px(img, 13, 32)[0] == 255);
  CHECK(f.px(img, 15, 32)[0] == 255);  // the quad is not expanded
  // The shader floors sigma at 0.5 px: the first pixel inside the edge is 255 * (1 - 0.840) = 41,
  // the next one is already solid.
  CHECK(std::abs(f.px(img, 16, 32)[0] - 41) <= 4);
  CHECK(f.px(img, 17, 32)[0] <= 2);
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("scissor rounds a fractional clip outward") {
  GpuFixture f;
  wb::DrawList dl;
  wb::Painter p(dl, 1, kFull);
  p.pushClip({10.5f, 10.5f, 20, 20});
  p.fillRect(kFull, {255, 255, 255, 255});
  const auto img = f.renderList(dl);
  CHECK(f.px(img, 10, 10)[0] == 255);
  CHECK(f.px(img, 9, 9)[0] == 0);
  CHECK(f.px(img, 30, 30)[0] == 255);
  CHECK(f.px(img, 31, 31)[0] == 0);
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("a clip larger than the target is clamped") {
  GpuFixture f;
  wb::DrawList dl;
  wb::Painter p(dl, 1, {-50, -50, 500, 500});
  p.pushClip({-50, -50, 500, 500});
  p.fillRect({-50, -50, 500, 500}, {255, 255, 255, 255});
  REQUIRE_FALSE(dl.commands.empty());
  CHECK(dl.commands.back().clip.w > 64);  // the painter passes the oversized clip through
  const auto img = f.renderList(dl);
  CHECK(f.px(img, 0, 0) == Px{255, 255, 255, 255});
  CHECK(f.px(img, 63, 63) == Px{255, 255, 255, 255});
  CHECK(f.gpuWarnings == 0);
}

// Contract (backend.hpp): an sRGB target blends in linear space, so opaque colours match a UNORM
// target but translucent ones do not.
TEST_CASE("an sRGB target stores the same encoded colour") {
  GpuFixture f;
  wb::DrawList opaque;
  wb::Painter p(opaque, 1, kFull);
  p.fillRect(kFull, {128, 128, 128, 255});
  const auto img = f.renderList(opaque, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB);
  WB_CHECK_PX(f.px(img, 32, 32), (Px{128, 128, 128, 255}), 1);

  // 50% white over black: linear 0.502 re-encodes to sRGB 0.737 = 188 (a UNORM target reads 128).
  wb::DrawList translucent;
  wb::Painter q(translucent, 1, kFull);
  q.fillRect(kFull, {255, 255, 255, 128});
  const auto img2 = f.renderList(translucent, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB);
  WB_CHECK_PX(f.px(img2, 32, 32), (Px{188, 188, 188, 255}), 1);
  CHECK(f.gpuWarnings == 0);
}

namespace {

// White, sRGB 128, 50 % white and an image of white, a quadrant each.
wb::DrawList whiteGreyHalfImage() {
  wb::DrawList dl;
  wb::Painter p(dl, 1, kFull);
  p.fillRect({0, 0, 32, 32}, {255, 255, 255, 255});
  p.fillRect({32, 0, 32, 32}, {128, 128, 128, 255});
  p.fillRect({0, 32, 32, 32}, {255, 255, 255, 128});
  p.image(wb::TextureId{2}, {32, 32, 32, 32}, kUnitUv);
  return dl;
}

}  // namespace

TEST_CASE("a float target gets linear light") {
  GpuFixture f;
  f.renderer->createTexture(wb::TextureId{2}, {1, 1, wb::PixelFormat::RGBA8}, bytes({255, 255, 255, 255}));
  const wb::DrawList dl = whiteGreyHalfImage();
  struct Format {
    SDL_GPUTextureFormat format;
    wb::test::FloatTexel texel;
    float step;  // how finely it holds a value below 1, relative to the value
  };
  for (const Format& fmt : {Format{SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, wb::test::FloatTexel::Rgba16, 0.001f},
                            Format{SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT, wb::test::FloatTexel::Rgba32, 0.f},
                            Format{SDL_GPU_TEXTUREFORMAT_R11G11B10_UFLOAT, wb::test::FloatTexel::Rg11b10, 0.032f}}) {
    CAPTURE(fmt.format);
    if (!SDL_GPUTextureSupportsFormat(f.device, fmt.format, SDL_GPU_TEXTURETYPE_2D,
                                      SDL_GPU_TEXTUREUSAGE_COLOR_TARGET)) {
      MESSAGE("the device has no target of this format: not checked");
      continue;
    }
    for (const float white : {1.f, 2.5f}) {
      CAPTURE(white);
      const auto img = f.renderScaled(dl, fmt.format, white);
      const auto at = [&](std::size_t x, std::size_t y) { return wb::test::floatTexel(img, fmt.texel, y * 64 + x); };
      const auto near = [&](float got, float want) { return std::abs(got - want) <= (0.001f + want * fmt.step); };
      for (std::size_t c = 0; c < 3; ++c) {
        CAPTURE(c);
        // Near, not equal: a software driver's pow(1, 2.4) need not be exactly 1.
        CHECK_MESSAGE(near(at(16, 16)[c], white), "white " << at(16, 16)[c]);
        CHECK_MESSAGE(near(at(48, 16)[c], 0.2159f * white), "grey " << at(48, 16)[c]);
        // Alpha 128 of 255, blended over black in linear light.
        CHECK_MESSAGE(near(at(16, 48)[c], 128.f / 255.f * white), "half " << at(16, 48)[c]);
        CHECK_MESSAGE(near(at(48, 48)[c], white), "image " << at(48, 48)[c]);
      }
      CHECK(at(16, 16)[3] == 1.f);
    }
  }
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("a white scale that is no scale is 1") {
  GpuFixture f;
  f.renderer->createTexture(wb::TextureId{2}, {1, 1, wb::PixelFormat::RGBA8}, bytes({255, 255, 255, 255}));
  const wb::DrawList dl = whiteGreyHalfImage();
  constexpr auto kFloat = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
  const auto one = f.renderScaled(dl, kFloat, 1.f);
  CHECK(wb::test::floatTexel(one, wb::test::FloatTexel::Rgba16, 16 * 64 + 16)[0] == doctest::Approx(1.f).epsilon(0.002));
  for (const float white : {0.f, -2.f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()}) {
    CAPTURE(white);
    CHECK(f.renderScaled(dl, kFloat, white) == one);
  }
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("the white scale does nothing on UNORM and _SRGB") {
  GpuFixture f;
  f.renderer->createTexture(wb::TextureId{2}, {1, 1, wb::PixelFormat::RGBA8}, bytes({255, 255, 255, 255}));
  wb::DrawList dl;
  {
    wb::Painter p(dl, 1, kFull);
    p.fillRect({0, 0, 64, 32}, {200, 100, 50, 255});
    p.image(wb::TextureId{2}, {32, 32, 32, 32}, kUnitUv);
    p.beginLayer(wb::Effects{.isolate = true}, {8, 8, 32, 32}, 1);
    p.fillRoundedRect({8, 8, 32, 32}, 6, {128, 128, 128, 200});
    p.endLayer();
    p.backdrop(wb::BackdropBlur{.radius = 4}, {24, 24, 32, 32}, 4);
  }
  for (const SDL_GPUTextureFormat fmt :
       {SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB}) {
    CAPTURE(fmt);
    const auto plain = f.renderList(dl, fmt);
    CHECK(f.px(plain, 2, 2) == Px{200, 100, 50, 255});
    CHECK(f.renderScaled(dl, fmt, 2.5f) == plain);
  }
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("texture uploads made between frames reach the GPU before the draw") {
  GpuFixture f;
  f.renderer->createTexture(wb::TextureId{2}, {2, 1, wb::PixelFormat::RGBA8},
                            bytes({255, 0, 0, 255, 255, 0, 0, 255}));
  wb::DrawList dl;
  wb::Painter p(dl, 1, kFull);
  const wb::Rect dst[]{{0, 0, 32, 64}, {32, 0, 32, 64}};
  const wb::Rect uv[]{{0.25f, 0, 0, 1}, {0.75f, 0, 0, 1}};
  for (int i = 0; i < 2; ++i) p.image(wb::TextureId{2}, dst[i], uv[i]);

  const auto first = f.renderList(dl);
  CHECK(f.px(first, 16, 32) == Px{255, 0, 0, 255});
  CHECK(f.px(first, 48, 32) == Px{255, 0, 0, 255});

  f.renderer->updateTexture(wb::TextureId{2}, 1, 0, 1, 1, bytes({0, 0, 255, 255}));  // partial
  const auto second = f.renderList(dl);
  CHECK(f.px(second, 16, 32) == Px{255, 0, 0, 255});
  CHECK(f.px(second, 48, 32) == Px{0, 0, 255, 255});

  f.renderer->updateTexture(wb::TextureId{2}, 0, 0, 2, 1, bytes({0, 255, 0, 255, 0, 255, 0, 255}));  // full
  const auto third = f.renderList(dl);
  CHECK(f.px(third, 16, 32) == Px{0, 255, 0, 255});
  CHECK(f.px(third, 48, 32) == Px{0, 255, 0, 255});
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("a full-texture update after a draw does not change the earlier frame") {
  GpuFixture f;
  f.ensureWhite();
  f.renderer->createTexture(wb::TextureId{2}, {1, 1, wb::PixelFormat::RGBA8}, bytes({255, 0, 0, 255}));
  wb::DrawList dl;
  wb::Painter p(dl, 1, kFull);
  p.image(wb::TextureId{2}, kFull, kUnitUv);
  const wb::FrameOutput fo = GpuFixture::frame(dl);
  const auto fmt = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
  SDL_GPUTexture* a = f.makeTarget();
  SDL_GPUTexture* b = f.makeTarget();

  SDL_GPUCommandBuffer* cmd1 = f.acquire();
  f.renderer->beginFrame(cmd1);
  f.renderer->setTarget(wb::WindowId{1}, GpuFixture::target(a, fmt, 64, 64, true));
  f.renderer->render({&fo, 1});
  SDL_GPUFence* fence1 = f.submit(cmd1);  // not waited on

  f.renderer->updateTexture(wb::TextureId{2}, 0, 0, 1, 1, bytes({0, 0, 255, 255}));
  SDL_GPUCommandBuffer* cmd2 = f.acquire();
  f.renderer->beginFrame(cmd2);
  f.renderer->setTarget(wb::WindowId{1}, GpuFixture::target(b, fmt, 64, 64, true));
  f.renderer->render({&fo, 1});
  SDL_GPUFence* fence2 = f.submit(cmd2);

  f.wait(fence1);
  f.wait(fence2);
  CHECK(f.px(f.download(a), 32, 32) == Px{255, 0, 0, 255});
  CHECK(f.px(f.download(b), 32, 32) == Px{0, 0, 255, 255});
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("render without beginFrame records nothing and keeps uploads queued") {
  GpuFixture f;
  wb::DrawList green;
  wb::Painter g(green, 1, kFull);
  g.fillRect(kFull, {0, 255, 0, 255});
  const auto fmt = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
  SDL_GPUTexture* a = f.makeTarget();
  {
    f.ensureWhite();
    SDL_GPUCommandBuffer* cmd = f.acquire();
    f.renderer->beginFrame(cmd);
    f.renderer->setTarget(wb::WindowId{1}, GpuFixture::target(a, fmt, 64, 64, true));
    const wb::FrameOutput fo = GpuFixture::frame(green);
    f.renderer->render({&fo, 1});
    f.wait(f.submit(cmd));
  }

  f.renderer->createTexture(wb::TextureId{2}, {1, 1, wb::PixelFormat::RGBA8}, bytes({255, 0, 0, 255}));
  wb::DrawList red;
  wb::Painter r(red, 1, kFull);
  r.image(wb::TextureId{2}, kFull, kUnitUv);
  const wb::FrameOutput fo = GpuFixture::frame(red);
  // No beginFrame: nothing is recorded, and the target set here is dropped.
  f.renderer->setTarget(wb::WindowId{1}, GpuFixture::target(a, fmt, 64, 64, true, {0, 0, 1, 1}));
  f.renderer->render({&fo, 1});
  {
    SDL_GPUCommandBuffer* cmd = f.acquire();
    f.renderer->beginFrame(cmd);
    f.renderer->render({&fo, 1});  // window 1 has no target now
    f.wait(f.submit(cmd));
  }
  CHECK(f.px(f.download(a), 32, 32) == Px{0, 255, 0, 255});

  // The texture upload queued before the skipped render still lands.
  CHECK(f.px(f.renderList(red), 32, 32) == Px{255, 0, 0, 255});
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("a window without a target is skipped, and targets are consumed by render") {
  GpuFixture f;
  f.ensureWhite();
  const auto fmt = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
  SDL_GPUTexture* a = f.makeTarget();
  SDL_GPUTexture* b = f.makeTarget();
  wb::DrawList white, blue;
  wb::Painter pw(white, 1, kFull);
  pw.fillRect(kFull, {255, 255, 255, 255});
  wb::Painter pb(blue, 1, kFull);
  pb.fillRect(kFull, {0, 0, 255, 255});

  // Clear both targets to black.
  SDL_GPUCommandBuffer* cmd = f.acquire();
  f.renderer->beginFrame(cmd);
  const wb::DrawList empty;
  const wb::FrameOutput clears[]{GpuFixture::frame(empty, wb::WindowId{1}),
                                 GpuFixture::frame(empty, wb::WindowId{2})};
  f.renderer->setTarget(wb::WindowId{1}, GpuFixture::target(a, fmt, 64, 64, true));
  f.renderer->setTarget(wb::WindowId{2}, GpuFixture::target(b, fmt, 64, 64, true));
  f.renderer->render(clears);
  f.wait(f.submit(cmd));

  // Only window 1 has a target: window 2's draw list goes nowhere.
  const wb::FrameOutput frames[]{GpuFixture::frame(white, wb::WindowId{1}),
                                 GpuFixture::frame(blue, wb::WindowId{2})};
  cmd = f.acquire();
  f.renderer->beginFrame(cmd);
  f.renderer->setTarget(wb::WindowId{1}, GpuFixture::target(a, fmt, 64, 64, false));
  f.renderer->render(frames);
  f.wait(f.submit(cmd));
  CHECK(f.px(f.download(a), 32, 32) == Px{255, 255, 255, 255});
  CHECK(f.px(f.download(b), 32, 32) == Px{0, 0, 0, 255});

  // The next frame has no targets: nothing is drawn into a or b.
  const wb::FrameOutput blueEverywhere[]{GpuFixture::frame(blue, wb::WindowId{1}),
                                         GpuFixture::frame(blue, wb::WindowId{2})};
  cmd = f.acquire();
  f.renderer->beginFrame(cmd);
  f.renderer->render(blueEverywhere);
  f.wait(f.submit(cmd));
  CHECK(f.px(f.download(a), 32, 32) == Px{255, 255, 255, 255});
  CHECK(f.px(f.download(b), 32, 32) == Px{0, 0, 0, 255});
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("an empty draw list draws nothing, and a zero-size clearing target is cleared without geometry") {
  GpuFixture f;
  f.ensureWhite();
  const auto fmt = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
  SDL_GPUTexture* a = f.makeTarget();
  wb::DrawList green;
  wb::Painter g(green, 1, kFull);
  g.fillRect(kFull, {0, 255, 0, 255});
  const wb::DrawList empty;

  auto renderOne = [&](const wb::DrawList& dl, const wb::sdl3::RenderTarget& t) {
    SDL_GPUCommandBuffer* cmd = f.acquire();
    f.renderer->beginFrame(cmd);
    f.renderer->setTarget(wb::WindowId{1}, t);
    const wb::FrameOutput fo = GpuFixture::frame(dl);
    f.renderer->render({&fo, 1});
    f.wait(f.submit(cmd));
  };

  renderOne(green, GpuFixture::target(a, fmt, 64, 64, true));
  renderOne(empty, GpuFixture::target(a, fmt, 64, 64, false));  // loads and draws nothing
  CHECK(f.px(f.download(a), 32, 32) == Px{0, 255, 0, 255});

  wb::DrawList red;
  wb::Painter r(red, 1, kFull);
  r.fillRect(kFull, {255, 0, 0, 255});
  renderOne(red, GpuFixture::target(nullptr, fmt, 64, 64, true));  // no texture: nothing to touch
  CHECK(f.px(f.download(a), 32, 32) == Px{0, 255, 0, 255});
  // A degenerate size draws no geometry, but the clearing target is still cleared (an acquired
  // swapchain image must never be presented without a render pass).
  renderOne(red, GpuFixture::target(a, fmt, 0, 64, true, {0, 0, 1, 1}));  // zero width
  CHECK(f.px(f.download(a), 32, 32) == Px{0, 0, 255, 255});
  renderOne(green, GpuFixture::target(a, fmt, 64, 64, true));
  renderOne(red, GpuFixture::target(a, fmt, 64, 0, true, {1, 0, 0, 1}));  // zero height
  CHECK(f.px(f.download(a), 32, 32) == Px{255, 0, 0, 255});
  renderOne(green, GpuFixture::target(a, fmt, 64, 64, true));
  renderOne(red, GpuFixture::target(a, fmt, 0, 0, false));  // zero size, no clear: untouched
  CHECK(f.px(f.download(a), 32, 32) == Px{0, 255, 0, 255});

  // A null draw list and a FrameOutput with a zero pixel size are tolerated too.
  SDL_GPUCommandBuffer* cmd = f.acquire();
  f.renderer->beginFrame(cmd);
  f.renderer->setTarget(wb::WindowId{1}, GpuFixture::target(a, fmt, 64, 64, false));
  const wb::FrameOutput odd[]{{wb::WindowId{1}, {0, 0}, 1, nullptr}};
  f.renderer->render(odd);
  f.wait(f.submit(cmd));
  CHECK(f.px(f.download(a), 32, 32) == Px{0, 255, 0, 255});

  // An empty list on a clearing target still clears it.
  renderOne(empty, GpuFixture::target(a, fmt, 64, 64, true, {0, 0, 1, 1}));
  CHECK(f.px(f.download(a), 32, 32) == Px{0, 0, 255, 255});
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("destroyTexture releases the GPU texture and its pending uploads") {
  GpuFixture f;
  f.ensureWhite();
  const std::size_t base = f.renderer->textureCount();
  f.renderer->createTexture(wb::TextureId{2}, {1, 1, wb::PixelFormat::RGBA8}, bytes({255, 0, 0, 255}));
  f.renderer->updateTexture(wb::TextureId{2}, 0, 0, 1, 1, bytes({0, 255, 0, 255}));
  CHECK(f.renderer->hasTexture(wb::TextureId{2}));
  CHECK(f.renderer->textureCount() == base + 1);

  f.renderer->destroyTexture(wb::TextureId{2});
  CHECK_FALSE(f.renderer->hasTexture(wb::TextureId{2}));
  CHECK(f.renderer->textureCount() == base);
  f.renderer->destroyTexture(wb::TextureId{2});  // unknown ids are ignored
  f.renderer->updateTexture(wb::TextureId{2}, 0, 0, 1, 1, bytes({0, 255, 0, 255}));
  CHECK(f.renderer->textureCount() == base);

  // The frame neither uploads into the released texture (validation would flag it) nor draws it.
  wb::DrawList dl;
  wb::Painter p(dl, 1, kFull);
  p.image(wb::TextureId{2}, kFull, kUnitUv);
  CHECK(f.px(f.renderList(dl), 32, 32) == Px{0, 0, 0, 255});
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("a shadow rotated 90 degrees by a Painter transform is the rotated shadow") {
  GpuFixture f;
  const wb::Rect r{12, 27, 40, 10};  // 40 x 10, centred on (32, 32)
  const wb::Vec2 c = r.center();
  wb::DrawList plain;
  {
    wb::Painter p(plain, 1, kFull);
    p.shadow(r, 0, 4, {0, 0}, {255, 255, 255, 255});
  }
  wb::DrawList turned;
  {
    wb::Painter p(turned, 1, kFull);
    p.pushTransform(wb::Affine2::translation(c) * wb::Affine2::rotation(90) *
                    wb::Affine2::translation({-c.x, -c.y}));
    p.shadow(r, 0, 4, {0, 0}, {255, 255, 255, 255});
  }
  const auto a = f.renderList(plain);
  const auto b = f.renderList(turned);
  const Px right = f.px(a, 44, 32);
  CHECK(right[0] > 128);  // inside the unrotated shadow
  WB_CHECK_PX(f.px(b, 32, 44), right, 1);
  const Px outside = f.px(b, 44, 32);
  CHECK(outside[0] <= 2);
  CHECK(outside[1] <= 2);
  CHECK(outside[2] <= 2);
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("createBorrowing rejects a null device") {
  GpuFixture f;
  CHECK(wb::sdl3::Renderer::createBorrowing(nullptr) == nullptr);
  CHECK_FALSE(f.renderer->owning());
  CHECK(f.renderer->device() == f.device);
}

#if defined(WB_SDL3_HAS_TEXT) && WB_SDL3_HAS_TEXT
TEST_CASE("a real glyph renders through Context, wb::text and the renderer") {
  GpuFixture f;
  wb::Context ctx;
  auto theme = std::make_shared<wb::Theme>(ctx.theme());
  theme->rule({"Label"}, {.foreground = wb::Color{255, 255, 255, 255}, .fontSize = 32});
  ctx.setTheme(theme);
  ctx.setRenderer(f.renderer.get());
  wb::text::install(ctx);
  auto& w = ctx.createWindow({.size{64, 64}});
  auto& label = w.root().add<wb::Label>("H");
  ctx.update(0);

  const auto fmt = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
  SDL_GPUTexture* t = f.makeTarget();
  SDL_GPUCommandBuffer* cmd = f.acquire();
  f.renderer->beginFrame(cmd);
  f.renderer->setTarget(w.id(), GpuFixture::target(t, fmt, 64, 64, true));
  ctx.render();
  f.wait(f.submit(cmd));
  const auto img = f.download(t);

  const wb::Rect b = label.bounds();
  REQUIRE(b.w > 0);
  int brightest = 0;
  for (int y = static_cast<int>(b.y); y < static_cast<int>(b.y + b.h) && y < 64; ++y)
    for (int x = static_cast<int>(b.x); x < static_cast<int>(b.x + b.w) && x < 64; ++x)
      brightest = std::max(brightest, f.px(img, x, y)[0]);
  CHECK(brightest >= 250);
  CHECK(f.px(img, 63, 63) == Px{0, 0, 0, 255});
  CHECK(f.gpuWarnings == 0);
}
#endif
