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
using wb::vulkan::detail::SwapchainShape;
using wb::vulkan::detail::swapchainShape;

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

constexpr VkSurfaceTransformFlagBitsKHR kIdentity = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
constexpr VkSurfaceTransformFlagBitsKHR k90 = VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR;
constexpr VkSurfaceTransformFlagBitsKHR k180 = VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR;
constexpr VkSurfaceTransformFlagBitsKHR k270 = VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR;
constexpr VkSurfaceTransformFlagsKHR kRotations = kIdentity | k90 | k180 | k270;
constexpr VkExtent2D kPortrait{1080, 2400};
constexpr VkExtent2D kLandscape{2400, 1080};

VkSurfaceCapabilitiesKHR caps(VkExtent2D current, VkSurfaceTransformFlagBitsKHR transform,
                              VkSurfaceTransformFlagsKHR supported = kRotations) {
    VkSurfaceCapabilitiesKHR c = caps(current);
    c.currentTransform = transform;
    c.supportedTransforms = supported;
    return c;
}

void checkShape(const SwapchainShape& got, const SwapchainShape& want) {
    CHECK(got.extent.width == want.extent.width);
    CHECK(got.extent.height == want.extent.height);
    CHECK(got.upright.width == want.upright.width);
    CHECK(got.upright.height == want.upright.height);
    CHECK(static_cast<int>(got.transform) == static_cast<int>(want.transform));
    CHECK(static_cast<int>(got.drawn) == static_cast<int>(want.drawn));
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

TEST_CASE("swapchainShape: a phone upright, on its side and upside down") {
    checkShape(swapchainShape(caps(kPortrait, kIdentity), kPortrait, true),
               {kPortrait, kPortrait, kIdentity, kIdentity});
    for (const VkSurfaceTransformFlagBitsKHR side : {k90, k270}) {
        CAPTURE(static_cast<int>(side));
        const SwapchainShape onItsSide{kPortrait, kLandscape, side, side};
        // Reported as the window has it, and by a driver that has turned it already.
        checkShape(swapchainShape(caps(kLandscape, side), kLandscape, true), onItsSide);
        checkShape(swapchainShape(caps(kPortrait, side), kLandscape, true), onItsSide);
        // A size the window does not have in either orientation says nothing: the surface's counts.
        checkShape(swapchainShape(caps(kLandscape, side), {640, 480}, true), onItsSide);
    }
    checkShape(swapchainShape(caps(kPortrait, k180), kPortrait, true), {kPortrait, kPortrait, k180, k180});
    // Only a quarter turn exchanges the sides: another size asked for changes nothing here.
    checkShape(swapchainShape(caps(kPortrait, k180), kLandscape, true), {kPortrait, kPortrait, k180, k180});
    checkShape(swapchainShape(caps(kPortrait, kIdentity), kLandscape, true),
               {kPortrait, kPortrait, kIdentity, kIdentity});
}

TEST_CASE("swapchainShape: the surface's size is upright when none is requested") {
    checkShape(swapchainShape(caps(kLandscape, k90), {0, 0}, true), {kPortrait, kLandscape, k90, k90});
    checkShape(swapchainShape(caps(kPortrait, k180), {0, 0}, true), {kPortrait, kPortrait, k180, k180});
    // A surface that leaves the size open: the requested one, or nothing yet.
    const VkExtent2D open{0xFFFFFFFFu, 0xFFFFFFFFu};
    checkShape(swapchainShape(caps(open, k90), kLandscape, true), {kPortrait, kLandscape, k90, k90});
    const SwapchainShape none = swapchainShape(caps(open, k90), {0, 0}, true);
    CHECK(none.extent.width == 0);
    CHECK(none.extent.height == 0);
}

TEST_CASE("swapchainShape: a turned size the surface cannot have is left to the compositor") {
    VkSurfaceCapabilitiesKHR tooTall = caps(kLandscape, k90);
    tooTall.maxImageExtent = {4096, 2000};
    checkShape(swapchainShape(tooTall, kLandscape, true), {kLandscape, kLandscape, kIdentity, kIdentity});
    VkSurfaceCapabilitiesKHR tooNarrow = caps(kLandscape, k270);
    tooNarrow.minImageExtent = {2000, 16};
    checkShape(swapchainShape(tooNarrow, kLandscape, true), {kLandscape, kLandscape, kIdentity, kIdentity});
}

TEST_CASE("swapchainShape: only a supported plain rotation is drawn turned") {
    const VkSurfaceTransformFlagBitsKHR mirrored = VK_SURFACE_TRANSFORM_HORIZONTAL_MIRROR_ROTATE_90_BIT_KHR;
    for (const VkSurfaceTransformFlagBitsKHR other : {mirrored, VK_SURFACE_TRANSFORM_INHERIT_BIT_KHR}) {
        CAPTURE(static_cast<int>(other));
        checkShape(swapchainShape(caps(kLandscape, other, kRotations | other), kLandscape, true),
                   {kLandscape, kLandscape, kIdentity, kIdentity});
        // Without IDENTITY the swapchain takes it, and the drawing stays upright.
        checkShape(swapchainShape(caps(kLandscape, other, other), kLandscape, true),
                   {kLandscape, kLandscape, other, kIdentity});
    }
    checkShape(swapchainShape(caps(kLandscape, k90, kIdentity), kLandscape, true),
               {kLandscape, kLandscape, kIdentity, kIdentity});
    // Without IDENTITY a rotation is drawn all the same.
    checkShape(swapchainShape(caps(kLandscape, k90, k90), kLandscape, true), {kPortrait, kLandscape, k90, k90});
}

TEST_CASE("swapchainShape: without preRotate the surface's size, drawn upright") {
    for (const VkSurfaceTransformFlagBitsKHR t : {kIdentity, k90, k180, k270}) {
        CAPTURE(static_cast<int>(t));
        checkShape(swapchainShape(caps(kLandscape, t), kLandscape, false),
                   {kLandscape, kLandscape, kIdentity, kIdentity});
        checkShape(swapchainShape(caps(kPortrait, t), kLandscape, false),
                   {kPortrait, kPortrait, kIdentity, kIdentity});
        checkShape(swapchainShape(caps(kLandscape, t, t), kLandscape, false), {kLandscape, kLandscape, t, kIdentity});
    }
}
