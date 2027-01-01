// Shader modules, descriptor set layouts, the pipeline layout, the sampler and one pipeline per
// declared target (decisions "Shaders", "Targets and pipelines"), and the custom shaders' (3c).
// Created in create, addTarget, recreate, registerShader and Presenter (re)creation only, never
// inside a frame.

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "renderer_detail.hpp"
#include "shaders.hpp"

namespace wb::vulkan::detail {

static_assert(sizeof(Vertex) == 20 && offsetof(Vertex, uv) == 8 && offsetof(Vertex, color) == 16,
              "the pipeline's vertex layout assumes {float2 pos, float2 uv, ubyte4 color}");

namespace {

std::string failed(const char* what, VkResult r) {
  return std::string("wb::vulkan: ") + what + " failed (VkResult " + std::to_string(static_cast<int>(r)) + ")";
}

}  // namespace

bool RendererState::createPipelineObjects(std::string& error) {
  const VkDevice d = device();
  for (const ShaderStage stage :
       {ShaderStage::Vertex, ShaderStage::Fragment, ShaderStage::LayerFragment, ShaderStage::BlurFragment}) {
    const std::span<const std::uint32_t> code = spirv(stage);
    VkShaderModuleCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    ci.codeSize = code.size_bytes();
    ci.pCode = code.data();
    VkShaderModule& module = stage == ShaderStage::Vertex           ? vertexShader
                             : stage == ShaderStage::Fragment       ? fragmentShader
                             : stage == ShaderStage::LayerFragment ? layerShader
                                                                    : blurShader;
    if (const VkResult r = dfn.vkCreateShaderModule(d, &ci, allocator(), &module); r != VK_SUCCESS) {
      error = failed("vkCreateShaderModule", r);
      return false;
    }
  }

  // The layout the SDL3 GPU API's Vulkan backend gives the shared shader: set 0 empty, set 1 the
  // vertex uniforms, set 2 the texture, set 3 the fragment uniforms.
  struct LayoutSpec {
    VkDescriptorSetLayout* out;
    VkDescriptorType type;
    VkShaderStageFlags stages;
    bool empty;
  };
  const LayoutSpec specs[]{
      {&emptyLayout, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 0, true},
      {&vertexUniformLayout, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, VK_SHADER_STAGE_VERTEX_BIT, false},
      {&textureLayout, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT, false},
      {&fragmentUniformLayout, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, VK_SHADER_STAGE_FRAGMENT_BIT, false},
  };
  for (const LayoutSpec& spec : specs) {
    VkDescriptorSetLayoutBinding binding{};
    binding.binding = 0;
    binding.descriptorType = spec.type;
    binding.descriptorCount = 1;
    binding.stageFlags = spec.stages;
    VkDescriptorSetLayoutCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    ci.bindingCount = spec.empty ? 0 : 1;
    ci.pBindings = spec.empty ? nullptr : &binding;
    if (const VkResult r = dfn.vkCreateDescriptorSetLayout(d, &ci, allocator(), spec.out); r != VK_SUCCESS) {
      error = failed("vkCreateDescriptorSetLayout", r);
      return false;
    }
  }
  const VkDescriptorSetLayout setLayouts[]{emptyLayout, vertexUniformLayout, textureLayout, fragmentUniformLayout};
  VkPipelineLayoutCreateInfo li{};
  li.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  li.setLayoutCount = 4;
  li.pSetLayouts = setLayouts;
  if (const VkResult r = dfn.vkCreatePipelineLayout(d, &li, allocator(), &pipelineLayout); r != VK_SUCCESS) {
    error = failed("vkCreatePipelineLayout", r);
    return false;
  }

  // layer.frag's set 2: the layer, its spread result and the blurred backdrop (3c).
  VkDescriptorSetLayoutBinding samplers[3]{};
  for (std::uint32_t b = 0; b < 3; ++b) {
    samplers[b].binding = b;
    samplers[b].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    samplers[b].descriptorCount = 1;
    samplers[b].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
  }
  VkDescriptorSetLayoutCreateInfo lci{};
  lci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
  lci.bindingCount = 3;
  lci.pBindings = samplers;
  if (const VkResult r = dfn.vkCreateDescriptorSetLayout(d, &lci, allocator(), &layerTextureLayout); r != VK_SUCCESS) {
    error = failed("vkCreateDescriptorSetLayout", r);
    return false;
  }
  const VkDescriptorSetLayout layerSetLayouts[]{emptyLayout, vertexUniformLayout, layerTextureLayout,
                                                fragmentUniformLayout};
  li.pSetLayouts = layerSetLayouts;
  if (const VkResult r = dfn.vkCreatePipelineLayout(d, &li, allocator(), &layerPipelineLayout); r != VK_SUCCESS) {
    error = failed("vkCreatePipelineLayout", r);
    return false;
  }

  // Linear, clamp to edge (as the SDL3 renderer's sampler).
  VkSamplerCreateInfo si{};
  si.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
  si.magFilter = VK_FILTER_LINEAR;
  si.minFilter = VK_FILTER_LINEAR;
  si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
  si.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  si.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  si.maxLod = 0.0f;
  if (const VkResult r = dfn.vkCreateSampler(d, &si, allocator(), &sampler); r != VK_SUCCESS) {
    error = failed("vkCreateSampler", r);
    return false;
  }
  ++stats.samplersCreated;
  // The nearest sampler with it (DrawCmd::filter), never inside a frame.
  si.magFilter = VK_FILTER_NEAREST;
  si.minFilter = VK_FILTER_NEAREST;
  if (const VkResult r = dfn.vkCreateSampler(d, &si, allocator(), &nearestSampler); r != VK_SUCCESS) {
    nearestSampler = VK_NULL_HANDLE;
    error = failed("vkCreateSampler", r);
    return false;
  }
  ++stats.samplersCreated;

  // Layer images are half floats (R19). Blending and linear filtering of R16G16B16A16_SFLOAT are
  // mandatory in Vulkan; checked rather than assumed.
  VkFormatProperties layerProps{};
  ifn.vkGetPhysicalDeviceFormatProperties(info.physicalDevice, kLayerFormat, &layerProps);
  constexpr VkFormatFeatureFlags kLayerFeatures =
      VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT |
      VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
  if ((layerProps.optimalTilingFeatures & kLayerFeatures) != kLayerFeatures) {
    error = "wb::vulkan: the device cannot blend into and linearly sample R16G16B16A16_SFLOAT (the layer format)";
    return false;
  }

  // The offscreen render pass (3c): every layer, spread, capture and blur pass clears its pool
  // image and leaves it ready to sample. Its contents never carry over, so it starts from
  // UNDEFINED; the dependencies order it after earlier passes' and frames' reads and writes of
  // the image, and the sampling after it (later passes, the host's pass, later frames).
  VkAttachmentDescription attachment{};
  attachment.format = kLayerFormat;
  attachment.samples = VK_SAMPLE_COUNT_1_BIT;
  attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
  attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
  attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  attachment.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  const VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
  VkSubpassDescription subpass{};
  subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
  subpass.colorAttachmentCount = 1;
  subpass.pColorAttachments = &ref;
  VkSubpassDependency deps[2]{};
  deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
  deps[0].dstSubpass = 0;
  deps[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  deps[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  deps[1].srcSubpass = 0;
  deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
  deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
  deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
  VkRenderPassCreateInfo rpi{};
  rpi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
  rpi.attachmentCount = 1;
  rpi.pAttachments = &attachment;
  rpi.subpassCount = 1;
  rpi.pSubpasses = &subpass;
  rpi.dependencyCount = 2;
  rpi.pDependencies = deps;
  if (const VkResult r = dfn.vkCreateRenderPass(d, &rpi, allocator(), &effectRenderPass); r != VK_SUCCESS) {
    error = failed("vkCreateRenderPass", r);
    return false;
  }
  ++stats.renderPassesCreated;
  struct Offscreen {
    VkShaderModule module;
    VkPipelineLayout layout;
    VkPipeline* out;
  };
  for (const Offscreen& o : {Offscreen{fragmentShader, pipelineLayout, &offscreenUi},
                             Offscreen{layerShader, layerPipelineLayout, &offscreenLayer},
                             Offscreen{blurShader, pipelineLayout, &offscreenBlur}}) {
    if (!createPipeline(o.module, o.layout, effectRenderPass, 0, false, kLayerFormat,
                        VK_SAMPLE_COUNT_1_BIT, 1, VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED, *o.out)) {
      error = "wb::vulkan: creating the offscreen effect pipelines failed";
      return false;
    }
  }
  return true;
}

bool RendererState::addTarget(const TargetDesc& desc, std::string& error) {
  Target target;
  if (!buildTarget(desc, target, error)) return false;
  targets.push_back(target);
  return true;
}

void RendererState::retireTarget(TargetId id) {
  const auto index = static_cast<std::size_t>(id);
  if (index >= targets.size()) return;
  destroyTarget(targets[index]);
  targets[index].retired = true;
}

bool RendererState::rebuildTarget(TargetId id, VkRenderPass renderPass, std::string& error) {
  const auto index = static_cast<std::size_t>(id);
  if (index >= targets.size()) {
    error = "wb::vulkan: no target " + std::to_string(index);
    return false;
  }
  Target& target = targets[index];
  destroyTarget(target);
  TargetDesc desc = target.declared;
  desc.renderPass = renderPass;
  Target rebuilt;
  if (!buildTarget(desc, rebuilt, error)) {
    target.retired = true;
    return false;
  }
  rebuilt.presenterOwned = target.presenterOwned;
  target = rebuilt;
  return true;
}

bool RendererState::buildTarget(const TargetDesc& desc, Target& out, std::string& error) {
  out = {};
  if (std::string why = targetFormatError(ifn, info.physicalDevice, desc.format); !why.empty()) {
    error = std::move(why);
    return false;
  }
  if (desc.colorAttachmentCount == 0) {
    error = "wb::vulkan: a target needs at least one colour attachment";
    return false;
  }
  const VkDevice d = device();
  Target target;
  target.declared = desc;
  target.desc = desc;
  target.desc.sdrWhiteScale = wb::detail::usableWhiteScale(desc.sdrWhiteScale);  // for the UI and the scene alike
  target.output = *outputModeFor(desc.format);

  // A null render pass: dynamic rendering when the host enabled it; otherwise the renderer's own
  // pass (LOAD, COLOR_ATTACHMENT_OPTIMAL in and out), which renderToImage begins.
  VkRenderPass renderPass = desc.renderPass;
  const bool dynamic = renderPass == VK_NULL_HANDLE && info.dynamicRendering;
  if (renderPass == VK_NULL_HANDLE && !dynamic) {
    VkAttachmentDescription attachment{};
    attachment.format = desc.format;
    attachment.samples = VK_SAMPLE_COUNT_1_BIT;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachment.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    attachment.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    const VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &ref;
    VkRenderPassCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    ci.attachmentCount = 1;
    ci.pAttachments = &attachment;
    ci.subpassCount = 1;
    ci.pSubpasses = &subpass;
    if (const VkResult r = dfn.vkCreateRenderPass(d, &ci, allocator(), &target.ownRenderPass); r != VK_SUCCESS) {
      error = failed("vkCreateRenderPass", r);
      return false;
    }
    ++stats.renderPassesCreated;
    renderPass = target.ownRenderPass;
    target.desc.colorAttachmentCount = 1;
    // The declared sample count stays in desc: renderToImage refuses a multisampled target.
  }

  // ui.frag, and layer.frag for effect composites (3c); a target without both is refused.
  const std::uint32_t subpassIndex = dynamic ? 0 : (target.ownRenderPass ? 0 : desc.subpass);
  const VkSampleCountFlagBits samples = target.ownRenderPass ? VK_SAMPLE_COUNT_1_BIT : target.desc.samples;
  const std::uint32_t attachments = target.desc.colorAttachmentCount;
  if (!createPipeline(fragmentShader, pipelineLayout, dynamic ? VK_NULL_HANDLE : renderPass, subpassIndex, dynamic,
                      desc.format, samples, attachments, desc.depthFormat, desc.stencilFormat, target.pipeline) ||
      !createPipeline(layerShader, layerPipelineLayout, dynamic ? VK_NULL_HANDLE : renderPass, subpassIndex, dynamic,
                      desc.format, samples, attachments, desc.depthFormat, desc.stencilFormat,
                      target.layerPipeline)) {
    destroyTarget(target);
    error = "wb::vulkan: vkCreateGraphicsPipelines failed for a target";
    return false;
  }
  // Each registered custom shader's pipeline (3c); one that cannot be built leaves its layers
  // compositing with layer.frag on this target, said once here.
  for (const auto& [id, entry] : customShaders) {
    if (!entry.module) continue;
    VkPipeline pipeline = VK_NULL_HANDLE;
    bool made = false;
    if (injectedCustomPipelineFailures > 0)
      --injectedCustomPipelineFailures;
    else
      made = createPipeline(entry.module, layerPipelineLayout, dynamic ? VK_NULL_HANDLE : renderPass, subpassIndex,
                            dynamic, desc.format, samples, attachments, desc.depthFormat, desc.stencilFormat, pipeline);
    if (made) {
      target.custom.emplace(id, pipeline);
      continue;
    }
    warn("wb::vulkan: custom shader " + std::to_string(static_cast<std::uint32_t>(id)) +
         ": creating its pipeline for a target of format " + std::to_string(static_cast<int>(desc.format)) +
         " failed, so its layers composite with layer.frag on that target");
  }
  out = target;
  return true;
}

void RendererState::warn(const std::string& message) const {
  if (warnings) {
    warnings->push_back(message);
    return;
  }
  std::fprintf(stderr, "%s\n", message.c_str());
}

bool RendererState::createCustomShader(ShaderId id, CustomShaderEntry& entry, bool everyTarget, std::string& error) {
  const VkDevice d = device();
  VkShaderModuleCreateInfo ci{};
  ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
  ci.codeSize = entry.spirv.size() * sizeof(std::uint32_t);
  ci.pCode = entry.spirv.data();
  if (const VkResult r = dfn.vkCreateShaderModule(d, &ci, allocator(), &entry.module); r != VK_SUCCESS) {
    entry.module = VK_NULL_HANDLE;
    error = failed("registerShader: vkCreateShaderModule", r);
    return false;
  }
  std::vector<std::pair<std::size_t, VkPipeline>> made;
  const auto undo = [&] {
    for (const auto& [index, pipeline] : made) dfn.vkDestroyPipeline(d, pipeline, allocator());
    if (entry.offscreen) dfn.vkDestroyPipeline(d, entry.offscreen, allocator());
    dfn.vkDestroyShaderModule(d, entry.module, allocator());
    entry.offscreen = VK_NULL_HANDLE;
    entry.module = VK_NULL_HANDLE;
  };
  if (!createPipeline(entry.module, layerPipelineLayout, effectRenderPass, 0, false, kLayerFormat,
                      VK_SAMPLE_COUNT_1_BIT, 1, VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED, entry.offscreen)) {
    undo();
    error = "wb::vulkan: registerShader: vkCreateGraphicsPipelines failed for the offscreen layer pass";
    return false;
  }
  if (everyTarget) {
    for (std::size_t t = 0; t < targets.size(); ++t) {
      const Target& target = targets[t];
      if (!target.pipeline) continue;  // retired or released: built with it later
      const TargetDesc& desc = target.desc;
      const bool dynamic = desc.renderPass == VK_NULL_HANDLE && !target.ownRenderPass;
      const VkRenderPass pass = target.ownRenderPass ? target.ownRenderPass : desc.renderPass;
      const std::uint32_t subpassIndex = (dynamic || target.ownRenderPass) ? 0 : desc.subpass;
      const VkSampleCountFlagBits samples = target.ownRenderPass ? VK_SAMPLE_COUNT_1_BIT : desc.samples;
      VkPipeline pipeline = VK_NULL_HANDLE;
      if (!createPipeline(entry.module, layerPipelineLayout, dynamic ? VK_NULL_HANDLE : pass, subpassIndex, dynamic,
                          desc.format, samples, desc.colorAttachmentCount, desc.depthFormat, desc.stencilFormat,
                          pipeline)) {
        undo();
        error = "wb::vulkan: registerShader: vkCreateGraphicsPipelines failed for target " + std::to_string(t);
        return false;
      }
      made.emplace_back(t, pipeline);
    }
    for (const auto& [index, pipeline] : made) targets[index].custom.emplace(id, pipeline);
  }
  return true;
}

void RendererState::releaseCustomShader(ShaderId id) {
  const auto it = customShaders.find(id);
  if (it == customShaders.end()) return;
  RetiredShader retired;
  retired.module = it->second.module;
  retired.slots = it->second.slotsUsed;
  if (it->second.offscreen) retired.pipelines.push_back(it->second.offscreen);
  for (Target& target : targets) {
    if (const auto p = target.custom.find(id); p != target.custom.end()) {
      retired.pipelines.push_back(p->second);
      target.custom.erase(p);
    }
  }
  customShaders.erase(it);
  stats.customShadersLive = customShaders.size();
  if (retired.slots != 0) {
    retiredShaders.push_back(std::move(retired));
    return;
  }
  for (VkPipeline p : retired.pipelines) dfn.vkDestroyPipeline(device(), p, allocator());
  if (retired.module) dfn.vkDestroyShaderModule(device(), retired.module, allocator());
}

void RendererState::retireShaderUses(std::uint32_t index) {
  const std::uint32_t bit = index < 32 ? 1u << index : 0u;
  for (auto& [id, entry] : customShaders) entry.slotsUsed &= ~bit;
  for (auto it = retiredShaders.begin(); it != retiredShaders.end();) {
    it->slots &= ~bit;
    if (it->slots != 0) {
      ++it;
      continue;
    }
    for (VkPipeline p : it->pipelines) dfn.vkDestroyPipeline(device(), p, allocator());
    if (it->module) dfn.vkDestroyShaderModule(device(), it->module, allocator());
    it = retiredShaders.erase(it);
  }
}

void RendererState::destroyCustomShaders() {
  const VkDevice d = device();
  for (auto& [id, entry] : customShaders) {
    if (entry.offscreen) dfn.vkDestroyPipeline(d, entry.offscreen, allocator());
    if (entry.module) dfn.vkDestroyShaderModule(d, entry.module, allocator());
    entry.offscreen = VK_NULL_HANDLE;
    entry.module = VK_NULL_HANDLE;
    entry.slotsUsed = 0;
  }
  for (RetiredShader& r : retiredShaders) {
    for (VkPipeline p : r.pipelines) dfn.vkDestroyPipeline(d, p, allocator());
    if (r.module) dfn.vkDestroyShaderModule(d, r.module, allocator());
  }
  retiredShaders.clear();
}

VkPipeline RendererState::customPipeline(const Target* target, const DrawLayer& layer) const {
  if (layer.fx.shader == ShaderId::Invalid || wb::detail::isBackdrop(layer)) return VK_NULL_HANDLE;
  if (!target) {
    const auto it = customShaders.find(layer.fx.shader);
    return it == customShaders.end() ? VK_NULL_HANDLE : it->second.offscreen;
  }
  const auto it = target->custom.find(layer.fx.shader);
  return it == target->custom.end() ? VK_NULL_HANDLE : it->second;
}

bool RendererState::createPipeline(VkShaderModule fragment, VkPipelineLayout layout, VkRenderPass renderPass,
                                   std::uint32_t subpass, bool dynamic, VkFormat format,
                                   VkSampleCountFlagBits samples, std::uint32_t attachments, VkFormat depthFormat,
                                   VkFormat stencilFormat, VkPipeline& out) {
  out = VK_NULL_HANDLE;
  VkPipelineShaderStageCreateInfo stages[2]{};
  stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
  stages[0].module = vertexShader;
  stages[0].pName = "main";
  stages[1] = stages[0];
  stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
  stages[1].module = fragment;

  const VkVertexInputBindingDescription binding{0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX};
  const VkVertexInputAttributeDescription attributes[]{
      {0, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, pos)},
      {1, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, uv)},
      {2, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(Vertex, color)},
  };
  VkPipelineVertexInputStateCreateInfo vertexInput{};
  vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
  vertexInput.vertexBindingDescriptionCount = 1;
  vertexInput.pVertexBindingDescriptions = &binding;
  vertexInput.vertexAttributeDescriptionCount = 3;
  vertexInput.pVertexAttributeDescriptions = attributes;

  VkPipelineInputAssemblyStateCreateInfo assembly{};
  assembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
  assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

  VkPipelineViewportStateCreateInfo viewport{};
  viewport.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
  viewport.viewportCount = 1;
  viewport.scissorCount = 1;

  VkPipelineRasterizationStateCreateInfo raster{};
  raster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
  raster.polygonMode = VK_POLYGON_MODE_FILL;
  raster.cullMode = VK_CULL_MODE_NONE;
  raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
  raster.lineWidth = 1.0f;

  VkPipelineMultisampleStateCreateInfo multisample{};
  multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
  multisample.rasterizationSamples = samples;

  VkPipelineDepthStencilStateCreateInfo depthStencil{};
  depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
  depthStencil.depthTestEnable = VK_FALSE;
  depthStencil.depthWriteEnable = VK_FALSE;
  depthStencil.depthCompareOp = VK_COMPARE_OP_ALWAYS;
  depthStencil.stencilTestEnable = VK_FALSE;
  depthStencil.maxDepthBounds = 1.0f;

  // Premultiplied source-over on attachment 0; any other attachment of the subpass is untouched.
  // Offscreen passes clear their image first, so a blur's single full-target quad writes its
  // result unchanged.
  std::vector<VkPipelineColorBlendAttachmentState> blends(attachments);
  blends[0].blendEnable = VK_TRUE;
  blends[0].srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
  blends[0].dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
  blends[0].colorBlendOp = VK_BLEND_OP_ADD;
  blends[0].srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
  blends[0].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
  blends[0].alphaBlendOp = VK_BLEND_OP_ADD;
  blends[0].colorWriteMask =
      VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
  VkPipelineColorBlendStateCreateInfo blend{};
  blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
  blend.attachmentCount = attachments;
  blend.pAttachments = blends.data();

  const VkDynamicState dynamicStates[]{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo dynamicState{};
  dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
  dynamicState.dynamicStateCount = 2;
  dynamicState.pDynamicStates = dynamicStates;

  // Dynamic rendering: WidgetBox writes attachment 0 in the target's format; the others are
  // declared unused.
  std::vector<VkFormat> colorFormats(attachments, VK_FORMAT_UNDEFINED);
  colorFormats[0] = format;
  VkPipelineRenderingCreateInfo rendering{};
  rendering.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
  rendering.colorAttachmentCount = attachments;
  rendering.pColorAttachmentFormats = colorFormats.data();
  rendering.depthAttachmentFormat = depthFormat;
  rendering.stencilAttachmentFormat = stencilFormat;

  VkGraphicsPipelineCreateInfo pi{};
  pi.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
  pi.pNext = dynamic ? &rendering : nullptr;
  pi.stageCount = 2;
  pi.pStages = stages;
  pi.pVertexInputState = &vertexInput;
  pi.pInputAssemblyState = &assembly;
  pi.pViewportState = &viewport;
  pi.pRasterizationState = &raster;
  pi.pMultisampleState = &multisample;
  pi.pDepthStencilState = &depthStencil;
  pi.pColorBlendState = &blend;
  pi.pDynamicState = &dynamicState;
  pi.layout = layout;
  pi.renderPass = dynamic ? VK_NULL_HANDLE : renderPass;
  pi.subpass = dynamic ? 0 : subpass;
  if (dfn.vkCreateGraphicsPipelines(device(), info.pipelineCache, 1, &pi, allocator(), &out) != VK_SUCCESS) {
    out = VK_NULL_HANDLE;
    return false;
  }
  ++stats.pipelinesCreated;
  return true;
}

void RendererState::destroyTarget(Target& target) {
  for (const auto& [id, pipeline] : target.custom) dfn.vkDestroyPipeline(device(), pipeline, allocator());
  target.custom.clear();
  if (target.pipeline) dfn.vkDestroyPipeline(device(), target.pipeline, allocator());
  if (target.layerPipeline) dfn.vkDestroyPipeline(device(), target.layerPipeline, allocator());
  if (target.ownRenderPass) dfn.vkDestroyRenderPass(device(), target.ownRenderPass, allocator());
  target.pipeline = VK_NULL_HANDLE;
  target.layerPipeline = VK_NULL_HANDLE;
  target.ownRenderPass = VK_NULL_HANDLE;
}

}  // namespace wb::vulkan::detail
