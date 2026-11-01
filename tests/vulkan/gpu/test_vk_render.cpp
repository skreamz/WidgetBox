// The SDL3 renderer's absolute pixel cases (tests/sdl3/gpu/test_gpu_render.cpp), ported to
// wb::vulkan::Renderer with their values, each in a host render pass and under dynamic rendering.
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <initializer_list>
#include <vector>

#include "vk_support.hpp"
#include "widgetbox/widgetbox.hpp"

namespace vt = wb::vulkan::test;
using vt::Px;
using vt::pxNear;
using vt::RenderFixture;

namespace {

constexpr wb::Rect kFull{0, 0, 64, 64};
constexpr wb::Rect kUnitUv{0, 0, 1, 1};
constexpr VkFormat kUnorm = VK_FORMAT_R8G8B8A8_UNORM;
constexpr VkClearColorValue kWhite{{1, 1, 1, 1}};

std::vector<std::byte> bytes(std::initializer_list<int> v) {
    std::vector<std::byte> out;
    for (int b : v) out.push_back(static_cast<std::byte>(b));
    return out;
}

}  // namespace

#define WB_CHECK_PX(actual, expected, tolerance) \
    CHECK_MESSAGE(pxNear((actual), (expected), (tolerance)), "got " << (actual) << ", want " << (expected))

// Skips the rest of the case when the device cannot run `mode`, saying so.
#define WB_VK_REQUIRE_MODE(f, mode)                                                     \
    if (!(f).supports(mode)) {                                                          \
        MESSAGE("the device has no dynamic rendering: this mode was not exercised");    \
        return;                                                                         \
    }

TEST_CASE("solid fill: exact colour inside, clear colour outside") {
    WB_VK_EACH_MODE(mode)
    RenderFixture f;
    WB_VK_REQUIRE_MODE(f, mode)
    wb::DrawList dl;
    wb::Painter p(dl, 1, kFull);
    p.fillRect({8, 8, 16, 16}, {255, 0, 0, 255});
    const auto img = f.renderList(dl, kUnorm, mode);
    CHECK(f.px(img, 10, 10) == Px{255, 0, 0, 255});
    CHECK(f.px(img, 30, 30) == Px{0, 0, 0, 255});
}

TEST_CASE("a quad at the top-left lands at the top-left") {
    WB_VK_EACH_MODE(mode)
    RenderFixture f;
    WB_VK_REQUIRE_MODE(f, mode)
    wb::DrawList dl;
    wb::Painter p(dl, 1, kFull);
    p.fillRect({0, 0, 4, 4}, {255, 0, 0, 255});
    const auto img = f.renderList(dl, kUnorm, mode);
    CHECK(f.px(img, 1, 1) == Px{255, 0, 0, 255});
    CHECK(f.px(img, 1, 62) == Px{0, 0, 0, 255});
    CHECK(f.px(img, 62, 1) == Px{0, 0, 0, 255});
}

TEST_CASE("a gradient fill interpolates its corner colours") {
    WB_VK_EACH_MODE(mode)
    RenderFixture f;
    WB_VK_REQUIRE_MODE(f, mode)
    wb::DrawList dl;
    wb::Painter p(dl, 1, kFull);
    // Red on the left, blue on the right: adjacent corners equal, so the ramp is exact.
    p.fillGradient(kFull, {255, 0, 0, 255}, {0, 0, 255, 255}, {255, 0, 0, 255}, {0, 0, 255, 255});
    const auto img = f.renderList(dl, kUnorm, mode);
    WB_CHECK_PX(f.px(img, 0, 32), (Px{251, 0, 4, 255}), 4);
    WB_CHECK_PX(f.px(img, 63, 32), (Px{4, 0, 251, 255}), 4);
    WB_CHECK_PX(f.px(img, 32, 10), (Px{126, 0, 129, 255}), 4);
    WB_CHECK_PX(f.px(img, 32, 54), (Px{126, 0, 129, 255}), 4);
    // Transparent to opaque black over white: white at the top, black at the bottom.
    wb::DrawList dl2;
    wb::Painter q(dl2, 1, kFull);
    q.fillRect(kFull, {255, 255, 255, 255});
    q.fillGradient(kFull, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 255}, {0, 0, 0, 255});
    const auto img2 = f.renderList(dl2, kUnorm, mode);
    CHECK(f.px(img2, 32, 0)[0] >= 248);
    CHECK(f.px(img2, 32, 63)[0] <= 8);
    WB_CHECK_PX(f.px(img2, 32, 32), (Px{126, 126, 126, 255}), 6);
}

TEST_CASE("50 percent white over black blends to 128") {
    WB_VK_EACH_MODE(mode)
    RenderFixture f;
    WB_VK_REQUIRE_MODE(f, mode)
    wb::DrawList dl;
    wb::Painter p(dl, 1, kFull);
    p.fillRect(kFull, {255, 255, 255, 128});
    const auto img = f.renderList(dl, kUnorm, mode);
    WB_CHECK_PX(f.px(img, 32, 32), (Px{128, 128, 128, 255}), 1);
}

TEST_CASE("rounded rect: centre opaque, the pixel outside the arc keeps the clear colour") {
    WB_VK_EACH_MODE(mode)
    RenderFixture f;
    WB_VK_REQUIRE_MODE(f, mode)
    wb::DrawList dl;
    wb::Painter p(dl, 1, kFull);
    p.fillRoundedRect({8, 8, 48, 48}, 12, {255, 255, 255, 255});
    const auto img = f.renderList(dl, kUnorm, mode);
    CHECK(f.px(img, 32, 32) == Px{255, 255, 255, 255});
    CHECK(f.px(img, 8, 8)[0] <= 8);      // 4 px outside the arc
    CHECK(f.px(img, 32, 10)[0] >= 250);  // 2 px inside the straight top edge
}

TEST_CASE("R8 coverage texture tints by the vertex colour") {
    WB_VK_EACH_MODE(mode)
    RenderFixture f;
    WB_VK_REQUIRE_MODE(f, mode)
    f.renderer->createTexture(wb::TextureId{2}, {2, 1, wb::PixelFormat::R8}, bytes({255, 128}));
    wb::DrawList dl;
    wb::Painter p(dl, 1, kFull);
    // Zero-width uv rects at the texel centres sample each texel exactly, even with linear filtering.
    const wb::Rect dst[]{{0, 0, 32, 64}, {32, 0, 32, 64}};
    const wb::Rect uv[]{{0.25f, 0, 0, 1}, {0.75f, 0, 0, 1}};
    p.glyphs(wb::TextureId{2}, dst, uv, {255, 0, 0, 255});
    const auto img = f.renderList(dl, kUnorm, mode);
    WB_CHECK_PX(f.px(img, 16, 32), (Px{255, 0, 0, 255}), 2);
    WB_CHECK_PX(f.px(img, 48, 32), (Px{128, 0, 0, 255}), 2);
}

TEST_CASE("RGBA8 straight-alpha texture is premultiplied on upload") {
    WB_VK_EACH_MODE(mode)
    RenderFixture f;
    WB_VK_REQUIRE_MODE(f, mode)
    f.renderer->createTexture(wb::TextureId{2}, {1, 1, wb::PixelFormat::RGBA8}, bytes({255, 0, 0, 128}));
    wb::DrawList dl;
    wb::Painter p(dl, 1, kFull);
    p.image(wb::TextureId{2}, kFull, kUnitUv);
    const auto img = f.renderList(dl, kUnorm, mode);
    WB_CHECK_PX(f.px(img, 32, 32), (Px{128, 0, 0, 255}), 2);
}

TEST_CASE("Textured with an unknown texture is skipped and later draws still render") {
    WB_VK_EACH_MODE(mode)
    RenderFixture f;
    WB_VK_REQUIRE_MODE(f, mode)
    wb::DrawList dl;
    wb::Painter p(dl, 1, kFull);
    p.image(wb::TextureId{99}, {0, 0, 32, 64}, kUnitUv, {0, 255, 0, 255});
    p.fillRect({32, 0, 32, 64}, {0, 0, 255, 255});
    const auto img = f.renderList(dl, kUnorm, mode);
    CHECK(f.px(img, 16, 32) == Px{0, 0, 0, 255});
    CHECK(f.px(img, 48, 32) == Px{0, 0, 255, 255});
}

TEST_CASE("SdfText: distance 1 is opaque, 0 is clear, the 0.5 crossing is a sharp edge") {
    WB_VK_EACH_MODE(mode)
    RenderFixture f;
    WB_VK_REQUIRE_MODE(f, mode)
    auto sdf = [&](wb::TextureId id) {
        wb::DrawList dl;
        wb::Painter p(dl, 1, kFull);
        p.glyphs(id, {&kFull, 1}, {&kUnitUv, 1}, {255, 255, 255, 255}, wb::Effect::SdfText);
        return f.renderList(dl, kUnorm, mode);
    };
    f.renderer->createTexture(wb::TextureId{2}, {1, 1, wb::PixelFormat::R8}, bytes({255}));
    f.renderer->createTexture(wb::TextureId{3}, {1, 1, wb::PixelFormat::R8}, bytes({0}));
    f.renderer->createTexture(wb::TextureId{4}, {2, 1, wb::PixelFormat::R8}, bytes({0, 255}));
    CHECK(f.px(sdf(wb::TextureId{2}), 32, 32)[0] == 255);
    CHECK(f.px(sdf(wb::TextureId{3}), 32, 32)[0] == 0);
    // Linear filtering stretches the 0 -> 1 ramp over the middle 32 px; 0.5 is at x = 32.
    const auto ramp = sdf(wb::TextureId{4});
    CHECK(f.px(ramp, 24, 32)[0] <= 8);
    CHECK(f.px(ramp, 40, 32)[0] >= 247);
}

TEST_CASE("shadow matches the analytic blurred rect") {
    WB_VK_EACH_MODE(mode)
    RenderFixture f;
    WB_VK_REQUIRE_MODE(f, mode)
    wb::DrawList dl;
    wb::Painter p(dl, 1, kFull);
    p.shadow({16, 16, 32, 32}, 0, 8, {0, 0}, {0, 0, 0, 255});
    const auto img = f.renderList(dl, kUnorm, mode, kWhite);
    CHECK(std::abs(f.px(img, 16, 32)[0] - 115) <= 4);
    CHECK(std::abs(f.px(img, 15, 32)[0] - 140) <= 4);
    CHECK(f.px(img, 4, 32)[0] >= 252);
    CHECK(f.px(img, 32, 32)[0] <= 2);
    CHECK(std::abs(f.px(img, 16, 16)[0] - 178) <= 4);

    wb::DrawList rounded;
    wb::Painter q(rounded, 1, kFull);
    q.shadow({16, 16, 32, 32}, 8, 8, {0, 0}, {0, 0, 0, 255});
    const auto img2 = f.renderList(rounded, kUnorm, mode, kWhite);
    CHECK(std::abs(f.px(img2, 16, 16)[0] - 204) <= 4);
}

TEST_CASE("shadow with blur 0 is a crisp rect without NaN") {
    WB_VK_EACH_MODE(mode)
    RenderFixture f;
    WB_VK_REQUIRE_MODE(f, mode)
    wb::DrawList dl;
    wb::Painter p(dl, 1, kFull);
    p.shadow({16, 16, 32, 32}, 0, 0, {0, 0}, {0, 0, 0, 255});
    const auto img = f.renderList(dl, kUnorm, mode, kWhite);
    CHECK(f.px(img, 32, 32)[0] <= 1);
    CHECK(f.px(img, 13, 32)[0] == 255);
    CHECK(f.px(img, 15, 32)[0] == 255);  // the quad is not expanded
    // The shader floors sigma at 0.5 px: the first pixel inside the edge is 255 * (1 - 0.840) = 41,
    // the next one is already solid.
    CHECK(std::abs(f.px(img, 16, 32)[0] - 41) <= 4);
    CHECK(f.px(img, 17, 32)[0] <= 2);
}

TEST_CASE("scissor rounds a fractional clip outward") {
    WB_VK_EACH_MODE(mode)
    RenderFixture f;
    WB_VK_REQUIRE_MODE(f, mode)
    wb::DrawList dl;
    wb::Painter p(dl, 1, kFull);
    p.pushClip({10.5f, 10.5f, 20, 20});
    p.fillRect(kFull, {255, 255, 255, 255});
    const auto img = f.renderList(dl, kUnorm, mode);
    CHECK(f.px(img, 10, 10)[0] == 255);
    CHECK(f.px(img, 9, 9)[0] == 0);
    CHECK(f.px(img, 30, 30)[0] == 255);
    CHECK(f.px(img, 31, 31)[0] == 0);
}

TEST_CASE("a clip larger than the target is clamped") {
    WB_VK_EACH_MODE(mode)
    RenderFixture f;
    WB_VK_REQUIRE_MODE(f, mode)
    wb::DrawList dl;
    wb::Painter p(dl, 1, {-50, -50, 500, 500});
    p.pushClip({-50, -50, 500, 500});
    p.fillRect({-50, -50, 500, 500}, {255, 255, 255, 255});
    REQUIRE_FALSE(dl.commands.empty());
    CHECK(dl.commands.back().clip.w > 64);  // the painter passes the oversized clip through
    const auto img = f.renderList(dl, kUnorm, mode);
    CHECK(f.px(img, 0, 0) == Px{255, 255, 255, 255});
    CHECK(f.px(img, 63, 63) == Px{255, 255, 255, 255});
}

TEST_CASE("an empty draw list draws nothing") {
    WB_VK_EACH_MODE(mode)
    RenderFixture f;
    WB_VK_REQUIRE_MODE(f, mode)
    const wb::DrawList empty;
    const std::uint64_t drawCalls = f.renderer->stats().drawCalls;
    const auto img = f.renderList(empty, kUnorm, mode, {{0, 0, 1, 1}});
    CHECK(f.px(img, 32, 32) == Px{0, 0, 255, 255});
    CHECK(f.renderer->stats().drawCalls == drawCalls);
}
