#pragma once

// wb::vulkan::Renderer's internals, shared by renderer.cpp (the API, prepare and draw),
// pipelines.cpp (targets and pipelines), textures.cpp (images, buffers and descriptor sets) and
// formats.cpp. Render-thread state unless noted (decisions "Snapshots and threads").

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include <vulkan/vulkan_core.h>

#include "dispatch.hpp"
#include "frame_exchange.hpp"
#include "widgetbox/detail/render_plan.hpp"
#include "widgetbox/vulkan.hpp"

namespace wb::vulkan::detail {

// The output mode of a supported target format, or nullopt for any other format.
std::optional<wb::detail::OutputMode> outputModeFor(VkFormat format);

// "unsupported target format <n>" or "target format <n> does not support blending" when `format`
// cannot be a target on `physicalDevice`; empty when it can.
std::string targetFormatError(const InstanceFns& fns, VkPhysicalDevice physicalDevice, VkFormat format);

// A buffer in its own memory, persistently mapped when host-visible.
struct GpuBuffer {
  VkBuffer buffer = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  std::byte* mapped = nullptr;
  VkDeviceSize size = 0;        // the buffer's size
  VkDeviceSize memorySize = 0;  // the allocation's size
  bool coherent = true;
};

// A descriptor set and the pool it came from (freed individually).
struct DescriptorRef {
  VkDescriptorSet set = VK_NULL_HANDLE;
  VkDescriptorPool pool = VK_NULL_HANDLE;
};

// A texture's GPU side: a device-local image kept in SHADER_READ_ONLY_OPTIMAL, its view and its
// set-2 descriptor set.
struct GpuTexture {
  VkImage image = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkImageView view = VK_NULL_HANDLE;
  DescriptorRef set{};
  TextureDesc desc{0, 0, PixelFormat::RGBA8};
};

// A per-slot ring: the offsets (SlotRing) and the buffer they index.
struct Ring {
  GpuBuffer buffer{};
  SlotRing offsets{0};
};

// A buffer for one overflowing call, released with its slot. Uniform one-offs carry their own
// set-1 and set-3 descriptor sets.
struct OneOff {
  GpuBuffer buffer{};
  DescriptorRef vertexSet{}, fragmentSet{};
};

// Where reserve put some bytes: a copy of the buffer's handles (a one-off's stay valid until the
// slot's reset), the offset, and for uniforms the set-1 and set-3 descriptor sets over the buffer.
struct Reservation {
  GpuBuffer buffer{};
  VkDeviceSize offset = 0;
  DescriptorRef vertexSet{}, fragmentSet{};
};

// One frame-in-flight slot. Reset (rings rewound or grown, releases done) when a new frame number
// first uses it: the host promises the GPU work it recorded with this slot before has completed.
struct Slot {
  std::uint64_t frameNumber = 0;  // 0: never used
  Ring staging, vertices, indices, uniforms;
  // Set 1 (VertexUniforms) and set 3 (FragmentUniforms) over `uniforms`, dynamic offsets.
  DescriptorRef vertexSet{}, fragmentSet{};
  std::vector<OneOff> oneOffs;
  std::vector<GpuTexture> releases;  // destroyed or replaced textures, released at the reset
};

// A declared target and its pipeline.
struct Target {
  TargetDesc desc{};
  wb::detail::OutputMode output = wb::detail::OutputMode::Encoded;
  VkPipeline pipeline = VK_NULL_HANDLE;
  // The renderer's own single-attachment render pass for a null-renderPass target on a device
  // without dynamic rendering (for renderToImage); draw refuses such a target.
  VkRenderPass ownRenderPass = VK_NULL_HANDLE;
};

struct RendererState {
  InstanceFns ifn{};
  DeviceFns dfn{};
  RendererCreateInfo info{};  // without targets
  VkPhysicalDeviceMemoryProperties memory{};
  VkDeviceSize uniformAlign = 256;        // minUniformBufferOffsetAlignment
  VkDeviceSize nonCoherentAtom = 1;       // nonCoherentAtomSize
  VkDeviceSize copyAlign = 16;            // staging offsets (texel and optimal copy alignment)

  // Pipeline objects (pipelines.cpp), created once.
  VkShaderModule vertexShader = VK_NULL_HANDLE, fragmentShader = VK_NULL_HANDLE;
  VkDescriptorSetLayout emptyLayout = VK_NULL_HANDLE, vertexUniformLayout = VK_NULL_HANDLE,
                        textureLayout = VK_NULL_HANDLE, fragmentUniformLayout = VK_NULL_HANDLE;
  VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
  VkSampler sampler = VK_NULL_HANDLE;
  std::vector<Target> targets;

  // Descriptor pools (textures.cpp): 256 sets each, freeable, a new one when all are full.
  std::vector<VkDescriptorPool> pools;

  // Textures (textures.cpp).
  std::unordered_map<TextureId, GpuTexture> textures;
  GpuTexture fallbackWhite{};  // bound for kWhiteTexture when the host never registered it
  bool fallbackUploaded = false;

  std::vector<Slot> slots;
  Renderer::Stats stats{};

  RendererState() = default;
  RendererState(const RendererState&) = delete;
  RendererState& operator=(const RendererState&) = delete;
  ~RendererState();

  VkDevice device() const { return info.device; }
  const VkAllocationCallbacks* allocator() const { return info.allocator; }

  // pipelines.cpp
  bool createPipelineObjects(std::string& error);
  // Validates `desc`, builds its pipeline (and own render pass) and appends it to `targets`.
  bool addTarget(const TargetDesc& desc, std::string& error);
  void destroyTarget(Target& target);

  // textures.cpp
  // A memory type with `required` (and `preferred`, when one has it) among `typeBits`, or
  // UINT32_MAX.
  std::uint32_t memoryType(std::uint32_t typeBits, VkMemoryPropertyFlags required,
                           VkMemoryPropertyFlags preferred) const;
  // A host-visible, mapped buffer (coherent when the device has such a type).
  bool createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, GpuBuffer& out);
  void destroyBuffer(GpuBuffer& buffer);
  // Makes host writes to [offset, offset + bytes) visible to the device when not coherent.
  void flush(const GpuBuffer& buffer, VkDeviceSize offset, VkDeviceSize bytes);
  DescriptorRef allocateSet(VkDescriptorSetLayout layout);
  void freeSet(DescriptorRef& ref);
  // Points a set-1 or set-3 descriptor at `buffer` (range bytes from offset 0).
  void writeUniformSet(const DescriptorRef& ref, VkBuffer buffer, VkDeviceSize range);
  // A device-local image, view and descriptor set for `desc` (layout UNDEFINED).
  bool createTexture(const TextureDesc& desc, GpuTexture& out);
  void destroyTexture(GpuTexture& texture);
  // Records the upload of `pixels` (tightly packed w x h) into the texture region at (x, y),
  // through `slot`'s staging ring or a one-off buffer. `fresh`: the image is in UNDEFINED layout.
  bool upload(Slot& slot, VkCommandBuffer cmd, const GpuTexture& texture, int x, int y, int w, int h,
              std::span<const std::byte> pixels, bool fresh);
  // Applies one texture op in `slot` (releases are deferred to the slot's reset).
  void apply(Slot& slot, VkCommandBuffer cmd, const TextureOp& op);

  // renderer.cpp
  bool createSlot(Slot& slot, std::size_t stagingBytes);
  void destroySlot(Slot& slot);
  // Resets `slot` for `frameNumber` when another frame used it last.
  void beginSlot(Slot& slot, std::uint64_t frameNumber);
  // `bytes` from `ring` (aligned to `align`), or from a new one-off buffer released with the slot
  // (with its own uniform descriptor sets when `uniform`). False when no buffer could be made.
  bool reserve(Slot& slot, Ring& ring, VkBufferUsageFlags usage, VkDeviceSize bytes, VkDeviceSize align,
               bool uniform, Reservation& out);
};

}  // namespace wb::vulkan::detail
