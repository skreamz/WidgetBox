#pragma once

// wb::vulkan::Renderer's internals, shared by renderer.cpp (the API, prepare and draw),
// pipelines.cpp (targets and pipelines), textures.cpp (images, buffers, descriptor sets and
// external bindings), image_target.cpp (render to image), formats.cpp and presenter.cpp (the
// function tables and the one-Presenter flag). Render-thread state unless noted (decisions
// "Snapshots and threads").

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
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

// The swapchain format Presenter picks from what the surface offers (`offered`, in the surface's
// order): with `hdr`, R16G16B16A16_SFLOAT in EXTENDED_SRGB_LINEAR_EXT when offered; otherwise
// (or as the fallback) the first B8G8R8A8_UNORM or R8G8B8A8_UNORM in SRGB_NONLINEAR. nullopt
// when neither is offered (_SRGB formats are never picked).
std::optional<VkSurfaceFormatKHR> chooseSurfaceFormat(std::span<const VkSurfaceFormatKHR> offered, bool hdr);

// The extent a swapchain gets: the surface's currentExtent when it defines one, else `requested`
// clamped to the surface's limits. Zero (skip frames) when the surface's extent is zero, or when
// the surface leaves it to the application and `requested` is zero.
VkExtent2D swapchainExtent(const VkSurfaceCapabilitiesKHR& caps, VkExtent2D requested);

// "unsupported target format <n>" or "target format <n> does not support blending" when `format`
// cannot be a target on `physicalDevice`; empty when it can.
std::string targetFormatError(const InstanceFns& fns, VkPhysicalDevice physicalDevice, VkFormat format);

// Live-child counting (Device::recreateDevice refuses while a child holds objects). A Device
// registers its current VkDevice with its counter (device.cpp); a Renderer (found by its
// RendererCreateInfo::device) and a Presenter hold a ChildToken while they have objects on it.
struct DeviceChildren {
  std::atomic<std::uint32_t> count{0};
};

class ChildToken {
 public:
  ChildToken() = default;
  // Counts one child of the Device whose current VkDevice is `device`; an empty token when no
  // Device owns it (a host's own device).
  static ChildToken of(VkDevice device);
  ChildToken(ChildToken&& other) noexcept;
  ChildToken& operator=(ChildToken&& other) noexcept;
  ChildToken(const ChildToken&) = delete;
  ChildToken& operator=(const ChildToken&) = delete;
  ~ChildToken();
  // No longer counted.
  void reset();

 private:
  std::shared_ptr<DeviceChildren> children_;
};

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

// A host image view bound under a texture id (Renderer::setExternal): sampled in `layout`
// through its own set-2 descriptor set.
struct External {
  VkImageView view = VK_NULL_HANDLE;
  VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
  DescriptorRef set{};
};

// A framebuffer of a target's own render pass over a host view (render to image without dynamic
// rendering), cached per (render pass, view, extent). `lastSlot` last recorded with it.
struct CachedFramebuffer {
  VkRenderPass renderPass = VK_NULL_HANDLE;
  VkImageView view = VK_NULL_HANDLE;
  VkExtent2D extent{};
  VkFramebuffer framebuffer = VK_NULL_HANDLE;
  std::uint32_t lastSlot = 0;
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

// One frame-in-flight slot. Reset (rings rewound or grown, releases done) when a new use of it
// begins (beginSlot): the host promises the GPU work it recorded with this slot before has
// completed.
struct Slot {
  std::uint64_t frameNumber = 0;  // the newest frame recorded with it; 0: never used
  // A draw or render to image recorded with it since its reset, or its last prepare was unapplied
  // (that command buffer never ran): the next prepare with it begins a new use.
  bool used = false;
  Ring staging, vertices, indices, uniforms;
  // Set 1 (VertexUniforms) and set 3 (FragmentUniforms) over `uniforms`, dynamic offsets.
  DescriptorRef vertexSet{}, fragmentSet{};
  std::vector<OneOff> oneOffs;
  std::vector<GpuTexture> releases;  // destroyed or replaced textures, released at the reset
  std::vector<DescriptorRef> setReleases;  // unbound or replaced externals' sets, freed at the reset
  std::vector<VkFramebuffer> framebufferReleases;  // forgotten views' framebuffers, destroyed at the reset
  // The texture ops the slot's last prepare applied, Create and Update pixels pointing at their
  // staged copies (valid until the reset), and whether it uploaded the fallback white: what
  // unapplySlot replays when that command buffer never reaches the queue.
  std::vector<TextureOp> journal;
  bool journalFallback = false;
};

// A declared target and its pipeline (null while the renderer is released, and for a retired
// target: one whose render pass is gone, which draw refuses and recreate never rebuilds).
struct Target {
  TargetDesc declared{};  // as declared (recreate compares and rebuilds from it)
  TargetDesc desc{};      // as built
  wb::detail::OutputMode output = wb::detail::OutputMode::Encoded;
  VkPipeline pipeline = VK_NULL_HANDLE;
  // The renderer's own single-attachment render pass for a null-renderPass target on a device
  // without dynamic rendering (for renderToImage); draw refuses such a target.
  VkRenderPass ownRenderPass = VK_NULL_HANDLE;
  bool retired = false;
  bool presenterOwned = false;  // declared by a Presenter: not in RendererCreateInfo::targets on recreate
};

// An op of a slot whose command buffer never reached the queue, applied again by the next
// prepare; its pixels are bytes [offset, offset + bytes) of RendererState::replayArena.
struct ReplayOp {
  TextureOp op{};
  std::size_t offset = 0, bytes = 0;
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
  // External bindings (textures.cpp); an id is never both a texture and an external.
  std::unordered_map<TextureId, External> externals;

  // Render to image without dynamic rendering (image_target.cpp).
  std::vector<CachedFramebuffer> framebuffers;

  std::vector<Slot> slots;
  std::uint32_t lastSlot = UINT32_MAX;  // the slot beginSlot saw last; UINT32_MAX: none yet
  Renderer::Stats stats{};
  // Ops of failed submits (unapplySlot), applied first by the next prepare.
  std::vector<ReplayOp> replay;
  std::vector<std::byte> replayArena;
  // Counts the renderer as a child of a Device while it holds objects on it.
  ChildToken child;
  // A Presenter presents this renderer's frames (one per renderer: each waits only its own fences).
  bool presenterAttached = false;

  RendererState() = default;
  RendererState(const RendererState&) = delete;
  RendererState& operator=(const RendererState&) = delete;
  ~RendererState();

  VkDevice device() const { return info.device; }
  const VkAllocationCallbacks* allocator() const { return info.allocator; }

  // renderer.cpp
  // Takes `devInfo`'s device (its targets aside): loads its functions, checks the queue family
  // and reads its limits, and makes the pipeline objects, the fallback white texture and the
  // slots. On failure some objects may exist (releaseObjects destroys them).
  bool initDevice(const RendererCreateInfo& devInfo, std::string& error);
  // Destroys every object on the current device (none is waited for), forgets the textures,
  // externals and cached framebuffers, keeps the targets' descriptions, and stops counting as a
  // child. Idempotent.
  void releaseObjects();
  // Marks the texture work of `slot`'s last prepare unapplied: its ops are applied again (from
  // copies of their staged pixels) by the next prepare, and the fallback white is uploaded again
  // if that prepare did it. For a command buffer that never reached the queue; call it before
  // the next prepare.
  void unapplySlot(std::uint32_t slot);

  // pipelines.cpp
  bool createPipelineObjects(std::string& error);
  // Validates `desc` and builds its pipeline (and own render pass) into `out`.
  bool buildTarget(const TargetDesc& desc, Target& out, std::string& error);
  // buildTarget, appended to `targets`.
  bool addTarget(const TargetDesc& desc, std::string& error);
  // Destroys a target's pipeline (and own render pass); the description stays.
  void destroyTarget(Target& target);
  // A target declared with a render pass that is going away: its pipeline is destroyed and it is
  // never rebuilt by recreate (draw refuses it).
  void retireTarget(TargetId id);
  // Builds the target again with `renderPass` (a Presenter's pass on a new device), un-retiring
  // it. False (and retired) when the pipeline cannot be built.
  bool rebuildTarget(TargetId id, VkRenderPass renderPass, std::string& error);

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
  // `staged`, when given, receives the staged copy of the pixels (valid until the slot's reset).
  bool upload(Slot& slot, VkCommandBuffer cmd, const GpuTexture& texture, int x, int y, int w, int h,
              std::span<const std::byte> pixels, bool fresh, std::span<const std::byte>* staged = nullptr);
  // Points a set-2 descriptor at `view`, sampled in `layout`.
  void writeImageSet(const DescriptorRef& ref, VkImageView view, VkImageLayout layout);
  // Applies one texture op in `slot` (releases are deferred to the slot's reset) and records it in
  // the slot's journal.
  void apply(Slot& slot, VkCommandBuffer cmd, const TextureOp& op);
  // Removes the external bound under `id`, if any; its set is freed at `slot`'s reset.
  void unbindExternal(Slot& slot, TextureId id);
  // The set-2 descriptor set `id` samples through (a texture or an external), or null.
  VkDescriptorSet textureSet(TextureId id) const;

  // image_target.cpp
  // The framebuffer of `renderPass` over `view` at `extent` (made and cached on first use, with
  // `slot` recorded as its last user), or null when it cannot be created.
  VkFramebuffer framebufferFor(VkRenderPass renderPass, VkImageView view, VkExtent2D extent, std::uint32_t slot);
  // Moves the framebuffers over `view` to their last slot's releases.
  void forgetView(VkImageView view);

  // renderer.cpp
  bool createSlot(Slot& slot, std::size_t stagingBytes);
  void destroySlot(Slot& slot);
  // Frees or destroys everything `slot` holds for release (its GPU work has completed).
  void releaseSlotHoldings(Slot& slot);
  // Called before recording `frameNumber` with slot `index` (`prepare`: from prepare). Resets the
  // slot when a new use of it begins (the slot promise): another slot was recorded with last, the
  // frame is newer than any recorded with it, or `prepare` and the slot is `used`. Recording an
  // older or the same frame with the slot just used continues that use (the same command buffer
  // may still read its rings).
  void beginSlot(std::uint32_t index, std::uint64_t frameNumber, bool prepare);
  // `bytes` from `ring` (aligned to `align`), or from a new one-off buffer released with the slot
  // (with its own uniform descriptor sets when `uniform`). False when no buffer could be made.
  bool reserve(Slot& slot, Ring& ring, VkBufferUsageFlags usage, VkDeviceSize bytes, VkDeviceSize align,
               bool uniform, Reservation& out);
};

// A renderer's internals for the test suite and the Presenter (Renderer befriends it).
struct RendererAccess {
  static const RendererState& state(const Renderer& renderer);
  static RendererState& state(Renderer& renderer);
};

// Test hooks of a Presenter beyond its public inject* ones (Presenter befriends it).
struct PresenterAccess {
  // The next n presents report VK_ERROR_OUT_OF_DATE_KHR (after presenting).
  static void injectPresentOutOfDate(Presenter& presenter, std::uint32_t n);
  // The next n frame submits fail with VK_ERROR_OUT_OF_HOST_MEMORY without reaching the queue.
  static void injectSubmitFailure(Presenter& presenter, std::uint32_t n);
  // The next n acquires report VK_ERROR_SURFACE_LOST_KHR (instead of acquiring).
  static void injectAcquireSurfaceLost(Presenter& presenter, std::uint32_t n);
  // The next n presents report VK_ERROR_SURFACE_LOST_KHR (after presenting).
  static void injectPresentSurfaceLost(Presenter& presenter, std::uint32_t n);
  // The next n surface-format queries (swapchain creation) report VK_ERROR_SURFACE_LOST_KHR.
  static void injectFormatsSurfaceLost(Presenter& presenter, std::uint32_t n);
  // Later format choices see only the surface formats `keep` accepts (all when empty).
  static void setFormatFilter(Presenter& presenter, std::function<bool(const VkSurfaceFormatKHR&)> keep);
};

// One window's geometry and uniforms written into a slot's rings, ready for recordDraws.
struct StagedWindow {
  Reservation vertices{}, indices{}, uniforms{};
  VkDeviceSize uniformStride = 0;
  int width = 0, height = 0;
  bool empty = true;  // nothing to draw
};

}  // namespace wb::vulkan::detail

namespace wb::vulkan {

struct Renderer::Impl {
  explicit Impl(std::uint32_t framesInFlight);
  Impl(const Impl&) = delete;
  Impl& operator=(const Impl&) = delete;

  // The frame's data when it is non-empty and this renderer's, else null.
  const detail::FrameData* frameOf(const Frame& frame) const;
  // Plans `window` of `data` for `target` at `extent` and writes its vertices, indices and
  // uniforms into `slot`'s rings (CPU copies only). False, with nothing to record, for a window
  // not in the frame, indices past its vertices, or when buffer memory runs out.
  bool stageWindow(const detail::FrameData& data, WindowId window, const detail::Target& target, VkExtent2D extent,
                   std::uint32_t slot, detail::StagedWindow& out);
  // Binds `target`'s pipeline and records the staged draws (inside a pass).
  void recordDraws(VkCommandBuffer cmd, const detail::Target& target, const detail::StagedWindow& staged);

  detail::RendererState state;
  detail::FrameExchange exchange;
  // Reused by every draw, so planning does not allocate once it has grown.
  std::vector<wb::detail::PlannedDraw> plan;
  std::function<std::optional<PixelFormat>(TextureId)> formatOf;
  std::uint64_t lastPrepared = 0;  // 0: no frame prepared yet (frame numbers start at 1)
  // setDeviceLost, releaseDevice or a failed recreate: prepare, draw and renderToImage refuse.
  std::atomic<bool> lost{false};
  bool failNextRecreate = false;  // injectRecreateFailure
};

}  // namespace wb::vulkan
