#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <vector>

#include "gpu_support.hpp"
#include "widgetbox/effects.hpp"
#include "widgetbox/painter.hpp"

// Renderer::trimMemory (4d): between frames it releases every layer-cache and pool texture, whatever
// its age, and the next frame renders the same pixels (the layers are rendered again).

using wb::sdl3::test::GpuFixture;

namespace {

constexpr auto kFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
constexpr int kSize = 128;
constexpr SDL_FColor kClear{0, 0, 0, 0};

using Image = std::vector<std::uint8_t>;

Image render(GpuFixture& f, const wb::DrawList& dl) { return f.renderList(dl, kFormat, kClear, kSize, kSize); }

// A white square with a glow and a tinted square with a drop shadow, each through its own cached layer.
wb::DrawList layered() {
  wb::DrawList dl;
  wb::Painter p(dl, 1, {0, 0, kSize, kSize});
  const wb::Rect a{16, 16, 32, 32};
  p.beginLayer(wb::Effects{.spread = wb::SpreadEffect{.radius = 6}}, a, 1);
  p.fillRect(a, {255, 255, 255, 255});
  p.endLayer();
  const wb::Rect b{64, 64, 40, 30};
  const wb::ColorEffect tint{.kind = wb::ColorEffectKind::Tint, .color = {40, 160, 230, 255}, .amount = 0.5f};
  p.beginLayer(wb::Effects{.color = tint}, b, 2);
  p.fillRoundedRect(b, 6, {200, 40, 40, 255});
  p.endLayer();
  return dl;
}

int maxDiff(const Image& a, const Image& b) {
  int d = a.size() == b.size() ? 0 : 255;
  for (std::size_t i = 0; i < a.size() && i < b.size(); ++i) d = std::max(d, std::abs(int(a[i]) - int(b[i])));
  return d;
}

}  // namespace

TEST_CASE("the SDL GPU renderer's trimMemory frees idle layer textures and keeps the frame identical") {
  GpuFixture f;
  const wb::DrawList dl = layered();
  const Image first = render(f, dl);
  const auto s0 = f.renderer->stats();
  REQUIRE(s0.layerTexturesLive > 0);
  REQUIRE(s0.layerPasses == 2);

  const std::size_t freed = f.renderer->trimMemory();
  CHECK(freed > 0);
  CHECK(freed % 8 == 0);  // R16G16B16A16_FLOAT texels
  CHECK(f.renderer->stats().layerTexturesLive == 0);
  CHECK(f.renderer->trimMemory() == 0);  // nothing left to free

  const Image again = render(f, dl);
  CHECK(maxDiff(first, again) == 0);
  const auto s1 = f.renderer->stats();
  CHECK(s1.layerPasses == 4);  // both layers rendered again: their cache went with the textures
  CHECK(s1.layerTexturesLive == s0.layerTexturesLive);
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("the SDL GPU renderer's trimMemory frees nothing before the first frame") {
  GpuFixture f;
  CHECK(f.renderer->trimMemory() == 0);
}
