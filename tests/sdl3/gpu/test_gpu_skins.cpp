#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "gpu_support.hpp"
#include "widgetbox/effects.hpp"
#include "widgetbox/skin.hpp"
#include "widgetbox/theme.hpp"

// Skins on the SDL3 renderer (3d, Decisions "Crispness and parity"): opaque art at its own density
// is texel-exact, an atlas neighbour never bleeds into a scaled skin, tints and cross-fades blend
// within 1, an external texture draws as a skin (also through a texture name that rebinds), and
// a part's custom shader composites its skin. Every skin is drawn by real widgets through a
// Context, on RGBA8_UNORM targets cleared to transparent black. tests/vulkan/gpu/test_vk_skins.cpp
// holds the same cases for wb::vulkan.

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
constexpr SDL_FColor kClear{0, 0, 0, 0};
constexpr int kArt = 24;  // the art is 24 x 24 texels, sliced 6 on every side

using Image = std::vector<std::uint8_t>;

// The art's texels: opaque, every one distinct.
Px artTexel(int x, int y) { return {8 + 10 * x, 8 + 10 * y, (37 * x + 59 * y) % 256, 255}; }
// The cross-fade's other image: opaque, other colours.
Px otherTexel(int x, int y) { return {250 - 9 * x, 30 + 7 * y, 200 - 5 * x - 3 * y, 255}; }

// The bleed atlas: 40 x 40 opaque red, with the art's region {8, 8, 24, 24} holding texels whose
// red is at most kBleedRed.
constexpr int kAtlas = 40;
constexpr int kBleedRed = 4 * (kArt - 1);
Px atlasTexel(int x, int y) {
  const bool inside = x >= 8 && x < 8 + kArt && y >= 8 && y < 8 + kArt;
  if (!inside) return {255, 0, 0, 255};
  return {4 * (x - 8), 8 + 10 * (y - 8), 200, 255};
}

template <class Texel>
std::vector<std::byte> pixels(int w, int h, Texel texel) {
  std::vector<std::byte> px(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      const Px p = texel(x, y);
      for (std::size_t c = 0; c < 4; ++c)
        px[(static_cast<std::size_t>(y * w + x)) * 4 + c] = static_cast<std::byte>(p[c]);
    }
  return px;
}

std::vector<std::byte> solid(int w, int h, Px c) {
  return pixels(w, h, [c](int, int) { return c; });
}

// A widget that draws nothing but its own skin (Widget::paint), styled as "SkinBox".
struct SkinBox : wb::Widget {
  std::string_view typeName() const override { return "SkinBox"; }
};

// A SkinBox at `edges` (left, top, right, bottom) on `canvas`, skinned with `skin`.
SkinBox& boxAt(wb::Widget& canvas, wb::Insets edges, const wb::PartSkin& skin) {
  auto& b = canvas.add<SkinBox>();
  b.layout().offsets = edges;
  b.setSkin(skin);
  return b;
}

wb::Insets edgesOf(wb::Rect r) { return {r.x, r.y, r.x + r.w, r.y + r.h}; }

wb::NineSlice skinOf(wb::TextureId tex, wb::Size size, float density = 1, wb::Rect region = {}) {
  wb::NineSlice n;
  n.texture = tex;
  n.textureSize = size;
  n.region = region;
  n.slice = {6, 6, 6, 6};
  n.density = density;
  return n;
}

// One frame of `ctx` (prepared, then rendered) into a fresh pw x ph target, read back.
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

// A host-owned texture (SAMPLER and COLOR_TARGET) holding `px` (w x h RGBA8), uploaded by the
// host itself; released by the caller.
SDL_GPUTexture* hostTexture(GpuFixture& f, int w, int h, const std::vector<std::byte>& px) {
  SDL_GPUTextureCreateInfo ti{};
  ti.type = SDL_GPU_TEXTURETYPE_2D;
  ti.format = kFormat;
  ti.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
  ti.width = static_cast<Uint32>(w);
  ti.height = static_cast<Uint32>(h);
  ti.layer_count_or_depth = 1;
  ti.num_levels = 1;
  SDL_GPUTexture* tex = SDL_CreateGPUTexture(f.device, &ti);
  REQUIRE_MESSAGE(tex != nullptr, SDL_GetError());
  SDL_GPUTransferBufferCreateInfo bi{};
  bi.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
  bi.size = static_cast<Uint32>(px.size());
  SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(f.device, &bi);
  REQUIRE_MESSAGE(tb != nullptr, SDL_GetError());
  void* mapped = SDL_MapGPUTransferBuffer(f.device, tb, false);
  REQUIRE_MESSAGE(mapped != nullptr, SDL_GetError());
  std::memcpy(mapped, px.data(), px.size());
  SDL_UnmapGPUTransferBuffer(f.device, tb);
  SDL_GPUCommandBuffer* cmd = f.acquire();
  SDL_GPUCopyPass* cp = SDL_BeginGPUCopyPass(cmd);
  SDL_GPUTextureTransferInfo src{};
  src.transfer_buffer = tb;
  SDL_GPUTextureRegion dst{};
  dst.texture = tex;
  dst.w = static_cast<Uint32>(w);
  dst.h = static_cast<Uint32>(h);
  dst.d = 1;
  SDL_UploadToGPUTexture(cp, &src, &dst, false);
  SDL_EndGPUCopyPass(cp);
  f.wait(f.submit(cmd));
  SDL_ReleaseGPUTransferBuffer(f.device, tb);
  return tex;
}

std::string str(const Px& p) {
  return "{" + std::to_string(p[0]) + ", " + std::to_string(p[1]) + ", " + std::to_string(p[2]) + ", " +
         std::to_string(p[3]) + "}";
}

// Checks that the w x h pixels of `img` at (x0, y0) equal want(x, y) within `tolerance`, naming
// the first mismatch.
template <class Want>
void expectPixels(const GpuFixture& f, const Image& img, int x0, int y0, int w, int h, Want want, int tolerance,
                  const std::string& what) {
  int wrong = 0;
  std::string first;
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      const Px got = f.px(img, x0 + x, y0 + y), expected = want(x, y);
      if (pxNear(got, expected, tolerance)) continue;
      if (wrong++ == 0)
        first = "(" + std::to_string(x) + ", " + std::to_string(y) + "): got " + str(got) + ", want " + str(expected);
    }
  CHECK_MESSAGE(wrong == 0, what << ": " << wrong << " pixels differ, first at " << first);
}

std::span<const std::byte> bytes(const unsigned char* data, std::size_t size) {
  return {reinterpret_cast<const std::byte*>(data), size};
}

wb::ShaderId registerTint(GpuFixture& f) {
  wb::sdl3::CustomShaderDesc d;
  d.spirv = bytes(t::custom_tint_frag_spv, t::custom_tint_frag_spv_size);
  d.msl = bytes(t::custom_tint_frag_msl, t::custom_tint_frag_msl_size);
  d.dxil = bytes(t::custom_tint_frag_dxil, t::custom_tint_frag_dxil_size);
  std::string error;
  const wb::ShaderId id = f.renderer->registerShader(d, &error);
  REQUIRE_MESSAGE(id != wb::ShaderId::Invalid, error);
  return id;
}

// Pixels of `img` equal to `want` within `tolerance`.
std::size_t count(const Image& img, const Px& want, int tolerance) {
  std::size_t n = 0;
  for (std::size_t i = 0; i + 3 < img.size(); i += 4)
    n += pxNear(Px{img[i], img[i + 1], img[i + 2], img[i + 3]}, want, tolerance);
  return n;
}

}  // namespace

TEST_CASE("a skin at its own density is texel-exact") {
  // The art's density equals the scale, so every cell is 1:1: the corners, the edges and the
  // centre all land texel for pixel, sampled linear and nearest.
  GpuFixture f;
  for (const float scale : {1.f, 1.5f, 2.f, 3.f}) {
    CAPTURE(scale);
    wb::Context ctx;
    ctx.setRenderer(f.renderer.get());
    const wb::TextureId art = ctx.createTexture({kArt, kArt, wb::PixelFormat::RGBA8}, pixels(kArt, kArt, artTexel));
    auto& w = ctx.createWindow({.size{96, 96}, .dpiScale = scale});
    auto& canvas = w.root().add<wb::Canvas>();
    // Whole pixels at every scale: 12 and 48 px from the corner, 24 px wide.
    const float side = kArt / scale;
    boxAt(canvas, edgesOf({12 / scale, 12 / scale, side, side}),
          wb::PartSkin{.skin = skinOf(art, {kArt, kArt}, scale)});
    boxAt(canvas, edgesOf({48 / scale, 12 / scale, side, side}),
          wb::PartSkin{.skin = skinOf(art, {kArt, kArt}, scale), .imageFilter = wb::TextureFilter::Nearest});
    ctx.update(0);
    const int px = static_cast<int>(std::lround(96 * scale));
    const Image img = renderCtx(f, ctx, w, px, px);
    expectPixels(f, img, 12, 12, kArt, kArt, artTexel, 0, "linear");
    expectPixels(f, img, 48, 12, kArt, kArt, artTexel, 0, "nearest");
    ctx.setRenderer(nullptr);
  }
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("an atlas neighbour never bleeds into a scaled skin") {
  // The region's neighbours are opaque red; the art's red is at most kBleedRed. Skins magnified,
  // minified (0.75) and stretched at fractional positions, linear and nearest.
  GpuFixture f;
  for (const float scale : {0.75f, 1.5f, 2.f, 3.f}) {
    CAPTURE(scale);
    wb::Context ctx;
    ctx.setRenderer(f.renderer.get());
    const wb::TextureId atlas =
        ctx.createTexture({kAtlas, kAtlas, wb::PixelFormat::RGBA8}, pixels(kAtlas, kAtlas, atlasTexel));
    auto& w = ctx.createWindow({.size{128, 64}, .dpiScale = scale});
    auto& canvas = w.root().add<wb::Canvas>();
    const wb::NineSlice skin = skinOf(atlas, {kAtlas, kAtlas}, 1, {8, 8, kArt, kArt});
    const wb::Rect boxes[]{{3.3f, 4.7f, 24, 24}, {30.5f, 2.25f, 60, 40}, {94.2f, 6.6f, 14, 12},
                           {100, 24.4f, 20, 36}, {4.6f, 34.3f, 22.7f, 25.1f}};
    for (const wb::Rect& b : boxes) boxAt(canvas, edgesOf(b), wb::PartSkin{.skin = skin});
    boxAt(canvas, edgesOf({40.4f, 44.6f, 50.3f, 17.1f}),
          wb::PartSkin{.skin = skin, .imageFilter = wb::TextureFilter::Nearest});
    ctx.update(0);
    const int pw = static_cast<int>(std::lround(128 * scale)), ph = static_cast<int>(std::lround(64 * scale));
    const Image img = renderCtx(f, ctx, w, pw, ph);
    int maxRed = 0, drawn = 0;
    for (std::size_t i = 0; i + 3 < img.size(); i += 4) {
      maxRed = std::max(maxRed, int{img[i]});
      drawn += img[i + 3] != 0;
    }
    CHECK(maxRed <= kBleedRed);
    CHECK(drawn > static_cast<int>(2000 * scale * scale));  // the skins drew
    ctx.setRenderer(nullptr);
  }
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("a tinted skin multiplies its texels within 1") {
  GpuFixture f;
  wb::Context ctx;
  ctx.setRenderer(f.renderer.get());
  const wb::TextureId art = ctx.createTexture({kArt, kArt, wb::PixelFormat::RGBA8}, pixels(kArt, kArt, artTexel));
  auto& w = ctx.createWindow({.size{64, 64}});
  auto& canvas = w.root().add<wb::Canvas>();
  const wb::Color tint{200, 100, 50, 255};
  boxAt(canvas, edgesOf({8, 8, kArt, kArt}), wb::PartSkin{.skin = skinOf(art, {kArt, kArt}), .skinTint = tint});
  ctx.update(0);
  const Image img = renderCtx(f, ctx, w, 64, 64);
  const auto tinted = [&tint](int x, int y) {
    const Px a = artTexel(x, y);
    const auto times = [](int c, int k) { return static_cast<int>(std::lround(c * k / 255.0)); };
    return Px{times(a[0], tint.r), times(a[1], tint.g), times(a[2], tint.b), 255};
  };
  expectPixels(f, img, 8, 8, kArt, kArt, tinted, 1, "tinted");
  ctx.setRenderer(nullptr);
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("a cross-fade at 0.5 matches the reference blend within 1") {
  // The skin changes with the Disabled state over a 1 s linear transition: half-way through, the
  // outgoing skin is drawn opaque and the incoming one over it at 0.5.
  GpuFixture f;
  wb::Context ctx;
  ctx.setRenderer(f.renderer.get());
  auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
  theme->rule({.type = "SkinBox"}, {.transitionSeconds = 1, .transitionEase = wb::Ease::Linear});
  ctx.setTheme(theme);
  const wb::TextureId from = ctx.createTexture({kArt, kArt, wb::PixelFormat::RGBA8}, pixels(kArt, kArt, artTexel));
  const wb::TextureId to = ctx.createTexture({kArt, kArt, wb::PixelFormat::RGBA8}, pixels(kArt, kArt, otherTexel));
  auto& w = ctx.createWindow({.size{64, 64}});
  auto& canvas = w.root().add<wb::Canvas>();
  auto& box = boxAt(canvas, edgesOf({8, 8, kArt, kArt}), wb::PartSkin{.skin = skinOf(from, {kArt, kArt})});
  box.setSkin("", wb::WidgetState::Disabled, wb::PartSkin{.skin = skinOf(to, {kArt, kArt})});
  ctx.update(0);
  box.setEnabled(false);
  ctx.update(0);
  ctx.update(0.5);
  REQUIRE(box.style().skinMix == doctest::Approx(0.5f));
  REQUIRE(box.style().skinFrom.has_value());
  const Image img = renderCtx(f, ctx, w, 64, 64);
  const auto blend = [](int x, int y) {
    const Px a = artTexel(x, y), b = otherTexel(x, y);
    Px out{};
    for (std::size_t c = 0; c < 4; ++c) out[c] = static_cast<int>(std::lround(0.5 * a[c] + 0.5 * b[c]));
    return out;
  };
  expectPixels(f, img, 8, 8, kArt, kArt, blend, 1, "cross-fade");
  ctx.setRenderer(nullptr);
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("an external texture draws as a nine-slice skin") {
  // The host's texture holds the art; drawn as a stretched nine-slice it matches the same skin
  // drawn from a texture the Context created.
  GpuFixture f;
  wb::Context ctx;
  ctx.setRenderer(f.renderer.get());
  const std::vector<std::byte> px = pixels(kArt, kArt, artTexel);
  SDL_GPUTexture* host = hostTexture(f, kArt, kArt, px);
  const wb::TextureId external = f.renderer->registerExternal(ctx, host, kArt, kArt);
  REQUIRE(external != wb::TextureId::Invalid);
  const wb::TextureId art = ctx.createTexture({kArt, kArt, wb::PixelFormat::RGBA8}, px);
  auto& w = ctx.createWindow({.size{128, 64}});
  auto& canvas = w.root().add<wb::Canvas>();
  boxAt(canvas, edgesOf({4.5f, 4.25f, 56, 50}), wb::PartSkin{.skin = skinOf(external, {kArt, kArt})});
  boxAt(canvas, edgesOf({68.5f, 4.25f, 56, 50}), wb::PartSkin{.skin = skinOf(art, {kArt, kArt})});
  ctx.update(0);
  const Image img = renderCtx(f, ctx, w, 128, 64);
  expectPixels(f, img, 0, 0, 64, 64, [&](int x, int y) { return f.px(img, 64 + x, y); }, 0, "external vs created");
  CHECK(f.px(img, 30, 30)[3] == 255);  // it drew
  ctx.destroyTexture(external);       // unbind, then release
  ctx.setRenderer(nullptr);
  SDL_WaitForGPUIdle(f.device);
  SDL_ReleaseGPUTexture(f.device, host);
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("a skin whose name rebinds to a new external shows it in the next frame") {
  GpuFixture f;
  wb::Context ctx;
  ctx.setRenderer(f.renderer.get());
  constexpr Px kGreen{0, 200, 0, 255}, kBlue{0, 0, 220, 255};
  SDL_GPUTexture* first = hostTexture(f, 16, 16, solid(16, 16, kGreen));
  SDL_GPUTexture* second = hostTexture(f, 16, 16, solid(16, 16, kBlue));
  wb::TextureId bound = f.renderer->registerExternal(ctx, first, 16, 16);
  int calls = 0;
  ctx.setTextureResolver([&](std::string_view name) -> std::optional<wb::TextureRef> {
    ++calls;
    if (name != "viewport") return std::nullopt;
    return wb::TextureRef{bound, {16, 16}, {}, 1};
  });
  auto& w = ctx.createWindow({.size{64, 64}});
  auto& canvas = w.root().add<wb::Canvas>();
  wb::NineSlice named;
  named.name = ctx.textureName("viewport");
  boxAt(canvas, edgesOf({16, 16, 32, 32}), wb::PartSkin{.skin = named});
  ctx.update(0);
  CHECK(f.px(renderCtx(f, ctx, w, 64, 64), 32, 32) == kGreen);
  CHECK(calls == 1);

  // The host registers a new external and rebinds the name: the very next frame shows it.
  const wb::TextureId old = bound;
  bound = f.renderer->registerExternal(ctx, second, 16, 16);
  ctx.refreshTextureName("viewport");
  ctx.update(1.0 / 60);
  CHECK(calls == 2);
  CHECK(f.px(renderCtx(f, ctx, w, 64, 64), 32, 32) == kBlue);
  ctx.destroyTexture(old);
  ctx.destroyTexture(bound);
  ctx.setRenderer(nullptr);
  SDL_WaitForGPUIdle(f.device);
  SDL_ReleaseGPUTexture(f.device, first);
  SDL_ReleaseGPUTexture(f.device, second);
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("a part with a custom shader composites through it") {
  // A theme part rule gives Slider::thumb a skin and 3c's custom_tint shader (red times 0): the
  // thumb is drawn through a layer and composited by the shader.
  GpuFixture f;
  const wb::ShaderId id = registerTint(f);
  constexpr Px kArtColour{200, 150, 100, 255}, kShaded{0, 150, 100, 255};
  const auto frame = [&](bool shaded) {
    wb::Context ctx;
    ctx.setRenderer(f.renderer.get());
    const wb::TextureId art = ctx.createTexture({8, 8, wb::PixelFormat::RGBA8}, solid(8, 8, kArtColour));
    wb::NineSlice n;
    n.texture = art;
    n.textureSize = {8, 8};
    wb::StylePatch thumb{.borderWidth = 0.f, .skin = n, .clearShadow = true};
    if (shaded) {
      wb::CustomShader s;
      s.id = id;
      s.params = {0, 1, 1, 1};
      thumb.shader = s;
    }
    auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    theme->rule({.type = "Slider", .part = "thumb"}, thumb);
    ctx.setTheme(theme);
    auto& w = ctx.createWindow({.size{128, 48}});
    w.root().add<wb::Slider>(0.f, 1.f, 0.5f);
    ctx.update(0);
    const wb::sdl3::Renderer::Stats before = f.renderer->stats();
    Image img = renderCtx(f, ctx, w, 128, 48);
    CHECK(f.renderer->stats().layerPasses + f.renderer->stats().layerCacheHits ==
          before.layerPasses + before.layerCacheHits + (shaded ? 1 : 0));
    ctx.setRenderer(nullptr);
    return img;
  };
  const Image plain = frame(false), shaded = frame(true);
  const std::size_t thumbPixels = count(plain, kArtColour, 0);
  CHECK(thumbPixels >= 100);
  CHECK(count(shaded, kArtColour, 1) == 0);
  CHECK(count(shaded, kShaded, 1) == thumbPixels);
  CHECK(f.gpuWarnings == 0);
}
