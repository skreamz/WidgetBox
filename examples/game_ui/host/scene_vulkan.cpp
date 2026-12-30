#include "host/scene_vulkan.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include <SDL3/SDL_log.h>

#include <widgetbox/sdl3.hpp>
#include <widgetbox/vulkan.hpp>

namespace game::host {

namespace {

// The Vulkan commands the scene calls, resolved through the loader's vkGetInstanceProcAddr
// (Device::rendererInfo) and vkGetDeviceProcAddr; wb::vulkan resolves its own.
#define GAME_VK_INSTANCE_FNS(X)            \
    X(vkGetDeviceProcAddr)                 \
    X(vkGetPhysicalDeviceMemoryProperties) \
    X(vkGetPhysicalDeviceProperties)       \
    X(vkGetPhysicalDeviceFormatProperties)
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
    X(vkCmdBeginRenderPass)          \
    X(vkCmdEndRenderPass)            \
    X(vkCmdBindPipeline)             \
    X(vkCmdBindDescriptorSets)       \
    X(vkCmdBindVertexBuffers)        \
    X(vkCmdBindIndexBuffer)          \
    X(vkCmdSetViewport)              \
    X(vkCmdSetScissor)               \
    X(vkCmdDrawIndexed)

#define GAME_VK_MEMBER(name) PFN_##name name = nullptr;
struct VkApi {
    GAME_VK_INSTANCE_FNS(GAME_VK_MEMBER)
    GAME_VK_DEVICE_FNS(GAME_VK_MEMBER)

    // Throws std::runtime_error naming a missing function.
    explicit VkApi(const wb::vulkan::Device& dev);
};
#undef GAME_VK_MEMBER

// The 160-byte std140 block of the scene shaders (scene_common.glsl).
struct SceneUniforms {
    float viewProj[16];
    float model[16];
    float tint[4];
    float lightDir[4];
};
static_assert(sizeof(SceneUniforms) == 160);

constexpr VkDeviceSize kEntryBytes = 256;

std::uint32_t memoryType(const VkApi& vk, const wb::vulkan::Device& dev, std::uint32_t bits,
                         VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties props{};
    vk.vkGetPhysicalDeviceMemoryProperties(dev.physicalDevice(), &props);
    for (std::uint32_t i = 0; i < props.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (props.memoryTypes[i].propertyFlags & want) == want) return i;
    throw std::runtime_error("no suitable memory type");
}

VkShaderModule loadShader(const VkApi& vk, VkDevice d, const char* name) {
    const std::string path = std::string("shaders/") + name + ".spv";
    const std::optional<std::string> code = wb::sdl3::readFile(path);
    if (!code || code->empty() || code->size() % 4 != 0) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "game-ui: cannot read %s", path.c_str());
        return VK_NULL_HANDLE;
    }
    // A copy into 32-bit words: the file's bytes carry no alignment promise.
    std::vector<std::uint32_t> words(code->size() / 4);
    std::memcpy(words.data(), code->data(), code->size());
    VkShaderModuleCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    ci.codeSize = code->size();
    ci.pCode = words.data();
    VkShaderModule m = VK_NULL_HANDLE;
    if (vk.vkCreateShaderModule(d, &ci, nullptr, &m) != VK_SUCCESS) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "game-ui: %s: vkCreateShaderModule failed", path.c_str());
        return VK_NULL_HANDLE;
    }
    return m;
}

bool depthUsable(const VkApi& vk, const wb::vulkan::Device& dev, VkFormat f) {
    VkFormatProperties props{};
    vk.vkGetPhysicalDeviceFormatProperties(dev.physicalDevice(), f, &props);
    return (props.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0;
}

// Throws std::runtime_error naming the call when r is not VK_SUCCESS.
void vkCheck(VkResult r, const char* what) {
    if (r != VK_SUCCESS) throw std::runtime_error(std::string(what) + " failed (VkResult " + std::to_string(r) + ")");
}

VkApi::VkApi(const wb::vulkan::Device& dev) {
    const PFN_vkGetInstanceProcAddr gipa = dev.rendererInfo().getInstanceProcAddr;
#define GAME_VK_LOAD_INSTANCE(name)                                             \
    name = reinterpret_cast<PFN_##name>(gipa(dev.instance(), #name));           \
    if (!name) throw std::runtime_error("missing " #name);
#define GAME_VK_LOAD_DEVICE(name)                                               \
    name = reinterpret_cast<PFN_##name>(vkGetDeviceProcAddr(dev.device(), #name)); \
    if (!name) throw std::runtime_error("missing " #name);
    GAME_VK_INSTANCE_FNS(GAME_VK_LOAD_INSTANCE)
    GAME_VK_DEVICE_FNS(GAME_VK_LOAD_DEVICE)
#undef GAME_VK_LOAD_INSTANCE
#undef GAME_VK_LOAD_DEVICE
}

// The SceneMesh in one vertex and one index buffer, two pipelines (lit vertex colours; the terminal
// quad sampling the terminal's image) in the scene's own render pass, a per-slot dynamic uniform ring
// (SceneFrame::kCapacity entries of 256 bytes, or the device's minUniformBufferOffsetAlignment when
// larger) and the depth buffer, made on one VkDevice.
//
// Vulkan's clip space is y down, as game::perspectiveVk is, so Camera::viewProj goes in unflipped
// (the SDL_GPU scene flips y because SDL_GPU's is y up) with a positive viewport height. The image is
// then upright and the world's counter-clockwise faces stay counter-clockwise on screen: the
// pipelines take counter-clockwise as the front face and cull back faces.
class SceneVulkan {
public:
    // Everything but the depth buffer. Throws std::runtime_error when that fails.
    SceneVulkan(wb::vulkan::Device& dev, std::uint32_t framesInFlight, SceneView& view)
        : dev_(dev), d_(dev.device()), vk_(dev), view_(view), slots_(framesInFlight) {
        try {
            build();
        } catch (...) {
            release();
            throw;
        }
    }
    ~SceneVulkan() { release(); }
    SceneVulkan(const SceneVulkan&) = delete;
    SceneVulkan& operator=(const SceneVulkan&) = delete;

    // The depth buffer, made anew when the size changed, once the GPU is done with the old one.
    // Without one (logged) nothing is drawn.
    void resize(wb::vulkan::Presenter& presenter, VkExtent2D size);
    // Clears `scene.image` and draws the world as it is now, for the frame-in-flight
    // `scene.slot`, whose earlier GPU work has completed.
    void record(const wb::vulkan::SceneFrame& scene);

private:
    struct Buffer {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        void* mapped = nullptr;
    };
    struct Slot {
        // Both hold the uniforms, `textured` also the terminal: only the terminal quad binds that one, so
        // no frame without the terminal uses an image that is gone.
        VkDescriptorSet lit = VK_NULL_HANDLE, textured = VK_NULL_HANDLE;
        VkFramebuffer framebuffer = VK_NULL_HANDLE;
    };
    void build();
    void release();
    void makeDepth(VkExtent2D size);
    void destroyDepth();
    void makeBuffer(Buffer& b, VkBufferUsageFlags usage, VkDeviceSize size);
    void destroyBuffer(Buffer& b);

    wb::vulkan::Device& dev_;
    VkDevice d_;
    VkApi vk_;
    SceneView& view_;
    SceneFrame frame_;
    VkFormat depthFormat_ = VK_FORMAT_D16_UNORM;
    VkRenderPass renderPass_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout setLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout_ = VK_NULL_HANDLE;
    VkPipeline lit_ = VK_NULL_HANDLE;
    VkPipeline textured_ = VK_NULL_HANDLE;
    VkSampler sampler_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    std::vector<Slot> slots_;
    Buffer vertices_, indices_, uniforms_;
    VkDeviceSize stride_ = kEntryBytes;  // one draw's uniform entry
    VkDeviceSize slotBytes_ = 0;         // SceneFrame::kCapacity entries
    VkImage depth_ = VK_NULL_HANDLE;
    VkDeviceMemory depthMemory_ = VK_NULL_HANDLE;
    VkImageView depthView_ = VK_NULL_HANDLE;
    VkExtent2D depthExtent_{};
};

void SceneVulkan::makeDepth(VkExtent2D size) {
    VkImageCreateInfo ii{};
    ii.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ii.imageType = VK_IMAGE_TYPE_2D;
    ii.format = depthFormat_;
    ii.extent = {size.width, size.height, 1};
    ii.mipLevels = 1;
    ii.arrayLayers = 1;
    ii.samples = VK_SAMPLE_COUNT_1_BIT;
    ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    ii.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    vkCheck(vk_.vkCreateImage(d_, &ii, nullptr, &depth_), "vkCreateImage");
    VkMemoryRequirements req{};
    vk_.vkGetImageMemoryRequirements(d_, depth_, &req);
    VkMemoryAllocateInfo ai{};
    ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = memoryType(vk_, dev_, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    vkCheck(vk_.vkAllocateMemory(d_, &ai, nullptr, &depthMemory_), "vkAllocateMemory");
    vkCheck(vk_.vkBindImageMemory(d_, depth_, depthMemory_, 0), "vkBindImageMemory");
    VkImageViewCreateInfo vi{};
    vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    vi.image = depth_;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = depthFormat_;
    vi.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
    vkCheck(vk_.vkCreateImageView(d_, &vi, nullptr, &depthView_), "vkCreateImageView");
    depthExtent_ = size;
}

void SceneVulkan::destroyDepth() {
    if (depthView_) vk_.vkDestroyImageView(d_, depthView_, nullptr);
    if (depth_) vk_.vkDestroyImage(d_, depth_, nullptr);
    if (depthMemory_) vk_.vkFreeMemory(d_, depthMemory_, nullptr);
    depthView_ = VK_NULL_HANDLE;
    depth_ = VK_NULL_HANDLE;
    depthMemory_ = VK_NULL_HANDLE;
    depthExtent_ = {};
}

void SceneVulkan::makeBuffer(Buffer& b, VkBufferUsageFlags usage, VkDeviceSize size) {
    VkBufferCreateInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bi.size = size;
    bi.usage = usage;
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    vkCheck(vk_.vkCreateBuffer(d_, &bi, nullptr, &b.buffer), "vkCreateBuffer");
    VkMemoryRequirements req{};
    vk_.vkGetBufferMemoryRequirements(d_, b.buffer, &req);
    VkMemoryAllocateInfo ai{};
    ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    ai.allocationSize = req.size;
    // Host-visible and coherent: written by the CPU (once for the mesh, per frame for the
    // uniforms) and never flushed.
    ai.memoryTypeIndex = memoryType(vk_, dev_, req.memoryTypeBits,
                                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    vkCheck(vk_.vkAllocateMemory(d_, &ai, nullptr, &b.memory), "vkAllocateMemory");
    vkCheck(vk_.vkBindBufferMemory(d_, b.buffer, b.memory, 0), "vkBindBufferMemory");
    vkCheck(vk_.vkMapMemory(d_, b.memory, 0, VK_WHOLE_SIZE, 0, &b.mapped), "vkMapMemory");
}

void SceneVulkan::destroyBuffer(Buffer& b) {
    if (b.mapped) vk_.vkUnmapMemory(d_, b.memory);
    if (b.buffer) vk_.vkDestroyBuffer(d_, b.buffer, nullptr);
    if (b.memory) vk_.vkFreeMemory(d_, b.memory, nullptr);
    b = {};
}

void SceneVulkan::build() {
    for (const VkFormat f : {VK_FORMAT_D32_SFLOAT, VK_FORMAT_X8_D24_UNORM_PACK32, VK_FORMAT_D16_UNORM}) {
        if (depthUsable(vk_, dev_, f)) {
            depthFormat_ = f;
            break;
        }
    }

    // The render pass: colour cleared to the sky and left in the layout it came in, depth cleared.
    std::array<VkAttachmentDescription, 2> attachments{};
    attachments[0].format = wb::vulkan::Presenter::kSceneFormat;
    attachments[0].samples = VK_SAMPLE_COUNT_1_BIT;
    attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachments[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[0].initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    attachments[0].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    attachments[1] = attachments[0];
    attachments[1].format = depthFormat_;
    attachments[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    attachments[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    const VkAttachmentReference colorRef{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    const VkAttachmentReference depthRef{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &colorRef;
    subpass.pDepthStencilAttachment = &depthRef;
    // The colour image comes ready for COLOR_ATTACHMENT_OUTPUT (wb::vulkan::Scene), and what is
    // written here is made visible to the UI by the Presenter. The depth buffer is shared by the
    // slots, so the previous frame's use of it finishes first.
    VkSubpassDependency dep{};
    dep.srcSubpass = VK_SUBPASS_EXTERNAL;
    dep.dstSubpass = 0;
    dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    dep.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                       VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    VkRenderPassCreateInfo rp{};
    rp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    rp.attachmentCount = static_cast<std::uint32_t>(attachments.size());
    rp.pAttachments = attachments.data();
    rp.subpassCount = 1;
    rp.pSubpasses = &subpass;
    rp.dependencyCount = 1;
    rp.pDependencies = &dep;
    vkCheck(vk_.vkCreateRenderPass(d_, &rp, nullptr, &renderPass_), "vkCreateRenderPass");

    // Set 0: binding 0 the dynamic uniform block, binding 1 the terminal's image.
    std::array<VkDescriptorSetLayoutBinding, 2> bindings{};
    bindings[0].binding = 0;
    bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    bindings[0].descriptorCount = 1;
    bindings[0].stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    bindings[1].binding = 1;
    bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[1].descriptorCount = 1;
    bindings[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo sl{};
    sl.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    sl.bindingCount = static_cast<std::uint32_t>(bindings.size());
    sl.pBindings = bindings.data();
    vkCheck(vk_.vkCreateDescriptorSetLayout(d_, &sl, nullptr, &setLayout_), "vkCreateDescriptorSetLayout");
    VkPipelineLayoutCreateInfo pl{};
    pl.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &setLayout_;
    vkCheck(vk_.vkCreatePipelineLayout(d_, &pl, nullptr, &pipelineLayout_), "vkCreatePipelineLayout");

    // Both pipelines.
    const VkShaderModule vert = loadShader(vk_, d_, "scene_vk.vert");
    const VkShaderModule frag = loadShader(vk_, d_, "scene.frag");
    const VkShaderModule fragTex = loadShader(vk_, d_, "scene_tex_vk.frag");
    bool ok = vert && frag && fragTex;
    if (ok) {
        std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
        stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = vert;
        stages[0].pName = "main";
        stages[1] = stages[0];
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = frag;
        const VkVertexInputBindingDescription vb{0, sizeof(SceneVertex), VK_VERTEX_INPUT_RATE_VERTEX};
        const std::array<VkVertexInputAttributeDescription, 4> attrs{{
            {0, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<std::uint32_t>(offsetof(SceneVertex, pos))},
            {1, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<std::uint32_t>(offsetof(SceneVertex, normal))},
            {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, static_cast<std::uint32_t>(offsetof(SceneVertex, color))},
            {3, 0, VK_FORMAT_R32G32_SFLOAT, static_cast<std::uint32_t>(offsetof(SceneVertex, uv))},
        }};
        VkPipelineVertexInputStateCreateInfo vi{};
        vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
        vi.vertexBindingDescriptionCount = 1;
        vi.pVertexBindingDescriptions = &vb;
        vi.vertexAttributeDescriptionCount = static_cast<std::uint32_t>(attrs.size());
        vi.pVertexAttributeDescriptions = attrs.data();
        VkPipelineInputAssemblyStateCreateInfo ia{};
        ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo vp{};
        vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        vp.viewportCount = 1;
        vp.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo rs{};
        rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        rs.polygonMode = VK_POLYGON_MODE_FILL;
        rs.cullMode = VK_CULL_MODE_BACK_BIT;
        // perspectiveVk's y-down clip space, drawn with a positive viewport height, keeps the
        // image upright and the world's counter-clockwise faces counter-clockwise (verified on
        // screen: with clockwise, the ground and the crates' outsides are culled).
        rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rs.lineWidth = 1;
        VkPipelineMultisampleStateCreateInfo ms{};
        ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineDepthStencilStateCreateInfo ds{};
        ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
        ds.depthTestEnable = VK_TRUE;
        ds.depthWriteEnable = VK_TRUE;
        ds.depthCompareOp = VK_COMPARE_OP_LESS;
        VkPipelineColorBlendAttachmentState blend{};
        blend.colorWriteMask =
            VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        VkPipelineColorBlendStateCreateInfo cb{};
        cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        cb.attachmentCount = 1;
        cb.pAttachments = &blend;
        const std::array<VkDynamicState, 2> dynamic{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dy{};
        dy.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
        dy.dynamicStateCount = static_cast<std::uint32_t>(dynamic.size());
        dy.pDynamicStates = dynamic.data();
        VkGraphicsPipelineCreateInfo pi{};
        pi.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        pi.stageCount = static_cast<std::uint32_t>(stages.size());
        pi.pStages = stages.data();
        pi.pVertexInputState = &vi;
        pi.pInputAssemblyState = &ia;
        pi.pViewportState = &vp;
        pi.pRasterizationState = &rs;
        pi.pMultisampleState = &ms;
        pi.pDepthStencilState = &ds;
        pi.pColorBlendState = &cb;
        pi.pDynamicState = &dy;
        pi.layout = pipelineLayout_;
        pi.renderPass = renderPass_;
        pi.subpass = 0;
        ok = vk_.vkCreateGraphicsPipelines(d_, VK_NULL_HANDLE, 1, &pi, nullptr, &lit_) == VK_SUCCESS;
        stages[1].module = fragTex;
        ok = ok && vk_.vkCreateGraphicsPipelines(d_, VK_NULL_HANDLE, 1, &pi, nullptr, &textured_) == VK_SUCCESS;
    }
    // A pipeline keeps what it needs of its shaders.
    if (vert) vk_.vkDestroyShaderModule(d_, vert, nullptr);
    if (frag) vk_.vkDestroyShaderModule(d_, frag, nullptr);
    if (fragTex) vk_.vkDestroyShaderModule(d_, fragTex, nullptr);
    if (!ok) throw std::runtime_error("the scene's shaders or pipelines could not be made");

    VkSamplerCreateInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    si.magFilter = VK_FILTER_LINEAR;
    si.minFilter = VK_FILTER_LINEAR;
    si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.maxLod = 0;
    vkCheck(vk_.vkCreateSampler(d_, &si, nullptr, &sampler_), "vkCreateSampler");

    // The mesh, written once.
    const SceneMesh& mesh = view_.mesh;
    const VkDeviceSize vertexBytes = mesh.vertices.size() * sizeof(SceneVertex);
    const VkDeviceSize indexBytes = mesh.indices.size() * sizeof(std::uint32_t);
    makeBuffer(vertices_, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vertexBytes);
    std::memcpy(vertices_.mapped, mesh.vertices.data(), static_cast<std::size_t>(vertexBytes));
    makeBuffer(indices_, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, indexBytes);
    std::memcpy(indices_.mapped, mesh.indices.data(), static_cast<std::size_t>(indexBytes));

    const auto slotCount = static_cast<std::uint32_t>(slots_.size());
    // The uniform ring: per slot, one 256-byte-aligned entry per draw SceneFrame can hold.
    VkPhysicalDeviceProperties props{};
    vk_.vkGetPhysicalDeviceProperties(dev_.physicalDevice(), &props);
    stride_ = std::max(kEntryBytes, props.limits.minUniformBufferOffsetAlignment);
    slotBytes_ = stride_ * SceneFrame::kCapacity;
    makeBuffer(uniforms_, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, slotBytes_ * slotCount);

    // Two descriptor sets per slot: binding 0 is the slot's part of the ring (the draw's entry is
    // the dynamic offset), binding 1 the terminal (written in record(), in `textured` only).
    const std::uint32_t setCount = slotCount * 2;
    const std::array<VkDescriptorPoolSize, 2> sizes{{
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, setCount},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, setCount},
    }};
    VkDescriptorPoolCreateInfo dp{};
    dp.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    dp.maxSets = setCount;
    dp.poolSizeCount = static_cast<std::uint32_t>(sizes.size());
    dp.pPoolSizes = sizes.data();
    vkCheck(vk_.vkCreateDescriptorPool(d_, &dp, nullptr, &pool_), "vkCreateDescriptorPool");
    const std::vector<VkDescriptorSetLayout> layouts(setCount, setLayout_);
    std::vector<VkDescriptorSet> sets(setCount);
    VkDescriptorSetAllocateInfo da{};
    da.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    da.descriptorPool = pool_;
    da.descriptorSetCount = setCount;
    da.pSetLayouts = layouts.data();
    vkCheck(vk_.vkAllocateDescriptorSets(d_, &da, sets.data()), "vkAllocateDescriptorSets");
    for (std::uint32_t s = 0; s < setCount; ++s) {
        Slot& slot = slots_[s / 2];
        (s % 2 == 0 ? slot.lit : slot.textured) = sets[s];
        const VkDescriptorBufferInfo bi{uniforms_.buffer, slotBytes_ * (s / 2), sizeof(SceneUniforms)};
        VkWriteDescriptorSet w{};
        w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w.dstSet = sets[s];
        w.dstBinding = 0;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        w.pBufferInfo = &bi;
        vk_.vkUpdateDescriptorSets(d_, 1, &w, 0, nullptr);
    }
}

void SceneVulkan::release() {
    for (const Slot& slot : slots_)
        if (slot.framebuffer) vk_.vkDestroyFramebuffer(d_, slot.framebuffer, nullptr);
    destroyDepth();
    if (pool_) vk_.vkDestroyDescriptorPool(d_, pool_, nullptr);
    if (lit_) vk_.vkDestroyPipeline(d_, lit_, nullptr);
    if (textured_) vk_.vkDestroyPipeline(d_, textured_, nullptr);
    if (pipelineLayout_) vk_.vkDestroyPipelineLayout(d_, pipelineLayout_, nullptr);
    if (setLayout_) vk_.vkDestroyDescriptorSetLayout(d_, setLayout_, nullptr);
    if (renderPass_) vk_.vkDestroyRenderPass(d_, renderPass_, nullptr);
    if (sampler_) vk_.vkDestroySampler(d_, sampler_, nullptr);
    destroyBuffer(vertices_);
    destroyBuffer(indices_);
    destroyBuffer(uniforms_);
}

void SceneVulkan::resize(wb::vulkan::Presenter& presenter, VkExtent2D size) {
    if (depthView_ && size.width == depthExtent_.width && size.height == depthExtent_.height) return;
    presenter.waitIdle();
    destroyDepth();
    try {
        makeDepth(size);
    } catch (const std::exception& e) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "game-ui: scene depth %ux%u: %s", size.width, size.height, e.what());
        destroyDepth();
        return;
    }
    ++view_.resizes;
}

void SceneVulkan::record(const wb::vulkan::SceneFrame& scene) {
    if (!depthView_) return;
    Slot& slot = slots_.at(scene.slot);
    // This frame's image and terminal, whatever they are: a new one may have an old one's handle, so
    // the slot's framebuffer and set are made for every frame.
    if (slot.framebuffer) vk_.vkDestroyFramebuffer(d_, slot.framebuffer, nullptr);
    slot.framebuffer = VK_NULL_HANDLE;
    const std::array<VkImageView, 2> views{scene.view, depthView_};
    VkFramebufferCreateInfo fi{};
    fi.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    fi.renderPass = renderPass_;
    fi.attachmentCount = static_cast<std::uint32_t>(views.size());
    fi.pAttachments = views.data();
    fi.width = scene.extent.width;
    fi.height = scene.extent.height;
    fi.layers = 1;
    if (vk_.vkCreateFramebuffer(d_, &fi, nullptr, &slot.framebuffer) != VK_SUCCESS) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "game-ui: the scene's vkCreateFramebuffer failed");
        return;
    }
    const wb::vulkan::WorldImage terminal =
        view_.terminal ? scene.presenter.worldTexture(*view_.terminal) : wb::vulkan::WorldImage{};
    if (terminal.view) {
        const VkDescriptorImageInfo ii{sampler_, terminal.view, terminal.layout};
        VkWriteDescriptorSet w{};
        w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w.dstSet = slot.textured;
        w.dstBinding = 1;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w.pImageInfo = &ii;
        vk_.vkUpdateDescriptorSets(d_, 1, &w, 0, nullptr);
    }
    ++view_.drawn;
    view_.width = scene.extent.width;
    view_.height = scene.extent.height;
    view_.terminalSampled = terminal.view != VK_NULL_HANDLE;
    view_.terminalPixels = wb::Size{static_cast<float>(terminal.extent.width), static_cast<float>(terminal.extent.height)};
    frame_.build(view_.world, view_.mesh,
                 {static_cast<float>(scene.extent.width), static_cast<float>(scene.extent.height)});

    std::array<VkClearValue, 2> clears{};
    clears[0].color = {{0.42f, 0.55f, 0.68f, 1}};  // the sky
    clears[1].depthStencil = {1, 0};
    VkRenderPassBeginInfo rp{};
    rp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    rp.renderPass = renderPass_;
    rp.framebuffer = slot.framebuffer;
    rp.renderArea = {{0, 0}, scene.extent};
    rp.clearValueCount = static_cast<std::uint32_t>(clears.size());
    rp.pClearValues = clears.data();
    vk_.vkCmdBeginRenderPass(scene.cmd, &rp, VK_SUBPASS_CONTENTS_INLINE);
    const VkViewport viewport{0, 0, static_cast<float>(scene.extent.width),
                              static_cast<float>(scene.extent.height), 0, 1};
    vk_.vkCmdSetViewport(scene.cmd, 0, 1, &viewport);
    const VkRect2D scissor{{0, 0}, scene.extent};
    vk_.vkCmdSetScissor(scene.cmd, 0, 1, &scissor);
    const VkDeviceSize zero = 0;
    vk_.vkCmdBindVertexBuffers(scene.cmd, 0, 1, &vertices_.buffer, &zero);
    vk_.vkCmdBindIndexBuffer(scene.cmd, indices_.buffer, 0, VK_INDEX_TYPE_UINT32);

    SceneUniforms u{};
    std::memcpy(u.viewProj, frame_.viewProj.m, sizeof u.viewProj);  // Vulkan clip space: unflipped
    u.lightDir[0] = frame_.lightDir.x;
    u.lightDir[1] = frame_.lightDir.y;
    u.lightDir[2] = frame_.lightDir.z;
    auto* ring = static_cast<std::byte*>(uniforms_.mapped) + slotBytes_ * scene.slot;
    VkPipeline bound = VK_NULL_HANDLE;
    std::uint32_t entry = 0;
    for (const SceneDraw& d : frame_.draws()) {
        if (d.range.indexCount == 0) continue;
        if (d.textured && !terminal.view) continue;
        const VkPipeline want = d.textured ? textured_ : lit_;
        if (want != bound) {
            vk_.vkCmdBindPipeline(scene.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, want);
            bound = want;
        }
        std::memcpy(u.model, d.model.m, sizeof u.model);
        std::memcpy(u.tint, d.tint, sizeof u.tint);
        std::memcpy(ring + stride_ * entry, &u, sizeof u);
        const auto offset = static_cast<std::uint32_t>(stride_ * entry);
        vk_.vkCmdBindDescriptorSets(scene.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout_, 0, 1,
                                    d.textured ? &slot.textured : &slot.lit, 1, &offset);
        vk_.vkCmdDrawIndexed(scene.cmd, d.range.indexCount, 1, d.range.firstIndex, 0, 0);
        ++entry;
    }
    vk_.vkCmdEndRenderPass(scene.cmd);
}

}  // namespace

void setSceneVulkan(wb::vulkan::Device& device, wb::vulkan::Presenter& presenter, wb::WindowId window,
                    std::uint32_t framesInFlight, SceneView& view) {
    // Made in the first `prepare`, and again in the first one after a lost device.
    const auto scene = std::make_shared<std::unique_ptr<SceneVulkan>>();
    presenter.setScene(window, {
        .prepare = [scene, &device, &presenter, &view, framesInFlight](VkExtent2D size) {
            if (!*scene) *scene = std::make_unique<SceneVulkan>(device, framesInFlight, view);
            view.prepared(size.width, size.height);
            (*scene)->resize(presenter, size);
        },
        .record = [scene](const wb::vulkan::SceneFrame& frame) { (*scene)->record(frame); },
        .deviceLost = [scene] { scene->reset(); },
    });
}

}  // namespace game::host
