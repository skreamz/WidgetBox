// Vulkan embedded: a host that owns its SDL window, its swapchain, its VkRenderPass (the Vulkan
// 1.1 path: no dynamic rendering) and its command buffers, and embeds WidgetBox with
// wb::vulkan::Renderer. wb::vulkan::Device only makes the instance and the device here; an engine
// passes its own. See docs/guides/vulkan.md.
//
// Each frame the host:
//   - clears a scene image to an animated colour (its own transfer work), which a widget shows
//     through Renderer::registerExternal;
//   - lets the renderer draw a second Context window, "terminal", into another host image with
//     renderToImage (an in-world screen), which the main window shows too;
//   - calls prepare before its render pass and draw inside it.
//
// WIDGETBOX_VULKAN_EMBEDDED_SMOKE_ITERATIONS=N runs N frames, presses "Run" on frame 1 and exits.
// Smoke mode draws into offscreen images on the same device instead of a swapchain (the offscreen
// video driver has no surface on every driver), enables validation where the layer is installed
// and fails on any message, and exits with 77 without a Vulkan loader or device (1 with
// WB_REQUIRE_GPU set).
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <widgetbox/layout.hpp>
#include <widgetbox/sdl3.hpp>
#include <widgetbox/vulkan.hpp>
#include <widgetbox/widgets.hpp>
#if WB_SDL3_HAS_TEXT
#include <widgetbox/text.hpp>
#endif
// After vulkan.hpp: SDL then uses <vulkan/vulkan_core.h>'s handle types.
#include <SDL3/SDL_vulkan.h>

namespace {

constexpr std::uint32_t kFramesInFlight = 2;
constexpr VkFormat kImageFormat = VK_FORMAT_R8G8B8A8_UNORM;  // scene, terminal, smoke targets
constexpr VkExtent2D kSceneExtent{256, 256};
constexpr std::uint64_t kAcquireTimeoutNs = 250'000'000;  // a quarter of a second
constexpr VkExtent2D kTerminalExtent{360, 200};
constexpr VkClearColorValue kHostBackground{{0.08f, 0.09f, 0.11f, 1}};
constexpr wb::vulkan::TargetId kMainTarget{0};      // the host's render pass
constexpr wb::vulkan::TargetId kTerminalTarget{1};  // renderToImage (the renderer's own pass)

// No usable Vulkan here (exit 77), as opposed to a failure (1).
struct Unavailable : std::runtime_error {
  using std::runtime_error::runtime_error;
};

void check(VkResult r, const char* what) {
  if (r != VK_SUCCESS) throw std::runtime_error(std::string(what) + " failed (VkResult " + std::to_string(r) + ")");
}

// The Vulkan commands the host itself calls, resolved through the loader SDL loaded (an engine
// has its own table). wb::vulkan resolves its own.
#define HOST_INSTANCE_FNS(X) \
  X(vkGetDeviceProcAddr)     \
  X(vkGetPhysicalDeviceMemoryProperties)
#define HOST_SURFACE_FNS(X)                    \
  X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR) \
  X(vkGetPhysicalDeviceSurfaceFormatsKHR)
#define HOST_DEVICE_FNS(X)        \
  X(vkCreateCommandPool)          \
  X(vkDestroyCommandPool)         \
  X(vkResetCommandPool)           \
  X(vkAllocateCommandBuffers)     \
  X(vkBeginCommandBuffer)         \
  X(vkEndCommandBuffer)           \
  X(vkCreateFence)                \
  X(vkDestroyFence)               \
  X(vkResetFences)                \
  X(vkWaitForFences)              \
  X(vkCreateSemaphore)            \
  X(vkDestroySemaphore)           \
  X(vkQueueSubmit)                \
  X(vkAllocateMemory)             \
  X(vkFreeMemory)                 \
  X(vkCreateImage)                \
  X(vkDestroyImage)               \
  X(vkGetImageMemoryRequirements) \
  X(vkBindImageMemory)            \
  X(vkCreateImageView)            \
  X(vkDestroyImageView)           \
  X(vkCreateRenderPass)           \
  X(vkDestroyRenderPass)          \
  X(vkCreateFramebuffer)          \
  X(vkDestroyFramebuffer)         \
  X(vkCmdPipelineBarrier)         \
  X(vkCmdClearColorImage)         \
  X(vkCmdBeginRenderPass)         \
  X(vkCmdEndRenderPass)
#define HOST_SWAPCHAIN_FNS(X) \
  X(vkCreateSwapchainKHR)     \
  X(vkDestroySwapchainKHR)    \
  X(vkGetSwapchainImagesKHR)  \
  X(vkAcquireNextImageKHR)    \
  X(vkQueuePresentKHR)

#define HOST_MEMBER(name) PFN_##name name = nullptr;
struct Vk {
  HOST_INSTANCE_FNS(HOST_MEMBER)
  HOST_SURFACE_FNS(HOST_MEMBER)
  HOST_DEVICE_FNS(HOST_MEMBER)
  HOST_SWAPCHAIN_FNS(HOST_MEMBER)

  // The surface and swapchain commands only when `swapchain` (smoke mode has neither).
  Vk(PFN_vkGetInstanceProcAddr gipa, const wb::vulkan::Device& dev, bool swapchain) {
#define HOST_LOAD_INSTANCE(name)                                                      \
  name = reinterpret_cast<PFN_##name>(gipa(dev.instance(), #name));                   \
  if (!name) throw std::runtime_error("missing " #name);
#define HOST_LOAD_DEVICE(name)                                                        \
  name = reinterpret_cast<PFN_##name>(vkGetDeviceProcAddr(dev.device(), #name));      \
  if (!name) throw std::runtime_error("missing " #name);
    HOST_INSTANCE_FNS(HOST_LOAD_INSTANCE)
    HOST_DEVICE_FNS(HOST_LOAD_DEVICE)
    if (swapchain) {
      HOST_SURFACE_FNS(HOST_LOAD_INSTANCE)
      HOST_SWAPCHAIN_FNS(HOST_LOAD_DEVICE)
    }
#undef HOST_LOAD_INSTANCE
#undef HOST_LOAD_DEVICE
  }
};
#undef HOST_MEMBER

VkImageMemoryBarrier imageBarrier(VkImage image, VkImageLayout from, VkImageLayout to, VkAccessFlags srcAccess,
                                  VkAccessFlags dstAccess) {
  VkImageMemoryBarrier b{};
  b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  b.srcAccessMask = srcAccess;
  b.dstAccessMask = dstAccess;
  b.oldLayout = from;
  b.newLayout = to;
  b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = image;
  b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  return b;
}

// A device-local 2D image with its memory and view.
struct HostImage {
  VkImage image = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkImageView view = VK_NULL_HANDLE;
  VkExtent2D extent{};
};

HostImage makeImage(const Vk& vk, const wb::vulkan::Device& dev, VkExtent2D extent, VkImageUsageFlags usage) {
  const VkDevice d = dev.device();
  HostImage h;
  h.extent = extent;
  VkImageCreateInfo ii{};
  ii.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  ii.imageType = VK_IMAGE_TYPE_2D;
  ii.format = kImageFormat;
  ii.extent = {extent.width, extent.height, 1};
  ii.mipLevels = 1;
  ii.arrayLayers = 1;
  ii.samples = VK_SAMPLE_COUNT_1_BIT;
  ii.tiling = VK_IMAGE_TILING_OPTIMAL;
  ii.usage = usage;
  ii.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  check(vk.vkCreateImage(d, &ii, nullptr, &h.image), "vkCreateImage");
  VkMemoryRequirements req{};
  vk.vkGetImageMemoryRequirements(d, h.image, &req);
  VkPhysicalDeviceMemoryProperties props{};
  vk.vkGetPhysicalDeviceMemoryProperties(dev.physicalDevice(), &props);
  std::uint32_t type = UINT32_MAX;
  for (std::uint32_t i = 0; i < props.memoryTypeCount && type == UINT32_MAX; ++i)
    if ((req.memoryTypeBits & (1u << i)) && (props.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
      type = i;
  if (type == UINT32_MAX) throw std::runtime_error("no device-local memory type");
  VkMemoryAllocateInfo ai{};
  ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
  ai.allocationSize = req.size;
  ai.memoryTypeIndex = type;
  check(vk.vkAllocateMemory(d, &ai, nullptr, &h.memory), "vkAllocateMemory");
  check(vk.vkBindImageMemory(d, h.image, h.memory, 0), "vkBindImageMemory");
  VkImageViewCreateInfo vi{};
  vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
  vi.image = h.image;
  vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
  vi.format = kImageFormat;
  vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  check(vk.vkCreateImageView(d, &vi, nullptr, &h.view), "vkCreateImageView");
  return h;
}

void destroyImage(const Vk& vk, VkDevice d, HostImage& h) {
  if (h.view) vk.vkDestroyImageView(d, h.view, nullptr);
  if (h.image) vk.vkDestroyImage(d, h.image, nullptr);
  if (h.memory) vk.vkFreeMemory(d, h.memory, nullptr);
  h = {};
}

// The host's render pass: one colour attachment, cleared to the host background, left in
// `finalLayout` (PRESENT_SRC for a swapchain). WidgetBox draws in its subpass 0.
VkRenderPass makeRenderPass(const Vk& vk, VkDevice d, VkFormat format, VkImageLayout finalLayout) {
  VkAttachmentDescription attachment{};
  attachment.format = format;
  attachment.samples = VK_SAMPLE_COUNT_1_BIT;
  attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
  attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
  attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  attachment.finalLayout = finalLayout;
  const VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
  VkSubpassDescription subpass{};
  subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
  subpass.colorAttachmentCount = 1;
  subpass.pColorAttachments = &ref;
  // The clear waits for the acquire semaphore (signalled at COLOR_ATTACHMENT_OUTPUT) and for the
  // previous frame's use of the image.
  VkSubpassDependency dependency{};
  dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
  dependency.dstSubpass = 0;
  dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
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
  check(vk.vkCreateRenderPass(d, &ri, nullptr, &pass), "vkCreateRenderPass");
  return pass;
}

VkFramebuffer makeFramebuffer(const Vk& vk, VkDevice d, VkRenderPass pass, VkImageView view, VkExtent2D extent) {
  VkFramebufferCreateInfo fi{};
  fi.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
  fi.renderPass = pass;
  fi.attachmentCount = 1;
  fi.pAttachments = &view;
  fi.width = extent.width;
  fi.height = extent.height;
  fi.layers = 1;
  VkFramebuffer fb = VK_NULL_HANDLE;
  check(vk.vkCreateFramebuffer(d, &fi, nullptr, &fb), "vkCreateFramebuffer");
  return fb;
}

// What the host draws the main window into: a swapchain, or (smoke mode) offscreen images, with a
// framebuffer per image and a "rendered" semaphore per swapchain image.
struct Output {
  VkSwapchainKHR swapchain = VK_NULL_HANDLE;
  VkFormat format = kImageFormat;
  VkExtent2D extent{};
  std::vector<VkImageView> views;          // swapchain views (owned)
  std::vector<HostImage> offscreen;        // smoke mode (owned)
  std::vector<VkFramebuffer> framebuffers;
  std::vector<VkSemaphore> rendered;       // swapchain mode
  bool outOfDate = false;
  // A SUBOPTIMAL acquire or present: recreated before the next frame only if the extent changed.
  bool checkExtent = false;
};

// Per frame-in-flight slot: the host's command buffer, its fence and the acquire semaphore.
struct Slot {
  VkCommandPool pool = VK_NULL_HANDLE;
  VkCommandBuffer cmd = VK_NULL_HANDLE;
  VkFence fence = VK_NULL_HANDLE;
  VkSemaphore acquired = VK_NULL_HANDLE;
  bool submitted = false;
};

// Everything the host makes on the device, destroyed (after the GPU is idle) before the Device.
class Host {
public:
  Host(PFN_vkGetInstanceProcAddr gipa, wb::vulkan::Device& dev, bool smoke)
      : dev_(dev), d_(dev.device()), vk_(gipa, dev, !smoke), smoke_(smoke) {}
  ~Host() {
    dev_.waitIdle();
    destroyOutput();
    for (Slot& s : slots_) {
      if (s.acquired) vk_.vkDestroySemaphore(d_, s.acquired, nullptr);
      if (s.fence) vk_.vkDestroyFence(d_, s.fence, nullptr);
      if (s.pool) vk_.vkDestroyCommandPool(d_, s.pool, nullptr);
    }
    if (renderPass_) vk_.vkDestroyRenderPass(d_, renderPass_, nullptr);
    destroyImage(vk_, d_, scene);
    destroyImage(vk_, d_, terminal);
  }
  Host(const Host&) = delete;
  Host& operator=(const Host&) = delete;

  HostImage scene, terminal;

  // The swapchain format (or the offscreen one), the render pass for it, the slots and the two
  // sampled images.
  void init(VkExtent2D windowPixels) {
    if (!smoke_) output_.format = chooseSurfaceFormat();
    renderPass_ = makeRenderPass(vk_, d_, output_.format,
                                 smoke_ ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    slots_.resize(kFramesInFlight);
    for (Slot& s : slots_) {
      VkCommandPoolCreateInfo pi{};
      pi.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
      pi.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
      pi.queueFamilyIndex = dev_.queueFamily();
      check(vk_.vkCreateCommandPool(d_, &pi, nullptr, &s.pool), "vkCreateCommandPool");
      VkCommandBufferAllocateInfo ai{};
      ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
      ai.commandPool = s.pool;
      ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
      ai.commandBufferCount = 1;
      check(vk_.vkAllocateCommandBuffers(d_, &ai, &s.cmd), "vkAllocateCommandBuffers");
      VkFenceCreateInfo fi{};
      fi.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
      check(vk_.vkCreateFence(d_, &fi, nullptr, &s.fence), "vkCreateFence");
      s.acquired = makeSemaphore();
    }
    scene = makeImage(vk_, dev_, kSceneExtent, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    terminal =
        makeImage(vk_, dev_, kTerminalExtent, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    createOutput(windowPixels);
  }

  VkFormat format() const { return output_.format; }
  VkRenderPass renderPass() const { return renderPass_; }
  void resized() { output_.outOfDate = true; }

  // One frame: the renderer's prepare outside the pass, the host's scene clear, the terminal
  // window rendered into its image, the host's pass with the main window drawn in it. False when
  // nothing was submitted (a zero-size window, an out-of-date swapchain, no image in time: the next
  // frame retries).
  bool drawFrame(wb::vulkan::Renderer& renderer, wb::vulkan::Frame& frame, wb::WindowId mainWindow,
             wb::WindowId terminalWindow, float seconds, VkExtent2D windowPixels) {
    Slot& slot = slots_[slotIndex_];
    // The renderer's slot promise: the work recorded with this slot before has completed.
    if (slot.submitted) check(vk_.vkWaitForFences(d_, 1, &slot.fence, VK_TRUE, UINT64_MAX), "vkWaitForFences");
    slot.submitted = false;
    if (output_.checkExtent) checkExtent(windowPixels);
    if (output_.outOfDate && !recreateOutput(windowPixels)) return false;

    std::uint32_t image = frameIndex_ % static_cast<std::uint32_t>(output_.framebuffers.size());
    if (!smoke_) {
      const VkResult r =
          vk_.vkAcquireNextImageKHR(d_, output_.swapchain, kAcquireTimeoutNs, slot.acquired, VK_NULL_HANDLE, &image);
      // Some Android drivers never return from an unbounded acquire when the surface goes at the
      // wrong moment, which would stop the event loop too: no image in time skips the frame.
      if (r == VK_TIMEOUT || r == VK_NOT_READY) return false;
      if (r == VK_ERROR_OUT_OF_DATE_KHR) {
        output_.outOfDate = true;
        return false;
      }
      if (r == VK_SUBOPTIMAL_KHR) output_.checkExtent = true;
      else check(r, "vkAcquireNextImageKHR");
    }

    check(vk_.vkResetCommandPool(d_, slot.pool, 0), "vkResetCommandPool");
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    check(vk_.vkBeginCommandBuffer(slot.cmd, &bi), "vkBeginCommandBuffer");

    // 1. WidgetBox's texture work (glyph pages, images), outside any render pass.
    ok_ = renderer.prepare(frame, slot.cmd, slotIndex_) && ok_;
    // 2. The host's own scene: a premultiplied colour that cycles with time, left in the layout
    //    registerExternal named.
    recordSceneClear(slot.cmd, seconds);
    // 3. The terminal window into its image (the renderer's own render pass: no dynamic
    //    rendering here), left in SHADER_READ_ONLY_OPTIMAL for the main window to sample.
    wb::vulkan::ImageTarget t;
    t.target = kTerminalTarget;
    t.image = terminal.image;
    t.view = terminal.view;
    t.extent = terminal.extent;
    t.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;  // cleared anyway
    t.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    t.clear = true;
    t.clearColor = VkClearColorValue{{0.02f, 0.05f, 0.03f, 1}};
    t.slot = slotIndex_;
    ok_ = renderer.renderToImage(frame, terminalWindow, slot.cmd, t) && ok_;
    // 4. The host's pass: its clear, then WidgetBox's main window in subpass 0.
    VkClearValue clear{};
    clear.color = kHostBackground;
    VkRenderPassBeginInfo rp{};
    rp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    rp.renderPass = renderPass_;
    rp.framebuffer = output_.framebuffers[image];
    rp.renderArea = {{0, 0}, output_.extent};
    rp.clearValueCount = 1;
    rp.pClearValues = &clear;
    vk_.vkCmdBeginRenderPass(slot.cmd, &rp, VK_SUBPASS_CONTENTS_INLINE);
    ok_ = renderer.draw(frame, mainWindow, slot.cmd, {kMainTarget, output_.extent, slotIndex_}) && ok_;
    vk_.vkCmdEndRenderPass(slot.cmd);
    check(vk_.vkEndCommandBuffer(slot.cmd), "vkEndCommandBuffer");

    const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &slot.cmd;
    if (!smoke_) {
      si.waitSemaphoreCount = 1;
      si.pWaitSemaphores = &slot.acquired;
      si.pWaitDstStageMask = &waitStage;
      si.signalSemaphoreCount = 1;
      si.pSignalSemaphores = &output_.rendered[image];
    }
    check(vk_.vkResetFences(d_, 1, &slot.fence), "vkResetFences");
    // A VK_ERROR_DEVICE_LOST here would start the recovery in docs/guides/vulkan.md ("Device
    // loss"); the example stops instead.
    check(vk_.vkQueueSubmit(dev_.queue(), 1, &si, slot.fence), "vkQueueSubmit");
    slot.submitted = true;
    slotIndex_ = (slotIndex_ + 1) % kFramesInFlight;
    ++frameIndex_;

    if (!smoke_) {
      VkPresentInfoKHR pi{};
      pi.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
      pi.waitSemaphoreCount = 1;
      pi.pWaitSemaphores = &output_.rendered[image];
      pi.swapchainCount = 1;
      pi.pSwapchains = &output_.swapchain;
      pi.pImageIndices = &image;
      const VkResult r = vk_.vkQueuePresentKHR(dev_.queue(), &pi);
      if (r == VK_ERROR_OUT_OF_DATE_KHR) output_.outOfDate = true;
      else if (r == VK_SUBOPTIMAL_KHR) output_.checkExtent = true;
      else check(r, "vkQueuePresentKHR");
    }
    return true;
  }

  // Every prepare, renderToImage and draw so far returned true.
  bool allRecorded() const { return ok_; }

private:
  VkSemaphore makeSemaphore() {
    VkSemaphoreCreateInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    VkSemaphore s = VK_NULL_HANDLE;
    check(vk_.vkCreateSemaphore(d_, &si, nullptr, &s), "vkCreateSemaphore");
    return s;
  }

  // UNORM, so WidgetBox's sRGB-encoded colours reach the display as they are (as wb::vulkan's
  // Presenter and the SDL3 renderer do).
  VkFormat chooseSurfaceFormat() {
    std::uint32_t count = 0;
    check(vk_.vkGetPhysicalDeviceSurfaceFormatsKHR(dev_.physicalDevice(), dev_.surface(), &count, nullptr),
          "vkGetPhysicalDeviceSurfaceFormatsKHR");
    std::vector<VkSurfaceFormatKHR> formats(count);
    check(vk_.vkGetPhysicalDeviceSurfaceFormatsKHR(dev_.physicalDevice(), dev_.surface(), &count, formats.data()),
          "vkGetPhysicalDeviceSurfaceFormatsKHR");
    for (const VkSurfaceFormatKHR& f : formats)
      if ((f.format == VK_FORMAT_B8G8R8A8_UNORM || f.format == VK_FORMAT_R8G8B8A8_UNORM) &&
          f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
        return f.format;
    throw std::runtime_error("the surface offers no 8-bit UNORM format");
  }

  void recordSceneClear(VkCommandBuffer cmd, float t) {
    const VkImageMemoryBarrier toDst = imageBarrier(scene.image, VK_IMAGE_LAYOUT_UNDEFINED,
                                                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
                                                    VK_ACCESS_TRANSFER_WRITE_BIT);
    // After the previous frames' sampling (same queue, so this orders against them).
    vk_.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                             nullptr, 0, nullptr, 1, &toDst);
    // Opaque, so premultiplied and straight are the same; sRGB-encoded values in a UNORM image.
    const VkClearColorValue color{{0.5f + 0.5f * std::sin(t), 0.5f + 0.5f * std::sin(t + 2.1f),
                                   0.5f + 0.5f * std::sin(t + 4.2f), 1}};
    const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vk_.vkCmdClearColorImage(cmd, scene.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1, &range);
    const VkImageMemoryBarrier toRead =
        imageBarrier(scene.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                     VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
    vk_.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0,
                             nullptr, 0, nullptr, 1, &toRead);
  }

  void createOutput(VkExtent2D windowPixels) {
    if (smoke_) {
      output_.extent = windowPixels;
      output_.outOfDate = windowPixels.width == 0 || windowPixels.height == 0;
      if (output_.outOfDate) return;
      for (std::uint32_t i = 0; i < kFramesInFlight; ++i) {
        output_.offscreen.push_back(makeImage(vk_, dev_, output_.extent, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT));
        output_.framebuffers.push_back(
            makeFramebuffer(vk_, d_, renderPass_, output_.offscreen.back().view, output_.extent));
      }
      return;
    }
    VkSurfaceCapabilitiesKHR caps{};
    check(vk_.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(dev_.physicalDevice(), dev_.surface(), &caps),
          "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
    // A surface that leaves the extent to the application (Wayland) reports 0xFFFFFFFF.
    output_.extent = caps.currentExtent.width != UINT32_MAX ? caps.currentExtent : windowPixels;
    if (output_.extent.width == 0 || output_.extent.height == 0) {
      output_.outOfDate = true;  // minimised: retried every frame
      return;
    }
    std::uint32_t images = caps.minImageCount + 1;
    if (caps.maxImageCount != 0 && images > caps.maxImageCount) images = caps.maxImageCount;
    VkSwapchainCreateInfoKHR ci{};
    ci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    ci.surface = dev_.surface();
    ci.minImageCount = images;
    ci.imageFormat = output_.format;
    ci.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    ci.imageExtent = output_.extent;
    ci.imageArrayLayers = 1;
    ci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ci.preTransform = (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
                          ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR
                          : caps.currentTransform;
    // The first mode the surface supports, opaque preferred (every surface supports at least one).
    ci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    for (const VkCompositeAlphaFlagBitsKHR bit :
         {VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
          VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR, VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR}) {
      if (caps.supportedCompositeAlpha & bit) {
        ci.compositeAlpha = bit;
        break;
      }
    }
    ci.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    ci.clipped = VK_TRUE;
    check(vk_.vkCreateSwapchainKHR(d_, &ci, nullptr, &output_.swapchain), "vkCreateSwapchainKHR");
    std::uint32_t count = 0;
    check(vk_.vkGetSwapchainImagesKHR(d_, output_.swapchain, &count, nullptr), "vkGetSwapchainImagesKHR");
    std::vector<VkImage> swapImages(count);
    check(vk_.vkGetSwapchainImagesKHR(d_, output_.swapchain, &count, swapImages.data()), "vkGetSwapchainImagesKHR");
    for (VkImage img : swapImages) {
      VkImageViewCreateInfo vi{};
      vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
      vi.image = img;
      vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
      vi.format = output_.format;
      vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
      VkImageView view = VK_NULL_HANDLE;
      check(vk_.vkCreateImageView(d_, &vi, nullptr, &view), "vkCreateImageView");
      output_.views.push_back(view);
      output_.framebuffers.push_back(makeFramebuffer(vk_, d_, renderPass_, view, output_.extent));
      output_.rendered.push_back(makeSemaphore());
    }
    output_.outOfDate = false;
  }

  void destroyOutput() {
    for (VkFramebuffer fb : output_.framebuffers) vk_.vkDestroyFramebuffer(d_, fb, nullptr);
    for (VkImageView v : output_.views) vk_.vkDestroyImageView(d_, v, nullptr);
    for (VkSemaphore s : output_.rendered) vk_.vkDestroySemaphore(d_, s, nullptr);
    for (HostImage& h : output_.offscreen) destroyImage(vk_, d_, h);
    if (output_.swapchain) vk_.vkDestroySwapchainKHR(d_, output_.swapchain, nullptr);
    output_.framebuffers.clear();
    output_.views.clear();
    output_.rendered.clear();
    output_.offscreen.clear();
    output_.swapchain = VK_NULL_HANDLE;
  }

  // After a SUBOPTIMAL result: the swapchain is recreated only when the surface's extent changed.
  // A rotated Android surface stays SUBOPTIMAL with the IDENTITY transform, so recreating on every
  // SUBOPTIMAL would recreate every frame (wb::vulkan::Presenter uses the same rule).
  void checkExtent(VkExtent2D windowPixels) {
    output_.checkExtent = false;
    if (smoke_ || output_.outOfDate) return;
    VkSurfaceCapabilitiesKHR caps{};
    check(vk_.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(dev_.physicalDevice(), dev_.surface(), &caps),
          "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
    const VkExtent2D extent = caps.currentExtent.width != UINT32_MAX ? caps.currentExtent : windowPixels;
    if (extent.width != output_.extent.width || extent.height != output_.extent.height) output_.outOfDate = true;
  }

  // The swapchain at the window's new size (the format is kept: the renderer's target 0 was
  // declared with it). False while the window has no size.
  bool recreateOutput(VkExtent2D windowPixels) {
    if (!dev_.waitIdle()) throw std::runtime_error("vkDeviceWaitIdle failed");
    for (Slot& s : slots_) s.submitted = false;  // idle: every fence's work is done
    destroyOutput();
    createOutput(windowPixels);
    return !output_.outOfDate;
  }

  wb::vulkan::Device& dev_;
  VkDevice d_;
  Vk vk_;
  bool smoke_;
  VkRenderPass renderPass_ = VK_NULL_HANDLE;
  std::vector<Slot> slots_;
  Output output_;
  std::uint32_t slotIndex_ = 0;
  std::uint32_t frameIndex_ = 0;
  bool ok_ = true;
};

// SDL_Init and the Vulkan loader, undone in reverse order.
struct SdlSession {
  bool loader = false;
  SDL_Window* window = nullptr;
  SdlSession() {
    if (!SDL_Init(SDL_INIT_VIDEO)) throw Unavailable(std::string("SDL_Init: ") + SDL_GetError());
  }
  ~SdlSession() {
    if (window) SDL_DestroyWindow(window);
    if (loader) SDL_Vulkan_UnloadLibrary();
    SDL_Quit();
  }
  SdlSession(const SdlSession&) = delete;
  SdlSession& operator=(const SdlSession&) = delete;
};

VkExtent2D pixelSize(SDL_Window* w) {
  int pw = 0, ph = 0;
  SDL_GetWindowSizeInPixels(w, &pw, &ph);
  return {static_cast<std::uint32_t>(pw > 0 ? pw : 0), static_cast<std::uint32_t>(ph > 0 ? ph : 0)};
}

int run(int iterations) {
  const bool smoke = iterations > 0;

  // 1. SDL, the loader, the host's window and the device. Smoke mode needs no surface.
  SdlSession sdl;
  if (!SDL_Vulkan_LoadLibrary(nullptr)) throw Unavailable(std::string("no Vulkan loader: ") + SDL_GetError());
  sdl.loader = true;
  const auto gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(SDL_Vulkan_GetVkGetInstanceProcAddr());
  if (!gipa) throw Unavailable(std::string("no vkGetInstanceProcAddr: ") + SDL_GetError());
  sdl.window = SDL_CreateWindow("WidgetBox Vulkan embedded", 960, 640,
                                SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY |
                                    (smoke ? SDL_WindowFlags{0} : SDL_WINDOW_VULKAN));
  if (!sdl.window) throw std::runtime_error(std::string("SDL_CreateWindow: ") + SDL_GetError());

  wb::vulkan::DeviceCreateInfo di;
  di.getInstanceProcAddr = gipa;
  di.validation = smoke;  // only where the layer is installed; every message fails the smoke run
  di.onMessage = [](wb::vulkan::MessageSeverity, std::string_view text) {
    std::fprintf(stderr, "widgetbox_vulkan_embedded: validation: %.*s\n", static_cast<int>(text.size()), text.data());
  };
  if (!smoke) {
    Uint32 count = 0;
    const char* const* extensions = SDL_Vulkan_GetInstanceExtensions(&count);
    if (!extensions) throw Unavailable(std::string("no surface extensions: ") + SDL_GetError());
    for (Uint32 i = 0; i < count; ++i) di.instanceExtensions.emplace_back(extensions[i]);
    SDL_Window* window = sdl.window;
    di.createSurface = [window](VkInstance instance) {
      VkSurfaceKHR s = VK_NULL_HANDLE;
      return SDL_Vulkan_CreateSurface(window, instance, nullptr, &s) ? s : VkSurfaceKHR{VK_NULL_HANDLE};
    };
  }
  std::string error;
  const std::unique_ptr<wb::vulkan::Device> device = wb::vulkan::Device::create(di, &error);
  if (!device) throw Unavailable("no Vulkan device: " + error);
  if (!smoke && device->surface() == VK_NULL_HANDLE) throw Unavailable("no surface for the window");

  // 2. The host's objects. Declared after the device, so destroyed before it.
  Host host(gipa, *device, smoke);
  host.init(pixelSize(sdl.window));

  // 3. The renderer, on the host's device, with the host's targets: its render pass (TargetId 0)
  //    and the terminal image for renderToImage (TargetId 1, no render pass). Without dynamic
  //    rendering the renderer builds its own render pass for target 1.
  wb::vulkan::RendererCreateInfo ri = device->rendererInfo(kFramesInFlight);
  ri.dynamicRendering = false;  // the host uses render passes (Vulkan 1.1), whatever the device offers
  ri.targets.push_back({.format = host.format(), .renderPass = host.renderPass()});
  ri.targets.push_back({.format = kImageFormat});
  const std::unique_ptr<wb::vulkan::Renderer> renderer = wb::vulkan::Renderer::create(ri, &error);
  if (!renderer) throw std::runtime_error("Renderer::create: " + error);
  // The renderer's destructor never waits for the GPU: this waits first, on every way out.
  struct WaitIdle {
    wb::vulkan::Device& device;
    ~WaitIdle() { device.waitIdle(); }
  } waitIdle{*device};
  const std::uint64_t pipelinesAtStart = renderer->stats().pipelinesCreated;

  // 4. The Context: the main window on the host's SDL window, and "terminal", a window with no OS
  //    window that the host renders into an image. Declared after the renderer (destroyed first).
  wb::sdl3::Platform platform;
  wb::Context ctx;
  wb::Window& mainWindow = ctx.createWindow({.title = "WidgetBox Vulkan embedded", .size = {960, 640}});
  platform.attachWindow(mainWindow, sdl.window);
  ctx.setPlatform(&platform);
  ctx.setRenderer(renderer.get());
  ctx.setWakeHook(platform.wakeHook());
#if WB_SDL3_HAS_TEXT
  wb::text::install(ctx);
#endif
  wb::Window& terminal = ctx.createWindow(
      {.title = "terminal",
       .size = {static_cast<float>(kTerminalExtent.width), static_cast<float>(kTerminalExtent.height)},
       .clearBackground = true});
  auto& lines = terminal.root().add<wb::Column>();
  lines.setSpacing(2).setPadding(wb::Insets::all(8));
  lines.add<wb::Label>("$ ./build.sh");
  lines.add<wb::Label>("[ 50%] shaders");

  // 5. The host's images as widget textures: sampled in SHADER_READ_ONLY_OPTIMAL, as the host
  //    leaves them each frame.
  const wb::TextureId sceneId = renderer->registerExternal(
      ctx, host.scene.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, static_cast<int>(kSceneExtent.width),
      static_cast<int>(kSceneExtent.height));
  const wb::TextureId terminalId = renderer->registerExternal(
      ctx, host.terminal.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, static_cast<int>(kTerminalExtent.width),
      static_cast<int>(kTerminalExtent.height));
  if (sceneId == wb::TextureId::Invalid || terminalId == wb::TextureId::Invalid)
    throw std::runtime_error("registerExternal failed");

  auto& panel = mainWindow.root().add<wb::Panel>();
  panel.setSpacing(12);
  panel.layout().margin = wb::Insets::all(24);
  panel.add<wb::Label>("Embedded in a Vulkan host");
  auto& row = panel.add<wb::Row>();
  row.setSpacing(12);
  row.add<wb::Image>(sceneId, wb::Size{static_cast<float>(kSceneExtent.width),
                                       static_cast<float>(kSceneExtent.height)});
  row.add<wb::Image>(terminalId, wb::Size{static_cast<float>(kTerminalExtent.width),
                                          static_cast<float>(kTerminalExtent.height)});
  auto& buttons = panel.add<wb::Row>();
  buttons.setSpacing(8);
  int runs = 0;
  auto& runButton = buttons.add<wb::Button>("Run");
  runButton.onClick([&] { lines.add<wb::Label>("[100%] built target game (" + std::to_string(++runs) + ")"); });
  bool running = true;
  buttons.add<wb::Button>("Quit").onClick([&] { running = false; });
  platform.setCloseRequestHandler([&running](wb::WindowId) { running = false; });

  // 6. The host's loop. UI and render work share this thread here; a render-thread host calls
  //    takeFrame on the UI thread and hands the Frame over (docs/guides/vulkan.md, section 5).
  Uint64 last = SDL_GetTicksNS();
  int frames = 0;
  // The last Frame: drawn again while the UI has not changed (the scene image it samples changes
  // every frame, its draw lists do not). Redrawing it is prepare then draw, as for a new one.
  wb::vulkan::Frame frame;
  for (int i = 0; running && (!smoke || i < iterations); ++i) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
      if (e.type == SDL_EVENT_QUIT) running = false;
      if (e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) host.resized();
      platform.processEvent(ctx, e);
    }
    if (smoke && i == 1) runButton.clicked.emit();
    platform.syncWindows(ctx);
    const Uint64 now = SDL_GetTicksNS();
    ctx.update(static_cast<double>(now - last) / 1e9);
    last = now;
    if (ctx.needsRedraw()) {
      ctx.render();
      wb::vulkan::Frame next = renderer->takeFrame();
      if (!next.empty()) frame = std::move(next);
    }
    if (frame.empty()) continue;
    if (host.drawFrame(*renderer, frame, mainWindow.id(), terminal.id(), static_cast<float>(ctx.time()),
                       pixelSize(sdl.window)))
      ++frames;
    else
      SDL_WaitEventTimeout(nullptr, 16);  // nothing shown (minimised): do not spin
  }
  device->waitIdle();
  frame = wb::vulkan::Frame{};

  if (smoke) {
    const std::uint64_t messages = device->messageCount(wb::vulkan::MessageSeverity::Warning);
    const std::uint64_t pipelines = renderer->stats().pipelinesCreated - pipelinesAtStart;
    std::printf("widgetbox_vulkan_embedded smoke: %d of %d frames, %d runs, %llu validation messages (%s), "
                "%llu pipelines created in frames, all recorded %s\n",
                frames, iterations, runs, static_cast<unsigned long long>(messages),
                device->validationActive() ? "validation on" : "no validation layer",
                static_cast<unsigned long long>(pipelines), host.allRecorded() ? "yes" : "no");
    if (frames != iterations || runs != 1 || messages != 0 || pipelines != 0 || !host.allRecorded()) return 1;
  }
  // 7. Teardown, in reverse declaration order: the Context, the platform, the wait for the GPU,
  //    the renderer, the host's objects, the device, then SDL.
  ctx.setRenderer(nullptr);
  return 0;
}

}  // namespace

int main() {
  const char* smokeEnv = SDL_getenv("WIDGETBOX_VULKAN_EMBEDDED_SMOKE_ITERATIONS");
  const int iterations = smokeEnv && *smokeEnv ? SDL_atoi(smokeEnv) : 0;
  try {
    return run(iterations);
  } catch (const Unavailable& e) {
    const char* require = SDL_getenv("WB_REQUIRE_GPU");
    const bool fail = require && *require;
    std::fprintf(stderr, "widgetbox_vulkan_embedded: %s (%s)\n", e.what(), fail ? "failing" : "skipping");
    return fail ? 1 : 77;
  } catch (const std::exception& e) {
    std::fprintf(stderr, "widgetbox_vulkan_embedded: %s\n", e.what());
    return 1;
  }
}
