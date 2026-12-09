#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <string>
#include <vector>

#include "gpu_support.hpp"
#include "renderer_access.hpp"
#include "shaders.hpp"
#include "widgetbox/effects.hpp"
#include "widgetbox/painter.hpp"

// Custom shaders on the SDL3 renderer (3c, Decisions "Custom shaders"): the test shader
// tests/shaders/custom_tint.frag (the layer times params[0..3] times textures[0], through
// wbOutput, times the vertex colour's alpha) registered in whichever format the device takes,
// on a 128 x 128 target cleared to transparent black.

using wb::sdl3::test::GpuFixture;
using wb::sdl3::test::Px;
using wb::sdl3::test::pxNear;

namespace wb::sdl3::test {
// tests/shaders/compiled/custom_tint.frag.*, embedded by tests/CMakeLists.txt.
extern const unsigned char custom_tint_frag_spv[];
extern const std::size_t custom_tint_frag_spv_size;
extern const unsigned char custom_tint_frag_dxil[];
extern const std::size_t custom_tint_frag_dxil_size;
extern const unsigned char custom_tint_frag_msl[];
extern const std::size_t custom_tint_frag_msl_size;
}  // namespace wb::sdl3::test

namespace {

namespace t = wb::sdl3::test;

constexpr auto kFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
constexpr int kSize = 128;
constexpr wb::Color kWhite{255, 255, 255, 255};
constexpr SDL_FColor kClear{0, 0, 0, 0};

using Image = std::vector<std::uint8_t>;

#define WB_CHECK_PX(actual, expected, tolerance) \
  CHECK_MESSAGE(pxNear((actual), (expected), (tolerance)), "got " << (actual) << ", want " << (expected))

std::span<const std::byte> bytes(const unsigned char* data, std::size_t size) {
  return {reinterpret_cast<const std::byte*>(data), size};
}

wb::sdl3::CustomShaderDesc tintDesc() {
  wb::sdl3::CustomShaderDesc d;
  d.spirv = bytes(t::custom_tint_frag_spv, t::custom_tint_frag_spv_size);
  d.msl = bytes(t::custom_tint_frag_msl, t::custom_tint_frag_msl_size);
  d.dxil = bytes(t::custom_tint_frag_dxil, t::custom_tint_frag_dxil_size);
  return d;
}

wb::ShaderId registerTint(GpuFixture& f) {
  std::string error;
  const wb::ShaderId id = f.renderer->registerShader(tintDesc(), &error);
  REQUIRE_MESSAGE(id != wb::ShaderId::Invalid, error);
  CHECK(error.empty());
  return id;
}

// The tint shader `id` with params[0..3] = rgba and textures[0] = `tex`.
wb::CustomShader tint(wb::ShaderId id, std::array<float, 4> rgba, wb::TextureId tex = wb::TextureId::Invalid) {
  wb::CustomShader s;
  s.id = id;
  for (std::size_t i = 0; i < 4; ++i) s.params[i] = rgba[i];
  s.textures[0] = tex;
  return s;
}

Image render(GpuFixture& f, const wb::DrawList& dl, SDL_GPUTextureFormat format = kFormat) {
  return f.renderList(dl, format, kClear, kSize, kSize);
}

wb::Rect viewport() { return {0, 0, kSize, kSize}; }

// A white 32 px square at (48, 48), or `r`, through a layer with `fx`.
wb::DrawList squareWith(const wb::Effects& fx, wb::Color c = kWhite, wb::Rect r = {48, 48, 32, 32}) {
  wb::DrawList dl;
  wb::Painter p(dl, 1, viewport());
  p.beginLayer(fx, r, 1);
  p.fillRect(r, c);
  p.endLayer();
  return dl;
}

// Opaque and translucent shapes, some anti-aliased, through one layer with `fx` over the target.
wb::DrawList sceneWith(const wb::Effects& fx) {
  wb::DrawList dl;
  wb::Painter p(dl, 1, viewport());
  p.beginLayer(fx, {8, 8, 112, 112}, 1);
  p.fillRect({10, 10, 50, 40}, {200, 100, 50, 255});
  p.fillRoundedRect({60, 20, 50, 60}, 9, {40, 160, 230, 150});
  p.fillRoundedRect({20, 70, 40, 40}, 12, {250, 240, 20, 255});
  p.fillRect({70, 90, 40, 20}, {10, 200, 90, 90});
  p.endLayer();
  return dl;
}

int maxDiff(const Image& a, const Image& b) {
  int d = 0;
  for (std::size_t i = 0; i < a.size() && i < b.size(); ++i) d = std::max(d, std::abs(int(a[i]) - int(b[i])));
  return d;
}

// A widget that fills its bounds with white.
struct Fill : wb::Widget {
  void paintContent(wb::Painter& p) override { p.fillRect(bounds(), kWhite); }
};

}  // namespace

TEST_CASE("a registered custom shader shades the layer with its params and textures") {
  GpuFixture f;
  const wb::ShaderId id = registerTint(f);
  CHECK(f.renderer->stats().customShadersLive == 1);
  // textures[0]: opaque (255, 128, 255), so green halves too.
  const wb::TextureId tex{50};
  const std::byte magenta[4]{std::byte{255}, std::byte{128}, std::byte{255}, std::byte{255}};
  f.renderer->createTexture(tex, {1, 1, wb::PixelFormat::RGBA8}, magenta);
  const Image img = render(f, squareWith(wb::Effects{.shader = tint(id, {0.5f, 1, 1, 1}, tex)}));
  WB_CHECK_PX(f.px(img, 64, 64), (Px{128, 128, 255, 255}), 1);
  WB_CHECK_PX(f.px(img, 49, 49), (Px{128, 128, 255, 255}), 1);
  CHECK(f.px(img, 40, 40) == Px{0, 0, 0, 0});  // outside the layer
  // Alpha in params[3] scales the premultiplied colour: half-transparent white.
  const Image half = render(f, squareWith(wb::Effects{.shader = tint(id, {0.5f, 0.5f, 0.5f, 0.5f})}));
  WB_CHECK_PX(f.px(half, 64, 64), (Px{128, 128, 128, 128}), 1);
  // Group opacity reaches the shader through the vertex colour.
  wb::DrawList faded;
  {
    wb::Painter p(faded, 1, viewport());
    p.pushOpacity(0.5f);
    p.beginLayer(wb::Effects{.shader = tint(id, {1, 1, 1, 1})}, {48, 48, 32, 32}, 1);
    p.fillRect({48, 48, 32, 32}, kWhite);
    p.endLayer();
    p.popOpacity();
  }
  WB_CHECK_PX(f.px(render(f, faded), 64, 64), (Px{128, 128, 128, 128}), 1);
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("a custom shader on an sRGB target matches the built-in composite within 1") {
  GpuFixture f;
  const wb::ShaderId id = registerTint(f);
  for (const SDL_GPUTextureFormat format : {kFormat, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB}) {
    CAPTURE(static_cast<int>(format));
    const Image builtIn = render(f, sceneWith(wb::Effects{.isolate = true}), format);
    const Image custom = render(f, sceneWith(wb::Effects{.shader = tint(id, {1, 1, 1, 1})}), format);
    CHECK(maxDiff(builtIn, custom) <= 1);
    WB_CHECK_PX(f.px(custom, 20, 20), (Px{200, 100, 50, 255}), 1);
  }
}

TEST_CASE("shader params changed over frames change the output") {
  // The params change through setEffects from frame to frame (an AnimProperty::ShaderParam track
  // writes the same draw data: tests/core/test_effect_animation.cpp). The layer's content stays
  // cached: params apply at the composite.
  GpuFixture f;
  const wb::ShaderId id = registerTint(f);
  wb::Context ctx;
  ctx.setRenderer(f.renderer.get());
  auto& w = ctx.createWindow({.size{kSize, kSize}});
  auto& canvas = w.root().add<wb::Canvas>();
  auto& tile = canvas.add<Fill>();
  tile.layout().offsets = {32, 32, 96, 96};
  SDL_GPUTexture* target = f.makeTarget(kFormat, kSize, kSize);
  std::vector<int> reds;
  for (int frame = 0; frame < 4; ++frame) {
    const float red = 0.2f + 0.2f * static_cast<float>(frame);
    tile.setEffects(wb::Effects{.shader = tint(id, {red, 1, 1, 1})});
    ctx.update(1.0 / 60);
    ctx.prepareFrame();
    SDL_GPUCommandBuffer* cmd = f.acquire();
    f.renderer->beginFrame(cmd);
    f.renderer->setTarget(w.id(), GpuFixture::target(target, kFormat, kSize, kSize, true, kClear));
    ctx.render();
    f.wait(f.submit(cmd));
    const Image img = f.download(target, kSize, kSize);
    reds.push_back(f.px(img, 64, 64)[0]);
    CHECK(f.px(img, 64, 64)[1] == 255);
    CHECK(reds.back() == doctest::Approx(red * 255).epsilon(0.01));
  }
  for (std::size_t i = 1; i < reds.size(); ++i) CHECK(reds[i] > reds[i - 1]);
  CHECK(f.renderer->stats().layerCacheHits >= 3);
  ctx.setRenderer(nullptr);
}

TEST_CASE("a custom shader with a wobble deform is displaced") {
  GpuFixture f;
  const wb::ShaderId id = registerTint(f);
  const wb::Rect r{32, 32, 64, 64};
  const wb::DeformEffect wobble{.kind = wb::DeformKind::Wobble, .amplitude = 4, .frequency = 1.5f, .speed = 0};
  const Image img = render(f, squareWith(wb::Effects{.deform = wobble, .shader = tint(id, {1, 0, 0, 1})}, kWhite, r));
  const Image flat = render(f, squareWith(wb::Effects{.shader = tint(id, {1, 0, 0, 1})}, kWhite, r));
  int differing = 0;
  for (int y = 32; y < 96; ++y)
    if (f.px(img, 33, y) != f.px(flat, 33, y)) ++differing;
  CHECK(differing > 0);  // the left edge column moves
  CHECK(f.px(img, 64, 64) == Px{255, 0, 0, 255});  // the custom shader shades the mesh
}

TEST_CASE("an unknown shader id composites plainly") {
  GpuFixture f;
  const Image plain = render(f, squareWith(wb::Effects{.isolate = true}, {200, 100, 50, 255}));
  const wb::CustomShader unknown = tint(wb::ShaderId{0x7ffffff0u}, {0.5f, 0.5f, 0.5f, 0.5f});
  const Image img = render(f, squareWith(wb::Effects{.shader = unknown}, {200, 100, 50, 255}));
  CHECK(maxDiff(plain, img) == 0);
  WB_CHECK_PX(f.px(img, 64, 64), (Px{200, 100, 50, 255}), 0);
  CHECK(f.renderer->stats().customShadersLive == 0);
}

TEST_CASE("registering an empty blob fails with a message") {
  GpuFixture f;
  std::string error;
  CHECK(f.renderer->registerShader(wb::sdl3::CustomShaderDesc{}, &error) == wb::ShaderId::Invalid);
  CHECK(!error.empty());
  CHECK(error.find("registerShader") != std::string::npos);
  CHECK(f.renderer->stats().customShadersLive == 0);
  // Without an error string, still Invalid.
  CHECK(f.renderer->registerShader(wb::sdl3::CustomShaderDesc{}) == wb::ShaderId::Invalid);
}

TEST_CASE("registering SPIR-V of 1 to 7 bytes fails with a message") {
  GpuFixture f;
  if (!(SDL_GetGPUShaderFormats(f.device) & SDL_GPU_SHADERFORMAT_SPIRV)) return;  // the device takes no SPIR-V
  const std::byte junk[7]{std::byte{3}, std::byte{2}, std::byte{0x23}, std::byte{7},
                          std::byte{1}, std::byte{2}, std::byte{3}};
  for (std::size_t n = 1; n <= 7; ++n) {
    CAPTURE(n);
    wb::sdl3::CustomShaderDesc d;
    d.spirv = std::span<const std::byte>(junk, n);  // never a whole module: under 5 words
    std::string error;
    CHECK(f.renderer->registerShader(d, &error) == wb::ShaderId::Invalid);
    CHECK(error.find("registerShader") != std::string::npos);
  }
  CHECK(f.renderer->stats().customShadersLive == 0);
}

TEST_CASE("registering bytecode of the wrong stage fails with a message") {
  GpuFixture f;
  const SDL_GPUShaderFormat formats = SDL_GetGPUShaderFormats(f.device);
  const auto vertex = wb::sdl3::detail::shaderBlob(wb::sdl3::detail::ShaderStage::Vertex, formats);
  REQUIRE(vertex.has_value());
  const std::span<const std::byte> code{reinterpret_cast<const std::byte*>(vertex->code.data()), vertex->code.size()};
  wb::sdl3::CustomShaderDesc d;
  if (vertex->format == SDL_GPU_SHADERFORMAT_SPIRV) d.spirv = code;
  if (vertex->format == SDL_GPU_SHADERFORMAT_DXIL) d.dxil = code;
  if (vertex->format == SDL_GPU_SHADERFORMAT_MSL) d.msl = code;
  const std::uint64_t pipelines = f.renderer->stats().pipelinesCreated;
  std::string error;
  CHECK(f.renderer->registerShader(d, &error) == wb::ShaderId::Invalid);
  CHECK_MESSAGE(!error.empty(), "no message");
  MESSAGE("wrong-stage message: " << error);
  CHECK(f.renderer->stats().customShadersLive == 0);
  CHECK(f.renderer->stats().pipelinesCreated == pipelines);
}

TEST_CASE("a custom shader whose pipeline fails for a later format logs once, naming both") {
  GpuFixture f;
  constexpr auto kOther = SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM;
  if (!SDL_GPUTextureSupportsFormat(f.device, kOther, SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET))
    return;
  std::string error;
  const wb::ShaderId id = f.renderer->registerShader(tintDesc(), &error);
  REQUIRE_MESSAGE(id != wb::ShaderId::Invalid, error);
  struct Capture {
    SDL_LogOutputFunction prev = nullptr;
    void* prevData = nullptr;
    std::vector<std::string> errors;
    static void log(void* self, int category, SDL_LogPriority priority, const char* message) {
      auto* c = static_cast<Capture*>(self);
      if (category == SDL_LOG_CATEGORY_GPU && priority >= SDL_LOG_PRIORITY_ERROR) c->errors.emplace_back(message);
      if (c->prev) c->prev(c->prevData, category, priority, message);
    }
  } capture;
  SDL_GetLogOutputFunction(&capture.prev, &capture.prevData);
  SDL_SetLogOutputFunction(&Capture::log, &capture);
  // The new format's ui, layer and blur pipelines are made; the shader's fails.
  wb::sdl3::detail::RendererAccess::injectPipelineFailures(*f.renderer, 1, 3);
  wb::DrawList dl;
  {
    wb::Painter p(dl, 1, {0, 0, 128, 128});
    wb::CustomShader s;
    s.id = id;
    s.params = {1, 1, 1, 1};
    p.beginLayer(wb::Effects{.shader = s}, {48, 48, 32, 32}, 1);
    p.fillRect({48, 48, 32, 32}, {200, 100, 50, 255});
    p.endLayer();
  }
  for (int i = 0; i < 3; ++i) {
    const auto img = f.renderList(dl, kOther, {0, 0, 0, 0}, 128, 128);
    // Composited plainly on that format (B8G8R8A8: blue first).
    WB_CHECK_PX(f.px(img, 64, 64), (Px{50, 100, 200, 255}), 0);
  }
  SDL_SetLogOutputFunction(capture.prev, capture.prevData);
  REQUIRE(capture.errors.size() == 1);
  const std::string& m = capture.errors.front();
  CAPTURE(m);
  CHECK(m.find("custom shader " + std::to_string(static_cast<std::uint32_t>(id))) != std::string::npos);
  CHECK(m.find("format " + std::to_string(static_cast<int>(kOther))) != std::string::npos);
}

TEST_CASE("registration creates its pipelines at once and none later") {
  GpuFixture f;
  // The target format's pipelines first (setTarget creates them), then the shader's: one for the
  // layer format and one for the target format.
  render(f, squareWith(wb::Effects{.isolate = true}));
  const std::uint64_t before = f.renderer->stats().pipelinesCreated;
  const wb::ShaderId id = registerTint(f);
  const std::uint64_t registered = f.renderer->stats().pipelinesCreated;
  CHECK(registered == before + 2);
  for (int frame = 0; frame < 60; ++frame) {
    const float red = static_cast<float>(frame % 10) / 10.f;
    // Composited into the window, and nested in an isolate layer (the layer format's pipeline).
    wb::DrawList dl;
    {
      wb::Painter p(dl, 1, viewport());
      p.beginLayer(wb::Effects{.shader = tint(id, {red, 1, 1, 1})}, {8, 8, 40, 40}, 1);
      p.fillRect({8, 8, 40, 40}, kWhite);
      p.endLayer();
      p.beginLayer(wb::Effects{.isolate = true}, {60, 60, 50, 50}, 2);
      p.beginLayer(wb::Effects{.shader = tint(id, {1, red, 1, 1})}, {64, 64, 40, 40}, 3);
      p.fillRect({64, 64, 40, 40}, kWhite);
      p.endLayer();
      p.endLayer();
    }
    const Image img = render(f, dl);
    if (frame == 5) {
      WB_CHECK_PX(f.px(img, 20, 20), (Px{128, 255, 255, 255}), 1);
      WB_CHECK_PX(f.px(img, 80, 80), (Px{255, 128, 255, 255}), 1);
    }
  }
  CHECK(f.renderer->stats().pipelinesCreated == registered);
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("releasing a shader used by a frame in flight is deferred") {
  GpuFixture f;
  f.ensureWhite();
  const wb::ShaderId id = registerTint(f);
  const wb::DrawList dl = squareWith(wb::Effects{.shader = tint(id, {1, 0, 1, 1})});
  SDL_GPUTexture* target = f.makeTarget(kFormat, kSize, kSize);
  SDL_GPUCommandBuffer* cmd = f.acquire();
  f.renderer->beginFrame(cmd);
  f.renderer->setTarget(wb::WindowId{1}, GpuFixture::target(target, kFormat, kSize, kSize, true, kClear));
  const wb::FrameOutput fo = GpuFixture::frame(dl, wb::WindowId{1}, kSize, kSize);
  f.renderer->render({&fo, 1});
  // Released while the recorded command buffer still names its pipeline: SDL keeps the pipeline
  // until the command buffer completes.
  f.renderer->releaseShader(id);
  CHECK(f.renderer->stats().customShadersLive == 0);
  f.wait(f.submit(cmd));
  WB_CHECK_PX(f.px(f.download(target, kSize, kSize), 64, 64), (Px{255, 0, 255, 255}), 1);
  // Later frames no longer know the id: the layer composites plainly.
  WB_CHECK_PX(f.px(render(f, dl), 64, 64), (Px{255, 255, 255, 255}), 0);
  // Releasing an unknown or already released id does nothing.
  f.renderer->releaseShader(id);
  f.renderer->releaseShader(wb::ShaderId::Invalid);
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("registerShaderAs registers under the given id once") {
  GpuFixture f;
  const wb::ShaderId id = wb::detail::nextShaderId();
  std::string error;
  CHECK(f.renderer->registerShaderAs(id, tintDesc(), &error) == id);
  CHECK(error.empty());
  // The same id again, and Invalid, fail with a message.
  CHECK(f.renderer->registerShaderAs(id, tintDesc(), &error) == wb::ShaderId::Invalid);
  CHECK(!error.empty());
  error.clear();
  CHECK(f.renderer->registerShaderAs(wb::ShaderId::Invalid, tintDesc(), &error) == wb::ShaderId::Invalid);
  CHECK(!error.empty());
  CHECK(f.renderer->stats().customShadersLive == 1);
  WB_CHECK_PX(f.px(render(f, squareWith(wb::Effects{.shader = tint(id, {0, 1, 0, 1})})), 64, 64),
              (Px{0, 255, 0, 255}), 0);
}
