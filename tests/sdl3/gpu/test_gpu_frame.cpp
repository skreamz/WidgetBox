#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>

#include "gpu_support.hpp"
#if defined(WB_SDL3_HAS_TEXT) && WB_SDL3_HAS_TEXT
#include "widgetbox/text.hpp"
#endif

using wb::sdl3::test::GpuFixture;
using wb::sdl3::test::pxNear;
using wb::sdl3::test::Px;

namespace {

constexpr auto kFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;

// Twin of MakesTexture in tests/core/test_backend.cpp (a separate executable).
// Creates a red 1x1 texture on its first paint, then always draws it over its bounds.
struct MakesTexture : wb::Widget {
  wb::TextureId id = wb::TextureId::Invalid;
  void paintContent(wb::Painter& p) override {
    if (id == wb::TextureId::Invalid) {
      const std::byte red[4]{std::byte{255}, std::byte{0}, std::byte{0}, std::byte{255}};
      id = context()->createTexture({1, 1, wb::PixelFormat::RGBA8}, red);
    }
    p.image(id, bounds(), {0, 0, 1, 1});
  }
};

// A MakesTexture placed on a Canvas at `edges` (left, top, right, bottom), window-relative.
MakesTexture& addAt(wb::Widget& canvas, wb::Insets edges) {
  auto& m = canvas.add<MakesTexture>();
  m.layout().offsets = edges;
  return m;
}

// A Canvas filling the window, holding a MakesTexture at its left half {0, 0, 32, 64}.
wb::Canvas& leftHalfCanvas(wb::Window& w) {
  auto& canvas = w.root().add<wb::Canvas>();
  addAt(canvas, {0, 0, 32, 64});
  return canvas;
}

}  // namespace

#define WB_CHECK_PX(actual, expected, tolerance) \
  CHECK_MESSAGE(pxNear((actual), (expected), (tolerance)), "got " << (actual) << ", want " << (expected))

TEST_CASE("prepareFrame creates every texture before the host acquires its command buffer") {
  GpuFixture f;
  wb::Context ctx;
  ctx.setRenderer(f.renderer.get());
  auto& w = ctx.createWindow({.size{64, 64}});
  leftHalfCanvas(w);
  ctx.update(0);
  ctx.prepareFrame();
  const std::uint64_t n = f.renderer->gpuTexturesCreated();

  SDL_GPUTexture* t = f.makeTarget();
  SDL_GPUCommandBuffer* cmd = f.acquire();
  f.renderer->beginFrame(cmd);
  f.renderer->setTarget(w.id(), GpuFixture::target(t, kFormat, 64, 64, true));
  ctx.render();
  CHECK(f.renderer->gpuTexturesCreated() == n);
  f.wait(f.submit(cmd));

  const auto img = f.download(t);
  WB_CHECK_PX(f.px(img, 16, 32), (Px{255, 0, 0, 255}), 2);
  CHECK(f.px(img, 48, 32) == Px{0, 0, 0, 255});
  CHECK(f.gpuWarnings == 0);
}

#if defined(WB_SDL3_HAS_TEXT) && WB_SDL3_HAS_TEXT
TEST_CASE("a frame that overflows the atlas creates its pages in prepareFrame, also after eviction") {
  GpuFixture f;
  wb::Context ctx;
  auto theme = std::make_shared<wb::Theme>(ctx.theme());
  theme->rule({"Label"}, {.foreground = wb::Color{255, 255, 255, 255}, .fontSize = 24});
  ctx.setTheme(theme);
  ctx.setRenderer(f.renderer.get());
  wb::text::install(ctx, {.pageSize = 32, .maxPages = 1});
  auto& w = ctx.createWindow({.size{64, 64}});
  auto& label = w.root().add<wb::Label>("WidgetBox");

  std::uint64_t pagesBefore = 0, pagesAfter = 0;
  for (int frame = 0; frame < 2; ++frame) {
    CAPTURE(frame);
    ctx.update(0);
    pagesBefore = f.renderer->gpuTexturesCreated();
    ctx.prepareFrame();
    pagesAfter = f.renderer->gpuTexturesCreated();
    SDL_GPUTexture* t = f.makeTarget();
    SDL_GPUCommandBuffer* cmd = f.acquire();
    f.renderer->beginFrame(cmd);
    f.renderer->setTarget(w.id(), GpuFixture::target(t, kFormat, 64, 64, true));
    ctx.render();
    CHECK(f.renderer->gpuTexturesCreated() == pagesAfter);
    f.wait(f.submit(cmd));

    if (frame == 1) {
      // The first frame left more than one page, so this prepareFrame evicted and re-created them.
      CHECK(pagesAfter > pagesBefore);
      const auto img = f.download(t);
      const wb::Rect b = label.bounds();
      REQUIRE(b.w > 0);
      int brightest = 0;
      for (int y = static_cast<int>(b.y); y < static_cast<int>(b.y + b.h) && y < 64; ++y)
        for (int x = static_cast<int>(b.x); x < static_cast<int>(b.x + b.w) && x < 64; ++x)
          brightest = std::max(brightest, f.px(img, x, y)[0]);
      CHECK(brightest >= 250);
    }
  }
  CHECK(f.gpuWarnings == 0);
}
#endif

TEST_CASE("the old order without prepareFrame warns once and still draws") {
  GpuFixture f;
  wb::Context ctx;
  ctx.setRenderer(f.renderer.get());
  auto& w = ctx.createWindow({.size{64, 64}});
  auto& canvas = leftHalfCanvas(w);

  // 1c-1 order: the texture is created inside render(), while `cmd` is open.
  ctx.update(0);
  SDL_GPUTexture* t = f.makeTarget();
  SDL_GPUCommandBuffer* cmd = f.acquire();
  f.renderer->beginFrame(cmd);
  f.renderer->setTarget(w.id(), GpuFixture::target(t, kFormat, 64, 64, true));
  const std::uint64_t n = f.renderer->gpuTexturesCreated();
  ctx.render();
  CHECK(f.renderer->gpuTexturesCreated() == n + 1);
  f.wait(f.submit(cmd));
  const auto img = f.download(t);
  WB_CHECK_PX(f.px(img, 16, 32), (Px{255, 0, 0, 255}), 2);
  CHECK(f.px(img, 48, 32) == Px{0, 0, 0, 255});
  CHECK(f.gpuWarnings == 1);
  CHECK(f.gpuErrors == 1);  // logged at ERROR, so SDL shows it with no host setup

  // A second late texture in the next old-order frame does not warn again.
  addAt(canvas, {32, 0, 64, 64});
  ctx.update(0);
  SDL_GPUTexture* t2 = f.makeTarget();
  cmd = f.acquire();
  f.renderer->beginFrame(cmd);
  f.renderer->setTarget(w.id(), GpuFixture::target(t2, kFormat, 64, 64, true));
  ctx.render();
  CHECK(f.renderer->gpuTexturesCreated() == n + 2);
  f.wait(f.submit(cmd));
  const auto img2 = f.download(t2);
  WB_CHECK_PX(f.px(img2, 48, 32), (Px{255, 0, 0, 255}), 2);
  CHECK(f.gpuWarnings == 1);
  CHECK(f.gpuErrors == 1);
}

TEST_CASE("owning-mode texture creation never warns") {
  GpuFixture f;
  auto owning = wb::sdl3::Renderer::createOwning();
  REQUIRE_MESSAGE(owning != nullptr, SDL_GetError());
  wb::Context ctx;
  ctx.setRenderer(owning.get());
  auto& w = ctx.createWindow({.size{64, 64}});
  auto& m = addAt(w.root().add<wb::Canvas>(), {0, 0, 32, 64});
  ctx.update(0);
  const std::uint64_t n = owning->gpuTexturesCreated();
  // A beginFrame(cmd) in owning mode is ignored, so texture creation does not see an open buffer.
  SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(owning->device());
  REQUIRE_MESSAGE(cmd != nullptr, SDL_GetError());
  owning->beginFrame(cmd);
  ctx.render();  // no window is claimed: it paints, creates the texture and submits the upload
  CHECK(SDL_SubmitGPUCommandBuffer(cmd));
  CHECK(m.id != wb::TextureId::Invalid);
  CHECK(owning->gpuTexturesCreated() == n + 1);
  CHECK(f.gpuWarnings == 0);
}
