#pragma once
// The Vulkan host's 3D scene: the SceneMesh in one vertex and one index buffer, two pipelines (lit
// vertex colours; the terminal quad sampling the terminal's image) in the scene's own render pass,
// a per-slot dynamic uniform ring (SceneFrame::kCapacity entries of 256 bytes, or the device's
// minUniformBufferOffsetAlignment when larger), and the size-dependent images: the offscreen scene
// colour (blitted to the swapchain, and sampled by WidgetBox's backdrop blur through
// PrepareInfo::scenes) and its depth buffer.
//
// Vulkan's clip space is y down, as game::perspectiveVk is, so Camera::viewProj goes in unflipped
// (the SDL3 host flips y because SDL_GPU's is y up) with a positive viewport height. The image is
// then upright and the world's counter-clockwise faces stay counter-clockwise on screen: the
// pipelines take counter-clockwise as the front face and cull back faces.
#include <cstdint>
#include <memory>
#include <vector>

#include <widgetbox/vulkan.hpp>

#include "core/scene.hpp"

namespace game::host {

// The Vulkan commands the host calls itself, resolved through the loader's vkGetInstanceProcAddr
// (Device::rendererInfo) and vkGetDeviceProcAddr; wb::vulkan resolves its own.
#define GAME_VK_INSTANCE_FNS(X)              \
    X(vkGetDeviceProcAddr)                   \
    X(vkGetPhysicalDeviceMemoryProperties)   \
    X(vkGetPhysicalDeviceProperties)         \
    X(vkGetPhysicalDeviceFormatProperties)   \
    X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR) \
    X(vkGetPhysicalDeviceSurfaceFormatsKHR)
#define GAME_VK_DEVICE_FNS(X)        \
    X(vkCreateBuffer)                \
    X(vkDestroyBuffer)               \
    X(vkGetBufferMemoryRequirements) \
    X(vkBindBufferMemory)            \
    X(vkAllocateMemory)              \
    X(vkFreeMemory)                  \
    X(vkMapMemory)                   \
    X(vkUnmapMemory)                 \
    X(vkCreateImage)                 \
    X(vkDestroyImage)                \
    X(vkGetImageMemoryRequirements)  \
    X(vkBindImageMemory)             \
    X(vkCreateImageView)             \
    X(vkDestroyImageView)            \
    X(vkCreateRenderPass)            \
    X(vkDestroyRenderPass)           \
    X(vkCreateFramebuffer)           \
    X(vkDestroyFramebuffer)          \
    X(vkCreateShaderModule)          \
    X(vkDestroyShaderModule)         \
    X(vkCreateDescriptorSetLayout)   \
    X(vkDestroyDescriptorSetLayout)  \
    X(vkCreatePipelineLayout)        \
    X(vkDestroyPipelineLayout)       \
    X(vkCreateGraphicsPipelines)     \
    X(vkDestroyPipeline)             \
    X(vkCreateDescriptorPool)        \
    X(vkDestroyDescriptorPool)       \
    X(vkAllocateDescriptorSets)      \
    X(vkUpdateDescriptorSets)        \
    X(vkCreateSampler)               \
    X(vkDestroySampler)              \
    X(vkCreateCommandPool)           \
    X(vkDestroyCommandPool)          \
    X(vkResetCommandPool)            \
    X(vkAllocateCommandBuffers)      \
    X(vkBeginCommandBuffer)          \
    X(vkEndCommandBuffer)            \
    X(vkCreateFence)                 \
    X(vkDestroyFence)                \
    X(vkResetFences)                 \
    X(vkWaitForFences)               \
    X(vkCreateSemaphore)             \
    X(vkDestroySemaphore)            \
    X(vkQueueSubmit)                 \
    X(vkCmdBeginRenderPass)          \
    X(vkCmdEndRenderPass)            \
    X(vkCmdBindPipeline)             \
    X(vkCmdBindDescriptorSets)       \
    X(vkCmdBindVertexBuffers)        \
    X(vkCmdBindIndexBuffer)          \
    X(vkCmdSetViewport)              \
    X(vkCmdSetScissor)               \
    X(vkCmdDrawIndexed)              \
    X(vkCmdPipelineBarrier)          \
    X(vkCmdBlitImage)                \
    X(vkCreateSwapchainKHR)          \
    X(vkDestroySwapchainKHR)         \
    X(vkGetSwapchainImagesKHR)       \
    X(vkAcquireNextImageKHR)         \
    X(vkQueuePresentKHR)

#define GAME_VK_MEMBER(name) PFN_##name name = nullptr;
struct VkApi {
    GAME_VK_INSTANCE_FNS(GAME_VK_MEMBER)
    GAME_VK_DEVICE_FNS(GAME_VK_MEMBER)
    // Dynamic rendering (core 1.3 or VK_KHR_dynamic_rendering): null when the device has none.
    PFN_vkCmdBeginRendering vkCmdBeginRendering = nullptr;
    PFN_vkCmdEndRendering vkCmdEndRendering = nullptr;

    // Throws std::runtime_error naming a missing function.
    explicit VkApi(const wb::vulkan::Device& dev);
};
#undef GAME_VK_MEMBER

// Throws std::runtime_error naming the call when r is not VK_SUCCESS.
void vkCheck(VkResult r, const char* what);

// A device-local 2D image with its memory and view.
struct VkHostImage {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkExtent2D extent{};
};
VkHostImage makeVkImage(const VkApi& vk, const wb::vulkan::Device& dev, VkFormat format, VkExtent2D extent,
                        VkImageUsageFlags usage, VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT);
void destroyVkImage(const VkApi& vk, VkDevice d, VkHostImage& image);

class SceneRendererVk {
public:
    // Builds everything but the size-dependent images (resize() makes those): the render pass,
    // both pipelines (shaders/scene_vk.vert.spv, scene.frag.spv and scene_tex_vk.frag.spv), the
    // uploaded mesh, the uniform ring and one descriptor set per slot. `format` is the scene
    // colour's (a non-sRGB format: WidgetBox samples it as sRGB-encoded values). Null, with the
    // reason logged, on failure.
    static std::unique_ptr<SceneRendererVk> create(wb::vulkan::Device& dev, VkFormat format,
                                                   const SceneMesh& mesh, std::uint32_t framesInFlight);
    ~SceneRendererVk();
    SceneRendererVk(const SceneRendererVk&) = delete;
    SceneRendererVk& operator=(const SceneRendererVk&) = delete;

    // Re-creates the scene colour, the depth buffer and the framebuffer only when the size changed,
    // after waiting for the device to be idle (outside any command buffer). False when they could
    // not be created.
    bool resize(VkExtent2D size);
    // The scene pass into sceneView()'s image (cleared, depth-tested), for frame-in-flight `slot`
    // (whose earlier GPU work has completed). The image is left in TRANSFER_SRC_OPTIMAL.
    // `terminalView` (in SHADER_READ_ONLY_OPTIMAL) is sampled by the terminal quad; null leaves
    // the quad out.
    void record(VkCommandBuffer cmd, std::uint32_t slot, const SceneFrame& frame, VkImageView terminalView);
    // The terminal's image was re-created (the device is idle): every slot's set is rewritten on
    // its next record(), even if the new view has the old view's handle.
    void forgetTerminal() { setTerminal_.assign(setTerminal_.size(), VK_NULL_HANDLE); }

    VkImage sceneImage() const { return color_.image; }
    VkImageView sceneView() const { return color_.view; }
    VkExtent2D extent() const { return color_.extent; }
    VkFormat colorFormat() const { return colorFormat_; }
    // How many times resize() re-created the images (the first creation included).
    std::uint64_t recreations() const { return recreations_; }

private:
    SceneRendererVk(wb::vulkan::Device& dev, VkFormat format, std::uint32_t framesInFlight);
    bool build(const SceneMesh& mesh);
    void releaseImages();

    struct Buffer {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        void* mapped = nullptr;
    };
    Buffer makeBuffer(VkBufferUsageFlags usage, VkDeviceSize size);
    void destroyBuffer(Buffer& b);

    wb::vulkan::Device& dev_;
    VkDevice d_;
    VkApi vk_;
    VkFormat colorFormat_;
    VkFormat depthFormat_ = VK_FORMAT_D16_UNORM;
    std::uint32_t framesInFlight_;
    VkRenderPass renderPass_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout setLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout_ = VK_NULL_HANDLE;
    VkPipeline lit_ = VK_NULL_HANDLE;
    VkPipeline textured_ = VK_NULL_HANDLE;
    VkSampler sampler_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> sets_;
    std::vector<VkImageView> setTerminal_;  // the terminal view each slot's set holds
    Buffer vertices_, indices_, uniforms_;
    VkDeviceSize stride_ = 256;     // one draw's uniform entry
    VkDeviceSize slotBytes_ = 0;    // SceneFrame::kCapacity entries
    VkHostImage color_, depth_;
    VkFramebuffer framebuffer_ = VK_NULL_HANDLE;
    std::uint64_t recreations_ = 0;
};

}  // namespace game::host
