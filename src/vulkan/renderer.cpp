// wb::vulkan::Renderer: the public API, the per-slot rings, prepare and draw (decisions "The
// two-call frame", "Slots and frames in flight", "Snapshots and threads").

#include <algorithm>
#include <climits>
#include <cstring>
#include <utility>

#include "renderer_detail.hpp"
#include "widgetbox/context.hpp"

namespace wb::vulkan {

namespace {

constexpr VkDeviceSize kVertexRingBytes = 256u << 10;
constexpr VkDeviceSize kIndexRingBytes = 64u << 10;
constexpr VkDeviceSize kUniformRingBytes = 64u << 10;
constexpr VkDeviceSize kMinStagingBytes = 4096;
constexpr VkDeviceSize kGeometryAlign = 16;
constexpr std::uint32_t kMaxFramesInFlight = 8;
// The shader's uniform blocks: VertexUniforms (vec4 viewport) and FragmentUniforms.
constexpr VkDeviceSize kVertexUniformBytes = 4 * sizeof(float);
constexpr VkDeviceSize kFragmentUniformBytes = sizeof(wb::detail::FragmentUniforms);

VkDeviceSize alignUp(VkDeviceSize v, VkDeviceSize a) { return (v + a - 1) / a * a; }

// Indices past the vertex array would make the GPU read outside the vertex buffer.
bool indicesInRange(const DrawList& list) {
  const std::size_t n = list.vertices.size();
  return std::ranges::all_of(list.indices, [n](std::uint32_t i) { return i < n; });
}

int toInt(std::uint32_t v) { return static_cast<int>(std::min<std::uint32_t>(v, INT_MAX)); }

}  // namespace

}  // namespace wb::vulkan

namespace wb::vulkan::detail {

RendererState::~RendererState() {
  if (!dfn.vkDestroyBuffer) return;  // the device functions never loaded: nothing was created
  const VkDevice d = device();
  for (Slot& slot : slots) destroySlot(slot);
  for (auto& [id, texture] : textures) destroyTexture(texture);
  textures.clear();
  for (auto& [id, external] : externals) freeSet(external.set);
  externals.clear();
  for (CachedFramebuffer& fb : framebuffers) dfn.vkDestroyFramebuffer(d, fb.framebuffer, allocator());
  framebuffers.clear();
  destroyTexture(fallbackWhite);
  for (Target& target : targets) destroyTarget(target);
  for (VkDescriptorPool pool : pools) dfn.vkDestroyDescriptorPool(d, pool, allocator());
  if (sampler) dfn.vkDestroySampler(d, sampler, allocator());
  if (pipelineLayout) dfn.vkDestroyPipelineLayout(d, pipelineLayout, allocator());
  for (VkDescriptorSetLayout layout : {emptyLayout, vertexUniformLayout, textureLayout, fragmentUniformLayout})
    if (layout) dfn.vkDestroyDescriptorSetLayout(d, layout, allocator());
  if (vertexShader) dfn.vkDestroyShaderModule(d, vertexShader, allocator());
  if (fragmentShader) dfn.vkDestroyShaderModule(d, fragmentShader, allocator());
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
  writeUniformSet(slot.fragmentSet, slot.uniforms.buffer.buffer, kFragmentUniformBytes);
  slot.oneOffs.reserve(8);
  slot.releases.reserve(16);
  slot.setReleases.reserve(16);
  slot.framebufferReleases.reserve(4);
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
}

void RendererState::destroySlot(Slot& slot) {
  releaseSlotHoldings(slot);
  for (Ring* ring : {&slot.staging, &slot.vertices, &slot.indices, &slot.uniforms}) destroyBuffer(ring->buffer);
  freeSet(slot.vertexSet);
  freeSet(slot.fragmentSet);
}

void RendererState::beginSlot(Slot& slot, std::uint64_t frameNumber) {
  if (slot.frameNumber == frameNumber) return;
  slot.frameNumber = frameNumber;
  // The GPU work recorded with this slot has completed (the host's promise): its one-off buffers
  // and the textures, descriptor sets and framebuffers released through it go now.
  releaseSlotHoldings(slot);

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
      writeUniformSet(slot.fragmentSet, slot.uniforms.buffer.buffer, kFragmentUniformBytes);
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
    writeUniformSet(o.fragmentSet, o.buffer.buffer, kFragmentUniformBytes);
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

const RendererState& RendererAccess::state(const Renderer& renderer) { return renderer.impl_->state; }
RendererState& RendererAccess::state(Renderer& renderer) { return renderer.impl_->state; }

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
  return data && exchange.owns(frame) ? data : nullptr;
}

bool Renderer::Impl::stageWindow(const detail::FrameData& data, WindowId window, const detail::Target& target,
                                 VkExtent2D extent, std::uint32_t slotIndex, detail::StagedWindow& out) {
  detail::RendererState& s = state;
  out = {};
  const detail::WindowSnapshot* snapshot = nullptr;
  for (const detail::WindowSnapshot& w : data.captured())
    if (w.window == window) snapshot = &w;
  if (!snapshot) return false;
  const DrawList& list = snapshot->list;
  if (!indicesInRange(list)) return false;

  out.width = toInt(extent.width);
  out.height = toInt(extent.height);
  wb::detail::planDraws(list, out.width, out.height, target.output, target.desc.sdrWhiteScale, formatOf, plan);
  if (plan.empty()) return true;

  detail::Slot& slot = s.slots[slotIndex];
  s.beginSlot(slot, data.number);
  const VkDeviceSize vertexBytes = list.vertices.size() * sizeof(Vertex);
  const VkDeviceSize indexBytes = list.indices.size() * sizeof(std::uint32_t);
  out.uniformStride = alignUp(std::max(kFragmentUniformBytes, kVertexUniformBytes), s.uniformAlign);
  const VkDeviceSize uniformBytes = out.uniformStride * (plan.size() + 1);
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
  const float viewport[4]{static_cast<float>(out.width), static_cast<float>(out.height), 0, 0};
  std::memcpy(u.buffer.mapped + u.offset, viewport, sizeof viewport);
  for (std::size_t k = 0; k < plan.size(); ++k)
    std::memcpy(u.buffer.mapped + u.offset + out.uniformStride * (k + 1), &plan[k].uniforms, sizeof plan[k].uniforms);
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
  // Flipped (core since 1.1): ui.vert writes D3D-style NDC, +y up, as SDL_GPU's Vulkan backend
  // expects.
  const VkViewport vp{0.0f, static_cast<float>(staged.height), static_cast<float>(staged.width),
                      -static_cast<float>(staged.height), 0.0f, 1.0f};
  f.vkCmdSetViewport(cmd, 0, 1, &vp);
  f.vkCmdBindVertexBuffers(cmd, 0, 1, &v.buffer.buffer, &v.offset);
  f.vkCmdBindIndexBuffer(cmd, staged.indices.buffer.buffer, staged.indices.offset, VK_INDEX_TYPE_UINT32);
  const auto vertexOffset = static_cast<std::uint32_t>(u.offset);
  f.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, s.pipelineLayout, 1, 1, &u.vertexSet.set, 1,
                            &vertexOffset);
  for (std::size_t k = 0; k < plan.size(); ++k) {
    const wb::detail::PlannedDraw& d = plan[k];
    const VkRect2D scissor{{d.scissor.x, d.scissor.y},
                           {static_cast<std::uint32_t>(d.scissor.w), static_cast<std::uint32_t>(d.scissor.h)}};
    f.vkCmdSetScissor(cmd, 0, 1, &scissor);
    // planDraws names an unregistered texture only for kWhiteTexture.
    const VkDescriptorSet texture = s.textureSet(d.texture);
    const VkDescriptorSet sets[2]{texture ? texture : s.fallbackWhite.set.set, u.fragmentSet.set};
    const auto fragmentOffset = static_cast<std::uint32_t>(u.offset + staged.uniformStride * (k + 1));
    f.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, s.pipelineLayout, 2, 2, sets, 1, &fragmentOffset);
    f.vkCmdDrawIndexed(cmd, d.indexCount, 1, d.indexOffset, 0, 0);
  }
  s.stats.drawCalls += plan.size();
}

Renderer::Renderer(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

Renderer::~Renderer() = default;

std::unique_ptr<Renderer> Renderer::create(const RendererCreateInfo& info, std::string* error) {
  std::string why;
  const auto fail = [&](std::string message) -> std::unique_ptr<Renderer> {
    if (error) *error = std::move(message);
    return nullptr;
  };
  if (!info.getInstanceProcAddr || !info.instance || !info.physicalDevice || !info.device)
    return fail("wb::vulkan: RendererCreateInfo needs getInstanceProcAddr, instance, physicalDevice and device");
  if (info.apiVersion < VK_API_VERSION_1_1) return fail("wb::vulkan: the device's apiVersion must be at least 1.1");
  if (info.framesInFlight < 1 || info.framesInFlight > kMaxFramesInFlight)
    return fail("wb::vulkan: framesInFlight must be 1 to 8, not " + std::to_string(info.framesInFlight));

  auto impl = std::make_unique<Impl>(info.framesInFlight);
  detail::RendererState& s = impl->state;
  s.info = info;
  s.info.targets.clear();
  if (!detail::loadInstance(info.getInstanceProcAddr, info.instance, s.ifn, why)) return fail(why);
  if (!detail::loadDevice(s.ifn, info.device, s.dfn, why)) return fail(why);

  std::uint32_t familyCount = 0;
  s.ifn.vkGetPhysicalDeviceQueueFamilyProperties(info.physicalDevice, &familyCount, nullptr);
  std::vector<VkQueueFamilyProperties> families(familyCount);
  s.ifn.vkGetPhysicalDeviceQueueFamilyProperties(info.physicalDevice, &familyCount, families.data());
  if (info.queueFamily >= familyCount || (families[info.queueFamily].queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0)
    return fail("wb::vulkan: queue family " + std::to_string(info.queueFamily) + " does not support graphics");

  VkPhysicalDeviceProperties props{};
  s.ifn.vkGetPhysicalDeviceProperties(info.physicalDevice, &props);
  s.uniformAlign = std::max<VkDeviceSize>(props.limits.minUniformBufferOffsetAlignment, 1);
  s.nonCoherentAtom = std::max<VkDeviceSize>(props.limits.nonCoherentAtomSize, 1);
  s.copyAlign = std::max<VkDeviceSize>(props.limits.optimalBufferCopyOffsetAlignment, 16);
  s.ifn.vkGetPhysicalDeviceMemoryProperties(info.physicalDevice, &s.memory);

  if (!s.createPipelineObjects(why)) return fail(why);
  if (!s.createTexture({1, 1, PixelFormat::RGBA8}, s.fallbackWhite))
    return fail("wb::vulkan: creating the fallback white texture failed");
  s.slots.resize(info.framesInFlight);
  for (detail::Slot& slot : s.slots)
    if (!s.createSlot(slot, info.stagingBytesPerSlot)) return fail("wb::vulkan: creating a frame slot's buffers failed");
  s.targets.reserve(info.targets.size() + 4);
  for (const TargetDesc& desc : info.targets)
    if (!s.addTarget(desc, why)) return fail(why);
  return std::unique_ptr<Renderer>(new Renderer(std::move(impl)));
}

std::optional<TargetId> Renderer::addTarget(const TargetDesc& desc, std::string* error) {
  detail::RendererState& s = impl_->state;
  std::string why;
  if (!s.addTarget(desc, why)) {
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

bool Renderer::prepare(Frame& frame, VkCommandBuffer cmd, std::uint32_t slot) {
  detail::RendererState& s = impl_->state;
  const detail::FrameData* data = impl_->frameOf(frame);
  if (!data || cmd == VK_NULL_HANDLE || slot >= s.slots.size()) return false;
  if (data->number == impl_->lastPrepared) return true;  // already prepared: nothing again
  if (data->number < impl_->lastPrepared) return false;

  detail::Slot& sl = s.slots[slot];
  s.beginSlot(sl, data->number);
  if (!s.fallbackUploaded) {
    const std::byte white[4]{std::byte{255}, std::byte{255}, std::byte{255}, std::byte{255}};
    s.fallbackUploaded = s.upload(sl, cmd, s.fallbackWhite, 0, 0, 1, 1, white, true);
  }
  impl_->exchange.drainOps(data->opSequence, [&](const detail::TextureOp& op) { s.apply(sl, cmd, op); });
  impl_->exchange.markPrepared(data->number);
  impl_->lastPrepared = data->number;
  ++s.stats.framesPrepared;
  return true;
}

bool Renderer::draw(const Frame& frame, WindowId window, VkCommandBuffer cmd, const DrawTarget& target) {
  detail::RendererState& s = impl_->state;
  const detail::FrameData* data = impl_->frameOf(frame);
  if (!data || cmd == VK_NULL_HANDLE || target.slot >= s.slots.size()) return false;
  const auto targetIndex = static_cast<std::size_t>(target.target);
  if (targetIndex >= s.targets.size()) return false;
  const detail::Target& t = s.targets[targetIndex];
  // A null-renderPass target is drawn only under dynamic rendering (its own pass is renderToImage's).
  if (t.ownRenderPass) return false;
  if (target.extent.width == 0 || target.extent.height == 0) return false;
  // The fallback white texture is uploaded by the first prepare; never preparing is unsupported.
  if (!s.fallbackUploaded) return false;
  detail::StagedWindow staged;
  if (!impl_->stageWindow(*data, window, t, target.extent, target.slot, staged)) return false;
  impl_->recordDraws(cmd, t, staged);
  return true;
}

TextureId Renderer::registerExternal(Context& ctx, VkImageView view, VkImageLayout layout, int width, int height) {
  if (view == VK_NULL_HANDLE || width <= 0 || height <= 0) return TextureId::Invalid;
  const TextureId id = ctx.createExternalTexture({width, height, PixelFormat::RGBA8});
  if (id != TextureId::Invalid) setExternal(id, view, layout);
  return id;
}

void Renderer::setExternal(TextureId id, VkImageView view, VkImageLayout layout) {
  // The built-in white (Context's TextureId{1}) is never replaced.
  if (id == TextureId::Invalid || id == TextureId{1}) return;
  impl_->exchange.bindExternal(id, view, layout);
}

bool Renderer::hasExternal(TextureId id) const { return impl_->state.externals.contains(id); }

bool Renderer::hasTexture(TextureId id) const { return impl_->state.textures.contains(id); }

const Renderer::Stats& Renderer::stats() const {
  Stats& stats = impl_->state.stats;
  stats.framesAllocated = impl_->exchange.framesAllocated();
  stats.queuedOpBytes = impl_->exchange.queuedBytes();
  return stats;
}

}  // namespace wb::vulkan
