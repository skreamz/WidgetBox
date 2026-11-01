#pragma once

// The Vulkan functions wb::vulkan calls, resolved through the host's vkGetInstanceProcAddr and
// then vkGetDeviceProcAddr. The module compiles with VK_NO_PROTOTYPES: nothing references a
// loader symbol, so the library never links or loads the loader.

#include <string>

#include <vulkan/vulkan_core.h>

// Global commands, resolved with a null instance.
#define WB_VK_GLOBAL_FNS(X)                   \
  X(vkCreateInstance)                         \
  X(vkEnumerateInstanceExtensionProperties)   \
  X(vkEnumerateInstanceLayerProperties)

// Instance commands every Vulkan 1.1 instance has.
#define WB_VK_INSTANCE_FNS(X)                    \
  X(vkDestroyInstance)                           \
  X(vkEnumeratePhysicalDevices)                  \
  X(vkGetPhysicalDeviceProperties)               \
  X(vkGetPhysicalDeviceQueueFamilyProperties)    \
  X(vkGetPhysicalDeviceMemoryProperties)         \
  X(vkGetPhysicalDeviceFormatProperties)         \
  X(vkGetPhysicalDeviceFeatures2)                \
  X(vkEnumerateDeviceExtensionProperties)        \
  X(vkCreateDevice)                              \
  X(vkGetDeviceProcAddr)

// Instance commands of extensions (VK_EXT_debug_utils, VK_KHR_surface), null when absent.
#define WB_VK_INSTANCE_OPTIONAL_FNS(X)              \
  X(vkCreateDebugUtilsMessengerEXT)                 \
  X(vkDestroyDebugUtilsMessengerEXT)                \
  X(vkDestroySurfaceKHR)                            \
  X(vkGetPhysicalDeviceSurfaceSupportKHR)           \
  X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR)      \
  X(vkGetPhysicalDeviceSurfaceFormatsKHR)           \
  X(vkGetPhysicalDeviceSurfacePresentModesKHR)

// Device commands of Vulkan 1.1.
#define WB_VK_DEVICE_FNS(X)               \
  X(vkDestroyDevice)                      \
  X(vkGetDeviceQueue)                     \
  X(vkDeviceWaitIdle)                     \
  X(vkQueueSubmit)                        \
  X(vkQueueWaitIdle)                      \
  X(vkCreateCommandPool)                  \
  X(vkDestroyCommandPool)                 \
  X(vkResetCommandPool)                   \
  X(vkAllocateCommandBuffers)             \
  X(vkFreeCommandBuffers)                 \
  X(vkBeginCommandBuffer)                 \
  X(vkEndCommandBuffer)                   \
  X(vkCreateFence)                        \
  X(vkDestroyFence)                       \
  X(vkWaitForFences)                      \
  X(vkResetFences)                        \
  X(vkCreateSemaphore)                    \
  X(vkDestroySemaphore)                   \
  X(vkAllocateMemory)                     \
  X(vkFreeMemory)                         \
  X(vkMapMemory)                          \
  X(vkUnmapMemory)                        \
  X(vkFlushMappedMemoryRanges)            \
  X(vkCreateBuffer)                       \
  X(vkDestroyBuffer)                      \
  X(vkGetBufferMemoryRequirements)        \
  X(vkBindBufferMemory)                   \
  X(vkCreateImage)                        \
  X(vkDestroyImage)                       \
  X(vkGetImageMemoryRequirements)         \
  X(vkBindImageMemory)                    \
  X(vkCreateImageView)                    \
  X(vkDestroyImageView)                   \
  X(vkCreateSampler)                      \
  X(vkDestroySampler)                     \
  X(vkCreateShaderModule)                 \
  X(vkDestroyShaderModule)                \
  X(vkCreateDescriptorSetLayout)          \
  X(vkDestroyDescriptorSetLayout)         \
  X(vkCreatePipelineLayout)               \
  X(vkDestroyPipelineLayout)              \
  X(vkCreateGraphicsPipelines)            \
  X(vkDestroyPipeline)                    \
  X(vkCreateDescriptorPool)               \
  X(vkDestroyDescriptorPool)              \
  X(vkAllocateDescriptorSets)             \
  X(vkFreeDescriptorSets)                 \
  X(vkUpdateDescriptorSets)               \
  X(vkCreateRenderPass)                   \
  X(vkDestroyRenderPass)                  \
  X(vkCreateFramebuffer)                  \
  X(vkDestroyFramebuffer)                 \
  X(vkCmdPipelineBarrier)                 \
  X(vkCmdCopyBufferToImage)               \
  X(vkCmdCopyImageToBuffer)               \
  X(vkCmdClearColorImage)                 \
  X(vkCmdBeginRenderPass)                 \
  X(vkCmdEndRenderPass)                   \
  X(vkCmdClearAttachments)                \
  X(vkCmdBindPipeline)                    \
  X(vkCmdBindDescriptorSets)              \
  X(vkCmdBindVertexBuffers)               \
  X(vkCmdBindIndexBuffer)                 \
  X(vkCmdSetViewport)                     \
  X(vkCmdSetScissor)                      \
  X(vkCmdDrawIndexed)

// Device commands of VK_KHR_swapchain, null when it is not enabled.
#define WB_VK_DEVICE_OPTIONAL_FNS(X)   \
  X(vkCreateSwapchainKHR)              \
  X(vkDestroySwapchainKHR)             \
  X(vkGetSwapchainImagesKHR)           \
  X(vkAcquireNextImageKHR)             \
  X(vkQueuePresentKHR)

// Dynamic rendering: the core name on a 1.3 device, else the VK_KHR_dynamic_rendering name; null
// when neither resolves.
#define WB_VK_DEVICE_PROMOTED_FNS(X)                  \
  X(vkCmdBeginRendering, vkCmdBeginRenderingKHR)      \
  X(vkCmdEndRendering, vkCmdEndRenderingKHR)

namespace wb::vulkan::detail {

#define WB_VK_MEMBER(name) PFN_##name name = nullptr;
#define WB_VK_PROMOTED_MEMBER(name, khr) PFN_##name name = nullptr;

struct InstanceFns {
  PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr = nullptr;
  WB_VK_GLOBAL_FNS(WB_VK_MEMBER)
  // Null on a Vulkan 1.0 loader.
  PFN_vkEnumerateInstanceVersion vkEnumerateInstanceVersion = nullptr;
  WB_VK_INSTANCE_FNS(WB_VK_MEMBER)
  WB_VK_INSTANCE_OPTIONAL_FNS(WB_VK_MEMBER)
};

struct DeviceFns {
  WB_VK_DEVICE_FNS(WB_VK_MEMBER)
  WB_VK_DEVICE_OPTIONAL_FNS(WB_VK_MEMBER)
  WB_VK_DEVICE_PROMOTED_FNS(WB_VK_PROMOTED_MEMBER)
};

#undef WB_VK_MEMBER
#undef WB_VK_PROMOTED_MEMBER

// Resets `fns`, then loads the global commands through `getInstanceProcAddr` and, when `instance`
// is not null, the instance commands too. False when getInstanceProcAddr is null or a required
// command does not resolve, with `error` naming it.
bool loadInstance(PFN_vkGetInstanceProcAddr getInstanceProcAddr, VkInstance instance, InstanceFns& fns,
                  std::string& error);

// Resets `fns`, then loads the device commands through instance.vkGetDeviceProcAddr. False when a
// required command does not resolve, with `error` naming it.
bool loadDevice(const InstanceFns& instance, VkDevice device, DeviceFns& fns, std::string& error);

}  // namespace wb::vulkan::detail
