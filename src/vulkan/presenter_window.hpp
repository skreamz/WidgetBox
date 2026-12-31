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
  SwapchainShape shape{};
  VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR;
  bool hdr = false;
  const FormatTarget* current = nullptr;  // into the presenter's targets, which never reallocate (reserved)
  std::vector<VkImage> images;
  std::vector<VkImageView> views;
  std::vector<VkSemaphore> presentSemaphores;  // one per image: signalled by the submit, waited by the present
  std::vector<VkFramebuffer> framebuffers;     // one per image, without dynamic rendering
  // One per frame-in-flight slot: signalled by the slot's acquire, and waited by the submit of the
  // same frame, so never signalled or pending when the slot is used again.
  std::vector<VkSemaphore> acquireSemaphores;

  // The extent resize() asked for, packed. Written before `resized` is set (release) and read
  // after it is taken (acquire), so a resize is never seen with the old extent.
  std::atomic<std::uint64_t> requested{0};
  std::atomic<bool> resized{false};
  bool outOfDate = true;     // recreate before the next frame
  bool checkShape = false;   // recreate before the next frame if the size or the rotation changed

  // The frame being presented.
  Presenter::Status status = Presenter::Status::Skipped;  // kept until the next one
  VkResult acquireResult = VK_NOT_READY;
  std::uint32_t image = 0;  // the acquired one
  bool stuck = false;       // the swapchain gave no image in time, and none since: kept until it does
  bool drawn = false;
  bool timedOut() const { return acquireResult == VK_TIMEOUT || acquireResult == VK_NOT_READY; }
  bool acquired() const { return acquireResult == VK_SUCCESS || acquireResult == VK_SUBOPTIMAL_KHR; }

  // PresenterAccess: how many of the next acquires, presents, format or image queries report what.
  std::uint32_t injectedOutOfDate = 0;
  std::uint32_t injectedSuboptimal = 0;
  std::uint32_t injectedPresentOutOfDate = 0;
  std::uint32_t injectedAcquireSurfaceLost = 0;
  std::uint32_t injectedAcquireTimeouts = 0;
  std::uint32_t injectedPresentSurfaceLost = 0;
  std::uint32_t injectedPresentOutOfMemory = 0;
  std::uint32_t injectedFormatsSurfaceLost = 0;
  std::uint32_t injectedImagesFailure = 0;
  std::function<bool(const VkSurfaceFormatKHR&)> formatFilter;
  bool onlyFifo = false;
  std::function<void(VkSurfaceCapabilitiesKHR&)> changeCapabilities;
  SwapchainRequest swapchainRequest{};  // with changeCapabilities: what it replaced
  std::function<void(VkCommandBuffer, VkImage)> onDrawn;
  std::uint64_t lastAcquireTimeout = 0;  // chosen for the last acquire, an injected one too
};

}  // namespace wb::vulkan::detail
