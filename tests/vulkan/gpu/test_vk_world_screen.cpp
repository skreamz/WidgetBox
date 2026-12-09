// A WorldScreen on wb::vulkan::Renderer (Layer 3f, Decisions "GPU, parity and crispness"): its
// window rendered into a host image with renderToImage, registered as an external image and drawn
// by the main window with Painter::image; and its change detection across frames. The SDL3
// renderer's half is tests/sdl3/gpu/test_gpu_world_screen.cpp.
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "vk_support.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widgetbox.hpp"
#include "widgetbox/world_screen.hpp"

namespace vt = wb::vulkan::test;
using vt::Mode;
using vt::Px;

namespace {

constexpr VkFormat kUnorm = VK_FORMAT_R8G8B8A8_UNORM;
constexpr VkImageLayout kRead = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
constexpr VkExtent2D kMainExtent{240, 160};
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

// The scene of test_gpu_world_screen.cpp: a 200 x 120 world screen (pixelsPerUnit 2: a 400 x 240
// image) holding a red Panel at (20, 20, 100, 80) and a Button at (120, 30, 180, 60), and a
// 240 x 160 main window that draws the screen's image over (20, 20, 220, 140), so screen unit
// (x, y) is main pixel (20 + x, 20 + y).
struct Scene {
    vt::RenderFixture& f;
    wb::Context ctx;
    std::unique_ptr<wb::WorldScreen> screen;
    wb::Button* button = nullptr;
    wb::Window* main = nullptr;
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkExtent2D extent{};
    wb::vulkan::TargetId toImage{};
    wb::TextureId id = wb::TextureId::Invalid;
    bool rendered = false;  // the image holds a render (it is in kRead)

    explicit Scene(vt::RenderFixture& fixture) : f(fixture) {
        auto theme = std::make_shared<wb::Theme>(ctx.theme());
        theme->rule({"Panel", "red"}, {.background = kRed, .border = kRed});
        ctx.setTheme(theme);
        ctx.setRenderer(f.renderer.get());
        screen = std::make_unique<wb::WorldScreen>(ctx, wb::WorldScreenDesc{.size{200, 120}, .pixelsPerUnit = 2});
        extent = {static_cast<std::uint32_t>(screen->pixelSize().w), static_cast<std::uint32_t>(screen->pixelSize().h)};
        place(screen->content().add<wb::Panel>(), 20, 20, 100, 80).setTag("red");
        button = &place(screen->content().add<wb::Button>("OK"), 120, 30, 180, 60);

        wb::vulkan::TargetDesc desc;
        desc.format = kUnorm;
        std::string error;
        const std::optional<wb::vulkan::TargetId> t = f.renderer->addTarget(desc, &error);
        REQUIRE_MESSAGE(t.has_value(), error);
        toImage = *t;
        image = f.makeImage(kUnorm, extent, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
        view = f.viewOf(image, kUnorm);
        id = f.renderer->registerExternal(ctx, view, kRead, static_cast<int>(extent.width),
                                          static_cast<int>(extent.height));
        REQUIRE(id != wb::TextureId::Invalid);

        main = &ctx.createWindow({.size{240, 160}, .clearBackground = true});
        auto& canvas = main->root().add<wb::Canvas>();
        place(canvas.add<ImageWidget>(), 20, 20, 220, 140).id = id;
        ctx.update(0);
    }
    ~Scene() {
        ctx.destroyTexture(id);
        ctx.setRenderer(nullptr);
        f.renderer->forgetImageView(view);
    }
    Scene(const Scene&) = delete;
    Scene& operator=(const Scene&) = delete;

    // One host frame (WorldScreen's order): prepare the frame; in one command buffer, the screen
    // into its image (renderToImage) when it needs a render, then the main window in the host's
    // pass on a fresh target; submit, wait and read back.
    std::vector<std::uint8_t> frame() {
        ctx.prepareFrame();
        const bool render = screen->needsRender();
        ctx.render();
        wb::vulkan::Frame fr = f.renderer->takeFrame();
        REQUIRE_FALSE(fr.empty());
        const vt::HostTarget t = f.makeTarget(kUnorm, kMainExtent);
        VkCommandBuffer cmd = f.begin();
        CHECK(f.renderer->prepare(fr, cmd, 0));
        if (render) {
            wb::vulkan::ImageTarget it;
            it.target = toImage;
            it.image = image;
            it.view = view;
            it.extent = extent;
            it.oldLayout = rendered ? kRead : VK_IMAGE_LAYOUT_UNDEFINED;
            it.newLayout = kRead;
            it.clear = true;
            CHECK(f.renderer->renderToImage(fr, screen->window().id(), cmd, it));
        }
        f.beginPass(cmd, t, Mode::RenderPass);
        CHECK(f.renderer->draw(fr, main->id(), cmd, {f.target(kUnorm, Mode::RenderPass), kMainExtent, 0}));
        f.endPass(cmd, Mode::RenderPass);
        f.submitAndWait(cmd);
        if (render) {
            screen->markRendered();
            rendered = true;
        }
        return f.read(t);
    }
};

}  // namespace

#define WB_CHECK_PX(actual, expected, tolerance) \
    CHECK_MESSAGE(vt::pxNear((actual), (expected), (tolerance)), "got " << vt::str(actual) << ", want " << vt::str(expected))

TEST_CASE("a world screen renders into a host texture and draws in the main window") {
    vt::RenderFixture f;
    Scene s(f);
    REQUIRE(s.extent.width == 400);
    REQUIRE(s.extent.height == 240);
    CHECK(s.screen->needsRender());
    const auto img = s.frame();
    // The panel's middle, screen (60, 50), and near its corner, screen (25, 25).
    WB_CHECK_PX(f.px(img, 80, 70), (Px{255, 0, 0, 255}), 1);
    WB_CHECK_PX(f.px(img, 45, 45), (Px{255, 0, 0, 255}), 1);
    // Outside the panel, still on the screen: the screen's own background, not red.
    CHECK_FALSE(vt::pxNear(f.px(img, 30, 120), Px{255, 0, 0, 255}, 40));
    CHECK(f.px(img, 5, 5) != f.px(img, 80, 70));  // the main window's own background
}

TEST_CASE("an unchanged world screen needs no render") {
    vt::RenderFixture f;
    Scene s(f);
    const auto first = s.frame();
    CHECK_FALSE(s.screen->needsRender());
    s.ctx.update(0);
    s.ctx.prepareFrame();
    CHECK_FALSE(s.screen->needsRender());
    // The main window still shows the image rendered last frame.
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
