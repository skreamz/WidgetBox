// Vulkan renderer for WidgetBox (wb::vulkan). Includes <vulkan/vulkan_core.h>.
//
// The library never links or loads the Vulkan loader: the host passes vkGetInstanceProcAddr and
// every function is resolved through it and vkGetDeviceProcAddr. This header does not define
// VK_NO_PROTOTYPES; the host decides whether it uses the loader's prototypes.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <vulkan/vulkan_core.h>

#include "widgetbox/backend.hpp"

namespace wb {
class Context;
class WorldScreen;
}

namespace wb::vulkan {

/// @addtogroup app
/// @{

namespace detail {
struct FrameData;
struct FramePool;
struct FrameAccess;
struct RendererAccess;
struct PresenterAccess;
struct DeviceAccess;
}  // namespace detail

/// A declared target: RendererCreateInfo::targets get TargetId{0..n-1} in order, and each
/// Renderer::addTarget returns the next id.
enum class TargetId : std::uint32_t {};

/// What WidgetBox draws into, declared when the renderer is created or with addTarget. The format
/// must be one of the supported target formats (UNORM 8-bit and 10-bit, _SRGB 8-bit, and the float
/// formats R16G16B16A16_SFLOAT, R32G32B32A32_SFLOAT and B10G11R11_UFLOAT_PACK32) and support
/// blending (VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT with optimal tiling).
struct TargetDesc {
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    /// Null: dynamic rendering when the device has it enabled, and always usable with renderToImage.
    /// Otherwise WidgetBox writes colour attachment 0 of `subpass`; other attachments get a write
    /// mask of 0.
    VkRenderPass renderPass = VK_NULL_HANDLE;
    std::uint32_t subpass = 0;
    std::uint32_t colorAttachmentCount = 1;
    /// What the host binds under dynamic rendering; never read or written.
    VkFormat depthFormat = VK_FORMAT_UNDEFINED;
    VkFormat stencilFormat = VK_FORMAT_UNDEFINED;
    /// What SDR white maps to on float targets (non-finite or <= 0 means 1).
    float sdrWhiteScale = 1.0f;
};

/// The host's device, as the renderer uses it. Device::rendererInfo fills one for a Device.
struct RendererCreateInfo {
    PFN_vkGetInstanceProcAddr getInstanceProcAddr = nullptr;
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    /// Must support graphics. There is no VkQueue: the renderer never submits in embedded mode.
    std::uint32_t queueFamily = 0;
    /// The version the host created the device with, at least 1.1.
    std::uint32_t apiVersion = VK_API_VERSION_1_1;
    /// The host enabled dynamic rendering (core 1.3 or VK_KHR_dynamic_rendering).
    bool dynamicRendering = false;
    /// 1..8.
    std::uint32_t framesInFlight = 2;
    VkPipelineCache pipelineCache = VK_NULL_HANDLE;
    const VkAllocationCallbacks* allocator = nullptr;
    std::size_t stagingBytesPerSlot = 4u << 20;
    std::vector<TargetDesc> targets{};
};

/// One render() snapshot handed from the UI thread to the render thread: copies of every window's
/// draw list and the point in the texture-op queue the frame includes. A handle to pooled storage:
/// it holds a shared reference to the pool, so it may outlive the renderer (it is then inert, as
/// it is after the renderer's recreate) and
/// returning it to the pool happens when it is destroyed, on whichever thread does that.
class Frame {
   public:
    Frame() noexcept;
    Frame(Frame&&) noexcept;
    Frame& operator=(Frame&&) noexcept;
    ~Frame();
    Frame(const Frame&) = delete;
    Frame& operator=(const Frame&) = delete;

    /// No render() happened since the previous takeFrame (or a default or moved-from Frame).
    bool empty() const;
    /// The frame's identity: strictly increases per non-empty takeFrame. 0 when empty.
    std::uint64_t number() const;
    /// The last texture op this frame includes; repeats across frames without texture ops.
    std::uint64_t opSequence() const;
    /// The windows rendered, in render() order.
    std::span<const WindowId> windows() const;

   private:
    /// @cond WB_INTERNAL
    friend struct detail::FrameAccess;
    /// @endcond
    std::shared_ptr<detail::FramePool> pool_;
    detail::FrameData* data_ = nullptr;  ///< owned; returned to pool_ on destruction
};

/// Where Renderer::draw records a window: a declared target, the pixel size of the host's
/// attachment (also the viewport and the scissor bounds) and the frame-in-flight slot.
struct DrawTarget {
    TargetId target{};
    VkExtent2D extent{};
    std::uint32_t slot = 0;
    /// The attachment's pre-rotation: pass the swapchain's preTransform and the window is drawn
    /// turned, so the display shows it upright. `extent` stays the attachment's own size: for
    /// ROTATE_90 and ROTATE_270 the window's pixel size with width and height swapped. IDENTITY,
    /// ROTATE_90, ROTATE_180 or ROTATE_270; draw returns false and records nothing for any other.
    /// Only the drawing turns: the window, its input, its effects, PrepareInfo's scene images and a
    /// custom shader's wbPos stay in upright window pixels. The edges of distance-field glyphs may
    /// differ slightly from the upright picture's.
    VkSurfaceTransformFlagBitsKHR transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
};

/// Where Renderer::renderToImage draws a window: a declared target with a null renderPass and 1
/// sample, the host's image and a view of it in the target's format (the image needs
/// COLOR_ATTACHMENT usage), its pixel size, the layout it is in when the recorded commands run
/// (oldLayout) and the one it is left in (newLayout), whether it is cleared to clearColor first
/// (otherwise its contents are loaded and drawn over), and the frame-in-flight slot.
struct ImageTarget {
    TargetId target{};
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkExtent2D extent{};
    VkImageLayout oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageLayout newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    bool clear = true;
    VkClearColorValue clearColor{};
    std::uint32_t slot = 0;
};

/// The host's scene image for one window: what lies under WidgetBox's drawing, so
/// a backdrop blur captures it. A view of the window's own pixels (`extent`, drawn 1:1 from the
/// window's origin), sampled in SHADER_READ_ONLY_OPTIMAL when prepare's commands run; a non-sRGB
/// format holding premultiplied, sRGB-encoded colour, like an external image. Without one, a
/// backdrop captures only what WidgetBox drew.
struct SceneImage {
    WindowId window{};
    VkImageView view = VK_NULL_HANDLE;
    VkExtent2D extent{};
};

/// What prepare needs besides the frame: the scene images of the windows that have one (a window
/// listed twice uses the first).
struct PrepareInfo {
    std::span<const SceneImage> scenes{};
};

/// Draws WidgetBox frames into the host's command buffers on the host's device (embedded mode: it
/// never submits). Pass it to Context::setRenderer.
///
/// A frame has two calls on the render thread: prepare(frame, cmd, slot) outside any render pass
/// records the frame's texture work (creations, uploads, destructions), then draw(frame, window,
/// cmd, target) inside the host's pass (a render pass with the target's renderPass and subpass, or
/// dynamic rendering) records one window. The slot promise: before the host records with slot `s`
/// after recording with another slot, records with `s` for a newer frame number, or calls prepare
/// with `s`, the GPU work it recorded with `s` before has completed; and command buffers are
/// submitted to one queue in recording order. Each of those begins a new use of the slot, which
/// reuses its buffers; so a prepare and the draws after it with one slot belong to one command
/// buffer (or several not yet waited for), and a later prepare with that slot is the next frame.
/// Redrawing the last Frame while nothing changed (an idle UI) is prepare (which records no texture
/// work) then draw, as for a new frame: the renderer's memory stays flat however often it is
/// redrawn.
///
/// Effects: prepare also records the frame's offscreen passes (layer contents, spreads,
/// backdrop captures and blurs) into pooled R16G16B16A16_SFLOAT images (premultiplied,
/// sRGB-encoded colour), sized from each window's pixel size in the frame; draw and renderToImage
/// composite them. A layer whose content is unchanged is not rendered again (a cache per window
/// and layer key) until a texture it samples is created, updated, destroyed or rebound; a layer
/// that samples an external image renders every frame. A draw of a frame the latest prepare
/// (with that slot) did not record draws every layer's content plainly, without effects. A
/// backdrop's capture starts transparent (the host's clear colour is not WidgetBox content), then
/// the window's PrepareInfo scene image (if any), then what WidgetBox drew before it. A scene
/// of a Presenter (Presenter::setScene) is the window's scene image, opaque whatever its alpha.
///
/// Render to image: renderToImage(frame, window, cmd, target) outside any pass draws a window into
/// a host image (an in-world screen, say), with dynamic rendering when the host enabled it and
/// otherwise with the renderer's own render pass and a framebuffer it caches per (view, extent).
/// The image and its view belong to the host; before destroying a view it rendered into, the host
/// calls forgetImageView(view), which releases the cached framebuffer once the slot that last
/// used it retires.
///
/// External images: registerExternal binds a host VkImageView under a new texture id, which
/// widgets draw with Painter::image. It is sampled in TextureRGBA mode, so the view must have a
/// non-sRGB format and premultiplied, sRGB-encoded contents (as the renderer's own RGBA8 textures
/// after upload), and the image must be in the bound layout whenever a submitted frame samples it
/// (the host's barriers; renderToImage's newLayout is one). The renderer never creates or
/// destroys an external view: the host keeps it alive until the frames that sampled it have
/// completed, and before destroying it calls ctx.destroyTexture(id) or
/// setExternalTexture(id, null).
/// A binding applies from the next prepare whose frame includes it; a replaced binding's
/// descriptor set is freed when the slot whose prepare applied the change retires.
///
/// Device loss: Vulkan reports it from the host's submits, waits and presents. The host calls
/// setDeviceLost() (prepare, draw and renderToImage then return false and record nothing),
/// ctx.deviceLost(), makes a new device, calls recreate(newInfo) (the same Renderer object, so the
/// Context keeps its pointer), ctx.resume() (which re-creates every registry texture) and binds
/// its externals again. The old VkDevice stays alive until recreate (or releaseDevice) returns.
///
/// Threads: the UI thread calls createTexture, updateTexture, destroyTexture, render, takeFrame,
/// registerExternal and setExternalTexture; the render thread (any one thread at a time) calls
/// prepare, draw, renderToImage, hasTexture, hasExternalTexture, forgetImageView and stats (these
/// see the GPU side, so a texture op shows in hasTexture and hasExternalTexture after the next
/// prepare); addTarget, releaseDevice and recreate may be called from either while no prepare or draw runs (and, for
/// releaseDevice and recreate, no UI-thread call either: after ctx.deviceLost() the Context makes
/// none); setDeviceLost, deviceLost and hasScene from any thread. The destructor never waits for
/// the GPU: the host does that first; it is validation clean on a lost device.
class Renderer final : public RendererBackend {
   public:
    /// Null on failure, with the reason in *error when given: a missing handle or function, an
    /// apiVersion below 1.1, framesInFlight outside 1..8, a queue family without graphics, an
    /// unsupported target format ("unsupported target format <n>") or one without blending
    /// ("target format <n> does not support blending"), a device that cannot blend into and
    /// linearly sample R16G16B16A16_SFLOAT (the layer format; mandatory in Vulkan), or a Vulkan
    /// object that failed.
    static std::unique_ptr<Renderer> create(const RendererCreateInfo& info, std::string* error = nullptr);
    ~Renderer() override;
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    /// Declares one more target and builds its pipeline; the next TargetId, or nullopt with the
    /// reason in *error: the same format checks as create, and "the renderer is lost" while it
    /// is (setDeviceLost, releaseDevice or a failed recreate; recreate it first).
    std::optional<TargetId> addTarget(const TargetDesc& desc, std::string* error = nullptr);

    /// RendererBackend (UI thread): queued, applied by the next prepare whose frame includes them.
    void createTexture(TextureId id, const TextureDesc& desc, std::span<const std::byte> pixels) override;
    void updateTexture(TextureId id, int x, int y, int w, int h, std::span<const std::byte> pixels) override;
    void destroyTexture(TextureId id) override;
    /// Copies each window's draw list into the open frame.
    void render(std::span<const FrameOutput> outputs) override;
    /// Releases every offscreen layer and pool image (the layer cache with them), whatever its
    /// age, and returns their bytes; each image is destroyed when the slot recorded with last
    /// begins its next use (or at once when no slot was used). The next prepare renders its layers
    /// again; a frame prepared before the trim and drawn again without a new prepare draws its
    /// layers plainly. Context::trimMemory calls it on the UI thread between frames: while no
    /// prepare, draw or renderToImage runs (a host with a separate render thread makes sure of
    /// that). 0 while the renderer is lost.
    /// 0 too, freeing nothing, from a Scene's callback.
    std::size_t trimMemory() override;
    /// Whether the renderer's Presenter draws a scene under the window (Presenter::setScene). The
    /// Context then paints no background in it. Any thread.
    bool hasScene(WindowId window) const override;

    /// UI thread. The frame render() built since the last takeFrame, or an empty Frame.
    Frame takeFrame();

    /// Render thread, outside any render pass: records the texture ops the frame includes and not
    /// yet applied. True when recorded, and also for a frame already prepared (nothing more is
    /// recorded for it); false, recording nothing, while the renderer is lost, and for an empty
    /// frame, one from another renderer or taken before the last recreate, a frame older than the
    /// last prepared one, a null command buffer or a slot >= framesInFlight.
    /// A prepare with a slot that has already drawn starts that slot's next use: it rewinds the
    /// slot's rings and frees its one-off buffers and releases, so the GPU work recorded with the
    /// slot before must have completed. A host with framesInFlight = 1 must therefore not skip
    /// prepare on a redraw (the buffers would grow without bound). Not allowed: a prepare again
    /// after a draw in the same command buffer, and mixing two slots within one frame.
    /// Skipping prepare on a new frame is supported: draw then uses the textures of the last prepare.
    /// Effects composite only in draws of the frame and slot of the latest prepare: a draw of a
    /// frame that was not prepared, or prepared with another slot, or whose prepare was followed by
    /// another prepare (frame N prepared on slot 0, N + 1 on slot 1, then N drawn on slot 0), draws
    /// every layer's content plainly, since its offscreen images may have been re-rendered or reused.
    /// Also records the frame's offscreen effect passes (every prepare, a redraw's too: cached
    /// layers make them cheap), using info's scene images for backdrops.
    bool prepare(Frame& frame, VkCommandBuffer cmd, std::uint32_t slot, const PrepareInfo& info);
    bool prepare(Frame& frame, VkCommandBuffer cmd, std::uint32_t slot) { return prepare(frame, cmd, slot, {}); }
    /// Render thread, inside the host's pass: records `window` of the frame. True when recorded
    /// (an empty draw list records nothing and is true); false, recording nothing, while the
    /// renderer is lost, and for an empty, foreign or pre-recreate frame, a window not in the
    /// frame, an unknown or retired target (see recreate), a zero extent, a transform
    /// DrawTarget::transform refuses, a slot >= framesInFlight, a null-renderPass target on a
    /// device without dynamic rendering, before the first prepare, a draw list whose indices reach
    /// past its vertices, or when buffer memory runs out.
    bool draw(const Frame& frame, WindowId window, VkCommandBuffer cmd, const DrawTarget& target);
    /// Render thread, outside any render pass and after prepare of the same frame: draws `window`
    /// into target.image. Transitions it from oldLayout to COLOR_ATTACHMENT_OPTIMAL (after all
    /// earlier commands), clears it when target.clear, draws, and transitions it to newLayout
    /// (before all later commands). True when recorded; false, recording nothing, for the cases
    /// draw refuses and for a target declared with a renderPass or with more than one sample (or,
    /// under dynamic rendering, with more than one colour attachment or a depth or stencil
    /// format), a null image or view, a newLayout of UNDEFINED or PREINITIALIZED, or a
    /// framebuffer that cannot be created.
    bool renderToImage(const Frame& frame, WindowId window, VkCommandBuffer cmd, const ImageTarget& target);

    /// UI thread. Registers `view` with ctx.createExternalTexture({width, height, RGBA8}) and
    /// binds it under the new id (in `layout` when sampled); TextureId::Invalid, binding nothing,
    /// for a null view or a non-positive size.
    TextureId registerExternal(Context& ctx, VkImageView view, VkImageLayout layout, int width, int height);
    /// UI thread. Binds `view` under `id` from the next prepare on, replacing a texture the
    /// renderer created under `id` or an earlier binding; a null view unbinds. Ignores
    /// TextureId::Invalid and TextureId{1} (the built-in white). destroyTexture(id) and
    /// createTexture(id, ...) unbind it.
    void setExternalTexture(TextureId id, VkImageView view, VkImageLayout layout);
    /// Render thread: a host view is bound under `id` (after the prepare that bound it).
    bool hasExternalTexture(TextureId id) const;
    /// Render thread: the host is about to destroy `view`; the framebuffer cached for it (render
    /// to image without dynamic rendering) is released when the slot that last used it retires.
    void forgetImageView(VkImageView view);

    /// Render thread: the texture exists on the GPU side (after the prepare that created it).
    /// External bindings are not textures (hasExternalTexture).
    bool hasTexture(TextureId id) const;

    /// Any thread. From now on prepare, draw and renderToImage return false and record nothing,
    /// until a recreate succeeds.
    void setDeviceLost();
    bool deviceLost() const;
    /// Destroys every object the renderer made on its current device without waiting for the GPU
    /// (the host has, or the device is lost) and leaves the renderer lost. Idempotent. Standalone
    /// recovery calls it before Device::recreateDevice; an embedded host may call it to destroy the
    /// old device before it makes the new one.
    void releaseDevice();
    /// Moves the renderer to the device in `info`: destroys what is left on the old device (unless
    /// releaseDevice already did), forgets every texture, external binding, cached framebuffer,
    /// queued texture op and frame taken before it (prepare and draw refuse those), and rebuilds
    /// every target under its id. `info.targets` lists the host's targets in id order: every one
    /// declared at create or with addTarget, leaving out a Presenter's. Each must match the one it
    /// stands for in format, sample count, subpass, attachment count, depth and stencil formats,
    /// white scale and whether the render pass is null; its render pass is taken from `info` (the
    /// host's pass on the new device). A Presenter's targets are its own: rebuilt here when their
    /// render pass is null, otherwise retired until Presenter::recreate rebuilds them (a target
    /// retired by a destroyed Presenter stays retired, and draw refuses it). A target missing from
    /// `info.targets` or not matching, a missing handle, an apiVersion below 1.1 or framesInFlight
    /// outside 1..8 returns false with the reason in *error and changes nothing. Anything that then
    /// fails on the new device (a missing function, a queue family without graphics, a Vulkan
    /// object) returns false and leaves the renderer lost with nothing on either device; a later
    /// recreate may succeed.
    bool recreate(const RendererCreateInfo& info, std::string* error = nullptr);

    /// Render thread. Custom shaders (include/widgetbox/shaders/custom_effect.glsl).
    /// registerShader registers a fragment shader's SPIR-V under a new id from
    /// wb::detail::nextShaderId() and builds its pipelines at once: one for the offscreen layer
    /// pass and one per live target (a target added or rebuilt later gets its own with its
    /// built-in pipelines). Returns the id, or ShaderId::Invalid with the reason in *error (when
    /// given) while the renderer is lost, for empty SPIR-V, SPIR-V without a fragment entry point
    /// named "main", or when Vulkan cannot build the module or a pipeline (the message names the
    /// target). registerShaderAs registers under `id` (one another renderer returned, so both
    /// draw the same Effects::shader); Invalid, or an id already registered here, fails. The
    /// SPIR-V is copied: recreate builds every registered shader again (one that then fails is
    /// dropped). releaseShader forgets the id at once (later draws composite its layers plainly,
    /// as an unknown id does) and destroys its objects once every slot that recorded with them has
    /// been reset (the slot promise: that work has completed), or at once when none did. Unknown
    /// ids are ignored.
    ShaderId registerShader(std::span<const std::uint32_t> spirv, std::string* error = nullptr);
    ShaderId registerShaderAs(ShaderId id, std::span<const std::uint32_t> spirv, std::string* error = nullptr);
    void releaseShader(ShaderId id);

    /// Counts of the Vulkan objects and work the renderer created and recorded, for tests and
    /// profiling (stats()).
    struct Stats {
        std::uint64_t pipelinesCreated = 0;
        /// Linear and nearest: two per device creation (create and each recreate), never in
        /// a frame; cumulative across recreate.
        std::uint64_t samplersCreated = 0;
        std::uint64_t imagesCreated = 0;  ///< texture images (not the built-in fallback)
        std::uint64_t imagesLive = 0;
        std::uint64_t buffersGrown = 0;  ///< ring replacements and one-off buffers
        std::uint64_t descriptorPoolsCreated = 0;
        std::uint64_t renderPassesCreated = 0;
        std::uint64_t framebuffersCreated = 0;
        std::uint64_t uploadBytes = 0;  ///< pixel bytes copied to textures
        std::uint64_t framesPrepared = 0;
        std::uint64_t drawCalls = 0;  ///< vkCmdDrawIndexed calls
        std::uint64_t framesAllocated = 0;  ///< frames allocated past the pool
        std::uint64_t queuedOpBytes = 0;  ///< pixel bytes of texture ops not yet prepared
        // 3c effects.
        std::uint64_t layerPasses = 0;           ///< offscreen layer content passes
        std::uint64_t layerCacheHits = 0;        ///< layer composites drawn from a cached image, no pass
        std::uint64_t blurPasses = 0;            ///< blur and dilate passes (spreads and backdrops)
        std::uint64_t backdropCaptures = 0;      ///< backdrop capture passes
        std::uint64_t layerTexturesCreated = 0;  ///< offscreen images created for the pool
        std::uint64_t layerTexturesLive = 0;     ///< offscreen images alive now
        std::uint64_t customShadersLive = 0;     ///< custom shaders registered now
    };
    /// Render thread.
    const Stats& stats() const;

   private:
    /// @cond WB_INTERNAL
    friend struct detail::RendererAccess;
    /// @endcond
    struct Impl;
    explicit Renderer(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

enum class MessageSeverity : std::uint8_t { Info, Warning, Error };

/// What Device::create needs: the Vulkan loader, the host's instance extensions, the surface to
/// present to, and the debug options.
struct DeviceCreateInfo {
    /// The loader's entry point (from SDL3's Vulkan loader functions, the NDK's libvulkan,
    /// MoltenVK, ...). Required.
    PFN_vkGetInstanceProcAddr getInstanceProcAddr = nullptr;
    /// Instance extensions the host needs (VK_KHR_surface and its platform's, for a surface). Each
    /// must be available, or create fails naming it.
    std::vector<std::string> instanceExtensions{};
    /// Enables VK_LAYER_KHRONOS_validation and VK_EXT_debug_utils when they are present (see
    /// Device::validationActive).
    bool validation = false;
    /// Called with every WARNING and ERROR the debug messenger reports, from any thread.
    std::function<void(MessageSeverity, std::string_view)> onMessage{};
    /// Creates the surface the device's queue must present to, once the instance exists.
    std::function<VkSurfaceKHR(VkInstance)> createSurface{};
    /// Prefer the physical device with exactly this name (VkPhysicalDeviceProperties::deviceName)
    /// when it is usable; otherwise (or when empty) the usual pick (see Device).
    std::string preferredDeviceName{};
};

/// An instance, a physical device, a logical device and one graphics queue, for hosts that do not
/// have their own (tests, examples, standalone apps).
///
/// Device loss, standalone (decisions "Device loss"): when Presenter::present returns DeviceLost,
/// call ctx.deviceLost(), presenter.releaseDevice(), renderer.releaseDevice(),
/// device.recreateDevice(), renderer.recreate(device.rendererInfo(...)) (with the same targets),
/// presenter.recreate(device, renderer) and ctx.resume(), then bind externals again; no child
/// outlives its VkDevice. Objects the host made on the old device go before recreateDevice.
///
/// Instance API version: the loader's, capped at 1.3; at least 1.1. Physical device: the first of
/// discrete, integrated, virtual and CPU (in that order) at Vulkan 1.1 or later with a graphics
/// queue family that presents to surface() when createSurface is set; among those, one named
/// preferredDeviceName when there is one. Enables VK_KHR_swapchain when available and instanceExtensions include
/// VK_KHR_surface (a Presenter needs both), VK_KHR_dynamic_rendering below 1.3 when available, the
/// dynamic rendering feature when supported, and the portability extensions (MoltenVK) when
/// present.
class Device {
   public:
    /// Null on failure, with the reason in *error when given.
    static std::unique_ptr<Device> create(const DeviceCreateInfo& info, std::string* error = nullptr);
    /// Waits for the device to be idle, then destroys it, the surface createSurface returned, the
    /// debug messenger and the instance.
    ~Device();
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;

    VkInstance instance() const;
    VkPhysicalDevice physicalDevice() const;
    VkDevice device() const;
    std::uint32_t queueFamily() const;
    VkQueue queue() const;
    /// The version the device was created with: the lower of the instance's and the device's.
    std::uint32_t apiVersion() const;
    bool dynamicRendering() const;
    std::string_view deviceName() const;
    /// The surface createSurface returned, or VK_NULL_HANDLE.
    VkSurfaceKHR surface() const;
    /// The validation layer is enabled and its messages reach onMessage and messageCount.
    bool validationActive() const;
    /// Messages of at least `atLeast` reported so far (only WARNING and ERROR are reported).
    std::uint64_t messageCount(MessageSeverity atLeast) const;
    /// This device as a RendererCreateInfo (no targets).
    RendererCreateInfo rendererInfo(std::uint32_t framesInFlight = 2) const;
    /// vkDeviceWaitIdle; false when it fails or the device is lost.
    bool waitIdle();

    /// A new surface from DeviceCreateInfo::createSurface (an Android resume), or VK_NULL_HANDLE
    /// without a factory or when it fails. It becomes surface() (destroyed with the Device) when
    /// surface() is null; otherwise the host destroys it with destroySurface.
    VkSurfaceKHR createSurface();
    /// Destroys a surface of this instance (surface() becomes null when it is that one). The
    /// swapchains on it must be gone first (Presenter::surfaceLost).
    void destroySurface(VkSurfaceKHR surface);
    /// Replaces the VkDevice (and its queue) with a new one on the same physical device and queue
    /// family, keeping the instance and the surfaces, after a device loss. False with the reason
    /// in *error while a Renderer or Presenter made on this device still holds objects on it
    /// (call their releaseDevice first; the device is then left as it was), or when the new device
    /// cannot be made (device() is then null and a later call may succeed). Never concurrently
    /// with a call on a Renderer or Presenter made on this device.
    bool recreateDevice(std::string* error = nullptr);
    /// The device is lost: waitIdle reported VK_ERROR_DEVICE_LOST (or the test suite injected a
    /// loss) since it was created or recreated. A Presenter on it then returns DeviceLost.
    bool lost() const;

   private:
    /// @cond WB_INTERNAL
    friend struct detail::DeviceAccess;
    /// @endcond
    struct Impl;
    explicit Device(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

/// What Presenter::create needs: the surface and window to present, and the swapchain options.
struct PresenterCreateInfo {
    /// The surface to present to (the Device's queue family must present to it). The host owns it
    /// and destroys it after the Presenter.
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    /// The window present() draws. Presenter::addWindow adds more; the calls without a WindowId go
    /// on meaning this one.
    WindowId window{};
    /// The swapchain's pixel size when the surface leaves it to the application (Wayland,
    /// headless); zero there skips frames until resize() gives one. A surface that defines its
    /// own current extent (Win32, X11, Android) uses that, so it may stay zero.
    VkExtent2D extent{};
    /// FIFO; otherwise MAILBOX, then IMMEDIATE, then FIFO, whichever the surface offers first.
    bool vsync = true;
    /// R16G16B16A16_SFLOAT in VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT when the surface offers it
    /// (hdrActive()), else SDR.
    bool hdr = false;
    /// What SDR white maps to on an HDR swapchain (paperWhiteNits / 80); see TargetDesc.
    float sdrWhiteScale = 1.0f;
    VkClearColorValue clearColor{{0, 0, 0, 1}};
    /// On a turned display (an Android phone on its side), make the swapchain turned as the display
    /// is and draw into it turned, so the compositor need not turn every frame. The picture is the
    /// same, and nothing else turns: the windows, their input and resize() stay upright. Only
    /// Presenter::transform() and extent() show it: after a quarter turn extent() is the window's
    /// size with width and height exchanged. A display that is mirrored, or whose surface cannot have the turned
    /// swapchain, is left to the compositor, as every one is when this is false (a surface without
    /// IDENTITY then shows the picture unturned).
    bool preRotate = true;
};

/// One more window for Presenter::addWindow.
struct PresenterWindow {
    /// The surface to present to (the Device's queue family must present to it). The host owns it
    /// and destroys it after removeWindow, or after the Presenter.
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    /// The window's id in the Renderer's frames; one the Presenter does not have yet.
    WindowId window{};
    /// As PresenterCreateInfo::extent.
    VkExtent2D extent{};
};

class Presenter;

/// What a Scene's `record` gets. Valid during the call only.
struct SceneFrame {
    /// The frame's command buffer, with no pass open. It executes once, on the Device's queue.
    VkCommandBuffer cmd;
    VkImage image;        ///< the scene image to draw into (Presenter::kSceneFormat)
    VkImageView view;     ///< a view of it, to use as the colour attachment
    VkExtent2D extent;    ///< its size: the window's in pixels, upright also on a turned display
    /// The frame-in-flight slot, below the renderer's framesInFlight. The GPU is done with every
    /// earlier frame that had this slot.
    std::uint32_t slot;
    WindowId window;      ///< the window the scene lies under
    Presenter& presenter; ///< the presenter that draws it (worldTexture)
};

/// A picture an app draws under a window's UI with Vulkan itself: a game's 3D world
/// (Presenter::setScene). The Presenter owns the image, at the window's size in pixels, shows it
/// 1:1 from the window's top left, over opaque black, and gives it to the window's backdrop blurs.
/// The app brings its own depth buffer and multisampling. On a turned display
/// (PresenterCreateInfo::preRotate) the scene stays upright, and the Presenter turns the picture.
///
/// The image is R8G8B8A8_UNORM (Presenter::kSceneFormat) and holds sRGB-encoded colour. Its colour
/// is shown as it is, whatever its alpha; on an HDR swapchain its white is
/// PresenterCreateInfo::sdrWhiteScale, as the UI's is. It can be a colour attachment, sampled, and
/// the source and destination of transfers.
///
/// Layout and barriers: the image is in COLOR_ATTACHMENT_OPTIMAL when `record` starts, and `record`
/// leaves it there. It is ready for the COLOR_ATTACHMENT_OUTPUT stage: a barrier of your own (to
/// copy into it, say) names that stage as its source. What `record` wrote is made visible to the
/// UI by the Presenter, whatever stage wrote it.
///
/// Order in a frame, inside Presenter::present():
///   1. the wait for the slot's earlier frame, then `prepare` of every window with a scene that is
///      to be shown, before anything is recorded;
///   2. the swapchain images are acquired;
///   3. the texture uploads, then the world screens (Presenter::setWorldScreen), also when no
///      window got an image;
///   4. `record` of every window that got a swapchain image;
///   5. the windows' UI, with their effects and backdrop blurs.
/// So the scene, the world screens in it and the blurs over it all show this frame.
///
/// `prepare` and `record` run on the thread that calls present(). What they may do (`deviceLost`
/// runs outside a frame: see there):
///   - setScene, setWorldScreen and removeWorldScreen, also for their own window. A removed or
///     replaced scene's callbacks are not called again, and are destroyed at the end of the frame
///     at the latest. A new scene or world screen starts in the next frame. In this one, a window
///     whose scene was removed in `prepare` shows black under the UI. One whose scene was replaced
///     there shows the last frame's picture again, or black when it has none at this size. After
///     either in `record` the image is shown as it is by then.
///   - addWindow, removeWindow, surfaceLost and setSurface. They act at once, so a surface may be
///     destroyed after the call as at any other time. A window that is added or whose surface
///     changes there is drawn from the next frame on.
///   - resize, setVsync and setPaused, from the next frame on.
///   - Everything the UI thread may do with the renderer, when present() is called on it: textures
///     created, updated or destroyed there change with the next frame, not in this one.
///   - Not: present, recreate and releaseDevice, and Renderer's prepare, draw, renderToImage,
///     trimMemory, recreate and releaseDevice, or destroying the Presenter. A nested present()
///     returns Skipped, and changes no status; recreate, prepare, draw and renderToImage return
///     false; trimMemory returns 0; and releaseDevice does nothing, of either, so
///     Device::recreateDevice refuses. Nothing is left half done. Only the Presenter's destruction
///     is not refused: do not do it there.
///
/// An exception from `prepare` leaves present() at once: nothing is acquired or recorded. After one
/// from `record` the rest of the frame is still drawn, submitted and presented, with the scene
/// image as `record` left it, and then present() throws it (the first one, when two scenes throw);
/// status() says what happened to each window. `record` must end every pass it began, and have the
/// image back in COLOR_ATTACHMENT_OPTIMAL, before it throws, as before it returns. Either way the
/// next frame is an ordinary one.
///
/// Your own objects: destroy one that a frame used when `record` gets that frame's slot again, or
/// after Presenter::waitIdle(). A scene that is removed or replaced has its callbacks, and what
/// they hold, destroyed without a wait.
struct Scene {
    /// Called every frame, before anything is recorded or acquired, with the scene image's size:
    /// create and resize depth buffers here. Also in a frame whose window then gets no swapchain
    /// image. Not for a window that is not shown at all (without an area, a surface or a
    /// swapchain, or not in the frame), and not while its scene image cannot be made (out of
    /// memory, or a window larger than the device's images): neither `prepare` nor `record` is
    /// called then, the UI is drawn over black, and stderr gets one line. Every frame tries again.
    /// May be empty.
    std::function<void(VkExtent2D extent)> prepare{};
    /// Draws the scene into SceneFrame::image. Required. The image's contents are undefined: begin
    /// with a clear, or draw every pixel. (They are never another image's: a new one is black.)
    std::function<void(const SceneFrame&)> record{};
    /// The device is about to be destroyed (Presenter::releaseDevice, or a recreate without it),
    /// and with it everything that was made on it. The old VkDevice still exists and is idle during
    /// the call: destroy what you made on it here. `prepare` then comes with the new one. An
    /// exception is dropped, after a line on stderr. May be empty. Not called when the Presenter is
    /// destroyed: the callbacks themselves are, while the device still exists and is idle.
    ///
    /// Windows may be opened and closed here. removeWindow and surfaceLost act at once; addWindow
    /// and setSurface take the surface, return true, and the recreate builds its swapchain. The
    /// scenes and world screens may change as in `prepare`; a scene removed here before its own
    /// deviceLost ran gets none. Not allowed is what `prepare` may not do.
    std::function<void()> deviceLost{};
};

/// A world screen's texture, to sample in a Scene's `record` (Presenter::worldTexture):
/// Presenter::kSceneFormat, premultiplied and sRGB-encoded.
struct WorldImage {
    VkImageView view = VK_NULL_HANDLE;  ///< null: there is none
    VkImageLayout layout{};             ///< the one it is in while the scene records
    VkExtent2D extent{};                ///< its size in pixels; zero without a texture
};

/// Presents the windows of a Renderer's frames, each to its own surface, for standalone apps: the
/// one given at create, and those added with addWindow. Per window it has the swapchain, its image
/// views, a present semaphore per swapchain image and an acquire semaphore per frame-in-flight
/// slot (the renderer's framesInFlight); per slot, whatever the number of windows, a command pool,
/// a command buffer and a fence. It declares its own target on the renderer, and another for every
/// other format a swapchain gets; windows of one format share it. One Presenter per Renderer; the
/// Renderer and the Device outlive it.
///
/// Several windows: a present records them all into one command buffer, submits it once and
/// presents every image with one call. A window's trouble stays its own: one that has no surface or
/// a zero extent, is not in the frame, or gets no image is left out, the others are drawn, and
/// status(window) says what happened to each. All share the options of PresenterCreateInfo. Of
/// resize, surfaceLost, setSurface, format, colorSpace, extent, transform, hdrActive and target,
/// the form without a WindowId means the window given at create. For a window it does not have they
/// do nothing and return false, VK_FORMAT_UNDEFINED, SRGB_NONLINEAR, a zero extent, IDENTITY or
/// nullopt.
///
/// SDR swapchains are B8G8R8A8_UNORM or R8G8B8A8_UNORM in SRGB_NONLINEAR (sRGB-encoded values
/// written as they are, like the SDL3 renderer's swapchain). On a turned display the swapchain is
/// turned too and drawn into turned (PresenterCreateInfo::preRotate). A SUBOPTIMAL result recreates
/// the swapchain only when its size or its rotation would come out different: with preRotate off, a
/// turned display may report SUBOPTIMAL for every frame, and the swapchain is kept.
///
/// Android lifecycle (decisions "Android lifecycle"): entering the background,
/// presenter.setPaused(true), ctx.suspend(), presenter.surfaceLost(), device.destroySurface(old);
/// returning, presenter.setSurface(device.createSurface()), setPaused(false), ctx.resume().
/// Textures, pipelines and the device survive; only the swapchain is rebuilt. Android destroys the
/// surface in its surface-destroyed callback, and under SDL3 that callback does not wait for the
/// app: SDL queues the pause and the app's event watch runs later, from the app's own event pump.
/// So a present that races the callback may return SurfaceLost. That is expected: the Presenter
/// has then already let go of the swapchain and the surface (as after surfaceLost()) and skips
/// until setSurface; the host keeps following the steps above on the background event
/// (surfaceLost() again is harmless) and calls setSurface on returning. Some Android drivers never
/// return from an unbounded acquire when the surface goes at the wrong moment, so present waits at
/// most a quarter of a second for a swapchain image and otherwise returns Skipped, keeping the
/// host's event pump running (Android 10 and later: earlier versions ignore the bound).
///
/// Scenes and world screens: setScene draws an app's own picture under a window's UI (see Scene),
/// and setWorldScreen keeps a WorldScreen's texture for it. They stay across a new surface and a
/// new device.
///
/// Threads: everything on the render thread (the one that prepares and draws the renderer's
/// frames), except resize, setPaused and paused, which any thread may call at any time while
/// the Presenter exists: resize also while the render thread adds or removes windows, the one it
/// names included (it does nothing for a window that is gone). A host with a separate render thread hands
/// surfaceLost and setSurface to it, or stops it first: setPaused(true) does not wait for a present
/// that has already started. The same goes for setScene, setWorldScreen and removeWorldScreen.
/// A Scene's callbacks run on the render thread. Only Renderer::hasScene, which the Context asks
/// while it paints on the UI thread, may be called at any time: a frame painted before setScene
/// has its window's background, which covers the scene until the next painted one arrives.
class Presenter {
   public:
    enum class Status : std::uint8_t {
        Presented,  ///< drawn and queued for presentation
        /// Paused, no surface or swapchain, a zero extent or an empty frame: nothing recorded. With
        /// several windows, also one the frame does not have. Also when no swapchain image came
        /// within a quarter of a second (the prepared texture work is still submitted): present the
        /// next frame as usual.
        Skipped,
        OutOfDate,  ///< the swapchain was out of date and has been recreated; present the next frame
        DeviceLost,  ///< the device is lost (the renderer is set lost too): recover as Device::recreateDevice says
        /// The surface reported VK_ERROR_SURFACE_LOST_KHR (acquire, present or swapchain creation):
        /// the swapchain is gone and the surface forgotten, as after surfaceLost(); present skips
        /// until setSurface. Nothing else is lost (textures, pipelines, the device). On Android this
        /// is the expected result of a present racing the surface's destruction (see above).
        SurfaceLost,
        /// A frame from another renderer, the only window not in the frame (its image is presented
        /// cleared), or a Vulkan failure. When the submit failed, the frame's texture work went back
        /// to the renderer, which records it again with the next prepare: present the next frame (or
        /// this one again) as usual.
        Failed,
    };

    /// Null on failure, with the reason in *error when given: a renderer on another VkDevice or
    /// already presented by another Presenter, a device without VK_KHR_swapchain, a surface its
    /// queue family cannot present to or without a usable format, or a Vulkan object that failed.
    static std::unique_ptr<Presenter> create(Device& device, Renderer& renderer, const PresenterCreateInfo& info,
                                             std::string* error = nullptr);
    /// Waits for its submitted work, then destroys what it owns (the scenes' callbacks too, without
    /// a Scene::deviceLost) and retires every renderer target it declared (draw refuses them; the
    /// renderer never rebuilds them).
    ~Presenter();
    Presenter(const Presenter&) = delete;
    Presenter& operator=(const Presenter&) = delete;

    /// Waits for its slot's previous frame, acquires the windows' images, records the frame's
    /// texture work, the world screens, the scenes, the effects and a clear-and-draw pass of each
    /// window into its image (see Scene for the order), submits and presents. Throws only what a
    /// Scene's callbacks throw. Out-of-date at acquire recreates the
    /// swapchain and returns OutOfDate (the frame's texture work is still submitted); out-of-date
    /// at present recreates before the next frame.
    ///
    /// With several windows it returns DeviceLost or Failed if either happened (a failed submit
    /// fails every window that had an image), else Presented if any window was, else the status of
    /// the window given at create (of the oldest one left once that is removed, and Skipped with no
    /// window). It waits for an image a quarter of a second at most once a frame, and for a window
    /// that got none not again until it has one: until then, and for the windows after it in that
    /// first frame, an image is taken only if it is ready. The only window to show is always
    /// waited for. With several windows and an image for none, present may therefore return Skipped
    /// at once: a host whose loop is paced by present waits by itself then.
    Status present(Frame& frame);

    /// Presents one more window from the next frame that has it. False, with the reason in *error
    /// when given and nothing changed, for a null surface, a window it has already, a lost device,
    /// a surface the queue family cannot present to or without a usable format, or a Vulkan object
    /// that failed. A zero extent waits for resize, as at create. Between frames.
    bool addWindow(const PresenterWindow& w, std::string* error = nullptr);
    /// Forgets the window (the one given at create too): waits for every frame it submitted and
    /// destroys the window's swapchain. The host may then destroy the surface. The window's scene
    /// goes with it, also when it was not added yet. Nothing else for a window it does not have.
    /// Works on a lost device and after releaseDevice.
    void removeWindow(WindowId window);
    /// Its windows, in the order they were added.
    std::vector<WindowId> windows() const;
    /// What the last present did for the window; Skipped before the first, and for a window it does
    /// not have. A recreate since then says it anew: Skipped (no frame yet), SurfaceLost when the
    /// surface turned out to be lost (it waits for setSurface), Failed when its swapchain could not be
    /// made, and DeviceLost for every window when recreate gave up and left the presenter lost. (One
    /// that refused its arguments, or came from a Scene's callback, changes nothing.)
    Status status(WindowId window) const;

    /// PresenterCreateInfo::vsync for every window, from the next frame on (a change rebuilds each
    /// swapchain before it).
    void setVsync(bool on);
    /// What is in use: true while vsync is asked for, and also while the surface of any window
    /// offers nothing but FIFO.
    bool vsync() const;

    /// The swapchain is recreated at this extent before the next frame (where the surface leaves
    /// the extent to the application; elsewhere it rechecks the surface's own). Always the window's
    /// upright pixel size, never extent()'s on a turned display. A zero extent
    /// there skips frames until a non-zero one; a minimised window whose surface reports a zero
    /// extent skips by itself.
    void resize(VkExtent2D extent);
    /// The same for one window; the overload without it is for the window given at create.
    void resize(WindowId window, VkExtent2D extent);
    /// While paused, present skips without recording; texture ops stay queued in the renderer.
    void setPaused(bool paused);
    bool paused() const;
    /// The surface is going away (an Android pause): waits for every frame it submitted and
    /// destroys the swapchain; present skips until setSurface. The host then destroys the surface.
    void surfaceLost();
    /// The same for one window's surface; the others are presented as before.
    void surfaceLost(WindowId window);
    /// Presents to `surface` from now on (the host owns it): waits for every frame it submitted,
    /// destroys the current swapchain (the previous surface is then no longer referenced) and
    /// creates one on `surface`. Textures and pipelines are kept (a new pipeline only for a new
    /// swapchain format). False for a null surface, one the device's queue family cannot present
    /// to or without a usable format, or a failed swapchain creation (present then skips until a
    /// setSurface succeeds).
    bool setSurface(VkSurfaceKHR surface);
    /// The same for one window. False also for a window it does not have.
    bool setSurface(WindowId window, VkSurfaceKHR surface);
    /// Destroys everything it made on the device (swapchain, views, command pools, fences,
    /// semaphores, render passes) without waiting for the GPU, retires the renderer targets
    /// declared with its render passes, and leaves it lost (present returns DeviceLost).
    /// Idempotent. The first call of the standalone recovery (decisions "Device loss"). With a
    /// scene or a world screen it does wait, and calls Scene::deviceLost before it destroys anything.
    void releaseDevice();
    /// After Renderer::recreate: makes its objects on `device` (its current VkDevice) again,
    /// rebuilds its targets under their ids and creates each window's swapchain on its surface.
    /// False when `renderer` is not the one it was created with, is lost or is on another VkDevice,
    /// or when an object, or the swapchain of every window that has a surface, cannot be made (it
    /// stays lost; a later recreate may succeed). When only some windows' swapchains fail it is
    /// true: status says Failed for those, and each present tries them again.
    bool recreate(Device& device, Renderer& renderer);
    /// Waits for every frame it submitted.
    void waitIdle();

    /// The format of a scene image and of a world screen's texture.
    static constexpr VkFormat kSceneFormat = VK_FORMAT_R8G8B8A8_UNORM;

    /// Draws `scene` under the UI of `window` from the next present on, in place of the window's
    /// background and of an earlier scene; one with an empty `record` removes it. It waits for a
    /// window that is not added yet, and stays until it is removed or its window is (removeWindow).
    /// The window is cleared to opaque black under it, not to PresenterCreateInfo::clearColor.
    /// Presenting the same Frame again draws the scene again, so a still UI need not be painted for
    /// a moving scene. Between frames or from a Scene's callback.
    void setScene(WindowId window, Scene scene);
    /// Keeps a texture of the screen (of its pixelSize(), following it) and draws it whenever its
    /// content changed or WorldScreen::invalidateRender asked, before any scene, also when none
    /// uses it. It is drawn again in the next frame when an effect of it failed, or when the submit
    /// did. The presenter remembers the window's id only, until removeWorldScreen, or until a frame
    /// comes without that window (it was destroyed). A screen that no frame has had yet may miss
    /// one, as when it is made while a frame is painted, and is forgotten with the second. The
    /// screen's window must exist. The screen may be destroyed at any time. Setting it again
    /// changes nothing. Between frames or from a Scene's callback.
    ///
    /// The first one builds the pipelines for kSceneFormat, here and not in a frame. When that
    /// fails, stderr gets a line and no world screen is drawn. It is tried again when another
    /// screen is set (or this one after removeWorldScreen), and by recreate().
    void setWorldScreen(WorldScreen& screen);
    /// Forgets a world screen, by its window's id; its texture goes once the frames that used it are
    /// done. Unknown ids are ignored. Between frames or from a Scene's callback.
    void removeWorldScreen(WindowId window);
    /// A world screen's texture, to sample in a Scene's `record`, in SHADER_READ_ONLY_OPTIMAL
    /// there. A null view until the screen has been drawn at its size (from the `record` of its
    /// first frame on), and for an unknown id. Ask in every `record`: a resized screen gets another
    /// texture, and so does a new device. The presenter destroys it.
    WorldImage worldTexture(WindowId window) const;

    VkFormat format() const;
    /// The format of the window's swapchain.
    VkFormat format(WindowId window) const;
    VkColorSpaceKHR colorSpace() const;
    /// The colour space of the window's swapchain.
    VkColorSpaceKHR colorSpace(WindowId window) const;
    /// The swapchain images' own size. On a display turned a quarter (preRotate) that is the
    /// window's pixel size with width and height exchanged: take the window's size from the window.
    /// While there is no swapchain it keeps its last value: check target().
    VkExtent2D extent() const;
    /// The size of the window's swapchain images, turned as extent() says.
    VkExtent2D extent(WindowId window) const;
    /// How the window's picture is drawn into the swapchain images, as a DrawTarget::transform:
    /// ROTATE_90, ROTATE_180 or ROTATE_270 when the Presenter turns it itself (preRotate). IDENTITY
    /// when it does not: the display is not turned, or the turn is left to the compositor, or there
    /// is no swapchain (see target()). A display that has just turned shows here from the frame
    /// with the new swapchain on.
    VkSurfaceTransformFlagBitsKHR transform() const;
    /// The same for one window.
    VkSurfaceTransformFlagBitsKHR transform(WindowId window) const;
    bool hdrActive() const;
    /// Whether the window's swapchain is an HDR one.
    bool hdrActive(WindowId window) const;
    /// The renderer target of the current swapchain's format; nullopt while there is no swapchain
    /// (before the first non-zero extent, after surfaceLost or a lost surface, while released).
    std::optional<TargetId> target() const;
    /// The renderer target of the window's swapchain; nullopt also for a window it does not have.
    std::optional<TargetId> target(WindowId window) const;

    /// Counts of the presenter's frames, swapchains and fence waits, over all windows (stats()).
    struct Stats {
        /// Images queued for presentation, including a cleared image whose draw failed (Failed).
        std::uint64_t framesPresented = 0;
        std::uint64_t swapchainsCreated = 0;
        std::uint64_t fenceWaits = 0;  ///< waits on a slot's fence from an earlier present (one a frame)
    };
    const Stats& stats() const;

   private:
    /// @cond WB_INTERNAL
    friend struct detail::PresenterAccess;
    /// @endcond
    struct Impl;
    explicit Presenter(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

/// @}

}  // namespace wb::vulkan
