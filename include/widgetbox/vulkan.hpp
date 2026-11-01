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
}

namespace wb::vulkan {

namespace detail {
struct FrameData;
struct FramePool;
struct FrameAccess;
struct RendererAccess;
struct PresenterAccess;
}  // namespace detail

// A declared target: RendererCreateInfo::targets get TargetId{0..n-1} in order, and each
// Renderer::addTarget returns the next id.
enum class TargetId : std::uint32_t {};

// What WidgetBox draws into, declared when the renderer is created or with addTarget. The format
// must be one of the supported target formats (UNORM 8-bit and 10-bit, _SRGB 8-bit, and the float
// formats R16G16B16A16_SFLOAT, R32G32B32A32_SFLOAT and B10G11R11_UFLOAT_PACK32) and support
// blending (VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT with optimal tiling).
struct TargetDesc {
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    // Null: dynamic rendering when the device has it enabled, and always usable with renderToImage.
    // Otherwise WidgetBox writes colour attachment 0 of `subpass`; other attachments get a write
    // mask of 0.
    VkRenderPass renderPass = VK_NULL_HANDLE;
    std::uint32_t subpass = 0;
    std::uint32_t colorAttachmentCount = 1;
    // What the host binds under dynamic rendering; never read or written.
    VkFormat depthFormat = VK_FORMAT_UNDEFINED;
    VkFormat stencilFormat = VK_FORMAT_UNDEFINED;
    // What SDR white maps to on float targets (non-finite or <= 0 means 1).
    float sdrWhiteScale = 1.0f;
};

// The host's device, as the renderer uses it. Device::rendererInfo fills one for a Device.
struct RendererCreateInfo {
    PFN_vkGetInstanceProcAddr getInstanceProcAddr = nullptr;
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    // Must support graphics. There is no VkQueue: the renderer never submits in embedded mode.
    std::uint32_t queueFamily = 0;
    // The version the host created the device with, at least 1.1.
    std::uint32_t apiVersion = VK_API_VERSION_1_1;
    // The host enabled dynamic rendering (core 1.3 or VK_KHR_dynamic_rendering).
    bool dynamicRendering = false;
    // 1..8.
    std::uint32_t framesInFlight = 2;
    VkPipelineCache pipelineCache = VK_NULL_HANDLE;
    const VkAllocationCallbacks* allocator = nullptr;
    std::size_t stagingBytesPerSlot = 4u << 20;
    std::vector<TargetDesc> targets{};
};

// One render() snapshot handed from the UI thread to the render thread: copies of every window's
// draw list and the point in the texture-op queue the frame includes. A handle to pooled storage:
// it holds a shared reference to the pool, so it may outlive the renderer (it is then inert) and
// returning it to the pool happens when it is destroyed, on whichever thread does that.
class Frame {
   public:
    Frame() noexcept;
    Frame(Frame&&) noexcept;
    Frame& operator=(Frame&&) noexcept;
    ~Frame();
    Frame(const Frame&) = delete;
    Frame& operator=(const Frame&) = delete;

    // No render() happened since the previous takeFrame (or a default or moved-from Frame).
    bool empty() const;
    // The frame's identity: strictly increases per non-empty takeFrame. 0 when empty.
    std::uint64_t number() const;
    // The last texture op this frame includes; repeats across frames without texture ops.
    std::uint64_t opSequence() const;
    // The windows rendered, in render() order.
    std::span<const WindowId> windows() const;

   private:
    friend struct detail::FrameAccess;
    std::shared_ptr<detail::FramePool> pool_;
    detail::FrameData* data_ = nullptr;  // owned; returned to pool_ on destruction
};

// Where Renderer::draw records a window: a declared target, the pixel size of the host's
// attachment (also the viewport and the scissor bounds) and the frame-in-flight slot.
struct DrawTarget {
    TargetId target{};
    VkExtent2D extent{};
    std::uint32_t slot = 0;
};

// Where Renderer::renderToImage draws a window: a declared target with a null renderPass and 1
// sample, the host's image and a view of it in the target's format (the image needs
// COLOR_ATTACHMENT usage), its pixel size, the layout it is in when the recorded commands run
// (oldLayout) and the one it is left in (newLayout), whether it is cleared to clearColor first
// (otherwise its contents are loaded and drawn over), and the frame-in-flight slot.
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

// Draws WidgetBox frames into the host's command buffers on the host's device (embedded mode: it
// never submits). Pass it to Context::setRenderer.
//
// A frame has two calls on the render thread: prepare(frame, cmd, slot) outside any render pass
// records the frame's texture work (creations, uploads, destructions), then draw(frame, window,
// cmd, target) inside the host's pass (a render pass with the target's renderPass and subpass, or
// dynamic rendering) records one window. The slot promise: before the host records with slot `s`
// for a new frame number, the GPU work it recorded with `s` before has completed, and command
// buffers are submitted to one queue in recording order.
//
// Render to image: renderToImage(frame, window, cmd, target) outside any pass draws a window into
// a host image (an in-world screen, say), with dynamic rendering when the host enabled it and
// otherwise with the renderer's own render pass and a framebuffer it caches per (view, extent).
// The image and its view belong to the host; before destroying a view it rendered into, the host
// calls forgetImageView(view), which releases the cached framebuffer once the slot that last
// used it retires.
//
// External images: registerExternal binds a host VkImageView under a new texture id, which
// widgets draw with Painter::image. It is sampled in TextureRGBA mode, so the view must have a
// non-sRGB format and premultiplied, sRGB-encoded contents (as the renderer's own RGBA8 textures
// after upload), and the image must be in the bound layout whenever a submitted frame samples it
// (the host's barriers; renderToImage's newLayout is one). The renderer never creates or
// destroys an external view: the host keeps it alive until the frames that sampled it have
// completed, and before destroying it calls ctx.destroyTexture(id) or setExternal(id, null).
// A binding applies from the next prepare whose frame includes it; a replaced binding's
// descriptor set is freed when the slot whose prepare applied the change retires.
//
// Threads: the UI thread calls createTexture, updateTexture, destroyTexture, render, takeFrame,
// registerExternal and setExternal; the render thread (any one thread at a time) calls prepare,
// draw, renderToImage, hasTexture, hasExternal, forgetImageView and stats (these see the GPU
// side, so a texture op shows in hasTexture and hasExternal after the next prepare); addTarget
// may be called from either while no prepare or draw runs. The destructor never waits for the
// GPU: the host does that first.
class Renderer final : public RendererBackend {
   public:
    // Null on failure, with the reason in *error when given: a missing handle or function, an
    // apiVersion below 1.1, framesInFlight outside 1..8, a queue family without graphics, an
    // unsupported target format ("unsupported target format <n>") or one without blending
    // ("target format <n> does not support blending"), or a Vulkan object that failed.
    static std::unique_ptr<Renderer> create(const RendererCreateInfo& info, std::string* error = nullptr);
    ~Renderer() override;
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    // Declares one more target and builds its pipeline; the next TargetId, or nullopt with the
    // reason in *error (the same format checks as create).
    std::optional<TargetId> addTarget(const TargetDesc& desc, std::string* error = nullptr);

    // RendererBackend (UI thread): queued, applied by the next prepare whose frame includes them.
    void createTexture(TextureId id, const TextureDesc& desc, std::span<const std::byte> pixels) override;
    void updateTexture(TextureId id, int x, int y, int w, int h, std::span<const std::byte> pixels) override;
    void destroyTexture(TextureId id) override;
    // Copies each window's draw list into the open frame.
    void render(std::span<const FrameOutput> outputs) override;

    // UI thread. The frame render() built since the last takeFrame, or an empty Frame.
    Frame takeFrame();

    // Render thread, outside any render pass: records the texture ops the frame includes and not
    // yet applied. True when recorded, and also for a frame already prepared (nothing is recorded
    // again); false, recording nothing, for an empty frame, one from another renderer, a frame
    // older than the last prepared one, a null command buffer or a slot >= framesInFlight.
    // Skipping prepare on a frame is supported: draw then uses the textures of the last prepare.
    bool prepare(Frame& frame, VkCommandBuffer cmd, std::uint32_t slot);
    // Render thread, inside the host's pass: records `window` of the frame. True when recorded
    // (an empty draw list records nothing and is true); false, recording nothing, for an empty or
    // foreign frame, a window not in the frame, an unknown target, a zero extent, a slot >=
    // framesInFlight, a null-renderPass target on a device without dynamic rendering, before the
    // first prepare, a draw list whose indices reach past its vertices, or when buffer memory runs
    // out.
    bool draw(const Frame& frame, WindowId window, VkCommandBuffer cmd, const DrawTarget& target);
    // Render thread, outside any render pass and after prepare of the same frame: draws `window`
    // into target.image. Transitions it from oldLayout to COLOR_ATTACHMENT_OPTIMAL (after all
    // earlier commands), clears it when target.clear, draws, and transitions it to newLayout
    // (before all later commands). True when recorded; false, recording nothing, for the cases
    // draw refuses and for a target declared with a renderPass or with more than one sample (or,
    // under dynamic rendering, with more than one colour attachment or a depth or stencil
    // format), a null image or view, a newLayout of UNDEFINED or PREINITIALIZED, or a
    // framebuffer that cannot be created.
    bool renderToImage(const Frame& frame, WindowId window, VkCommandBuffer cmd, const ImageTarget& target);

    // UI thread. Registers `view` with ctx.createExternalTexture({width, height, RGBA8}) and
    // binds it under the new id (in `layout` when sampled); TextureId::Invalid, binding nothing,
    // for a null view or a non-positive size.
    TextureId registerExternal(Context& ctx, VkImageView view, VkImageLayout layout, int width, int height);
    // UI thread. Binds `view` under `id` from the next prepare on, replacing a texture the
    // renderer created under `id` or an earlier binding; a null view unbinds. Ignores
    // TextureId::Invalid and TextureId{1} (the built-in white). destroyTexture(id) and
    // createTexture(id, ...) unbind it.
    void setExternal(TextureId id, VkImageView view, VkImageLayout layout);
    // Render thread: a host view is bound under `id` (after the prepare that bound it).
    bool hasExternal(TextureId id) const;
    // Render thread: the host is about to destroy `view`; the framebuffer cached for it (render
    // to image without dynamic rendering) is released when the slot that last used it retires.
    void forgetImageView(VkImageView view);

    // Render thread: the texture exists on the GPU side (after the prepare that created it).
    // External bindings are not textures (hasExternal).
    bool hasTexture(TextureId id) const;

    struct Stats {
        std::uint64_t pipelinesCreated = 0;
        std::uint64_t imagesCreated = 0;  // texture images (not the built-in fallback)
        std::uint64_t imagesLive = 0;
        std::uint64_t buffersGrown = 0;  // ring replacements and one-off buffers
        std::uint64_t descriptorPoolsCreated = 0;
        std::uint64_t renderPassesCreated = 0;
        std::uint64_t framebuffersCreated = 0;
        std::uint64_t uploadBytes = 0;  // pixel bytes copied to textures
        std::uint64_t framesPrepared = 0;
        std::uint64_t drawCalls = 0;  // vkCmdDrawIndexed calls
        std::uint64_t framesAllocated = 0;  // frames allocated past the pool
        std::uint64_t queuedOpBytes = 0;  // pixel bytes of texture ops not yet prepared
    };
    // Render thread.
    const Stats& stats() const;

   private:
    friend struct detail::RendererAccess;
    struct Impl;
    explicit Renderer(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

enum class MessageSeverity : std::uint8_t { Info, Warning, Error };

struct DeviceCreateInfo {
    // The loader's entry point (from SDL_Vulkan_GetVkGetInstanceProcAddr, the NDK's libvulkan,
    // MoltenVK, ...). Required.
    PFN_vkGetInstanceProcAddr getInstanceProcAddr = nullptr;
    // Instance extensions the host needs (VK_KHR_surface and its platform's, for a surface). Each
    // must be available, or create fails naming it.
    std::vector<std::string> instanceExtensions{};
    // Enables VK_LAYER_KHRONOS_validation and VK_EXT_debug_utils when they are present (see
    // Device::validationActive).
    bool validation = false;
    // Called with every WARNING and ERROR the debug messenger reports, from any thread.
    std::function<void(MessageSeverity, std::string_view)> onMessage{};
    // Creates the surface the device's queue must present to, once the instance exists.
    std::function<VkSurfaceKHR(VkInstance)> createSurface{};
    // Only a physical device with exactly this name (VkPhysicalDeviceProperties::deviceName).
    std::string preferredDeviceName{};
};

// An instance, a physical device, a logical device and one graphics queue, for hosts that do not
// have their own (tests, examples, standalone apps).
//
// Instance API version: the loader's, capped at 1.3; at least 1.1. Physical device: the first of
// discrete, integrated, virtual and CPU (in that order) at Vulkan 1.1 or later whose name matches
// preferredDeviceName when given, with a graphics queue family that presents to surface() when
// createSurface is set. Enables VK_KHR_swapchain when available, VK_KHR_dynamic_rendering below
// 1.3 when available, the dynamic rendering feature when supported, and the portability
// extensions (MoltenVK) when present.
class Device {
   public:
    // Null on failure, with the reason in *error when given.
    static std::unique_ptr<Device> create(const DeviceCreateInfo& info, std::string* error = nullptr);
    // Waits for the device to be idle, then destroys it, the surface createSurface returned, the
    // debug messenger and the instance.
    ~Device();
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;

    VkInstance instance() const;
    VkPhysicalDevice physicalDevice() const;
    VkDevice device() const;
    std::uint32_t queueFamily() const;
    VkQueue queue() const;
    // The version the device was created with: the lower of the instance's and the device's.
    std::uint32_t apiVersion() const;
    bool dynamicRendering() const;
    std::string_view deviceName() const;
    // The surface createSurface returned, or VK_NULL_HANDLE.
    VkSurfaceKHR surface() const;
    // The validation layer is enabled and its messages reach onMessage and messageCount.
    bool validationActive() const;
    // Messages of at least `atLeast` reported so far (only WARNING and ERROR are reported).
    std::uint64_t messageCount(MessageSeverity atLeast) const;
    // This device as a RendererCreateInfo (no targets).
    RendererCreateInfo rendererInfo(std::uint32_t framesInFlight = 2) const;
    // vkDeviceWaitIdle; false when it fails (a lost device).
    bool waitIdle();

   private:
    struct Impl;
    explicit Device(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

struct PresenterCreateInfo {
    // The surface to present to (the Device's queue family must present to it). The host owns it
    // and destroys it after the Presenter.
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    // The window present() draws.
    WindowId window{};
    // The swapchain's pixel size when the surface leaves it to the application (Wayland,
    // headless); zero there skips frames until resize() gives one. A surface that defines its
    // own current extent (Win32, X11, Android) uses that, so it may stay zero.
    VkExtent2D extent{};
    // FIFO; otherwise MAILBOX, then IMMEDIATE, then FIFO, whichever the surface offers first.
    bool vsync = true;
    // R16G16B16A16_SFLOAT in VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT when the surface offers it
    // (hdrActive()), else SDR.
    bool hdr = false;
    // What SDR white maps to on an HDR swapchain (paperWhiteNits / 80); see TargetDesc.
    float sdrWhiteScale = 1.0f;
    VkClearColorValue clearColor{{0, 0, 0, 1}};
};

// Presents one window of a Renderer's frames to a surface, for standalone apps: the swapchain,
// its image views, and per frame-in-flight slot (the renderer's framesInFlight) a command pool, a
// command buffer, a fence and an acquire semaphore, plus a present semaphore per swapchain image.
// It declares its own target on the renderer (and another whenever the swapchain's format
// changes). One Presenter per Renderer; the Renderer and the Device outlive it.
//
// SDR swapchains are B8G8R8A8_UNORM or R8G8B8A8_UNORM in SRGB_NONLINEAR (sRGB-encoded values
// written as they are, like the SDL3 renderer's swapchain). Swapchains use the IDENTITY
// pre-transform, so a rotated Android surface reports SUBOPTIMAL; a SUBOPTIMAL result recreates
// the swapchain only when the surface's extent (or the requested one) differs from the
// swapchain's.
//
// Threads: present, waitIdle, stats and the inject hooks on the render thread (the one that
// prepares and draws the renderer's frames); resize, setPaused and paused from any thread.
class Presenter {
   public:
    enum class Status : std::uint8_t {
        Presented,  // drawn and queued for presentation
        Skipped,    // paused, no swapchain, a zero extent or an empty frame: nothing recorded
        OutOfDate,  // the swapchain was out of date and has been recreated; present the next frame
        DeviceLost,
        Failed,  // a frame from another renderer, a window not in the frame, or a Vulkan failure
    };

    // Null on failure, with the reason in *error when given: a renderer on another VkDevice or
    // already presented by another Presenter, a device without VK_KHR_swapchain, a surface its
    // queue family cannot present to or without a usable format, or a Vulkan object that failed.
    static std::unique_ptr<Presenter> create(Device& device, Renderer& renderer, const PresenterCreateInfo& info,
                                             std::string* error = nullptr);
    // Waits for its submitted work, then destroys what it owns (not its targets).
    ~Presenter();
    Presenter(const Presenter&) = delete;
    Presenter& operator=(const Presenter&) = delete;

    // Waits for its slot's previous frame, records prepare and a clear-and-draw pass of the
    // window into the acquired image, submits and presents. Out-of-date at acquire recreates the
    // swapchain and returns OutOfDate (the frame's texture work is still submitted); out-of-date
    // at present recreates before the next frame.
    Status present(Frame& frame);
    // The swapchain is recreated at this extent before the next frame (where the surface leaves
    // the extent to the application; elsewhere it rechecks the surface's own). A zero extent
    // there skips frames until a non-zero one; a minimised window whose surface reports a zero
    // extent skips by itself.
    void resize(VkExtent2D extent);
    // While paused, present skips without recording; texture ops stay queued in the renderer.
    void setPaused(bool paused);
    bool paused() const;
    // Waits for every frame it submitted.
    void waitIdle();

    VkFormat format() const;
    VkColorSpaceKHR colorSpace() const;
    VkExtent2D extent() const;
    bool hdrActive() const;
    // The renderer target of the current swapchain format.
    TargetId target() const;

    struct Stats {
        // Images queued for presentation, including a cleared image whose draw failed (Failed).
        std::uint64_t framesPresented = 0;
        std::uint64_t swapchainsCreated = 0;
        std::uint64_t fenceWaits = 0;  // waits on a slot's fence from an earlier present
    };
    const Stats& stats() const;

    // Test hooks: the next n acquires report VK_ERROR_OUT_OF_DATE_KHR; the next n presents
    // report VK_SUBOPTIMAL_KHR.
    void injectOutOfDate(std::uint32_t n);
    void injectSuboptimal(std::uint32_t n);

   private:
    friend struct detail::PresenterAccess;
    struct Impl;
    explicit Presenter(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

}  // namespace wb::vulkan
