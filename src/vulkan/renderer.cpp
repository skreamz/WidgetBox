// wb::vulkan::Renderer: the public API, the per-slot rings, prepare and draw (decisions "The
// two-call frame", "Slots and frames in flight", "Snapshots and threads").

#include <algorithm>
#include <climits>
#include <cstring>
#include <utility>

#include "renderer_detail.hpp"
#include "scene.hpp"
#include "widgetbox/context.hpp"

namespace wb::vulkan {

namespace {

constexpr VkDeviceSize kVertexRingBytes = 256u << 10;
constexpr VkDeviceSize kIndexRingBytes = 64u << 10;
constexpr VkDeviceSize kUniformRingBytes = 64u << 10;
constexpr VkDeviceSize kMinStagingBytes = 4096;
constexpr VkDeviceSize kGeometryAlign = 16;
constexpr std::uint32_t kMaxFramesInFlight = 8;
constexpr VkDeviceSize kFragmentUniformBytes = sizeof(wb::detail::FragmentUniforms);
using detail::kFragmentUniformRange;
using detail::kVertexUniformBytes;

VkDeviceSize alignUp(VkDeviceSize v, VkDeviceSize a) { return (v + a - 1) / a * a; }

// Indices past the vertex array would make the GPU read outside the vertex buffer.
bool indicesInRange(const DrawList& list) {
  const std::size_t n = list.vertices.size();
  return std::ranges::all_of(list.indices, [n](std::uint32_t i) { return i < n; });
}

int toInt(std::uint32_t v) { return static_cast<int>(std::min<std::uint32_t>(v, INT_MAX)); }

// The checks create and recreate make before touching any device; empty when `info` passes.
std::string infoError(const RendererCreateInfo& info) {
  if (!info.getInstanceProcAddr || !info.instance || !info.physicalDevice || !info.device)
    return "wb::vulkan: RendererCreateInfo needs getInstanceProcAddr, instance, physicalDevice and device";
  if (info.apiVersion < VK_API_VERSION_1_1) return "wb::vulkan: the device's apiVersion must be at least 1.1";
  if (info.framesInFlight < 1 || info.framesInFlight > kMaxFramesInFlight)
    return "wb::vulkan: framesInFlight must be 1 to 8, not " + std::to_string(info.framesInFlight);
  return {};
}

// recreate's rule: the same declaration, except the render pass handle (the host's pass on the
// new device), which must be null exactly when it was.
bool sameDeclaration(const TargetDesc& a, const TargetDesc& b) {
  return a.format == b.format && a.samples == b.samples &&
         (a.renderPass == VK_NULL_HANDLE) == (b.renderPass == VK_NULL_HANDLE) && a.subpass == b.subpass &&
         a.colorAttachmentCount == b.colorAttachmentCount && a.depthFormat == b.depthFormat &&
         a.stencilFormat == b.stencilFormat &&
         // As used: a NaN is unequal to itself.
         wb::detail::usableWhiteScale(a.sdrWhiteScale) == wb::detail::usableWhiteScale(b.sdrWhiteScale);
}

}  // namespace

}  // namespace wb::vulkan

namespace wb::vulkan::detail {

RendererState::~RendererState() { releaseObjects(); }

void RendererState::releaseObjects() {
  replay.clear();
  replayArena.clear();
  if (dfn.vkDestroyBuffer) {  // otherwise the device functions never loaded: nothing was created
    const VkDevice d = device();
    if (scenes) scenes->dropImages();
    for (Slot& slot : slots) destroySlot(slot);
    releaseEffects();
    for (auto& [id, texture] : textures) destroyTexture(texture);
    for (auto& [id, external] : externals) {
      freeSet(external.set);
      freeSet(external.nearestSet);
    }
    for (CachedFramebuffer& fb : framebuffers) dfn.vkDestroyFramebuffer(d, fb.framebuffer, allocator());
    destroyTexture(fallbackWhite);
    for (Target& target : targets) destroyTarget(target);
    destroyCustomShaders();
    for (VkDescriptorPool pool : pools) dfn.vkDestroyDescriptorPool(d, pool, allocator());
    for (VkPipeline p : {offscreenUi, offscreenLayer, offscreenBlur})
      if (p) dfn.vkDestroyPipeline(d, p, allocator());
    if (effectRenderPass) dfn.vkDestroyRenderPass(d, effectRenderPass, allocator());
    if (sampler) dfn.vkDestroySampler(d, sampler, allocator());
    if (nearestSampler) dfn.vkDestroySampler(d, nearestSampler, allocator());
    for (VkPipelineLayout layout : {pipelineLayout, layerPipelineLayout})
      if (layout) dfn.vkDestroyPipelineLayout(d, layout, allocator());
    for (VkDescriptorSetLayout layout :
         {emptyLayout, vertexUniformLayout, textureLayout, fragmentUniformLayout, layerTextureLayout})
      if (layout) dfn.vkDestroyDescriptorSetLayout(d, layout, allocator());
    for (VkShaderModule module : {vertexShader, fragmentShader, layerShader, blurShader})
      if (module) dfn.vkDestroyShaderModule(d, module, allocator());
  }
  layerPool.clear();
  layerCache.clear();
  stats.layerTexturesLive = 0;
  slots.clear();
  lastSlot = UINT32_MAX;
  textures.clear();
  externals.clear();
  textureGenerations = {};  // the layer cache is gone with them
  // Keyed on the targets' own render passes, which are gone with them.
  framebuffers.clear();
  fallbackWhite = {};
  fallbackUploaded = false;
  pools.clear();
  sampler = nearestSampler = VK_NULL_HANDLE;
  pipelineLayout = layerPipelineLayout = VK_NULL_HANDLE;
  emptyLayout = vertexUniformLayout = textureLayout = fragmentUniformLayout = layerTextureLayout = VK_NULL_HANDLE;
  vertexShader = fragmentShader = layerShader = blurShader = VK_NULL_HANDLE;
  effectRenderPass = VK_NULL_HANDLE;
  offscreenUi = offscreenLayer = offscreenBlur = VK_NULL_HANDLE;
  stats.imagesLive = 0;
  child.reset();  // nothing is left on the device
}

bool RendererState::initDevice(const RendererCreateInfo& devInfo, std::string& error) {
  info = devInfo;
  info.targets.clear();
  if (!loadInstance(devInfo.getInstanceProcAddr, devInfo.instance, ifn, error)) return false;
  if (!loadDevice(ifn, devInfo.device, dfn, error)) return false;

  std::uint32_t familyCount = 0;
  ifn.vkGetPhysicalDeviceQueueFamilyProperties(devInfo.physicalDevice, &familyCount, nullptr);
  std::vector<VkQueueFamilyProperties> families(familyCount);
  ifn.vkGetPhysicalDeviceQueueFamilyProperties(devInfo.physicalDevice, &familyCount, families.data());
  if (devInfo.queueFamily >= familyCount || (families[devInfo.queueFamily].queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0) {
    error = "wb::vulkan: queue family " + std::to_string(devInfo.queueFamily) + " does not support graphics";
    return false;
  }

  VkPhysicalDeviceProperties props{};
  ifn.vkGetPhysicalDeviceProperties(devInfo.physicalDevice, &props);
  uniformAlign = std::max<VkDeviceSize>(props.limits.minUniformBufferOffsetAlignment, 1);
  nonCoherentAtom = std::max<VkDeviceSize>(props.limits.nonCoherentAtomSize, 1);
  copyAlign = std::max<VkDeviceSize>(props.limits.optimalBufferCopyOffsetAlignment, 16);
  ifn.vkGetPhysicalDeviceMemoryProperties(devInfo.physicalDevice, &memory);
  // Offscreen layer images: kMaxLayerExtent, or less where the device's images or framebuffers
  // cannot be that large.
  imageExtentLimit = toInt(std::min(
      {props.limits.maxImageDimension2D, props.limits.maxFramebufferWidth, props.limits.maxFramebufferHeight}));
  layerExtentLimit = std::min(kMaxLayerExtent, imageExtentLimit);

  if (!createPipelineObjects(error)) return false;
  // Registered custom shaders (a recreate): their modules and offscreen pipelines again; the
  // targets' pipelines follow with buildTarget. One that fails on this device is dropped.
  for (auto it = customShaders.begin(); it != customShaders.end();) {
    std::string why;
    it->second.slotsUsed = 0;
    if (createCustomShader(it->first, it->second, false, why)) ++it;
    else it = customShaders.erase(it);
  }
  stats.customShadersLive = customShaders.size();
  if (!createTexture({1, 1, PixelFormat::RGBA8}, fallbackWhite)) {
    error = "wb::vulkan: creating the fallback white texture failed";
    return false;
  }
  slots.resize(devInfo.framesInFlight);
  for (Slot& slot : slots) {
    if (!createSlot(slot, devInfo.stagingBytesPerSlot)) {
      error = "wb::vulkan: creating a frame slot's buffers failed";
      return false;
    }
  }
  child = ChildToken::of(devInfo.device);
  return true;
}

void RendererState::unapplySlot(std::uint32_t slotIndex) {
  if (slotIndex >= slots.size()) return;
  Slot& slot = slots[slotIndex];
  // The staged copies stay valid until the slot's reset, which the next prepare does: copy them
  // out now.
  for (const TextureOp& entry : slot.journal) {
    ReplayOp r;
    r.op = entry;
    r.op.pixels = {};
    // A Create whose image or upload failed released and unbound the id, and that is all a
    // replay can do again (its pixels were never staged).
    if (r.op.kind == TextureOp::Create && entry.pixels.empty()) r.op.kind = TextureOp::Destroy;
    r.offset = replayArena.size();
    r.bytes = entry.pixels.size();
    replayArena.insert(replayArena.end(), entry.pixels.begin(), entry.pixels.end());
    replay.push_back(r);
  }
  slot.journal.clear();
  // The layer passes that prepare recorded never ran: what every cached layer image holds is
  // unknown, so each renders again before it is sampled.
  invalidateLayerCache();
  slot.effects.frameNumber = 0;
  if (slot.journalFallback) fallbackUploaded = false;
  slot.journalFallback = false;
  // What it staged is dead: the next prepare starts the slot over instead of appending behind it.
  slot.used = true;
}
bool RendererState::createSlot(Slot& slot, std::size_t stagingBytes) {
  struct RingSpec {
    Ring& ring;
    VkDeviceSize bytes;
    VkBufferUsageFlags usage;
  };
  const RingSpec specs[]{
      {slot.staging, std::max<VkDeviceSize>(stagingBytes, kMinStagingBytes), VK_BUFFER_USAGE_TRANSFER_SRC_BIT},
      {slot.vertices, kVertexRingBytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT},
      {slot.indices, kIndexRingBytes, VK_BUFFER_USAGE_INDEX_BUFFER_BIT},
      {slot.uniforms, kUniformRingBytes, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT},
  };
  for (const RingSpec& spec : specs) {
    if (!createBuffer(spec.bytes, spec.usage, spec.ring.buffer)) return false;
    spec.ring.offsets = SlotRing(spec.bytes);
  }
  slot.vertexSet = allocateSet(vertexUniformLayout);
  slot.fragmentSet = allocateSet(fragmentUniformLayout);
  if (!slot.vertexSet.set || !slot.fragmentSet.set) return false;
  writeUniformSet(slot.vertexSet, slot.uniforms.buffer.buffer, kVertexUniformBytes);
  writeUniformSet(slot.fragmentSet, slot.uniforms.buffer.buffer, kFragmentUniformRange);
  slot.oneOffs.reserve(8);
  slot.poolReleases.reserve(8);
  slot.releases.reserve(16);
  slot.setReleases.reserve(16);
  slot.framebufferReleases.reserve(4);
  slot.journal.reserve(16);
  return true;
}

void RendererState::releaseSlotHoldings(Slot& slot) {
  for (OneOff& o : slot.oneOffs) {
    destroyBuffer(o.buffer);
    freeSet(o.vertexSet);
    freeSet(o.fragmentSet);
  }
  slot.oneOffs.clear();
  for (GpuTexture& t : slot.releases) destroyTexture(t);
  stats.imagesLive -= slot.releases.size();
  slot.releases.clear();
  for (DescriptorRef& set : slot.setReleases) freeSet(set);
  slot.setReleases.clear();
  for (VkFramebuffer fb : slot.framebufferReleases) dfn.vkDestroyFramebuffer(device(), fb, allocator());
  slot.framebufferReleases.clear();
  for (PoolImage& image : slot.poolReleases) destroyPoolImage(image);
  slot.poolReleases.clear();
}

void RendererState::destroySlot(Slot& slot) {
  releaseSlotHoldings(slot);
  for (Ring* ring : {&slot.staging, &slot.vertices, &slot.indices, &slot.uniforms}) destroyBuffer(ring->buffer);
  freeSet(slot.vertexSet);
  freeSet(slot.fragmentSet);
  for (DescriptorRef& set : slot.effects.layerSets) freeSet(set);
  for (DescriptorRef& set : slot.effects.sceneSets) freeSet(set);
  slot.effects = {};
}

void RendererState::beginSlot(std::uint32_t index, std::uint64_t frameNumber, bool prepare) {
  Slot& slot = slots[index];
  const bool sameUse = index == lastSlot && frameNumber <= slot.frameNumber && !(prepare && slot.used);
  lastSlot = index;
  if (sameUse) return;
  slot.frameNumber = std::max(slot.frameNumber, frameNumber);
  slot.used = false;
  // The GPU work recorded with this slot has completed (the host's promise): its one-off buffers
  // and the textures, descriptor sets and framebuffers released through it go now.
  releaseSlotHoldings(slot);
  retireShaderUses(index);
  slot.journal.clear();
  slot.journalFallback = false;
  // Its effect descriptor sets are free to rewrite. What its last prepare recorded stays known:
  // a draw of that frame may still follow (in a new command buffer).
  slot.effects.layerSetsUsed = 0;
  slot.effects.sceneSetsUsed = 0;

  // A ring that overflowed since the last reset is replaced by one of the size it needed. The
  // overflow must be read before reset() clears it.
  struct RingSpec {
    Ring& ring;
    VkBufferUsageFlags usage;
  };
  const RingSpec specs[]{
      {slot.staging, VK_BUFFER_USAGE_TRANSFER_SRC_BIT},
      {slot.vertices, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT},
      {slot.indices, VK_BUFFER_USAGE_INDEX_BUFFER_BIT},
      {slot.uniforms, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT},
  };
  for (const RingSpec& spec : specs) {
    const bool grow = spec.ring.offsets.overflowNeeded() != 0;
    spec.ring.offsets.reset();
    if (!grow) continue;
    destroyBuffer(spec.ring.buffer);
    if (!createBuffer(spec.ring.offsets.capacity(), spec.usage, spec.ring.buffer)) {
      spec.ring.offsets = SlotRing(0);  // every call takes a one-off until a later reset grows it
      continue;
    }
    ++stats.buffersGrown;
    if (&spec.ring == &slot.uniforms) {
      writeUniformSet(slot.vertexSet, slot.uniforms.buffer.buffer, kVertexUniformBytes);
      writeUniformSet(slot.fragmentSet, slot.uniforms.buffer.buffer, kFragmentUniformRange);
    }
  }
}

bool RendererState::reserve(Slot& slot, Ring& ring, VkBufferUsageFlags usage, VkDeviceSize bytes, VkDeviceSize align,
                            bool uniform, Reservation& out) {
  out = {};
  if (const std::uint64_t at = ring.offsets.allocate(bytes, align); at != UINT64_MAX) {
    out.buffer = ring.buffer;
    out.offset = at;
    out.vertexSet = slot.vertexSet;
    out.fragmentSet = slot.fragmentSet;
    return true;
  }
  OneOff o;
  if (!createBuffer(bytes, usage, o.buffer)) return false;
  if (uniform) {
    o.vertexSet = allocateSet(vertexUniformLayout);
    o.fragmentSet = allocateSet(fragmentUniformLayout);
    if (!o.vertexSet.set || !o.fragmentSet.set) {
      destroyBuffer(o.buffer);
      freeSet(o.vertexSet);
      freeSet(o.fragmentSet);
      return false;
    }
    writeUniformSet(o.vertexSet, o.buffer.buffer, kVertexUniformBytes);
    writeUniformSet(o.fragmentSet, o.buffer.buffer, kFragmentUniformRange);
  }
  ++stats.buffersGrown;
  slot.oneOffs.push_back(o);
  out.buffer = o.buffer;
  out.vertexSet = o.vertexSet;
  out.fragmentSet = o.fragmentSet;
  return true;
}

}  // namespace wb::vulkan::detail

namespace wb::vulkan {

namespace detail {

// In an upright W x H image, ROTATE_90 takes the point (x, y) to (H - y, x), ROTATE_180 to
// (W - x, H - y) and ROTATE_270 to (y, W - x), y down. In clip space, y up, those are (y, -x),
// (-x, -y) and (-y, x).
std::optional<Turn> turnFor(VkSurfaceTransformFlagBitsKHR t) {
  if (t == VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR) return Turn{{1, 0, 0, 1}};
  if (t == VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR) return Turn{{0, -1, 1, 0}};
  if (t == VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR) return Turn{{-1, 0, 0, -1}};
  if (t == VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR) return Turn{{0, 1, -1, 0}};
  return std::nullopt;
}

VkExtent2D uprightExtent(VkExtent2D attachment, VkSurfaceTransformFlagBitsKHR t) {
  if (t == VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR || t == VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR)
    return {attachment.height, attachment.width};
  return attachment;
}

VkRect2D turnedRect(VkRect2D upright, VkExtent2D uprightSize, VkSurfaceTransformFlagBitsKHR t) {
  const auto [x, y] = upright.offset;
  const auto [w, h] = upright.extent;
  // The gaps to the upright image's right and bottom edges.
  const std::int32_t right = static_cast<std::int32_t>(uprightSize.width) - x - static_cast<std::int32_t>(w);
  const std::int32_t bottom = static_cast<std::int32_t>(uprightSize.height) - y - static_cast<std::int32_t>(h);
  if (t == VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR) return {{bottom, x}, {h, w}};
  if (t == VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR) return {{right, bottom}, {w, h}};
  if (t == VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR) return {{y, right}, {h, w}};
  return upright;
}

VkViewport flippedViewport(VkExtent2D extent) {
  const float w = static_cast<float>(extent.width), h = static_cast<float>(extent.height);
  return {0.0f, h, w, -h, 0.0f, 1.0f};
}

const RendererState& RendererAccess::state(const Renderer& renderer) { return renderer.impl_->state; }
RendererState& RendererAccess::state(Renderer& renderer) { return renderer.impl_->state; }
bool RendererAccess::owns(const Renderer& renderer, const Frame& frame) {
  return renderer.impl_->frameOf(frame) != nullptr;
}
Renderer::Impl& RendererAccess::impl(Renderer& renderer) { return *renderer.impl_; }
void RendererAccess::injectLayerImageFailures(Renderer& renderer, std::uint32_t n) {
  renderer.impl_->state.injectedImageFailures = n;
}
void RendererAccess::injectRecreateFailure(Renderer& renderer) { renderer.impl_->failNextRecreate = true; }
void RendererAccess::injectLayerExtentLimit(Renderer& renderer, int px) {
  renderer.impl_->state.injectedExtentLimit = std::max(px, 0);
}

}  // namespace detail

Renderer::Impl::Impl(std::uint32_t framesInFlight) : exchange(framesInFlight) {
  formatOf = [this](TextureId id) -> std::optional<PixelFormat> {
    if (const auto it = state.textures.find(id); it != state.textures.end()) return it->second.desc.format;
    // Host images are sampled like the renderer's own RGBA8 textures.
    if (state.externals.contains(id)) return PixelFormat::RGBA8;
    return std::nullopt;
  };
}

const detail::FrameData* Renderer::Impl::frameOf(const Frame& frame) const {
  const detail::FrameData* data = detail::FrameAccess::data(frame);
  // A frame taken before the last recreate belongs to the old device's textures.
  return data && exchange.owns(frame) && data->generation == exchange.generation() ? data : nullptr;
}

bool Renderer::Impl::stageWindow(const detail::FrameData& data, WindowId window, const detail::Target& target,
                                 VkExtent2D extent, std::uint32_t slotIndex, detail::StagedWindow& out,
                                 const detail::WindowEffects* fx, VkSurfaceTransformFlagBitsKHR transform) {
  detail::RendererState& s = state;
  out = {};
  const std::optional<detail::Turn> turn = detail::turnFor(transform);
  if (!turn) return false;
  const detail::WindowSnapshot* snapshot = nullptr;
  for (const detail::WindowSnapshot& w : data.captured())
    if (w.window == window) snapshot = &w;
  if (!snapshot) return false;
  const DrawList& list = snapshot->list;
  if (!indicesInRange(list)) return false;
  out.list = &list;

  const VkExtent2D upright = detail::uprightExtent(extent, transform);
  out.width = toInt(upright.width);
  out.height = toInt(upright.height);
  out.attachment = extent;
  out.transform = transform;
  // The slot is begun even for an empty plan: render to image records with its framebuffer (and
  // marks the slot as its last user) either way, so a later reset of the slot within this frame
  // would release what this command buffer uses.
  detail::Slot& slot = s.slots[slotIndex];
  s.beginSlot(slotIndex, data.number, false);
  slot.used = true;
  // With the window's prepared effects, composites are planned too (and the content of a layer
  // draws in its layer's pass); without, every layer's content draws plainly.
  wb::detail::planDraws(list, out.width, out.height, target.output, target.desc.sdrWhiteScale, formatOf, plan,
                        fx != nullptr);
  if (plan.empty()) return true;
  const VkDeviceSize vertexBytes = list.vertices.size() * sizeof(Vertex);
  const VkDeviceSize indexBytes = list.indices.size() * sizeof(std::uint32_t);
  // A composite's record holds LayerUniforms or CustomUniforms.
  out.uniformStride =
      alignUp(std::max(fx ? kFragmentUniformRange : kFragmentUniformBytes, kVertexUniformBytes), s.uniformAlign);
  const VkDeviceSize uniformBytes = out.uniformStride * (plan.size() + 1) + kFragmentUniformRange;
  detail::Reservation& v = out.vertices;
  detail::Reservation& i = out.indices;
  detail::Reservation& u = out.uniforms;
  if (!s.reserve(slot, slot.vertices, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vertexBytes, kGeometryAlign, false, v) ||
      !s.reserve(slot, slot.indices, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, indexBytes, kGeometryAlign, false, i) ||
      !s.reserve(slot, slot.uniforms, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, uniformBytes, s.uniformAlign, true, u))
    return false;
  // Dynamic offsets are 32-bit.
  if (u.offset + uniformBytes > UINT32_MAX) return false;

  // CPU copies into persistently mapped memory: legal inside the host's pass.
  std::memcpy(v.buffer.mapped + v.offset, list.vertices.data(), vertexBytes);
  std::memcpy(i.buffer.mapped + i.offset, list.indices.data(), indexBytes);
  wb::detail::VertexUniforms vu{.viewport = {static_cast<float>(out.width), static_cast<float>(out.height), 0, 0}};
  std::ranges::copy(turn->m, vu.turn);
  std::memcpy(u.buffer.mapped + u.offset, &vu, sizeof vu);
  for (std::size_t k = 0; k < plan.size(); ++k) {
    std::byte* record = u.buffer.mapped + u.offset + out.uniformStride * (k + 1);
    const wb::detail::PlannedDraw& d = plan[k];
    const bool composite = d.uniforms.mode == static_cast<std::int32_t>(wb::detail::FragMode::Layer) ||
                           d.uniforms.mode == static_cast<std::int32_t>(wb::detail::FragMode::Backdrop);
    if (!composite || !fx || d.layer >= list.layers.size() || d.layer >= fx->images.size()) {
      std::memcpy(record, &d.uniforms, sizeof d.uniforms);
      continue;
    }
    const DrawLayer& l = list.layers[d.layer];
    if (s.customPipeline(&target, l)) {
      wb::detail::CustomUniforms cu;
      wb::detail::customUniforms(l, target.output, target.desc.sdrWhiteScale, cu);
      std::memcpy(record, &cu, sizeof cu);
      continue;
    }
    wb::detail::LayerUniforms lu;
    wb::detail::layerUniforms(l, target.output, target.desc.sdrWhiteScale, lu);
    if (!wb::detail::isBackdrop(l) && fx->images[d.layer][1] < 0) lu.spreadKind = -1;  // the content alone
    std::memcpy(record, &lu, sizeof lu);
  }
  s.flush(v.buffer, v.offset, vertexBytes);
  s.flush(i.buffer, i.offset, indexBytes);
  s.flush(u.buffer, u.offset, uniformBytes);
  out.empty = false;
  return true;
}

void Renderer::Impl::recordDraws(VkCommandBuffer cmd, const detail::Target& target,
                                 const detail::StagedWindow& staged) {
  if (staged.empty) return;
  detail::RendererState& s = state;
  const detail::DeviceFns& f = s.dfn;
  const detail::Reservation& v = staged.vertices;
  const detail::Reservation& u = staged.uniforms;
  f.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, target.pipeline);
  const VkViewport vp = detail::flippedViewport(staged.attachment);
  f.vkCmdSetViewport(cmd, 0, 1, &vp);
  f.vkCmdBindVertexBuffers(cmd, 0, 1, &v.buffer.buffer, &v.offset);
  f.vkCmdBindIndexBuffer(cmd, staged.indices.buffer.buffer, staged.indices.offset, VK_INDEX_TYPE_UINT32);
  const auto vertexOffset = static_cast<std::uint32_t>(u.offset);
  f.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, s.pipelineLayout, 1, 1, &u.vertexSet.set, 1,
                            &vertexOffset);
  for (std::size_t k = 0; k < plan.size(); ++k) {
    const wb::detail::PlannedDraw& d = plan[k];
    const VkRect2D scissor = detail::turnedRect(
        {{d.scissor.x, d.scissor.y},
         {static_cast<std::uint32_t>(d.scissor.w), static_cast<std::uint32_t>(d.scissor.h)}},
        {static_cast<std::uint32_t>(staged.width), static_cast<std::uint32_t>(staged.height)}, staged.transform);
    f.vkCmdSetScissor(cmd, 0, 1, &scissor);
    // planDraws names an unregistered texture only for kWhiteTexture.
    const VkDescriptorSet texture = s.textureSet(d.texture, d.filter);
    const VkDescriptorSet sets[2]{texture ? texture : s.fallbackWhite.set.set, u.fragmentSet.set};
    const auto fragmentOffset = static_cast<std::uint32_t>(u.offset + staged.uniformStride * (k + 1));
    f.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, s.pipelineLayout, 2, 2, sets, 1, &fragmentOffset);
    f.vkCmdDrawIndexed(cmd, d.indexCount, 1, d.indexOffset, 0, 0);
  }
  s.stats.drawCalls += plan.size();
}

bool Renderer::Impl::drawUnder(const detail::UnderImage& under, VkCommandBuffer cmd, const detail::Target& target,
                               VkExtent2D extent, VkSurfaceTransformFlagBitsKHR transform, std::uint32_t slotIndex) {
  detail::RendererState& s = state;
  const std::optional<detail::Turn> turn = detail::turnFor(transform);
  if (!turn || !target.layerPipeline || !s.fallbackUploaded) return false;
  detail::Slot& slot = s.slots[slotIndex];
  const float w = static_cast<float>(under.extent.width), h = static_cast<float>(under.extent.height);
  const Vertex quad[4]{{{0, 0}, {0, 0}, 0xffffffffu},
                       {{w, 0}, {1, 0}, 0xffffffffu},
                       {{0, h}, {0, 1}, 0xffffffffu},
                       {{w, h}, {1, 1}, 0xffffffffu}};
  const std::uint32_t indices[6]{0, 1, 2, 2, 1, 3};
  const VkDeviceSize stride = alignUp(kVertexUniformBytes, s.uniformAlign);
  const VkDeviceSize uniformBytes = stride + kFragmentUniformRange;
  detail::Reservation v, i, u;
  if (!s.reserve(slot, slot.vertices, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, sizeof quad, kGeometryAlign, false, v) ||
      !s.reserve(slot, slot.indices, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, sizeof indices, kGeometryAlign, false, i) ||
      !s.reserve(slot, slot.uniforms, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, uniformBytes, s.uniformAlign, true, u) ||
      u.offset + uniformBytes > UINT32_MAX)
    return false;
  const VkExtent2D upright = detail::uprightExtent(extent, transform);
  wb::detail::VertexUniforms vu{
      .viewport = {static_cast<float>(upright.width), static_cast<float>(upright.height), 0, 0}};
  std::ranges::copy(turn->m, vu.turn);
  const wb::detail::LayerUniforms fu = detail::opaqueUniforms(under.extent, target.output, target.desc.sdrWhiteScale);
  std::memcpy(v.buffer.mapped + v.offset, quad, sizeof quad);
  std::memcpy(i.buffer.mapped + i.offset, indices, sizeof indices);
  std::memcpy(u.buffer.mapped + u.offset, &vu, sizeof vu);
  std::memcpy(u.buffer.mapped + u.offset + stride, &fu, sizeof fu);
  s.flush(v.buffer, v.offset, sizeof quad);
  s.flush(i.buffer, i.offset, sizeof indices);
  s.flush(u.buffer, u.offset, uniformBytes);

  const detail::DeviceFns& f = s.dfn;
  f.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, target.layerPipeline);
  const VkViewport vp = detail::flippedViewport(extent);
  f.vkCmdSetViewport(cmd, 0, 1, &vp);
  const VkRect2D scissor{{0, 0}, extent};
  f.vkCmdSetScissor(cmd, 0, 1, &scissor);
  f.vkCmdBindVertexBuffers(cmd, 0, 1, &v.buffer.buffer, &v.offset);
  f.vkCmdBindIndexBuffer(cmd, i.buffer.buffer, i.offset, VK_INDEX_TYPE_UINT32);
  const VkDescriptorSet sets[3]{u.vertexSet.set, under.set, u.fragmentSet.set};
  const std::uint32_t offsets[2]{static_cast<std::uint32_t>(u.offset), static_cast<std::uint32_t>(u.offset + stride)};
  f.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, s.layerPipelineLayout, 1, 3, sets, 2, offsets);
  f.vkCmdDrawIndexed(cmd, 6, 1, 0, 0, 0);
  ++s.stats.drawCalls;
  return true;
}

Renderer::Renderer(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

Renderer::~Renderer() = default;

std::unique_ptr<Renderer> Renderer::create(const RendererCreateInfo& info, std::string* error) {
  std::string why = infoError(info);
  const auto fail = [&](std::string message) -> std::unique_ptr<Renderer> {
    if (error) *error = std::move(message);
    return nullptr;
  };
  if (!why.empty()) return fail(why);

  auto impl = std::make_unique<Impl>(info.framesInFlight);
  detail::RendererState& s = impl->state;
  if (!s.initDevice(info, why)) return fail(why);
  s.targets.reserve(info.targets.size() + 4);
  for (const TargetDesc& desc : info.targets)
    if (!s.addTarget(desc, why)) return fail(why);
  return std::unique_ptr<Renderer>(new Renderer(std::move(impl)));
}

std::size_t Renderer::trimMemory() {
  detail::RendererState& s = impl_->state;
  return deviceLost() || (s.scenes && s.scenes->busy()) ? 0 : s.trimEffects();
}

bool Renderer::hasScene(WindowId window) const {
  const detail::RendererState& s = impl_->state;
  const std::lock_guard lock(s.sceneWindowsMutex);
  return std::ranges::find(s.sceneWindows, window) != s.sceneWindows.end();
}

void Renderer::setDeviceLost() { impl_->lost.store(true, std::memory_order_relaxed); }

bool Renderer::deviceLost() const { return impl_->lost.load(std::memory_order_relaxed); }

void Renderer::releaseDevice() {
  if (impl_->state.scenes && impl_->state.scenes->busy()) return;
  impl_->lost.store(true, std::memory_order_relaxed);
  impl_->state.releaseObjects();
}

bool Renderer::recreate(const RendererCreateInfo& info, std::string* error) {
  detail::RendererState& s = impl_->state;
  std::string why = infoError(info);
  const auto fail = [&](std::string message) {
    if (error) *error = std::move(message);
    return false;
  };
  if (!why.empty()) return fail(why);
  if (s.scenes && s.scenes->busy()) return fail("wb::vulkan: recreate: called from a Scene's callback");
  // info.targets lists the host's live targets (declared at create or with addTarget; not a
  // Presenter's, nor a retired one) in id order, each with its render pass on the new device.
  std::size_t hostTargets = 0;
  for (const detail::Target& t : s.targets) {
    if (t.presenterOwned || t.retired) continue;
    if (hostTargets < info.targets.size() && !sameDeclaration(info.targets[hostTargets], t.declared))
      return fail("wb::vulkan: recreate: info.targets[" + std::to_string(hostTargets) + "] differs from the target " +
                  "it stands for (only its render pass handle may change)");
    ++hostTargets;
  }
  if (info.targets.size() != hostTargets)
    return fail("wb::vulkan: recreate: info.targets has " + std::to_string(info.targets.size()) +
                " target(s), and the renderer has " + std::to_string(hostTargets) +
                " (every target declared at create or with addTarget, in id order, except a Presenter's)");

  // From here on nothing is left on the old device, whatever happens on the new one.
  impl_->lost.store(true, std::memory_order_relaxed);
  s.releaseObjects();
  impl_->exchange.reset();
  if (impl_->failNextRecreate) {
    impl_->failNextRecreate = false;
    return fail("wb::vulkan: recreate: injected failure (RendererAccess::injectRecreateFailure)");
  }
  if (!s.initDevice(info, why)) {
    s.releaseObjects();
    return fail(why);
  }
  std::size_t next = 0;  // the next of info.targets
  for (detail::Target& t : s.targets) {
    if (t.retired) continue;
    TargetDesc desc = t.declared;
    if (!t.presenterOwned) {
      desc.renderPass = info.targets[next++].renderPass;
    } else if (desc.renderPass != VK_NULL_HANDLE) {
      // A Presenter's pass belonged to the old device: Presenter::recreate rebuilds it.
      t.retired = true;
      continue;
    }
    detail::Target rebuilt;
    if (!s.buildTarget(desc, rebuilt, why)) {
      s.releaseObjects();
      return fail(why);
    }
    rebuilt.presenterOwned = t.presenterOwned;
    t = rebuilt;
  }
  impl_->lost.store(false, std::memory_order_relaxed);
  return true;
}

ShaderId Renderer::registerShader(std::span<const std::uint32_t> spirv, std::string* error) {
  return registerShaderAs(wb::detail::nextShaderId(), spirv, error);
}

ShaderId Renderer::registerShaderAs(ShaderId id, std::span<const std::uint32_t> spirv, std::string* error) {
  detail::RendererState& s = impl_->state;
  const auto fail = [&](std::string why) {
    if (error) *error = std::move(why);
    return ShaderId::Invalid;
  };
  if (id == ShaderId::Invalid) return fail("wb::vulkan: registerShader: ShaderId::Invalid");
  if (s.customShaders.contains(id))
    return fail("wb::vulkan: registerShader: shader id " + std::to_string(static_cast<std::uint32_t>(id)) +
                " is already registered");
  if (deviceLost() || !s.pipelineLayout) return fail("wb::vulkan: registerShader: the renderer is lost (recreate it first)");
  if (spirv.empty()) return fail("wb::vulkan: registerShader: the SPIR-V is empty");
  if (!wb::detail::isFragmentSpirv(spirv))
    return fail("wb::vulkan: registerShader: the SPIR-V is not a fragment shader with an entry point \"main\"");
  detail::CustomShaderEntry entry;
  entry.spirv.assign(spirv.begin(), spirv.end());
  std::string why;
  if (!s.createCustomShader(id, entry, true, why)) return fail(why);
  s.customShaders.emplace(id, std::move(entry));
  s.stats.customShadersLive = s.customShaders.size();
  return id;
}

void Renderer::releaseShader(ShaderId id) { impl_->state.releaseCustomShader(id); }

std::optional<TargetId> Renderer::addTarget(const TargetDesc& desc, std::string* error) {
  detail::RendererState& s = impl_->state;
  std::string why;
  // Released or a failed recreate: no pipeline objects, and maybe no device.
  if (deviceLost() || !s.pipelineLayout) why = "wb::vulkan: addTarget: the renderer is lost (recreate it first)";
  if (!why.empty() || !s.addTarget(desc, why)) {
    if (error) *error = std::move(why);
    return std::nullopt;
  }
  return TargetId{static_cast<std::uint32_t>(s.targets.size() - 1)};
}

void Renderer::createTexture(TextureId id, const TextureDesc& desc, std::span<const std::byte> pixels) {
  impl_->exchange.createTexture(id, desc, pixels);
}

void Renderer::updateTexture(TextureId id, int x, int y, int w, int h, std::span<const std::byte> pixels) {
  impl_->exchange.updateTexture(id, x, y, w, h, pixels);
}

void Renderer::destroyTexture(TextureId id) { impl_->exchange.destroyTexture(id); }

void Renderer::render(std::span<const FrameOutput> outputs) { impl_->exchange.capture(outputs); }

Frame Renderer::takeFrame() { return impl_->exchange.take(); }

const detail::FrameData* Renderer::Impl::preparable(const Frame& frame) const {
  if (lost.load(std::memory_order_relaxed)) return nullptr;
  const detail::FrameData* data = frameOf(frame);
  return data && data->number >= lastPrepared ? data : nullptr;
}

void Renderer::Impl::prepareTextures(const detail::FrameData& data, VkCommandBuffer cmd, std::uint32_t slot) {
  detail::RendererState& s = state;
  detail::Slot& sl = s.slots[slot];
  // A redraw of the last frame (the idle path) begins a new use of the slot too.
  s.beginSlot(slot, data.number, true);
  // The fallback white and the ops of a command buffer that never reached the queue
  // (unapplySlot): they precede every op the exchange still holds. For a frame already prepared
  // this does nothing, unless that prepare's command buffer never reached the queue (a frame
  // presented again after Presenter::present returned Failed).
  if (!s.fallbackUploaded) {
    const std::byte white[4]{std::byte{255}, std::byte{255}, std::byte{255}, std::byte{255}};
    s.fallbackUploaded = s.upload(sl, cmd, s.fallbackWhite, 0, 0, 1, 1, white, true);
    sl.journalFallback = s.fallbackUploaded;
  }
  for (detail::ReplayOp& r : s.replay) {
    r.op.pixels = std::span<const std::byte>(s.replayArena).subspan(r.offset, r.bytes);
    s.apply(sl, cmd, r.op);
  }
  s.replay.clear();
  s.replayArena.clear();
  if (data.number == lastPrepared) return;
  exchange.drainOps(data.opSequence, [&](const detail::TextureOp& op) { s.apply(sl, cmd, op); });
  exchange.markPrepared(data.number);
  lastPrepared = data.number;
  ++s.stats.framesPrepared;
}

bool Renderer::prepare(Frame& frame, VkCommandBuffer cmd, std::uint32_t slot, const PrepareInfo& info) {
  const detail::RendererState& s = impl_->state;
  if (s.scenes && s.scenes->calling()) return false;
  const detail::FrameData* data = impl_->preparable(frame);
  if (!data || cmd == VK_NULL_HANDLE || slot >= s.slots.size()) return false;
  impl_->prepareTextures(*data, cmd, slot);
  impl_->beginEffects(*data, slot);
  for (const detail::WindowSnapshot& w : data->captured()) {
    detail::UnderImage under;
    for (const SceneImage& si : info.scenes) {
      if (si.window == w.window && si.view != VK_NULL_HANDLE && si.extent.width > 0 && si.extent.height > 0) {
        under = {si.view, VK_NULL_HANDLE, si.extent};
        break;
      }
    }
    impl_->prepareWindowEffects(w, cmd, slot, under.view ? &under : nullptr);
  }
  impl_->endEffects(slot);
  return true;
}

bool Renderer::draw(const Frame& frame, WindowId window, VkCommandBuffer cmd, const DrawTarget& target) {
  detail::RendererState& s = impl_->state;
  if (deviceLost() || (s.scenes && s.scenes->calling())) return false;
  const detail::FrameData* data = impl_->frameOf(frame);
  if (!data || cmd == VK_NULL_HANDLE || target.slot >= s.slots.size()) return false;
  const auto targetIndex = static_cast<std::size_t>(target.target);
  if (targetIndex >= s.targets.size()) return false;
  const detail::Target& t = s.targets[targetIndex];
  if (!t.pipeline) return false;  // retired
  // A null-renderPass target is drawn only under dynamic rendering (its own pass is renderToImage's).
  if (t.ownRenderPass) return false;
  if (target.extent.width == 0 || target.extent.height == 0) return false;
  // The fallback white texture is uploaded by the first prepare; never preparing is unsupported.
  if (!s.fallbackUploaded) return false;
  // The effects this slot's prepare recorded for the window of this frame; none (plain content)
  // when the frame was not prepared with this slot or a later prepare ran.
  const detail::WindowEffects* fx = impl_->effectsForDraw(target.slot, data->number, window);
  detail::StagedWindow staged;
  if (!impl_->stageWindow(*data, window, t, target.extent, target.slot, staged, fx, target.transform)) return false;
  if (fx) impl_->recordEffectDraws(cmd, t, staged, *staged.list, *fx, target.slot);
  else impl_->recordDraws(cmd, t, staged);
  return true;
}

TextureId Renderer::registerExternal(Context& ctx, VkImageView view, VkImageLayout layout, int width, int height) {
  if (view == VK_NULL_HANDLE || width <= 0 || height <= 0) return TextureId::Invalid;
  const TextureId id = ctx.createExternalTexture({width, height, PixelFormat::RGBA8});
  if (id != TextureId::Invalid) setExternalTexture(id, view, layout);
  return id;
}

void Renderer::setExternalTexture(TextureId id, VkImageView view, VkImageLayout layout) {
  // The built-in white (Context's TextureId{1}) is never replaced.
  if (id == TextureId::Invalid || id == TextureId{1}) return;
  impl_->exchange.bindExternal(id, view, layout);
}

bool Renderer::hasExternalTexture(TextureId id) const { return impl_->state.externals.contains(id); }

bool Renderer::hasTexture(TextureId id) const { return impl_->state.textures.contains(id); }

const Renderer::Stats& Renderer::stats() const {
  Stats& stats = impl_->state.stats;
  stats.framesAllocated = impl_->exchange.framesAllocated();
  stats.queuedOpBytes = impl_->exchange.queuedBytes();
  return stats;
}

}  // namespace wb::vulkan
