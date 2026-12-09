#include <doctest/doctest.h>

#include <memory>

#include "gpu_support.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/world_screen.hpp"

// A WorldScreen on the SDL3 renderer (Layer 3f, Decisions "GPU, parity and crispness"): its
// window rendered into a host texture through setTarget, registered as an external texture and
// drawn by the main window with Painter::image; and its change detection across frames. The
// Vulkan renderer's half is test_vk_world_screen.cpp.

using wb::sdl3::test::GpuFixture;
using wb::sdl3::test::Px;
using wb::sdl3::test::pxNear;

namespace {

constexpr auto kFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
constexpr wb::Color kRed{255, 0, 0, 255};

// Draws texture `id` over its bounds.
struct ImageWidget : wb::Widget {
  wb::TextureId id = wb::TextureId::Invalid;
  void paintContent(wb::Painter& p) override { p.image(id, bounds(), {0, 0, 1, 1}); }
};

template <class W>
W& place(W& w, float l, float t, float r, float b) {
  w.layout().offsets = {l, t, r, b};
  return w;
}

// The scene: a 200 x 120 world screen (pixelsPerUnit 2: a 400 x 240 texture) holding a red Panel
// at (20, 20, 100, 80) and a Button at (120, 30, 180, 60), and a 240 x 160 main window that draws
// the screen's texture over (20, 20, 220, 140), so screen unit (x, y) is main pixel
// (20 + x, 20 + y). The screen is created first, so its window renders before the main one
// samples it (the order of Context::render's outputs).
struct Scene {
  GpuFixture& f;
  wb::Context ctx;
  std::unique_ptr<wb::WorldScreen> screen;
  wb::Button* button = nullptr;
  wb::Window* main = nullptr;
  SDL_GPUTexture* tex = nullptr;
  wb::TextureId id = wb::TextureId::Invalid;
  int pw = 0, ph = 0;

  explicit Scene(GpuFixture& fixture) : f(fixture) {
    auto theme = std::make_shared<wb::Theme>(ctx.theme());
    theme->rule({"Panel", "red"}, {.background = kRed, .border = kRed});
    ctx.setTheme(theme);
    ctx.setRenderer(f.renderer.get());
    screen = std::make_unique<wb::WorldScreen>(ctx, wb::WorldScreenDesc{.size{200, 120}, .pixelsPerUnit = 2});
    pw = static_cast<int>(screen->pixelSize().w);
    ph = static_cast<int>(screen->pixelSize().h);
    place(screen->content().add<wb::Panel>(), 20, 20, 100, 80).setTag("red");
    button = &place(screen->content().add<wb::Button>("OK"), 120, 30, 180, 60);

    SDL_GPUTextureCreateInfo ti{};
    ti.type = SDL_GPU_TEXTURETYPE_2D;
    ti.format = kFormat;
    ti.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
    ti.width = static_cast<Uint32>(pw);
    ti.height = static_cast<Uint32>(ph);
    ti.layer_count_or_depth = 1;
    ti.num_levels = 1;
    tex = SDL_CreateGPUTexture(f.device, &ti);
    REQUIRE_MESSAGE(tex != nullptr, SDL_GetError());
    id = f.renderer->registerExternal(ctx, tex, pw, ph);
    REQUIRE(id != wb::TextureId::Invalid);

    main = &ctx.createWindow({.size{240, 160}, .clearBackground = true});
    auto& canvas = main->root().add<wb::Canvas>();
    place(canvas.add<ImageWidget>(), 20, 20, 220, 140).id = id;
    ctx.update(0);
  }
  ~Scene() {
    ctx.destroyTexture(id);
    ctx.setRenderer(nullptr);
    SDL_WaitForGPUIdle(f.device);
    SDL_ReleaseGPUTexture(f.device, tex);
  }
  Scene(const Scene&) = delete;
  Scene& operator=(const Scene&) = delete;

  // One host frame (WorldScreen's order): prepare, the screen into its texture when it needs a
  // render, then the main window into a fresh 240 x 160 target; read back.
  std::vector<std::uint8_t> frame() {
    ctx.prepareFrame();
    const bool render = screen->needsRender();
    SDL_GPUTexture* target = f.makeTarget(kFormat, 240, 160);
    SDL_GPUCommandBuffer* cmd = f.acquire();
    f.renderer->beginFrame(cmd);
    if (render) f.renderer->setTarget(screen->window().id(), GpuFixture::target(tex, kFormat, pw, ph, true));
    f.renderer->setTarget(main->id(), GpuFixture::target(target, kFormat, 240, 160, true));
    ctx.render();
    f.wait(f.submit(cmd));
    if (render) screen->markRendered();
    return f.download(target, 240, 160);
  }
};

}  // namespace

#define WB_CHECK_PX(actual, expected, tolerance) \
  CHECK_MESSAGE(pxNear((actual), (expected), (tolerance)), "got " << (actual) << ", want " << (expected))

TEST_CASE("a world screen renders into a host texture and draws in the main window") {
  GpuFixture f;
  {
    Scene s(f);
    REQUIRE(s.pw == 400);
    REQUIRE(s.ph == 240);
    REQUIRE(&s.ctx.windows().front()->root() == &s.screen->window().root());
    CHECK(s.screen->needsRender());
    const auto img = s.frame();
    // The panel's middle, screen (60, 50).
    WB_CHECK_PX(f.px(img, 80, 70), (Px{255, 0, 0, 255}), 1);
    WB_CHECK_PX(f.px(img, 45, 45), (Px{255, 0, 0, 255}), 1);
    // Outside the panel, still on the screen: the screen's own background, not red.
    CHECK_FALSE(pxNear(f.px(img, 30, 120), Px{255, 0, 0, 255}, 40));
    CHECK(f.px(img, 5, 5) != f.px(img, 80, 70));  // the main window's own background
  }
  CHECK(f.gpuWarnings == 0);
}

TEST_CASE("an unchanged world screen needs no render") {
  GpuFixture f;
  {
    Scene s(f);
    const auto first = s.frame();
    CHECK_FALSE(s.screen->needsRender());
    s.ctx.update(0);
    s.ctx.prepareFrame();
    CHECK_FALSE(s.screen->needsRender());
    // The main window still shows the texture rendered last frame.
    const auto second = s.frame();
    WB_CHECK_PX(f.px(second, 80, 70), (Px{255, 0, 0, 255}), 1);
    CHECK(f.px(second, 160, 65) == f.px(first, 160, 65));
    // Hovering the button changes the drawing.
    s.screen->pointerMove(wb::Vec2{0.75f, 0.375f});
    s.ctx.update(1);
    s.ctx.prepareFrame();
    REQUIRE((s.button->state() & wb::WidgetState::Hovered) != 0);
    CHECK(s.screen->needsRender());
    (void)s.frame();
    CHECK_FALSE(s.screen->needsRender());
  }
  CHECK(f.gpuWarnings == 0);
}
