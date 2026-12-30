#include <doctest/doctest.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "app_detail.hpp"
#include "app_renderer.hpp"
#include "gpu_support.hpp"
#include "renderer_access.hpp"
#if defined(WB_SDL3_HAS_TEXT) && WB_SDL3_HAS_TEXT
#include <widgetbox/text.hpp>
#endif

using wb::sdl3::Renderer;
using wb::sdl3::test::addAt;
using wb::sdl3::test::GpuFixture;
using wb::sdl3::test::pxNear;
using wb::sdl3::test::Px;
using wb::sdl3::test::ValidationScope;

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

// One frame through the Context: update, then render (paint and the renderer's render()).
void renderFrame(wb::Context& ctx) {
  ctx.requestRedraw();
  ctx.update(0);
  ctx.render();
}

// A Context on an owning renderer (no window claimed: render() acquires, records and submits
// with no swapchain) with a window holding a red texture and, when text is built, a Label, so
// the registry holds the white texture, the red one and the font atlas.
struct OwningScene {
  std::unique_ptr<Renderer> renderer = Renderer::createOwning({.debug = true});
  wb::Context ctx;
  OwningScene() {
    REQUIRE_MESSAGE(renderer != nullptr, SDL_GetError());
    ctx.setRenderer(renderer.get());
#if defined(WB_SDL3_HAS_TEXT) && WB_SDL3_HAS_TEXT
    wb::text::install(ctx);
#endif
    auto& w = ctx.createWindow({.size{64, 64}});
    auto& canvas = w.root().add<wb::Canvas>();
    addAt(canvas, {0, 0, 32, 64});
#if defined(WB_SDL3_HAS_TEXT) && WB_SDL3_HAS_TEXT
    canvas.add<wb::Label>("WidgetBox").layout().offsets = {0, 0, 0, 32};
#endif
  }
  OwningScene(const OwningScene&) = delete;
  OwningScene& operator=(const OwningScene&) = delete;
};

#if defined(WB_SDL3_HAS_TEXT) && WB_SDL3_HAS_TEXT
constexpr std::size_t kSceneTextures = 3;  // white, red, at least one atlas page
#else
constexpr std::size_t kSceneTextures = 2;  // white, red
#endif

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

TEST_CASE("a paused owning renderer acquires and submits nothing until it is unpaused") {
  ValidationScope v;
  OwningScene s;
  renderFrame(s.ctx);
  REQUIRE(s.renderer->submittedFrames() == 1);
  s.renderer->setPaused(true);
  for (int i = 0; i < 3; ++i) renderFrame(s.ctx);
  CHECK(s.renderer->submittedFrames() == 1);
  CHECK(s.renderer->consecutiveFrameFailures() == 0);
  s.renderer->setPaused(false);
  renderFrame(s.ctx);
  CHECK(s.renderer->submittedFrames() == 2);
  CHECK(s.renderer->consecutiveFrameFailures() == 0);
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

TEST_CASE("injected failures are counted and a successful submit resets the count") {
  ValidationScope v;
  OwningScene s;
  renderFrame(s.ctx);
  CHECK(s.renderer->consecutiveFrameFailures() == 0);
  CHECK(s.renderer->submittedFrames() == 1);
  wb::sdl3::detail::RendererAccess::injectFrameFailures(*s.renderer, 2);
  renderFrame(s.ctx);
  CHECK(s.renderer->consecutiveFrameFailures() == 1);
  renderFrame(s.ctx);
  CHECK(s.renderer->consecutiveFrameFailures() == 2);
  renderFrame(s.ctx);
  CHECK(s.renderer->consecutiveFrameFailures() == 0);

  // A paused renderer acquires nothing, so it counts nothing.
  wb::sdl3::detail::RendererAccess::injectFrameFailures(*s.renderer, 1);
  s.renderer->setPaused(true);
  renderFrame(s.ctx);
  CHECK(s.renderer->consecutiveFrameFailures() == 0);
  s.renderer->setPaused(false);
  renderFrame(s.ctx);
  CHECK(s.renderer->consecutiveFrameFailures() == 1);
}

TEST_CASE("recreateDevice and Context deviceLost/resume re-upload every texture including the font atlas") {
  ValidationScope v;
  OwningScene s;
  renderFrame(s.ctx);
  const std::size_t n = s.renderer->textureCount();
  CHECK(n >= kSceneTextures);

  wb::sdl3::detail::RendererAccess::injectFrameFailures(*s.renderer, 3);
  for (int i = 0; i < 3; ++i) renderFrame(s.ctx);
  REQUIRE(s.renderer->consecutiveFrameFailures() == 3);

  s.ctx.deviceLost();
  REQUIRE_MESSAGE(s.renderer->recreateDevice(), SDL_GetError());
  // A new SDL_GPUDevice may reuse the freed one's address: the counts below prove the re-creation.
  CHECK(s.renderer->device() != nullptr);
  CHECK(s.renderer->textureCount() == 0);
  CHECK(s.renderer->gpuTexturesCreated() == 0);
  CHECK(s.renderer->consecutiveFrameFailures() == 0);
  CHECK(s.renderer->submittedFrames() == 0);
  s.ctx.resume();
  CHECK(s.renderer->textureCount() == n);
  CHECK(s.renderer->gpuTexturesCreated() == n);
  renderFrame(s.ctx);
  CHECK(s.renderer->consecutiveFrameFailures() == 0);
  CHECK(s.renderer->submittedFrames() == 1);
}

TEST_CASE("recreateDevice refuses in borrowing mode") {
  GpuFixture f;
  f.ensureWhite();
  SDL_ClearError();
  CHECK_FALSE(f.renderer->recreateDevice());
  CHECK(std::string(SDL_GetError()) != "");
  CHECK(f.renderer->device() == f.device);
  CHECK(f.renderer->hasTexture(wb::TextureId{1}));
}

TEST_CASE("a renderer whose re-creation failed is inert and destructs cleanly") {
  ValidationScope v;
  auto r = Renderer::createOwning({.debug = true});
  REQUIRE(r);
  const std::byte red[4]{std::byte{255}, std::byte{0}, std::byte{0}, std::byte{255}};
  r->createTexture(wb::TextureId{5}, {1, 1, wb::PixelFormat::RGBA8}, red);
  REQUIRE(r->textureCount() == 1);

  wb::sdl3::detail::RendererAccess::injectRecreateFailure(*r);
  SDL_ClearError();
  CHECK_FALSE(r->recreateDevice());
  CHECK(std::string(SDL_GetError()) != "");
  CHECK(r->device() == nullptr);
  CHECK(r->textureCount() == 0);
  CHECK(r->gpuTexturesCreated() == 0);
  CHECK_FALSE(r->hasTexture(wb::TextureId{5}));
  CHECK(r->consecutiveFrameFailures() == 0);

  // Every call is a no-op.
  r->createTexture(wb::TextureId{6}, {1, 1, wb::PixelFormat::RGBA8}, red);
  r->updateTexture(wb::TextureId{6}, 0, 0, 1, 1, red);
  r->destroyTexture(wb::TextureId{5});
  r->setExternalTexture(wb::TextureId{7}, nullptr);
  CHECK_FALSE(r->hasExternalTexture(wb::TextureId{7}));
  CHECK(r->textureCount() == 0);
  wb::sdl3::detail::RendererAccess::injectFrameFailures(*r, 1);
  wb::DrawList dl;
  const wb::FrameOutput fo{wb::WindowId{1}, {64.f, 64.f}, 1, &dl};
  r->render({&fo, 1});
  r->render({&fo, 1});
  CHECK(r->consecutiveFrameFailures() == 0);
  r->waitIdle();
  r->releaseWindow(wb::WindowId{1});

  SUBCASE("a later re-creation recovers") {
    REQUIRE_MESSAGE(r->recreateDevice(), SDL_GetError());
    CHECK(r->device() != nullptr);
    r->createTexture(wb::TextureId{6}, {1, 1, wb::PixelFormat::RGBA8}, red);
    CHECK(r->textureCount() == 1);
    // The injected failure waited for a render() that acquires.
    r->render({&fo, 1});
    CHECK(r->consecutiveFrameFailures() == 1);
    r->render({&fo, 1});
    CHECK(r->consecutiveFrameFailures() == 0);
  }
  SUBCASE("it is destroyed in the failed state, holding a recorded window") {
    SDL_Window* window = SDL_CreateWindow("wb failed state", 64, 64, SDL_WINDOW_HIDDEN);
    REQUIRE_MESSAGE(window != nullptr, SDL_GetError());
    CHECK(r->claimWindow(wb::WindowId{2}, window));
    CHECK(r->claimedWindows() == std::vector<wb::WindowId>{wb::WindowId{2}});
    // A driver with VK_EXT_headless_surface (RADV, lavapipe) lets the offscreen driver claim
    // windows, so the failure is injected rather than left to the re-claim.
    wb::sdl3::detail::RendererAccess::injectRecreateFailure(*r);
    CHECK_FALSE(r->recreateDevice());
    CHECK(r->device() == nullptr);
    r.reset();  // ASan: no device or core is touched
    SDL_DestroyWindow(window);
  }
  r.reset();
}

TEST_CASE("App's device-loss host recovers a Context and an owning renderer through the injection seams") {
  ValidationScope v;
  std::unique_ptr<wb::detail::AppRenderer> app;  // before the scene: the Context goes first
  OwningScene s;
  Renderer& renderer = *s.renderer;
  app = wb::detail::wrapSdl3Renderer(std::move(s.renderer));
  std::vector<wb::Lifecycle> seen;
  wb::detail::AppDeviceLossHost host(s.ctx, *app, [&] { seen.push_back(wb::Lifecycle::DeviceReset); });
  wb::detail::DeviceLossPolicy policy;
  std::uint32_t last = 0;
  renderFrame(s.ctx);
  const std::size_t n = renderer.textureCount();

  // Each failed frame requests the next one, so detection never waits for an input event.
  wb::sdl3::detail::RendererAccess::injectFrameFailures(renderer, 3);
  for (int i = 0; i < 2; ++i) {
    renderFrame(s.ctx);
    CHECK_FALSE(wb::detail::stepDeviceLoss(policy, host, last, 0).has_value());
    CHECK(s.ctx.needsRedraw());
  }
  CHECK(seen.empty());

  // The third failure re-creates; the first attempt fails, the context stays device-lost.
  wb::sdl3::detail::RendererAccess::injectRecreateFailure(renderer);
  renderFrame(s.ctx);
  const auto wait = wb::detail::stepDeviceLoss(policy, host, last, 0);
  REQUIRE(wait.has_value());
  CHECK(*wait == doctest::Approx(1.0));
  CHECK(renderer.device() == nullptr);
  CHECK(seen.empty());

  // Backgrounded meanwhile: the attempt waits for the foreground, with no wake.
  s.ctx.suspend();
  renderer.setPaused(true);
  CHECK_FALSE(wb::detail::stepDeviceLoss(policy, host, last, 2).has_value());
  CHECK(renderer.device() == nullptr);
  renderer.setPaused(false);
  s.ctx.resume();

  CHECK_FALSE(wb::detail::stepDeviceLoss(policy, host, last, 2).has_value());
  CHECK(seen == std::vector<wb::Lifecycle>{wb::Lifecycle::DeviceReset});
  CHECK(renderer.device() != nullptr);
  CHECK(renderer.textureCount() == n);
  CHECK_FALSE(s.ctx.suspended());
  renderFrame(s.ctx);
  CHECK(renderer.consecutiveFrameFailures() == 0);
}
