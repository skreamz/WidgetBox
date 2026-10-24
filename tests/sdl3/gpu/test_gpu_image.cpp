#include <doctest/doctest.h>

#include <cstddef>
#include <fstream>
#include <iterator>
#include <span>
#include <string>

#include "gpu_support.hpp"
#include "widgetbox/image.hpp"

using wb::sdl3::test::GpuFixture;
using wb::sdl3::test::pxNear;
using wb::sdl3::test::Px;

namespace {

std::string readAsset(const char* name) {
  std::ifstream in(std::string(WB_TEST_ASSETS_DIR) + "/" + name, std::ios::binary);
  REQUIRE_MESSAGE(in.good(), "cannot open test asset " << name);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

}  // namespace

#define WB_CHECK_PX(actual, expected, tolerance) \
  CHECK_MESSAGE(pxNear((actual), (expected), (tolerance)), "got " << (actual) << ", want " << (expected))

TEST_CASE("a decoded PNG drawn by an Image widget reads back its pixels") {
  GpuFixture f;
  wb::Context ctx;
  ctx.setRenderer(f.renderer.get());
  auto& w = ctx.createWindow({.size{64, 64}});
  {
    const std::string png = readAsset("quadrants.png");
    auto asset = wb::loadImage(ctx, std::as_bytes(std::span(png)));
    REQUIRE(asset);
    // A Canvas child at the default point anchor sits at (0, 0) at its measured size: 4x4, 1:1.
    auto& image = w.root().add<wb::Canvas>().add<wb::Image>(*asset);
    ctx.update(0);
    REQUIRE(image.bounds().w == doctest::Approx(4));
    REQUIRE(image.bounds().h == doctest::Approx(4));
    ctx.prepareFrame();

    SDL_GPUTexture* t = f.makeTarget();
    SDL_GPUCommandBuffer* cmd = f.acquire();
    f.renderer->beginFrame(cmd);
    f.renderer->setTarget(w.id(), GpuFixture::target(t, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, 64, 64, true));
    ctx.render();
    f.wait(f.submit(cmd));

    const auto img = f.download(t);
    WB_CHECK_PX(f.px(img, 0, 0), (Px{255, 0, 0, 255}), 1);
    WB_CHECK_PX(f.px(img, 3, 0), (Px{0, 255, 0, 255}), 1);
    WB_CHECK_PX(f.px(img, 0, 3), (Px{0, 0, 255, 255}), 1);
    WB_CHECK_PX(f.px(img, 3, 3), (Px{128, 128, 128, 255}), 2);  // 50 % white over black
    CHECK(f.px(img, 8, 8) == Px{0, 0, 0, 255});
  }  // ~ImageAsset destroys the texture while the Context is alive; no frame follows
  CHECK(f.gpuWarnings == 0);
}
