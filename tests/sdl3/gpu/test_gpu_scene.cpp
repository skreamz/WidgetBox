#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <random>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "float_texels.hpp"
#include "gpu_support.hpp"
#include "renderer_access.hpp"
#include "widgetbox/world_screen.hpp"

// An app's own picture under the UI (Renderer::setScene) and the world screens in it
// (setWorldScreen), on an owning renderer. Its windows are drawn into textures instead of
// swapchain images (RendererAccess::standIn), which the offscreen video driver has on some GPUs only.

using wb::sdl3::Renderer;
using wb::sdl3::Scene;
using wb::sdl3::SceneFrame;
using wb::sdl3::detail::RendererAccess;
using wb::sdl3::test::Px;
using wb::sdl3::test::pxNear;
using wb::sdl3::test::ValidationScope;

namespace {

constexpr int kW = 128, kH = 96;  // the main window's size, and its image's unless a test says so
constexpr Px kBlack{0, 0, 0, 255};

struct Shot {
  std::vector<std::uint8_t> bytes;
  int w = 0;
  Px at(int x, int y) const {
    const std::size_t i = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 4;
    return {bytes[i], bytes[i + 1], bytes[i + 2], bytes[i + 3]};
  }
};

Px px(wb::Color c) { return {c.r, c.g, c.b, 255}; }

SDL_FColor fcolor(wb::Color c) {
  return {static_cast<float>(c.r) / 255.f, static_cast<float>(c.g) / 255.f, static_cast<float>(c.b) / 255.f,
          static_cast<float>(c.a) / 255.f};
}

// Fills its bounds.
struct Fill : wb::Widget {
  wb::Color color{255, 255, 255, 255};
  void paintContent(wb::Painter& p) override { p.fillRect(bounds(), color); }
};

struct ImageFill : wb::Widget {
  wb::TextureId id = wb::TextureId::Invalid;
  void paintContent(wb::Painter& p) override {
    if (id != wb::TextureId::Invalid) p.image(id, bounds(), {0, 0, 1, 1});
  }
};

template <class W>
W& place(W& w, float l, float t, float r, float b) {
  w.layout().offsets = {l, t, r, b};
  return w;
}

void clear(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* t, wb::Color c) {
  SDL_GPUColorTargetInfo info{};
  info.texture = t;
  info.clear_color = fcolor(c);
  info.load_op = SDL_GPU_LOADOP_CLEAR;
  info.store_op = SDL_GPU_STOREOP_STORE;
  SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &info, 1, nullptr);
  REQUIRE_MESSAGE(pass != nullptr, SDL_GetError());
  SDL_EndGPURenderPass(pass);
}

// Draws `from` (w x h, whole) at the top left of `to`.
void blit(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* from, SDL_GPUTexture* to, int w, int h) {
  SDL_GPUBlitInfo info{};
  info.source.texture = from;
  info.source.w = info.destination.w = static_cast<Uint32>(w);
  info.source.h = info.destination.h = static_cast<Uint32>(h);
  info.destination.texture = to;
  info.load_op = SDL_GPU_LOADOP_LOAD;
  info.filter = SDL_GPU_FILTER_NEAREST;
  SDL_BlitGPUTexture(cmd, &info);
}

// Pixels a scene copies into its image: made in `prepare`, copied in `record`.
struct Pixels {
  SDL_GPUDevice* device;
  SDL_GPUTransferBuffer* buffer = nullptr;
  explicit Pixels(SDL_GPUDevice* d) : device(d) {}
  ~Pixels() { drop(); }
  Pixels(const Pixels&) = delete;
  Pixels& operator=(const Pixels&) = delete;
  void drop() {
    if (buffer) SDL_ReleaseGPUTransferBuffer(device, buffer);
    buffer = nullptr;
  }
  void set(const std::vector<std::uint8_t>& rgba) {
    drop();
    SDL_GPUTransferBufferCreateInfo bi{};
    bi.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    bi.size = static_cast<Uint32>(rgba.size());
    buffer = SDL_CreateGPUTransferBuffer(device, &bi);
    REQUIRE_MESSAGE(buffer != nullptr, SDL_GetError());
    void* mapped = SDL_MapGPUTransferBuffer(device, buffer, false);
    REQUIRE_MESSAGE(mapped != nullptr, SDL_GetError());
    std::memcpy(mapped, rgba.data(), rgba.size());
    SDL_UnmapGPUTransferBuffer(device, buffer);
  }
  void copyTo(const SceneFrame& f) const {
    SDL_GPUCopyPass* pass = SDL_BeginGPUCopyPass(f.cmd);
    REQUIRE_MESSAGE(pass != nullptr, SDL_GetError());
    SDL_GPUTextureTransferInfo src{};
    src.transfer_buffer = buffer;
    SDL_GPUTextureRegion dst{};
    dst.texture = f.color;
    dst.w = f.width;
    dst.h = f.height;
    dst.d = 1;
    SDL_UploadToGPUTexture(pass, &src, &dst, false);
    SDL_EndGPUCopyPass(pass);
  }
};

// Every pixel tells where it is: (x, y, 77).
std::vector<std::uint8_t> positions(std::uint32_t w, std::uint32_t h) {
  std::vector<std::uint8_t> out;
  for (std::uint32_t y = 0; y < h; ++y)
    for (std::uint32_t x = 0; x < w; ++x)
      out.insert(out.end(), {static_cast<std::uint8_t>(x), static_cast<std::uint8_t>(y), 77, 255});
  return out;
}

// A Context on an owning renderer, with a main window that paints a background when it may.
struct Host {
  ValidationScope validation;  // first: it looks after the device is gone
  std::unique_ptr<Renderer> renderer = Renderer::createOwning({.debug = true});
  std::vector<SDL_GPUTexture*> images;
  wb::Context ctx;
  wb::Window* main = nullptr;
  wb::Canvas* canvas = nullptr;
  SDL_GPUTexture* image = nullptr;

  Host() {
    REQUIRE_MESSAGE(renderer != nullptr, SDL_GetError());
    ctx.setRenderer(renderer.get());
    main = &ctx.createWindow({.size{kW, kH}, .clearBackground = true});
    canvas = &main->root().add<wb::Canvas>();
    image = show(main->id(), kW, kH);
  }
  ~Host() {
    ctx.setRenderer(nullptr);
    dropImages();
  }
  Host(const Host&) = delete;
  Host& operator=(const Host&) = delete;

  void dropImages() {
    for (SDL_GPUTexture* t : images) SDL_ReleaseGPUTexture(renderer->device(), t);
    images.clear();
  }
  // Gives the window an image of w x h to be drawn into, as a swapchain would.
  SDL_GPUTexture* show(wb::WindowId id, int w, int h) {
    SDL_GPUTextureCreateInfo ti{};
    ti.type = SDL_GPU_TEXTURETYPE_2D;
    ti.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    ti.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
    ti.width = static_cast<Uint32>(w);
    ti.height = static_cast<Uint32>(h);
    ti.layer_count_or_depth = 1;
    ti.num_levels = 1;
    SDL_GPUTexture* t = SDL_CreateGPUTexture(renderer->device(), &ti);
    REQUIRE_MESSAGE(t != nullptr, SDL_GetError());
    images.push_back(t);
    RendererAccess::standIn(*renderer, id,
                            {t, ti.format, static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h), true,
                             {0, 0, 0, 1}});
    return t;
  }
  void hide(wb::WindowId id) { RendererAccess::standIn(*renderer, id, {}); }
  void frame() {
    ctx.requestRedraw();
    ctx.update(0);
    ctx.render();
  }
  Shot read(SDL_GPUTexture* t, int w = kW, int h = kH) {
    return {wb::sdl3::test::downloadTexture(renderer->device(), t, w, h), w};
  }
  Shot shot() {
    frame();
    return read(image);
  }
  // Leaves magenta in the memory that the next texture of this size, format and usage is made in,
  // so that one shown before anything was drawn into it is seen.
  void stain(int w, int h, SDL_GPUTextureUsageFlags usage) {
    SDL_GPUTextureCreateInfo ti{};
    ti.type = SDL_GPU_TEXTURETYPE_2D;
    ti.format = Renderer::kSceneFormat;
    ti.usage = usage;
    ti.width = static_cast<Uint32>(w);
    ti.height = static_cast<Uint32>(h);
    ti.layer_count_or_depth = 1;
    ti.num_levels = 1;
    SDL_GPUDevice* device = renderer->device();
    SDL_GPUTexture* t = SDL_CreateGPUTexture(device, &ti);
    REQUIRE_MESSAGE(t != nullptr, SDL_GetError());
    std::vector<std::uint8_t> magenta;
    for (int i = 0; i < w * h; ++i) magenta.insert(magenta.end(), {255, 0, 255, 255});
    Pixels pixels(device);
    pixels.set(magenta);
    onGpu([&](SDL_GPUCommandBuffer* cmd) {
      pixels.copyTo({cmd, t, ti.width, ti.height, wb::WindowId{}, *renderer});
    });
    SDL_WaitForGPUIdle(device);
    SDL_ReleaseGPUTexture(device, t);
    SDL_WaitForGPUIdle(device);
  }
  void onGpu(const std::function<void(SDL_GPUCommandBuffer*)>& work) {
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(renderer->device());
    REQUIRE_MESSAGE(cmd != nullptr, SDL_GetError());
    work(cmd);
    REQUIRE(SDL_SubmitGPUCommandBuffer(cmd));
  }
};

// A scene of one colour.
Scene plain(const wb::Color& color) {
  return {.record = [&color](const SceneFrame& f) { clear(f.cmd, f.color, color); }};
}

// A world screen filled with one colour.
struct Terminal {
  std::unique_ptr<wb::WorldScreen> screen;
  Fill* fill;
  wb::WindowId id;
  Terminal(wb::Context& ctx, float w, float h, wb::Color color)
      : screen(std::make_unique<wb::WorldScreen>(ctx, wb::WorldScreenDesc{.size{w, h}, .pixelsPerUnit = 1})),
        fill(&screen->content().add<Fill>()),
        id(screen->window().id()) {
    fill->layout().anchors = {0, 0, 1, 1};
    fill->color = color;
  }
};

// Makes a world screen and hands it to the renderer when it is first painted.
struct MakesScreen : wb::Widget {
  Renderer* renderer = nullptr;
  std::unique_ptr<Terminal> terminal;
  void paintContent(wb::Painter&) override {
    if (terminal) return;
    terminal = std::make_unique<Terminal>(*context(), 40.f, 30.f, wb::Color{10, 200, 30, 255});
    renderer->setWorldScreen(*terminal->screen);
  }
};

// Real SDL windows for the detached windows of a Host's Context, claimed by its renderer as wb::App
// does it. Where the driver cannot present to them the renderer only counts them as claimed.
struct Windows {
  Host& h;
  wb::sdl3::Platform platform;
  bool presents = false;  // the driver can present to the last window
  explicit Windows(Host& host) : h(host) {
    platform.setWindowCreatedHandler([this](wb::WindowId id, SDL_Window* w) {
      presents = h.renderer->claimWindow(id, w);
      if (!presents) RendererAccess::recordWindow(*h.renderer, id, w);
    });
    platform.setWindowDestroyingHandler([this](wb::WindowId id, SDL_Window*) { h.renderer->releaseWindow(id); });
    h.ctx.setPlatform(&platform);
  }
  ~Windows() {
    while (h.ctx.windows().size() > 1) h.ctx.destroyWindow(*h.ctx.windows().back());
    h.ctx.setPlatform(nullptr);
  }
  Windows(const Windows&) = delete;
  Windows& operator=(const Windows&) = delete;
  wb::Window& open() { return h.ctx.createWindow({.size{50, 40}, .detached = true}); }
};

}  // namespace

#define WB_CHECK_PX(actual, expected, tolerance) \
  CHECK_MESSAGE(pxNear((actual), (expected), (tolerance)), "got " << (actual) << ", want " << (expected))

TEST_CASE("world, scene, UI: each shows what this frame drew before it") {
  Host h;
  Terminal terminal(h.ctx, 64, 48, {});
  h.renderer->setWorldScreen(*terminal.screen);
  wb::Color sky;
  std::vector<bool> hadTerminal;
  h.renderer->setScene(h.main->id(), {.record = [&](const SceneFrame& f) {
    CHECK(&f.renderer == h.renderer.get());
    CHECK(f.window == h.main->id());
    clear(f.cmd, f.color, sky);
    SDL_GPUTexture* t = f.renderer.worldTexture(terminal.id);
    hadTerminal.push_back(t != nullptr);
    if (t) blit(f.cmd, t, f.color, 64, 48);
  }});
  // Glass over the middle of the terminal, and over the bare scene.
  for (const wb::Insets at : {wb::Insets{16, 12, 48, 36}, wb::Insets{88, 60, 120, 88}})
    place(h.canvas->add<wb::Widget>(), at.left, at.top, at.right, at.bottom)
        .setEffects(wb::Effects{.backdrop = wb::BackdropBlur{.radius = 2}});
  place(h.canvas->add<Fill>(), 100, 4, 110, 14).color = {1, 2, 3, 255};

  for (int i = 0; i < 4; ++i) {
    CAPTURE(i);
    const auto step = static_cast<std::uint8_t>(i * 50);
    terminal.fill->color = {static_cast<std::uint8_t>(40 + step), 200, 10, 255};
    // Also a scene that leaves alpha at 0: only its colour counts, in the blur too.
    sky = {20, static_cast<std::uint8_t>(220 - step), 90, static_cast<std::uint8_t>(i % 2 == 0 ? 255 : 0)};
    const Shot s = h.shot();
    CHECK(s.at(4, 4) == px(terminal.fill->color));
    CHECK(s.at(70, 90) == px(sky));
    CHECK(s.at(105, 9) == Px{1, 2, 3, 255});
    WB_CHECK_PX(s.at(32, 24), px(terminal.fill->color), 1);
    WB_CHECK_PX(s.at(104, 74), px(sky), 1);
  }
  CHECK(hadTerminal == std::vector<bool>(4, true));
}

TEST_CASE("the scene is shown exactly") {
  Host h;
  Pixels pixels(h.renderer->device());
  std::mt19937 random(12);
  std::vector<std::uint8_t> colours(static_cast<std::size_t>(kW * kH * 4));
  for (std::size_t i = 0; i < colours.size(); ++i) {
    colours[i] = static_cast<std::uint8_t>(random() & 0xffu);
    if (i % 4 == 3 && i % 3 != 0) colours[i] = static_cast<std::uint8_t>(i % 3 == 1 ? 0 : 255);  // opaque, transparent and between
  }
  pixels.set(colours);
  h.renderer->setScene(h.main->id(), {.record = [&](const SceneFrame& f) { pixels.copyTo(f); }});
  const Shot s = h.shot();
  std::size_t wrong = 0;
  for (std::size_t i = 0; i < colours.size(); ++i) wrong += s.bytes[i] != (i % 4 == 3 ? 255 : colours[i]);
  CHECK(wrong == 0);
}

TEST_CASE("a scene on a float target is linear light, its white the UI's") {
  // No window of an owning renderer has such a target yet: the scene drawn into one that stands in.
  Host h;
  SDL_GPUTextureCreateInfo ti{};
  ti.type = SDL_GPU_TEXTURETYPE_2D;
  ti.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
  ti.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
  ti.width = kW;
  ti.height = kH;
  ti.layer_count_or_depth = 1;
  ti.num_levels = 1;
  SDL_GPUTexture* t = SDL_CreateGPUTexture(h.renderer->device(), &ti);
  REQUIRE_MESSAGE(t != nullptr, SDL_GetError());
  h.images.push_back(t);
  wb::sdl3::RenderTarget target{t, ti.format, kW, kH, true, {0, 0, 0, 1}};
  target.sdrWhiteScale = 2.5f;
  RendererAccess::standIn(*h.renderer, h.main->id(), target);
  place(h.canvas->add<Fill>(), 0, 0, 20, 20).color = {255, 255, 255, 255};
  wb::Color color{255, 255, 255, 255};
  h.renderer->setScene(h.main->id(), {.record = [&](const SceneFrame& f) { clear(f.cmd, f.color, color); }});
  const auto red = [&](std::size_t x, std::size_t y) {
    h.frame();
    const auto img = wb::sdl3::test::downloadTexture(h.renderer->device(), t, kW, kH, 8);
    return wb::test::floatTexel(img, wb::test::FloatTexel::Rgba16, y * kW + x)[0];
  };
  CHECK(red(60, 60) == doctest::Approx(2.5f).epsilon(0.002));
  CHECK(red(10, 10) == doctest::Approx(2.5f).epsilon(0.002));
  color = {128, 128, 128, 255};
  CHECK(red(60, 60) == doctest::Approx(2.5f * 0.2159f).epsilon(0.004));
  target.sdrWhiteScale = -1.f;  // no scale: 1
  RendererAccess::standIn(*h.renderer, h.main->id(), target);
  CHECK(red(60, 60) == doctest::Approx(0.2159f).epsilon(0.004));
}

TEST_CASE("a scene takes the background's place, and gives it back") {
  Host h;
  const Px background = h.shot().at(60, 60);
  CHECK(background != px({200, 0, 100, 255}));
  const wb::Color color{200, 0, 100, 255};
  h.renderer->setScene(h.main->id(), plain(color));
  CHECK(h.renderer->hasScene(h.main->id()));
  CHECK(h.shot().at(60, 60) == px(color));
  h.renderer->setScene(h.main->id(), {});
  CHECK_FALSE(h.renderer->hasScene(h.main->id()));
  CHECK(h.shot().at(60, 60) == background);

  // Its window released, the scene is gone.
  h.renderer->setScene(h.main->id(), plain(color));
  h.renderer->releaseWindow(h.main->id());
  CHECK_FALSE(h.renderer->hasScene(h.main->id()));
}

TEST_CASE("a new scene image is black, and later keeps what was drawn") {
  Host h;
  bool draw = false;
  const wb::Color color{9, 90, 190, 255};
  h.renderer->setScene(h.main->id(), {.record = [&](const SceneFrame& f) {
    if (draw) clear(f.cmd, f.color, color);
  }});
  h.stain(kW, kH, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);
  CHECK(h.shot().at(5, 5) == kBlack);
  draw = true;
  CHECK(h.shot().at(5, 5) == px(color));
  draw = false;
  CHECK(h.shot().at(5, 5) == px(color));
}

TEST_CASE("a still world screen is drawn once") {
  // No scene uses it: it is drawn all the same.
  Host h;
  const wb::Color color{10, 200, 30, 255}, stain{255, 0, 255, 255};
  Terminal t(h.ctx, 40, 30, color);
  h.renderer->setWorldScreen(*t.screen);
  CHECK(h.renderer->worldTexture(t.id) == nullptr);
  // What the texture holds after a frame when it held `stain` before it.
  const auto after = [&] {
    h.onGpu([&](SDL_GPUCommandBuffer* cmd) { clear(cmd, h.renderer->worldTexture(t.id), stain); });
    h.frame();
    return h.read(h.renderer->worldTexture(t.id), 40, 30).at(39, 29);
  };
  h.frame();
  REQUIRE(h.renderer->worldTexture(t.id) != nullptr);
  CHECK(h.read(h.renderer->worldTexture(t.id), 40, 30).at(39, 29) == px(color));
  CHECK(after() == px(stain));  // not drawn again

  t.fill->color = {60, 70, 80, 255};
  CHECK(after() == Px{60, 70, 80, 255});
  CHECK(after() == px(stain));
  t.screen->invalidateRender();
  CHECK(after() == Px{60, 70, 80, 255});
  h.renderer->setWorldScreen(*t.screen);  // again: nothing changes
  CHECK(after() == px(stain));

  SUBCASE("resized, its texture follows") {
    t.screen->window().resize({50, 20});
    h.frame();
    CHECK(h.read(h.renderer->worldTexture(t.id), 50, 20).at(49, 19) == Px{60, 70, 80, 255});
  }
  SUBCASE("its window destroyed, the texture goes") {
    t.screen.reset();
    h.frame();
    CHECK(h.renderer->worldTexture(t.id) == nullptr);
  }
  SUBCASE("removed, the texture goes, and set again it comes back") {
    h.renderer->removeWorldScreen(t.id);
    CHECK(h.renderer->worldTexture(t.id) == nullptr);
    h.frame();
    CHECK(h.renderer->worldTexture(t.id) == nullptr);
    h.renderer->setWorldScreen(*t.screen);
    h.frame();
    CHECK(h.read(h.renderer->worldTexture(t.id), 40, 30).at(39, 29) == Px{60, 70, 80, 255});
  }
  SUBCASE("a frame that was not submitted does not count") {
    t.fill->color = {1, 1, 200, 255};
    RendererAccess::injectFrameFailures(*h.renderer, 1);
    h.frame();
    h.frame();
    CHECK(h.read(h.renderer->worldTexture(t.id), 40, 30).at(39, 29) == Px{1, 1, 200, 255});
  }
}

TEST_CASE("a world screen draws its own effects") {
  Host h;
  Terminal t(h.ctx, 40, 30, {0, 0, 255, 255});
  place(t.screen->content().add<wb::Widget>(), 10, 8, 30, 22)
      .setEffects(wb::Effects{.backdrop = wb::BackdropBlur{.radius = 2, .tint = {255, 0, 0, 128}}});
  h.renderer->setWorldScreen(*t.screen);
  h.frame();
  const Shot s = h.read(h.renderer->worldTexture(t.id), 40, 30);
  CHECK(s.at(2, 2) == Px{0, 0, 255, 255});
  WB_CHECK_PX(s.at(20, 15), (Px{128, 0, 127, 255}), 2);
}

TEST_CASE("a world screen whose effects failed is drawn again") {
  Host h;
  const wb::Color blue{0, 0, 255, 255}, stain{0, 255, 0, 255};
  Terminal t(h.ctx, 40, 30, blue);
  place(t.screen->content().add<wb::Widget>(), 10, 8, 30, 22)
      .setEffects(wb::Effects{.backdrop = wb::BackdropBlur{.radius = 2, .tint = {255, 0, 0, 128}}});
  h.renderer->setWorldScreen(*t.screen);
  const auto middle = [&] {
    h.frame();
    return h.read(h.renderer->worldTexture(t.id), 40, 30).at(20, 15);
  };
  const auto stained = [&] {
    h.onGpu([&](SDL_GPUCommandBuffer* cmd) { clear(cmd, h.renderer->worldTexture(t.id), stain); });
    return middle();
  };
  SUBCASE("a pass that could not begin: in the next frame, then no more") {
    RendererAccess::injectEffectPassFailures(*h.renderer, 1);
    CHECK(middle() == px(blue));
    WB_CHECK_PX(middle(), (Px{128, 0, 127, 255}), 2);
    CHECK(stained() == px(stain));
  }
  SUBCASE("a layer that is too large stays plain: drawn once") {
    RendererAccess::injectLayerExtentLimit(*h.renderer, 8);
    CHECK(middle() == px(blue));
    CHECK(stained() == px(stain));
  }
}

TEST_CASE("a world screen's pipelines are made before its first frame") {
  Host h;
  h.hide(h.main->id());  // its image has the same format
  Terminal t(h.ctx, 40, 30, {10, 200, 30, 255});
  const auto made = [&] { return h.renderer->stats().pipelinesCreated; };
  auto before = made();
  h.renderer->setWorldScreen(*t.screen);
  CHECK(made() > before);
  before = made();
  h.frame();
  CHECK(h.renderer->worldTexture(t.id) != nullptr);
  CHECK(made() == before);

  h.dropImages();
  h.ctx.deviceLost();
  REQUIRE_MESSAGE(h.renderer->recreateDevice(), SDL_GetError());
  h.ctx.resume();
  before = made();
  h.frame();
  CHECK(h.renderer->worldTexture(t.id) != nullptr);
  CHECK(made() == before);
}

TEST_CASE("a world screen made while a frame is painted") {
  Host h;
  auto& maker = place(h.canvas->add<MakesScreen>(), 0, 0, 10, 10);
  maker.renderer = h.renderer.get();
  h.frame();  // without the new window
  REQUIRE(maker.terminal != nullptr);
  h.frame();
  SDL_GPUTexture* texture = h.renderer->worldTexture(maker.terminal->id);
  REQUIRE(texture != nullptr);
  CHECK(h.read(texture, 40, 30).at(39, 29) == Px{10, 200, 30, 255});
}

TEST_CASE("a world screen destroyed before any frame had it is forgotten") {
  Host h;
  auto& maker = place(h.canvas->add<MakesScreen>(), 0, 0, 10, 10);
  maker.renderer = h.renderer.get();
  h.frame();  // without the new window
  REQUIRE(maker.terminal != nullptr);
  CHECK(RendererAccess::worldScreens(*h.renderer) == 1);
  SUBCASE("kept while it lives") {
    for (int i = 0; i < 3; ++i) h.frame();
    CHECK(RendererAccess::worldScreens(*h.renderer) == 1);
  }
  SUBCASE("destroyed after that frame") {
    maker.terminal->screen.reset();
    h.frame();
    CHECK(RendererAccess::worldScreens(*h.renderer) == 0);
  }
  SUBCASE("set and destroyed between frames") {
    {
      Terminal t(h.ctx, 40, 30, {});
      h.renderer->setWorldScreen(*t.screen);
    }
    h.frame();
    h.frame();
    CHECK(RendererAccess::worldScreens(*h.renderer) == 1);  // the first one
  }
}

TEST_CASE("a resize: the scene follows the window, and is drawn 1:1 whatever the image's size") {
  Host h;
  Pixels pixels(h.renderer->device());
  std::vector<std::string> log;
  h.renderer->setScene(h.main->id(),
                       {.prepare =
                            [&](std::uint32_t w, std::uint32_t height) {
                              log.push_back("prepare " + std::to_string(w) + "x" + std::to_string(height));
                              pixels.set(positions(w, height));
                            },
                        .record =
                            [&](const SceneFrame& f) {
                              log.push_back("record " + std::to_string(f.width) + "x" + std::to_string(f.height));
                              pixels.copyTo(f);
                            }});
  place(h.canvas->add<Fill>(), 10, 10, 20, 20).color = {250, 250, 1, 255};
  place(h.canvas->add<wb::Widget>(), 40, 40, 60, 60).setEffects(wb::Effects{.backdrop = wb::BackdropBlur{.radius = 1}});
  const auto check = [&](const Shot& s, int w, int height) {
    // Within the window and the image.
    std::size_t wrong = 0;
    for (int y = 0; y < height; ++y)
      for (int x = 0; x < w; ++x) {
        const bool glass = x >= 40 && x < 60 && y >= 40 && y < 60;
        const bool fill = x >= 10 && x < 20 && y >= 10 && y < 20;
        const Px want = fill ? Px{250, 250, 1, 255} : Px{x, y, 77, 255};
        wrong += !pxNear(s.at(x, y), want, glass ? 2 : 0);
      }
    CHECK(wrong == 0);
  };
  check(h.shot(), kW, kH);

  // The window is smaller, the swapchain has not followed: black beside it.
  h.main->resize({100, 80});
  Shot s = h.shot();
  check(s, 100, 80);
  CHECK(s.at(100, 40) == kBlack);
  CHECK(s.at(50, 80) == kBlack);

  // The window is larger than the swapchain.
  h.main->resize({160, 120});
  check(h.shot(), kW, kH);
  CHECK(log == std::vector<std::string>{"prepare 128x96", "record 128x96", "prepare 100x80", "record 100x80",
                                        "prepare 160x120", "record 160x120"});
}

TEST_CASE("a window without an image is prepared, not recorded") {
  Host h;
  int prepared = 0, recorded = 0;
  const wb::Color color{5, 6, 7, 255};
  h.renderer->setScene(h.main->id(), {.prepare = [&](std::uint32_t, std::uint32_t) { ++prepared; },
                                      .record =
                                          [&](const SceneFrame& f) {
                                            ++recorded;
                                            clear(f.cmd, f.color, color);
                                          }});
  Terminal t(h.ctx, 40, 30, {10, 200, 30, 255});
  h.renderer->setWorldScreen(*t.screen);
  h.hide(h.main->id());  // minimised
  h.frame();
  CHECK(prepared == 1);
  CHECK(recorded == 0);
  CHECK(h.renderer->worldTexture(t.id) != nullptr);

  h.image = h.show(h.main->id(), kW, kH);
  CHECK(h.shot().at(3, 3) == px(color));
  CHECK(prepared == 2);
  CHECK(recorded == 1);

  // Without an area there is nothing to prepare for either.
  h.main->resize({0, 0});
  h.frame();
  CHECK(prepared == 2);
  // Paused, nothing is called.
  h.main->resize({kW, kH});
  h.renderer->setPaused(true);
  h.frame();
  CHECK(prepared == 2);
}

TEST_CASE("two windows with scenes") {
  Host h;
  wb::Window& second = h.ctx.createWindow({.size{50, 40}, .clearBackground = true});
  SDL_GPUTexture* image = h.show(second.id(), 50, 40);
  const wb::Color a{200, 10, 10, 255}, b{10, 10, 200, 255};
  std::vector<std::pair<std::uint32_t, std::uint32_t>> sizes;
  h.renderer->setScene(h.main->id(), plain(a));
  h.renderer->setScene(second.id(), {.record = [&](const SceneFrame& f) {
    sizes.emplace_back(f.width, f.height);
    clear(f.cmd, f.color, b);
  }});
  CHECK(h.shot().at(60, 60) == px(a));
  CHECK(h.read(image, 50, 40).at(49, 39) == px(b));
  CHECK(sizes == std::vector<std::pair<std::uint32_t, std::uint32_t>>{{50, 40}});

  SUBCASE("one without an image leaves the other alone") {
    h.hide(second.id());
    CHECK(h.shot().at(60, 60) == px(a));
    CHECK(sizes.size() == 1);
  }
  SUBCASE("one closed leaves the other alone") {
    h.renderer->releaseWindow(second.id());
    h.hide(second.id());
    h.ctx.destroyWindow(second);
    CHECK(h.shot().at(60, 60) == px(a));
    CHECK(sizes.size() == 1);
  }
  SUBCASE("a throw in the first still draws the second") {
    h.renderer->setScene(h.main->id(), {.record = [](const SceneFrame&) { throw std::runtime_error("first"); }});
    h.onGpu([&](SDL_GPUCommandBuffer* cmd) { clear(cmd, image, {}); });
    CHECK_THROWS_WITH(h.frame(), "first");
    CHECK(h.read(image, 50, 40).at(49, 39) == px(b));
  }
}

TEST_CASE("a throw from prepare or record") {
  Host h;
  const wb::Color color{70, 80, 90, 255};
  std::string bad;
  h.renderer->setScene(h.main->id(), {.prepare =
                                          [&](std::uint32_t, std::uint32_t) {
                                            if (bad == "prepare") throw std::runtime_error("prepare");
                                          },
                                      .record =
                                          [&](const SceneFrame& f) {
                                            if (bad == "record") throw std::runtime_error("record");
                                            clear(f.cmd, f.color, color);
                                          }});
  place(h.canvas->add<Fill>(), 10, 10, 20, 20).color = {250, 250, 1, 255};
  SUBCASE("prepare: nothing is acquired or drawn") {
    bad = "prepare";
    CHECK_THROWS_WITH(h.frame(), "prepare");
    CHECK(h.renderer->submittedFrames() == 0);
  }
  SUBCASE("record: the rest of the frame is drawn and submitted") {
    bad = "record";
    CHECK_THROWS_WITH(h.frame(), "record");
    CHECK(h.renderer->submittedFrames() == 1);
    const Shot s = h.read(h.image);
    CHECK(s.at(15, 15) == Px{250, 250, 1, 255});
    CHECK(s.at(60, 60) == kBlack);
  }
  CHECK(h.renderer->consecutiveFrameFailures() == 0);
  bad.clear();
  const Shot s = h.shot();
  CHECK(s.at(60, 60) == px(color));
  CHECK(s.at(15, 15) == Px{250, 250, 1, 255});
}

TEST_CASE("device loss") {
  Host h;
  const wb::Color color{70, 80, 90, 255};
  Terminal t(h.ctx, 40, 30, {10, 200, 30, 255});
  h.renderer->setWorldScreen(*t.screen);
  SDL_GPUTexture* mine = nullptr;  // an object of the game's
  std::vector<std::string> log;
  h.renderer->setScene(h.main->id(),
                       {.prepare =
                            [&](std::uint32_t w, std::uint32_t height) {
                              log.emplace_back("prepare");
                              if (mine) return;
                              SDL_GPUTextureCreateInfo ti{};
                              ti.type = SDL_GPU_TEXTURETYPE_2D;
                              ti.format = Renderer::kSceneFormat;
                              ti.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
                              ti.width = w;
                              ti.height = height;
                              ti.layer_count_or_depth = 1;
                              ti.num_levels = 1;
                              mine = SDL_CreateGPUTexture(h.renderer->device(), &ti);
                              REQUIRE(mine != nullptr);
                            },
                        .record =
                            [&](const SceneFrame& f) {
                              log.emplace_back("record");
                              clear(f.cmd, mine, color);
                              clear(f.cmd, f.color, color);
                              blit(f.cmd, f.renderer.worldTexture(t.id), f.color, 40, 30);
                            },
                        .deviceLost =
                            [&] {
                              log.emplace_back("lost");
                              // The old device is still there to release things on.
                              REQUIRE(h.renderer->device() != nullptr);
                              SDL_ReleaseGPUTexture(h.renderer->device(), std::exchange(mine, nullptr));
                              h.dropImages();
                              CHECK_FALSE(h.renderer->recreateDevice());  // refused in here
                            }});
  h.frame();
  CHECK(log == std::vector<std::string>{"prepare", "record"});
  log.clear();

  h.ctx.deviceLost();
  SUBCASE("at once") {}
  SUBCASE("after an attempt that failed: told once") {
    RendererAccess::injectRecreateFailure(*h.renderer);
    CHECK_FALSE(h.renderer->recreateDevice());
    CHECK(h.renderer->device() == nullptr);
    CHECK(h.renderer->hasScene(h.main->id()));
  }
  REQUIRE_MESSAGE(h.renderer->recreateDevice(), SDL_GetError());
  CHECK(log == std::vector<std::string>{"lost"});
  CHECK(h.renderer->worldTexture(t.id) == nullptr);
  h.ctx.resume();
  h.image = h.show(h.main->id(), kW, kH);
  const Shot s = h.shot();
  CHECK(log == std::vector<std::string>{"lost", "prepare", "record"});
  CHECK(s.at(60, 60) == px(color));
  CHECK(s.at(39, 29) == Px{10, 200, 30, 255});
  SDL_ReleaseGPUTexture(h.renderer->device(), mine);
}

TEST_CASE("what deviceLost may do with windows") {
  Host h;
  Windows windows(h);
  Renderer& r = *h.renderer;
  const wb::WindowId id = h.main->id();
  const wb::Color color{70, 80, 90, 255};
  wb::Window* other = &windows.open();
  const wb::WindowId otherId = other->id();
  REQUIRE(r.claimedWindows() == std::vector<wb::WindowId>{otherId});
  std::function<void()> mainLost, otherLost;
  r.setScene(id, {.record = [&](const SceneFrame& f) { clear(f.cmd, f.color, color); },
                  .deviceLost = [&] {
                    h.dropImages();
                    if (mainLost) mainLost();
                  }});
  r.setScene(otherId, {.record = [](const SceneFrame&) {},
                       .deviceLost = [&] {
                         if (otherLost) otherLost();
                       }});
  const auto close = [&] {
    h.ctx.destroyWindow(*other);
    CHECK(r.claimedWindows().empty());
    CHECK_FALSE(r.hasScene(otherId));
  };
  const bool presents = windows.presents;
  std::vector<wb::WindowId> left;
  bool vsync = true;

  SUBCASE("destroy its own window") { otherLost = close; }
  SUBCASE("destroy another scene's window") { mainLost = close; }
  SUBCASE("destroy a window without a scene") {
    r.setScene(otherId, {});
    mainLost = close;
  }
  SUBCASE("open a window") {
    otherLost = [&] {
      close();
      wb::Window& made = windows.open();
      CHECK(windows.presents);  // it says so: the new device claims it
      left = {made.id()};
      CHECK(r.claimedWindows() == left);
      if (presents) return;
      // Where the new device cannot: closed again.
      left.clear();
      h.ctx.destroyWindow(made);
      CHECK(r.claimedWindows().empty());
    };
  }
  SUBCASE("turn vsync off") {
    otherLost = [&] {
      close();
      CHECK(r.setVsync(false));
    };
    vsync = false;
  }
  SUBCASE("change scenes and world screens") {
    otherLost = [&] {
      close();
      Terminal t(h.ctx, 40, 30, color);
      r.setWorldScreen(*t.screen);
      r.removeWorldScreen(t.id);
      const wb::TextureId texture{4000};
      const std::vector<std::byte> white(4, std::byte{255});
      r.createTexture(texture, {1, 1, wb::PixelFormat::RGBA8}, white);
      r.destroyTexture(texture);
      r.setScene(id, {.record = [&](const SceneFrame& f) { clear(f.cmd, f.color, color); }});
    };
  }
  h.ctx.deviceLost();
  REQUIRE_MESSAGE(r.recreateDevice(), SDL_GetError());
  CHECK(r.claimedWindows() == left);
  h.ctx.resume();
  h.image = h.show(id, kW, kH);
  CHECK(h.shot().at(60, 60) == px(color));
  CHECK(r.vsync() == vsync);
  // In a frame it is refused again.
  r.setScene(id, {.prepare = [&](std::uint32_t, std::uint32_t) { CHECK_FALSE(r.setVsync(vsync)); },
                  .record = [&](const SceneFrame& f) { clear(f.cmd, f.color, color); }});
  h.frame();
}

TEST_CASE("a window released in a frame") {
  Host h;
  Renderer& r = *h.renderer;
  const wb::Color color{70, 80, 90, 255};
  const wb::WindowId other{4000};
  SDL_Window* window = SDL_CreateWindow("wb scene test", 50, 40, SDL_WINDOW_HIDDEN);
  REQUIRE_MESSAGE(window != nullptr, SDL_GetError());
  if (!r.claimWindow(other, window)) RendererAccess::recordWindow(r, other, window);
  r.setScene(other, {.record = [](const SceneFrame&) {}});
  SUBCASE("in prepare: at once, so the host may destroy it") {
    r.setScene(h.main->id(), {.prepare =
                                  [&](std::uint32_t, std::uint32_t) {
                                    if (!window) return;
                                    r.releaseWindow(other);
                                    CHECK(r.claimedWindows().empty());
                                    CHECK_FALSE(r.hasScene(other));
                                    SDL_DestroyWindow(std::exchange(window, nullptr));
                                  },
                              .record = [&](const SceneFrame& f) { clear(f.cmd, f.color, color); }});
    CHECK(h.shot().at(60, 60) == px(color));
  }
  SUBCASE("in record: at the end of the frame, also after a throw") {
    bool fail = false;
    SUBCASE("") {}
    SUBCASE("thrown") { fail = true; }
    r.setScene(h.main->id(), {.record = [&](const SceneFrame& f) {
      clear(f.cmd, f.color, color);
      r.releaseWindow(other);
      CHECK_FALSE(r.hasScene(other));
      CHECK(r.claimedWindows() == std::vector<wb::WindowId>{other});  // its image may be in this frame
      if (fail) throw std::runtime_error("record");
    }});
    if (fail) CHECK_THROWS_WITH(h.frame(), "record");
    else h.frame();
    CHECK(r.claimedWindows().empty());
    SDL_DestroyWindow(std::exchange(window, nullptr));
    r.setScene(h.main->id(), plain(color));
  }
  CHECK(h.shot().at(60, 60) == px(color));
  // Nothing of the window is left to claim again.
  h.dropImages();
  h.ctx.deviceLost();
  CHECK_MESSAGE(r.recreateDevice(), SDL_GetError());
  h.ctx.resume();
}

TEST_CASE("a throw from deviceLost does not stop the re-creation") {
  Host h;
  h.renderer->setScene(h.main->id(), {.record = [](const SceneFrame&) {},
                                      .deviceLost = [&] {
                                        h.dropImages();
                                        throw std::runtime_error("lost");
                                      }});
  h.frame();
  h.ctx.deviceLost();
  CHECK(h.renderer->recreateDevice());
  h.ctx.resume();
}

TEST_CASE("a scene changed from its own callbacks") {
  Host h;
  const wb::Color first{70, 80, 90, 255}, second{1, 100, 200, 255};
  auto token = std::make_shared<int>(7);
  const std::weak_ptr<int> alive = token;
  const wb::WindowId id = h.main->id();
  Renderer& r = *h.renderer;

  SUBCASE("record removes it: the frame still shows it") {
    r.setScene(id, {.record = [&r, id, &first, held = std::move(token)](const SceneFrame& f) {
      r.setScene(id, {});
      clear(f.cmd, f.color, first);
      CHECK(*held == 7);  // the running callback is alive
      CHECK_FALSE(r.hasScene(id));
    }});
    CHECK(h.shot().at(60, 60) == px(first));
    CHECK(alive.expired());
    CHECK(h.shot().at(60, 60) != px(first));
  }
  SUBCASE("prepare removes it: black, and record is not called") {
    int recorded = 0;
    bool remove = false;
    r.setScene(id, {.prepare =
                        [&r, &remove, id, held = std::move(token)](std::uint32_t, std::uint32_t) {
                          if (!remove) return;
                          r.setScene(id, {});
                          CHECK(*held == 7);
                        },
                    .record =
                        [&](const SceneFrame& f) {
                          ++recorded;
                          clear(f.cmd, f.color, first);
                        }});
    CHECK(h.shot().at(60, 60) == px(first));
    remove = true;
    CHECK(h.shot().at(60, 60) == kBlack);
    CHECK(recorded == 1);
    CHECK(alive.expired());
  }
  SUBCASE("prepare replaces it") {
    int frame = 0, recorded = 0, replaceIn = 0;
    bool removeFirst = false;
    r.setScene(id, {.prepare =
                        [&](std::uint32_t, std::uint32_t) {
                          if (++frame != replaceIn) return;
                          if (removeFirst) r.setScene(id, {});
                          r.setScene(id, plain(second));
                        },
                    .record =
                        [&](const SceneFrame& f) {
                          ++recorded;
                          clear(f.cmd, f.color, first);
                        }});
    SUBCASE("the frame shows the last picture") {
      replaceIn = 2;
      SUBCASE("at once") {}
      SUBCASE("removed, then set") { removeFirst = true; }
      CHECK(h.shot().at(60, 60) == px(first));
      CHECK(h.shot().at(60, 60) == px(first));
      CHECK(recorded == 1);
    }
    SUBCASE("in its first frame there is none: black") {
      replaceIn = 1;
      h.stain(kW, kH, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);
      CHECK(h.shot().at(60, 60) == kBlack);
      CHECK(recorded == 0);
    }
    SUBCASE("resized in that frame: black") {
      replaceIn = 2;
      CHECK(h.shot().at(60, 60) == px(first));
      h.main->resize({100, 80});
      CHECK(h.shot().at(60, 60) == kBlack);
      CHECK(recorded == 1);
    }
    CHECK(h.shot().at(60, 60) == px(second));
  }
  SUBCASE("record replaces it: the new one is prepared first") {
    std::string log;
    r.setScene(id, {.record = [&](const SceneFrame& f) {
      clear(f.cmd, f.color, first);
      r.setScene(id, {.prepare = [&](std::uint32_t, std::uint32_t) { log += "p"; },
                      .record =
                          [&](const SceneFrame& g) {
                            log += "r";
                            clear(g.cmd, g.color, second);
                          }});
    }});
    CHECK(h.shot().at(60, 60) == px(first));
    CHECK(log.empty());
    CHECK(h.shot().at(60, 60) == px(second));
    CHECK(log == "pr");
  }
  SUBCASE("one scene removes another before it is recorded") {
    wb::Window& other = h.ctx.createWindow({.size{50, 40}});
    SDL_GPUTexture* image = h.show(other.id(), 50, 40);
    bool recorded = false;
    r.setScene(id, {.record = [&](const SceneFrame& f) {
      clear(f.cmd, f.color, first);
      r.setScene(other.id(), {});
    }});
    r.setScene(other.id(), {.record = [&](const SceneFrame&) { recorded = true; }});
    CHECK(h.shot().at(60, 60) == px(first));
    CHECK_FALSE(recorded);
    CHECK(h.read(image, 50, 40).at(5, 5) == kBlack);
  }
  SUBCASE("one scene removes another that has a picture: it is shown once more") {
    wb::Window& other = h.ctx.createWindow({.size{50, 40}});
    SDL_GPUTexture* image = h.show(other.id(), 50, 40);
    bool remove = false;
    int recorded = 0;
    r.setScene(id, {.record = [&](const SceneFrame& f) {
      clear(f.cmd, f.color, first);
      if (remove) r.setScene(other.id(), {});
    }});
    r.setScene(other.id(), {.record = [&](const SceneFrame& f) {
      clear(f.cmd, f.color, second);
      ++recorded;
    }});
    CHECK(h.shot().at(60, 60) == px(first));
    CHECK(h.read(image, 50, 40).at(5, 5) == px(second));
    remove = true;
    CHECK(h.shot().at(60, 60) == px(first));
    CHECK(h.read(image, 50, 40).at(5, 5) == px(second));
    CHECK(recorded == 1);
    CHECK(h.shot().at(60, 60) == px(first));
    CHECK(h.read(image, 50, 40).at(5, 5) != px(second));
  }
}

TEST_CASE("a scene image that cannot be made is said once") {
  Host h;
  // The errors SDL logs, until the end of the scope.
  struct Log {
    std::vector<std::string> said;
    SDL_LogOutputFunction before = nullptr;
    void* data = nullptr;
    Log() {
      SDL_GetLogOutputFunction(&before, &data);
      SDL_SetLogOutputFunction(
          [](void* self, int, SDL_LogPriority priority, const char* message) {
            if (priority == SDL_LOG_PRIORITY_ERROR) static_cast<Log*>(self)->said.emplace_back(message);
          },
          this);
    }
    ~Log() { SDL_SetLogOutputFunction(before, data); }
    Log(const Log&) = delete;
    Log& operator=(const Log&) = delete;
  } log;
  const wb::WindowId id = h.main->id();
  const wb::Color color{70, 80, 90, 255};
  int prepared = 0;
  h.renderer->setScene(id, {.prepare = [&](std::uint32_t, std::uint32_t) { ++prepared; },
                            .record = [&](const SceneFrame& f) { clear(f.cmd, f.color, color); }});
  place(h.canvas->add<Fill>(), 0, 0, 10, 10).color = {1, 2, 3, 255};
  // The window is wider than the scene image may be (our own limit); the image it is drawn into is not. The UI is drawn over
  // black, and no callback runs.
  const auto without = [&] {
    h.main->resize({20000, kH});
    const int before = prepared;
    for (int i = 0; i < 3; ++i) {
      const Shot s = h.shot();
      CHECK(s.at(5, 5) == Px{1, 2, 3, 255});
      CHECK(s.at(60, 60) == kBlack);
    }
    CHECK(prepared == before);
  };
  without();
  REQUIRE(log.said.size() == 1);
  CHECK(log.said[0].find("20000 x 96") != std::string::npos);
  h.main->resize({kW, kH});
  CHECK(h.shot().at(60, 60) == px(color));
  CHECK(prepared == 1);
  CHECK(log.said.size() == 1);
  without();
  CHECK(log.said.size() == 2);
}

TEST_CASE("what a scene's callbacks may ask of the renderer") {
  Host h;
  const wb::Color color{70, 80, 90, 255};
  Renderer& r = *h.renderer;
  const wb::WindowId id = h.main->id();

  SUBCASE("a world screen removed in record is still there for that record") {
    Terminal t(h.ctx, 40, 30, {10, 200, 30, 255});
    r.setWorldScreen(*t.screen);
    r.setScene(id, {.record = [&](const SceneFrame& f) {
      clear(f.cmd, f.color, color);
      SDL_GPUTexture* texture = r.worldTexture(t.id);
      if (!texture) return;
      r.removeWorldScreen(t.id);
      CHECK(RendererAccess::retiredTextures(r) == 1);  // kept: SDL would free the handle at once
      blit(f.cmd, texture, f.color, 40, 30);
    }});
    CHECK(h.shot().at(5, 5) == Px{10, 200, 30, 255});
    CHECK(RendererAccess::retiredTextures(r) == 0);
    CHECK(h.shot().at(5, 5) == px(color));
  }
  SUBCASE("textures") {
    auto& picture = place(h.canvas->add<ImageFill>(), 0, 0, 40, 40);
    const auto one = [](std::uint8_t red) {
      return std::vector<std::byte>{std::byte{red}, std::byte{0}, std::byte{0}, std::byte{255}};
    };
    picture.id = h.ctx.createTexture({1, 1, wb::PixelFormat::RGBA8}, one(10));
    std::string when, what;
    const auto act = [&](const char* now) {
      if (when != now) return;
      if (what == "update") h.ctx.updateTexture(picture.id, 0, 0, 1, 1, one(99));
      if (what == "replace") r.createTexture(picture.id, {1, 1, wb::PixelFormat::RGBA8}, one(99));
      if (what == "destroy") h.ctx.destroyTexture(picture.id);
      when.clear();
    };
    r.setScene(id, {.prepare = [&](std::uint32_t, std::uint32_t) { act("prepare"); },
                    .record =
                        [&](const SceneFrame& f) {
                          clear(f.cmd, f.color, color);
                          act("record");
                        }});
    CHECK(h.shot().at(20, 20) == Px{10, 0, 0, 255});
    const auto next = [&](const char* now, const char* does) {
      when = now;
      what = does;
      return h.shot().at(20, 20);
    };
    SUBCASE("updated in prepare: in this frame") { CHECK(next("prepare", "update") == Px{99, 0, 0, 255}); }
    SUBCASE("replaced in prepare: in this frame") { CHECK(next("prepare", "replace") == Px{99, 0, 0, 255}); }
    SUBCASE("updated in record: in the next") {
      CHECK(next("record", "update") == Px{10, 0, 0, 255});
      CHECK(h.shot().at(20, 20) == Px{99, 0, 0, 255});
    }
    SUBCASE("replaced in record: not drawn, then the new one") {
      h.stain(1, 1, SDL_GPU_TEXTUREUSAGE_SAMPLER);
      CHECK(next("record", "replace") == px(color));
      CHECK(h.shot().at(20, 20) == Px{99, 0, 0, 255});
    }
    SUBCASE("destroyed in record: no longer drawn") {
      CHECK(next("record", "destroy") == px(color));
      CHECK(h.shot().at(20, 20) == px(color));
    }
  }
  SUBCASE("what is refused") {
    // A cached layer that a trim inside the frame would take away.
    auto& layer = place(h.canvas->add<Fill>(), 0, 0, 40, 40);
    layer.color = {10, 20, 30, 255};
    layer.setEffects(wb::Effects{.isolate = true});
    SDL_Window* window = SDL_CreateWindow("wb scene test", 64, 64, SDL_WINDOW_HIDDEN);
    REQUIRE_MESSAGE(window != nullptr, SDL_GetError());
    int calls = 0;
    const auto refused = [&] {
      ++calls;
      CHECK_FALSE(r.recreateDevice());
      CHECK_FALSE(r.claimWindow(wb::WindowId{77}, window));
      CHECK_FALSE(r.setVsync(false));
      CHECK(r.vsync());
      CHECK(r.trimMemory() == 0);
      r.render({});
    };
    r.setScene(id, {.prepare = [&](std::uint32_t, std::uint32_t) { refused(); },
                    .record =
                        [&](const SceneFrame& f) {
                          refused();
                          clear(f.cmd, f.color, color);
                        }});
    for (int i = 0; i < 2; ++i) {
      const Shot s = h.shot();
      WB_CHECK_PX(s.at(20, 20), (Px{10, 20, 30, 255}), 1);
      CHECK(s.at(60, 60) == px(color));
    }
    CHECK(calls == 4);
    CHECK(r.submittedFrames() == 2);
    CHECK(r.claimedWindows().empty());
    SDL_DestroyWindow(window);
  }
  SUBCASE("a window closed in record goes after the frame") {
    wb::Window& other = h.ctx.createWindow({.size{50, 40}});
    h.show(other.id(), 50, 40);
    r.setScene(id, {.record = [&](const SceneFrame& f) {
      clear(f.cmd, f.color, color);
      if (h.ctx.windows().size() == 2) h.ctx.destroyWindow(other);
    }});
    CHECK(h.shot().at(60, 60) == px(color));
    CHECK(h.ctx.windows().size() == 1);
    CHECK(h.shot().at(60, 60) == px(color));
  }
}

TEST_CASE("a scene in a claimed window") {
  // On a real swapchain where the offscreen video driver has one; its picture cannot be read.
  std::string skipped;
  {
    ValidationScope v;
    auto r = Renderer::createOwning({.debug = true});
    REQUIRE_MESSAGE(r != nullptr, SDL_GetError());
    SDL_Window* window = SDL_CreateWindow("wb scene test", 64, 48, SDL_WINDOW_HIDDEN);
    REQUIRE_MESSAGE(window != nullptr, SDL_GetError());
    if (!r->claimWindow(wb::WindowId{1}, window)) {
      skipped = std::string("skipped: this driver cannot present to an offscreen window: ") + SDL_GetError();
    } else {
      int recorded = 0;
      r->setScene(wb::WindowId{1}, {.record = [&](const SceneFrame& f) {
        ++recorded;
        CHECK(f.width == 64);
        CHECK(f.height == 48);
        clear(f.cmd, f.color, {1, 2, 3, 255});
        if (recorded == 2) throw std::runtime_error("with a swapchain image");
      }});
      SDL_ShowWindow(window);
      wb::DrawList dl;
      const wb::FrameOutput fo{wb::WindowId{1}, {64.f, 48.f}, 1, &dl};
      r->render({&fo, 1});
      CHECK_THROWS_WITH(r->render({&fo, 1}), "with a swapchain image");
      r->render({&fo, 1});
      CHECK(recorded == 3);
      CHECK(r->submittedFrames() == 3);
    }
    r.reset();
    SDL_DestroyWindow(window);
  }
  if (!skipped.empty()) wb::sdl3::test::skipCase(skipped);
}

TEST_CASE("the callbacks go while the device exists") {
  ValidationScope v;
  auto r = Renderer::createOwning({.debug = true});
  REQUIRE_MESSAGE(r != nullptr, SDL_GetError());
  // Its destructor releases a buffer on the device; validation reports one left over.
  auto pixels = std::make_shared<Pixels>(r->device());
  pixels->set(positions(4, 4));
  bool told = false;
  r->setScene(wb::WindowId{1}, {.record = [pixels](const SceneFrame&) {}, .deviceLost = [&told] { told = true; }});
  pixels.reset();
  r.reset();
  CHECK_FALSE(told);
}

TEST_CASE("scenes and world screens need an owning renderer") {
  wb::sdl3::test::GpuFixture f;
  wb::Context ctx;
  wb::WorldScreen screen(ctx);
  Renderer& r = *f.renderer;
  const auto fails = [](const auto& call) {
    SDL_ClearError();
    call();
    return std::string(SDL_GetError()).find("needs an owning renderer") != std::string::npos;
  };
  CHECK(fails([&] { r.setScene(wb::WindowId{1}, {.record = [](const SceneFrame&) {}}); }));
  CHECK_FALSE(r.hasScene(wb::WindowId{1}));
  CHECK(fails([&] { r.setWorldScreen(screen); }));
  CHECK(fails([&] { r.removeWorldScreen(screen.window().id()); }));
  CHECK(r.worldTexture(screen.window().id()) == nullptr);
}
