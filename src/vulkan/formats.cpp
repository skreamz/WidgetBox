#include <string>

#include "renderer_detail.hpp"

namespace wb::vulkan::detail {

std::optional<wb::detail::OutputMode> outputModeFor(VkFormat format) {
  using wb::detail::OutputMode;
  switch (format) {
    case VK_FORMAT_R8G8B8A8_UNORM:
    case VK_FORMAT_B8G8R8A8_UNORM:
    case VK_FORMAT_A8B8G8R8_UNORM_PACK32:
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
    case VK_FORMAT_A2R10G10B10_UNORM_PACK32: return OutputMode::Encoded;
    case VK_FORMAT_R8G8B8A8_SRGB:
    case VK_FORMAT_B8G8R8A8_SRGB:
    case VK_FORMAT_A8B8G8R8_SRGB_PACK32: return OutputMode::Linear;
    case VK_FORMAT_R16G16B16A16_SFLOAT:
    case VK_FORMAT_R32G32B32A32_SFLOAT:
    case VK_FORMAT_B10G11R11_UFLOAT_PACK32: return OutputMode::LinearScaled;
    default: return std::nullopt;
  }
}

std::string targetFormatError(const InstanceFns& fns, VkPhysicalDevice physicalDevice, VkFormat format) {
  const std::string n = std::to_string(static_cast<int>(format));
  if (!outputModeFor(format)) return "unsupported target format " + n;
  VkFormatProperties props{};
  fns.vkGetPhysicalDeviceFormatProperties(physicalDevice, format, &props);
  if ((props.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT) == 0)
    return "target format " + n + " does not support blending";
  return {};
}

}  // namespace wb::vulkan::detail
