#pragma once

// wb::vulkan::Renderer's internals, shared by renderer.cpp (the API, prepare and draw),
// pipelines.cpp (targets and pipelines), textures.cpp (images, buffers, descriptor sets and
// external bindings), image_target.cpp (render to image), formats.cpp, presenter.cpp (the function
// tables, the parts of prepare and the one-Presenter flag) and scene.cpp (its scenes).
// Render-thread state unless noted (decisions "Snapshots and threads").

#include <algorithm>
#include <array>
#include <atomic>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <vulkan/vulkan_core.h>

#include "dispatch.hpp"
#include "frame_exchange.hpp"
#include "widgetbox/detail/effect_plan.hpp"
#include "widgetbox/detail/render_plan.hpp"
#include "widgetbox/vulkan.hpp"

namespace wb::vulkan::detail {

class SceneHost;     // scene.hpp
struct UnderImage;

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

// A swapchain's size and rotation.
struct SwapchainShape {
  VkExtent2D extent{};   // the images' own: `upright`, its sides exchanged when drawn a quarter turned
  VkExtent2D upright{};  // the window's
  VkSurfaceTransformFlagBitsKHR transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;  // the preTransform
  // DrawTarget::transform: `transform`, or IDENTITY when the turn is left to the compositor (which
  // makes none when `transform` is not IDENTITY then: the surface does not support that).
  VkSurfaceTransformFlagBitsKHR drawn = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
};
// The shape a swapchain gets; `upright` is swapchainExtent's, since a turned surface reports the
// window's upright size (Android's loader takes it from the window). With `preRotate`, the
// surface's current transform when it is a plain rotation the surface supports and the turned size
// is within its limits. Otherwise drawn upright with IDENTITY (the current transform where IDENTITY
// is not supported).
SwapchainShape swapchainShape(const VkSurfaceCapabilitiesKHR& caps, VkExtent2D requested, bool preRotate);

// How a pre-rotated attachment (DrawTarget::transform) is drawn: ui.vert's `turn`, a column-major
// 2 x 2 matrix applied to clip-space xy (+y up).
struct Turn {
  float m[4];
};
// The matrix of IDENTITY, ROTATE_90, ROTATE_180 or ROTATE_270; nullopt (refused) for any other.
std::optional<Turn> turnFor(VkSurfaceTransformFlagBitsKHR t);
// The upright pixel size of what an attachment shows: its own, swapped for a quarter turn.
VkExtent2D uprightExtent(VkExtent2D attachment, VkSurfaceTransformFlagBitsKHR t);
// The attachment pixels a rect of the upright image (`uprightSize` large) is drawn to.
VkRect2D turnedRect(VkRect2D upright, VkExtent2D uprightSize, VkSurfaceTransformFlagBitsKHR t);

// The viewport of a window's pass over an attachment of `extent`: flipped (core since 1.1), since
// ui.vert writes D3D-style NDC, +y up, as the SDL3 GPU API's Vulkan backend expects.
VkViewport flippedViewport(VkExtent2D extent);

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

// The uniform blocks: VertexUniforms, and the range every set-3 descriptor covers:
// the largest fragment block a draw binds (CustomUniforms; LayerUniforms, FragmentUniforms and
// BlurUniforms are smaller). Every uniform reservation ends with that many spare bytes, so a dynamic offset plus
// the range stays inside the buffer.
inline constexpr VkDeviceSize kVertexUniformBytes = sizeof(wb::detail::VertexUniforms);

// The offscreen layer and scratch image format (R19): premultiplied, sRGB-encoded colour in half
// floats, so a layer composited 1:1 matches the plain drawing within 1 per channel.
inline constexpr VkFormat kLayerFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
inline constexpr std::size_t kLayerTexelBytes = 8;  // one kLayerFormat texel
inline constexpr VkDeviceSize kFragmentUniformRange =
    std::max(sizeof(wb::detail::LayerUniforms), sizeof(wb::detail::CustomUniforms));

// A transition of a colour image (one level and layer); its queue family ownership stays.
VkImageMemoryBarrier imageBarrier(VkImage image, VkImageLayout from, VkImageLayout to, VkAccessFlags srcAccess,
                                  VkAccessFlags dstAccess);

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
// set-2 descriptor sets: `set` samples it linearly; `nearestSet` with the nearest sampler (3d),
// for a host texture only (allocated by its Create op; null for pool images and the fallback).
// `layerSet`, for a scene image only: what opaqueUniforms draws it with, as a layer.
struct GpuTexture {
  VkImage image = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkImageView view = VK_NULL_HANDLE;
  DescriptorRef set{};
  DescriptorRef nearestSet{};
  DescriptorRef layerSet{};
  TextureDesc desc{0, 0, PixelFormat::RGBA8};
};

// A host image view bound under a texture id (Renderer::setExternalTexture): sampled in `layout`
// through its own set-2 descriptor sets, linear (`set`) and nearest (`nearestSet`).
struct External {
  VkImageView view = VK_NULL_HANDLE;
  VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
  DescriptorRef set{};
  DescriptorRef nearestSet{};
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

// --- Effects (3c, effects.cpp) ---

// A pooled offscreen image: kLayerFormat, COLOR_ATTACHMENT | SAMPLED (| TRANSFER_SRC, for
// readback in tests), dedicated memory, its view, a set-2 descriptor set sampling it (a blur's
// source) and a framebuffer of RendererState::effectRenderPass. Between passes it is in
// SHADER_READ_ONLY_OPTIMAL (the effect render pass ends there). `texture.image` is null for a
// released entry (reused by the next creation, so indices into the pool stay valid).
struct PoolImage {
  GpuTexture texture{};
  VkFramebuffer framebuffer = VK_NULL_HANDLE;
  int w = 0, h = 0;
  std::uint64_t lastUsed = 0;  // RendererState::effectFrame when last used
  bool inUse = false;          // held by a cache entry or by the prepare being planned
};

// A cached layer: its image (slot 0) and spread result (pool indices, -1 for none) and what they
// hold (`state`: default when nothing valid).
struct LayerCacheEntry {
  int layerTex = -1, spreadTex = -1;
  wb::detail::LayerCacheState state{};
  std::uint64_t lastUsed = 0;  // effectFrame
  std::uint64_t claim = 0;     // the planning run (effectStamp) that claimed it
};

struct LayerCacheKey {
  WindowId window;
  std::uint64_t key;
  friend auto operator<=>(const LayerCacheKey&, const LayerCacheKey&) = default;
};

// One window's effects as a prepare planned and recorded them, per DrawList::layers index; the
// draws of the same frame and slot composite from it. Reused from frame to frame so planning
// allocates only to grow.
struct WindowEffects {
  WindowId window{};
  int width = 0, height = 0;  // the planned target size (the window's pixel size)
  bool failed = false;        // a layer is degraded that may work the next time (not one too large)
  wb::detail::EffectPlan plan;
  std::vector<wb::detail::LayerCacheState> cached;
  std::vector<std::uint64_t> textureKeys;             // per layer, wb::detail::layerTextureKeys
  std::vector<LayerCacheEntry*> entries;              // the claimed cache entry, or null
  std::vector<std::array<int, 4>> slots;              // per-frame pool images by slot, -1 for none
  std::vector<std::array<int, 3>> images;             // layer, spread result, backdrop (after prepare)
  std::vector<std::uint8_t> flags;                    // effects.cpp's kVolatile, kDegraded, ...
  std::vector<std::uint32_t> compositeCmd;            // the command index of each entry's composite
  std::vector<std::array<std::uint32_t, 2>> range;    // [first, last) planned draws of a subtree
  std::vector<std::uint32_t> capture;                 // captureCommands scratch
  std::vector<wb::detail::PlannedDraw> draws;         // the offscreen plan (Encoded output)
};

// A slot's effect state: the windows its last prepare recorded (for frame `frameNumber`), and
// descriptor sets handed out per use (updated when handed out, so only after the slot's earlier
// work has completed): three-sampler sets for composites, one-sampler sets for scene images.
struct SlotEffects {
  std::uint64_t frameNumber = 0;  // 0: no prepare recorded effects with this slot
  // RendererState::effectFrame of that prepare: its images are valid only while no later prepare
  // (with any slot) has re-rendered or reused them.
  std::uint64_t prepareSerial = 0;
  std::vector<WindowEffects> windows;
  std::size_t windowCount = 0;
  std::vector<DescriptorRef> layerSets, sceneSets;
  std::size_t layerSetsUsed = 0, sceneSetsUsed = 0;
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
  // Offscreen images aged out of the pool, and given up scene and world screen images: destroyed
  // at the reset.
  std::vector<PoolImage> poolReleases;
  SlotEffects effects;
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
  TargetDesc desc{};      // as built, with a usable sdrWhiteScale
  wb::detail::OutputMode output = wb::detail::OutputMode::Encoded;
  VkPipeline pipeline = VK_NULL_HANDLE;
  VkPipeline layerPipeline = VK_NULL_HANDLE;  // layer.frag: effect composites (3c)
  // Each registered custom shader's composite pipeline (3c); one that could not be built is
  // missing, and its layers composite with layerPipeline.
  std::map<ShaderId, VkPipeline> custom;
  // The renderer's own single-attachment render pass for a null-renderPass target on a device
  // without dynamic rendering (for renderToImage); draw refuses such a target.
  VkRenderPass ownRenderPass = VK_NULL_HANDLE;
  bool retired = false;
  bool presenterOwned = false;  // declared by a Presenter: not in RendererCreateInfo::targets on recreate
};

// A registered custom shader (3c, Renderer::registerShader): its SPIR-V (kept to rebuild it on
// recreate), its module and its pipeline for the offscreen render pass (null while the renderer
// is released). Each target holds its own pipeline in Target::custom. `slotsUsed`: the slots
// (bit per index) that recorded with it since their last reset.
struct CustomShaderEntry {
  std::vector<std::uint32_t> spirv;
  VkShaderModule module = VK_NULL_HANDLE;
  VkPipeline offscreen = VK_NULL_HANDLE;
  std::uint32_t slotsUsed = 0;
};

// A released custom shader's objects, destroyed once every slot in `slots` has been reset (the
// frames in flight that used them have completed).
struct RetiredShader {
  VkShaderModule module = VK_NULL_HANDLE;
  std::vector<VkPipeline> pipelines;
  std::uint32_t slots = 0;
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
  VkSampler sampler = VK_NULL_HANDLE;         // linear, clamp to edge
  VkSampler nearestSampler = VK_NULL_HANDLE;  // nearest, clamp to edge (DrawCmd::filter, 3d)
  // 3c: layer.frag and blur.frag, layer.frag's set 2 (three combined image samplers) and its
  // pipeline layout (sets 0, 1 and 3 as pipelineLayout's), and the offscreen render pass (one
  // kLayerFormat attachment, CLEAR, UNDEFINED to SHADER_READ_ONLY_OPTIMAL) with its ui, layer
  // and blur pipelines.
  VkShaderModule layerShader = VK_NULL_HANDLE, blurShader = VK_NULL_HANDLE;
  VkDescriptorSetLayout layerTextureLayout = VK_NULL_HANDLE;
  VkPipelineLayout layerPipelineLayout = VK_NULL_HANDLE;
  VkRenderPass effectRenderPass = VK_NULL_HANDLE;
  VkPipeline offscreenUi = VK_NULL_HANDLE, offscreenLayer = VK_NULL_HANDLE, offscreenBlur = VK_NULL_HANDLE;
  std::vector<Target> targets;
  // Custom shaders (3c, pipelines.cpp): registered ones, and released ones waiting for their slots.
  std::map<ShaderId, CustomShaderEntry> customShaders;
  std::vector<RetiredShader> retiredShaders;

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

  // Effects (effects.cpp).
  std::vector<PoolImage> layerPool;
  std::map<LayerCacheKey, LayerCacheEntry> layerCache;
  // Per texture id: bumped by every Create, Update and Bind applied, forgotten by Destroy and
  // unbinding (planWindow keys each cached layer on the textures it samples).
  wb::detail::TextureGenerations textureGenerations;
  std::uint64_t effectFrame = 0;        // prepares that recorded effects (ages the pool and cache)
  std::uint64_t effectStamp = 0;        // planning runs
  int layerExtentLimit = 0;             // initDevice: kMaxLayerExtent capped by the device's limits
  int imageExtentLimit = 0;             // initDevice: the device's own, for scenes and world screens
  int injectedExtentLimit = 0;          // RendererAccess::injectLayerExtentLimit (0: none)
  // Test hooks: the next n custom-shader pipelines buildTarget makes fail; warn() appends to
  // `warnings` instead of writing to stderr while it is set.
  std::uint32_t injectedCustomPipelineFailures = 0;
  std::uint32_t injectedImageFailures = 0;  // RendererAccess::injectLayerImageFailures
  std::vector<std::string>* warnings = nullptr;
  // A problem the renderer works around without failing a call (a custom shader with no
  // pipeline on a target): written once, where it happens, to stderr ("wb::vulkan: ...").
  void warn(const std::string& message) const;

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
  // That Presenter's scenes and world screens, whose images go with the device; null without one.
  SceneHost* scenes = nullptr;
  // The windows with a scene, for Renderer::hasScene, which any thread calls.
  mutable std::mutex sceneWindowsMutex;
  std::vector<WindowId> sceneWindows;  // guarded by sceneWindowsMutex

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
  // One graphics pipeline of ui.vert and `fragment` with the shared vertex layout, premultiplied
  // source-over on attachment 0, dynamic viewport and scissor: for `renderPass`/`subpass`, or
  // dynamic rendering (the attachment formats given). Counted in stats.pipelinesCreated.
  bool createPipeline(VkShaderModule fragment, VkPipelineLayout layout, VkRenderPass renderPass,
                      std::uint32_t subpass, bool dynamic, VkFormat format, VkSampleCountFlagBits samples,
                      std::uint32_t attachments, VkFormat depthFormat, VkFormat stencilFormat, VkPipeline& out);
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
  // Custom shaders. createCustomShader makes `entry`'s module (from entry.spirv) and its offscreen
  // pipeline; with `everyTarget`, also its pipeline for every target that has pipelines (added
  // to Target::custom under `id` only when all succeed). False with `error` (naming the target
  // whose pipeline failed), leaving nothing created.
  bool createCustomShader(ShaderId id, CustomShaderEntry& entry, bool everyTarget, std::string& error);
  // Moves `id`'s objects (module, offscreen and target pipelines) out of the registry: destroyed
  // now when no slot used them since its reset, otherwise when those slots are next reset.
  void releaseCustomShader(ShaderId id);
  // Slot `index` was reset: what it recorded has completed. Clears its bit from every shader and
  // destroys the retired ones no slot holds any more.
  void retireShaderUses(std::uint32_t index);
  // Destroys every custom shader object (retired ones too); the registry keeps the SPIR-V.
  void destroyCustomShaders();
  // The pipeline a layer's composite uses in place of layer.frag: its registered custom shader's
  // for `target` (null: the offscreen render pass), or null for a backdrop, no shader, an id not
  // registered here or a pipeline that could not be built.
  VkPipeline customPipeline(const Target* target, const DrawLayer& layer) const;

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
  // A device-local image (with `usage`), view and descriptor set for `desc` (layout UNDEFINED).
  // `format` overrides the one desc.format implies (R8_UNORM or R8G8B8A8_UNORM).
  bool createTexture(const TextureDesc& desc, GpuTexture& out,
                     VkImageUsageFlags usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                     VkFormat format = VK_FORMAT_UNDEFINED);
  void destroyTexture(GpuTexture& texture);
  // Records the upload of `pixels` (tightly packed w x h) into the texture region at (x, y),
  // through `slot`'s staging ring or a one-off buffer. `fresh`: the image is in UNDEFINED layout.
  // `staged`, when given, receives the staged copy of the pixels (valid until the slot's reset).
  bool upload(Slot& slot, VkCommandBuffer cmd, const GpuTexture& texture, int x, int y, int w, int h,
              std::span<const std::byte> pixels, bool fresh, std::span<const std::byte>* staged = nullptr);
  // Points a set-2 descriptor at `view`, sampled in `layout` through `with` (the linear sampler
  // when null).
  void writeImageSet(const DescriptorRef& ref, VkImageView view, VkImageLayout layout, VkSampler with = VK_NULL_HANDLE);
  // Applies one texture op in `slot` (releases are deferred to the slot's reset) and records it in
  // the slot's journal.
  void apply(Slot& slot, VkCommandBuffer cmd, const TextureOp& op);
  // Removes the external bound under `id`, if any; its set is freed at `slot`'s reset.
  void unbindExternal(Slot& slot, TextureId id);
  // The set-2 descriptor set `id` samples through with `filter` (a texture or an external), or
  // null.
  VkDescriptorSet textureSet(TextureId id, TextureFilter filter = TextureFilter::Linear) const;

  // image_target.cpp
  // The framebuffer of `renderPass` over `view` at `extent` (made and cached on first use, with
  // `slot` recorded as its last user), or null when it cannot be created.
  VkFramebuffer framebufferFor(VkRenderPass renderPass, VkImageView view, VkExtent2D extent, std::uint32_t slot);
  // Moves the framebuffers over `view` to their last slot's releases.
  void forgetView(VkImageView view);

  // effects.cpp
  // A free pool image of w x h (created on a miss: growth, counted), marked in use; -1 when it
  // cannot be created.
  int acquireLayerImage(int w, int h);
  void releaseLayerImage(int index);
  // Destroys a pool image now (nothing may still use it).
  void destroyPoolImage(PoolImage& image);
  // Destroys an image once the slot recorded with last retires, after every use of it so far (the
  // slot promise, one queue in recording order); at once when no slot was used.
  void retireImage(PoolImage& image);
  // Forgets every cached layer (what their images hold is unknown: a prepare that never ran).
  void invalidateLayerCache();
  // Destroys the pool and forgets the cache (releaseObjects).
  void releaseEffects();
  // Renderer::trimMemory: forgets every cached layer and releases every pool image no prepare
  // holds (destroyed when the slot recorded with last retires, or at once when none was), and
  // returns their bytes. The frames prepared before it then composite nothing (as after a later
  // prepare): their images are gone.
  std::size_t trimEffects();
  // The per-slot descriptor sets of a composite (layer, spread, backdrop views) and of a scene
  // image: handed out from the slot's sets (allocated on first need), written now. Null when no
  // set can be allocated.
  void writeLayerSet(VkDescriptorSet set, const std::array<VkImageView, 3>& views,
                     const std::array<VkImageLayout, 3>& layouts) const;
  VkDescriptorSet layerSet(Slot& slot, VkImageView layer, VkImageView spread, VkImageView backdrop);
  // The same for a custom shader's composite: the layer, then each view in its own layout.
  VkDescriptorSet compositeSet(Slot& slot, const std::array<VkImageView, 3>& views,
                               const std::array<VkImageLayout, 3>& layouts);
  // What a custom shader samples for `id`: a texture's view (SHADER_READ_ONLY_OPTIMAL), an
  // external's view in its layout, or the fallback white (Invalid, or not on the renderer).
  std::pair<VkImageView, VkImageLayout> sampledView(TextureId id) const;
  // Of a host's scene image (SceneImage).
  VkDescriptorSet sceneSet(Slot& slot, VkImageView view);
  // Makes sure `slot` can hand out `layerSets` more composite sets and `sceneSets` more scene sets
  // (allocating them now); false when the descriptor memory runs out.
  bool reserveEffectSets(Slot& slot, std::size_t layerSets, std::size_t sceneSets);
  VkImageView poolView(int index) const {
    return index >= 0 && static_cast<std::size_t>(index) < layerPool.size() ? layerPool[static_cast<std::size_t>(index)].texture.view
                                                                       : VK_NULL_HANDLE;
  }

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

// A renderer's internals for the test suite and the Presenter (Renderer befriends it). The
// inject* hooks are for the test suite only, not public API.
struct RendererAccess {
  static Renderer::Impl& impl(Renderer& renderer);
  static const RendererState& state(const Renderer& renderer);
  static RendererState& state(Renderer& renderer);
  // Whether the renderer made the (non-empty) frame, since its last recreate: prepare and draw
  // refuse any other.
  static bool owns(const Renderer& renderer, const Frame& frame);
  // The next recreate fails after destroying the old device's objects, as if a Vulkan object
  // could not be built on the new device.
  static void injectRecreateFailure(Renderer& renderer);
  // Layers (and backdrop captures) wider or taller than `px` pixels draw as plain content, as one
  // whose image cannot be created does. The default is the smaller of kMaxLayerExtent and the
  // device's image and framebuffer limits.
  static void injectLayerExtentLimit(Renderer& renderer, int px);
  // The next n offscreen images the pool has to make cannot be created.
  static void injectLayerImageFailures(Renderer& renderer, std::uint32_t n);
};

// Parts of a Device (which befriends it) for widgetbox::app_vulkan, and a hook for the test suite.
struct DeviceAccess {
  // Device::create in two steps, for a host that must know whether there is a usable device before it
  // has a window for createSurface. begin makes the instance, and is null, with the reason in `error`,
  // also when no physical device would do whatever the surface; `info.createSurface` is not called
  // yet. Until finish has made the device, only instance() and destruction are allowed.
  static std::unique_ptr<Device> begin(const DeviceCreateInfo& info, std::string& error);
  // Calls createSurface, picks the physical device and makes the device, with the `info` that begin
  // got. After false, with the reason in `error`, the Device can only be destroyed.
  static bool finish(Device& device, const DeviceCreateInfo& info, std::string& error);
  // For the test suite: waits for the device to be idle (a lost device runs nothing more), then
  // reports it lost (lost(), waitIdle and Presenter::present) until recreateDevice. vkDeviceWaitIdle
  // needs every queue of the device externally synchronised: call it on the render thread, or while no
  // thread submits.
  static void injectDeviceLost(Device& device);
  // For the test suite: the device is lost, and nobody knows until the next waitIdle reports it.
  static void injectLossAtNextWait(Device& device);
};

// The part of a swapchain's create info that PresenterAccess::setCapabilities keeps from the driver.
struct SwapchainRequest {
  VkExtent2D imageExtent{};
  VkSurfaceTransformFlagBitsKHR preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
};

// Fault-injection hooks of a Presenter for the test suite (Presenter befriends it). Those with a
// `window` act on that one, by default the window given at create; nothing for one it does not have.
struct PresenterAccess {
  using Window = std::optional<WindowId>;
  // The window's next n acquires report VK_ERROR_OUT_OF_DATE_KHR.
  static void injectOutOfDate(Presenter& presenter, std::uint32_t n, Window window = std::nullopt);
  // The window's next n presents report VK_SUBOPTIMAL_KHR.
  static void injectSuboptimal(Presenter& presenter, std::uint32_t n, Window window = std::nullopt);
  // The window's next n presents report VK_ERROR_OUT_OF_DATE_KHR (after presenting).
  static void injectPresentOutOfDate(Presenter& presenter, std::uint32_t n, Window window = std::nullopt);
  // The next n frame submits fail with VK_ERROR_OUT_OF_HOST_MEMORY without reaching the queue.
  static void injectSubmitFailure(Presenter& presenter, std::uint32_t n);
  // The window's next n acquires report VK_ERROR_SURFACE_LOST_KHR (instead of acquiring).
  static void injectAcquireSurfaceLost(Presenter& presenter, std::uint32_t n, Window window = std::nullopt);
  // The window's next n acquires report VK_TIMEOUT (instead of acquiring).
  static void injectAcquireTimeout(Presenter& presenter, std::uint32_t n, Window window = std::nullopt);
  // The timeout (ns) chosen for the window's last acquire, an injected one too; 0 before the first.
  static std::uint64_t lastAcquireTimeout(const Presenter& presenter, Window window = std::nullopt);
  // The window's next n presents report VK_ERROR_SURFACE_LOST_KHR (after presenting).
  static void injectPresentSurfaceLost(Presenter& presenter, std::uint32_t n, Window window = std::nullopt);
  // The window's next n presents report VK_ERROR_OUT_OF_HOST_MEMORY (after presenting).
  static void injectPresentOutOfMemory(Presenter& presenter, std::uint32_t n, Window window = std::nullopt);
  // The window's next n surface-format queries (swapchain creation) report VK_ERROR_SURFACE_LOST_KHR.
  static void injectFormatsSurfaceLost(Presenter& presenter, std::uint32_t n, Window window = std::nullopt);
  // The window's next n swapchain-image queries (swapchain creation) report VK_ERROR_OUT_OF_HOST_MEMORY.
  static void injectImagesFailure(Presenter& presenter, std::uint32_t n, Window window = std::nullopt);
  // The window's later format choices see only the surface formats `keep` accepts (all when empty).
  static void setFormatFilter(Presenter& presenter, std::function<bool(const VkSurfaceFormatKHR&)> keep,
                              Window window = std::nullopt);
  // The window's surface offers no present mode but FIFO from now on.
  static void offerOnlyFifo(Presenter& presenter, Window window = std::nullopt);
  // What the window's surface reports goes through `change` from now on, starting with a new
  // swapchain. That one is created with IDENTITY whatever its shape says (a headless surface
  // supports no other), and its images can be copied from.
  static void setCapabilities(Presenter& presenter, std::function<void(VkSurfaceCapabilitiesKHR&)> change,
                              Window window = std::nullopt);
  // Called with each image drawn for the window, in PRESENT_SRC_KHR, to record a copy of it (with
  // setCapabilities) after its pass; it leaves the image in that layout.
  static void onDrawn(Presenter& presenter, std::function<void(VkCommandBuffer, VkImage)> record,
                      Window window = std::nullopt);
  // The shape of the window's current (or last) swapchain.
  static SwapchainShape shape(const Presenter& presenter, Window window = std::nullopt);
  // What that swapchain would have been created with, but for setCapabilities (only with it).
  static SwapchainRequest requested(const Presenter& presenter, Window window = std::nullopt);
  // The present mode of the window's current (or last) swapchain.
  static VkPresentModeKHR presentMode(const Presenter& presenter, Window window = std::nullopt);
  // The options it was created with, and vsync as it is asked for now.
  static const PresenterCreateInfo& info(const Presenter& presenter);
  // Whether the window has a surface: not since it was lost, whoever noticed. False for a window it
  // does not have.
  static bool hasSurface(const Presenter& presenter, WindowId window);
  // From now on a window that got no image in time is only asked, also when it is the only one to
  // show: for a host that waits by itself after a present that returned Skipped.
  static void neverWaitAgain(Presenter& presenter);
  // How many world screens the presenter keeps, with a texture or without.
  static std::size_t worldScreens(const Presenter& presenter);
  // The image of worldTexture's view (its usage includes TRANSFER_SRC), or null.
  static VkImage worldImage(const Presenter& presenter, WindowId window);
  // The scene image shown under the window, for onDrawn (once the frame is over there is none).
  static std::optional<UnderImage> sceneImage(const Presenter& presenter, WindowId window);
};

// The picture under a window's UI, for its backdrop captures: the host's (a SceneImage: `view`) or
// the Presenter's own scene (`set`, a GpuTexture::layerSet), as large as the window and drawn opaque
// with layer.frag and opaqueUniforms.
struct UnderImage {
  VkImageView view = VK_NULL_HANDLE;
  VkDescriptorSet set = VK_NULL_HANDLE;
  VkExtent2D extent{};
};

// The LayerUniforms that show a scene image of `extent` texel for texel, with its alpha read as 1
// (its colour is not premultiplied by it). No view may swizzle: a portability-subset device need
// not support it.
wb::detail::LayerUniforms opaqueUniforms(VkExtent2D extent, wb::detail::OutputMode output, float whiteScale);

// One window's geometry and uniforms written into a slot's rings, ready for recordDraws.
struct StagedWindow {
  Reservation vertices{}, indices{}, uniforms{};
  VkDeviceSize uniformStride = 0;
  const DrawList* list = nullptr;
  int width = 0, height = 0;  // the window's upright pixel size
  VkExtent2D attachment{};    // the attachment's: swapped for a quarter turn
  VkSurfaceTransformFlagBitsKHR transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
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
  // Plans `window` of `data` for `target` and an attachment of `extent` pre-rotated by `transform`
  // (one turnFor accepts; the plan itself is upright) and writes its vertices, indices and
  // uniforms into `slot`'s rings (CPU copies only). False, with nothing to record, for a window
  // not in the frame, indices past its vertices, or when buffer memory runs out.
  // With `fx` (the window's prepared effects), composites are planned and get LayerUniforms.
  bool stageWindow(const detail::FrameData& data, WindowId window, const detail::Target& target, VkExtent2D extent,
                   std::uint32_t slot, detail::StagedWindow& out, const detail::WindowEffects* fx = nullptr,
                   VkSurfaceTransformFlagBitsKHR transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR);
  // Binds `target`'s pipeline and records the staged draws (inside a pass).
  void recordDraws(VkCommandBuffer cmd, const detail::Target& target, const detail::StagedWindow& staged);

  // Draws a scene image 1:1 from the window's top left into the open pass over an attachment of
  // `extent` pre-rotated by `transform`, before the window's draws. False when memory runs out.
  bool drawUnder(const detail::UnderImage& under, VkCommandBuffer cmd, const detail::Target& target,
                 VkExtent2D extent, VkSurfaceTransformFlagBitsKHR transform, std::uint32_t slot);

  // Renderer::prepare in parts, for the Presenter, which draws between them; called in this order,
  // outside any pass.
  // The frame's data when prepare would take it (not lost, this renderer's, not older than the last
  // one prepared), else null.
  const detail::FrameData* preparable(const Frame& frame) const;
  // Begins a new use of `slot` and records the frame's texture work.
  void prepareTextures(const detail::FrameData& data, VkCommandBuffer cmd, std::uint32_t slot);
  // effects.cpp. The offscreen effect passes: begin, then each window that will be drawn (over
  // `under`, null for none), then end; what the draws of the frame composite is kept in the slot's
  // effects. prepareWindowEffects returns false when an effect is left out that may work the next
  // time.
  void beginEffects(const detail::FrameData& data, std::uint32_t slot);
  bool prepareWindowEffects(const detail::WindowSnapshot& window, VkCommandBuffer cmd, std::uint32_t slot,
                            const detail::UnderImage* under);
  void endEffects(std::uint32_t slot);

  // The effects `slot`'s last prepare recorded for `window` of frame `frameNumber`, or null.
  const detail::WindowEffects* effectsFor(std::uint32_t slot, std::uint64_t frameNumber, WindowId window) const;
  // effectsFor, for a draw or renderToImage: also reserves the slot's descriptor sets for the
  // window's composites; null (the window draws plainly) when they cannot be had.
  const detail::WindowEffects* effectsForDraw(std::uint32_t slot, std::uint64_t frameNumber, WindowId window);
  // stageWindow and recordDraws with effects: planned with composites, each draw's uniforms
  // (LayerUniforms for a composite) in a stride that holds the largest block; the draws of the
  // window's own pass only (degraded layers' content included), composites from `fx`.
  void recordEffectDraws(VkCommandBuffer cmd, const detail::Target& target, const detail::StagedWindow& staged,
                         const DrawList& list, const detail::WindowEffects& fx, std::uint32_t slot);

  detail::RendererState state;
  detail::FrameExchange exchange;
  // Reused by every draw, so planning does not allocate once it has grown.
  std::vector<wb::detail::PlannedDraw> plan;
  std::function<std::optional<PixelFormat>(TextureId)> formatOf;
  std::uint64_t lastPrepared = 0;  // 0: no frame prepared yet (frame numbers start at 1)
  // setDeviceLost, releaseDevice or a failed recreate: prepare, draw and renderToImage refuse.
  std::atomic<bool> lost{false};
  bool failNextRecreate = false;  // RendererAccess::injectRecreateFailure
};

}  // namespace wb::vulkan
