#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <vector>

#include <SDL3/SDL_stdinc.h>

#include "game_input_window.hpp"
#include "gpu_support.hpp"
#include "widgetbox/effects.hpp"
#if defined(WB_SDL3_HAS_TEXT) && WB_SDL3_HAS_TEXT
#include "widgetbox/text.hpp"
#endif

// Button prompts and touch controls on the SDL3 renderer (Layer 3e, Decisions "Crispness and
// parity"): the game input window (tests/common/game_input_window.hpp: one prompt per family, a
// held virtual stick and a pressed touch button), drawn plain and wrapped in an isolate layer at
// 1x, 1.5x, 2x and 3x. The Vulkan renderer's half, and the two renderers against each other, is
// test_vk_game_input_parity.cpp.

using wb::sdl3::test::GpuFixture;

namespace {

constexpr auto kFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
constexpr SDL_FColor kClear{0, 0, 0, 0};

// R22: the prompt glyphs' rims and the stick's knob are drawn over the anti-aliased edges of
// translucent or anti-aliased fills (overlapping translucency), so a layer may round once where
// the plain drawing rounds twice: within 2. Measured 1 at every scale on RADV.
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

TEST_CASE("prompt glyphs and touch controls match the plain drawing at 1x, 1.5x, 2x and 3x") {
  GpuFixture f;
  for (const float scale : {1.f, 1.5f, 2.f, 3.f}) {
    CAPTURE(scale);
    wb::Context ctx;
    ctx.setRenderer(f.renderer.get());
#if defined(WB_SDL3_HAS_TEXT) && WB_SDL3_HAS_TEXT
    wb::text::install(ctx);
#endif
    const wb::test::GameInputWindow g = wb::test::buildGameInputWindow(ctx, scale);
    REQUIRE(g.stick->active());
    REQUIRE(g.stick->value().x > 0.3f);
    REQUIRE(g.button->down());
    const int pw = static_cast<int>(std::lround(240 * scale)), ph = static_cast<int>(std::lround(160 * scale));
    const Image plain = renderCtx(f, ctx, *g.window, pw, ph);
    // The prompts, the stick and the button drew (a blank window would match itself).
    CHECK(static_cast<double>(inked(plain)) > 2500.0 * scale * scale);
    g.content->setEffects(wb::Effects{.isolate = true});
    ctx.update(0);
    const wb::sdl3::Renderer::Stats before = f.renderer->stats();
    const Image layered = renderCtx(f, ctx, *g.window, pw, ph);
    const wb::sdl3::Renderer::Stats after = f.renderer->stats();
    CHECK(after.layerPasses + after.layerCacheHits == before.layerPasses + before.layerCacheHits + 1);
    const Diff d = diff(plain, layered);
    if (const char* m = SDL_getenv("WB_PARITY_MEASURE"); m != nullptr && *m != '\0' && *m != '0')
      MESSAGE("measure: game-input-identity | SDL3 " << scale << "x | " << d.max);
    CHECK_MESSAGE(d.max <= kTolerance, "max difference " << d.max << " at " << d.at % static_cast<std::size_t>(pw)
                                                         << ", " << d.at / static_cast<std::size_t>(pw));
    ctx.setRenderer(nullptr);
  }
  CHECK(f.gpuWarnings == 0);
}
