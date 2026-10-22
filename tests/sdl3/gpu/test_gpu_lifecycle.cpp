#include <doctest/doctest.h>

#include "gpu_support.hpp"

using wb::sdl3::test::addAt;
using wb::sdl3::test::GpuFixture;
using wb::sdl3::test::pxNear;
using wb::sdl3::test::Px;

namespace {

constexpr auto kFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;

// The host's own pass: clears `t` to `color`.
void hostClear(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* t, SDL_FColor color) {
  SDL_GPUColorTargetInfo ct{};
  ct.texture = t;
  ct.clear_color = color;
  ct.load_op = SDL_GPU_LOADOP_CLEAR;
  ct.store_op = SDL_GPU_STOREOP_STORE;
  SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &ct, 1, nullptr);
  REQUIRE_MESSAGE(pass != nullptr, SDL_GetError());
  SDL_EndGPURenderPass(pass);
}

}  // namespace

#define WB_CHECK_PX(actual, expected, tolerance) \
  CHECK_MESSAGE(pxNear((actual), (expected), (tolerance)), "got " << (actual) << ", want " << (expected))

TEST_CASE("a paused renderer records nothing and keeps uploads queued") {
  GpuFixture f;
  wb::Context ctx;
  ctx.setRenderer(f.renderer.get());
  auto& w = ctx.createWindow({.size{64, 64}});
  auto& m = addAt(w.root().add<wb::Canvas>(), {0, 0, 32, 64});
  CHECK_FALSE(f.renderer->paused());

  // Paused: the frame's texture is created (its upload queued), but render() records nothing,
  // not even the clear, so the host's sentinel survives.
  ctx.update(0);
  ctx.prepareFrame();
  REQUIRE(m.id != wb::TextureId::Invalid);
  f.renderer->setPaused(true);
  CHECK(f.renderer->paused());
  SDL_GPUTexture* t = f.makeTarget();
  SDL_GPUCommandBuffer* cmd = f.acquire();
  hostClear(cmd, t, {0, 0, 1, 1});
  f.renderer->beginFrame(cmd);
  f.renderer->setTarget(w.id(), GpuFixture::target(t, kFormat, 64, 64, true));
  ctx.render();
  f.wait(f.submit(cmd));
  auto img = f.download(t);
  CHECK(f.px(img, 16, 32) == Px{0, 0, 255, 255});
  CHECK(f.px(img, 48, 32) == Px{0, 0, 255, 255});

  // Unpaused: the next frame draws the texture whose upload stayed queued.
  f.renderer->setPaused(false);
  ctx.requestRedraw();
  ctx.update(0);
  ctx.prepareFrame();
  SDL_GPUTexture* t2 = f.makeTarget();
  cmd = f.acquire();
  f.renderer->beginFrame(cmd);
  f.renderer->setTarget(w.id(), GpuFixture::target(t2, kFormat, 64, 64, true));
  ctx.render();
  f.wait(f.submit(cmd));
  img = f.download(t2);
  WB_CHECK_PX(f.px(img, 16, 32), (Px{255, 0, 0, 255}), 2);
  CHECK(f.px(img, 48, 32) == Px{0, 0, 0, 255});
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("waitIdle returns with no work in flight") {
  GpuFixture f;
  SDL_GPUTexture* t = f.makeTarget();
  SDL_GPUCommandBuffer* cmd = f.acquire();
  hostClear(cmd, t, {0, 1, 0, 1});
  SDL_GPUFence* fence = f.submit(cmd);
  f.renderer->waitIdle();
  CHECK(SDL_QueryGPUFence(f.device, fence));
  SDL_ReleaseGPUFence(f.device, fence);
}
