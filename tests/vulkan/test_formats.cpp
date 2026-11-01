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
