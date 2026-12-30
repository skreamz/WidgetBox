#include <algorithm>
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

std::optional<VkSurfaceFormatKHR> chooseSurfaceFormat(std::span<const VkSurfaceFormatKHR> offered, bool hdr) {
  if (hdr) {
    for (const VkSurfaceFormatKHR& sf : offered)
      if (sf.format == VK_FORMAT_R16G16B16A16_SFLOAT && sf.colorSpace == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT)
        return sf;
  }
  for (const VkSurfaceFormatKHR& sf : offered)
    if ((sf.format == VK_FORMAT_B8G8R8A8_UNORM || sf.format == VK_FORMAT_R8G8B8A8_UNORM) &&
        sf.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
      return sf;
  return std::nullopt;
}

VkExtent2D swapchainExtent(const VkSurfaceCapabilitiesKHR& caps, VkExtent2D requested) {
  constexpr std::uint32_t kUndefined = 0xFFFFFFFFu;
  if (caps.currentExtent.width != kUndefined) return caps.currentExtent;
  if (requested.width == 0 || requested.height == 0) return {0, 0};
  return {std::clamp(requested.width, caps.minImageExtent.width, caps.maxImageExtent.width),
          std::clamp(requested.height, caps.minImageExtent.height, caps.maxImageExtent.height)};
}

SwapchainShape swapchainShape(const VkSurfaceCapabilitiesKHR& caps, VkExtent2D requested, bool preRotate) {
  const VkExtent2D reported = swapchainExtent(caps, requested);
  const VkSurfaceTransformFlagBitsKHR current = caps.currentTransform;
  if (preRotate && (caps.supportedTransforms & current) && turnFor(current)) {
    // `reported` with its sides exchanged for a quarter turn: what the window asked for when the
    // driver has turned the size already.
    const VkExtent2D exchanged = uprightExtent(reported, current);
    const bool turnedAlready = requested.width == exchanged.width && requested.height == exchanged.height;
    const VkExtent2D upright = turnedAlready ? requested : reported;
    const VkExtent2D extent = turnedAlready ? reported : exchanged;
    if (extent.width >= caps.minImageExtent.width && extent.width <= caps.maxImageExtent.width &&
        extent.height >= caps.minImageExtent.height && extent.height <= caps.maxImageExtent.height)
      return {extent, upright, current, current};
  }
  const bool identity = (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR) != 0;
  return {reported, reported, identity ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR : current,
          VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR};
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
