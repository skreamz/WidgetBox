// Drawing turned (DrawTarget::transform) without a GPU: where each upright pixel lands, for the
// clip-space matrix, the attachment's size and the scissors.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <random>
#include <utility>

#include "renderer_detail.hpp"

using wb::vulkan::detail::Turn;
using wb::vulkan::detail::turnedRect;
using wb::vulkan::detail::turnFor;
using wb::vulkan::detail::uprightExtent;

namespace {

constexpr std::array kTurns{VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR, VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR,
                            VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR, VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR};

using Pixel = std::pair<int, int>;

// Where the upright pixel (x, y) of a w x h image goes.
Pixel turnedPixel(int x, int y, int w, int h, VkSurfaceTransformFlagBitsKHR t) {
    if (t == VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR) return {h - 1 - y, x};
    if (t == VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR) return {w - 1 - x, h - 1 - y};
    if (t == VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR) return {y, w - 1 - x};
    return {x, y};
}

VkExtent2D attachmentOf(VkExtent2D upright, VkSurfaceTransformFlagBitsKHR t) {
    const bool quarter = t == VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR || t == VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR;
    return quarter ? VkExtent2D{upright.height, upright.width} : upright;
}

// The attachment pixel ui.vert's matrix and the flipped viewport put the centre of (x, y) on.
Pixel drawnPixel(int x, int y, VkExtent2D upright, VkExtent2D attachment, const Turn& turn) {
    const double nx = (x + 0.5) / upright.width * 2 - 1, ny = 1 - (y + 0.5) / upright.height * 2;
    const double tx = turn.m[0] * nx + turn.m[2] * ny, ty = turn.m[1] * nx + turn.m[3] * ny;
    return {static_cast<int>(std::floor((tx + 1) / 2 * attachment.width)),
            static_cast<int>(std::floor((1 - ty) / 2 * attachment.height))};
}

// The turned rect holds exactly the pixels the upright one does: same count, and its opposite
// corners are the turned opposite corners.
void checkRect(VkRect2D r, VkExtent2D upright, VkSurfaceTransformFlagBitsKHR t) {
    const VkRect2D out = turnedRect(r, upright, t);
    const int w = static_cast<int>(upright.width), h = static_cast<int>(upright.height);
    const int right = r.offset.x + static_cast<int>(r.extent.width) - 1;
    const int bottom = r.offset.y + static_cast<int>(r.extent.height) - 1;
    const Pixel a = turnedPixel(r.offset.x, r.offset.y, w, h, t), b = turnedPixel(right, bottom, w, h, t);
    CHECK(out.offset.x == std::min(a.first, b.first));
    CHECK(out.offset.y == std::min(a.second, b.second));
    CHECK(static_cast<int>(out.extent.width) == std::abs(a.first - b.first) + 1);
    CHECK(static_cast<int>(out.extent.height) == std::abs(a.second - b.second) + 1);
}

}  // namespace

TEST_CASE("turnFor puts every pixel where the turn does") {
    for (const VkSurfaceTransformFlagBitsKHR t : kTurns) {
        CAPTURE(static_cast<int>(t));
        const std::optional<Turn> turn = turnFor(t);
        REQUIRE(turn.has_value());
        const VkExtent2D upright{7, 5}, attachment = attachmentOf(upright, t);
        for (int y = 0; y < 5; ++y)
            for (int x = 0; x < 7; ++x) {
                CAPTURE(x);
                CAPTURE(y);
                CHECK(drawnPixel(x, y, upright, attachment, *turn) == turnedPixel(x, y, 7, 5, t));
            }
    }
}

TEST_CASE("turnFor refuses a mirrored or an inherited transform") {
    for (const int bits :
         {0, static_cast<int>(VK_SURFACE_TRANSFORM_HORIZONTAL_MIRROR_BIT_KHR),
          static_cast<int>(VK_SURFACE_TRANSFORM_HORIZONTAL_MIRROR_ROTATE_90_BIT_KHR),
          static_cast<int>(VK_SURFACE_TRANSFORM_HORIZONTAL_MIRROR_ROTATE_180_BIT_KHR),
          static_cast<int>(VK_SURFACE_TRANSFORM_HORIZONTAL_MIRROR_ROTATE_270_BIT_KHR),
          static_cast<int>(VK_SURFACE_TRANSFORM_INHERIT_BIT_KHR),
          VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR | VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR}) {
        CAPTURE(bits);
        CHECK_FALSE(turnFor(static_cast<VkSurfaceTransformFlagBitsKHR>(bits)).has_value());
    }
}

TEST_CASE("uprightExtent") {
    for (const VkSurfaceTransformFlagBitsKHR t : kTurns) {
        CAPTURE(static_cast<int>(t));
        const VkExtent2D upright = uprightExtent(attachmentOf({160, 96}, t), t);
        CHECK(upright.width == 160);
        CHECK(upright.height == 96);
    }
}

TEST_CASE("turnedRect") {
    std::mt19937 random(12);
    const auto below = [&](std::uint32_t n) { return static_cast<std::uint32_t>(random() % n); };
    for (const VkSurfaceTransformFlagBitsKHR t : kTurns) {
        CAPTURE(static_cast<int>(t));
        const VkExtent2D size{97, 61};
        checkRect({{0, 0}, size}, size, t);
        checkRect({{0, 0}, {1, 1}}, size, t);
        checkRect({{96, 0}, {1, 1}}, size, t);
        checkRect({{0, 60}, {1, 1}}, size, t);
        checkRect({{96, 60}, {1, 1}}, size, t);
        for (int i = 0; i < 200; ++i) {
            const VkExtent2D s{1 + below(300), 1 + below(300)};
            const std::uint32_t x = below(s.width), y = below(s.height);
            const VkRect2D r{{static_cast<std::int32_t>(x), static_cast<std::int32_t>(y)},
                             {1 + below(s.width - x), 1 + below(s.height - y)}};
            CAPTURE(i);
            checkRect(r, s, t);
        }
    }
}
