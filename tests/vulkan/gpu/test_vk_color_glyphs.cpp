// Colour glyphs on the Vulkan renderer: text with a picture is the plain image of the same pixels, on
// an encoded target, on one that blends in linear light, on one of 10 bits a channel and on an HDR
// one. The SDL3 twin is tests/sdl3/gpu/test_gpu_color_glyphs.cpp.
#if defined(WB_VK_HAS_TEXT) && WB_VK_HAS_TEXT

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <vector>

#include "color_glyph_scene.hpp"
#include "vk_support.hpp"

namespace vt = wb::vulkan::test;
using vt::Mode;
using vt::RenderFixture;
using wb::test::HandScene;
using wb::test::ScaledScene;

namespace {

static_assert(HandScene::kSize == ScaledScene::kSize);
constexpr VkExtent2D kExtent{HandScene::kSize, HandScene::kSize};

// `dl` on a fresh target of `format`, whose white is `white` times the SDR one.
std::vector<std::uint8_t> renderOn(RenderFixture& f, const wb::DrawList& dl, VkFormat format, float white) {
    wb::vulkan::TargetDesc desc;
    desc.format = format;
    desc.sdrWhiteScale = white;
    desc.renderPass = f.renderPass(format);
    std::string error;
    const std::optional<wb::vulkan::TargetId> id = f.renderer->addTarget(desc, &error);
    REQUIRE_MESSAGE(id.has_value(), error);
    const vt::HostTarget t = f.makeTarget(format, kExtent);
    const wb::FrameOutput fo = RenderFixture::frame(dl, wb::WindowId{1}, HandScene::kSize, HandScene::kSize);
    f.renderer->render({&fo, 1});
    wb::vulkan::Frame frame = f.renderer->takeFrame();
    VkCommandBuffer cmd = f.begin();
    CHECK(f.renderer->prepare(frame, cmd, 0));
    f.beginPass(cmd, t, Mode::RenderPass);
    CHECK(f.renderer->draw(frame, wb::WindowId{1}, cmd, {*id, kExtent, 0}));
    f.endPass(cmd, Mode::RenderPass);
    f.submitAndWait(cmd);
    return f.read(t);
}

}  // namespace

TEST_CASE("a colour glyph looks as the plain image of it") {
    RenderFixture f;
    for (const std::uint8_t alpha : {std::uint8_t{255}, std::uint8_t{128}}) {
        CAPTURE(alpha);
        const HandScene s(f.renderer.get(), alpha);
        struct Target {
            VkFormat format;
            float white;
        };
        for (const Target t : {Target{VK_FORMAT_R8G8B8A8_UNORM, 1}, Target{VK_FORMAT_R8G8B8A8_SRGB, 1},
                               Target{VK_FORMAT_A2B10G10R10_UNORM_PACK32, 1},
                               Target{VK_FORMAT_R16G16B16A16_SFLOAT, 2.5f}}) {
            CAPTURE(t.format);
            const auto text = renderOn(f, s.text, t.format, t.white);
            const auto image = renderOn(f, s.image, t.format, t.white);
            CHECK(text == image);
            const bool bytes = t.format == VK_FORMAT_R8G8B8A8_UNORM || t.format == VK_FORMAT_R8G8B8A8_SRGB;
            if (!bytes || alpha != 255) continue;
            constexpr std::size_t at = (std::size_t{HandScene::kPixelY} * HandScene::kSize + HandScene::kPixelX) * 4;
            for (std::size_t c = 0; c < 3; ++c) CHECK(std::abs(int{text[at + c]} - s.expected(c)) <= 1);
        }
    }
}

TEST_CASE("a scaled colour glyph has no fringe") {
    RenderFixture f;
    for (const bool hand : {false, true}) {
        CAPTURE(hand);
        // One at a time: two contexts give their textures the same ids.
        const ScaledScene s =
            hand ? ScaledScene(f.renderer.get(), wb::test::greyHand(), wb::test::kHand, {128, 128, 128, 255})
                 : ScaledScene(f.renderer.get(), wb::test::colorFont(wb::test::kCbdt), wb::test::kSquare,
                               {30, 136, 229, 255});
        if (hand && !s.drawn) continue;  // no COLR glyphs in this build
        REQUIRE(s.drawn);
        for (const VkFormat format : {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_SRGB}) {
            CAPTURE(format);
            s.check(renderOn(f, s.list, format, 1), format == VK_FORMAT_R8G8B8A8_SRGB);
        }
    }
}

#endif
