// Drawing into a pre-rotated attachment (DrawTarget::transform): one prepared frame is drawn
// upright and turned, and the turned image, turned back, matches the upright one within 1 per
// channel. No shape has an edge exactly on a pixel centre, where the fill rule may pick the other
// neighbour. Distance-field glyphs have a case of their own: ui.frag softens their edges by
// fwidth, which the GPU takes from one row and one column of a 2 x 2 pixel block, and a turn picks
// others.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <span>
#include <string>
#include <vector>

#include "parity_scenes.hpp"
#include "vk_support.hpp"
#include "widgetbox/effects.hpp"
#include "widgetbox/widgetbox.hpp"

namespace wb::vulkan::test {
// tests/shaders/compiled/custom_position.frag.spv, embedded by tests/CMakeLists.txt.
extern const unsigned char custom_position_frag_spv[];
extern const std::size_t custom_position_frag_spv_size;
}  // namespace wb::vulkan::test

namespace vt = wb::vulkan::test;
using vt::HostTarget;
using vt::Mode;
using vt::Px;
using vt::RenderFixture;
using wb::vulkan::Frame;
using wb::vulkan::ImageTarget;
using wb::vulkan::PrepareInfo;
using wb::vulkan::SceneImage;
using wb::vulkan::TargetId;

namespace {

using Image = std::vector<std::uint8_t>;

constexpr VkFormat kFormat = VK_FORMAT_R8G8B8A8_UNORM;
constexpr wb::WindowId kWindow{1};
constexpr VkClearColorValue kClear{{0, 0, 0, 0}};
constexpr std::array kTurns{VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR, VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR,
                            VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR};
constexpr std::array kSizes{VkExtent2D{160, 96}, VkExtent2D{97, 61}};

bool isQuarter(VkSurfaceTransformFlagBitsKHR t) { return t != VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR; }

// `turned`, an image drawn with `t` for an upright size of `size`, turned back.
Image turnBack(const Image& turned, VkExtent2D size, VkSurfaceTransformFlagBitsKHR t) {
    const std::size_t w = size.width, h = size.height, stride = isQuarter(t) ? h : w;
    Image out(w * h * 4);
    REQUIRE(turned.size() == out.size());
    for (std::size_t y = 0; y < h; ++y)
        for (std::size_t x = 0; x < w; ++x) {
            std::size_t tx = w - 1 - x, ty = h - 1 - y;
            if (t == VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR) tx = h - 1 - y, ty = x;
            if (t == VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR) tx = y, ty = w - 1 - x;
            std::memcpy(&out[(y * w + x) * 4], &turned[(ty * stride + tx) * 4], 4);
        }
    return out;
}

// Draws `frame`'s `window` upright and with every turn, all from one prepare, and compares.
// Returns the upright image.
Image checkTurns(RenderFixture& f, Frame& frame, wb::WindowId window, VkExtent2D size, Mode mode,
                 const PrepareInfo& info = {}, int tolerance = 1) {
    const TargetId target = f.target(kFormat, mode);
    const HostTarget upright = f.makeTarget(kFormat, size);
    std::vector<HostTarget> turned;
    VkCommandBuffer cmd = f.begin();
    CHECK(f.renderer->prepare(frame, cmd, 0, info));
    f.beginPass(cmd, upright, mode, kClear);
    CHECK(f.renderer->draw(frame, window, cmd, {target, size, 0}));
    f.endPass(cmd, mode);
    for (const VkSurfaceTransformFlagBitsKHR t : kTurns) {
        const VkExtent2D attachment = isQuarter(t) ? VkExtent2D{size.height, size.width} : size;
        turned.push_back(f.makeTarget(kFormat, attachment));
        f.beginPass(cmd, turned.back(), mode, kClear);
        CHECK(f.renderer->draw(frame, window, cmd, {target, attachment, 0, t}));
        f.endPass(cmd, mode);
    }
    f.submitAndWait(cmd);
    for (std::size_t i = 0; i < kTurns.size(); ++i) {
        CAPTURE(static_cast<int>(kTurns[i]));
        const Image back = turnBack(f.read(turned[i]), size, kTurns[i]);
        const vt::PixelDiff d = vt::maxDiff(f.read(upright), back, size.width);
        CHECK_MESSAGE(d.diff <= tolerance, "upright vs turned back: " << vt::str(d));
    }
    const Image img = f.read(upright);
    CHECK(vt::nonZeroTexels(img) > std::size_t{size.width} * size.height / 4);
    return img;
}

wb::DrawList paint(VkExtent2D size, const std::function<void(wb::Painter&)>& content) {
    wb::DrawList dl;
    wb::Painter p(dl, 1, {0, 0, static_cast<float>(size.width), static_cast<float>(size.height)});
    content(p);
    return dl;
}

Frame take(RenderFixture& f, const wb::DrawList& dl, VkExtent2D size) {
    const wb::FrameOutput fo =
        RenderFixture::frame(dl, kWindow, static_cast<int>(size.width), static_cast<int>(size.height));
    f.renderer->render({&fo, 1});
    return f.renderer->takeFrame();
}

// Everything ui.frag draws but distance fields, within the smaller of the sizes.
void plainContent(wb::Painter& p) {
    p.fillRect({2, 2, 60, 30}, {30, 40, 60, 255});
    p.fillGradient({64.25f, 3.25f, 30, 26}, {255, 0, 0, 255}, {0, 0, 255, 255}, {0, 255, 0, 255}, {255, 255, 0, 128});
    p.shadow({8, 8, 24, 14}, 4, 3, {1, 2}, {0, 0, 0, 200});
    p.fillRoundedRect({36.25f, 6.25f, 22, 18}, 6, {230, 120, 20, 255});
    p.strokeRoundedRect({4.25f, 34.25f, 40, 22}, 7, 2, {20, 200, 240, 255});
    p.image(vt::kParityRgba, {70, 32, 24, 24}, {0, 0, 1, 1});
    const wb::Rect dst[]{{8, 38, 8, 8}, {18, 38, 8, 8}, {28, 38, 4, 8}};
    const wb::Rect uv[]{{0, 0, 1, 1}, {0, 0, 1, 1}, {0.25f, 0, 0.5f, 1}};
    p.glyphs(vt::kParityR8, dst, uv, {255, 255, 255, 255});
    p.pushClip({46.5f, 33.25f, 20.25f, 21.5f});
    p.fillRect({0, 0, 400, 400}, {250, 250, 50, 255});
    p.pushClip({50.75f, 40.5f, 60, 9.25f});
    p.fillRect({0, 0, 400, 400}, {200, 0, 80, 255});
    p.popClip();
    p.popClip();
}

// A host image of `size` holding `dl`, left in SHADER_READ_ONLY_OPTIMAL.
VkImageView hostScene(RenderFixture& f, const wb::DrawList& dl, VkExtent2D size) {
    ImageTarget t;
    t.target = f.target(kFormat, Mode::Dynamic);
    t.image = f.makeImage(kFormat, size, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    t.view = f.viewOf(t.image, kFormat);
    t.extent = size;
    t.clearColor = {{0, 0, 0, 1}};
    Frame frame = take(f, dl, size);
    VkCommandBuffer cmd = f.begin();
    CHECK(f.renderer->prepare(frame, cmd, 0));
    CHECK(f.renderer->renderToImage(frame, kWindow, cmd, t));
    f.submitAndWait(cmd);
    return t.view;
}

}  // namespace

TEST_CASE("a turned window equals the upright one") {
    WB_VK_EACH_MODE(mode)
    RenderFixture f;
    if (!f.supports(mode)) return;
    vt::createParityTextures(*f.renderer);
    for (const VkExtent2D size : kSizes) {
        CAPTURE(size.width);
        const wb::DrawList plain = paint(size, plainContent);
        Frame frame = take(f, plain, size);
        checkTurns(f, frame, kWindow, size, mode);
    }
}

TEST_CASE("a turned window's layers and spreads equal the upright ones") {
    WB_VK_EACH_MODE(mode)
    RenderFixture f;
    if (!f.supports(mode)) return;
    vt::createParityTextures(*f.renderer);
    for (const VkExtent2D size : kSizes) {
        CAPTURE(size.width);
        const wb::DrawList layers = paint(size, [&](wb::Painter& p) {
            p.fillRect({0, 0, 400, 400}, {30, 40, 60, 255});
            p.pushClip({3.5f, 4.25f, 84.25f, 50.5f});
            p.beginLayer(wb::Effects{.isolate = true}, {1, 1, 94, 58}, 1);
            plainContent(p);
            p.beginLayer(wb::Effects{.spread = wb::SpreadEffect{.color = {80, 255, 120, 255}, .radius = 5}},
                         {40, 24, 30, 20}, 2);
            p.fillRoundedRect({40.25f, 24.25f, 30, 20}, 6, {240, 240, 240, 255});
            p.endLayer();
            p.endLayer();
            p.popClip();
        });
        Frame frame = take(f, layers, size);
        checkTurns(f, frame, kWindow, size, mode);
        CHECK(f.renderer->stats().layerPasses > 0);
    }
}

TEST_CASE("a turned window's backdrop blur shows the scene behind the panel") {
    WB_VK_EACH_MODE(mode)
    RenderFixture f;
    if (!f.supports(mode)) return;
    vt::createParityTextures(*f.renderer);
    for (const VkExtent2D size : kSizes) {
        CAPTURE(size.width);
        // Red on the left and blue on the right, so a scene captured turned would show.
        const float middle = static_cast<float>(size.width / 2);
        const VkImageView view = hostScene(f, paint(size, [&](wb::Painter& p) {
                                               p.fillRect({0, 0, middle, 400}, {255, 0, 0, 255});
                                               p.fillRect({middle, 0, 400, 400}, {0, 0, 255, 255});
                                           }),
                                           size);
        const wb::DrawList panel = paint(size, [&](wb::Painter& p) {
            p.fillRect({2, 2, 30, 20}, {40, 200, 90, 255});
            p.backdrop(wb::BackdropBlur{.radius = 6}, {10, 8, 78, 46}, 9);
        });
        const SceneImage scene{kWindow, view, size};
        Frame frame = take(f, panel, size);
        const Image img = checkTurns(f, frame, kWindow, size, mode, PrepareInfo{{&scene, 1}});
        CHECK(f.renderer->stats().backdropCaptures > 0);
        CHECK(f.px(img, 14, 40)[0] > 200);
        CHECK(f.px(img, 82, 40)[2] > 200);
    }
}

TEST_CASE("a custom shader sees upright window pixels in a turned window") {
    WB_VK_EACH_MODE(mode)
    RenderFixture f;
    if (!f.supports(mode)) return;
    std::vector<std::uint32_t> spirv(vt::custom_position_frag_spv_size / 4);
    std::memcpy(spirv.data(), vt::custom_position_frag_spv, spirv.size() * 4);
    std::string error;
    const wb::ShaderId id = f.renderer->registerShader(spirv, &error);
    REQUIRE_MESSAGE(id != wb::ShaderId::Invalid, error);
    for (const VkExtent2D size : kSizes) {
        CAPTURE(size.width);
        const float w = static_cast<float>(size.width), h = static_cast<float>(size.height);
        const wb::DrawList dl = paint(size, [&](wb::Painter& p) {
            wb::CustomShader shader;
            shader.id = id;
            shader.params[0] = w;
            shader.params[1] = h;
            p.beginLayer(wb::Effects{.shader = shader}, {4, 4, 88, 52}, 1);
            p.fillRect({4, 4, 88, 52}, {255, 255, 255, 255});
            p.endLayer();
        });
        Frame frame = take(f, dl, size);
        const Image img = checkTurns(f, frame, kWindow, size, mode);
        const Px want{static_cast<int>(80.5f / w * 255), static_cast<int>(12.5f / h * 255), 128, 255};
        CHECK_MESSAGE(vt::pxNear(f.px(img, 80, 12), want, 1), vt::str(f.px(img, 80, 12)) << ", want " << vt::str(want));
    }
}

TEST_CASE("a turned window of widgets and text equals the upright one") {
    RenderFixture f;
    for (const VkExtent2D size : kSizes) {
        CAPTURE(size.width);
        wb::Context ctx;
        ctx.setRenderer(f.renderer.get());
#if defined(WB_VK_HAS_TEXT) && WB_VK_HAS_TEXT
        wb::text::install(ctx);
#endif
        wb::Window& w = ctx.createWindow(
            {.size{static_cast<float>(size.width), static_cast<float>(size.height)}, .clearBackground = true});
        auto& panel = w.root().add<wb::Panel>();
        panel.add<wb::Label>("Score 12345");
        panel.add<wb::Button>("OK");
        ctx.update(0);
        ctx.render();
        Frame frame = f.renderer->takeFrame();
        REQUIRE_FALSE(frame.empty());
        checkTurns(f, frame, w.id(), size, Mode::RenderPass);
        ctx.setRenderer(nullptr);
    }
}

TEST_CASE("turned distance-field glyphs keep their place and softness") {
    RenderFixture f;
    vt::createParityTextures(*f.renderer);
    for (const VkExtent2D size : kSizes) {
        CAPTURE(size.width);
        const wb::DrawList dl = paint(size, [](wb::Painter& p) {
            p.fillRect({0, 0, 400, 400}, {30, 40, 60, 255});
            const wb::Rect dst[]{{8, 10, 24, 24}, {40, 4, 50, 50}};
            const wb::Rect uv[]{{0, 0, 1, 1}, {0, 0, 1, 1}};
            p.glyphs(vt::kParitySdf, dst, uv, {255, 255, 255, 255}, wb::Effect::SdfText);
        });
        Frame frame = take(f, dl, size);
        // Measured: 14 on AMD and NVIDIA, 26 on lavapipe, each at a few pixels of the soft edge.
        checkTurns(f, frame, kWindow, size, Mode::RenderPass, {}, 32);
    }
}

TEST_CASE("a refused transform records nothing") {
    RenderFixture f;
    const VkExtent2D size{64, 64};
    const wb::DrawList dl =
        paint(size, [](wb::Painter& p) { p.fillRect({0, 0, 64, 64}, {255, 255, 255, 255}); });
    Frame frame = take(f, dl, size);
    const TargetId target = f.target(kFormat, Mode::RenderPass);
    const HostTarget t = f.makeTarget(kFormat, size);
    VkCommandBuffer cmd = f.begin();
    CHECK(f.renderer->prepare(frame, cmd, 0));
    f.beginPass(cmd, t, Mode::RenderPass, kClear);
    const std::uint64_t draws = f.renderer->stats().drawCalls;
    for (const VkSurfaceTransformFlagBitsKHR refused :
         {VK_SURFACE_TRANSFORM_HORIZONTAL_MIRROR_BIT_KHR, VK_SURFACE_TRANSFORM_HORIZONTAL_MIRROR_ROTATE_90_BIT_KHR,
          VK_SURFACE_TRANSFORM_HORIZONTAL_MIRROR_ROTATE_180_BIT_KHR,
          VK_SURFACE_TRANSFORM_HORIZONTAL_MIRROR_ROTATE_270_BIT_KHR, VK_SURFACE_TRANSFORM_INHERIT_BIT_KHR}) {
        CAPTURE(static_cast<int>(refused));
        CHECK_FALSE(f.renderer->draw(frame, kWindow, cmd, {target, size, 0, refused}));
    }
    CHECK(f.renderer->stats().drawCalls == draws);
    f.endPass(cmd, Mode::RenderPass);
    f.submitAndWait(cmd);
    CHECK(vt::nonZeroTexels(f.read(t)) == 0);
}
