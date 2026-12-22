// wb::vulkan::Presenter: a swapchain on a host surface, presenting one window of a Renderer's
// frames (decisions "Standalone presentation", "Device loss", "Android lifecycle").
//
// Target ownership: a target the Presenter declares with one of its render passes (devices
// without dynamic rendering) lives as long as that render pass. When the Presenter destroys its
// render passes (releaseDevice, destruction) it retires those targets on the renderer, so neither
// draw nor Renderer::recreate ever uses a destroyed render pass; Presenter::recreate makes new
// passes and rebuilds its targets under the same ids. Its destruction retires every target it
// declared, dynamic-rendering ones too (releaseDevice leaves those to Renderer::recreate, which
// rebuilds them for Presenter::recreate).

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "renderer_detail.hpp"

namespace wb::vulkan {

namespace {

// The longest present waits for a swapchain image: a healthy swapchain hands one over within about
// a frame, so this only ends a wait that would otherwise never return (see present's acquire).
constexpr std::uint64_t kAcquireTimeoutNs = 250'000'000;

std::uint64_t pack(VkExtent2D e) { return (std::uint64_t{e.width} << 32) | e.height; }
VkExtent2D unpack(std::uint64_t v) {
  return {static_cast<std::uint32_t>(v >> 32), static_cast<std::uint32_t>(v & 0xFFFFFFFFu)};
}
bool sameExtent(VkExtent2D a, VkExtent2D b) { return a.width == b.width && a.height == b.height; }
bool zeroExtent(VkExtent2D e) { return e.width == 0 || e.height == 0; }

}  // namespace

struct Presenter::Impl {
  // A frame-in-flight slot: its command buffer is reused once its fence has signalled.
  struct Slot {
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkSemaphore acquired = VK_NULL_HANDLE;
    bool submitted = false;  // the fence belongs to a submission (never waited before the first)
  };
  // A renderer target the presenter declared for a swapchain format, and the render pass it was
  // built with (without dynamic rendering; null while released).
  struct FormatTarget {
    VkFormat format = VK_FORMAT_UNDEFINED;
    TargetId target{};
    VkRenderPass renderPass = VK_NULL_HANDLE;
  };
  enum class Refresh : std::uint8_t { Ready, ZeroExtent, Failed, DeviceLost, SurfaceLost };

  Impl(Renderer& r, detail::RendererState& s) : renderer(r), rs(s), ifn(s.ifn) {}
  Impl(const Impl&) = delete;
  Impl& operator=(const Impl&) = delete;
  ~Impl();

  Renderer& renderer;
  detail::RendererState& rs;
  const detail::InstanceFns& ifn;
  // Its own copy: the objects it made are destroyed through the device they were made on, even
  // when the renderer has moved on.
  detail::DeviceFns dfn{};
  const VkAllocationCallbacks* allocator = nullptr;
  Device* dev = nullptr;  // reports injected loss (Device::lost)
  detail::ChildToken child;
  bool released = false;  // releaseDevice: nothing of it is left on the device
  VkInstance instance = VK_NULL_HANDLE;
  VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
  VkDevice device = VK_NULL_HANDLE;
  VkQueue queue = VK_NULL_HANDLE;
  bool dynamicRendering = false;
  bool attached = false;  // owns the renderer's presenterAttached flag
  PresenterCreateInfo info{};

  std::vector<Slot> slots;
  std::uint32_t nextSlot = 0;

  VkSwapchainKHR swapchain = VK_NULL_HANDLE;
  VkFormat format = VK_FORMAT_UNDEFINED;
  VkColorSpaceKHR colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
  VkExtent2D extent{};
  bool hdr = false;
  const FormatTarget* current = nullptr;  // into targets, which never reallocates (reserved)
  std::vector<VkImage> images;
  std::vector<VkImageView> views;
  std::vector<VkSemaphore> presentSemaphores;  // one per image: signalled by the submit, waited by the present
  std::vector<VkFramebuffer> framebuffers;     // one per image, without dynamic rendering
  std::vector<FormatTarget> targets;
  // Query results, reused so a recreation does not allocate once they have grown.
  std::vector<VkSurfaceFormatKHR> surfaceFormats;
  std::vector<VkPresentModeKHR> presentModes;

  // The extent resize() asked for, packed. Written before `resized` is set (release) and read
  // after it is taken (acquire), so a resize is never seen with the old extent.
  std::atomic<std::uint64_t> requested{0};
  std::atomic<bool> resized{false};
  std::atomic<bool> paused{false};
  bool outOfDate = true;     // recreate before the next frame
  bool checkExtent = false;  // recreate before the next frame if the extent changed
  bool lost = false;
  std::uint32_t injectedOutOfDate = 0;
  std::uint32_t injectedSuboptimal = 0;
  std::uint32_t injectedPresentOutOfDate = 0;  // PresenterAccess
  std::uint32_t injectedSubmitFailures = 0;    // PresenterAccess
  std::uint32_t injectedAcquireSurfaceLost = 0;  // PresenterAccess
  std::uint32_t injectedAcquireTimeouts = 0;     // PresenterAccess
  std::uint64_t lastAcquireTimeout = 0;          // PresenterAccess: the last real acquire's
  std::uint32_t injectedPresentSurfaceLost = 0;  // PresenterAccess
  std::uint32_t injectedFormatsSurfaceLost = 0;  // PresenterAccess
  std::function<bool(const VkSurfaceFormatKHR&)> formatFilter;  // PresenterAccess
  Stats stats{};

  // Takes the device's handles, functions and allocator (from the renderer's create info).
  void adopt(Device& device);
  bool createSlots(std::uint32_t count, std::string& error);
  // A clear-store-present render pass for `f` (devices without dynamic rendering), or null.
  VkRenderPass createRenderPass(VkFormat f);
  // Destroys everything it made on the device, without waiting; keeps the targets' formats and ids.
  void destroyObjects();
  // Retires the renderer targets declared with its render passes (before those are destroyed),
  // or with `all` every target it declared (its destruction: nothing draws them again, and
  // Renderer::recreate must not rebuild them).
  void retireTargets(bool all = false);
  // The swapchain and what belongs to it, after waiting for the queue.
  void dropSwapchain();
  // Reports loss: present returns DeviceLost from now on, and the renderer is lost.
  Status deviceLost();
  // VK_ERROR_SURFACE_LOST_KHR: as surfaceLost() (the swapchain goes, the surface is forgotten, so
  // present skips until setSurface); returns SurfaceLost.
  Status surfaceGone();
  // Waits for the queue (and so for every frame and present that used the swapchain's objects).
  void idle();
  void destroySwapchainObjects();
  // The surface format a new swapchain gets in `chosen` (not yet committed to format, colorSpace
  // and hdr): Ready, SurfaceLost (VK_ERROR_SURFACE_LOST_KHR from the query) or Failed.
  Refresh chooseFormat(VkSurfaceFormatKHR& chosen, std::string& error);
  VkPresentModeKHR choosePresentMode();
  const FormatTarget* targetFor(VkFormat f, bool hdrFormat, std::string& error);
  // vkQueueSubmit, or an injected VK_ERROR_OUT_OF_HOST_MEMORY.
  VkResult submit(const VkSubmitInfo& si, VkFence fence);
  // Recreates the swapchain when out of date, or when checkExtent and the extent changed.
  Refresh refresh(std::string& error);
  Refresh createSwapchain(const VkSurfaceCapabilitiesKHR& caps, VkExtent2D newExtent, std::string& error);
  // Ends and submits `slot`'s command buffer without the acquire semaphore (a frame whose image
  // was never acquired still has its texture work), then moves to the next slot.
  Status submitBare(Slot& slot, std::uint32_t slotIndex);
  void recordPass(VkCommandBuffer cmd, std::uint32_t image, const Frame& frame, std::uint32_t slotIndex, bool& drawn);
  Status present(Frame& frame);
};

Presenter::Impl::~Impl() {
  if (!released) {
    if (device) idle();
    retireTargets(true);
    destroyObjects();
  } else {
    retireTargets(true);  // the render-pass ones already are
  }
  if (attached) rs.presenterAttached = false;
}

void Presenter::Impl::adopt(Device& d) {
  dev = &d;
  instance = d.instance();
  physicalDevice = d.physicalDevice();
  device = d.device();
  queue = d.queue();
  dfn = rs.dfn;
  allocator = rs.allocator();
  dynamicRendering = rs.info.dynamicRendering;
  child = detail::ChildToken::of(device);
}

void Presenter::Impl::destroyObjects() {
  if (device) {
    destroySwapchainObjects();
    if (swapchain) dfn.vkDestroySwapchainKHR(device, swapchain, allocator);
    for (Slot& s : slots) {
      if (s.acquired) dfn.vkDestroySemaphore(device, s.acquired, allocator);
      if (s.fence) dfn.vkDestroyFence(device, s.fence, allocator);
      if (s.pool) dfn.vkDestroyCommandPool(device, s.pool, allocator);
    }
    for (FormatTarget& t : targets)
      if (t.renderPass) dfn.vkDestroyRenderPass(device, t.renderPass, allocator);
  }
  for (FormatTarget& t : targets) t.renderPass = VK_NULL_HANDLE;
  swapchain = VK_NULL_HANDLE;
  current = nullptr;
  slots.clear();
  nextSlot = 0;
  outOfDate = true;
}

void Presenter::Impl::retireTargets(bool all) {
  for (const FormatTarget& t : targets)
    if (all || t.renderPass) rs.retireTarget(t.target);
}

void Presenter::Impl::dropSwapchain() {
  idle();
  destroySwapchainObjects();
  if (swapchain) dfn.vkDestroySwapchainKHR(device, swapchain, allocator);
  swapchain = VK_NULL_HANDLE;
  current = nullptr;
  outOfDate = true;
}

Presenter::Status Presenter::Impl::surfaceGone() {
  dropSwapchain();
  info.surface = VK_NULL_HANDLE;
  return Status::SurfaceLost;
}

Presenter::Status Presenter::Impl::deviceLost() {
  lost = true;
  renderer.setDeviceLost();
  return Status::DeviceLost;
}

bool Presenter::Impl::createSlots(std::uint32_t count, std::string& error) {
  slots.resize(count);
  for (Slot& s : slots) {
    VkCommandPoolCreateInfo pi{};
    pi.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pi.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pi.queueFamilyIndex = rs.info.queueFamily;
    VkCommandBufferAllocateInfo ai{};
    ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 1;
    VkFenceCreateInfo fi{};
    fi.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    VkSemaphoreCreateInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    if (dfn.vkCreateCommandPool(device, &pi, allocator, &s.pool) != VK_SUCCESS) {
      s.pool = VK_NULL_HANDLE;
    } else {
      ai.commandPool = s.pool;
      if (dfn.vkAllocateCommandBuffers(device, &ai, &s.cmd) == VK_SUCCESS &&
          dfn.vkCreateFence(device, &fi, allocator, &s.fence) == VK_SUCCESS &&
          dfn.vkCreateSemaphore(device, &si, allocator, &s.acquired) == VK_SUCCESS)
        continue;
    }
    error = "wb::vulkan: creating the presenter's command buffers, fences and semaphores failed";
    return false;
  }
  return true;
}

void Presenter::Impl::idle() {
  if (queue) dfn.vkQueueWaitIdle(queue);
  // The queue is idle: every submitted fence has signalled.
}

void Presenter::Impl::destroySwapchainObjects() {
  for (VkFramebuffer fb : framebuffers) dfn.vkDestroyFramebuffer(device, fb, allocator);
  framebuffers.clear();
  for (VkImageView v : views) dfn.vkDestroyImageView(device, v, allocator);
  views.clear();
  for (VkSemaphore s : presentSemaphores) dfn.vkDestroySemaphore(device, s, allocator);
  presentSemaphores.clear();
  images.clear();
}

Presenter::Impl::Refresh Presenter::Impl::chooseFormat(VkSurfaceFormatKHR& chosen, std::string& error) {
  std::uint32_t count = 0;
  VkResult r = VK_ERROR_SURFACE_LOST_KHR;
  if (injectedFormatsSurfaceLost > 0) --injectedFormatsSurfaceLost;
  else r = ifn.vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, info.surface, &count, nullptr);
  if (r == VK_SUCCESS) {
    surfaceFormats.resize(count);
    if (count)
      r = ifn.vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, info.surface, &count, surfaceFormats.data());
  }
  // As the capabilities query: the surface went away (Android), not a failure.
  if (r == VK_ERROR_SURFACE_LOST_KHR) return Refresh::SurfaceLost;
  if (r < VK_SUCCESS) {
    error = "wb::vulkan: vkGetPhysicalDeviceSurfaceFormatsKHR failed (VkResult " + std::to_string(r) + ")";
    return Refresh::Failed;
  }
  surfaceFormats.resize(count);
  if (formatFilter) std::erase_if(surfaceFormats, [this](const VkSurfaceFormatKHR& sf) { return !formatFilter(sf); });
  const std::optional<VkSurfaceFormatKHR> found = detail::chooseSurfaceFormat(surfaceFormats, info.hdr);
  if (!found) {
    error = "wb::vulkan: the surface offers neither B8G8R8A8_UNORM nor R8G8B8A8_UNORM in SRGB_NONLINEAR";
    return Refresh::Failed;
  }
  chosen = *found;
  return Refresh::Ready;
}

VkPresentModeKHR Presenter::Impl::choosePresentMode() {
  if (info.vsync) return VK_PRESENT_MODE_FIFO_KHR;  // always supported
  std::uint32_t count = 0;
  if (ifn.vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice, info.surface, &count, nullptr) != VK_SUCCESS)
    return VK_PRESENT_MODE_FIFO_KHR;
  presentModes.resize(count);
  if (count && ifn.vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice, info.surface, &count,
                                                             presentModes.data()) < VK_SUCCESS)
    return VK_PRESENT_MODE_FIFO_KHR;
  presentModes.resize(count);
  for (VkPresentModeKHR want : {VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR})
    if (std::ranges::find(presentModes, want) != presentModes.end()) return want;
  return VK_PRESENT_MODE_FIFO_KHR;
}

const Presenter::Impl::FormatTarget* Presenter::Impl::targetFor(VkFormat f, bool hdrFormat, std::string& error) {
  for (const FormatTarget& t : targets)
    if (t.format == f) return &t;
  if (targets.size() == targets.capacity()) {
    // `current` points into the vector; a format change is rare, so this never happens in practice.
    error = "wb::vulkan: the presenter has declared a target for too many swapchain formats";
    return nullptr;
  }
  FormatTarget t;
  t.format = f;
  TargetDesc desc;
  desc.format = f;
  desc.sdrWhiteScale = hdrFormat ? info.sdrWhiteScale : 1.0f;
  if (!dynamicRendering) {
    t.renderPass = createRenderPass(f);
    if (!t.renderPass) {
      error = "wb::vulkan: creating the presenter's render pass failed";
      return nullptr;
    }
    desc.renderPass = t.renderPass;
  }
  const std::optional<TargetId> id = renderer.addTarget(desc, &error);
  if (!id) {
    if (t.renderPass) dfn.vkDestroyRenderPass(device, t.renderPass, allocator);
    return nullptr;
  }
  t.target = *id;
  rs.targets[static_cast<std::size_t>(*id)].presenterOwned = true;
  targets.push_back(t);
  return &targets.back();
}

VkRenderPass Presenter::Impl::createRenderPass(VkFormat f) {
  // Cleared, stored and left for presentation; the external dependency orders the clear after
  // the acquire semaphore's wait (at COLOR_ATTACHMENT_OUTPUT).
  VkAttachmentDescription attachment{};
  attachment.format = f;
  attachment.samples = VK_SAMPLE_COUNT_1_BIT;
  attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
  attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
  attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  attachment.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
  const VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
  VkSubpassDescription subpass{};
  subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
  subpass.colorAttachmentCount = 1;
  subpass.pColorAttachments = &ref;
  VkSubpassDependency dependency{};
  dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
  dependency.dstSubpass = 0;
  dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  dependency.srcAccessMask = 0;
  dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  VkRenderPassCreateInfo ri{};
  ri.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
  ri.attachmentCount = 1;
  ri.pAttachments = &attachment;
  ri.subpassCount = 1;
  ri.pSubpasses = &subpass;
  ri.dependencyCount = 1;
  ri.pDependencies = &dependency;
  VkRenderPass pass = VK_NULL_HANDLE;
  if (dfn.vkCreateRenderPass(device, &ri, allocator, &pass) != VK_SUCCESS) return VK_NULL_HANDLE;
  return pass;
}

Presenter::Impl::Refresh Presenter::Impl::refresh(std::string& error) {
  if (!outOfDate && !checkExtent) return Refresh::Ready;
  VkSurfaceCapabilitiesKHR caps{};
  const VkResult r = ifn.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice, info.surface, &caps);
  if (r == VK_ERROR_DEVICE_LOST) return Refresh::DeviceLost;
  if (r == VK_ERROR_SURFACE_LOST_KHR) return Refresh::SurfaceLost;
  if (r != VK_SUCCESS) {
    error = "wb::vulkan: vkGetPhysicalDeviceSurfaceCapabilitiesKHR failed (VkResult " + std::to_string(r) + ")";
    return Refresh::Failed;
  }
  const VkExtent2D next = detail::swapchainExtent(caps, unpack(requested.load(std::memory_order_relaxed)));
  if (zeroExtent(next)) return Refresh::ZeroExtent;
  if (!outOfDate && swapchain && sameExtent(next, extent)) {
    checkExtent = false;  // SUBOPTIMAL at the same extent (a rotated surface): keep the swapchain
    return Refresh::Ready;
  }
  return createSwapchain(caps, next, error);
}

Presenter::Impl::Refresh Presenter::Impl::createSwapchain(const VkSurfaceCapabilitiesKHR& caps, VkExtent2D newExtent,
                                                          std::string& error) {
  // The old swapchain's images, views and semaphores may still be in use by earlier frames and
  // presents.
  idle();
  VkSurfaceFormatKHR chosen{};
  if (const Refresh formats = chooseFormat(chosen, error); formats != Refresh::Ready) return formats;
  const bool chosenHdr = chosen.colorSpace == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT;
  // Declared on the renderer for a new format (a pipeline, counted in pipelinesCreated).
  const FormatTarget* target = targetFor(chosen.format, chosenHdr, error);
  if (!target) return Refresh::Failed;

  std::uint32_t imageCount = caps.minImageCount + 1;
  if (caps.maxImageCount != 0) imageCount = std::min(imageCount, caps.maxImageCount);
  VkCompositeAlphaFlagBitsKHR alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
  for (VkCompositeAlphaFlagBitsKHR bit :
       {VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
        VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
        VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR}) {
    if (caps.supportedCompositeAlpha & bit) {
      alpha = bit;
      break;
    }
  }
  // IDENTITY even when the surface is rotated (Android then reports SUBOPTIMAL, handled by
  // checkExtent); the current transform only where IDENTITY is not supported.
  const VkSurfaceTransformFlagBitsKHR transform = (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
                                                      ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR
                                                      : caps.currentTransform;

  VkSwapchainCreateInfoKHR ci{};
  ci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
  ci.surface = info.surface;
  ci.minImageCount = imageCount;
  ci.imageFormat = chosen.format;
  ci.imageColorSpace = chosen.colorSpace;
  ci.imageExtent = newExtent;
  ci.imageArrayLayers = 1;
  ci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
  ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
  ci.preTransform = transform;
  ci.compositeAlpha = alpha;
  ci.presentMode = choosePresentMode();
  ci.clipped = VK_TRUE;
  ci.oldSwapchain = swapchain;
  VkSwapchainKHR created = VK_NULL_HANDLE;
  const VkResult r = dfn.vkCreateSwapchainKHR(device, &ci, allocator, &created);
  // The old swapchain is retired whether or not creation succeeded.
  destroySwapchainObjects();
  if (swapchain) dfn.vkDestroySwapchainKHR(device, swapchain, allocator);
  swapchain = VK_NULL_HANDLE;
  current = nullptr;
  if (r == VK_ERROR_DEVICE_LOST) return Refresh::DeviceLost;
  if (r == VK_ERROR_SURFACE_LOST_KHR) return Refresh::SurfaceLost;
  if (r != VK_SUCCESS) {
    error = "wb::vulkan: vkCreateSwapchainKHR failed (VkResult " + std::to_string(r) + ")";
    return Refresh::Failed;
  }
  swapchain = created;
  extent = newExtent;
  format = chosen.format;
  colorSpace = chosen.colorSpace;
  hdr = chosenHdr;
  ++stats.swapchainsCreated;

  std::uint32_t count = 0;
  dfn.vkGetSwapchainImagesKHR(device, swapchain, &count, nullptr);
  images.resize(count);
  if (dfn.vkGetSwapchainImagesKHR(device, swapchain, &count, images.data()) < VK_SUCCESS) {
    error = "wb::vulkan: vkGetSwapchainImagesKHR failed";
    return Refresh::Failed;
  }
  images.resize(count);
  for (VkImage image : images) {
    VkImageViewCreateInfo vi{};
    vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    vi.image = image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = format;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkImageView view = VK_NULL_HANDLE;
    VkSemaphoreCreateInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    VkSemaphore semaphore = VK_NULL_HANDLE;
    bool ok = dfn.vkCreateImageView(device, &vi, allocator, &view) == VK_SUCCESS;
    if (ok) views.push_back(view);
    ok = ok && dfn.vkCreateSemaphore(device, &si, allocator, &semaphore) == VK_SUCCESS;
    if (ok) presentSemaphores.push_back(semaphore);
    if (ok && target->renderPass) {
      VkFramebufferCreateInfo fi{};
      fi.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
      fi.renderPass = target->renderPass;
      fi.attachmentCount = 1;
      fi.pAttachments = &view;
      fi.width = newExtent.width;
      fi.height = newExtent.height;
      fi.layers = 1;
      VkFramebuffer fb = VK_NULL_HANDLE;
      ok = dfn.vkCreateFramebuffer(device, &fi, allocator, &fb) == VK_SUCCESS;
      if (ok) framebuffers.push_back(fb);
    }
    if (!ok) {
      error = "wb::vulkan: creating the swapchain's image views, semaphores or framebuffers failed";
      destroySwapchainObjects();
      dfn.vkDestroySwapchainKHR(device, swapchain, allocator);
      swapchain = VK_NULL_HANDLE;
      return Refresh::Failed;
    }
  }
  current = target;
  outOfDate = false;
  checkExtent = false;
  return Refresh::Ready;
}

VkResult Presenter::Impl::submit(const VkSubmitInfo& si, VkFence fence) {
  if (injectedSubmitFailures > 0) {
    --injectedSubmitFailures;
    return VK_ERROR_OUT_OF_HOST_MEMORY;
  }
  return dfn.vkQueueSubmit(queue, 1, &si, fence);
}

Presenter::Status Presenter::Impl::submitBare(Slot& slot, std::uint32_t slotIndex) {
  dfn.vkEndCommandBuffer(slot.cmd);
  dfn.vkResetFences(device, 1, &slot.fence);
  slot.submitted = false;  // the fence is unsignalled: never waited until a submit succeeds
  VkSubmitInfo si{};
  si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
  si.commandBufferCount = 1;
  si.pCommandBuffers = &slot.cmd;
  const VkResult r = submit(si, slot.fence);
  if (r == VK_ERROR_DEVICE_LOST) return deviceLost();
  if (r != VK_SUCCESS) {
    // The slot is used again without a fence wait: the earlier frames must be done with what its
    // reset releases. The renderer applies the prepared texture work again next frame.
    idle();
    rs.unapplySlot(slotIndex);
    return Status::Failed;
  }
  slot.submitted = true;
  nextSlot = (nextSlot + 1) % static_cast<std::uint32_t>(slots.size());
  return Status::OutOfDate;
}

void Presenter::Impl::recordPass(VkCommandBuffer cmd, std::uint32_t image, const Frame& frame,
                                 std::uint32_t slotIndex, bool& drawn) {
  VkClearValue clear{};
  clear.color = info.clearColor;
  const VkRect2D area{{0, 0}, extent};
  if (dynamicRendering) {
    VkImageMemoryBarrier toAttachment{};
    toAttachment.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    toAttachment.srcAccessMask = 0;
    toAttachment.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    toAttachment.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    toAttachment.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    toAttachment.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toAttachment.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toAttachment.image = images[image];
    toAttachment.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    // After the acquire semaphore's wait, which is at COLOR_ATTACHMENT_OUTPUT.
    dfn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                             VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0, nullptr, 1,
                             &toAttachment);
    VkRenderingAttachmentInfo attachment{};
    attachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    attachment.imageView = views[image];
    attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachment.clearValue = clear;
    VkRenderingInfo ri{};
    ri.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    ri.renderArea = area;
    ri.layerCount = 1;
    ri.colorAttachmentCount = 1;
    ri.pColorAttachments = &attachment;
    dfn.vkCmdBeginRendering(cmd, &ri);
  } else {
    VkRenderPassBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    bi.renderPass = current->renderPass;
    bi.framebuffer = framebuffers[image];
    bi.renderArea = area;
    bi.clearValueCount = 1;
    bi.pClearValues = &clear;
    dfn.vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
  }
  drawn = renderer.draw(frame, info.window, cmd, {current->target, extent, slotIndex});
  if (dynamicRendering) {
    dfn.vkCmdEndRendering(cmd);
    VkImageMemoryBarrier toPresent{};
    toPresent.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    toPresent.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    toPresent.dstAccessMask = 0;
    toPresent.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    toPresent.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    toPresent.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toPresent.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toPresent.image = images[image];
    toPresent.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    // The present waits on the submit's semaphore, which covers every earlier command.
    dfn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &toPresent);
  } else {
    dfn.vkCmdEndRenderPass(cmd);
  }
}

Presenter::Status Presenter::Impl::present(Frame& frame) {
  if (lost || dev->lost()) return deviceLost();
  if (paused.load(std::memory_order_relaxed) || frame.empty() || info.surface == VK_NULL_HANDLE) return Status::Skipped;
  if (resized.exchange(false, std::memory_order_acquire)) checkExtent = true;

  std::string error;  // only filled on failures, which may allocate
  switch (refresh(error)) {
    case Refresh::Ready: break;
    case Refresh::ZeroExtent: return Status::Skipped;
    case Refresh::Failed: return Status::Failed;
    case Refresh::DeviceLost: return deviceLost();
    case Refresh::SurfaceLost: return surfaceGone();
  }
  if (!swapchain || !current) return Status::Skipped;

  const std::uint32_t slotIndex = nextSlot;
  Slot& slot = slots[slotIndex];
  if (slot.submitted) {
    // The renderer's slot promise: this slot's previous frame has completed.
    ++stats.fenceWaits;
    const VkResult r = dfn.vkWaitForFences(device, 1, &slot.fence, VK_TRUE, UINT64_MAX);
    if (r == VK_ERROR_DEVICE_LOST) return deviceLost();
    if (r != VK_SUCCESS) return Status::Failed;
  }
  if (dfn.vkResetCommandPool(device, slot.pool, 0) != VK_SUCCESS) return Status::Failed;
  VkCommandBufferBeginInfo bi{};
  bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
  bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if (dfn.vkBeginCommandBuffer(slot.cmd, &bi) != VK_SUCCESS) return Status::Failed;
  // Before the acquire: a frame from another renderer is refused without touching the swapchain.
  if (!renderer.prepare(frame, slot.cmd, slotIndex)) {
    dfn.vkEndCommandBuffer(slot.cmd);  // never submitted; the next use resets the pool
    return Status::Failed;
  }

  std::uint32_t image = 0;
  VkResult acquired = VK_ERROR_OUT_OF_DATE_KHR;
  if (injectedOutOfDate > 0) --injectedOutOfDate;
  else if (injectedAcquireSurfaceLost > 0) {
    --injectedAcquireSurfaceLost;
    acquired = VK_ERROR_SURFACE_LOST_KHR;
  } else if (injectedAcquireTimeouts > 0) {
    --injectedAcquireTimeouts;
    acquired = VK_TIMEOUT;
  } else {
    lastAcquireTimeout = kAcquireTimeoutNs;
    acquired = dfn.vkAcquireNextImageKHR(device, swapchain, kAcquireTimeoutNs, slot.acquired, VK_NULL_HANDLE, &image);
  }
  if (acquired == VK_ERROR_DEVICE_LOST) return deviceLost();
  if (acquired == VK_TIMEOUT || acquired == VK_NOT_READY) {
    // No image in time: some Android drivers block in dequeueBuffer for good when the surface goes
    // at the wrong moment, and an unbounded wait would stop the app's event pump with it. Nothing
    // was signalled; the prepared texture work is submitted and the frame skipped.
    const Status bare = submitBare(slot, slotIndex);
    return bare == Status::OutOfDate ? Status::Skipped : bare;
  }
  if (acquired != VK_SUCCESS && acquired != VK_SUBOPTIMAL_KHR) {
    // The texture work prepare recorded is submitted anyway: the renderer counts it as applied
    // (or, when the submit fails, applies it again with a later frame).
    if (acquired == VK_ERROR_OUT_OF_DATE_KHR) outOfDate = true;  // even if the submit fails
    const Status bare = submitBare(slot, slotIndex);
    if (bare == Status::DeviceLost) return bare;
    // The surface went away (Android destroys it before the app sees the pause).
    if (acquired == VK_ERROR_SURFACE_LOST_KHR) return surfaceGone();
    if (bare != Status::OutOfDate) return bare;
    if (acquired != VK_ERROR_OUT_OF_DATE_KHR) return Status::Failed;
    switch (refresh(error)) {
      case Refresh::DeviceLost: return deviceLost();
      case Refresh::SurfaceLost: return surfaceGone();
      default: return Status::OutOfDate;  // a failed or zero-extent recreation retries next frame
    }
  }

  bool drawn = false;
  recordPass(slot.cmd, image, frame, slotIndex, drawn);
  dfn.vkEndCommandBuffer(slot.cmd);
  dfn.vkResetFences(device, 1, &slot.fence);
  slot.submitted = false;  // the fence is unsignalled: never waited until a submit succeeds
  const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  VkSubmitInfo si{};
  si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
  si.waitSemaphoreCount = 1;
  si.pWaitSemaphores = &slot.acquired;
  si.pWaitDstStageMask = &waitStage;
  si.commandBufferCount = 1;
  si.pCommandBuffers = &slot.cmd;
  si.signalSemaphoreCount = 1;
  si.pSignalSemaphores = &presentSemaphores[image];
  VkResult submitted = submit(si, slot.fence);
  if (submitted != VK_SUCCESS && submitted != VK_ERROR_DEVICE_LOST) {
    // The image is acquired and the slot's acquire semaphore has a pending signal. Submit the
    // frame again without the present semaphore: that consumes the acquire semaphore and still
    // runs the texture work; the never-presented image is released by recreating the swapchain.
    si.signalSemaphoreCount = 0;
    si.pSignalSemaphores = nullptr;
    submitted = submit(si, slot.fence);
    if (submitted == VK_SUCCESS) {
      slot.submitted = true;
      nextSlot = (nextSlot + 1) % static_cast<std::uint32_t>(slots.size());
      outOfDate = true;
      return Status::Failed;
    }
  }
  if (submitted == VK_ERROR_DEVICE_LOST) return deviceLost();
  if (submitted != VK_SUCCESS) {
    // Nothing waits on the acquire semaphore: replace it, once the queue is idle, and recreate.
    // The renderer applies the prepared texture work again next frame.
    idle();
    rs.unapplySlot(slotIndex);
    dfn.vkDestroySemaphore(device, slot.acquired, allocator);
    slot.acquired = VK_NULL_HANDLE;
    VkSemaphoreCreateInfo sci{};
    sci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    if (dfn.vkCreateSemaphore(device, &sci, allocator, &slot.acquired) != VK_SUCCESS) {
      slot.acquired = VK_NULL_HANDLE;
      deviceLost();  // the slot is unusable; recovery is the device-loss path
    }
    outOfDate = true;
    return Status::Failed;
  }
  slot.submitted = true;
  nextSlot = (nextSlot + 1) % static_cast<std::uint32_t>(slots.size());

  VkPresentInfoKHR pi{};
  pi.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
  pi.waitSemaphoreCount = 1;
  pi.pWaitSemaphores = &presentSemaphores[image];
  pi.swapchainCount = 1;
  pi.pSwapchains = &swapchain;
  pi.pImageIndices = &image;
  VkResult presented = dfn.vkQueuePresentKHR(queue, &pi);
  if (presented == VK_SUCCESS && injectedPresentOutOfDate > 0) {
    --injectedPresentOutOfDate;
    presented = VK_ERROR_OUT_OF_DATE_KHR;
  } else if (presented == VK_SUCCESS && injectedPresentSurfaceLost > 0) {
    --injectedPresentSurfaceLost;
    presented = VK_ERROR_SURFACE_LOST_KHR;
  } else if (presented == VK_SUCCESS && injectedSuboptimal > 0) {
    --injectedSuboptimal;
    presented = VK_SUBOPTIMAL_KHR;
  }
  if (presented == VK_ERROR_DEVICE_LOST) return deviceLost();
  if (presented == VK_ERROR_SURFACE_LOST_KHR) return surfaceGone();  // the frame's work was submitted
  if (presented == VK_ERROR_OUT_OF_DATE_KHR) {
    outOfDate = true;  // recreated before the next frame
    return Status::OutOfDate;
  }
  if (presented != VK_SUCCESS && presented != VK_SUBOPTIMAL_KHR) return Status::Failed;
  // Recreated before the next frame only if the extent changed (never a storm while rotated).
  if (presented == VK_SUBOPTIMAL_KHR || acquired == VK_SUBOPTIMAL_KHR) checkExtent = true;
  ++stats.framesPresented;
  return drawn ? Status::Presented : Status::Failed;
}

Presenter::Presenter(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

Presenter::~Presenter() = default;

std::unique_ptr<Presenter> Presenter::create(Device& device, Renderer& renderer, const PresenterCreateInfo& info,
                                             std::string* error) {
  const auto fail = [&](std::string message) -> std::unique_ptr<Presenter> {
    if (error) *error = std::move(message);
    return nullptr;
  };
  detail::RendererState& rs = detail::RendererAccess::state(renderer);
  if (rs.info.device != device.device())
    return fail("wb::vulkan: the renderer was created on another VkDevice than the presenter's Device");
  if (rs.info.queueFamily != device.queueFamily())
    return fail("wb::vulkan: the renderer's queue family is not the Device's");
  if (rs.presenterAttached)
    return fail("wb::vulkan: the renderer already has a Presenter (one Presenter per Renderer: each waits only "
                "its own fences, so a second would break the frame-in-flight slot promise)");
  if (info.surface == VK_NULL_HANDLE) return fail("wb::vulkan: PresenterCreateInfo::surface is null");
  if (!rs.dfn.vkCreateSwapchainKHR || !rs.dfn.vkAcquireNextImageKHR || !rs.dfn.vkQueuePresentKHR)
    return fail("wb::vulkan: the device has no VK_KHR_swapchain");
  if (!rs.ifn.vkGetPhysicalDeviceSurfaceSupportKHR || !rs.ifn.vkGetPhysicalDeviceSurfaceCapabilitiesKHR ||
      !rs.ifn.vkGetPhysicalDeviceSurfaceFormatsKHR || !rs.ifn.vkGetPhysicalDeviceSurfacePresentModesKHR)
    return fail("wb::vulkan: the instance has no VK_KHR_surface");
  VkBool32 presents = VK_FALSE;
  if (rs.ifn.vkGetPhysicalDeviceSurfaceSupportKHR(device.physicalDevice(), device.queueFamily(), info.surface,
                                                  &presents) != VK_SUCCESS ||
      !presents)
    return fail("wb::vulkan: the Device's queue family cannot present to the surface");

  if (renderer.deviceLost()) return fail("wb::vulkan: the renderer is lost (recreate it first)");

  auto impl = std::make_unique<Impl>(renderer, rs);
  impl->adopt(device);
  impl->info = info;
  impl->requested.store(pack(info.extent), std::memory_order_relaxed);
  rs.presenterAttached = true;
  impl->attached = true;
  impl->targets.reserve(8);
  impl->images.reserve(8);
  impl->views.reserve(8);
  impl->presentSemaphores.reserve(8);
  impl->framebuffers.reserve(8);
  impl->surfaceFormats.reserve(16);
  impl->presentModes.reserve(8);

  std::string why;
  if (!impl->createSlots(static_cast<std::uint32_t>(rs.slots.size()), why)) return fail(why);
  // A zero extent (a minimised window, or a surface that leaves the extent to the application
  // with a zero info.extent) leaves the swapchain to the first frame with a non-zero one.
  switch (impl->refresh(why)) {
    case Impl::Refresh::Ready:
    case Impl::Refresh::ZeroExtent: break;
    case Impl::Refresh::Failed: return fail(why);
    case Impl::Refresh::DeviceLost: return fail("wb::vulkan: the device was lost creating the swapchain");
    case Impl::Refresh::SurfaceLost: return fail("wb::vulkan: the surface was lost creating the swapchain");
  }
  return std::unique_ptr<Presenter>(new Presenter(std::move(impl)));
}

Presenter::Status Presenter::present(Frame& frame) { return impl_->present(frame); }

void Presenter::resize(VkExtent2D extent) {
  impl_->requested.store(pack(extent), std::memory_order_relaxed);
  impl_->resized.store(true, std::memory_order_release);  // publishes `requested` with it
}

void Presenter::setPaused(bool paused) { impl_->paused.store(paused, std::memory_order_relaxed); }
bool Presenter::paused() const { return impl_->paused.load(std::memory_order_relaxed); }

void Presenter::waitIdle() {
  for (Impl::Slot& s : impl_->slots)
    if (s.submitted) impl_->dfn.vkWaitForFences(impl_->device, 1, &s.fence, VK_TRUE, UINT64_MAX);
}

void Presenter::surfaceLost() {
  Impl& p = *impl_;
  if (p.released) {
    p.info.surface = VK_NULL_HANDLE;
    return;
  }
  p.dropSwapchain();
  p.info.surface = VK_NULL_HANDLE;
}

bool Presenter::setSurface(VkSurfaceKHR surface) {
  Impl& p = *impl_;
  if (surface == VK_NULL_HANDLE || p.released || p.lost) return false;
  VkBool32 presents = VK_FALSE;
  if (p.ifn.vkGetPhysicalDeviceSurfaceSupportKHR(p.physicalDevice, p.rs.info.queueFamily, surface, &presents) !=
          VK_SUCCESS ||
      !presents)
    return false;
  // A swapchain on another surface cannot be the new one's oldSwapchain: it goes first.
  p.dropSwapchain();
  p.info.surface = surface;
  std::string error;
  switch (p.refresh(error)) {
    case Impl::Refresh::Ready:
    case Impl::Refresh::ZeroExtent: return true;
    case Impl::Refresh::Failed: return false;
    case Impl::Refresh::DeviceLost: p.deviceLost(); return false;
    case Impl::Refresh::SurfaceLost: p.surfaceGone(); return false;
  }
  return false;
}

void Presenter::releaseDevice() {
  Impl& p = *impl_;
  if (p.released) return;
  p.retireTargets();
  p.destroyObjects();
  p.child.reset();
  p.released = true;
  p.lost = true;
}

bool Presenter::recreate(Device& device, Renderer& renderer) {
  Impl& p = *impl_;
  if (&renderer != &p.renderer || renderer.deviceLost() || p.rs.info.device != device.device() ||
      p.rs.info.queueFamily != device.queueFamily())
    return false;
  // Anything still on the old device goes first (nothing when already released), once its frames
  // are done.
  if (!p.released) p.idle();
  releaseDevice();
  p.adopt(device);
  p.released = false;
  std::string error;
  bool ok = p.createSlots(static_cast<std::uint32_t>(p.rs.slots.size()), error);
  // Its targets again, under their ids: with a new render pass each, or (dynamic rendering) as
  // the renderer rebuilt them, unless it retired them.
  for (Impl::FormatTarget& t : p.targets) {
    if (!ok) break;
    if (!p.dynamicRendering) {
      t.renderPass = p.createRenderPass(t.format);
      ok = t.renderPass != VK_NULL_HANDLE;
    }
    const auto index = static_cast<std::size_t>(t.target);
    if (ok && (t.renderPass || p.rs.targets[index].retired)) ok = p.rs.rebuildTarget(t.target, t.renderPass, error);
  }
  if (ok && p.info.surface) {
    switch (p.refresh(error)) {
      case Impl::Refresh::Ready:
      case Impl::Refresh::ZeroExtent: break;
      case Impl::Refresh::Failed:
      case Impl::Refresh::DeviceLost: ok = false; break;
      case Impl::Refresh::SurfaceLost:
        p.surfaceGone();  // the device is fine: present skips until setSurface
        break;
    }
  }
  if (!ok) {
    releaseDevice();
    return false;
  }
  p.lost = false;
  return true;
}

VkFormat Presenter::format() const { return impl_->format; }
VkColorSpaceKHR Presenter::colorSpace() const { return impl_->colorSpace; }
VkExtent2D Presenter::extent() const { return impl_->extent; }
bool Presenter::hdrActive() const { return impl_->hdr; }
std::optional<TargetId> Presenter::target() const {
  if (!impl_->swapchain || !impl_->current) return std::nullopt;
  return impl_->current->target;
}
const Presenter::Stats& Presenter::stats() const { return impl_->stats; }

namespace detail {

void PresenterAccess::injectOutOfDate(Presenter& presenter, std::uint32_t n) { presenter.impl_->injectedOutOfDate += n; }
void PresenterAccess::injectSuboptimal(Presenter& presenter, std::uint32_t n) { presenter.impl_->injectedSuboptimal += n; }

void PresenterAccess::injectPresentOutOfDate(Presenter& presenter, std::uint32_t n) {
  presenter.impl_->injectedPresentOutOfDate += n;
}

void PresenterAccess::injectSubmitFailure(Presenter& presenter, std::uint32_t n) {
  presenter.impl_->injectedSubmitFailures += n;
}

void PresenterAccess::injectAcquireSurfaceLost(Presenter& presenter, std::uint32_t n) {
  presenter.impl_->injectedAcquireSurfaceLost += n;
}

void PresenterAccess::injectAcquireTimeout(Presenter& presenter, std::uint32_t n) {
  presenter.impl_->injectedAcquireTimeouts += n;
}

std::uint64_t PresenterAccess::lastAcquireTimeout(const Presenter& presenter) {
  return presenter.impl_->lastAcquireTimeout;
}

void PresenterAccess::injectPresentSurfaceLost(Presenter& presenter, std::uint32_t n) {
  presenter.impl_->injectedPresentSurfaceLost += n;
}

void PresenterAccess::injectFormatsSurfaceLost(Presenter& presenter, std::uint32_t n) {
  presenter.impl_->injectedFormatsSurfaceLost += n;
}

void PresenterAccess::setFormatFilter(Presenter& presenter, std::function<bool(const VkSurfaceFormatKHR&)> keep) {
  presenter.impl_->formatFilter = std::move(keep);
}

}  // namespace detail

}  // namespace wb::vulkan
