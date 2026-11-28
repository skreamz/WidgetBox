#include "host/scene_vulkan.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <string>

#include <SDL3/SDL_log.h>

#include <widgetbox/sdl3.hpp>

namespace game::host {

namespace {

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

}  // namespace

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
    if (dev.dynamicRendering()) {
        const bool core = dev.apiVersion() >= VK_API_VERSION_1_3;
        vkCmdBeginRendering = reinterpret_cast<PFN_vkCmdBeginRendering>(
            vkGetDeviceProcAddr(dev.device(), core ? "vkCmdBeginRendering" : "vkCmdBeginRenderingKHR"));
        vkCmdEndRendering = reinterpret_cast<PFN_vkCmdEndRendering>(
            vkGetDeviceProcAddr(dev.device(), core ? "vkCmdEndRendering" : "vkCmdEndRenderingKHR"));
        if (!vkCmdBeginRendering || !vkCmdEndRendering) vkCmdBeginRendering = nullptr, vkCmdEndRendering = nullptr;
    }
}

VkHostImage makeVkImage(const VkApi& vk, const wb::vulkan::Device& dev, VkFormat format, VkExtent2D extent,
                        VkImageUsageFlags usage, VkImageAspectFlags aspect) {
    const VkDevice d = dev.device();
    VkHostImage h;
    h.extent = extent;
    try {
        VkImageCreateInfo ii{};
        ii.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ii.imageType = VK_IMAGE_TYPE_2D;
        ii.format = format;
        ii.extent = {extent.width, extent.height, 1};
        ii.mipLevels = 1;
        ii.arrayLayers = 1;
        ii.samples = VK_SAMPLE_COUNT_1_BIT;
        ii.tiling = VK_IMAGE_TILING_OPTIMAL;
        ii.usage = usage;
        ii.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        vkCheck(vk.vkCreateImage(d, &ii, nullptr, &h.image), "vkCreateImage");
        VkMemoryRequirements req{};
        vk.vkGetImageMemoryRequirements(d, h.image, &req);
        VkMemoryAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        ai.allocationSize = req.size;
        ai.memoryTypeIndex = memoryType(vk, dev, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        vkCheck(vk.vkAllocateMemory(d, &ai, nullptr, &h.memory), "vkAllocateMemory");
        vkCheck(vk.vkBindImageMemory(d, h.image, h.memory, 0), "vkBindImageMemory");
        VkImageViewCreateInfo vi{};
        vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        vi.image = h.image;
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = format;
        vi.subresourceRange = {aspect, 0, 1, 0, 1};
        vkCheck(vk.vkCreateImageView(d, &vi, nullptr, &h.view), "vkCreateImageView");
    } catch (...) {
        destroyVkImage(vk, d, h);
        throw;
    }
    return h;
}

void destroyVkImage(const VkApi& vk, VkDevice d, VkHostImage& h) {
    if (h.view) vk.vkDestroyImageView(d, h.view, nullptr);
    if (h.image) vk.vkDestroyImage(d, h.image, nullptr);
    if (h.memory) vk.vkFreeMemory(d, h.memory, nullptr);
    h = {};
}

SceneRendererVk::SceneRendererVk(wb::vulkan::Device& dev, VkFormat format, std::uint32_t framesInFlight)
    : dev_(dev), d_(dev.device()), vk_(dev), colorFormat_(format), framesInFlight_(framesInFlight) {}

std::unique_ptr<SceneRendererVk> SceneRendererVk::create(wb::vulkan::Device& dev, VkFormat format,
                                                         const SceneMesh& mesh, std::uint32_t framesInFlight) {
    std::unique_ptr<SceneRendererVk> r;
    try {
        r.reset(new SceneRendererVk(dev, format, framesInFlight));
        if (!r->build(mesh)) return nullptr;
    } catch (const std::exception& e) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "game-ui: the scene renderer: %s", e.what());
        return nullptr;
    }
    return r;
}

SceneRendererVk::Buffer SceneRendererVk::makeBuffer(VkBufferUsageFlags usage, VkDeviceSize size) {
    Buffer b;
    try {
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
    } catch (...) {
        destroyBuffer(b);
        throw;
    }
    return b;
}

void SceneRendererVk::destroyBuffer(Buffer& b) {
    if (b.mapped) vk_.vkUnmapMemory(d_, b.memory);
    if (b.buffer) vk_.vkDestroyBuffer(d_, b.buffer, nullptr);
    if (b.memory) vk_.vkFreeMemory(d_, b.memory, nullptr);
    b = {};
}

bool SceneRendererVk::build(const SceneMesh& mesh) {
    for (const VkFormat f : {VK_FORMAT_D32_SFLOAT, VK_FORMAT_X8_D24_UNORM_PACK32, VK_FORMAT_D16_UNORM}) {
        if (depthUsable(vk_, dev_, f)) {
            depthFormat_ = f;
            break;
        }
    }

    // The render pass: colour cleared to the sky and left for the host's blit, depth cleared.
    std::array<VkAttachmentDescription, 2> attachments{};
    attachments[0].format = colorFormat_;
    attachments[0].samples = VK_SAMPLE_COUNT_1_BIT;
    attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachments[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    attachments[0].finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    attachments[1] = attachments[0];
    attachments[1].format = depthFormat_;
    attachments[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    const VkAttachmentReference colorRef{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    const VkAttachmentReference depthRef{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &colorRef;
    subpass.pDepthStencilAttachment = &depthRef;
    std::array<VkSubpassDependency, 2> deps{};
    // In: the colour image's earlier reads (WidgetBox's backdrop capture in prepare, the previous
    // frame's blit) and the depth buffer's previous use finish before this pass writes them.
    deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    deps[0].dstSubpass = 0;
    deps[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT |
                           VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    deps[0].srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                           VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    // Out: the colour writes before the host's blit reads the image.
    deps[1].srcSubpass = 0;
    deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    deps[1].dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT;
    deps[1].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    VkRenderPassCreateInfo rp{};
    rp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    rp.attachmentCount = static_cast<std::uint32_t>(attachments.size());
    rp.pAttachments = attachments.data();
    rp.subpassCount = 1;
    rp.pSubpasses = &subpass;
    rp.dependencyCount = static_cast<std::uint32_t>(deps.size());
    rp.pDependencies = deps.data();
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

    // Both pipelines, at startup (never in a frame).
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
        if (!ok) SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "game-ui: the scene pipelines could not be created");
    }
    // A pipeline keeps what it needs of its shaders.
    if (vert) vk_.vkDestroyShaderModule(d_, vert, nullptr);
    if (frag) vk_.vkDestroyShaderModule(d_, frag, nullptr);
    if (fragTex) vk_.vkDestroyShaderModule(d_, fragTex, nullptr);
    if (!ok) return false;

    VkSamplerCreateInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    si.magFilter = VK_FILTER_LINEAR;
    si.minFilter = VK_FILTER_LINEAR;
    si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.maxLod = 0;
    vkCheck(vk_.vkCreateSampler(d_, &si, nullptr, &sampler_), "vkCreateSampler");

    // The mesh, written once.
    const VkDeviceSize vertexBytes = mesh.vertices.size() * sizeof(SceneVertex);
    const VkDeviceSize indexBytes = mesh.indices.size() * sizeof(std::uint32_t);
    vertices_ = makeBuffer(VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vertexBytes);
    std::memcpy(vertices_.mapped, mesh.vertices.data(), static_cast<std::size_t>(vertexBytes));
    indices_ = makeBuffer(VK_BUFFER_USAGE_INDEX_BUFFER_BIT, indexBytes);
    std::memcpy(indices_.mapped, mesh.indices.data(), static_cast<std::size_t>(indexBytes));

    // The uniform ring: per slot, one 256-byte-aligned entry per draw SceneFrame can hold.
    VkPhysicalDeviceProperties props{};
    vk_.vkGetPhysicalDeviceProperties(dev_.physicalDevice(), &props);
    stride_ = std::max(kEntryBytes, props.limits.minUniformBufferOffsetAlignment);
    slotBytes_ = stride_ * SceneFrame::kCapacity;
    uniforms_ = makeBuffer(VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, slotBytes_ * framesInFlight_);

    // One descriptor set per slot: binding 0 is the slot's part of the ring (the draw's entry is
    // the dynamic offset), binding 1 the terminal (written in record()).
    const std::array<VkDescriptorPoolSize, 2> sizes{{
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, framesInFlight_},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, framesInFlight_},
    }};
    VkDescriptorPoolCreateInfo dp{};
    dp.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    dp.maxSets = framesInFlight_;
    dp.poolSizeCount = static_cast<std::uint32_t>(sizes.size());
    dp.pPoolSizes = sizes.data();
    vkCheck(vk_.vkCreateDescriptorPool(d_, &dp, nullptr, &pool_), "vkCreateDescriptorPool");
    const std::vector<VkDescriptorSetLayout> layouts(framesInFlight_, setLayout_);
    sets_.resize(framesInFlight_);
    setTerminal_.assign(framesInFlight_, VK_NULL_HANDLE);
    VkDescriptorSetAllocateInfo da{};
    da.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    da.descriptorPool = pool_;
    da.descriptorSetCount = framesInFlight_;
    da.pSetLayouts = layouts.data();
    vkCheck(vk_.vkAllocateDescriptorSets(d_, &da, sets_.data()), "vkAllocateDescriptorSets");
    for (std::uint32_t s = 0; s < framesInFlight_; ++s) {
        const VkDescriptorBufferInfo bi{uniforms_.buffer, slotBytes_ * s, sizeof(SceneUniforms)};
        VkWriteDescriptorSet w{};
        w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w.dstSet = sets_[s];
        w.dstBinding = 0;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        w.pBufferInfo = &bi;
        vk_.vkUpdateDescriptorSets(d_, 1, &w, 0, nullptr);
    }
    return true;
}

SceneRendererVk::~SceneRendererVk() {
    releaseImages();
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

void SceneRendererVk::releaseImages() {
    if (framebuffer_) vk_.vkDestroyFramebuffer(d_, framebuffer_, nullptr);
    framebuffer_ = VK_NULL_HANDLE;
    destroyVkImage(vk_, d_, color_);
    destroyVkImage(vk_, d_, depth_);
}

bool SceneRendererVk::resize(VkExtent2D size) {
    if (size.width == color_.extent.width && size.height == color_.extent.height && framebuffer_) return true;
    if (!dev_.waitIdle()) return false;  // the old images may still be in flight
    releaseImages();
    if (size.width == 0 || size.height == 0) return false;
    try {
        // Rendered here, blitted to the swapchain, sampled by WidgetBox's backdrop capture.
        color_ = makeVkImage(vk_, dev_, colorFormat_, size,
                             VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                 VK_IMAGE_USAGE_SAMPLED_BIT);
        depth_ = makeVkImage(vk_, dev_, depthFormat_, size, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                             VK_IMAGE_ASPECT_DEPTH_BIT);
        const std::array<VkImageView, 2> views{color_.view, depth_.view};
        VkFramebufferCreateInfo fi{};
        fi.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fi.renderPass = renderPass_;
        fi.attachmentCount = static_cast<std::uint32_t>(views.size());
        fi.pAttachments = views.data();
        fi.width = size.width;
        fi.height = size.height;
        fi.layers = 1;
        vkCheck(vk_.vkCreateFramebuffer(d_, &fi, nullptr, &framebuffer_), "vkCreateFramebuffer");
    } catch (const std::exception& e) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "game-ui: scene images %ux%u: %s", size.width, size.height,
                     e.what());
        releaseImages();
        return false;
    }
    ++recreations_;
    return true;
}

void SceneRendererVk::record(VkCommandBuffer cmd, std::uint32_t slot, const SceneFrame& frame,
                             VkImageView terminalView) {
    if (!framebuffer_ || slot >= framesInFlight_) return;
    // The slot's earlier work has completed (the host waited on its fence), so its set may change.
    if (terminalView && setTerminal_[slot] != terminalView) {
        const VkDescriptorImageInfo ii{sampler_, terminalView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet w{};
        w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w.dstSet = sets_[slot];
        w.dstBinding = 1;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w.pImageInfo = &ii;
        vk_.vkUpdateDescriptorSets(d_, 1, &w, 0, nullptr);
        setTerminal_[slot] = terminalView;
    }

    std::array<VkClearValue, 2> clears{};
    clears[0].color = {{0.42f, 0.55f, 0.68f, 1}};  // the sky
    clears[1].depthStencil = {1, 0};
    VkRenderPassBeginInfo rp{};
    rp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    rp.renderPass = renderPass_;
    rp.framebuffer = framebuffer_;
    rp.renderArea = {{0, 0}, color_.extent};
    rp.clearValueCount = static_cast<std::uint32_t>(clears.size());
    rp.pClearValues = clears.data();
    vk_.vkCmdBeginRenderPass(cmd, &rp, VK_SUBPASS_CONTENTS_INLINE);
    const VkViewport viewport{0, 0, static_cast<float>(color_.extent.width),
                              static_cast<float>(color_.extent.height), 0, 1};
    vk_.vkCmdSetViewport(cmd, 0, 1, &viewport);
    const VkRect2D scissor{{0, 0}, color_.extent};
    vk_.vkCmdSetScissor(cmd, 0, 1, &scissor);
    const VkDeviceSize zero = 0;
    vk_.vkCmdBindVertexBuffers(cmd, 0, 1, &vertices_.buffer, &zero);
    vk_.vkCmdBindIndexBuffer(cmd, indices_.buffer, 0, VK_INDEX_TYPE_UINT32);

    SceneUniforms u{};
    std::memcpy(u.viewProj, frame.viewProj.m, sizeof u.viewProj);  // Vulkan clip space: unflipped
    u.lightDir[0] = frame.lightDir.x;
    u.lightDir[1] = frame.lightDir.y;
    u.lightDir[2] = frame.lightDir.z;
    auto* ring = static_cast<std::byte*>(uniforms_.mapped) + slotBytes_ * slot;
    VkPipeline bound = VK_NULL_HANDLE;
    std::uint32_t entry = 0;
    for (const SceneDraw& d : frame.draws()) {
        if (d.range.indexCount == 0) continue;
        if (d.textured && !terminalView) continue;
        const VkPipeline want = d.textured ? textured_ : lit_;
        if (want != bound) {
            vk_.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, want);
            bound = want;
        }
        std::memcpy(u.model, d.model.m, sizeof u.model);
        std::memcpy(u.tint, d.tint, sizeof u.tint);
        std::memcpy(ring + stride_ * entry, &u, sizeof u);
        const auto offset = static_cast<std::uint32_t>(stride_ * entry);
        vk_.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout_, 0, 1, &sets_[slot], 1,
                                    &offset);
        vk_.vkCmdDrawIndexed(cmd, d.range.indexCount, 1, d.range.firstIndex, 0, 0);
        ++entry;
    }
    vk_.vkCmdEndRenderPass(cmd);
}

}  // namespace game::host
