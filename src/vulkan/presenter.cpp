// wb::vulkan::Presenter: a swapchain per window on a host surface, presenting the windows of a
// Renderer's frames (decisions "Standalone presentation", "Device loss", "Android lifecycle").
//
// Target ownership: a target the Presenter declares with one of its render passes (devices
// without dynamic rendering) lives as long as that render pass. When the Presenter destroys its
// render passes (releaseDevice, destruction) it retires those targets on the renderer, so neither
// draw nor Renderer::recreate ever uses a destroyed render pass; Presenter::recreate makes new
// passes and rebuilds its targets under the same ids. Its destruction retires every target it
// declared, dynamic-rendering ones too (releaseDevice leaves those to Renderer::recreate, which
// rebuilds them for Presenter::recreate). A target belongs to a format, not to a window: windows of
// one format share it, and it stays when the last of them is removed.
//
// Several windows: the renderer reuses a slot only once its GPU work has completed, so a frame is
// one command buffer, one submit and one fence whatever the number of windows. An acquire semaphore
// (per window and slot) that an acquire signals is waited by the submit of the same present, or
// replaced when no submit reached the queue: nothing between two presents holds an acquired image
// or a pending semaphore, so a window may be removed or its surface lost there. A scene's callback
// may do that in the middle of a present too: `record` runs after the acquires, but no command yet
// uses a swapchain image, so the window just leaves the frame (leaveFrame).

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "presenter_window.hpp"
#include "renderer_detail.hpp"
#include "scene.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/world_screen.hpp"

namespace wb::vulkan {

using detail::FormatTarget;
using detail::PresentedWindow;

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

bool contains(const Frame& frame, WindowId window) {
  const std::span<const WindowId> in = frame.windows();
  return std::ranges::find(in, window) != in.end();
}

// Whether the queue family presents to `surface`.
bool canPresent(const detail::InstanceFns& ifn, VkPhysicalDevice device, std::uint32_t queueFamily,
                VkSurfaceKHR surface) {
  VkBool32 presents = VK_FALSE;
  return ifn.vkGetPhysicalDeviceSurfaceSupportKHR(device, queueFamily, surface, &presents) == VK_SUCCESS && presents;
}

}  // namespace

struct Presenter::Impl {
  // A frame-in-flight slot: its command buffer is reused once its fence has signalled.
  struct Slot {
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    bool submitted = false;  // the fence belongs to a submission (never waited before the first)
  };
  // The windows that got an image this frame, as arrays for the submit and the present; reused, so
  // a steady frame allocates nothing (addWindow reserves).
  struct Batch {
    std::vector<PresentedWindow*> windows;
    std::vector<VkSemaphore> acquireSemaphores;
    std::vector<VkPipelineStageFlags> waitStages;
    std::vector<VkSemaphore> presentSemaphores;
    std::vector<VkSwapchainKHR> swapchains;
    std::vector<std::uint32_t> images;
    std::vector<VkResult> results;
    void reserve(std::size_t n);
    void clear();
    void add(PresentedWindow& w, std::uint32_t slotIndex);
    std::uint32_t size() const { return static_cast<std::uint32_t>(windows.size()); }
  };
  enum class Refresh : std::uint8_t { Ready, ZeroExtent, Failed, DeviceLost, SurfaceLost };
  // What reached the queue: the frame with its present semaphores, its work without them (nothing
  // can be presented), or nothing.
  enum class Sent : std::uint8_t { Frame, WorkOnly, Nothing, DeviceLost };

  Impl(Renderer& r, detail::RendererState& s) : renderer(r), rs(s), ifn(s.ifn), scenes(r) {}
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

  // In the order added. The render thread alone changes the list, under the mutex, and reads it
  // without; resize, from any thread, finds its window under the mutex.
  std::vector<std::unique_ptr<PresentedWindow>> windows;
  std::mutex windowsMutex;
  std::vector<PresentedWindow*> showing;  // present: the windows this frame acquires for
  Batch batch;
  std::vector<FormatTarget> targets;
  detail::SceneHost scenes;
  // Query results, reused so a recreation does not allocate once they have grown.
  std::vector<VkSurfaceFormatKHR> surfaceFormats;
  std::vector<VkPresentModeKHR> presentModes;

  std::atomic<bool> paused{false};
  bool lost = false;
  bool waitForOnly = true;  // the only window to show is waited for in every frame (neverWaitAgain)
  std::uint32_t injectedSubmitFailures = 0;  // PresenterAccess
  Stats stats{};

  // Takes the device's handles, functions and allocator (from the renderer's create info).
  void adopt(Device& device);
  bool createSlots(std::uint32_t count, std::string& error);
  // A clear-store-present render pass for `f` (devices without dynamic rendering), or null.
  VkRenderPass createRenderPass(VkFormat f);
  // The window, or null.
  PresentedWindow* find(WindowId id) const;
  // The same, for nullopt the window given at create (PresenterAccess).
  PresentedWindow* findOrMain(std::optional<WindowId> id) const { return find(id.value_or(info.window)); }
  // Adds a window, with nothing made for it yet.
  PresentedWindow& add(const PresenterWindow& given);
  // Adds a window, with its semaphores and swapchain; Ready and ZeroExtent keep it, otherwise
  // `error` says why not.
  Refresh open(const PresenterWindow& given, std::string& error);
  // Removes a window, once its frames are done, with everything made for it.
  void close(PresentedWindow& w);
  bool createAcquireSemaphores(PresentedWindow& w, std::string& error);
  // The window's surface or swapchain changed, between presents or in a scene's callback: the
  // present in progress, if there is one, goes on without the window.
  void leaveFrame(PresentedWindow& w);
  // For an acquire semaphore of the slot that was signalled, or will be, and that no submit waits:
  // the queue must be idle. A failure is the device's.
  void replaceAcquireSemaphore(PresentedWindow& w, std::uint32_t slotIndex);
  // Destroys everything made for the window, without waiting.
  void destroyWindowObjects(PresentedWindow& w);
  // releaseDevice, without telling the scenes.
  void release();
  // Destroys everything it made on the device, without waiting; keeps the targets' formats and ids.
  void destroyObjects();
  // Retires the renderer targets declared with its render passes (before those are destroyed),
  // or with `all` every target it declared (its destruction: nothing draws them again, and
  // Renderer::recreate must not rebuild them).
  void retireTargets(bool all = false);
  // The swapchain and what belongs to it, after waiting for the queue.
  void dropSwapchain(PresentedWindow& w);
  // Reports loss: present returns DeviceLost from now on, and the renderer is lost.
  Status deviceLost();
  // VK_ERROR_SURFACE_LOST_KHR: as surfaceLost() (the swapchain goes, the surface is forgotten, so
  // present skips until setSurface); returns SurfaceLost.
  Status surfaceGone(PresentedWindow& w);
  // Waits for the queue (and so for every frame and present that used the swapchain's objects).
  void idle();
  void destroySwapchainObjects(PresentedWindow& w);
  // The surface format a new swapchain gets in `chosen` (not yet committed to format, colorSpace
  // and hdr): Ready, SurfaceLost (VK_ERROR_SURFACE_LOST_KHR from the query) or Failed.
  Refresh chooseFormat(PresentedWindow& w, VkSurfaceFormatKHR& chosen, std::string& error);
  VkPresentModeKHR choosePresentMode(PresentedWindow& w);
  const FormatTarget* targetFor(VkFormat f, bool hdrFormat, std::string& error);
  // vkQueueSubmit, or an injected VK_ERROR_OUT_OF_HOST_MEMORY.
  VkResult submit(const VkSubmitInfo& si, VkFence fence);
  // Recreates the swapchain when out of date, or when checkShape and its size or rotation changed.
  Refresh refresh(PresentedWindow& w, std::string& error);
  Refresh createSwapchain(PresentedWindow& w, const VkSurfaceCapabilitiesKHR& caps,
                          const detail::SwapchainShape& shape, std::string& error);
  // The window's acquire, into its acquireResult and image, or an injected result.
  void acquire(PresentedWindow& w, std::uint32_t slotIndex, std::uint64_t timeout);
  // Draws the window into its acquired image.
  void recordPass(PresentedWindow& w, VkCommandBuffer cmd, const Frame& frame, std::uint32_t slotIndex);
  // Ends and submits the slot's command buffer for the windows in `batch` (none: a frame without an
  // image still has its texture work), then moves to the next slot.
  Sent submitFrame(std::uint32_t slotIndex);
  // Presents the images in `batch` and settles their windows' statuses; false when the device is lost.
  bool presentImages();
  // Settles the status of a window that got no image, once the frame's work was submitted or could
  // not be; false when the device is lost.
  bool settleWithoutImage(PresentedWindow& w, bool submitted);
  // What present returns for the windows' statuses.
  Status frameStatus() const;
  // deviceLost() during a present: every window's status says so.
  Status frameLost();
  // present, within the scenes' FrameScope.
  Status presentFrame(Frame& frame);
};

Presenter::Impl::~Impl() {
  if (!released) {
    if (device) idle();
    scenes.clear();  // while the device exists: the callbacks may hold objects on it
    retireTargets(true);
    destroyObjects();
  } else {
    scenes.clear();
    retireTargets(true);  // the render-pass ones already are
  }
  if (attached) {
    rs.presenterAttached = false;
    rs.scenes = nullptr;
  }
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

void Presenter::Impl::Batch::reserve(std::size_t n) {
  windows.reserve(n);
  acquireSemaphores.reserve(n);
  waitStages.reserve(n);
  presentSemaphores.reserve(n);
  swapchains.reserve(n);
  images.reserve(n);
  results.reserve(n);
}

void Presenter::Impl::Batch::clear() {
  windows.clear();
  acquireSemaphores.clear();
  waitStages.clear();
  presentSemaphores.clear();
  swapchains.clear();
  images.clear();
  results.clear();
}

void Presenter::Impl::Batch::add(PresentedWindow& w, std::uint32_t slotIndex) {
  windows.push_back(&w);
  acquireSemaphores.push_back(w.acquireSemaphores[slotIndex]);
  waitStages.push_back(VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
  presentSemaphores.push_back(w.presentSemaphores[w.image]);
  swapchains.push_back(w.swapchain);
  images.push_back(w.image);
  results.push_back(VK_RESULT_MAX_ENUM);
}

PresentedWindow* Presenter::Impl::find(WindowId id) const {
  for (const auto& w : windows)
    if (w->id == id) return w.get();
  return nullptr;
}

PresentedWindow& Presenter::Impl::add(const PresenterWindow& given) {
  auto made = std::make_unique<PresentedWindow>();
  PresentedWindow& w = *made;
  w.id = given.window;
  w.surface = given.surface;
  w.requested.store(pack(given.extent), std::memory_order_relaxed);
  w.images.reserve(8);
  w.views.reserve(8);
  w.presentSemaphores.reserve(8);
  w.framebuffers.reserve(8);
  showing.reserve(windows.size() + 1);
  batch.reserve(windows.size() + 1);
  {
    const std::lock_guard lock(windowsMutex);
    windows.push_back(std::move(made));
  }
  return w;
}

Presenter::Impl::Refresh Presenter::Impl::open(const PresenterWindow& given, std::string& error) {
  PresentedWindow& w = add(given);
  const Refresh r = createAcquireSemaphores(w, error) ? refresh(w, error) : Refresh::Failed;
  if (r == Refresh::Ready || r == Refresh::ZeroExtent) return r;
  if (r == Refresh::DeviceLost) error = "wb::vulkan: the device was lost creating the swapchain";
  if (r == Refresh::SurfaceLost) error = "wb::vulkan: the surface was lost creating the swapchain";
  close(w);
  return r;
}

void Presenter::Impl::close(PresentedWindow& w) {
  std::erase(showing, &w);
  if (!released) {
    idle();
    destroyWindowObjects(w);
  }
  const std::lock_guard lock(windowsMutex);
  std::erase_if(windows, [&w](const auto& other) { return other.get() == &w; });
}

bool Presenter::Impl::createAcquireSemaphores(PresentedWindow& w, std::string& error) {
  VkSemaphoreCreateInfo si{};
  si.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
  w.acquireSemaphores.assign(slots.size(), VK_NULL_HANDLE);
  for (VkSemaphore& semaphore : w.acquireSemaphores) {
    if (dfn.vkCreateSemaphore(device, &si, allocator, &semaphore) == VK_SUCCESS) continue;
    semaphore = VK_NULL_HANDLE;
    error = "wb::vulkan: creating the presenter's acquire semaphores failed";
    return false;
  }
  return true;
}

void Presenter::Impl::replaceAcquireSemaphore(PresentedWindow& w, std::uint32_t slotIndex) {
  VkSemaphoreCreateInfo si{};
  si.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
  VkSemaphore& semaphore = w.acquireSemaphores[slotIndex];
  dfn.vkDestroySemaphore(device, semaphore, allocator);
  if (dfn.vkCreateSemaphore(device, &si, allocator, &semaphore) == VK_SUCCESS) return;
  semaphore = VK_NULL_HANDLE;
  deviceLost();  // the slot is unusable; recovery is the device-loss path
}

void Presenter::Impl::leaveFrame(PresentedWindow& w) {
  if (std::erase(showing, &w) == 0 || !w.acquired()) return;
  idle();
  replaceAcquireSemaphore(w, nextSlot);
}

void Presenter::Impl::destroyWindowObjects(PresentedWindow& w) {
  destroySwapchainObjects(w);
  if (w.swapchain) dfn.vkDestroySwapchainKHR(device, w.swapchain, allocator);
  w.swapchain = VK_NULL_HANDLE;
  w.current = nullptr;
  w.outOfDate = true;
  for (VkSemaphore s : w.acquireSemaphores)
    if (s) dfn.vkDestroySemaphore(device, s, allocator);
  w.acquireSemaphores.clear();
}

void Presenter::Impl::destroyObjects() {
  if (device) {
    for (const auto& w : windows) destroyWindowObjects(*w);
    for (Slot& s : slots) {
      if (s.fence) dfn.vkDestroyFence(device, s.fence, allocator);
      if (s.pool) dfn.vkDestroyCommandPool(device, s.pool, allocator);
    }
    for (FormatTarget& t : targets)
      if (t.renderPass) dfn.vkDestroyRenderPass(device, t.renderPass, allocator);
  }
  for (FormatTarget& t : targets) t.renderPass = VK_NULL_HANDLE;
  slots.clear();
  nextSlot = 0;
}

void Presenter::Impl::retireTargets(bool all) {
  for (const FormatTarget& t : targets)
    if (all || t.renderPass) rs.retireTarget(t.target);
}

void Presenter::Impl::dropSwapchain(PresentedWindow& w) {
  idle();
  destroySwapchainObjects(w);
  if (w.swapchain) dfn.vkDestroySwapchainKHR(device, w.swapchain, allocator);
  w.swapchain = VK_NULL_HANDLE;
  w.current = nullptr;
  w.outOfDate = true;
}

Presenter::Status Presenter::Impl::surfaceGone(PresentedWindow& w) {
  dropSwapchain(w);
  w.surface = VK_NULL_HANDLE;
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
    if (dfn.vkCreateCommandPool(device, &pi, allocator, &s.pool) != VK_SUCCESS) {
      s.pool = VK_NULL_HANDLE;
    } else {
      ai.commandPool = s.pool;
      if (dfn.vkAllocateCommandBuffers(device, &ai, &s.cmd) == VK_SUCCESS &&
          dfn.vkCreateFence(device, &fi, allocator, &s.fence) == VK_SUCCESS)
        continue;
    }
    error = "wb::vulkan: creating the presenter's command buffers and fences failed";
    return false;
  }
  return true;
}

void Presenter::Impl::idle() {
  if (queue) dfn.vkQueueWaitIdle(queue);
  // The queue is idle: every submitted fence has signalled.
}

void Presenter::Impl::destroySwapchainObjects(PresentedWindow& w) {
  for (VkFramebuffer fb : w.framebuffers) dfn.vkDestroyFramebuffer(device, fb, allocator);
  w.framebuffers.clear();
  for (VkImageView v : w.views) dfn.vkDestroyImageView(device, v, allocator);
  w.views.clear();
  for (VkSemaphore s : w.presentSemaphores) dfn.vkDestroySemaphore(device, s, allocator);
  w.presentSemaphores.clear();
  w.images.clear();
}

Presenter::Impl::Refresh Presenter::Impl::chooseFormat(PresentedWindow& w, VkSurfaceFormatKHR& chosen,
                                                       std::string& error) {
  std::uint32_t count = 0;
  VkResult r = VK_ERROR_SURFACE_LOST_KHR;
  if (w.injectedFormatsSurfaceLost > 0) --w.injectedFormatsSurfaceLost;
  else r = ifn.vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, w.surface, &count, nullptr);
  if (r == VK_SUCCESS) {
    surfaceFormats.resize(count);
    if (count)
      r = ifn.vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, w.surface, &count, surfaceFormats.data());
  }
  // As the capabilities query: the surface went away (Android), not a failure.
  if (r == VK_ERROR_SURFACE_LOST_KHR) return Refresh::SurfaceLost;
  if (r < VK_SUCCESS) {
    error = "wb::vulkan: vkGetPhysicalDeviceSurfaceFormatsKHR failed (VkResult " + std::to_string(r) + ")";
    return Refresh::Failed;
  }
  surfaceFormats.resize(count);
  if (w.formatFilter) std::erase_if(surfaceFormats, [&w](const VkSurfaceFormatKHR& sf) { return !w.formatFilter(sf); });
  const std::optional<VkSurfaceFormatKHR> found = detail::chooseSurfaceFormat(surfaceFormats, info.hdr);
  if (!found) {
    error = "wb::vulkan: the surface offers neither B8G8R8A8_UNORM nor R8G8B8A8_UNORM in SRGB_NONLINEAR";
    return Refresh::Failed;
  }
  chosen = *found;
  return Refresh::Ready;
}

VkPresentModeKHR Presenter::Impl::choosePresentMode(PresentedWindow& w) {
  if (info.vsync || w.onlyFifo) return VK_PRESENT_MODE_FIFO_KHR;  // always supported
  std::uint32_t count = 0;
  if (ifn.vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice, w.surface, &count, nullptr) != VK_SUCCESS)
    return VK_PRESENT_MODE_FIFO_KHR;
  presentModes.resize(count);
  if (count && ifn.vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice, w.surface, &count,
                                                             presentModes.data()) < VK_SUCCESS)
    return VK_PRESENT_MODE_FIFO_KHR;
  presentModes.resize(count);
  for (VkPresentModeKHR want : {VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR})
    if (std::ranges::find(presentModes, want) != presentModes.end()) return want;
  return VK_PRESENT_MODE_FIFO_KHR;
}

const FormatTarget* Presenter::Impl::targetFor(VkFormat f, bool hdrFormat, std::string& error) {
  for (const FormatTarget& t : targets)
    if (t.format == f) return &t;
  if (targets.size() == targets.capacity()) {
    // The windows' `current` points into the vector; a format change is rare, so this never happens in practice.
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

Presenter::Impl::Refresh Presenter::Impl::refresh(PresentedWindow& w, std::string& error) {
  if (!w.outOfDate && !w.checkShape) return Refresh::Ready;
  VkSurfaceCapabilitiesKHR caps{};
  const VkResult r = ifn.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice, w.surface, &caps);
  if (r == VK_ERROR_DEVICE_LOST) return Refresh::DeviceLost;
  if (r == VK_ERROR_SURFACE_LOST_KHR) return Refresh::SurfaceLost;
  if (r != VK_SUCCESS) {
    error = "wb::vulkan: vkGetPhysicalDeviceSurfaceCapabilitiesKHR failed (VkResult " + std::to_string(r) + ")";
    return Refresh::Failed;
  }
  if (w.changeCapabilities) w.changeCapabilities(caps);
  const detail::SwapchainShape next =
      detail::swapchainShape(caps, unpack(w.requested.load(std::memory_order_relaxed)), info.preRotate);
  if (zeroExtent(next.extent)) return Refresh::ZeroExtent;
  // A turn that keeps the size counts when it is drawn. One that is not does not: the compositor makes
  // it, or, on a surface without IDENTITY, nobody does.
  if (!w.outOfDate && w.swapchain && sameExtent(next.extent, w.shape.extent) && next.drawn == w.shape.drawn) {
    w.checkShape = false;  // SUBOPTIMAL for a swapchain that would come out the same: keep it
    return Refresh::Ready;
  }
  return createSwapchain(w, caps, next, error);
}

Presenter::Impl::Refresh Presenter::Impl::createSwapchain(PresentedWindow& w, const VkSurfaceCapabilitiesKHR& caps,
                                                          const detail::SwapchainShape& shape, std::string& error) {
  // The old swapchain's images, views and semaphores may still be in use by earlier frames and
  // presents.
  idle();
  VkSurfaceFormatKHR chosen{};
  if (const Refresh formats = chooseFormat(w, chosen, error); formats != Refresh::Ready) return formats;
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

  VkSwapchainCreateInfoKHR ci{};
  ci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
  ci.surface = w.surface;
  ci.minImageCount = imageCount;
  ci.imageFormat = chosen.format;
  ci.imageColorSpace = chosen.colorSpace;
  ci.imageExtent = shape.extent;
  ci.imageArrayLayers = 1;
  ci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
  ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
  ci.preTransform = shape.transform;
  if (w.changeCapabilities) {
    w.swapchainRequest = {ci.imageExtent, ci.preTransform};
    ci.preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    ci.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  }
  ci.compositeAlpha = alpha;
  ci.presentMode = choosePresentMode(w);
  ci.clipped = VK_TRUE;
  ci.oldSwapchain = w.swapchain;
  VkSwapchainKHR created = VK_NULL_HANDLE;
  const VkResult r = dfn.vkCreateSwapchainKHR(device, &ci, allocator, &created);
  // The old swapchain is retired whether or not creation succeeded.
  destroySwapchainObjects(w);
  if (w.swapchain) dfn.vkDestroySwapchainKHR(device, w.swapchain, allocator);
  w.swapchain = VK_NULL_HANDLE;
  w.current = nullptr;
  w.outOfDate = true;  // until the new one is complete: a failure below is tried again by the next present
  if (r == VK_ERROR_DEVICE_LOST) return Refresh::DeviceLost;
  if (r == VK_ERROR_SURFACE_LOST_KHR) return Refresh::SurfaceLost;
  if (r != VK_SUCCESS) {
    error = "wb::vulkan: vkCreateSwapchainKHR failed (VkResult " + std::to_string(r) + ")";
    return Refresh::Failed;
  }
  w.swapchain = created;
  w.stuck = false;  // that was the old one's
  w.shape = shape;
  w.format = chosen.format;
  w.colorSpace = chosen.colorSpace;
  w.presentMode = ci.presentMode;
  w.hdr = chosenHdr;
  ++stats.swapchainsCreated;

  std::uint32_t count = 0;
  VkResult listed = VK_ERROR_OUT_OF_HOST_MEMORY;
  if (w.injectedImagesFailure > 0) --w.injectedImagesFailure;
  else listed = dfn.vkGetSwapchainImagesKHR(device, w.swapchain, &count, nullptr);
  if (listed == VK_SUCCESS) {
    w.images.resize(count);
    listed = dfn.vkGetSwapchainImagesKHR(device, w.swapchain, &count, w.images.data());
  }
  if (listed < VK_SUCCESS) {
    error = "wb::vulkan: vkGetSwapchainImagesKHR failed";
    return Refresh::Failed;
  }
  w.images.resize(count);
  for (VkImage image : w.images) {
    VkImageViewCreateInfo vi{};
    vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    vi.image = image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = w.format;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkImageView view = VK_NULL_HANDLE;
    VkSemaphoreCreateInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    VkSemaphore semaphore = VK_NULL_HANDLE;
    bool ok = dfn.vkCreateImageView(device, &vi, allocator, &view) == VK_SUCCESS;
    if (ok) w.views.push_back(view);
    ok = ok && dfn.vkCreateSemaphore(device, &si, allocator, &semaphore) == VK_SUCCESS;
    if (ok) w.presentSemaphores.push_back(semaphore);
    if (ok && target->renderPass) {
      VkFramebufferCreateInfo fi{};
      fi.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
      fi.renderPass = target->renderPass;
      fi.attachmentCount = 1;
      fi.pAttachments = &view;
      fi.width = shape.extent.width;
      fi.height = shape.extent.height;
      fi.layers = 1;
      VkFramebuffer fb = VK_NULL_HANDLE;
      ok = dfn.vkCreateFramebuffer(device, &fi, allocator, &fb) == VK_SUCCESS;
      if (ok) w.framebuffers.push_back(fb);
    }
    if (!ok) {
      error = "wb::vulkan: creating the swapchain's image views, semaphores or framebuffers failed";
      destroySwapchainObjects(w);
      dfn.vkDestroySwapchainKHR(device, w.swapchain, allocator);
      w.swapchain = VK_NULL_HANDLE;
      return Refresh::Failed;
    }
  }
  w.current = target;
  w.outOfDate = false;
  w.checkShape = false;
  return Refresh::Ready;
}

VkResult Presenter::Impl::submit(const VkSubmitInfo& si, VkFence fence) {
  if (injectedSubmitFailures > 0) {
    --injectedSubmitFailures;
    return VK_ERROR_OUT_OF_HOST_MEMORY;
  }
  return dfn.vkQueueSubmit(queue, 1, &si, fence);
}

void Presenter::Impl::acquire(PresentedWindow& w, std::uint32_t slotIndex, std::uint64_t timeout) {
  w.lastAcquireTimeout = timeout;
  if (w.injectedOutOfDate > 0) {
    --w.injectedOutOfDate;
    w.acquireResult = VK_ERROR_OUT_OF_DATE_KHR;
  } else if (w.injectedAcquireSurfaceLost > 0) {
    --w.injectedAcquireSurfaceLost;
    w.acquireResult = VK_ERROR_SURFACE_LOST_KHR;
  } else if (w.injectedAcquireTimeouts > 0) {
    --w.injectedAcquireTimeouts;
    w.acquireResult = VK_TIMEOUT;
  } else {
    w.acquireResult = dfn.vkAcquireNextImageKHR(device, w.swapchain, timeout, w.acquireSemaphores[slotIndex],
                                                VK_NULL_HANDLE, &w.image);
  }
}

void Presenter::Impl::recordPass(PresentedWindow& w, VkCommandBuffer cmd, const Frame& frame,
                                 std::uint32_t slotIndex) {
  VkClearValue clear{};
  clear.color = info.clearColor;
  if (scenes.covers(w.id)) clear.color = {{0, 0, 0, 1}};
  const VkRect2D area{{0, 0}, w.shape.extent};
  if (dynamicRendering) {
    VkImageMemoryBarrier toAttachment{};
    toAttachment.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    toAttachment.srcAccessMask = 0;
    toAttachment.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    toAttachment.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    toAttachment.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    toAttachment.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toAttachment.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toAttachment.image = w.images[w.image];
    toAttachment.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    // After the acquire semaphore's wait, which is at COLOR_ATTACHMENT_OUTPUT.
    dfn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                             VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0, nullptr, 1,
                             &toAttachment);
    VkRenderingAttachmentInfo attachment{};
    attachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    attachment.imageView = w.views[w.image];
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
    bi.renderPass = w.current->renderPass;
    bi.framebuffer = w.framebuffers[w.image];
    bi.renderArea = area;
    bi.clearValueCount = 1;
    bi.pClearValues = &clear;
    dfn.vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
  }
  bool drewScene = true;
  if (const std::optional<detail::UnderImage> under = scenes.sceneImage(w.id))
    drewScene = detail::RendererAccess::impl(renderer).drawUnder(
        *under, cmd, rs.targets[static_cast<std::size_t>(w.current->target)], w.shape.extent, w.shape.drawn, slotIndex);
  w.drawn = drewScene && renderer.draw(frame, w.id, cmd, {w.current->target, w.shape.extent, slotIndex, w.shape.drawn});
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
    toPresent.image = w.images[w.image];
    toPresent.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    // The present waits on the submit's semaphore, which covers every earlier command.
    dfn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &toPresent);
  } else {
    dfn.vkCmdEndRenderPass(cmd);
  }
  if (w.onDrawn) w.onDrawn(cmd, w.images[w.image]);
}

Presenter::Impl::Sent Presenter::Impl::submitFrame(std::uint32_t slotIndex) {
  Slot& slot = slots[slotIndex];
  dfn.vkEndCommandBuffer(slot.cmd);
  dfn.vkResetFences(device, 1, &slot.fence);
  slot.submitted = false;  // the fence is unsignalled: never waited until a submit succeeds
  VkSubmitInfo si{};
  si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
  si.waitSemaphoreCount = batch.size();
  si.pWaitSemaphores = batch.acquireSemaphores.data();
  si.pWaitDstStageMask = batch.waitStages.data();
  si.commandBufferCount = 1;
  si.pCommandBuffers = &slot.cmd;
  si.signalSemaphoreCount = batch.size();
  si.pSignalSemaphores = batch.presentSemaphores.data();
  VkResult r = submit(si, slot.fence);
  Sent sent = Sent::Frame;
  if (r != VK_SUCCESS && r != VK_ERROR_DEVICE_LOST && batch.size() > 0) {
    // The images are acquired and their acquire semaphores have a pending signal. Submit the frame
    // again without the present semaphores: that consumes the acquire semaphores and still runs the
    // texture work; the never-presented images are released by recreating the swapchains.
    si.signalSemaphoreCount = 0;
    si.pSignalSemaphores = nullptr;
    r = submit(si, slot.fence);
    sent = Sent::WorkOnly;
  }
  if (r == VK_ERROR_DEVICE_LOST) return Sent::DeviceLost;
  if (r == VK_SUCCESS) {
    slot.submitted = true;
    nextSlot = (nextSlot + 1) % static_cast<std::uint32_t>(slots.size());
    return sent;
  }
  // The slot is used again without a fence wait: the earlier frames must be done with what its
  // reset releases. The renderer applies the prepared texture work again next frame.
  idle();
  rs.unapplySlot(slotIndex);
  // Nothing waits on the acquire semaphores: replace them, now that the queue is idle.
  for (PresentedWindow* w : batch.windows) replaceAcquireSemaphore(*w, slotIndex);
  return Sent::Nothing;
}

bool Presenter::Impl::presentImages() {
  VkPresentInfoKHR pi{};
  pi.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
  pi.waitSemaphoreCount = batch.size();
  pi.pWaitSemaphores = batch.presentSemaphores.data();
  pi.swapchainCount = batch.size();
  pi.pSwapchains = batch.swapchains.data();
  pi.pImageIndices = batch.images.data();
  pi.pResults = batch.results.data();
  const VkResult overall = dfn.vkQueuePresentKHR(queue, &pi);
  // Before any window is settled: a lost device is lost for all of them.
  if (overall == VK_ERROR_DEVICE_LOST || std::ranges::find(batch.results, VK_ERROR_DEVICE_LOST) != batch.results.end())
    return false;
  for (std::size_t i = 0; i < batch.windows.size(); ++i) {
    PresentedWindow& w = *batch.windows[i];
    // A call that failed as a whole (out of memory) may leave the window's own result unwritten.
    VkResult presented = batch.results[i] == VK_RESULT_MAX_ENUM ? overall : batch.results[i];
    if (presented == VK_SUCCESS && w.injectedPresentOutOfDate > 0) {
      --w.injectedPresentOutOfDate;
      presented = VK_ERROR_OUT_OF_DATE_KHR;
    } else if (presented == VK_SUCCESS && w.injectedPresentSurfaceLost > 0) {
      --w.injectedPresentSurfaceLost;
      presented = VK_ERROR_SURFACE_LOST_KHR;
    } else if (presented == VK_SUCCESS && w.injectedPresentOutOfMemory > 0) {
      --w.injectedPresentOutOfMemory;
      presented = VK_ERROR_OUT_OF_HOST_MEMORY;
    } else if (presented == VK_SUCCESS && w.injectedSuboptimal > 0) {
      --w.injectedSuboptimal;
      presented = VK_SUBOPTIMAL_KHR;
    }
    if (presented == VK_ERROR_SURFACE_LOST_KHR) {
      w.status = surfaceGone(w);  // the frame's work was submitted
    } else if (presented == VK_ERROR_OUT_OF_DATE_KHR) {
      w.outOfDate = true;  // recreated before the next frame
      w.status = Status::OutOfDate;
    } else if (presented != VK_SUCCESS && presented != VK_SUBOPTIMAL_KHR) {
      w.outOfDate = true;  // the image was not taken back: it goes with its swapchain
      w.status = Status::Failed;
    } else {
      // Recreated before the next frame only if its shape changed (never a storm while rotated).
      if (presented == VK_SUBOPTIMAL_KHR || w.acquireResult == VK_SUBOPTIMAL_KHR) w.checkShape = true;
      ++stats.framesPresented;
      w.status = w.drawn ? Status::Presented : Status::Failed;
    }
  }
  return true;
}

bool Presenter::Impl::settleWithoutImage(PresentedWindow& w, bool submitted) {
  if (w.acquireResult == VK_ERROR_SURFACE_LOST_KHR) {
    // The surface went away (Android destroys it before the app sees the pause).
    w.status = surfaceGone(w);
  } else if (!submitted) {
    w.status = Status::Failed;
  } else if (w.timedOut()) {
    w.status = Status::Skipped;
  } else if (w.acquireResult != VK_ERROR_OUT_OF_DATE_KHR) {
    w.status = Status::Failed;
  } else {
    std::string error;
    switch (refresh(w, error)) {
      case Refresh::DeviceLost: return false;
      case Refresh::SurfaceLost: w.status = surfaceGone(w); break;
      default: w.status = Status::OutOfDate; break;  // a failed or zero-extent recreation retries next frame
    }
  }
  return true;
}

Presenter::Status Presenter::Impl::frameStatus() const {
  const auto any = [this](Status s) {
    return std::ranges::any_of(windows, [s](const auto& w) { return w->status == s; });
  };
  if (any(Status::Failed)) return Status::Failed;
  if (any(Status::Presented)) return Status::Presented;
  if (const PresentedWindow* w = find(info.window)) return w->status;
  return windows.empty() ? Status::Skipped : windows.front()->status;
}

Presenter::Status Presenter::Impl::frameLost() {
  for (const auto& w : windows) w->status = Status::DeviceLost;
  return deviceLost();
}

Presenter::Status Presenter::Impl::presentFrame(Frame& frame) {
  if (lost || dev->lost()) return frameLost();
  for (const auto& w : windows) {
    w->status = Status::Skipped;
    w->acquireResult = VK_NOT_READY;
  }
  if (paused.load(std::memory_order_relaxed) || frame.empty()) return Status::Skipped;

  std::string error;  // only filled on failures, which may allocate
  showing.clear();
  // A window is left out when the frame does not have it, but for the only one, which is presented
  // cleared (Failed); and a frame from another renderer is for prepare to refuse, whatever it has.
  const bool leaveOut = windows.size() > 1 && detail::RendererAccess::owns(renderer, frame);
  for (const auto& w : windows) {
    if (!w->surface || (leaveOut && !contains(frame, w->id))) continue;
    if (w->resized.exchange(false, std::memory_order_acquire)) w->checkShape = true;
    switch (refresh(*w, error)) {
      case Refresh::Ready:
        if (w->swapchain && w->current) showing.push_back(w.get());
        break;
      case Refresh::ZeroExtent: break;
      case Refresh::Failed: w->status = Status::Failed; break;
      case Refresh::DeviceLost: return frameLost();
      case Refresh::SurfaceLost: w->status = surfaceGone(*w); break;
    }
  }
  if (showing.empty()) return frameStatus();
  const auto failed = [this] {
    for (PresentedWindow* w : showing) w->status = Status::Failed;
    return Status::Failed;
  };

  const std::uint32_t slotIndex = nextSlot;
  Slot& slot = slots[slotIndex];
  if (slot.submitted) {
    // The renderer's slot promise: this slot's previous frame has completed.
    ++stats.fenceWaits;
    const VkResult r = dfn.vkWaitForFences(device, 1, &slot.fence, VK_TRUE, UINT64_MAX);
    if (r == VK_ERROR_DEVICE_LOST) return frameLost();
    if (r != VK_SUCCESS) return failed();
  }
  // Before the callbacks and the acquires: a frame from another renderer is refused without
  // touching a swapchain.
  auto& preparing = detail::RendererAccess::impl(renderer);
  const detail::FrameData* data = preparing.preparable(frame);
  if (!data) return failed();
  scenes.beginFrame(*data, [this](WindowId id) {
    return std::ranges::any_of(showing, [id](const PresentedWindow* w) { return w->id == id; });
  });
  scenes.prepare();
  if (lost) return frameLost();
  if (showing.empty()) return frameStatus();  // the callbacks closed them all

  if (dfn.vkResetCommandPool(device, slot.pool, 0) != VK_SUCCESS) return failed();
  VkCommandBufferBeginInfo bi{};
  bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
  bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if (dfn.vkBeginCommandBuffer(slot.cmd, &bi) != VK_SUCCESS) return failed();

  // No image in time: some Android drivers block in dequeueBuffer for good when the surface goes at
  // the wrong moment, and an unbounded wait would stop the app's event pump with it. The time is
  // spent once a frame: while one window waited, any image the others are due has come back. And
  // once a window: one that never gets an image (covered, say) must not slow the others down frame
  // after frame, so it is only asked, without a wait, until it has one again.
  bool waited = false;
  for (PresentedWindow* w : showing) {
    const bool wait = !waited && (!w->stuck || (waitForOnly && showing.size() == 1));
    acquire(*w, slotIndex, wait ? kAcquireTimeoutNs : 0);
    if (w->acquireResult == VK_ERROR_DEVICE_LOST) return frameLost();
    if (w->timedOut()) {
      w->stuck = true;
      waited = waited || wait;
    }
    if (w->acquireResult == VK_ERROR_OUT_OF_DATE_KHR) w->outOfDate = true;  // even if the submit fails
    if (w->acquired()) w->stuck = false;
  }

  // Without any image the texture work and the world screens are recorded and submitted all the
  // same: they count as done (or, when the submit fails, are done again with a later frame).
  preparing.prepareTextures(*data, slot.cmd, slotIndex);
  preparing.beginEffects(*data, slotIndex);
  scenes.drawWorldScreens(frame, *data, slot.cmd, slotIndex);
  const auto gotImage = [this](WindowId id) {
    return std::ranges::any_of(showing, [id](const PresentedWindow* w) { return w->id == id && w->acquired(); });
  };
  scenes.record(slot.cmd, slotIndex, gotImage);
  if (lost) return frameLost();
  for (const detail::WindowSnapshot& w : data->captured()) {
    if (!gotImage(w.window)) continue;
    const std::optional<detail::UnderImage> under = scenes.sceneImage(w.window);
    preparing.prepareWindowEffects(w, slot.cmd, slotIndex, under ? &*under : nullptr);
  }
  preparing.endEffects(slotIndex);
  batch.clear();
  for (PresentedWindow* w : showing) {
    if (!w->acquired()) continue;  // nothing was signalled
    recordPass(*w, slot.cmd, frame, slotIndex);
    batch.add(*w, slotIndex);
  }

  const Sent sent = submitFrame(slotIndex);
  scenes.submitted(sent == Sent::Frame || sent == Sent::WorkOnly);
  if (sent == Sent::DeviceLost) return frameLost();
  if (sent != Sent::Frame) {
    for (PresentedWindow* w : batch.windows) {
      w->outOfDate = true;  // its image goes with its swapchain
      w->status = Status::Failed;
    }
  } else if (batch.size() > 0 && !presentImages()) {
    return frameLost();
  }
  for (PresentedWindow* w : showing)
    if (!w->acquired() && !settleWithoutImage(*w, sent != Sent::Nothing)) return frameLost();
  return frameStatus();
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
  if (!canPresent(rs.ifn, device.physicalDevice(), device.queueFamily(), info.surface))
    return fail("wb::vulkan: the Device's queue family cannot present to the surface");

  if (renderer.deviceLost()) return fail("wb::vulkan: the renderer is lost (recreate it first)");

  auto impl = std::make_unique<Impl>(renderer, rs);
  impl->adopt(device);
  impl->info = info;
  rs.presenterAttached = true;
  rs.scenes = &impl->scenes;
  impl->attached = true;
  impl->targets.reserve(8);
  impl->surfaceFormats.reserve(16);
  impl->presentModes.reserve(8);

  std::string why;
  if (!impl->createSlots(static_cast<std::uint32_t>(rs.slots.size()), why)) return fail(why);
  // A zero extent (a minimised window, or a surface that leaves the extent to the application
  // with a zero info.extent) leaves the swapchain to the first frame with a non-zero one.
  const Impl::Refresh opened = impl->open({info.surface, info.window, info.extent}, why);
  if (opened != Impl::Refresh::Ready && opened != Impl::Refresh::ZeroExtent) return fail(why);
  auto presenter = std::unique_ptr<Presenter>(new Presenter(std::move(impl)));
  presenter->impl_->scenes.setPresenter(*presenter);
  return presenter;
}

Presenter::Status Presenter::present(Frame& frame) {
  Impl& p = *impl_;
  if (p.scenes.busy()) return Status::Skipped;  // from a scene's callback
  Status status{};
  {
    const detail::SceneHost::FrameScope scope(p.scenes);
    status = p.presentFrame(frame);
    p.showing.clear();  // the frame is over: leaveFrame has nothing to do
  }
  p.scenes.rethrow();
  return status;
}

bool Presenter::addWindow(const PresenterWindow& w, std::string* error) {
  Impl& p = *impl_;
  const auto fail = [&](std::string message) {
    if (error) *error = std::move(message);
    return false;
  };
  if (w.surface == VK_NULL_HANDLE) return fail("wb::vulkan: PresenterWindow::surface is null");
  if (p.find(w.window)) return fail("wb::vulkan: the presenter already has this window");
  if (p.scenes.losing()) {  // Scene::deviceLost: recreate makes its swapchain
    p.add(w);
    return true;
  }
  if (p.released || p.lost) return fail("wb::vulkan: the presenter is lost (recreate it first)");
  if (!canPresent(p.ifn, p.physicalDevice, p.rs.info.queueFamily, w.surface))
    return fail("wb::vulkan: the Device's queue family cannot present to the surface");
  std::string why;
  const Impl::Refresh opened = p.open(w, why);
  if (opened == Impl::Refresh::Ready || opened == Impl::Refresh::ZeroExtent) return true;
  if (opened == Impl::Refresh::DeviceLost) p.deviceLost();
  return fail(std::move(why));
}

void Presenter::removeWindow(WindowId window) {
  impl_->scenes.setScene(window, {});
  if (PresentedWindow* w = impl_->find(window)) impl_->close(*w);
}

std::vector<WindowId> Presenter::windows() const {
  std::vector<WindowId> ids;
  ids.reserve(impl_->windows.size());
  for (const auto& w : impl_->windows) ids.push_back(w->id);
  return ids;
}

Presenter::Status Presenter::status(WindowId window) const {
  const PresentedWindow* w = impl_->find(window);
  return w ? w->status : Status::Skipped;
}

void Presenter::setVsync(bool on) {
  if (impl_->info.vsync == on) return;
  impl_->info.vsync = on;
  for (const auto& w : impl_->windows) w->outOfDate = true;
}

bool Presenter::vsync() const {
  Impl& p = *impl_;
  return p.info.vsync || std::ranges::any_of(p.windows, [&p](const auto& w) {
           return w->surface && p.choosePresentMode(*w) == VK_PRESENT_MODE_FIFO_KHR;
         });
}

void Presenter::resize(VkExtent2D extent) { resize(impl_->info.window, extent); }

void Presenter::resize(WindowId window, VkExtent2D extent) {
  const std::lock_guard lock(impl_->windowsMutex);  // any thread: the window stays while it is told
  PresentedWindow* w = impl_->find(window);
  if (!w) return;
  w->requested.store(pack(extent), std::memory_order_relaxed);
  w->resized.store(true, std::memory_order_release);  // publishes `requested` with it
}

void Presenter::setPaused(bool paused) { impl_->paused.store(paused, std::memory_order_relaxed); }
bool Presenter::paused() const { return impl_->paused.load(std::memory_order_relaxed); }

void Presenter::waitIdle() {
  for (Impl::Slot& s : impl_->slots)
    if (s.submitted) impl_->dfn.vkWaitForFences(impl_->device, 1, &s.fence, VK_TRUE, UINT64_MAX);
}

void Presenter::surfaceLost() { surfaceLost(impl_->info.window); }

void Presenter::surfaceLost(WindowId window) {
  PresentedWindow* w = impl_->find(window);
  if (!w) return;
  impl_->leaveFrame(*w);
  if (impl_->released) w->surface = VK_NULL_HANDLE;  // its swapchain is gone already
  else impl_->surfaceGone(*w);
}

bool Presenter::setSurface(VkSurfaceKHR surface) { return setSurface(impl_->info.window, surface); }

bool Presenter::setSurface(WindowId window, VkSurfaceKHR surface) {
  Impl& p = *impl_;
  PresentedWindow* w = p.find(window);
  if (!w || surface == VK_NULL_HANDLE) return false;
  if (p.scenes.losing()) {  // Scene::deviceLost: recreate makes its swapchain
    p.dropSwapchain(*w);
    w->surface = surface;
    return true;
  }
  if (p.released || p.lost) return false;
  if (!canPresent(p.ifn, p.physicalDevice, p.rs.info.queueFamily, surface)) return false;
  p.leaveFrame(*w);
  // A swapchain on another surface cannot be the new one's oldSwapchain: it goes first.
  p.dropSwapchain(*w);
  w->surface = surface;
  std::string error;
  switch (p.refresh(*w, error)) {
    case Impl::Refresh::Ready:
    case Impl::Refresh::ZeroExtent: return true;
    case Impl::Refresh::Failed: return false;
    case Impl::Refresh::DeviceLost: p.deviceLost(); return false;
    case Impl::Refresh::SurfaceLost: p.surfaceGone(*w); return false;
  }
  return false;
}

void Presenter::Impl::release() {
  if (released) return;
  retireTargets();
  destroyObjects();
  child.reset();
  released = true;
  lost = true;
}

void Presenter::releaseDevice() {
  Impl& p = *impl_;
  if (p.released || p.scenes.busy()) return;
  p.lost = true;
  if (!p.scenes.empty() || p.scenes.worldScreens() > 0) p.idle();
  p.scenes.loseDevice();
  p.release();
}

bool Presenter::recreate(Device& device, Renderer& renderer) {
  Impl& p = *impl_;
  if (p.scenes.busy() || &renderer != &p.renderer || renderer.deviceLost() || p.rs.info.device != device.device() ||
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
  for (FormatTarget& t : p.targets) {
    if (!ok) break;
    if (!p.dynamicRendering) {
      t.renderPass = p.createRenderPass(t.format);
      ok = t.renderPass != VK_NULL_HANDLE;
    }
    const auto index = static_cast<std::size_t>(t.target);
    if (ok && (t.renderPass || p.rs.targets[index].retired)) ok = p.rs.rebuildTarget(t.target, t.renderPass, error);
  }
  // A window whose swapchain cannot be made does not stop the others: present tries it again. With
  // none rebuilt it is the device's failure, not a window's.
  bool anyBuilt = false;
  bool anyFailed = false;
  for (const auto& w : p.windows) w->status = Status::Skipped;  // none has a frame of this device
  for (const auto& w : p.windows) {
    ok = ok && p.createAcquireSemaphores(*w, error);
    if (!ok) break;
    if (!w->surface) continue;
    switch (p.refresh(*w, error)) {
      case Impl::Refresh::Ready:
      case Impl::Refresh::ZeroExtent: anyBuilt = true; break;
      case Impl::Refresh::Failed:
        anyFailed = true;
        w->status = Status::Failed;
        break;
      case Impl::Refresh::DeviceLost: ok = false; break;
      case Impl::Refresh::SurfaceLost:
        w->status = p.surfaceGone(*w);  // the device is fine: present skips it until setSurface
        break;
    }
  }
  if (!ok || (anyFailed && !anyBuilt)) {
    p.release();  // the scenes know, and have made nothing since
    for (const auto& w : p.windows) w->status = Status::DeviceLost;  // as present would say
    return false;
  }
  p.scenes.ensureWorldTarget();
  p.lost = false;
  return true;
}

void Presenter::setScene(WindowId window, Scene scene) { impl_->scenes.setScene(window, std::move(scene)); }
void Presenter::setWorldScreen(WorldScreen& screen) { impl_->scenes.setWorldScreen(screen.window().id()); }
void Presenter::removeWorldScreen(WindowId window) { impl_->scenes.removeWorldScreen(window); }
WorldImage Presenter::worldTexture(WindowId window) const { return impl_->scenes.worldTexture(window); }

VkFormat Presenter::format() const { return format(impl_->info.window); }
VkFormat Presenter::format(WindowId window) const {
  const PresentedWindow* w = impl_->find(window);
  return w ? w->format : VK_FORMAT_UNDEFINED;
}
VkColorSpaceKHR Presenter::colorSpace() const { return colorSpace(impl_->info.window); }
VkColorSpaceKHR Presenter::colorSpace(WindowId window) const {
  const PresentedWindow* w = impl_->find(window);
  return w ? w->colorSpace : VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
}
VkExtent2D Presenter::extent() const { return extent(impl_->info.window); }
VkExtent2D Presenter::extent(WindowId window) const {
  const PresentedWindow* w = impl_->find(window);
  return w ? w->shape.extent : VkExtent2D{};
}
VkSurfaceTransformFlagBitsKHR Presenter::transform() const { return transform(impl_->info.window); }
VkSurfaceTransformFlagBitsKHR Presenter::transform(WindowId window) const {
  const PresentedWindow* w = impl_->find(window);
  return w && w->swapchain && w->current ? w->shape.drawn : VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
}
bool Presenter::hdrActive() const { return hdrActive(impl_->info.window); }
bool Presenter::hdrActive(WindowId window) const {
  const PresentedWindow* w = impl_->find(window);
  return w && w->hdr;
}
std::optional<TargetId> Presenter::target() const { return target(impl_->info.window); }
std::optional<TargetId> Presenter::target(WindowId window) const {
  const PresentedWindow* w = impl_->find(window);
  if (!w || !w->swapchain || !w->current) return std::nullopt;
  return w->current->target;
}
const Presenter::Stats& Presenter::stats() const { return impl_->stats; }

namespace detail {

void PresenterAccess::injectOutOfDate(Presenter& presenter, std::uint32_t n, Window window) {
  if (PresentedWindow* w = presenter.impl_->findOrMain(window)) w->injectedOutOfDate += n;
}

void PresenterAccess::injectSuboptimal(Presenter& presenter, std::uint32_t n, Window window) {
  if (PresentedWindow* w = presenter.impl_->findOrMain(window)) w->injectedSuboptimal += n;
}

void PresenterAccess::injectPresentOutOfDate(Presenter& presenter, std::uint32_t n, Window window) {
  if (PresentedWindow* w = presenter.impl_->findOrMain(window)) w->injectedPresentOutOfDate += n;
}

void PresenterAccess::injectAcquireSurfaceLost(Presenter& presenter, std::uint32_t n, Window window) {
  if (PresentedWindow* w = presenter.impl_->findOrMain(window)) w->injectedAcquireSurfaceLost += n;
}

void PresenterAccess::injectAcquireTimeout(Presenter& presenter, std::uint32_t n, Window window) {
  if (PresentedWindow* w = presenter.impl_->findOrMain(window)) w->injectedAcquireTimeouts += n;
}

void PresenterAccess::injectPresentSurfaceLost(Presenter& presenter, std::uint32_t n, Window window) {
  if (PresentedWindow* w = presenter.impl_->findOrMain(window)) w->injectedPresentSurfaceLost += n;
}

void PresenterAccess::injectPresentOutOfMemory(Presenter& presenter, std::uint32_t n, Window window) {
  if (PresentedWindow* w = presenter.impl_->findOrMain(window)) w->injectedPresentOutOfMemory += n;
}

void PresenterAccess::injectFormatsSurfaceLost(Presenter& presenter, std::uint32_t n, Window window) {
  if (PresentedWindow* w = presenter.impl_->findOrMain(window)) w->injectedFormatsSurfaceLost += n;
}

void PresenterAccess::injectImagesFailure(Presenter& presenter, std::uint32_t n, Window window) {
  if (PresentedWindow* w = presenter.impl_->findOrMain(window)) w->injectedImagesFailure += n;
}

void PresenterAccess::injectSubmitFailure(Presenter& presenter, std::uint32_t n) {
  presenter.impl_->injectedSubmitFailures += n;
}

std::uint64_t PresenterAccess::lastAcquireTimeout(const Presenter& presenter, Window window) {
  const PresentedWindow* w = presenter.impl_->findOrMain(window);
  return w ? w->lastAcquireTimeout : 0;
}

void PresenterAccess::setFormatFilter(Presenter& presenter, std::function<bool(const VkSurfaceFormatKHR&)> keep,
                                      Window window) {
  if (PresentedWindow* w = presenter.impl_->findOrMain(window)) w->formatFilter = std::move(keep);
}

void PresenterAccess::offerOnlyFifo(Presenter& presenter, Window window) {
  if (PresentedWindow* w = presenter.impl_->findOrMain(window)) w->onlyFifo = true;
}

void PresenterAccess::setCapabilities(Presenter& presenter, std::function<void(VkSurfaceCapabilitiesKHR&)> change,
                                      Window window) {
  PresentedWindow* w = presenter.impl_->findOrMain(window);
  if (!w) return;
  w->changeCapabilities = std::move(change);
  w->outOfDate = true;
}

void PresenterAccess::onDrawn(Presenter& presenter, std::function<void(VkCommandBuffer, VkImage)> record,
                              Window window) {
  if (PresentedWindow* w = presenter.impl_->findOrMain(window)) w->onDrawn = std::move(record);
}

SwapchainShape PresenterAccess::shape(const Presenter& presenter, Window window) {
  const PresentedWindow* w = presenter.impl_->findOrMain(window);
  return w ? w->shape : SwapchainShape{};
}

SwapchainRequest PresenterAccess::requested(const Presenter& presenter, Window window) {
  const PresentedWindow* w = presenter.impl_->findOrMain(window);
  return w ? w->swapchainRequest : SwapchainRequest{};
}

VkPresentModeKHR PresenterAccess::presentMode(const Presenter& presenter, Window window) {
  const PresentedWindow* w = presenter.impl_->findOrMain(window);
  return w ? w->presentMode : VK_PRESENT_MODE_FIFO_KHR;
}

const PresenterCreateInfo& PresenterAccess::info(const Presenter& presenter) { return presenter.impl_->info; }

bool PresenterAccess::hasSurface(const Presenter& presenter, WindowId window) {
  const PresentedWindow* w = presenter.impl_->find(window);
  return w && w->surface;
}

void PresenterAccess::neverWaitAgain(Presenter& presenter) { presenter.impl_->waitForOnly = false; }

std::size_t PresenterAccess::worldScreens(const Presenter& presenter) {
  return presenter.impl_->scenes.worldScreens();
}

VkImage PresenterAccess::worldImage(const Presenter& presenter, WindowId window) {
  return presenter.impl_->scenes.worldImage(window);
}

std::optional<UnderImage> PresenterAccess::sceneImage(const Presenter& presenter, WindowId window) {
  return presenter.impl_->scenes.sceneImage(window);
}

}  // namespace detail

}  // namespace wb::vulkan
