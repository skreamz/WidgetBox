#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <string>

#include "gpu_support.hpp"

using wb::sdl3::test::GpuFixture;
using wb::sdl3::test::pxNear;
using wb::sdl3::test::Px;

namespace {

constexpr wb::Rect kFull{0, 0, 64, 64};
constexpr wb::Rect kUnitUv{0, 0, 1, 1};
constexpr int kHostSize = 16;
// Premultiplied 50 % green.
constexpr SDL_FColor kHostColor{0, 0.5f, 0, 0.5f};
constexpr Px kGreenOverBlack{0, 128, 0, 255};

// A texture the host owns and renders into: sampled by WidgetBox, released by the test.
SDL_GPUTexture* makeHostTexture(GpuFixture& f) {
  SDL_GPUTextureCreateInfo ti{};
  ti.type = SDL_GPU_TEXTURETYPE_2D;
  ti.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
  ti.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
  ti.width = kHostSize;
  ti.height = kHostSize;
  ti.layer_count_or_depth = 1;
  ti.num_levels = 1;
  SDL_GPUTexture* t = SDL_CreateGPUTexture(f.device, &ti);
  REQUIRE_MESSAGE(t != nullptr, SDL_GetError());
  return t;
}

// The host's own render pass: clears `t` to kHostColor in its own command buffer.
void hostRender(GpuFixture& f, SDL_GPUTexture* t) {
  SDL_GPUCommandBuffer* cmd = f.acquire();
  SDL_GPUColorTargetInfo color{};
  color.texture = t;
  color.clear_color = kHostColor;
  color.load_op = SDL_GPU_LOADOP_CLEAR;
  color.store_op = SDL_GPU_STOREOP_STORE;
  SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color, 1, nullptr);
  REQUIRE_MESSAGE(pass != nullptr, SDL_GetError());
  SDL_EndGPURenderPass(pass);
  f.wait(f.submit(cmd));
}

// Draws texture `id` over the whole 64x64 target, cleared to opaque black, and returns the
// centre pixel.
Px drawImage(GpuFixture& f, wb::TextureId id) {
  wb::DrawList dl;
  wb::Painter p(dl, 1, kFull);
  p.image(id, kFull, kUnitUv);
  const auto img = f.renderList(dl);
  return f.px(img, 32, 32);
}

}  // namespace

#define WB_CHECK_PX(actual, expected, tolerance) \
  CHECK_MESSAGE(pxNear((actual), (expected), (tolerance)), "got " << (actual) << ", want " << (expected))

TEST_CASE("a host-rendered texture is drawn with Painter::image") {
  GpuFixture f;
  wb::Context ctx;
  ctx.setRenderer(f.renderer.get());
  SDL_GPUTexture* tex = makeHostTexture(f);
  hostRender(f, tex);

  const std::uint64_t created = f.renderer->gpuTexturesCreated();
  const std::size_t count = f.renderer->textureCount();
  const wb::TextureId id = f.renderer->registerExternal(ctx, tex, kHostSize, kHostSize);
  REQUIRE(id != wb::TextureId::Invalid);
  CHECK(f.renderer->hasExternalTexture(id));
  CHECK_FALSE(f.renderer->hasTexture(id));
  CHECK(f.renderer->textureCount() == count);
  CHECK(f.renderer->gpuTexturesCreated() == created);  // never through createTexture

  WB_CHECK_PX(drawImage(f, id), kGreenOverBlack, 2);
  CHECK(f.renderer->gpuTexturesCreated() == created);

  ctx.destroyTexture(id);  // the host destruction rule: unbind, then release
  SDL_WaitForGPUIdle(f.device);
  SDL_ReleaseGPUTexture(f.device, tex);
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("an unbound or destroyed external texture is skipped and never released by the renderer") {
  GpuFixture f;
  wb::Context ctx;
  ctx.setRenderer(f.renderer.get());
  SDL_GPUTexture* tex = makeHostTexture(f);
  hostRender(f, tex);
  const wb::TextureId id = f.renderer->registerExternal(ctx, tex, kHostSize, kHostSize);
  REQUIRE(id != wb::TextureId::Invalid);

  f.renderer->setExternalTexture(id, nullptr);
  CHECK_FALSE(f.renderer->hasExternalTexture(id));
  CHECK(drawImage(f, id) == Px{0, 0, 0, 255});

  f.renderer->setExternalTexture(id, tex);
  WB_CHECK_PX(drawImage(f, id), kGreenOverBlack, 2);

  ctx.destroyTexture(id);
  CHECK_FALSE(f.renderer->hasExternalTexture(id));
  CHECK(drawImage(f, id) == Px{0, 0, 0, 255});

  ctx.setRenderer(nullptr);
  SDL_WaitForGPUIdle(f.device);
  f.renderer.reset();

  // The host samples its texture in its own pass after the renderer is gone: it is still alive.
  SDL_GPUTexture* dst = f.makeTarget();
  SDL_GPUCommandBuffer* cmd = f.acquire();
  SDL_GPUBlitInfo blit{};
  blit.source.texture = tex;
  blit.source.w = kHostSize;
  blit.source.h = kHostSize;
  blit.destination.texture = dst;
  blit.destination.w = 64;
  blit.destination.h = 64;
  blit.load_op = SDL_GPU_LOADOP_DONT_CARE;
  blit.filter = SDL_GPU_FILTER_NEAREST;
  SDL_BlitGPUTexture(cmd, &blit);
  f.wait(f.submit(cmd));
  const auto img = f.download(dst);
  WB_CHECK_PX(f.px(img, 32, 32), (Px{0, 128, 0, 128}), 2);

  SDL_ReleaseGPUTexture(f.device, tex);
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("registerExternal rejects a null texture or a non-positive size") {
  GpuFixture f;
  wb::Context ctx;
  ctx.setRenderer(f.renderer.get());
  SDL_GPUTexture* tex = makeHostTexture(f);

  SDL_ClearError();
  CHECK(f.renderer->registerExternal(ctx, nullptr, kHostSize, kHostSize) == wb::TextureId::Invalid);
  CHECK(std::string(SDL_GetError()).size() > 0);
  CHECK(f.renderer->registerExternal(ctx, tex, 0, kHostSize) == wb::TextureId::Invalid);
  CHECK(f.renderer->registerExternal(ctx, tex, kHostSize, -1) == wb::TextureId::Invalid);
  // Nothing was registered: the next texture gets the first user id.
  CHECK(ctx.createExternalTexture({1, 1, wb::PixelFormat::RGBA8}) == wb::TextureId{2});
  CHECK_FALSE(f.renderer->hasExternalTexture(wb::TextureId{2}));

  // setExternalTexture ignores Invalid and the built-in white texture.
  SDL_ClearError();
  f.renderer->setExternalTexture(wb::TextureId::Invalid, tex);
  CHECK(std::string(SDL_GetError()).size() > 0);
  f.renderer->setExternalTexture(wb::TextureId{1}, tex);
  CHECK_FALSE(f.renderer->hasExternalTexture(wb::TextureId::Invalid));
  CHECK_FALSE(f.renderer->hasExternalTexture(wb::TextureId{1}));
  CHECK(f.renderer->hasTexture(wb::TextureId{1}));

  SDL_ReleaseGPUTexture(f.device, tex);
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("binding replaces a renderer texture under the id, and createTexture replaces the binding") {
  GpuFixture f;
  wb::Context ctx;
  ctx.setRenderer(f.renderer.get());
  SDL_GPUTexture* tex = makeHostTexture(f);
  hostRender(f, tex);

  const wb::TextureId id{50};
  const std::byte red[4]{std::byte{255}, std::byte{0}, std::byte{0}, std::byte{255}};
  f.renderer->createTexture(id, {1, 1, wb::PixelFormat::RGBA8}, red);  // its upload stays queued
  const std::size_t count = f.renderer->textureCount();
  f.renderer->setExternalTexture(id, tex);
  CHECK_FALSE(f.renderer->hasTexture(id));
  CHECK(f.renderer->textureCount() == count - 1);
  WB_CHECK_PX(drawImage(f, id), kGreenOverBlack, 2);

  f.renderer->createTexture(id, {1, 1, wb::PixelFormat::RGBA8}, red);
  CHECK_FALSE(f.renderer->hasExternalTexture(id));
  WB_CHECK_PX(drawImage(f, id), (Px{255, 0, 0, 255}), 2);

  SDL_WaitForGPUIdle(f.device);
  SDL_ReleaseGPUTexture(f.device, tex);
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("an external texture stays bound across deviceLost and resume") {
  GpuFixture f;
  wb::Context ctx;
  ctx.setRenderer(f.renderer.get());
  SDL_GPUTexture* tex = makeHostTexture(f);
  hostRender(f, tex);
  const wb::TextureId id = f.renderer->registerExternal(ctx, tex, kHostSize, kHostSize);
  REQUIRE(id != wb::TextureId::Invalid);
  WB_CHECK_PX(drawImage(f, id), kGreenOverBlack, 2);

  ctx.deviceLost();
  ctx.resume();  // re-creates every renderer texture, never the external one
  CHECK(f.renderer->hasExternalTexture(id));
  CHECK_FALSE(f.renderer->hasTexture(id));
  WB_CHECK_PX(drawImage(f, id), kGreenOverBlack, 2);

  ctx.destroyTexture(id);
  SDL_WaitForGPUIdle(f.device);
  SDL_ReleaseGPUTexture(f.device, tex);
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("an external texture registered and destroyed while suspended is unbound on resume") {
  GpuFixture f;
  wb::Context ctx;
  ctx.setRenderer(f.renderer.get());
  SDL_GPUTexture* tex = makeHostTexture(f);
  ctx.suspend();
  const wb::TextureId id = f.renderer->registerExternal(ctx, tex, kHostSize, kHostSize);
  REQUIRE(id != wb::TextureId::Invalid);
  CHECK(f.renderer->hasExternalTexture(id));
  ctx.destroyTexture(id);
  CHECK(f.renderer->hasExternalTexture(id));  // until resume
  SDL_ReleaseGPUTexture(f.device, tex);       // safe: a suspended Context renders nothing
  ctx.resume();
  CHECK_FALSE(f.renderer->hasExternalTexture(id));
  CHECK(drawImage(f, id) == Px{0, 0, 0, 255});
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("a layer sampling an external texture is never cached and shows the host's new contents") {
  GpuFixture f;
  SDL_GPUTexture* tex = makeHostTexture(f);
  const auto hostClear = [&](SDL_FColor c) {
    SDL_GPUCommandBuffer* cmd = f.acquire();
    SDL_GPUColorTargetInfo color{};
    color.texture = tex;
    color.clear_color = c;
    color.load_op = SDL_GPU_LOADOP_CLEAR;
    color.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color, 1, nullptr);
    REQUIRE_MESSAGE(pass != nullptr, SDL_GetError());
    SDL_EndGPURenderPass(pass);
    f.wait(f.submit(cmd));
  };
  hostClear({0, 1, 0, 1});
  const wb::TextureId id{40};
  f.renderer->setExternalTexture(id, tex);
  wb::DrawList dl;
  {
    wb::Painter p(dl, 1, kFull);
    p.beginLayer(wb::Effects{.isolate = true}, kFull, 9);
    p.image(id, kFull, kUnitUv);
    p.endLayer();
  }
  CHECK(f.px(f.renderList(dl), 32, 32) == Px{0, 255, 0, 255});
  CHECK(f.px(f.renderList(dl), 32, 32) == Px{0, 255, 0, 255});
  // The host draws into its texture without telling WidgetBox (R18): the layer shows it.
  hostClear({1, 0, 0, 1});
  CHECK(f.px(f.renderList(dl), 32, 32) == Px{255, 0, 0, 255});
  const wb::sdl3::Renderer::Stats s = f.renderer->stats();
  CHECK(s.layerPasses == 3);
  CHECK(s.layerCacheHits == 0);

  f.renderer->setExternalTexture(id, nullptr);
  SDL_WaitForGPUIdle(f.device);
  SDL_ReleaseGPUTexture(f.device, tex);
}
