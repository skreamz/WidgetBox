// The Vulkan smoke app: one window drawn through wb::vulkan (Device, Renderer, Presenter) on a
// surface from SDL_Vulkan_CreateSurface, with the loader from SDL (SDL_Vulkan_LoadLibrary). The
// Android smoke script (tools/mobile/android_smoke.sh, mode vulkan) drives it and waits for its
// log lines, each "WB_VK ..." at INFO in SDL_LOG_CATEGORY_APPLICATION (logcat on Android, stderr on
// the desktop). The marker texts are an interface: keep them in step with the script.
//
//   WB_VK first-frame probe=ok
//   WB_VK effect-glow ok pixel=<r>,<g>,<b>,<a>
//   WB_VK skin-mark ok pixel=<r>,<g>,<b>,<a>
//   WB_VK lifecycle=background surface-lost
//   WB_VK lifecycle=foreground surface-restored textures-created=0 probe=ok
//   WB_VK swapchain-recreated extent=<w>x<h> window=<w>x<h> currentTransform=<name>
//   WB_VK activity re-created
//   WB_VK steady after-rotation recreations=0
//   WB_VK quit code=0
//   WB_VK unavailable <reason>
//
// The window shows a red 40 x 40 panel and an 8 x 8 green texture. Every 30 presented frames
// (and for the first-frame and foreground markers) the presented frame is also drawn with
// Renderer::renderToImage into an image of the window's pixel size, and one pixel at the panel's
// centre is read back: probe=ok when it is (255, 0, 0, 255) within 1. A failed probe logs
// "WB_VK probe=fail ..." and the app exits with 1.
//
// Effects (3c): beside them a blue 16 x 16 box with a green glow (radius 6, strength 2) and a
// teal one that wobbles. The first frame's probe also reads a pixel 2 layout units right of the
// glowing box, inside its halo: "effect-glow ok" when green is lit there (at least 24 above red
// and blue) but below full (at most 250), so the layer, its blur passes and the composite ran on
// the device. Otherwise "WB_VK effect-glow fail ..." and the app exits with 1.
//
// Skins (3d): beside the effect boxes a checked Checkbox styled by an in-memory theme (parseTheme,
// scoped to the checkbox with Widget::setTheme): its indicator has a looping 4-frame
// frames(texture("probe/sheet", ...)) skin and a texture("probe/tick") mark, named through an
// app-side TextureResolver over textures the app generates. The first frame's probe also reads the
// pixel at the indicator's centre: "skin-mark ok" when it is the tick's centre texel within 2 per
// channel, otherwise "WB_VK skin-mark fail ..." and the app exits with 1.
//
// Lifecycle (decisions "Android lifecycle"), in an SDL event watch on the thread that owns the
// Context and the device (SDL raises the Android lifecycle events there, from its event pump):
// entering the background, presenter.setPaused(true), ctx.suspend(), presenter.surfaceLost(),
// device.destroySurface(old); returning, presenter.setSurface(device.createSurface()),
// setPaused(false), ctx.resume(). Textures survive: the foreground marker reports how many
// texture images the renderer created since the background (textures-created). SDL does not
// hold Android's surfaceDestroyed callback until this thread has seen the pause, so the last
// present before it may return SurfaceLost: logged ("present=surface-lost") and accepted, as the
// Presenter documents; every Failed is still an error.
//
// Rotation is a resize. Every swapchain recreation other than the one setSurface makes logs
// "swapchain-recreated"; 60 presented frames after the first recreation of a quiet period the
// app logs how many more followed ("steady after-rotation recreations=<n>"; anything but 0 fails).
// A rotated Android surface gets a rotated swapchain, whose extent is the window's size with width
// and height exchanged, so from portrait to landscape the logged extent stays the same; the line
// also has the window's size and the surface's currentTransform (IDENTITY, ROTATE_90, ...). A
// recreation for another transform starts the count of 60 frames again, as one for another size does. Where the
// Presenter leaves the rotation to the compositor, every present reports SUBOPTIMAL, which must not
// recreate a swapchain that would come out the same.
//
// "unavailable" (no loader, no instance extensions, no device that presents to the surface, no
// surface) exits with 77, so the desktop ctest reports it as skipped; with WB_REQUIRE_GPU set it
// exits with 1. On the desktop the NVIDIA proprietary driver has no VK_EXT_headless_surface, which
// SDL's offscreen video driver needs.
//
// Flags: --wb-vk-selftest drives the whole sequence itself (the desktop ctest under
// SDL_VIDEODRIVER=offscreen): after the first frame it pushes the background and foreground events
// (SDL runs the watch inside SDL_PushEvent) and then swaps the window's width and height, and it
// quits with 0 once every marker was logged (1 if that takes more than 1200 loop iterations).
// --wb-vk-exit-after=<n> quits after n presented frames. On Android, Back is passed to the system
// (SDL_SendAndroidBackButton).
//
// The native module (docs/guides/mobile.md section 17) is attached through sdl3::NativeLink and
// polled every frame, as an embedded host does: the system settings, the phone keyboard and, on
// Android, the display density as the window's scale and a park through an activity re-creation.
// The frame that re-attached after a re-creation draws nothing and logs
// "WB_VK activity re-created"; SDL's background and foreground around the re-creation then give
// the app a new surface and swapchain (the lifecycle lines above).
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <widgetbox/effects.hpp>
#include <widgetbox/layout.hpp>
#include <widgetbox/main.hpp>
#if WB_SDL3_HAS_NATIVE
#include <widgetbox/native.hpp>
#endif
#include <widgetbox/painter.hpp>
#include <widgetbox/sdl3.hpp>
#include <widgetbox/skin.hpp>
#include <widgetbox/theme_file.hpp>
#include <widgetbox/vulkan.hpp>
#include <widgetbox/widgets.hpp>
// After vulkan.hpp: SDL then uses <vulkan/vulkan_core.h>'s handle types.
#include <SDL3/SDL_vulkan.h>

// A literal format, so SDL_LogInfo's printf checking still applies.
#define WB_VK_LOG(...) SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "WB_VK " __VA_ARGS__)

namespace {

using wb::vulkan::Device;
using wb::vulkan::Frame;
using wb::vulkan::Presenter;
using wb::vulkan::Renderer;
using wb::vulkan::TargetId;
using Status = wb::vulkan::Presenter::Status;

constexpr VkFormat kProbeFormat = VK_FORMAT_R8G8B8A8_UNORM;
constexpr int kProbeEvery = 30;
constexpr int kSteadyFrames = 60;
constexpr std::uint64_t kSelftestIterationLimit = 1200;
constexpr std::size_t kMaxProbePoints = 3;

// "unavailable": the environment has no usable Vulkan (exit 77), as opposed to a failure (1).
struct Unavailable : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct Flags {
    bool selftest = false;
    std::uint64_t exitAfter = 0;  // 0: never
};

Flags parseFlags(int argc, char* argv[]) {
    Flags f;
    constexpr std::string_view exitAfter = "--wb-vk-exit-after=";
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--wb-vk-selftest") {
            f.selftest = true;
        } else if (arg.starts_with(exitAfter)) {
            const std::string_view n = arg.substr(exitAfter.size());
            std::uint64_t v = 0;
            const auto [end, ec] = std::from_chars(n.data(), n.data() + n.size(), v);
            if (ec == std::errc{} && end == n.data() + n.size()) f.exitAfter = v;
            else SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "WB_VK ignoring %s", argv[i]);
        }
    }
    return f;
}

// The red 40 x 40 panel the probe reads.
class RedPanel : public wb::Widget {
public:
    RedPanel() { layout().minSize = layout().maxSize = wb::Size{40, 40}; }
    wb::Size measure(wb::Size) override { return {40, 40}; }

protected:
    void paintContent(wb::Painter& p) override { p.fillRect(bounds(), wb::Color{255, 0, 0, 255}); }
};

// A solid 16 x 16 box, drawn through the effect layer set on it (glow or wobble).
class EffectBox : public wb::Widget {
public:
    explicit EffectBox(wb::Color c) : color_(c) { layout().minSize = layout().maxSize = wb::Size{16, 16}; }
    wb::Size measure(wb::Size) override { return {16, 16}; }

protected:
    void paintContent(wb::Painter& p) override { p.fillRect(bounds(), color_); }

private:
    wb::Color color_;
};

// The skin probe's textures (3d): a 16 x 16 tick (an opaque magenta diamond on transparent, so
// its centre texel and its neighbours are the same colour) and a 64 x 16 sheet of four 16 x 16
// frames in four oranges, named "probe/tick" and "probe/sheet" through the app's resolver.
constexpr std::array<std::uint8_t, 4> kTickTexel{255, 0, 255, 255};

std::vector<std::byte> tickPixels() {
    std::vector<std::byte> px(16 * 16 * 4);
    for (int y = 0; y < 16; ++y) {
        for (int x = 0; x < 16; ++x) {
            const bool on = std::abs(x - 7.5) + std::abs(y - 7.5) <= 6;
            for (std::size_t c = 0; c < 4; ++c)
                px[static_cast<std::size_t>((y * 16 + x) * 4) + c] = std::byte{on ? kTickTexel[c] : std::uint8_t{0}};
        }
    }
    return px;
}

std::vector<std::byte> sheetPixels() {
    std::vector<std::byte> px(64 * 16 * 4);
    for (int y = 0; y < 16; ++y) {
        for (int x = 0; x < 64; ++x) {
            const auto frame = static_cast<std::uint8_t>(x / 16);
            const std::array<std::uint8_t, 4> c{255, static_cast<std::uint8_t>(80 + 40 * frame), 0, 255};
            for (std::size_t i = 0; i < 4; ++i) px[static_cast<std::size_t>((y * 64 + x) * 4) + i] = std::byte{c[i]};
        }
    }
    return px;
}

// The probe checkbox's theme: the dark theme plus the indicator's flipbook skin and tick mark.
constexpr std::string_view kSkinTheme = R"(@base dark;
Checkbox::indicator:checked {
    skin: frames(texture("probe/sheet", 0, 0, 16, 16), 4, 8, loop);
    mark: texture("probe/tick");
})";

// A surface's current transform as Vulkan names it (0: it could not be asked).
const char* transformName(VkSurfaceTransformFlagsKHR t) {
    switch (t) {
        case VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR: return "IDENTITY";
        case VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR: return "ROTATE_90";
        case VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR: return "ROTATE_180";
        case VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR: return "ROTATE_270";
        case 0: return "unknown";
        default: return "other";
    }
}

// The glow probe's verdict on the pixel in the halo: green lit, but below full.
bool haloLit(const std::array<std::uint8_t, 4>& px) {
    const int g = px[1];
    return g >= int{px[0]} + 24 && g >= int{px[2]} + 24 && g <= 250;
}

// The device commands the probe uses, resolved through the loader SDL loaded.
#define WB_VK_SMOKE_DEVICE_FNS(X)    \
    X(vkCreateCommandPool)           \
    X(vkDestroyCommandPool)          \
    X(vkResetCommandPool)            \
    X(vkAllocateCommandBuffers)      \
    X(vkBeginCommandBuffer)          \
    X(vkEndCommandBuffer)            \
    X(vkCreateFence)                 \
    X(vkDestroyFence)                \
    X(vkResetFences)                 \
    X(vkWaitForFences)               \
    X(vkQueueSubmit)                 \
    X(vkAllocateMemory)              \
    X(vkFreeMemory)                  \
    X(vkMapMemory)                   \
    X(vkCreateBuffer)                \
    X(vkDestroyBuffer)               \
    X(vkGetBufferMemoryRequirements) \
    X(vkBindBufferMemory)            \
    X(vkCreateImage)                 \
    X(vkDestroyImage)                \
    X(vkGetImageMemoryRequirements)  \
    X(vkBindImageMemory)             \
    X(vkCreateImageView)             \
    X(vkDestroyImageView)            \
    X(vkCmdCopyImageToBuffer)        \
    X(vkCmdPipelineBarrier)

// Renders a presented frame's window into an image of its own and reads one pixel back. Its own
// command pool, fence and one-pixel host-visible buffer; the image follows the window's pixel
// size. Every probe waits for the Presenter's frames first and for its own submission after, so
// it keeps the renderer's slot promise (it records with slot 0).
class Probe {
public:
    Probe(PFN_vkGetInstanceProcAddr gipa, Device& dev, Renderer& renderer, TargetId target)
        : dev_(dev), renderer_(renderer), target_(target), device_(dev.device()) {
        auto getDeviceProcAddr =
            reinterpret_cast<PFN_vkGetDeviceProcAddr>(gipa(dev.instance(), "vkGetDeviceProcAddr"));
        getMemoryProperties_ = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
            gipa(dev.instance(), "vkGetPhysicalDeviceMemoryProperties"));
        if (!getDeviceProcAddr || !getMemoryProperties_) throw std::runtime_error("probe: no device entry points");
#define WB_VK_SMOKE_LOAD(name)                                                             \
    name = reinterpret_cast<PFN_##name>(getDeviceProcAddr(device_, #name));                \
    if (!name) throw std::runtime_error("probe: missing " #name);
        WB_VK_SMOKE_DEVICE_FNS(WB_VK_SMOKE_LOAD)
#undef WB_VK_SMOKE_LOAD

        VkCommandPoolCreateInfo pi{};
        pi.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pi.queueFamilyIndex = dev.queueFamily();
        check(vkCreateCommandPool(device_, &pi, nullptr, &pool_), "vkCreateCommandPool");
        VkCommandBufferAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        ai.commandPool = pool_;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        check(vkAllocateCommandBuffers(device_, &ai, &cmd_), "vkAllocateCommandBuffers");
        VkFenceCreateInfo fi{};
        fi.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        check(vkCreateFence(device_, &fi, nullptr, &fence_), "vkCreateFence");

        VkBufferCreateInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bi.size = 4 * kMaxProbePoints;
        bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        check(vkCreateBuffer(device_, &bi, nullptr, &buffer_), "vkCreateBuffer");
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(device_, buffer_, &req);
        bufferMemory_ = allocate(req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        check(vkBindBufferMemory(device_, buffer_, bufferMemory_, 0), "vkBindBufferMemory");
        check(vkMapMemory(device_, bufferMemory_, 0, VK_WHOLE_SIZE, 0, &mapped_), "vkMapMemory");
    }
    ~Probe() {
        destroyImage();
        if (buffer_) vkDestroyBuffer(device_, buffer_, nullptr);
        if (bufferMemory_) vkFreeMemory(device_, bufferMemory_, nullptr);  // unmaps it
        if (fence_) vkDestroyFence(device_, fence_, nullptr);
        if (pool_) vkDestroyCommandPool(device_, pool_, nullptr);
    }
    Probe(const Probe&) = delete;
    Probe& operator=(const Probe&) = delete;

    // The pixels at `points` (at most kMaxProbePoints) of `window` in `frame`, drawn once into a
    // cleared (black) image of `extent`.
    std::vector<std::array<std::uint8_t, 4>> read(Presenter& presenter, Frame& frame, wb::WindowId window,
                                                  VkExtent2D extent, std::span<const VkOffset2D> points) {
        if (points.empty() || points.size() > kMaxProbePoints) throw std::runtime_error("probe: bad point count");
        presenter.waitIdle();
        if (extent.width != extent_.width || extent.height != extent_.height) makeImage(extent);
        check(vkResetCommandPool(device_, pool_, 0), "vkResetCommandPool");
        VkCommandBufferBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        check(vkBeginCommandBuffer(cmd_, &begin), "vkBeginCommandBuffer");
        // The Presenter prepared this frame already: prepare records no texture work again, only the
        // frame's effect passes (cheap when layers are cached).
        if (!renderer_.prepare(frame, cmd_, 0)) throw std::runtime_error("probe: prepare failed");
        wb::vulkan::ImageTarget t;
        t.target = target_;
        t.image = image_;
        t.view = view_;
        t.extent = extent_;
        t.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        t.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        t.clear = true;
        t.clearColor = VkClearColorValue{{0, 0, 0, 1}};
        t.slot = 0;
        if (!renderer_.renderToImage(frame, window, cmd_, t)) throw std::runtime_error("probe: renderToImage failed");
        std::array<VkBufferImageCopy, kMaxProbePoints> regions{};
        for (std::size_t i = 0; i < points.size(); ++i) {
            VkBufferImageCopy& region = regions[i];
            region.bufferOffset = 4 * i;
            region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.imageOffset = {points[i].x, points[i].y, 0};
            region.imageExtent = {1, 1, 1};
        }
        vkCmdCopyImageToBuffer(cmd_, image_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer_,
                               static_cast<std::uint32_t>(points.size()), regions.data());
        VkBufferMemoryBarrier toHost{};
        toHost.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
        toHost.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        toHost.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        toHost.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toHost.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toHost.buffer = buffer_;
        toHost.size = VK_WHOLE_SIZE;
        vkCmdPipelineBarrier(cmd_, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1,
                             &toHost, 0, nullptr);
        check(vkEndCommandBuffer(cmd_), "vkEndCommandBuffer");
        VkSubmitInfo si{};
        si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cmd_;
        check(vkQueueSubmit(dev_.queue(), 1, &si, fence_), "vkQueueSubmit");
        check(vkWaitForFences(device_, 1, &fence_, VK_TRUE, UINT64_MAX), "vkWaitForFences");
        check(vkResetFences(device_, 1, &fence_), "vkResetFences");
        const auto* px = static_cast<const std::uint8_t*>(mapped_);
        std::vector<std::array<std::uint8_t, 4>> out(points.size());
        for (std::size_t i = 0; i < points.size(); ++i)
            out[i] = {px[4 * i], px[4 * i + 1], px[4 * i + 2], px[4 * i + 3]};
        return out;
    }

private:
#define WB_VK_SMOKE_MEMBER(name) PFN_##name name = nullptr;
    WB_VK_SMOKE_DEVICE_FNS(WB_VK_SMOKE_MEMBER)
#undef WB_VK_SMOKE_MEMBER

    static void check(VkResult r, const char* what) {
        if (r != VK_SUCCESS) throw std::runtime_error(std::string("probe: ") + what + " failed: " + std::to_string(r));
    }

    VkDeviceMemory allocate(const VkMemoryRequirements& req, VkMemoryPropertyFlags flags) {
        VkPhysicalDeviceMemoryProperties props{};
        getMemoryProperties_(dev_.physicalDevice(), &props);
        for (std::uint32_t i = 0; i < props.memoryTypeCount; ++i) {
            if ((req.memoryTypeBits & (1u << i)) && (props.memoryTypes[i].propertyFlags & flags) == flags) {
                VkMemoryAllocateInfo ai{};
                ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
                ai.allocationSize = req.size;
                ai.memoryTypeIndex = i;
                VkDeviceMemory m = VK_NULL_HANDLE;
                check(vkAllocateMemory(device_, &ai, nullptr, &m), "vkAllocateMemory");
                return m;
            }
        }
        throw std::runtime_error("probe: no memory type");
    }

    void makeImage(VkExtent2D extent) {
        destroyImage();
        VkImageCreateInfo ii{};
        ii.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ii.imageType = VK_IMAGE_TYPE_2D;
        ii.format = kProbeFormat;
        ii.extent = {extent.width, extent.height, 1};
        ii.mipLevels = 1;
        ii.arrayLayers = 1;
        ii.samples = VK_SAMPLE_COUNT_1_BIT;
        ii.tiling = VK_IMAGE_TILING_OPTIMAL;
        ii.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        ii.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        check(vkCreateImage(device_, &ii, nullptr, &image_), "vkCreateImage");
        VkMemoryRequirements req{};
        vkGetImageMemoryRequirements(device_, image_, &req);
        imageMemory_ = allocate(req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        check(vkBindImageMemory(device_, image_, imageMemory_, 0), "vkBindImageMemory");
        VkImageViewCreateInfo vi{};
        vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        vi.image = image_;
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = kProbeFormat;
        vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        check(vkCreateImageView(device_, &vi, nullptr, &view_), "vkCreateImageView");
        extent_ = extent;
    }

    // Only after the probe's own submission completed (read waits for it).
    void destroyImage() {
        if (view_) {
            renderer_.forgetImageView(view_);
            vkDestroyImageView(device_, view_, nullptr);
        }
        if (image_) vkDestroyImage(device_, image_, nullptr);
        if (imageMemory_) vkFreeMemory(device_, imageMemory_, nullptr);
        view_ = VK_NULL_HANDLE;
        image_ = VK_NULL_HANDLE;
        imageMemory_ = VK_NULL_HANDLE;
        extent_ = {};
    }

    Device& dev_;
    Renderer& renderer_;
    TargetId target_;
    VkDevice device_;
    PFN_vkGetPhysicalDeviceMemoryProperties getMemoryProperties_ = nullptr;
    VkCommandPool pool_ = VK_NULL_HANDLE;
    VkCommandBuffer cmd_ = VK_NULL_HANDLE;
    VkFence fence_ = VK_NULL_HANDLE;
    VkBuffer buffer_ = VK_NULL_HANDLE;
    VkDeviceMemory bufferMemory_ = VK_NULL_HANDLE;
    void* mapped_ = nullptr;
    VkImage image_ = VK_NULL_HANDLE;
    VkDeviceMemory imageMemory_ = VK_NULL_HANDLE;
    VkImageView view_ = VK_NULL_HANDLE;
    VkExtent2D extent_{};
};

// SDL_Init and the loader, undone in reverse order.
struct SdlSession {
    bool loader = false;
    SDL_Window* window = nullptr;
    SdlSession() {
        if (!SDL_Init(SDL_INIT_VIDEO)) throw Unavailable(std::string("SDL_Init: ") + SDL_GetError());
    }
    ~SdlSession() {
        if (window) SDL_DestroyWindow(window);
        if (loader) SDL_Vulkan_UnloadLibrary();
        SDL_Quit();
    }
    SdlSession(const SdlSession&) = delete;
    SdlSession& operator=(const SdlSession&) = delete;
};

class SmokeApp {
public:
    explicit SmokeApp(const Flags& flags) : flags_(flags) {}
    SmokeApp(const SmokeApp&) = delete;
    SmokeApp& operator=(const SmokeApp&) = delete;
    ~SmokeApp() {
        // The watch first: no lifecycle event may reach a half-destroyed app.
        if (watching_) SDL_RemoveEventWatch(&SmokeApp::eventWatch, this);
        if (presenter_) presenter_->waitIdle();
        probe_.reset();
        presenter_.reset();
        ctx_.setRenderer(nullptr);
    }

    int run();

private:
    static bool SDLCALL eventWatch(void* userdata, SDL_Event* e);
    void onLifecycle(Uint32 type);
    void enterBackground();
    void enterForeground();
    void frame();
    void afterPresent(Status status, Frame& f);
    bool probeOk(Frame& f, const char* what, bool glow = false);
    // Layout units -> pixels (userScale, then the window's pixels per platform unit).
    VkOffset2D toPixels(wb::Vec2 p) const;
    void selftestStep();
    // The presenter's and the renderer's state, for a failure message.
    std::string describe(const Frame& f) const {
        const Presenter::Stats& ps = presenter_->stats();
        const Renderer::Stats& rs = renderer_->stats();
        const VkExtent2D e = presenter_->extent();
        return "frame " + std::to_string(f.number()) + " windows " + std::to_string(f.windows().size()) +
               ", swapchain " + std::to_string(e.width) + "x" + std::to_string(e.height) + " format " +
               std::to_string(presenter_->format()) + " target " +
               (presenter_->target() ? std::to_string(static_cast<std::uint32_t>(*presenter_->target())) : "none") +
               ", presented " +
               std::to_string(ps.framesPresented) + " swapchains " + std::to_string(ps.swapchainsCreated) +
               " fence waits " + std::to_string(ps.fenceWaits) + ", renderer lost " +
               std::to_string(renderer_->deviceLost() ? 1 : 0) + " prepared " + std::to_string(rs.framesPrepared) +
               " draws " + std::to_string(rs.drawCalls) + " pipelines " + std::to_string(rs.pipelinesCreated) +
               ", paused " + std::to_string(presenter_->paused() ? 1 : 0) + " background " +
               std::to_string(background_ ? 1 : 0) + ", " + surfaceState();
    }
    // vkGetPhysicalDeviceSurfaceCapabilitiesKHR on the current surface, which there must be.
    VkResult surfaceCaps(VkSurfaceCapabilitiesKHR& c) const {
        auto caps = reinterpret_cast<PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR>(
            gipa_(device_->instance(), "vkGetPhysicalDeviceSurfaceCapabilitiesKHR"));
        return caps ? caps(device_->physicalDevice(), device_->surface(), &c) : VK_ERROR_EXTENSION_NOT_PRESENT;
    }
    // The surface's current transform; 0 when it cannot be asked.
    VkSurfaceTransformFlagsKHR surfaceTransform() const {
        VkSurfaceCapabilitiesKHR c{};
        if (device_->surface() == VK_NULL_HANDLE || surfaceCaps(c) != VK_SUCCESS) return 0;
        return c.currentTransform;
    }
    // The surface, for a failure message.
    std::string surfaceState() const {
        if (device_->surface() == VK_NULL_HANDLE) return "no surface";
        VkSurfaceCapabilitiesKHR c{};
        const VkResult r = surfaceCaps(c);
        return "surface caps result " + std::to_string(r) + " extent " + std::to_string(c.currentExtent.width) +
               "x" + std::to_string(c.currentExtent.height) + " transform " + std::to_string(c.currentTransform);
    }
    void fail(const char* what) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "WB_VK error: %s", what);
        failed_ = true;
    }

    Flags flags_;
    SdlSession sdl_;
    PFN_vkGetInstanceProcAddr gipa_ = nullptr;
    std::unique_ptr<Device> device_;
    std::unique_ptr<Renderer> renderer_;
    TargetId probeTarget_{};
    // Declared after the renderer, so destroyed before it, and the Context before the Platform
    // (the embedded teardown order); ~SmokeApp detaches the renderer first.
    wb::sdl3::Platform platform_;
    wb::Context ctx_;
#if WB_SDL3_HAS_NATIVE
    // After the Context, so destroyed before it; the window (sdl_) outlives both.
    std::unique_ptr<wb::native::Platform> native_;
    std::unique_ptr<wb::sdl3::NativeLink> nativeLink_;
#endif
    wb::Window* window_ = nullptr;
    RedPanel* panel_ = nullptr;
    EffectBox* glowBox_ = nullptr;
    wb::Checkbox* skinBox_ = nullptr;
    std::unique_ptr<Presenter> presenter_;
    std::unique_ptr<Probe> probe_;
    bool watching_ = false;
    SDL_ThreadID owner_ = 0;
    // Lifecycle events raised off the owner thread, applied at the start of the next frame.
    std::mutex deferredMutex_;
    std::vector<Uint32> deferred_;

    bool running_ = true;
    bool failed_ = false;
    std::uint64_t validationMessages_ = 0;
    VkExtent2D pixelSize_{};
    std::uint64_t presented_ = 0;
    bool loggedFirstFrame_ = false;
    bool background_ = false;
    bool awaitForeground_ = false;
    std::uint64_t imagesAtBackground_ = 0;
    // Swapchain recreations: the count last seen, and the open steady window.
    std::uint64_t swapchainsSeen_ = 0;
    bool steadyOpen_ = false;
    VkExtent2D steadyExtent_{};  // the swapchain's when it opened
    VkExtent2D steadyPixels_{};  // and the window's: a rotation may change only this one
    VkSurfaceTransformFlagsKHR transform_ = 0;        // the surface's at the last recreation
    VkSurfaceTransformFlagsKHR steadyTransform_ = 0;  // and when the window opened: a half turn changes only this
    std::uint64_t steadyBase_ = 0;
    std::uint64_t steadyFrames_ = 0;
    // --wb-vk-selftest progress.
    int selftestStage_ = 0;
    std::uint64_t iterations_ = 0;  // frame() calls
    bool sawForeground_ = false, sawSteady_ = false, sawGlow_ = false, sawSkinMark_ = false;
};

bool SDLCALL SmokeApp::eventWatch(void* userdata, SDL_Event* e) {
    auto* self = static_cast<SmokeApp*>(userdata);
    switch (e->type) {
        case SDL_EVENT_DID_ENTER_BACKGROUND:
        case SDL_EVENT_WILL_ENTER_FOREGROUND:
            if (SDL_GetCurrentThreadID() == self->owner_) {
                self->onLifecycle(e->type);
            } else {
                // Never the Context or the Presenter from another thread: the loop applies it.
                if (e->type == SDL_EVENT_DID_ENTER_BACKGROUND && self->presenter_) self->presenter_->setPaused(true);
                std::lock_guard lock(self->deferredMutex_);
                self->deferred_.push_back(e->type);
            }
            break;
        default: break;
    }
    return true;
}

void SmokeApp::onLifecycle(Uint32 type) {
    try {
        if (type == SDL_EVENT_DID_ENTER_BACKGROUND) enterBackground();
        else enterForeground();
    } catch (const std::exception& ex) {
        fail(ex.what());
        running_ = false;
    }
}

void SmokeApp::enterBackground() {
    if (background_) return;
    background_ = true;
    awaitForeground_ = false;
    imagesAtBackground_ = renderer_->stats().imagesCreated;
    presenter_->setPaused(true);
    ctx_.suspend();
    presenter_->surfaceLost();
    device_->destroySurface(device_->surface());
    WB_VK_LOG("lifecycle=background surface-lost");
}

void SmokeApp::enterForeground() {
    if (!background_) return;
    background_ = false;
    const VkSurfaceKHR surface = device_->createSurface();
    if (surface == VK_NULL_HANDLE) throw std::runtime_error(std::string("no surface on resume: ") + SDL_GetError());
    if (!presenter_->setSurface(surface)) throw std::runtime_error("Presenter::setSurface failed on resume");
    // The swapchain setSurface made is not a recreation.
    swapchainsSeen_ = presenter_->stats().swapchainsCreated;
    presenter_->setPaused(false);
    ctx_.resume();
    awaitForeground_ = true;
}

VkOffset2D SmokeApp::toPixels(wb::Vec2 p) const {
    const wb::Size size = window_->size();
    const double kx = static_cast<double>(ctx_.userScale()) * pixelSize_.width / static_cast<double>(size.w);
    const double ky = static_cast<double>(ctx_.userScale()) * pixelSize_.height / static_cast<double>(size.h);
    const double x = std::floor(static_cast<double>(p.x) * kx), y = std::floor(static_cast<double>(p.y) * ky);
    if (!(x >= 0 && y >= 0 && x < pixelSize_.width && y < pixelSize_.height)) return {-1, -1};
    return {static_cast<std::int32_t>(x), static_cast<std::int32_t>(y)};
}

bool SmokeApp::probeOk(Frame& f, const char* what, bool glow) {
    const wb::Size size = window_->size();
    if (size.w <= 0 || size.h <= 0 || pixelSize_.width == 0 || pixelSize_.height == 0) {
        fail("probe: the window has no size");
        return false;
    }
    // The panel's centre, and with `glow` a point 2 layout units right of the glowing box and the
    // skinned checkbox's indicator centre (toggles.cpp: a 16-unit box at the content's left,
    // centred vertically).
    const wb::Rect b = panel_->bounds();
    std::array<VkOffset2D, kMaxProbePoints> points{};
    std::size_t n = 0;
    points[n++] = toPixels({b.x + b.w / 2, b.y + b.h / 2});
    if (glow) {
        const wb::Rect g = glowBox_->bounds();
        points[n++] = toPixels({g.x + g.w + 2, g.y + g.h / 2});
        const wb::Rect c = skinBox_->bounds().inset(skinBox_->style().padding);
        points[n++] = toPixels({c.x + 8, c.y + c.h / 2});
    }
    static constexpr std::array<const char*, kMaxProbePoints> kOutside{
        "probe: the panel is outside the window", "probe: the glow box is outside the window",
        "probe: the skinned checkbox is outside the window"};
    for (std::size_t i = 0; i < n; ++i) {
        if (points[i].x < 0) {
            fail(kOutside[i]);
            return false;
        }
    }
    const std::vector<std::array<std::uint8_t, 4>> px =
        probe_->read(*presenter_, f, window_->id(), pixelSize_, std::span<const VkOffset2D>(points.data(), n));
    const std::array<int, 4> want{255, 0, 0, 255};
    bool ok = true;
    for (std::size_t i = 0; i < 4; ++i) ok = ok && std::abs(int{px[0][i]} - want[i]) <= 1;
    if (!ok) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "WB_VK probe=fail (%s) pixel=%d,%d,%d,%d at %d,%d of %ux%u", what,
                     px[0][0], px[0][1], px[0][2], px[0][3], points[0].x, points[0].y, pixelSize_.width,
                     pixelSize_.height);
        failed_ = true;
    }
    if (glow) {
        const std::array<std::uint8_t, 4>& halo = px[1];
        if (haloLit(halo)) {
            sawGlow_ = true;
            WB_VK_LOG("effect-glow ok pixel=%d,%d,%d,%d", halo[0], halo[1], halo[2], halo[3]);
        } else {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "WB_VK effect-glow fail pixel=%d,%d,%d,%d at %d,%d of %ux%u",
                         halo[0], halo[1], halo[2], halo[3], points[1].x, points[1].y, pixelSize_.width,
                         pixelSize_.height);
            failed_ = true;
        }
        const std::array<std::uint8_t, 4>& tick = px[2];
        bool tickOk = true;
        for (std::size_t i = 0; i < 4; ++i) tickOk = tickOk && std::abs(int{tick[i]} - int{kTickTexel[i]}) <= 2;
        if (tickOk) {
            sawSkinMark_ = true;
            WB_VK_LOG("skin-mark ok pixel=%d,%d,%d,%d", tick[0], tick[1], tick[2], tick[3]);
        } else {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "WB_VK skin-mark fail pixel=%d,%d,%d,%d at %d,%d of %ux%u",
                         tick[0], tick[1], tick[2], tick[3], points[2].x, points[2].y, pixelSize_.width,
                         pixelSize_.height);
            failed_ = true;
        }
    }
    return ok;
}

void SmokeApp::afterPresent(Status status, Frame& f) {
    switch (status) {
        case Status::Presented:
        case Status::Skipped:
        case Status::OutOfDate: break;
        case Status::DeviceLost: throw std::runtime_error("Presenter::present: device lost");
        case Status::SurfaceLost:
            // Android destroys the surface in SDL's surfaceDestroyed callback (Java thread) right
            // after queueing the pause, which this thread sees only at its next event pump: a
            // present in between reports the surface lost. The Presenter then skips until
            // setSurface, which only the foreground handler calls, so without the pause that
            // follows no further marker would appear.
            if (background_) throw std::runtime_error("Presenter::present: surface lost in the background");
            WB_VK_LOG("present=surface-lost (before the pause)");
            return;
        case Status::Failed: throw std::runtime_error("Presenter::present failed (" + describe(f) + ")");
    }

    // Recreations (rotation, resize, out of date), counted before this frame's steady check.
    const auto same = [](VkExtent2D a, VkExtent2D b) { return a.width == b.width && a.height == b.height; };
    const std::uint64_t swapchains = presenter_->stats().swapchainsCreated;
    const VkExtent2D e = presenter_->extent();
    const bool recreated = swapchains > swapchainsSeen_;
    if (recreated) {
        swapchainsSeen_ = swapchains;
        transform_ = surfaceTransform();
        WB_VK_LOG("swapchain-recreated extent=%ux%u window=%ux%u currentTransform=%s", e.width, e.height,
                  pixelSize_.width, pixelSize_.height, transformName(transform_));
    }
    // A real resize or rotation restarts the window, also when the window's size follows the
    // swapchain's a frame later, or the surface turns after both; a recreation at the sizes and the
    // rotation it opened with is what counts as a storm.
    const bool resized = steadyOpen_ && !(same(e, steadyExtent_) && same(pixelSize_, steadyPixels_) &&
                                          transform_ == steadyTransform_);
    if (resized || (recreated && !steadyOpen_)) {
        steadyOpen_ = true;
        steadyBase_ = swapchains;
        steadyFrames_ = 0;
        steadyExtent_ = e;
        steadyPixels_ = pixelSize_;
        steadyTransform_ = transform_;
    }
    if (status != Status::Presented) return;
    ++presented_;

    if (!loggedFirstFrame_) {
        loggedFirstFrame_ = true;
        // The first frame was prepared with slot 0, the probe's: its effect layers composite.
        WB_VK_LOG("first-frame probe=%s", probeOk(f, "first frame", true) ? "ok" : "fail");
    } else if (awaitForeground_) {
        awaitForeground_ = false;
        const std::uint64_t created = renderer_->stats().imagesCreated - imagesAtBackground_;
        const bool ok = probeOk(f, "foreground");
        WB_VK_LOG("lifecycle=foreground surface-restored textures-created=%llu probe=%s",
                  static_cast<unsigned long long>(created), ok ? "ok" : "fail");
        if (created != 0) fail("textures were created again after the foreground");
        sawForeground_ = true;
    } else if (presented_ % kProbeEvery == 0) {
        probeOk(f, "periodic");
    }

    if (steadyOpen_ && ++steadyFrames_ == kSteadyFrames) {
        steadyOpen_ = false;
        const std::uint64_t more = swapchainsSeen_ - steadyBase_;
        WB_VK_LOG("steady after-rotation recreations=%llu", static_cast<unsigned long long>(more));
        if (more != 0) fail("the swapchain kept being recreated after the rotation");
        else sawSteady_ = true;
    }
}

// --wb-vk-selftest: background and foreground after the first frame, then a "rotation" (the
// window's width and height swapped), then quit once the steady marker was logged.
void SmokeApp::selftestStep() {
    auto push = [](Uint32 type) {
        SDL_Event e{};
        e.type = type;
        SDL_PushEvent(&e);  // runs the watch on this thread
    };
    switch (selftestStage_) {
        case 0:
            if (!loggedFirstFrame_) return;
            push(SDL_EVENT_WILL_ENTER_BACKGROUND);
            push(SDL_EVENT_DID_ENTER_BACKGROUND);
            ++selftestStage_;
            return;
        case 1:
            push(SDL_EVENT_WILL_ENTER_FOREGROUND);
            push(SDL_EVENT_DID_ENTER_FOREGROUND);
            ++selftestStage_;
            return;
        case 2: {
            if (!sawForeground_) return;
            int w = 0, h = 0;
            SDL_GetWindowSize(sdl_.window, &w, &h);
            SDL_SetWindowSize(sdl_.window, h, w);
            ++selftestStage_;
            return;
        }
        case 3:
            if (sawSteady_) running_ = false;
            return;
        default: return;
    }
}

void SmokeApp::frame() {
    {
        std::vector<Uint32> raised;
        {
            std::lock_guard lock(deferredMutex_);
            raised.swap(deferred_);
        }
        for (const Uint32 type : raised) onLifecycle(type);
    }
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_TERMINATING) running_ = false;
#ifdef SDL_PLATFORM_ANDROID
        // SDL hands Back to the app as SDLK_AC_BACK; the app has no use for it, so it goes on to
        // the system (the activity finishes or moves to the background), as wb::App's systemBack.
        if (e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_AC_BACK && !e.key.repeat) SDL_SendAndroidBackButton();
#endif
        platform_.processEvent(ctx_, e);
#if WB_SDL3_HAS_NATIVE
        nativeLink_->processEvent(e);  // the native settings, re-read on focus (the foreground: the link)
#endif
    }
    if (!running_) return;
#if WB_SDL3_HAS_NATIVE
    const wb::sdl3::NativeLink::Polled polled = nativeLink_->poll();
    if (polled.lifecycleMissed) {
        // SDL gave the re-creation no background or foreground (a resume reached SDL first): the
        // same surface teardown and rebuild as for the pair the watch sees.
        WB_VK_LOG("re-creation without lifecycle events");
        onLifecycle(SDL_EVENT_DID_ENTER_BACKGROUND);
        onLifecycle(SDL_EVENT_WILL_ENTER_FOREGROUND);
        if (!running_) return;
    }
    if (polled.reattached) {  // no frame in this iteration (NativeLink::Polled)
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "WB_VK activity re-created");
        return;
    }
#endif
    platform_.syncWindows(ctx_);
    int pw = 0, ph = 0;
    SDL_GetWindowSizeInPixels(sdl_.window, &pw, &ph);
    const VkExtent2D px{static_cast<std::uint32_t>(pw > 0 ? pw : 0), static_cast<std::uint32_t>(ph > 0 ? ph : 0)};
    if (px.width != pixelSize_.width || px.height != pixelSize_.height) {
        pixelSize_ = px;
        presenter_->resize(px);  // rotation is a resize
    }

    ctx_.requestRedraw();
    ctx_.update(1.0 / 60);
    ctx_.render();
    Frame f = renderer_->takeFrame();
    const Status status = presenter_->present(f);
    afterPresent(status, f);
    if (status != Status::Presented) SDL_WaitEventTimeout(nullptr, 10);  // nothing shown: do not spin

    if (flags_.selftest) {
        selftestStep();
        if (++iterations_ > kSelftestIterationLimit) {
            fail("selftest: the sequence did not finish");
            running_ = false;
        }
    }
    if (flags_.exitAfter > 0 && presented_ >= flags_.exitAfter) running_ = false;
}

int SmokeApp::run() {
    // 1. The loader through SDL, and the instance extensions its surfaces need.
    if (!SDL_Vulkan_LoadLibrary(nullptr)) throw Unavailable(std::string("no Vulkan loader: ") + SDL_GetError());
    sdl_.loader = true;
    gipa_ = reinterpret_cast<PFN_vkGetInstanceProcAddr>(SDL_Vulkan_GetVkGetInstanceProcAddr());
    if (!gipa_) throw Unavailable(std::string("no vkGetInstanceProcAddr: ") + SDL_GetError());
    Uint32 extensionCount = 0;
    const char* const* extensions = SDL_Vulkan_GetInstanceExtensions(&extensionCount);
    if (!extensions) throw Unavailable(std::string("no surface instance extensions: ") + SDL_GetError());

    // 2. The window (Vulkan) and the device whose queue presents to its surface.
    sdl_.window = SDL_CreateWindow("WidgetBox Vulkan smoke", 480, 800,
                                   SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!sdl_.window) throw std::runtime_error(std::string("SDL_CreateWindow: ") + SDL_GetError());
    wb::vulkan::DeviceCreateInfo di;
    di.getInstanceProcAddr = gipa_;
    for (Uint32 i = 0; i < extensionCount; ++i) di.instanceExtensions.emplace_back(extensions[i]);
    di.validation = true;  // only where the layer is installed (the desktop); every message fails the run
    di.onMessage = [](wb::vulkan::MessageSeverity, std::string_view text) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "WB_VK validation: %.*s", static_cast<int>(text.size()),
                     text.data());
    };
    SDL_Window* sdlWindow = sdl_.window;
    di.createSurface = [sdlWindow](VkInstance instance) {
        VkSurfaceKHR s = VK_NULL_HANDLE;
        if (!SDL_Vulkan_CreateSurface(sdlWindow, instance, nullptr, &s)) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "WB_VK SDL_Vulkan_CreateSurface: %s", SDL_GetError());
            return VkSurfaceKHR{VK_NULL_HANDLE};
        }
        return s;
    };
    std::string error;
    device_ = Device::create(di, &error);
    if (!device_) throw Unavailable("no Vulkan device for the window's surface: " + error);
    if (device_->surface() == VK_NULL_HANDLE) throw Unavailable("no surface: " + std::string(SDL_GetError()));
    const std::string deviceName(device_->deviceName());
    WB_VK_LOG("device=%s api=%u.%u dynamic-rendering=%d validation=%d", deviceName.c_str(),
              VK_API_VERSION_MAJOR(device_->apiVersion()), VK_API_VERSION_MINOR(device_->apiVersion()),
              device_->dynamicRendering() ? 1 : 0, device_->validationActive() ? 1 : 0);

    // 3. The renderer with the probe's target (TargetId 0), and the Context.
    wb::vulkan::RendererCreateInfo ri = device_->rendererInfo(2);
    ri.targets.push_back({.format = kProbeFormat});
    renderer_ = Renderer::create(ri, &error);
    if (!renderer_) throw std::runtime_error("Renderer::create: " + error);
    probeTarget_ = TargetId{0};

    platform_.setManageLifecycle(false);  // the watch below applies the lifecycle itself
    wb::Window& w = ctx_.createWindow({.title = "WidgetBox Vulkan smoke", .size = {480, 800},
                                       .clearBackground = true});
    window_ = &w;
    platform_.attachWindow(w, sdl_.window);
    ctx_.setPlatform(&platform_);
    ctx_.setRenderer(renderer_.get());
    ctx_.setWakeHook(platform_.wakeHook());
    platform_.syncWindows(ctx_);
#if WB_SDL3_HAS_NATIVE
    native_ = std::make_unique<wb::native::Platform>(ctx_);
    native_->setWake(platform_.wakeHook());
    nativeLink_ = std::make_unique<wb::sdl3::NativeLink>(ctx_, platform_, *native_);
    nativeLink_->attach(w);
    native_->refresh();
    nativeLink_->poll();
#endif

    auto& page = w.root().add<wb::Column>();
    page.setSpacing(8).setPadding(wb::Insets::all(16));
    auto& row = page.add<wb::Row>();
    row.setSpacing(8);
    panel_ = &row.add<RedPanel>();
    std::vector<std::byte> green(8 * 8 * 4);
    for (std::size_t i = 0; i < green.size(); i += 4) {
        green[i + 1] = std::byte{255};
        green[i + 3] = std::byte{255};
    }
    const wb::TextureId texture = ctx_.createTexture({8, 8, wb::PixelFormat::RGBA8}, green);
    row.add<wb::Image>(texture, wb::Size{40, 40}).setFit(wb::ImageFit::Fill);
    // The effect widgets (3c): a glowing box the first-frame probe reads beside, then a wobbling
    // one, 16 apart so the glow's halo and the wobble stay clear of each other.
    auto& effects = page.add<wb::Row>();
    effects.setSpacing(16);
    glowBox_ = &effects.add<EffectBox>(wb::Color{0, 0, 255, 255});
    glowBox_->setEffects(wb::Effects{.spread = wb::SpreadEffect{.color = {0, 255, 0, 255}, .radius = 6, .strength = 2}});
    effects.add<EffectBox>(wb::Color{0, 160, 160, 255})
        .setEffects(wb::Effects{.deform = wb::DeformEffect{.kind = wb::DeformKind::Wobble, .amplitude = 2}});
    // The skinned checkbox (3d): the resolver first, so the theme's texture() names resolve while
    // it is parsed. The textures are the app's; the Context keeps them until it is destroyed.
    const wb::TextureId tick = ctx_.createTexture({16, 16, wb::PixelFormat::RGBA8}, tickPixels());
    const wb::TextureId sheet = ctx_.createTexture({64, 16, wb::PixelFormat::RGBA8}, sheetPixels());
    ctx_.setTextureResolver([tick, sheet](std::string_view name) -> std::optional<wb::TextureRef> {
        if (name == "probe/tick") return wb::TextureRef{.texture = tick, .textureSize = {16, 16}};
        if (name == "probe/sheet") return wb::TextureRef{.texture = sheet, .textureSize = {64, 16}};
        return std::nullopt;
    });
    wb::ThemeParseOptions themeOptions;
    themeOptions.path = "<skin-probe>";
    themeOptions.resolveTextureName = [this](std::string_view name) { return ctx_.resolveTextureName(name); };
    const wb::ThemeParseResult skinTheme = wb::parseTheme(kSkinTheme, themeOptions);
    for (const wb::ThemeDiagnostic& d : skinTheme.diagnostics)
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "WB_VK error: skin theme: %s", d.format().c_str());
    if (!skinTheme.ok()) throw std::runtime_error("the skin probe's theme did not parse");
    skinBox_ = &effects.add<wb::Checkbox>("", true);
    skinBox_->setTheme(skinTheme.theme);
    skinBox_->layout().crossAlign = wb::Align::Center;

    // 4. The Presenter on the device's surface.
    int pw = 0, ph = 0;
    SDL_GetWindowSizeInPixels(sdl_.window, &pw, &ph);
    pixelSize_ = {static_cast<std::uint32_t>(pw > 0 ? pw : 0), static_cast<std::uint32_t>(ph > 0 ? ph : 0)};
    wb::vulkan::PresenterCreateInfo pi;
    pi.surface = device_->surface();
    pi.window = w.id();
    pi.extent = pixelSize_;
    presenter_ = Presenter::create(*device_, *renderer_, pi, &error);
    if (!presenter_) throw std::runtime_error("Presenter::create: " + error);
    swapchainsSeen_ = presenter_->stats().swapchainsCreated;
    probe_ = std::make_unique<Probe>(gipa_, *device_, *renderer_, probeTarget_);

    // 5. The lifecycle watch, on this (the owner) thread's events.
    owner_ = SDL_GetCurrentThreadID();
    if (!SDL_AddEventWatch(&SmokeApp::eventWatch, this))
        throw std::runtime_error(std::string("SDL_AddEventWatch: ") + SDL_GetError());
    watching_ = true;

    while (running_) frame();

    if (presenter_) presenter_->waitIdle();
    validationMessages_ = device_->messageCount(wb::vulkan::MessageSeverity::Warning);
    if (validationMessages_ != 0) fail("Vulkan validation reported messages");
    if (flags_.selftest && !(loggedFirstFrame_ && sawGlow_ && sawSkinMark_ && sawForeground_ && sawSteady_))
        fail("selftest: markers missing");
    return failed_ ? 1 : 0;
}

}  // namespace

#if defined(__GNUC__)
// LeakSanitizer builds: third-party leaks the app cannot fix (as tests/vulkan/gpu/vk_main.cpp).
// libdbus keeps allocations made during SDL video init, and Vulkan driver threads allocate
// per-thread state under pthread_once in modules that are unloaded (so nameless) before
// LeakSanitizer runs. WidgetBox does not use pthread_once or std::call_once; a future
// std::call_once in WidgetBox (built on pthread_once) would be exempt from this check too.
extern "C" __attribute__((used)) const char* __lsan_default_suppressions() {
    return "leak:libdbus-1.so\nleak:pthread_once\n";
}
#endif

int main(int argc, char* argv[]) {
    int code = 1;
    try {
        const Flags flags = parseFlags(argc, argv);
        auto app = std::make_unique<SmokeApp>(flags);
        code = app->run();
    } catch (const Unavailable& e) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "WB_VK unavailable %s", e.what());
        const char* require = SDL_getenv("WB_REQUIRE_GPU");
        code = (require && *require) ? 1 : 77;
    } catch (const std::exception& e) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "WB_VK error: %s", e.what());
        code = 1;
    }
    WB_VK_LOG("quit code=%d", code);
    return code;
}
