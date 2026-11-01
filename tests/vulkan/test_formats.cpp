#include <doctest/doctest.h>

#include <optional>

#include "renderer_detail.hpp"

using wb::detail::OutputMode;
using wb::vulkan::detail::outputModeFor;

TEST_CASE("target formats map to output modes") {
    for (const VkFormat f : {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_A8B8G8R8_UNORM_PACK32,
                             VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_FORMAT_A2R10G10B10_UNORM_PACK32}) {
        CAPTURE(static_cast<int>(f));
        CHECK(outputModeFor(f) == std::optional{OutputMode::Encoded});
    }
    for (const VkFormat f : {VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_B8G8R8A8_SRGB, VK_FORMAT_A8B8G8R8_SRGB_PACK32}) {
        CAPTURE(static_cast<int>(f));
        CHECK(outputModeFor(f) == std::optional{OutputMode::Linear});
    }
    for (const VkFormat f :
         {VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R32G32B32A32_SFLOAT, VK_FORMAT_B10G11R11_UFLOAT_PACK32}) {
        CAPTURE(static_cast<int>(f));
        CHECK(outputModeFor(f) == std::optional{OutputMode::LinearScaled});
    }
    for (const VkFormat f : {VK_FORMAT_R8_UNORM, VK_FORMAT_D32_SFLOAT, VK_FORMAT_R8G8B8A8_UINT, VK_FORMAT_UNDEFINED}) {
        CAPTURE(static_cast<int>(f));
        CHECK_FALSE(outputModeFor(f).has_value());
    }
}

namespace {

using wb::vulkan::detail::chooseSurfaceFormat;
using wb::vulkan::detail::swapchainExtent;

constexpr VkColorSpaceKHR kSrgb = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
constexpr VkColorSpaceKHR kLinear = VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT;

bool same(const std::optional<VkSurfaceFormatKHR>& got, VkFormat format, VkColorSpaceKHR space) {
    return got && got->format == format && got->colorSpace == space;
}

VkSurfaceCapabilitiesKHR caps(VkExtent2D current) {
    VkSurfaceCapabilitiesKHR c{};
    c.currentExtent = current;
    c.minImageExtent = {16, 16};
    c.maxImageExtent = {4096, 4096};
    return c;
}

}  // namespace

TEST_CASE("the swapchain format is UNORM in SRGB_NONLINEAR, never _SRGB, in the surface's order") {
    const VkSurfaceFormatKHR srgbFirst[]{{VK_FORMAT_B8G8R8A8_SRGB, kSrgb}, {VK_FORMAT_B8G8R8A8_UNORM, kSrgb}};
    CHECK(same(chooseSurfaceFormat(srgbFirst, false), VK_FORMAT_B8G8R8A8_UNORM, kSrgb));
    const VkSurfaceFormatKHR rgbaFirst[]{{VK_FORMAT_R8G8B8A8_UNORM, kSrgb}, {VK_FORMAT_B8G8R8A8_UNORM, kSrgb}};
    CHECK(same(chooseSurfaceFormat(rgbaFirst, false), VK_FORMAT_R8G8B8A8_UNORM, kSrgb));
    const VkSurfaceFormatKHR bgraFirst[]{{VK_FORMAT_B8G8R8A8_UNORM, kSrgb}, {VK_FORMAT_R8G8B8A8_UNORM, kSrgb}};
    CHECK(same(chooseSurfaceFormat(bgraFirst, false), VK_FORMAT_B8G8R8A8_UNORM, kSrgb));
    // UNORM in another colour space does not count.
    const VkSurfaceFormatKHR otherSpace[]{{VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_DISPLAY_P3_NONLINEAR_EXT},
                                          {VK_FORMAT_R8G8B8A8_UNORM, kSrgb}};
    CHECK(same(chooseSurfaceFormat(otherSpace, false), VK_FORMAT_R8G8B8A8_UNORM, kSrgb));
}

TEST_CASE("without a UNORM format in SRGB_NONLINEAR no swapchain format is chosen") {
    const VkSurfaceFormatKHR srgbOnly[]{{VK_FORMAT_B8G8R8A8_SRGB, kSrgb}, {VK_FORMAT_A2B10G10R10_UNORM_PACK32, kSrgb}};
    CHECK_FALSE(chooseSurfaceFormat(srgbOnly, false).has_value());
    CHECK_FALSE(chooseSurfaceFormat(srgbOnly, true).has_value());
    CHECK_FALSE(chooseSurfaceFormat({}, false).has_value());
}

TEST_CASE("HDR picks R16G16B16A16_SFLOAT in EXTENDED_SRGB_LINEAR when offered, else SDR") {
    const VkSurfaceFormatKHR withHdr[]{{VK_FORMAT_B8G8R8A8_UNORM, kSrgb}, {VK_FORMAT_R16G16B16A16_SFLOAT, kLinear}};
    CHECK(same(chooseSurfaceFormat(withHdr, true), VK_FORMAT_R16G16B16A16_SFLOAT, kLinear));
    CHECK(same(chooseSurfaceFormat(withHdr, false), VK_FORMAT_B8G8R8A8_UNORM, kSrgb));
    // The float format in another colour space is not HDR output.
    const VkSurfaceFormatKHR floatSrgb[]{{VK_FORMAT_R16G16B16A16_SFLOAT, kSrgb}, {VK_FORMAT_R8G8B8A8_UNORM, kSrgb}};
    CHECK(same(chooseSurfaceFormat(floatSrgb, true), VK_FORMAT_R8G8B8A8_UNORM, kSrgb));
    // Extended linear without the float format falls back too.
    const VkSurfaceFormatKHR linearUnorm[]{{VK_FORMAT_B8G8R8A8_UNORM, kLinear}, {VK_FORMAT_B8G8R8A8_UNORM, kSrgb}};
    CHECK(same(chooseSurfaceFormat(linearUnorm, true), VK_FORMAT_B8G8R8A8_UNORM, kSrgb));
}

TEST_CASE("the swapchain extent is the surface's own when it defines one") {
    const VkExtent2D a = swapchainExtent(caps({800, 600}), {0, 0});  // a zero request is ignored
    CHECK(a.width == 800);
    CHECK(a.height == 600);
    const VkExtent2D b = swapchainExtent(caps({800, 600}), {320, 200});
    CHECK(b.width == 800);
    CHECK(b.height == 600);
    const VkExtent2D minimised = swapchainExtent(caps({0, 0}), {320, 200});
    CHECK(minimised.width == 0);
    CHECK(minimised.height == 0);
}

TEST_CASE("the swapchain extent is the requested one, clamped, when the surface leaves it open") {
    const VkExtent2D open{0xFFFFFFFFu, 0xFFFFFFFFu};
    const VkExtent2D a = swapchainExtent(caps(open), {320, 200});
    CHECK(a.width == 320);
    CHECK(a.height == 200);
    const VkExtent2D clamped = swapchainExtent(caps(open), {8, 9000});
    CHECK(clamped.width == 16);
    CHECK(clamped.height == 4096);
    const VkExtent2D zero = swapchainExtent(caps(open), {0, 200});  // skip, not clamped up to 16
    CHECK(zero.width == 0);
    CHECK(zero.height == 0);
}
