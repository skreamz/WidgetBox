// One window of a Presenter (presenter.cpp): its surface, swapchain and what belongs to that, the
// size the host asked for, and what the current frame does with it. Internal, not installed.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <vector>

#include "renderer_detail.hpp"

namespace wb::vulkan::detail {

// A renderer target the presenter declared for a swapchain format, and the render pass it was
// built with (without dynamic rendering; null while released).
struct FormatTarget {
  VkFormat format = VK_FORMAT_UNDEFINED;
  TargetId target{};
  VkRenderPass renderPass = VK_NULL_HANDLE;
};

struct PresentedWindow {
  PresentedWindow() = default;
  PresentedWindow(const PresentedWindow&) = delete;
  PresentedWindow& operator=(const PresentedWindow&) = delete;

  WindowId id{};
  VkSurfaceKHR surface = VK_NULL_HANDLE;  // the host's; null while lost

  VkSwapchainKHR swapchain = VK_NULL_HANDLE;
  VkFormat format = VK_FORMAT_UNDEFINED;
  VkColorSpaceKHR colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
  VkExtent2D extent{};
  bool hdr = false;
  const FormatTarget* current = nullptr;  // into the presenter's targets, which never reallocate (reserved)
  std::vector<VkImage> images;
  std::vector<VkImageView> views;
  std::vector<VkSemaphore> presentSemaphores;  // one per image: signalled by the submit, waited by the present
  std::vector<VkFramebuffer> framebuffers;     // one per image, without dynamic rendering

  // The extent resize() asked for, packed. Written before `resized` is set (release) and read
  // after it is taken (acquire), so a resize is never seen with the old extent.
  std::atomic<std::uint64_t> requested{0};
  std::atomic<bool> resized{false};
  bool outOfDate = true;     // recreate before the next frame
  bool checkExtent = false;  // recreate before the next frame if the extent changed

  // PresenterAccess: how many of the next acquires, presents or format queries report what.
  std::uint32_t injectedOutOfDate = 0;
  std::uint32_t injectedSuboptimal = 0;
  std::uint32_t injectedPresentOutOfDate = 0;
  std::uint32_t injectedAcquireSurfaceLost = 0;
  std::uint32_t injectedAcquireTimeouts = 0;
  std::uint32_t injectedPresentSurfaceLost = 0;
  std::uint32_t injectedFormatsSurfaceLost = 0;
  std::function<bool(const VkSurfaceFormatKHR&)> formatFilter;
};

}  // namespace wb::vulkan::detail
