#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "float_texels.hpp"
#include "gpu_support.hpp"
#include "renderer_access.hpp"
#include "shaders.hpp"
#include "widgetbox/detail/effect_plan.hpp"
#include "widgetbox/effects.hpp"
#include "widgetbox/painter.hpp"

// Effects on the SDL3 renderer (3c): analytic checks of every built-in effect on a 128 x 128
// RGBA8_UNORM target, the layer cache, the plain-content fallback and the pipeline budget. Each
// list is painted with a Painter of its own (time 0); a case that needs another time sets
// LayerFx::time in the list, as Context::paintWindow would.

using wb::sdl3::test::GpuFixture;
using wb::sdl3::test::Px;
using wb::sdl3::test::pxNear;

namespace wb::sdl3::test {
// tests/shaders/hash_noise.frag, embedded by tests/CMakeLists.txt.
extern const unsigned char hash_noise_frag_spv[];
extern const std::size_t hash_noise_frag_spv_size;
extern const unsigned char hash_noise_frag_dxil[];
extern const std::size_t hash_noise_frag_dxil_size;
extern const unsigned char hash_noise_frag_msl[];
extern const std::size_t hash_noise_frag_msl_size;
}  // namespace wb::sdl3::test

namespace {

constexpr auto kFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
constexpr int kSize = 128;
constexpr wb::Color kWhite{255, 255, 255, 255};
constexpr SDL_FColor kClear{0, 0, 0, 0};
constexpr SDL_FColor kBlack{0, 0, 0, 1};

using Image = std::vector<std::uint8_t>;

#define WB_CHECK_PX(actual, expected, tolerance) \
  CHECK_MESSAGE(pxNear((actual), (expected), (tolerance)), "got " << (actual) << ", want " << (expected))

Image render(GpuFixture& f, const wb::DrawList& dl, SDL_FColor clear = kClear) {
  return f.renderList(dl, kFormat, clear, kSize, kSize);
}

// The layout-unit viewport of a 128 px target at `scale`.
wb::Rect viewport(float scale) { return {0, 0, kSize / scale, kSize / scale}; }

// The largest per-channel difference between two images of the same size, and where.
struct Diff {
  int max = 0;
  int x = 0, y = 0;
};
Diff diff(const Image& a, const Image& b) {
  Diff d;
  for (std::size_t i = 0; i < a.size() && i < b.size(); ++i) {
    const int v = std::abs(int(a[i]) - int(b[i]));
    if (v > d.max) {
      d.max = v;
      d.x = static_cast<int>((i / 4) % kSize);
      d.y = static_cast<int>((i / 4) / kSize);
    }
  }
  return d;
}

using Stats = wb::sdl3::Renderer::Stats;

// A mixed scene filling most of the viewport `s` layout units wide: opaque, translucent,
// anti-aliased, gradient and shadow primitives, translucent draws overlapping each other.
void scene(wb::Painter& p, float s) {
  const auto at = [s](float x, float y, float w, float h) { return wb::Rect{x * s, y * s, w * s, h * s}; };
  p.fillRect(at(0.05f, 0.05f, 0.4f, 0.3f), {200, 40, 40, 255});
  p.fillRoundedRect(at(0.2f, 0.2f, 0.5f, 0.4f), 0.07f * s, {40, 160, 230, 200});
  p.fillGradient(at(0.08f, 0.62f, 0.7f, 0.2f), {255, 255, 0, 255}, {0, 255, 255, 255}, {255, 0, 255, 128},
                 {0, 0, 0, 64});
  p.strokeRoundedRect(at(0.3f, 0.1f, 0.4f, 0.6f), 0.05f * s, 0.02f * s, {255, 255, 255, 180});
  p.shadow(at(0.55f, 0.55f, 0.2f, 0.15f), 0.03f * s, 0.05f * s, {0.02f * s, 0.03f * s}, {0, 0, 0, 160});
}

// A scene with no overlapping translucent draws (R22): opaque fills, anti-aliased edges of opaque
// shapes, coverage "glyphs" (an R8 atlas, as text draws) and one translucent shape, each over an
// opaque fill or the clear colour only, filling most of the viewport `s` layout units wide.
void crispScene(wb::Painter& p, float s, wb::TextureId glyphAtlas) {
  const auto at = [s](float x, float y, float w, float h) { return wb::Rect{x * s, y * s, w * s, h * s}; };
  p.fillRect(at(0.05f, 0.05f, 0.9f, 0.4f), {30, 40, 60, 255});
  p.fillRoundedRect(at(0.1f, 0.1f, 0.35f, 0.3f), 0.06f * s, {200, 40, 40, 255});
  p.strokeRoundedRect(at(0.52f, 0.08f, 0.38f, 0.32f), 0.05f * s, 0.02f * s, {240, 240, 240, 255});
  p.fillRoundedRect(at(0.6f, 0.16f, 0.22f, 0.16f), 0.04f * s, {40, 160, 230, 150});
  p.fillRoundedRect(at(0.1f, 0.55f, 0.3f, 0.35f), 0.08f * s, {40, 200, 90, 255});
  std::array<wb::Rect, 4> dst{}, uv{};
  for (std::size_t g = 0; g < dst.size(); ++g) {
      dst[g] = at(0.5f + 0.11f * static_cast<float>(g), 0.6f, 0.09f, 0.12f);
      uv[g] = {0, 0, 1, 1};
  }
  p.fillRect(at(0.47f, 0.55f, 0.5f, 0.25f), {250, 250, 245, 255});
  p.glyphs(glyphAtlas, dst, uv, {20, 20, 30, 255});
}

// An 8 x 8 R8 "glyph": coverage rising from 0 at the left to 255 at the right, with a hole.
std::vector<std::byte> glyphPixels() {
  std::vector<std::byte> px(64);
  for (int y = 0; y < 8; ++y)
    for (int x = 0; x < 8; ++x)
      px[static_cast<std::size_t>(y * 8 + x)] = static_cast<std::byte>(y == 4 && x > 2 ? 0 : x * 36 + 3);
  return px;
}

// A white 32 px square at (48, 48) through a layer with `fx`, at scale 1.
wb::DrawList squareWith(const wb::Effects& fx, wb::Color c = kWhite, wb::Rect r = {48, 48, 32, 32}) {
  wb::DrawList dl;
  wb::Painter p(dl, 1, viewport(1));
  p.beginLayer(fx, r, 1);
  p.fillRect(r, c);
  p.endLayer();
  return dl;
}

wb::DrawList plainSquare(wb::Color c = kWhite, wb::Rect r = {48, 48, 32, 32}) {
  wb::DrawList dl;
  wb::Painter p(dl, 1, viewport(1));
  p.fillRect(r, c);
  return dl;
}

// Vertical stripes 2 px wide, white on an opaque black background, over the whole target.
void stripes(wb::Painter& p) {
  p.fillRect({0, 0, kSize, kSize}, {0, 0, 0, 255});
  for (int x = 0; x < kSize; x += 4) p.fillRect({static_cast<float>(x), 0, 2, kSize}, kWhite);
}

// A texture usable both as a colour target and as a sampled scene image.
SDL_GPUTexture* makeSceneTexture(GpuFixture& f, SDL_GPUTextureFormat format = kFormat) {
  SDL_GPUTextureCreateInfo ti{};
  ti.type = SDL_GPU_TEXTURETYPE_2D;
  ti.format = format;
  ti.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
  ti.width = kSize;
  ti.height = kSize;
  ti.layer_count_or_depth = 1;
  ti.num_levels = 1;
  SDL_GPUTexture* t = SDL_CreateGPUTexture(f.device, &ti);
  REQUIRE_MESSAGE(t != nullptr, SDL_GetError());
  return t;
}

// Renders `dl` as window 1 into `target`, with `scene` as the target's scene image.
void renderInto(GpuFixture& f, const wb::DrawList& dl, SDL_GPUTexture* target, SDL_FColor clear,
                SDL_GPUTexture* scene = nullptr) {
  f.ensureWhite();
  SDL_GPUCommandBuffer* cmd = f.acquire();
  f.renderer->beginFrame(cmd);
  wb::sdl3::RenderTarget rt = GpuFixture::target(target, kFormat, kSize, kSize, true, clear);
  rt.sceneTexture = scene;
  f.renderer->setTarget(wb::WindowId{1}, rt);
  const wb::FrameOutput fo = GpuFixture::frame(dl, wb::WindowId{1}, kSize, kSize);
  f.renderer->render({&fo, 1});
  f.wait(f.submit(cmd));
}

}  // namespace

TEST_CASE("an isolate layer matches the plain drawing") {
  // No overlapping translucent draws: within 1 at every scale (R22, the crispness bar).
  GpuFixture f;
  const wb::TextureId atlas{40};
  const std::vector<std::byte> glyph = glyphPixels();
  f.renderer->createTexture(atlas, {8, 8, wb::PixelFormat::R8}, glyph);
  for (const float scale : {1.f, 1.5f, 2.f, 3.f}) {
    for (const SDL_FColor clear : {kClear, SDL_FColor{0.2f, 0.3f, 0.4f, 1.f}}) {
      CAPTURE(scale);
      CAPTURE(clear.a);
      const float s = kSize / scale;
      wb::DrawList plain, layered;
      {
        wb::Painter p(plain, scale, viewport(scale));
        crispScene(p, s, atlas);
      }
      {
        wb::Painter p(layered, scale, viewport(scale));
        p.beginLayer(wb::Effects{.isolate = true}, {0, 0, s, s}, 1);
        crispScene(p, s, atlas);
        p.endLayer();
      }
      REQUIRE(layered.layers.size() == 1);
      const Image a = render(f, plain, clear);
      const Stats before = f.renderer->stats();
      const Image b = render(f, layered, clear);
      const Stats after = f.renderer->stats();
      CHECK(after.layerPasses + after.layerCacheHits == before.layerPasses + before.layerCacheHits + 1);
      const Diff d = diff(a, b);
      CHECK_MESSAGE(d.max <= 1, "max difference " << d.max << " at " << d.x << ", " << d.y);
    }
  }
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("an isolate layer over overlapping translucent draws matches the plain drawing within 2") {
  // Overlapping translucent draws (R22): the plain drawing rounds every blend to 8 bits, the
  // layer (16-bit float, R19) rounds once at its composite, so they may differ by 2 there.
  GpuFixture f;
  for (const float scale : {1.f, 1.5f, 2.f, 3.f}) {
    for (const SDL_FColor clear : {kClear, SDL_FColor{0.2f, 0.3f, 0.4f, 1.f}}) {
      CAPTURE(scale);
      CAPTURE(clear.a);
      const float s = kSize / scale;
      wb::DrawList plain, layered;
      {
        wb::Painter p(plain, scale, viewport(scale));
        scene(p, s);
      }
      {
        wb::Painter p(layered, scale, viewport(scale));
        p.beginLayer(wb::Effects{.isolate = true}, {0, 0, s, s}, 1);
        scene(p, s);
        p.endLayer();
      }
      REQUIRE(layered.layers.size() == 1);
      const Image a = render(f, plain, clear);
      const Stats before = f.renderer->stats();
      const Image b = render(f, layered, clear);
      const Stats after = f.renderer->stats();
      CHECK(after.layerPasses + after.layerCacheHits == before.layerPasses + before.layerCacheHits + 1);
      const Diff d = diff(a, b);
      CHECK_MESSAGE(d.max <= 2, "max difference " << d.max << " at " << d.x << ", " << d.y);
    }
  }
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("an opaque layer composites onto an sRGB target in the target's encoding") {
  GpuFixture f;
  constexpr auto kSrgb = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB;
  const wb::Color c{200, 100, 50, 255};
  const Image plain = f.renderList(plainSquare(c), kSrgb, kBlack, kSize, kSize);
  const Image layered = f.renderList(squareWith(wb::Effects{.isolate = true}, c), kSrgb, kBlack, kSize, kSize);
  WB_CHECK_PX(f.px(layered, 64, 64), (Px{200, 100, 50, 255}), 1);
  CHECK(diff(plain, layered).max <= 1);
}

TEST_CASE("two windows' layers render in one frame") {
  GpuFixture f;
  f.ensureWhite();
  const wb::DrawList a = squareWith(wb::Effects{.spread = wb::SpreadEffect{.radius = 8}});
  const wb::DrawList b = squareWith(wb::Effects{.spread = wb::SpreadEffect{.color = {255, 0, 0, 255}, .radius = 8}},
                                    {0, 0, 255, 255});
  SDL_GPUTexture* ta = f.makeTarget(kFormat, kSize, kSize);
  SDL_GPUTexture* tb = f.makeTarget(kFormat, kSize, kSize);
  SDL_GPUCommandBuffer* cmd = f.acquire();
  f.renderer->beginFrame(cmd);
  f.renderer->setTarget(wb::WindowId{1}, GpuFixture::target(ta, kFormat, kSize, kSize, true, kClear));
  f.renderer->setTarget(wb::WindowId{2}, GpuFixture::target(tb, kFormat, kSize, kSize, true, kClear));
  const wb::FrameOutput frames[2]{GpuFixture::frame(a, wb::WindowId{1}, kSize, kSize),
                                  GpuFixture::frame(b, wb::WindowId{2}, kSize, kSize)};
  f.renderer->render(frames);
  f.wait(f.submit(cmd));
  const Image ia = f.download(ta, kSize, kSize);
  CHECK(f.px(ia, 64, 64) == Px{255, 255, 255, 255});
  const Px haloA = f.px(ia, 83, 64);
  CHECK(haloA[3] > 0);
  CHECK(haloA[0] == haloA[3]);  // white
  const Image ib = f.download(tb, kSize, kSize);
  CHECK(f.px(ib, 64, 64) == Px{0, 0, 255, 255});
  const Px haloB = f.px(ib, 83, 64);
  CHECK(haloB[3] > 0);
  CHECK(haloB[0] == haloB[3]);  // red
  CHECK(haloB[1] == 0);
  CHECK(f.renderer->stats().layerPasses == 2);  // one cache entry per window
}

TEST_CASE("group opacity composites once") {
  GpuFixture f;
  const auto paint = [](wb::DrawList& dl, bool isolate) {
    wb::Painter p(dl, 1, viewport(1));
    p.pushOpacity(0.5f);
    if (isolate) p.beginLayer(wb::Effects{.isolate = true}, {0, 0, kSize, kSize}, 1);
    p.fillRect({20, 20, 60, 60}, kWhite);
    p.fillRect({50, 50, 60, 60}, kWhite);
    if (isolate) p.endLayer();
    p.popOpacity();
  };
  wb::DrawList plain, layered;
  paint(plain, false);
  paint(layered, true);
  const Image group = render(f, layered, kBlack);
  WB_CHECK_PX(f.px(group, 30, 30), (Px{128, 128, 128, 255}), 1);
  WB_CHECK_PX(f.px(group, 65, 65), (Px{128, 128, 128, 255}), 1);  // the overlap: once, not twice
  WB_CHECK_PX(f.px(group, 100, 100), (Px{128, 128, 128, 255}), 1);
  // Without the layer each rect blends on its own: the overlap is 0.5 + 0.5 * 0.5.
  WB_CHECK_PX(f.px(render(f, plain, kBlack), 65, 65), (Px{191, 191, 191, 255}), 1);
}

TEST_CASE("glow lights the halo and leaves the content") {
  GpuFixture f;
  const Image img = render(f, squareWith(wb::Effects{.spread = wb::SpreadEffect{.radius = 8}}));
  const Image plain = render(f, plainSquare());
  const Px halo = f.px(img, 83, 64);  // 3.5 px outside the right edge
  CHECK(halo[3] > 0);
  CHECK(halo[3] < 255);
  CHECK(std::abs(halo[0] - halo[3]) <= 1);  // white, premultiplied
  CHECK(f.px(img, 64, 64) == f.px(plain, 64, 64));
  CHECK(f.px(img, 49, 49) == f.px(plain, 49, 49));
  CHECK(f.px(img, 120, 64) == Px{0, 0, 0, 0});  // past the halo
}

TEST_CASE("outline draws a band of the given width") {
  GpuFixture f;
  const wb::SpreadEffect outline{.kind = wb::SpreadKind::Outline, .color = {255, 0, 0, 255}, .radius = 3};
  const Image img = render(f, squareWith(wb::Effects{.spread = outline}));
  WB_CHECK_PX(f.px(img, 80, 64), (Px{255, 0, 0, 255}), 1);  // 1 px outside the right edge
  WB_CHECK_PX(f.px(img, 64, 46), (Px{255, 0, 0, 255}), 1);  // 2 px above the top edge
  CHECK(f.px(img, 84, 64) == Px{0, 0, 0, 0});  // 5 px outside
  CHECK(f.px(img, 64, 64) == Px{255, 255, 255, 255});  // the content, over its outline
}

TEST_CASE("a 20 px outline in three dilate passes matches the single-pass disc") {
  GpuFixture f;
  constexpr float kR = 20;
  const wb::SpreadEffect outline{.kind = wb::SpreadKind::Outline, .color = {255, 0, 0, 255}, .radius = kR};
  const Stats before = f.renderer->stats();
  const Image img = render(f, squareWith(wb::Effects{.spread = outline}));
  CHECK(f.renderer->stats().blurPasses - before.blurPasses == 3);  // ceil((20 + 1) / 8)
  // One pass over a disc of radius r weighs each covered texel q by clamp(r + 0.5 - |p - q|):
  // around an opaque square that is clamp(r + 0.5 - d) with d the distance to its nearest texel.
  int worst = 0, edge = 0;
  for (int y = 0; y < kSize; ++y)
    for (int x = 0; x < kSize; ++x) {
      if (x >= 48 && x < 80 && y >= 48 && y < 80) continue;  // the content
      const float dx = static_cast<float>(std::max({48 - x, 0, x - 79}));
      const float dy = static_cast<float>(std::max({48 - y, 0, y - 79}));
      const float a = std::clamp(kR + 0.5f - std::hypot(dx, dy), 0.f, 1.f);
      const int want = static_cast<int>(std::lround(255 * a));
      const Px got = f.px(img, x, y);
      worst = std::max({worst, std::abs(got[3] - want), std::abs(got[0] - want)});
      edge += want > 0 && want < 255 ? 1 : 0;
    }
  CAPTURE(edge);
  CHECK(edge > 100);  // the disc's antialiased rim was checked
  CHECK(worst <= 1);
}

TEST_CASE("drop shadow is offset") {
  GpuFixture f;
  const wb::SpreadEffect shadow{
      .kind = wb::SpreadKind::DropShadow, .color = {0, 0, 0, 255}, .radius = 4, .offset = {6, 0}};
  const Image img = render(f, squareWith(wb::Effects{.spread = shadow}));
  const int right = f.px(img, 83, 64)[3], left = f.px(img, 44, 64)[3];
  CAPTURE(right);
  CAPTURE(left);
  CHECK(right > left + 100);
  CHECK(right > 200);
  CHECK(f.px(img, 64, 64) == Px{255, 255, 255, 255});
}

TEST_CASE("tint and desaturate move colours toward their targets") {
  GpuFixture f;
  const wb::Color red{255, 0, 0, 255};
  const auto colour = [&](wb::ColorEffect c) {
    return f.px(render(f, squareWith(wb::Effects{.color = c}, red)), 64, 64);
  };
  // Rec. 709 luma of pure red on the encoded values: 0.2126 * 255.
  WB_CHECK_PX(colour({.kind = wb::ColorEffectKind::Desaturate, .amount = 1}), (Px{54, 54, 54, 255}), 2);
  WB_CHECK_PX(colour({.kind = wb::ColorEffectKind::Desaturate, .amount = 0}), (Px{255, 0, 0, 255}), 1);
  WB_CHECK_PX(colour({.kind = wb::ColorEffectKind::Tint, .color = {0, 0, 255, 255}, .amount = 1}),
              (Px{0, 0, 255, 255}), 2);
  WB_CHECK_PX(colour({.kind = wb::ColorEffectKind::Tint, .color = {0, 0, 255, 255}, .amount = 0.5f}),
              (Px{128, 0, 128, 255}), 2);
}

TEST_CASE("dissolve removes the noise cells below the amount") {
  GpuFixture f;
  constexpr std::uint32_t kSeed = 1234;
  for (const float scale : {1.f, 2.f}) {
    CAPTURE(scale);
    const auto paint = [scale](float amount) {
      wb::DrawList dl;
      wb::Painter p(dl, scale, viewport(scale));
      const wb::Rect r{32 / scale, 32 / scale, 64 / scale, 64 / scale};
      const wb::Effects fx{.spread = wb::SpreadEffect{.color = {0, 255, 0, 255}, .radius = 4},
                           .color = wb::ColorEffect{.kind = wb::ColorEffectKind::Dissolve, .amount = amount,
                                                    .seed = kSeed}};
      p.beginLayer(fx, r, 1);
      p.fillRect(r, kWhite);
      p.endLayer();
      return dl;
    };
    const wb::DrawList none = paint(0);
    REQUIRE(none.layers.size() == 1);
    const wb::IRect rect = none.layers[0].rect;
    const Image whole = render(f, none);
    for (const float amount : {0.f, 0.5f, 1.f}) {
      CAPTURE(amount);
      const Image img = render(f, paint(amount));
      // Cells are 8 logical px: 8 * scale layer px from the layer rect's origin. Each cell is
      // checked at its centre, which is never within the 2 * scale px edge of another cell.
      const int cell = static_cast<int>(8 * scale);
      int removed = 0, kept = 0, removedHalo = 0;
      for (int cy = 0; cy * cell < rect.h; ++cy) {
        for (int cx = 0; cx * cell < rect.w; ++cx) {
          const int x = rect.x + cx * cell + cell / 2, y = rect.y + cy * cell + cell / 2;
          if (x < 0 || y < 0 || x >= kSize || y >= kSize || cx * cell + cell / 2 >= rect.w ||
              cy * cell + cell / 2 >= rect.h)
            continue;
          CAPTURE(cx);
          CAPTURE(cy);
          const bool gone = wb::detail::hashNoise(static_cast<std::uint32_t>(cx), static_cast<std::uint32_t>(cy),
                                                  kSeed) < amount;
          if (gone) {
            ++removed;
            const Px before = f.px(whole, x, y);
            if (before[3] > 0 && before != Px{255, 255, 255, 255}) ++removedHalo;
            CHECK(f.px(img, x, y) == Px{0, 0, 0, 0});  // the content and its glow (R14)
          } else {
            ++kept;
            WB_CHECK_PX(f.px(img, x, y), f.px(whole, x, y), 1);
          }
        }
      }
      if (amount == 0.f) CHECK(removed == 0);
      if (amount == 1.f) CHECK(kept == 0);
      if (amount == 0.5f) {
        CHECK(removed > 0);
        CHECK(kept > 0);
      }
      if (amount > 0.f) CHECK(removedHalo > 0);  // a removed cell that had glow lost it
    }
  }
}

TEST_CASE("a dissolve pattern stays fixed to the widget as a scroll clip cuts it") {
  GpuFixture f;
  // A 64 px square at y `top` dissolving, inside a scroll view whose clip starts at `clipTop`.
  const auto paint = [](float top, float clipTop) {
    wb::DrawList dl;
    wb::Painter p(dl, 1, viewport(1));
    p.pushClip({0, clipTop, kSize, kSize - clipTop});
    const wb::Rect r{24, top, 64, 64};
    p.beginLayer(wb::Effects{.color = wb::ColorEffect{.kind = wb::ColorEffectKind::Dissolve,
                                                      .color = {255, 0, 0, 255}, .amount = 0.5f, .seed = 77}},
                 r, 1);
    p.fillRect(r, kWhite);
    p.endLayer();
    p.popClip();
    return dl;
  };
  const Image whole = render(f, paint(40, 0));
  // Scrolled up 20 px under a clip from y 46: the layer's rect starts at the clip, 26 px into
  // the widget, yet each pixel of the widget shows what it showed before the scroll.
  const wb::DrawList cutList = paint(20, 46);
  REQUIRE(cutList.layers.size() == 1);
  CHECK(cutList.layers[0].rect.y == 46);
  const Image cut = render(f, cutList);
  int compared = 0, removed = 0;
  for (int y = 46; y < 84; ++y)
    for (int x = 24; x < 88; ++x) {
      CAPTURE(x);
      CAPTURE(y);
      const Px want = f.px(whole, x, y + 20);
      CHECK(f.px(cut, x, y) == want);
      ++compared;
      removed += want[3] == 0 ? 1 : 0;
    }
  CHECK(compared == 38 * 64);
  CHECK(removed > 0);
  CHECK(removed < compared);
}

TEST_CASE("the GPU hashNoise matches the CPU reference") {
  GpuFixture f;
  const SDL_GPUShaderFormat formats = SDL_GetGPUShaderFormats(f.device);
  const auto vs = wb::sdl3::detail::shaderBlob(wb::sdl3::detail::ShaderStage::Vertex, formats);
  REQUIRE(vs.has_value());
  namespace t = wb::sdl3::test;
  SDL_GPUShaderCreateInfo fi{};
  if (formats & SDL_GPU_SHADERFORMAT_SPIRV) {
    fi.code = t::hash_noise_frag_spv;
    fi.code_size = t::hash_noise_frag_spv_size;
    fi.entrypoint = "main";
    fi.format = SDL_GPU_SHADERFORMAT_SPIRV;
  } else if (formats & SDL_GPU_SHADERFORMAT_DXIL) {
    fi.code = t::hash_noise_frag_dxil;
    fi.code_size = t::hash_noise_frag_dxil_size;
    fi.entrypoint = "main";
    fi.format = SDL_GPU_SHADERFORMAT_DXIL;
  } else {
    fi.code = t::hash_noise_frag_msl;
    fi.code_size = t::hash_noise_frag_msl_size;
    fi.entrypoint = "main0";
    fi.format = SDL_GPU_SHADERFORMAT_MSL;
  }
  fi.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
  fi.num_uniform_buffers = 1;
  SDL_GPUShader* frag = SDL_CreateGPUShader(f.device, &fi);
  REQUIRE_MESSAGE(frag != nullptr, SDL_GetError());
  SDL_GPUShaderCreateInfo vi{};
  vi.code = vs->code.data();
  vi.code_size = vs->code.size();
  vi.entrypoint = vs->entry;
  vi.format = vs->format;
  vi.stage = SDL_GPU_SHADERSTAGE_VERTEX;
  vi.num_uniform_buffers = 1;
  SDL_GPUShader* vert = SDL_CreateGPUShader(f.device, &vi);
  REQUIRE_MESSAGE(vert != nullptr, SDL_GetError());

  SDL_GPUColorTargetDescription color{};
  color.format = kFormat;
  const SDL_GPUVertexBufferDescription buffer{0, sizeof(wb::Vertex), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0};
  const SDL_GPUVertexAttribute attributes[]{
      {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(wb::Vertex, pos)},
      {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(wb::Vertex, uv)},
      {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM, offsetof(wb::Vertex, color)},
  };
  SDL_GPUGraphicsPipelineCreateInfo pi{};
  pi.vertex_shader = vert;
  pi.fragment_shader = frag;
  pi.vertex_input_state.vertex_buffer_descriptions = &buffer;
  pi.vertex_input_state.num_vertex_buffers = 1;
  pi.vertex_input_state.vertex_attributes = attributes;
  pi.vertex_input_state.num_vertex_attributes = 3;
  pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLESTRIP;
  pi.target_info.color_target_descriptions = &color;
  pi.target_info.num_color_targets = 1;
  SDL_GPUGraphicsPipeline* pipeline = SDL_CreateGPUGraphicsPipeline(f.device, &pi);
  REQUIRE_MESSAGE(pipeline != nullptr, SDL_GetError());

  // A unit quad; with a viewport uniform of (1, 1) it covers the whole viewport.
  const wb::Vertex quad[4]{{{0, 0}, {0, 0}, 0xffffffffu},
                           {{1, 0}, {1, 0}, 0xffffffffu},
                           {{0, 1}, {0, 1}, 0xffffffffu},
                           {{1, 1}, {1, 1}, 0xffffffffu}};
  SDL_GPUBufferCreateInfo bi{};
  bi.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
  bi.size = sizeof quad;
  SDL_GPUBuffer* vb = SDL_CreateGPUBuffer(f.device, &bi);
  REQUIRE(vb != nullptr);
  SDL_GPUTransferBufferCreateInfo tbi{};
  tbi.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
  tbi.size = sizeof quad;
  SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(f.device, &tbi);
  REQUIRE(tb != nullptr);
  void* mapped = SDL_MapGPUTransferBuffer(f.device, tb, false);
  REQUIRE(mapped != nullptr);
  std::memcpy(mapped, quad, sizeof quad);
  SDL_UnmapGPUTransferBuffer(f.device, tb);

  // Task 1's reference triples, one pixel each.
  const std::array<std::array<std::uint32_t, 3>, 3> triples{
      {{0, 0, 0}, {12, 34, 7}, {4000000000u, 1, 123456789}}};
  SDL_GPUTexture* target = f.makeTarget(kFormat, 4, 1);
  SDL_GPUCommandBuffer* cmd = f.acquire();
  SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
  const SDL_GPUTransferBufferLocation src{tb, 0};
  const SDL_GPUBufferRegion dst{vb, 0, sizeof quad};
  SDL_UploadToGPUBuffer(copy, &src, &dst, false);
  SDL_EndGPUCopyPass(copy);
  SDL_GPUColorTargetInfo ct{};
  ct.texture = target;
  ct.load_op = SDL_GPU_LOADOP_CLEAR;
  ct.store_op = SDL_GPU_STOREOP_STORE;
  SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &ct, 1, nullptr);
  REQUIRE(pass != nullptr);
  SDL_BindGPUGraphicsPipeline(pass, pipeline);
  const SDL_GPUViewport vp{0, 0, 4, 1, 0, 1};
  SDL_SetGPUViewport(pass, &vp);
  const wb::detail::VertexUniforms unit{.viewport = {1, 1, 0, 0}};
  SDL_PushGPUVertexUniformData(cmd, 0, &unit, sizeof unit);
  const SDL_GPUBufferBinding vbb{vb, 0};
  SDL_BindGPUVertexBuffers(pass, 0, &vbb, 1);
  for (std::size_t i = 0; i < triples.size(); ++i) {
    const SDL_Rect scissor{static_cast<int>(i), 0, 1, 1};
    SDL_SetGPUScissor(pass, &scissor);
    const std::uint32_t u[4]{triples[i][0], triples[i][1], triples[i][2], 0};
    SDL_PushGPUFragmentUniformData(cmd, 0, u, sizeof u);
    SDL_DrawGPUPrimitives(pass, 4, 1, 0, 0);
  }
  SDL_EndGPURenderPass(pass);
  f.wait(f.submit(cmd));
  const Image img = f.download(target, 4, 1);
  for (std::size_t i = 0; i < triples.size(); ++i) {
    const auto& tr = triples[i];
    CAPTURE(tr[0]);
    CAPTURE(tr[1]);
    CAPTURE(tr[2]);
    const auto cpu = static_cast<std::uint32_t>(wb::detail::hashNoise(tr[0], tr[1], tr[2]) * 16777216.f);
    const Px p = f.px(img, static_cast<int>(i), 0);
    const auto gpu = static_cast<std::uint32_t>(p[0] << 16 | p[1] << 8 | p[2]);
    CHECK(gpu == cpu);
  }
  SDL_ReleaseGPUTransferBuffer(f.device, tb);
  SDL_ReleaseGPUBuffer(f.device, vb);
  SDL_ReleaseGPUGraphicsPipeline(f.device, pipeline);
  SDL_ReleaseGPUShader(f.device, vert);
  SDL_ReleaseGPUShader(f.device, frag);
}

TEST_CASE("shine passes once per period") {
  GpuFixture f;
  const wb::ColorEffect shine{
      .kind = wb::ColorEffectKind::Shine, .color = kWhite, .angle = 0, .width = 24, .speed = 1};
  wb::DrawList dl = squareWith(wb::Effects{.color = shine}, {100, 100, 100, 255}, {32, 32, 64, 64});
  REQUIRE(dl.layers.size() == 1);
  // t = 0: the band (position 0) is wholly before the layer.
  const Image start = render(f, dl);
  WB_CHECK_PX(f.px(start, 64, 64), (Px{100, 100, 100, 255}), 1);
  WB_CHECK_PX(f.px(start, 33, 64), (Px{100, 100, 100, 255}), 1);
  // t = 0.5 / speed: the band's centre is the middle column (window x 64), 12 px wide each side.
  dl.layers[0].fx.time = 0.5f;
  const Stats before = f.renderer->stats();
  const Image half = render(f, dl);
  CHECK(f.renderer->stats().layerPasses == before.layerPasses);  // the composite animates alone
  CHECK(f.px(half, 64, 64)[0] >= 250);
  CHECK(f.px(half, 70, 64)[0] > 100);
  WB_CHECK_PX(f.px(half, 40, 64), (Px{100, 100, 100, 255}), 1);
  WB_CHECK_PX(f.px(half, 90, 64), (Px{100, 100, 100, 255}), 1);
  CHECK(f.px(half, 64, 20) == Px{0, 0, 0, 0});  // only where the content has alpha
  // A whole period later the band is back before the layer.
  dl.layers[0].fx.time = 1.f;
  WB_CHECK_PX(f.px(render(f, dl), 64, 64), (Px{100, 100, 100, 255}), 1);
}

TEST_CASE("wobble moves edges and keeps the centre") {
  GpuFixture f;
  const wb::Rect r{32, 32, 64, 64};
  const wb::DeformEffect wobble{.kind = wb::DeformKind::Wobble, .amplitude = 4, .frequency = 1.5f, .speed = 0};
  const Image img = render(f, squareWith(wb::Effects{.deform = wobble}, kWhite, r));
  const Image plain = render(f, plainSquare(kWhite, r));
  int differing = 0;
  for (int y = 32; y < 96; ++y)
    if (f.px(img, 33, y) != f.px(plain, 33, y)) ++differing;
  CHECK(differing > 0);  // the left edge column moves
  CHECK(f.px(img, 64, 64) == f.px(plain, 64, 64));
  CHECK(f.px(img, 64, 64) == Px{255, 255, 255, 255});
}

TEST_CASE("ripple and scale pulse displace by their functions") {
  GpuFixture f;
  const wb::Rect r{44, 44, 40, 40};  // centred on (64, 64)
  SUBCASE("scale pulse at its peak scales about the centre by 1 + amplitude / 100") {
    // sin(2 pi * 0.25) = 1: a 40 px square becomes 60 px, 34 to 94.
    const wb::DeformEffect pulse{
        .kind = wb::DeformKind::ScalePulse, .amplitude = 50, .speed = 0, .phase = 0.25f};
    const Image img = render(f, squareWith(wb::Effects{.deform = pulse}, kWhite, r));
    CHECK(f.px(img, 64, 64) == Px{255, 255, 255, 255});
    CHECK(f.px(img, 91, 64) == Px{255, 255, 255, 255});
    CHECK(f.px(img, 36, 64) == Px{255, 255, 255, 255});
    CHECK(f.px(img, 64, 92) == Px{255, 255, 255, 255});
    CHECK(f.px(img, 97, 64) == Px{0, 0, 0, 0});
    CHECK(f.px(img, 30, 64) == Px{0, 0, 0, 0});
  }
  SUBCASE("ripple moves every vertex along its radius by amplitude * sin(2 pi phase)") {
    // Frequency 0 and phase 0.25: 6 px outward everywhere, so the right edge's midpoint is at 90.
    const wb::DeformEffect ripple{
        .kind = wb::DeformKind::Ripple, .amplitude = 6, .frequency = 0, .speed = 0, .phase = 0.25f};
    const Image img = render(f, squareWith(wb::Effects{.deform = ripple}, kWhite, r));
    CHECK(f.px(img, 64, 64) == Px{255, 255, 255, 255});
    CHECK(f.px(img, 88, 64) == Px{255, 255, 255, 255});
    CHECK(f.px(img, 64, 39) == Px{255, 255, 255, 255});
    CHECK(f.px(img, 92, 64) == Px{0, 0, 0, 0});
    CHECK(f.px(img, 64, 35) == Px{0, 0, 0, 0});
  }
}

TEST_CASE("backdrop blurs what is behind the panel") {
  GpuFixture f;
  wb::DrawList plain, dl;
  {
    wb::Painter p(plain, 1, viewport(1));
    stripes(p);
  }
  {
    wb::Painter p(dl, 1, viewport(1));
    stripes(p);
    p.backdrop(wb::BackdropBlur{.radius = 8}, {32, 32, 64, 64}, 12);
  }
  const Stats before = f.renderer->stats();
  const Image sharp = render(f, plain, kBlack);
  const Image img = render(f, dl, kBlack);
  const Stats after = f.renderer->stats();
  CHECK(after.backdropCaptures == before.backdropCaptures + 1);
  CHECK(after.blurPasses == before.blurPasses + 2);
  // Inside the rounded rect the stripes are smoothed to their mean.
  for (int x = 56; x < 72; ++x) {
    CAPTURE(x);
    const Px p = f.px(img, x, 64);
    CHECK(p[0] > 100);
    CHECK(p[0] < 155);
    CHECK(std::abs(p[0] - f.px(img, x + 1, 64)[0]) < 12);
    CHECK(p[3] == 255);
  }
  // Outside it, and in the corner cut off by the radius, they are unchanged.
  for (const auto [x, y] : {std::array{10, 10}, std::array{100, 64}, std::array{33, 33}, std::array{94, 94},
                            std::array{64, 20}}) {
    CAPTURE(x);
    CAPTURE(y);
    CHECK(f.px(img, x, y) == f.px(sharp, x, y));
  }
}

TEST_CASE("a scene texture is blurred into the backdrop") {
  GpuFixture f;
  SDL_GPUTexture* sceneTex = makeSceneTexture(f);
  wb::DrawList pattern;
  {
    wb::Painter p(pattern, 1, viewport(1));
    stripes(p);
  }
  renderInto(f, pattern, sceneTex, kBlack);  // the host's "3D scene"

  wb::DrawList dl;
  {
    wb::Painter p(dl, 1, viewport(1));
    p.backdrop(wb::BackdropBlur{.radius = 8}, {32, 32, 64, 64}, 12);
  }
  SDL_GPUTexture* target = f.makeTarget(kFormat, kSize, kSize);
  renderInto(f, dl, target, kBlack, sceneTex);
  const Image img = f.download(target, kSize, kSize);
  for (int x = 56; x < 72; ++x) {
    CAPTURE(x);
    const Px p = f.px(img, x, 64);
    CHECK(p[0] > 100);
    CHECK(p[0] < 155);
  }
  // WidgetBox draws nothing outside the panel: the scene is only captured.
  CHECK(f.px(img, 10, 10) == Px{0, 0, 0, 255});
  CHECK(f.px(img, 33, 33) == Px{0, 0, 0, 255});

  // Without a scene image the capture holds only WidgetBox content: nothing here.
  SDL_GPUTexture* bare = f.makeTarget(kFormat, kSize, kSize);
  renderInto(f, dl, bare, kBlack);
  CHECK(f.px(f.download(bare, kSize, kSize), 64, 64) == Px{0, 0, 0, 255});
  SDL_WaitForGPUIdle(f.device);
  SDL_ReleaseGPUTexture(f.device, sceneTex);
}

TEST_CASE("layers, spreads and backdrops reach a float target in linear light") {
  GpuFixture f;
  constexpr auto kFloat = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
  constexpr float kWhiteScale = 2.5f;
  constexpr float kGrey = 0.2159f * kWhiteScale;  // sRGB 128
  const auto red = [&](const Image& img, std::size_t x, std::size_t y) {
    return wb::test::floatTexel(img, wb::test::FloatTexel::Rgba16, y * kSize + x)[0];
  };
  const auto draw = [&](const wb::DrawList& dl, SDL_GPUTexture* scene = nullptr) {
    return f.renderScaled(dl, kFloat, kWhiteScale, kBlack, kSize, kSize, scene);
  };
  constexpr wb::Color grey{128, 128, 128, 255};
  CHECK(red(draw(squareWith(wb::Effects{.isolate = true}, grey)), 64, 64) == doctest::Approx(kGrey).epsilon(0.004));
  // A solid outline, 8 px wide: the spread's colour beside the square.
  const Image outline =
      draw(squareWith(wb::Effects{.spread = wb::SpreadEffect{
                          .kind = wb::SpreadKind::Outline, .color = grey, .radius = 8}}));
  CHECK(red(outline, 64, 64) == doctest::Approx(kWhiteScale).epsilon(0.002));
  CHECK(red(outline, 44, 64) == doctest::Approx(kGrey).epsilon(0.004));
  // Half a layer: blended in linear light, as the plain drawing is.
  wb::DrawList half;
  {
    wb::Painter p(half, 1, viewport(1));
    p.pushOpacity(0.5f);
    p.beginLayer(wb::Effects{.isolate = true}, {48, 48, 32, 32}, 1);
    p.fillRect({48, 48, 32, 32}, kWhite);
    p.endLayer();
    p.popOpacity();
  }
  CHECK(red(draw(half), 64, 64) == doctest::Approx(0.5f * kWhiteScale).epsilon(0.01));

  // A scene image's values are taken as sRGB-encoded, in a float format too.
  wb::DrawList panel;
  {
    wb::Painter p(panel, 1, viewport(1));
    p.backdrop(wb::BackdropBlur{.radius = 8}, {32, 32, 64, 64}, 12);
  }
  for (const SDL_GPUTextureFormat sceneFormat : {kFormat, kFloat}) {
    CAPTURE(sceneFormat);
    SDL_GPUTexture* scene = makeSceneTexture(f, sceneFormat);
    SDL_GPUCommandBuffer* cmd = f.acquire();
    SDL_GPUColorTargetInfo color{};
    color.texture = scene;
    color.clear_color = {128.f / 255.f, 128.f / 255.f, 128.f / 255.f, 1};
    color.load_op = SDL_GPU_LOADOP_CLEAR;
    color.store_op = SDL_GPU_STOREOP_STORE;
    SDL_EndGPURenderPass(SDL_BeginGPURenderPass(cmd, &color, 1, nullptr));
    f.wait(f.submit(cmd));
    const Image img = draw(panel, scene);
    SDL_WaitForGPUIdle(f.device);
    SDL_ReleaseGPUTexture(f.device, scene);
    CHECK(red(img, 64, 64) == doctest::Approx(kGrey).epsilon(0.004));
    CHECK(red(img, 10, 10) == 0.f);
  }
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("one renderer draws on ordinary and float targets in turn") {
  // The layer is rendered once and then comes from the cache, whatever the target; the mode and the
  // scale are each target's own.
  constexpr auto kFloat = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
  constexpr auto kSrgb = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB;
  constexpr wb::Color grey{128, 128, 128, 255};
  wb::DrawList dl;
  {
    wb::Painter p(dl, 1, viewport(1));
    p.fillRect({0, 0, 32, 32}, grey);
    p.beginLayer(wb::Effects{.isolate = true}, {48, 48, 32, 32}, 1);
    p.fillRect({48, 48, 32, 32}, grey);
    p.endLayer();
  }
  struct Step {
    SDL_GPUTextureFormat format;
    float white;
  };
  // Each kind comes first once, so the cached layer is made for each.
  const std::array<std::vector<Step>, 3> orders{
      std::vector<Step>{{kFormat, 2.5f}, {kFloat, 2.5f}, {kFloat, 1.f}, {kFormat, 2.5f}},
      std::vector<Step>{{kFloat, 2.5f}, {kFormat, 1.f}, {kFloat, 1.f}, {kFloat, 2.5f}},
      std::vector<Step>{{kSrgb, 1.f}, {kFloat, 2.5f}, {kFormat, 1.f}, {kSrgb, 1.f}}};
  for (std::size_t o = 0; o < orders.size(); ++o) {
    CAPTURE(o);
    GpuFixture f;
    std::vector<Image> images;
    for (std::size_t i = 0; i < orders[o].size(); ++i) {
      CAPTURE(i);
      const Step& step = orders[o][i];
      images.push_back(f.renderScaled(dl, step.format, step.white, kBlack, kSize, kSize));
      for (const int at : {16, 64}) {  // the plain fill, the layer
        CAPTURE(at);
        if (step.format == kFloat) {
          const auto index = static_cast<std::size_t>(at * kSize + at);
          const float red = wb::test::floatTexel(images.back(), wb::test::FloatTexel::Rgba16, index)[0];
          CHECK(red == doctest::Approx(0.2159f * step.white).epsilon(0.004));
        } else {
          WB_CHECK_PX(f.px(images.back(), at, at), (Px{128, 128, 128, 255}), 1);
        }
      }
    }
    CHECK(images.front() == images.back());  // the same target again, the same picture
    CHECK(f.renderer->stats().layerPasses == 1);
    CHECK(f.renderer->stats().layerCacheHits == orders[o].size() - 1);
    CHECK(f.gpuWarnings == 0);
  }
}

TEST_CASE("an unchanged layer is rendered once") {
  GpuFixture f;
  const wb::DrawList dl = squareWith(wb::Effects{.spread = wb::SpreadEffect{.radius = 6}});
  const Image first = render(f, dl);
  const Stats s0 = f.renderer->stats();
  CHECK(s0.layerPasses == 1);
  CHECK(s0.blurPasses == 2);
  CHECK(s0.layerCacheHits == 0);
  for (int i = 0; i < 4; ++i) {
    const Image again = render(f, dl);
    CHECK(diff(first, again).max == 0);
  }
  const Stats s1 = f.renderer->stats();
  CHECK(s1.layerPasses == 1);
  CHECK(s1.blurPasses == 2);  // the glow is cached with its layer (R12)
  CHECK(s1.layerCacheHits == 4);
  CHECK(s1.layerTexturesCreated == s0.layerTexturesCreated);
}

TEST_CASE("updating a texture a cached layer samples re-renders it") {
  GpuFixture f;
  const wb::TextureId tex{5};
  const std::byte red[4]{std::byte{255}, std::byte{0}, std::byte{0}, std::byte{255}};
  const std::byte green[4]{std::byte{0}, std::byte{255}, std::byte{0}, std::byte{255}};
  f.renderer->createTexture(tex, {1, 1, wb::PixelFormat::RGBA8}, red);
  wb::DrawList dl;
  {
    wb::Painter p(dl, 1, viewport(1));
    p.beginLayer(wb::Effects{.isolate = true}, {32, 32, 64, 64}, 3);
    p.image(tex, {32, 32, 64, 64}, {0, 0, 1, 1});
    p.endLayer();
  }
  CHECK(f.px(render(f, dl), 64, 64) == Px{255, 0, 0, 255});
  CHECK(f.px(render(f, dl), 64, 64) == Px{255, 0, 0, 255});
  const Stats cached = f.renderer->stats();
  CHECK(cached.layerPasses == 1);
  CHECK(cached.layerCacheHits == 1);
  f.renderer->updateTexture(tex, 0, 0, 1, 1, green);
  CHECK(f.px(render(f, dl), 64, 64) == Px{0, 255, 0, 255});
  CHECK(f.renderer->stats().layerPasses == 2);
}

TEST_CASE("nearest sampling draws hard texel edges") {
  GpuFixture f;
  // A 2 x 2 texture drawn over 64 x 64 px: Nearest gives four flat 32 px quadrants.
  const wb::TextureId tex{5};
  const std::array<Px, 4> texels{Px{255, 0, 0, 255}, Px{0, 255, 0, 255}, Px{0, 0, 255, 255},
                                 Px{255, 255, 0, 255}};
  std::vector<std::byte> pixels;
  for (const Px& t : texels)
    for (const int c : t) pixels.push_back(static_cast<std::byte>(c));
  f.renderer->createTexture(tex, {2, 2, wb::PixelFormat::RGBA8}, pixels);
  const auto drawn = [&](wb::TextureFilter filter) {
    wb::DrawList dl;
    wb::Painter p(dl, 1, viewport(1));
    p.image(tex, {16, 16, 64, 64}, {0, 0, 1, 1}, kWhite, filter);
    return render(f, dl);
  };
  const Image img = drawn(wb::TextureFilter::Nearest);
  int wrong = 0;
  for (int y = 16; y < 80; ++y)
    for (int x = 16; x < 80; ++x) {
      const std::size_t texel = static_cast<std::size_t>((y - 16) / 32 * 2 + (x - 16) / 32);
      if (f.px(img, x, y) != texels[texel]) ++wrong;
    }
  CHECK(wrong == 0);
  // Linear blends across the quadrant edges.
  const Image soft = drawn(wb::TextureFilter::Linear);
  CHECK(f.px(soft, 47, 30) != texels[0]);
}

TEST_CASE("updating a texture a cached layer does not sample keeps it cached") {
  GpuFixture f;
  const wb::TextureId sampled{5}, other{6};
  const std::byte red[4]{std::byte{255}, std::byte{0}, std::byte{0}, std::byte{255}};
  const std::byte green[4]{std::byte{0}, std::byte{255}, std::byte{0}, std::byte{255}};
  f.renderer->createTexture(sampled, {1, 1, wb::PixelFormat::RGBA8}, red);
  f.renderer->createTexture(other, {1, 1, wb::PixelFormat::RGBA8}, red);
  wb::DrawList dl;
  {
    wb::Painter p(dl, 1, viewport(1));
    p.beginLayer(wb::Effects{.isolate = true}, {32, 32, 64, 64}, 3);
    p.image(sampled, {32, 32, 64, 64}, {0, 0, 1, 1});
    p.endLayer();
    p.image(other, {0, 0, 16, 16}, {0, 0, 1, 1});  // the window samples it, the layer does not
  }
  CHECK(f.px(render(f, dl), 64, 64) == Px{255, 0, 0, 255});
  const Stats before = f.renderer->stats();
  CHECK(before.layerPasses == 1);
  f.renderer->updateTexture(other, 0, 0, 1, 1, green);
  const Image img = render(f, dl);
  CHECK(f.px(img, 8, 8) == Px{0, 255, 0, 255});
  CHECK(f.px(img, 64, 64) == Px{255, 0, 0, 255});
  const Stats after = f.renderer->stats();
  CHECK(after.layerPasses - before.layerPasses == 0);
  CHECK(after.layerCacheHits == before.layerCacheHits + 1);
}

namespace {

// A kSize x kSize texture usable as a colour target and sampled as an external, cleared to `c`.
SDL_GPUTexture* clearedTexture(GpuFixture& f, SDL_FColor c) {
  SDL_GPUTexture* t = makeSceneTexture(f);
  SDL_GPUCommandBuffer* cmd = f.acquire();
  SDL_GPUColorTargetInfo color{};
  color.texture = t;
  color.clear_color = c;
  color.load_op = SDL_GPU_LOADOP_CLEAR;
  color.store_op = SDL_GPU_STOREOP_STORE;
  SDL_EndGPURenderPass(SDL_BeginGPURenderPass(cmd, &color, 1, nullptr));
  f.wait(f.submit(cmd));
  return t;
}

}  // namespace

TEST_CASE("rebinding an external every frame re-renders only the layers that sample it") {
  GpuFixture f;
  SDL_GPUTexture* a = clearedTexture(f, {1, 0, 0, 1});
  SDL_GPUTexture* b = clearedTexture(f, {0, 0, 1, 1});
  const wb::TextureId external{5}, plain{6};
  const std::byte green[4]{std::byte{0}, std::byte{255}, std::byte{0}, std::byte{255}};
  f.renderer->createTexture(plain, {1, 1, wb::PixelFormat::RGBA8}, green);
  wb::DrawList dl;
  {
    wb::Painter p(dl, 1, viewport(1));
    p.beginLayer(wb::Effects{.isolate = true}, {8, 8, 40, 40}, 3);  // samples the external
    p.image(external, {8, 8, 40, 40}, {0, 0, 1, 1});
    p.endLayer();
    p.beginLayer(wb::Effects{.isolate = true}, {64, 8, 40, 40}, 4);  // samples the plain texture
    p.image(plain, {64, 8, 40, 40}, {0, 0, 1, 1});
    p.endLayer();
    p.beginLayer(wb::Effects{.isolate = true}, {8, 64, 40, 40}, 5);  // samples nothing
    p.fillRect({8, 64, 40, 40}, {200, 100, 50, 255});
    p.endLayer();
  }
  f.renderer->setExternalTexture(external, a);
  render(f, dl);
  const Stats warm = f.renderer->stats();
  CHECK(warm.layerPasses == 3);
  for (int frame = 0; frame < 6; ++frame) {
    f.renderer->setExternalTexture(external, frame % 2 == 0 ? b : a);
    const Stats before = f.renderer->stats();
    const Image img = render(f, dl);
    CHECK(f.px(img, 28, 28) == (frame % 2 == 0 ? Px{0, 0, 255, 255} : Px{255, 0, 0, 255}));
    CHECK(f.px(img, 84, 28) == Px{0, 255, 0, 255});
    CHECK(f.px(img, 28, 84) == Px{200, 100, 50, 255});
    const Stats after = f.renderer->stats();
    CHECK(after.layerPasses == before.layerPasses + 1);
    CHECK(after.layerCacheHits == before.layerCacheHits + 2);
  }
  f.renderer->setExternalTexture(external, nullptr);
  SDL_WaitForGPUIdle(f.device);
  SDL_ReleaseGPUTexture(f.device, a);
  SDL_ReleaseGPUTexture(f.device, b);
}

TEST_CASE("no sampler or pipeline is created after setup") {
  GpuFixture f;
  const Stats setup = f.renderer->stats();
  CHECK(setup.samplersCreated == 2);  // linear and nearest, with the renderer
  const wb::TextureId tex{5};
  const std::byte px4[16]{std::byte{255}, std::byte{0},   std::byte{0},   std::byte{255},
                          std::byte{0},   std::byte{255}, std::byte{0},   std::byte{255},
                          std::byte{0},   std::byte{0},   std::byte{255}, std::byte{255},
                          std::byte{255}, std::byte{255}, std::byte{255}, std::byte{255}};
  f.renderer->createTexture(tex, {2, 2, wb::PixelFormat::RGBA8}, px4);
  std::uint64_t pipelines = 0;
  for (int frame = 0; frame < 60; ++frame) {
    // Filters mix within a frame and from frame to frame, in and out of a layer.
    wb::DrawList dl;
    {
      wb::Painter p(dl, 1, viewport(1));
      const auto first = frame % 2 == 0 ? wb::TextureFilter::Nearest : wb::TextureFilter::Linear;
      const auto second = frame % 3 == 0 ? wb::TextureFilter::Nearest : wb::TextureFilter::Linear;
      p.image(tex, {0, 0, 40, 40}, {0, 0, 1, 1}, kWhite, first);
      p.image(tex, {40, 0, 40, 40}, {0, 0, 1, 1}, kWhite, second);
      p.beginLayer(wb::Effects{.isolate = true}, {0, 64, 64, 64}, 3);
      p.image(tex, {0, 64, 64, 64}, {0, 0, 1, 1}, kWhite, second);
      p.image(tex, {16, 80, 32, 32}, {0, 0, 1, 1}, kWhite, first);
      p.endLayer();
    }
    render(f, dl);
    if (frame == 0) pipelines = f.renderer->stats().pipelinesCreated;
  }
  CHECK(pipelines > 0);
  CHECK(f.renderer->stats().pipelinesCreated == pipelines);
  CHECK(f.renderer->stats().samplersCreated == 2);
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("a moved layer re-renders") {
  GpuFixture f;
  const auto at = [](float x, bool layered) {
    wb::DrawList dl;
    wb::Painter p(dl, 1, viewport(1));
    if (layered) p.beginLayer(wb::Effects{.spread = wb::SpreadEffect{.radius = 4}}, {x, 40, 30, 30}, 4);
    p.fillRoundedRect({x, 40, 30, 30}, 6, {200, 120, 40, 255});
    if (layered) p.endLayer();
    return dl;
  };
  const Image a = render(f, at(20, true));
  CHECK(f.px(a, 35, 55) == Px{200, 120, 40, 255});
  // A whole-pixel move keeps the content hash: the cached texture composites at the new rect.
  const Image b = render(f, at(60, true));
  CHECK(f.px(b, 75, 55) == Px{200, 120, 40, 255});
  CHECK(f.px(b, 35, 55) == Px{0, 0, 0, 0});
  CHECK(diff(a, render(f, at(20, true))).max == 0);
  // A fractional move changes it: the layer re-renders, and its content matches the plain drawing.
  const Stats before = f.renderer->stats();
  const Image c = render(f, at(60.5f, true));
  CHECK(f.renderer->stats().layerPasses == before.layerPasses + 1);
  const Image plainC = render(f, at(60.5f, false));
  for (int y = 36; y < 76; ++y)
    for (int x = 56; x < 96; ++x) {
      // The content (opaque pixels of the plain drawing) is the same; the glow lies around it.
      if (f.px(plainC, x, y)[3] != 255) continue;
      CAPTURE(x);
      CAPTURE(y);
      WB_CHECK_PX(f.px(c, x, y), f.px(plainC, x, y), 1);
    }
}

TEST_CASE("a layer whose offscreen pass cannot begin draws plain content") {
  GpuFixture f;
  const wb::Effects glow{.spread = wb::SpreadEffect{.radius = 8}};
  const wb::Color red{255, 0, 0, 255}, blue{0, 0, 255, 255};
  // Cached in red, then changed to blue with its content pass failing: the stale red texture
  // must not show, nor any glow.
  const Image cached = render(f, squareWith(glow, red));
  WB_CHECK_PX(f.px(cached, 64, 64), (Px{255, 0, 0, 255}), 0);
  wb::sdl3::detail::RendererAccess::injectEffectPassFailures(*f.renderer, 1);
  const Image failed = render(f, squareWith(glow, blue));
  CHECK(diff(failed, render(f, plainSquare(blue))).max == 0);
  // The next frame renders the layer again.
  const Image again = render(f, squareWith(glow, blue));
  WB_CHECK_PX(f.px(again, 64, 64), (Px{0, 0, 255, 255}), 0);
  CHECK(f.px(again, 83, 64)[3] > 0);

  // A blur pass failing after the content pass ran: plain content, no glow (never a blur of the
  // white fallback).
  GpuFixture g;
  wb::sdl3::detail::RendererAccess::injectEffectPassFailures(*g.renderer, 1, 1);
  const Image noGlow = render(g, squareWith(glow, blue, {40, 40, 32, 32}));
  CHECK(diff(noGlow, render(g, plainSquare(blue, {40, 40, 32, 32}))).max == 0);
}

TEST_CASE("a layer larger than the cap draws plain content") {
  GpuFixture f;
  wb::sdl3::detail::RendererAccess::injectLayerExtentLimit(*f.renderer, 32);
  wb::DrawList plain, layered;
  {
    wb::Painter p(plain, 1, viewport(1));
    scene(p, kSize);
    p.fillRect({100, 100, 10, 10}, {54, 54, 54, 255});  // the small layer, desaturated
  }
  {
    wb::Painter p(layered, 1, viewport(1));
    p.beginLayer(wb::Effects{.spread = wb::SpreadEffect{.radius = 4},
                             .color = wb::ColorEffect{.kind = wb::ColorEffectKind::Desaturate}},
                 {0, 0, kSize, kSize}, 1);
    scene(p, kSize);
    p.endLayer();
    // A small layer under the cap still renders.
    p.beginLayer(wb::Effects{.color = wb::ColorEffect{.kind = wb::ColorEffectKind::Desaturate}},
                 {100, 100, 10, 10}, 2);
    p.fillRect({100, 100, 10, 10}, {255, 0, 0, 255});
    p.endLayer();
  }
  const Stats before = f.renderer->stats();
  const Diff d = diff(render(f, plain, kBlack), render(f, layered, kBlack));
  CHECK_MESSAGE(d.max <= 2, "max difference " << d.max << " at " << d.x << ", " << d.y);
  const Stats after = f.renderer->stats();
  CHECK(after.layerPasses == before.layerPasses + 1);  // only the small layer
  CHECK(after.blurPasses == before.blurPasses);
}

TEST_CASE("a layer that contains a backdrop is never cached") {
  GpuFixture f;
  const auto paint = [](wb::Color background) {
    wb::DrawList dl;
    wb::Painter p(dl, 1, viewport(1));
    p.fillRect({0, 0, kSize, kSize}, background);
    p.beginLayer(wb::Effects{.isolate = true}, {32, 32, 64, 64}, 8);
    p.backdrop(wb::BackdropBlur{.radius = 4}, {32, 32, 64, 64}, 0);
    p.fillRect({40, 40, 8, 8}, {255, 0, 0, 255});
    p.endLayer();
    return dl;
  };
  const wb::DrawList dark = paint({0, 0, 0, 255}), light = paint({255, 255, 255, 255});
  REQUIRE(dark.layers.size() == 2);
  CHECK(dark.layers[1].contentHash == light.layers[1].contentHash);  // the layer itself is unchanged
  CHECK(f.px(render(f, dark), 64, 64) == Px{0, 0, 0, 255});
  CHECK(f.px(render(f, light), 64, 64) == Px{255, 255, 255, 255});
  CHECK(f.px(render(f, dark), 64, 64) == Px{0, 0, 0, 255});
  CHECK(f.renderer->stats().layerPasses == 3);
  CHECK(f.renderer->stats().layerCacheHits == 0);
}

namespace {

// A layer nested in an isolate layer: opaque content with anti-aliased edges, no overlapping
// translucency (R22).
void nestedScene(wb::Painter& p, bool layered) {
  p.fillRect({4, 4, 120, 120}, {30, 40, 60, 255});
  if (layered) p.beginLayer(wb::Effects{.isolate = true}, {16, 16, 96, 96}, 1);
  p.fillRoundedRect({16, 16, 96, 96}, 12, {40, 90, 200, 255});
  if (layered) p.beginLayer(wb::Effects{.isolate = true}, {36, 36, 50, 40}, 2);
  p.fillRoundedRect({36.5f, 36.5f, 49, 39}, 9, {220, 60, 40, 255});
  if (layered) p.endLayer();
  if (layered) p.endLayer();
}

}  // namespace

TEST_CASE("a layer nested in an isolate layer matches the plain drawing") {
  GpuFixture f;
  wb::DrawList plain, layered;
  {
    wb::Painter p(plain, 1, viewport(1));
    nestedScene(p, false);
  }
  {
    wb::Painter p(layered, 1, viewport(1));
    nestedScene(p, true);
  }
  REQUIRE(layered.layers.size() == 2);
  for (const SDL_FColor clear : {kClear, SDL_FColor{0.2f, 0.3f, 0.4f, 1.f}}) {
    CAPTURE(clear.a);
    const Image a = render(f, plain, clear);
    const Image b = render(f, layered, clear);
    CHECK(f.px(b, 60, 55) == Px{220, 60, 40, 255});  // the nested layer is composited
    const Diff d = diff(a, b);
    CHECK_MESSAGE(d.max <= 1, "max difference " << d.max << " at " << d.x << ", " << d.y);
  }
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("a backdrop blurs a glowing layer drawn before it") {
  GpuFixture f;
  wb::DrawList dl;
  {
    wb::Painter p(dl, 1, viewport(1));
    p.fillRect({0, 0, kSize, kSize}, {0, 0, 0, 255});
    p.beginLayer(wb::Effects{.spread = wb::SpreadEffect{.color = {0, 255, 0, 255}, .radius = 8}}, {24, 24, 24, 24}, 1);
    p.fillRect({24, 24, 24, 24}, {0, 255, 0, 255});
    p.endLayer();
    p.backdrop(wb::BackdropBlur{.radius = 8}, {16, 16, 64, 64}, 8);
  }
  const Image img = render(f, dl, kBlack);
  const Px centre = f.px(img, 36, 36);  // the square's centre, under the panel
  CAPTURE(centre);
  CHECK(centre[1] > 100);
  CHECK(centre[0] <= 2);
  CHECK(centre[3] == 255);
  CHECK(f.px(img, 52, 36)[1] > 0);  // the glow, 4 px outside the square, blurred too
  CHECK(f.px(img, 100, 100) == Px{0, 0, 0, 255});
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("a target format whose pipelines fail is not tried again every frame") {
  GpuFixture f;
  constexpr auto kOther = SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM;
  if (!SDL_GPUTextureSupportsFormat(f.device, kOther, SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET))
    return;
  // The new format's ui pipeline is made, its layer pipeline fails: the set is refused.
  wb::sdl3::detail::RendererAccess::injectPipelineFailures(*f.renderer, 1, 1);
  const Image first = f.renderList(plainSquare(), kOther, kBlack, kSize, kSize);
  CHECK(f.px(first, 64, 64) == Px{0, 0, 0, 255});  // a target without pipelines is cleared only
  const std::uint64_t created = f.renderer->stats().pipelinesCreated;
  for (int i = 0; i < 3; ++i) {
    const Image again = f.renderList(plainSquare(), kOther, kBlack, kSize, kSize);
    CHECK(f.px(again, 64, 64) == Px{0, 0, 0, 255});
  }
  CHECK(f.renderer->stats().pipelinesCreated == created);  // the failure is remembered
}

TEST_CASE("no pipeline is created after the first frame") {
  GpuFixture f;
  wb::Context ctx;
  ctx.setRenderer(f.renderer.get());
  auto& w = ctx.createWindow({.size{kSize, kSize}});
  auto& canvas = w.root().add<wb::Canvas>();
  std::vector<wb::sdl3::test::MakesTexture*> tiles;
  for (int i = 0; i < 4; ++i) {
    const float x = 8 + static_cast<float>(i % 2) * 60, y = 8 + static_cast<float>(i / 2) * 60;
    tiles.push_back(&wb::sdl3::test::addAt(canvas, {x, y, x + 50, y + 50}));
  }
  // Effects appear and disappear: glow, outline, dissolve, wobble, backdrop, isolate and none.
  const std::array<wb::Effects, 7> kinds{
      wb::Effects{.spread = wb::SpreadEffect{}},
      wb::Effects{.spread = wb::SpreadEffect{.kind = wb::SpreadKind::Outline, .radius = 2}},
      wb::Effects{.color = wb::ColorEffect{.kind = wb::ColorEffectKind::Dissolve, .amount = 0.4f}},
      wb::Effects{.deform = wb::DeformEffect{}},
      wb::Effects{.backdrop = wb::BackdropBlur{}},
      wb::Effects{.isolate = true},
      wb::Effects{}};
  SDL_GPUTexture* t = f.makeTarget(kFormat, kSize, kSize);
  std::uint64_t afterFirst = 0;
  for (int frame = 0; frame < 60; ++frame) {
    for (std::size_t i = 0; i < tiles.size(); ++i)
      tiles[i]->setEffects(kinds[(static_cast<std::size_t>(frame) + i) % kinds.size()]);
    ctx.update(1.0 / 60);
    ctx.prepareFrame();
    SDL_GPUCommandBuffer* cmd = f.acquire();
    f.renderer->beginFrame(cmd);
    f.renderer->setTarget(w.id(), GpuFixture::target(t, kFormat, kSize, kSize, true));
    const std::uint64_t beforeRender = f.renderer->stats().pipelinesCreated;
    ctx.render();
    f.wait(f.submit(cmd));
    CHECK(f.renderer->stats().pipelinesCreated == beforeRender);  // never inside a draw
    if (frame == 0) afterFirst = f.renderer->stats().pipelinesCreated;
  }
  CHECK(afterFirst > 0);
  CHECK(f.renderer->stats().pipelinesCreated == afterFirst);
  CHECK(f.renderer->stats().layerPasses > 0);
  CHECK(f.renderer->stats().backdropCaptures > 0);
  CHECK(f.gpuWarnings == 0);
  ctx.setRenderer(nullptr);
}

TEST_CASE("prepareFrame creates the frame's layer textures before the command buffer") {
  GpuFixture f;
  wb::Context ctx;
  ctx.setRenderer(f.renderer.get());
  auto& w = ctx.createWindow({.size{kSize, kSize}});
  auto& canvas = w.root().add<wb::Canvas>();
  auto& tile = wb::sdl3::test::addAt(canvas, {20, 20, 80, 80});
  tile.setEffects(wb::Effects{.spread = wb::SpreadEffect{.radius = 6}});
  auto& panel = wb::sdl3::test::addAt(canvas, {70, 70, 120, 120});
  panel.setEffects(wb::Effects{.backdrop = wb::BackdropBlur{}});
  SDL_GPUTexture* t = f.makeTarget(kFormat, kSize, kSize);
  for (int frame = 0; frame < 2; ++frame) {
    ctx.update(1.0 / 60);
    ctx.prepareFrame();
    const std::uint64_t created = f.renderer->stats().layerTexturesCreated;
    if (frame == 0) CHECK(created > 0);
    SDL_GPUCommandBuffer* cmd = f.acquire();
    f.renderer->beginFrame(cmd);
    f.renderer->setTarget(w.id(), GpuFixture::target(t, kFormat, kSize, kSize, true));
    ctx.render();
    f.wait(f.submit(cmd));
    CHECK(f.renderer->stats().layerTexturesCreated == created);  // none while `cmd` is open
  }
  CHECK(f.renderer->stats().layerTexturesLive > 0);
  ctx.setRenderer(nullptr);
}
