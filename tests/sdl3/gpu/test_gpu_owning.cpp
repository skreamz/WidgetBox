#include <doctest/doctest.h>

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include "gpu_support.hpp"
#include "renderer_access.hpp"

using wb::sdl3::Renderer;
using wb::sdl3::RendererOptions;
using wb::sdl3::test::ValidationScope;

namespace {

struct HiddenWindow {
  SDL_Window* window = SDL_CreateWindow("wb owning test", 64, 64, SDL_WINDOW_HIDDEN);
  HiddenWindow() { REQUIRE_MESSAGE(window != nullptr, SDL_GetError()); }
  ~HiddenWindow() { SDL_DestroyWindow(window); }
  HiddenWindow(const HiddenWindow&) = delete;
  HiddenWindow& operator=(const HiddenWindow&) = delete;
};

wb::FrameOutput frameFor(const wb::DrawList& dl, wb::WindowId id) { return {id, {64.f, 64.f}, 1, &dl}; }

// A second owning renderer that tries to claim `window` first. Where the driver can present to
// the offscreen driver's windows (VK_EXT_headless_surface: RADV, lavapipe) it holds the claim, and
// SDL refuses a second claim of a claimed window; elsewhere the driver refuses every claim. Either
// way the claim under test fails, on every driver. Destroy it before the window.
std::unique_ptr<Renderer> claimedElsewhere(SDL_Window* window) {
  auto blocker = Renderer::createOwning();
  REQUIRE(blocker);
  (void)blocker->claimWindow(wb::WindowId{99}, window);
  return blocker;
}

}  // namespace

TEST_CASE("createOwning creates its own device") {
  ValidationScope v;
  auto r = Renderer::createOwning();
  REQUIRE(r);
  CHECK(r->owning());
  CHECK(r->device() != nullptr);
  CHECK(r->device() != wb::sdl3::test::gpuDevice());
  CHECK(r->claimedWindows().empty());
}

TEST_CASE("createOwning honours the options and fails cleanly for an unknown driver") {
  ValidationScope v;
  RendererOptions debug;
  debug.debug = true;
  auto r = Renderer::createOwning(debug);
  REQUIRE(r);
  const char* driver = SDL_GetGPUDeviceDriver(r->device());
  REQUIRE(driver != nullptr);

  RendererOptions same;
  same.driver = driver;
  auto again = Renderer::createOwning(same);
  REQUIRE(again);
  CHECK(std::string(SDL_GetGPUDeviceDriver(again->device())) == driver);

  RendererOptions bogus;
  bogus.driver = "no-such-driver";
  SDL_ClearError();
  CHECK(Renderer::createOwning(bogus) == nullptr);
  CHECK(std::string(SDL_GetError()) != "");
}

TEST_CASE("claiming an offscreen window fails cleanly and render skips it") {
  ValidationScope v;
  auto r = Renderer::createOwning();
  REQUIRE(r);
  HiddenWindow w;
  const auto blocker = claimedElsewhere(w.window);
  SDL_ClearError();
  CHECK_FALSE(r->claimWindow(wb::WindowId{1}, w.window));
  CHECK(std::string(SDL_GetError()) != "");
  CHECK(r->claimedWindows().empty());

  const std::byte px[4]{std::byte{255}, std::byte{0}, std::byte{0}, std::byte{255}};
  r->createTexture(wb::TextureId{5}, {1, 1, wb::PixelFormat::RGBA8}, px);
  wb::DrawList dl;
  wb::Painter p(dl, 1, {0, 0, 64, 64});
  p.fillRect({8, 8, 16, 16}, {255, 0, 0, 255});
  const wb::FrameOutput fo = frameFor(dl, wb::WindowId{1});
  r->render({&fo, 1});
  r->render({&fo, 1});
  CHECK(r->textureCount() == 1);
  CHECK(r->hasTexture(wb::TextureId{5}));
  CHECK(r->claimedWindows().empty());
}

TEST_CASE("an owning renderer submits an empty frame and keeps texture bookkeeping") {
  ValidationScope v;
  auto r = Renderer::createOwning();
  REQUIRE(r);
  const std::byte px[4]{std::byte{1}, std::byte{2}, std::byte{3}, std::byte{255}};
  r->createTexture(wb::TextureId{1}, {1, 1, wb::PixelFormat::RGBA8}, px);
  const std::byte cov[2 * 2]{};
  r->createTexture(wb::TextureId{2}, {2, 2, wb::PixelFormat::R8}, cov);
  CHECK(r->textureCount() == 2);
  r->updateTexture(wb::TextureId{2}, 0, 0, 1, 1, std::span<const std::byte>(cov, 1));
  r->render({});  // submits the staged uploads without any window
  r->destroyTexture(wb::TextureId{1});
  CHECK_FALSE(r->hasTexture(wb::TextureId{1}));
  CHECK(r->hasTexture(wb::TextureId{2}));
  r->render({});
  CHECK(r->textureCount() == 1);
}

TEST_CASE("owning mode ignores beginFrame and setTarget") {
  ValidationScope v;
  auto r = Renderer::createOwning();
  REQUIRE(r);
  wb::DrawList dl;
  const wb::FrameOutput fo = frameFor(dl, wb::WindowId{1});
  r->beginFrame(nullptr);
  r->setTarget(wb::WindowId{1}, {nullptr, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, 64, 64, true, {0, 0, 0, 1}});
  r->render({&fo, 1});  // must not use the stale target or crash
  CHECK(r->claimedWindows().empty());
}

TEST_CASE("releaseWindow ignores unknown ids, borrowing renderers cannot claim") {
  ValidationScope v;
  HiddenWindow w;
  auto owning = Renderer::createOwning();
  REQUIRE(owning);
  owning->releaseWindow(wb::WindowId{42});
  CHECK(owning->claimedWindows().empty());
  CHECK_FALSE(owning->claimWindow(wb::WindowId{1}, nullptr));

  auto borrowing = Renderer::createBorrowing(wb::sdl3::test::gpuDevice());
  REQUIRE(borrowing);
  CHECK_FALSE(borrowing->owning());
  SDL_ClearError();
  CHECK_FALSE(borrowing->claimWindow(wb::WindowId{1}, w.window));
  CHECK(std::string(SDL_GetError()) != "");
  borrowing->releaseWindow(wb::WindowId{1});
  CHECK(borrowing->claimedWindows().empty());
}

TEST_CASE("a failed claim holds no window, so destroying it and then the renderer is clean") {
  ValidationScope v;
  auto r = Renderer::createOwning();
  REQUIRE(r);
  {
    HiddenWindow w;
    const auto blocker = claimedElsewhere(w.window);  // released before the window dies
    CHECK_FALSE(r->claimWindow(wb::WindowId{1}, w.window));
  }  // the window dies first; the renderer holds no claim on it
  const std::byte px[4]{};
  r->createTexture(wb::TextureId{1}, {1, 1, wb::PixelFormat::RGBA8}, px);
  CHECK(r->textureCount() == 1);
  r.reset();  // queued upload never recorded: teardown waits for idle and destroys the device
  CHECK(r == nullptr);
}

TEST_CASE("vsync off survives recreateDevice and applies to a window claimed later") {
  ValidationScope v;
  using wb::sdl3::detail::RendererAccess;
  auto r = Renderer::createOwning();
  REQUIRE(r);
  CHECK(r->vsync());
  HiddenWindow a, b;
  if (!r->claimWindow(wb::WindowId{1}, a.window)) {
    MESSAGE("this driver cannot present to an offscreen window: " << std::string(SDL_GetError()));
    CHECK(r->setVsync(false));  // kept for a window it can claim
    CHECK_FALSE(r->vsync());
    return;
  }
  CHECK(RendererAccess::presentMode(*r, wb::WindowId{1}) == SDL_GPU_PRESENTMODE_VSYNC);
  const auto best = [&](SDL_Window* w) {
    for (const SDL_GPUPresentMode m : {SDL_GPU_PRESENTMODE_MAILBOX, SDL_GPU_PRESENTMODE_IMMEDIATE})
      if (SDL_WindowSupportsGPUPresentMode(r->device(), w, m)) return m;
    return SDL_GPU_PRESENTMODE_VSYNC;
  };
  const SDL_GPUPresentMode off = best(a.window);
  // What is in use is reported, not what was asked for.
  CHECK(r->setVsync(false) == (off != SDL_GPU_PRESENTMODE_VSYNC));
  CHECK(r->vsync() == (off == SDL_GPU_PRESENTMODE_VSYNC));
  CHECK(RendererAccess::presentMode(*r, wb::WindowId{1}) == off);
  REQUIRE_MESSAGE(r->recreateDevice(), SDL_GetError());
  CHECK(RendererAccess::presentMode(*r, wb::WindowId{1}) == off);
  REQUIRE_MESSAGE(r->claimWindow(wb::WindowId{2}, b.window), SDL_GetError());
  CHECK(RendererAccess::presentMode(*r, wb::WindowId{2}) == off);
  CHECK(r->setVsync(true));
  CHECK(r->vsync());
  CHECK(RendererAccess::presentMode(*r, wb::WindowId{2}) == SDL_GPU_PRESENTMODE_VSYNC);
  r->releaseWindow(wb::WindowId{2});
  CHECK_FALSE(RendererAccess::presentMode(*r, wb::WindowId{2}).has_value());
}

TEST_CASE("setVsync refuses in borrowing mode") {
  ValidationScope v;
  auto r = Renderer::createBorrowing(wb::sdl3::test::gpuDevice());
  REQUIRE(r);
  SDL_ClearError();
  CHECK_FALSE(r->setVsync(false));
  CHECK(std::string(SDL_GetError()) != "");
}
