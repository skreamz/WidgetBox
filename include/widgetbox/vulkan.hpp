// Vulkan renderer for WidgetBox (wb::vulkan). Includes <vulkan/vulkan_core.h>.
//
// The library never links or loads the Vulkan loader: the host passes vkGetInstanceProcAddr and
// every function is resolved through it and vkGetDeviceProcAddr. This header does not define
// VK_NO_PROTOTYPES; the host decides whether it uses the loader's prototypes.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <vulkan/vulkan_core.h>

#include "widgetbox/backend.hpp"

namespace wb::vulkan {

namespace detail {
struct FrameData;
struct FramePool;
struct FrameAccess;
}  // namespace detail

// What WidgetBox draws into, declared when the renderer is created or with addTarget.
struct TargetDesc {
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    // Null: dynamic rendering when the device has it enabled, and always usable with renderToImage.
    // Otherwise WidgetBox writes colour attachment 0 of `subpass`; other attachments get a write
    // mask of 0.
    VkRenderPass renderPass = VK_NULL_HANDLE;
    std::uint32_t subpass = 0;
    std::uint32_t colorAttachmentCount = 1;
    // What the host binds under dynamic rendering; never read or written.
    VkFormat depthFormat = VK_FORMAT_UNDEFINED;
    VkFormat stencilFormat = VK_FORMAT_UNDEFINED;
    // What SDR white maps to on float targets (non-finite or <= 0 means 1).
    float sdrWhiteScale = 1.0f;
};

// The host's device, as the renderer uses it. Device::rendererInfo fills one for a Device.
struct RendererCreateInfo {
    PFN_vkGetInstanceProcAddr getInstanceProcAddr = nullptr;
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    // Must support graphics. There is no VkQueue: the renderer never submits in embedded mode.
    std::uint32_t queueFamily = 0;
    // The version the host created the device with, at least 1.1.
    std::uint32_t apiVersion = VK_API_VERSION_1_1;
    // The host enabled dynamic rendering (core 1.3 or VK_KHR_dynamic_rendering).
    bool dynamicRendering = false;
    // 1..8.
    std::uint32_t framesInFlight = 2;
    VkPipelineCache pipelineCache = VK_NULL_HANDLE;
    const VkAllocationCallbacks* allocator = nullptr;
    std::size_t stagingBytesPerSlot = 4u << 20;
    std::vector<TargetDesc> targets{};
};

// One render() snapshot handed from the UI thread to the render thread: copies of every window's
// draw list and the point in the texture-op queue the frame includes. A handle to pooled storage:
// it holds a shared reference to the pool, so it may outlive the renderer (it is then inert) and
// returning it to the pool happens when it is destroyed, on whichever thread does that.
class Frame {
   public:
    Frame() noexcept;
    Frame(Frame&&) noexcept;
    Frame& operator=(Frame&&) noexcept;
    ~Frame();
    Frame(const Frame&) = delete;
    Frame& operator=(const Frame&) = delete;

    // No render() happened since the previous takeFrame (or a default or moved-from Frame).
    bool empty() const;
    // The frame's identity: strictly increases per non-empty takeFrame. 0 when empty.
    std::uint64_t number() const;
    // The last texture op this frame includes; repeats across frames without texture ops.
    std::uint64_t opSequence() const;
    // The windows rendered, in render() order.
    std::span<const WindowId> windows() const;

   private:
    friend struct detail::FrameAccess;
    std::shared_ptr<detail::FramePool> pool_;
    detail::FrameData* data_ = nullptr;  // owned; returned to pool_ on destruction
};

enum class MessageSeverity : std::uint8_t { Info, Warning, Error };

struct DeviceCreateInfo {
    // The loader's entry point (from SDL_Vulkan_GetVkGetInstanceProcAddr, the NDK's libvulkan,
    // MoltenVK, ...). Required.
    PFN_vkGetInstanceProcAddr getInstanceProcAddr = nullptr;
    // Instance extensions the host needs (VK_KHR_surface and its platform's, for a surface). Each
    // must be available, or create fails naming it.
    std::vector<std::string> instanceExtensions{};
    // Enables VK_LAYER_KHRONOS_validation and VK_EXT_debug_utils when they are present (see
    // Device::validationActive).
    bool validation = false;
    // Called with every WARNING and ERROR the debug messenger reports, from any thread.
    std::function<void(MessageSeverity, std::string_view)> onMessage{};
    // Creates the surface the device's queue must present to, once the instance exists.
    std::function<VkSurfaceKHR(VkInstance)> createSurface{};
    // Only a physical device with exactly this name (VkPhysicalDeviceProperties::deviceName).
    std::string preferredDeviceName{};
};

// An instance, a physical device, a logical device and one graphics queue, for hosts that do not
// have their own (tests, examples, standalone apps).
//
// Instance API version: the loader's, capped at 1.3; at least 1.1. Physical device: the first of
// discrete, integrated, virtual and CPU (in that order) at Vulkan 1.1 or later whose name matches
// preferredDeviceName when given, with a graphics queue family that presents to surface() when
// createSurface is set. Enables VK_KHR_swapchain when available, VK_KHR_dynamic_rendering below
// 1.3 when available, the dynamic rendering feature when supported, and the portability
// extensions (MoltenVK) when present.
class Device {
   public:
    // Null on failure, with the reason in *error when given.
    static std::unique_ptr<Device> create(const DeviceCreateInfo& info, std::string* error = nullptr);
    // Waits for the device to be idle, then destroys it, the surface createSurface returned, the
    // debug messenger and the instance.
    ~Device();
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;

    VkInstance instance() const;
    VkPhysicalDevice physicalDevice() const;
    VkDevice device() const;
    std::uint32_t queueFamily() const;
    VkQueue queue() const;
    // The version the device was created with: the lower of the instance's and the device's.
    std::uint32_t apiVersion() const;
    bool dynamicRendering() const;
    std::string_view deviceName() const;
    // The surface createSurface returned, or VK_NULL_HANDLE.
    VkSurfaceKHR surface() const;
    // The validation layer is enabled and its messages reach onMessage and messageCount.
    bool validationActive() const;
    // Messages of at least `atLeast` reported so far (only WARNING and ERROR are reported).
    std::uint64_t messageCount(MessageSeverity atLeast) const;
    // This device as a RendererCreateInfo (no targets).
    RendererCreateInfo rendererInfo(std::uint32_t framesInFlight = 2) const;
    // vkDeviceWaitIdle; false when it fails (a lost device).
    bool waitIdle();

   private:
    struct Impl;
    explicit Device(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

}  // namespace wb::vulkan
