// Renderer::trimMemory on the Vulkan renderer (4d): between frames it releases every layer-cache
// and pool image, whatever its age (destroyed when the slot that last recorded retires), and the
// next frame renders the same pixels (the layers are rendered again).
#include <cstddef>
#include <cstdint>
#include <vector>

#include "vk_support.hpp"
#include "widgetbox/effects.hpp"
#include "widgetbox/widgetbox.hpp"

namespace vt = wb::vulkan::test;
using vt::HostTarget;
using vt::Mode;
using vt::RenderFixture;
using wb::vulkan::Frame;
using wb::vulkan::TargetId;

namespace {

constexpr VkFormat kFormat = VK_FORMAT_R8G8B8A8_UNORM;
constexpr int kSize = 128;
constexpr VkExtent2D kExtent{kSize, kSize};
constexpr VkClearColorValue kClear{{0, 0, 0, 0}};
constexpr wb::WindowId kWindow{1};

using Image = std::vector<std::uint8_t>;

Image render(RenderFixture& f, const wb::DrawList& dl) {
    return f.renderList(dl, kFormat, Mode::RenderPass, kClear, kExtent);
}

// A white square with a glow and a tinted square, each through its own cached layer.
wb::DrawList layered() {
    wb::DrawList dl;
    wb::Painter p(dl, 1, {0, 0, kSize, kSize});
    const wb::Rect a{16, 16, 32, 32};
    p.beginLayer(wb::Effects{.spread = wb::SpreadEffect{.radius = 6}}, a, 1);
    p.fillRect(a, {255, 255, 255, 255});
    p.endLayer();
    const wb::Rect b{64, 64, 40, 30};
    const wb::ColorEffect tint{.kind = wb::ColorEffectKind::Tint, .color = {40, 160, 230, 255}, .amount = 0.5f};
    p.beginLayer(wb::Effects{.color = tint}, b, 2);
    p.fillRoundedRect(b, 6, {200, 40, 40, 255});
    p.endLayer();
    return dl;
}

// The same shapes drawn plainly (no layers).
wb::DrawList plain() {
    wb::DrawList dl;
    wb::Painter p(dl, 1, {0, 0, kSize, kSize});
    p.fillRect({16, 16, 32, 32}, {255, 255, 255, 255});
    p.fillRoundedRect({64, 64, 40, 30}, 6, {200, 40, 40, 255});
    return dl;
}

int maxDiff(const Image& a, const Image& b) { return vt::maxDiff(a, b, kSize).diff; }

}  // namespace

TEST_CASE("the Vulkan renderer's trimMemory frees idle layer textures and keeps the frame identical") {
    RenderFixture f;
    const wb::DrawList dl = layered();
    const Image first = render(f, dl);
    const auto s0 = f.renderer->stats();
    REQUIRE(s0.layerTexturesLive > 0);
    REQUIRE(s0.layerPasses == 2);

    const std::size_t freed = f.renderer->trimMemory();
    CHECK(freed > 0);
    CHECK(freed % 8 == 0);  // R16G16B16A16_SFLOAT texels
    CHECK(f.renderer->stats().layerTexturesLive == 0);
    CHECK(f.renderer->trimMemory() == 0);  // nothing left to free

    const Image again = render(f, dl);
    CHECK_MESSAGE(maxDiff(first, again) == 0, vt::str(vt::maxDiff(first, again, kSize)));
    const auto s1 = f.renderer->stats();
    CHECK(s1.layerPasses == 4);  // both layers rendered again: their cache went with the images
    CHECK(s1.layerTexturesLive == s0.layerTexturesLive);
}

TEST_CASE("the Vulkan renderer's trimMemory frees nothing before the first frame") {
    RenderFixture f;
    CHECK(f.renderer->trimMemory() == 0);
}

TEST_CASE("a frame drawn again without prepare after a trim draws plain content") {
    RenderFixture f;
    const TargetId id = f.target(kFormat, Mode::RenderPass);
    const wb::DrawList dl = layered();
    const wb::FrameOutput fo = RenderFixture::frame(dl, kWindow, kSize, kSize);
    f.renderer->render({&fo, 1});
    Frame frame = f.renderer->takeFrame();
    const HostTarget t0 = f.makeTarget(kFormat, kExtent);
    VkCommandBuffer cmd = f.begin();
    CHECK(f.renderer->prepare(frame, cmd, 0));
    f.beginPass(cmd, t0, Mode::RenderPass, kClear);
    CHECK(f.renderer->draw(frame, kWindow, cmd, {id, kExtent, 0}));
    f.endPass(cmd, Mode::RenderPass);
    f.submitAndWait(cmd);
    const Image withEffects = f.read(t0);

    REQUIRE(f.renderer->trimMemory() > 0);
    // The same frame drawn again, no prepare: its images are gone, so its layers draw plainly
    // (never sampling a destroyed image; the fixture fails on any validation message).
    const HostTarget t1 = f.makeTarget(kFormat, kExtent);
    cmd = f.begin();
    f.beginPass(cmd, t1, Mode::RenderPass, kClear);
    CHECK(f.renderer->draw(frame, kWindow, cmd, {id, kExtent, 0}));
    f.endPass(cmd, Mode::RenderPass);
    f.submitAndWait(cmd);
    const Image redrawn = f.read(t1);
    CHECK(maxDiff(redrawn, render(f, plain())) == 0);
    CHECK(maxDiff(redrawn, withEffects) > 0);
}
