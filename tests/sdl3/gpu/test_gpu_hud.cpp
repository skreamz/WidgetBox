#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <vector>

#include <SDL3/SDL_stdinc.h>

#include "gpu_support.hpp"
#include "hud_window.hpp"
#include "widgetbox/effects.hpp"
#if defined(WB_SDL3_HAS_TEXT) && WB_SDL3_HAS_TEXT
#include "widgetbox/text.hpp"
#endif

// The HUD widgets on the SDL3 renderer (Layer 3f, Decisions "GPU, parity and crispness"):
// - the HUD window (tests/common/hud_window.hpp: a minimap, a compass, world anchors with an edge
//   indicator and live transients) drawn plain and wrapped in an isolate layer at 1x, 1.5x, 2x
//   and 3x; the Vulkan renderer's half, and the two renderers against each other, is
//   test_vk_hud_parity.cpp;
// - crispness: a Rect minimap at heading 0 and scale 2 samples its map 1:1, matching
//   Painter::image of the same texture region clipped to the same rect.

using wb::sdl3::test::GpuFixture;

namespace {

constexpr auto kFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
constexpr SDL_FColor kClear{0, 0, 0, 0};

// A layer against the plain drawing: within 2 (R22: the compass's ticks, labels and markers lie on
// its translucent background, so the plain drawing rounds each blend to 8 bits and the layer
// rounds once). Measured 2 at every scale on RADV. The renderers against each other are within 1
// (test_vk_hud_parity.cpp).
constexpr int kTolerance = 2;

using Image = std::vector<std::uint8_t>;

Image renderCtx(GpuFixture& f, wb::Context& ctx, const wb::Window& w, int pw, int ph) {
  ctx.prepareFrame();
  SDL_GPUTexture* target = f.makeTarget(kFormat, pw, ph);
  SDL_GPUCommandBuffer* cmd = f.acquire();
  f.renderer->beginFrame(cmd);
  f.renderer->setTarget(w.id(), GpuFixture::target(target, kFormat, pw, ph, true, kClear));
  ctx.render();
  f.wait(f.submit(cmd));
  return f.download(target, pw, ph);
}

struct Diff {
  int max = 0;
  std::size_t at = 0;
};
Diff diff(const Image& a, const Image& b) {
  Diff d;
  for (std::size_t i = 0; i < a.size() && i < b.size(); ++i) {
    const int v = std::abs(int(a[i]) - int(b[i]));
    if (v > d.max) {
      d.max = v;
      d.at = i / 4;
    }
  }
  return d;
}

// Texels that differ from the top-left one (the window's background) by more than 8.
std::size_t inked(const Image& img) {
  std::size_t n = 0;
  for (std::size_t i = 0; i + 3 < img.size(); i += 4) {
    int d = 0;
    for (std::size_t k = 0; k < 4; ++k) d = std::max(d, std::abs(int(img[i + k]) - int(img[k])));
    n += d > 8;
  }
  return n;
}

}  // namespace

TEST_CASE("the HUD window matches across renderers at 1, 1.5, 2 and 3") {
  GpuFixture f;
  for (const float scale : {1.f, 1.5f, 2.f, 3.f}) {
    CAPTURE(scale);
    wb::Context ctx;
    ctx.setRenderer(f.renderer.get());
#if defined(WB_SDL3_HAS_TEXT) && WB_SDL3_HAS_TEXT
    wb::text::install(ctx);
#endif
    const wb::test::HudWindow h = wb::test::buildHudWindow(ctx, scale);
    REQUIRE(h.map != wb::TextureId::Invalid);
    REQUIRE(h.anchors->atEdge(*h.edge));
    REQUIRE(h.transients->liveCount() == 4);
    const int pw = static_cast<int>(std::lround(320 * scale)), ph = static_cast<int>(std::lround(200 * scale));
    const Image plain = renderCtx(f, ctx, *h.window, pw, ph);
    // The map, the compass, the labels and the transients drew (a blank window matches itself).
    CHECK(static_cast<double>(inked(plain)) > 9000.0 * scale * scale);
    h.content->setEffects(wb::Effects{.isolate = true});
    ctx.update(0);
    const wb::sdl3::Renderer::Stats before = f.renderer->stats();
    const Image layered = renderCtx(f, ctx, *h.window, pw, ph);
    const wb::sdl3::Renderer::Stats after = f.renderer->stats();
    CHECK(after.layerPasses + after.layerCacheHits == before.layerPasses + before.layerCacheHits + 1);
    const Diff d = diff(plain, layered);
    if (const char* m = SDL_getenv("WB_PARITY_MEASURE"); m != nullptr && *m != '\0' && *m != '0')
      MESSAGE("measure: hud-identity | SDL3 " << scale << "x | " << d.max);
    CHECK_MESSAGE(d.max <= kTolerance, "max difference " << d.max << " at " << d.at % static_cast<std::size_t>(pw)
                                                         << ", " << d.at / static_cast<std::size_t>(pw));
    ctx.setRenderer(nullptr);
  }
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("the minimap samples its map 1:1 at scale 2") {
  GpuFixture f;
  wb::Context ctx;
  ctx.setRenderer(f.renderer.get());
  namespace hud = wb::test;
  wb::Window& w = hud::buildCrispnessWindow(ctx);
  const Image img = renderCtx(f, ctx, w, hud::kCrispPixelW, hud::kCrispPixelH);
  // The interior pixels against the reference's.
  int worst = 0, worstX = 0, worstY = 0;
  int distinct = 0;
  for (int y = hud::kCrispInteriorLo; y < hud::kCrispInteriorHi; ++y) {
    for (int x = hud::kCrispInteriorLo; x < hud::kCrispInteriorHi; ++x) {
      const wb::sdl3::test::Px a = f.px(img, x, y), b = f.px(img, x + hud::kCrispShift, y);
      for (std::size_t c = 0; c < 4; ++c) {
        const int d = std::abs(a[c] - b[c]);
        if (d > worst) {
          worst = d;
          worstX = x;
          worstY = y;
        }
      }
      if (x > hud::kCrispInteriorLo && f.px(img, x - 1, y) != a) ++distinct;
    }
  }
  if (const char* m = SDL_getenv("WB_PARITY_MEASURE"); m != nullptr && *m != '\0' && *m != '0')
    MESSAGE("measure: minimap-crispness | SDL3 2x | " << worst);
  CHECK_MESSAGE(worst <= 1, "max difference " << worst << " at " << worstX << ", " << worstY << ": "
                                              << f.px(img, worstX, worstY) << " vs "
                                              << f.px(img, worstX + hud::kCrispShift, worstY));
  // The map drew there: its cells change colour along every row.
  CHECK(distinct > 44 * 40);  // of 44 x 43 neighbour pairs
  ctx.setRenderer(nullptr);
  CHECK(f.gpuWarnings == 0);
}
