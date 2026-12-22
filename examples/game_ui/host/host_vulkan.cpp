// The Vulkan host (--vulkan): it owns its SDL window, its swapchain, its render pass (or dynamic
// rendering where the device has it), its command buffers and the loop, draws the example's own 3D
// scene, and embeds wb::vulkan::Renderer in the same command buffer (docs/guides/vulkan.md
// sections 3, 7 and 8; decisions, "The frame on each host"). Each frame:
//   1. GameUi::update(dt), Context::update(dt), Context::render(), Renderer::takeFrame().
//   2. Wait on the slot's fence, acquire a swapchain image, then record:
//      - prepare(frame, cmd, slot, PrepareInfo{.scenes = {{main window, scene view, extent}}}): the
//        texture work and the effect passes. The scene image still holds frame N-1's scene (in
//        SHADER_READ_ONLY_OPTIMAL), so the pause menu's backdrop blur sees the previous frame's
//        scene: invisible at 60 fps, and no extra pass.
//      - renderToImage(frame, terminal window, cmd, terminal image), when its content changed: the
//        in-world terminal, left in SHADER_READ_ONLY_OPTIMAL. The image is a host image of the
//        terminal's pixel size, registered once with registerExternal; the scene samples it as a
//        texture of its own.
//      - The scene pass into the scene image (SceneRendererVk), with its depth buffer; the
//        terminal quad samples the terminal image.
//      - A blit of the scene image to the swapchain image (then the scene image goes back to
//        SHADER_READ_ONLY_OPTIMAL for the next frame's prepare).
//      - The main pass on the swapchain image (loaded, not cleared): draw(frame, main window).
//   3. Submit and present.
// Under the offscreen video driver (the smoke test) the window's surface is a headless surface on
// the same real device.
//
// Input: as the SDL3 host, SDL events go through Platform::processEvent, except a mouse or finger
// event whose ray meets the in-world terminal (routeTerminalRay). Lifecycle (vulkan.md section 11,
// with the host's own swapchain): an SDL_AddEventWatch counts background and foreground events and
// stops new frames at once (on the owner thread it also waits for the GPU before returning). The
// loop applies them in order: background waits for the device, destroys the swapchain and the
// surface, then Context::suspend(); foreground creates the surface and the swapchain, then
// Context::resume(), and logs "game-ui resumed screen=<s> focus=<w>". Textures, pipelines, the
// scene's images and the device survive. VK_ERROR_SURFACE_LOST_KHR (an acquire, present or
// swapchain creation racing Android's surface destruction) is expected: the host lets go of the
// swapchain and the surface and skips frames until the background event; a loss with no background
// within kSurfaceLostFrames frames is a failure. The tour's lifecycle step injects one on the desktop.
//
// The native module, as the SDL3 host: attached through sdl3::NativeLink and polled every
// iteration, the suspended ones included (Android parks the host inside the poll during an
// activity re-creation), for the system settings, the phone keyboard and, on Android, the display
// density as the window's scale. The poll that re-attached after a re-creation draws no frame
// ("game-ui activity re-created"); SDL's background and foreground around it give the host a new
// surface and swapchain, and the first frame drawn after it logs "game-ui frame-after-recreation".
#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <SDL3/SDL.h>

#if WB_SDL3_HAS_NATIVE
#include <widgetbox/native.hpp>
#endif
#include <widgetbox/sdl3.hpp>
#include <widgetbox/vulkan.hpp>
#if WB_SDL3_HAS_TEXT
#include <widgetbox/text.hpp>
#endif
// After vulkan.hpp: SDL then uses <vulkan/vulkan_core.h>'s handle types.
#include <SDL3/SDL_vulkan.h>

#include "core/game_ui.hpp"
#include "core/scene.hpp"
#include "core/screens/hud_screen.hpp"
#include "core/screens/settings_screen.hpp"
#include "core/world.hpp"
#include "host/options.hpp"
#include "host/scene_vulkan.hpp"
#include "host/tour.hpp"

namespace game::host {

namespace {

constexpr std::uint32_t kFramesInFlight = 2;
// The scene image and the terminal image: non-sRGB, holding sRGB-encoded colour, as WidgetBox
// samples a scene image and an external image.
constexpr VkFormat kImageFormat = VK_FORMAT_R8G8B8A8_UNORM;
constexpr wb::vulkan::TargetId kTerminalTarget{0};  // renderToImage: a null render pass, 1 sample

// No usable Vulkan here (exit 77), as opposed to a failure (1).
struct Unavailable : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// VK_ERROR_SURFACE_LOST_KHR from a surface or swapchain call. Expected on Android, where the
// surface is destroyed before the app sees the background event (vulkan.md section 11): the host
// lets go of the swapchain and the surface and waits for that event.
struct SurfaceGone : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// vkCheck, with VK_ERROR_SURFACE_LOST_KHR thrown as SurfaceGone.
void surfaceCheck(VkResult r, const char* what) {
    if (r == VK_ERROR_SURFACE_LOST_KHR) throw SurfaceGone(std::string(what) + ": the surface was lost");
    vkCheck(r, what);
}

// Frames a lost surface may wait for its background event before it counts as a failure.
constexpr int kSurfaceLostFrames = 120;

// The lifecycle seen by the event watch (any thread), applied by the loop: counted, never
// coalesced (as the SDL3 host's).
struct Lifecycle {
    std::atomic<int> backgrounds{0}, foregrounds{0};
    // Whether the newest event was DID_ENTER_BACKGROUND.
    std::atomic<bool> inBackground{false};
    // No new frame: set by the watch on a background, cleared by the loop on a foreground.
    std::atomic<bool> paused{false};
    wb::vulkan::Device* device = nullptr;
    SDL_ThreadID owner = 0;  // the thread that records, submits and runs the loop
};

bool SDLCALL lifecycleWatch(void* userdata, SDL_Event* e) {
    auto* life = static_cast<Lifecycle*>(userdata);
    if (e->type == SDL_EVENT_DID_ENTER_BACKGROUND) {
        // Before the watch returns (iOS kills an app that submits GPU work after it): no new
        // frame, and on the thread that submits, the GPU's work so far finished.
        life->paused = true;
        if (life->device && SDL_GetCurrentThreadID() == life->owner) life->device->waitIdle();
        life->inBackground = true;
        ++life->backgrounds;
    } else if (e->type == SDL_EVENT_WILL_ENTER_FOREGROUND) {
        life->inBackground = false;
        ++life->foregrounds;
    }
    return true;
}

// SDL_Init, the Vulkan loader and the window, undone in reverse order.
struct SdlSession {
    bool loader = false;
    SDL_Window* window = nullptr;
    SdlSession() {
        if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) throw Unavailable(std::string("SDL_Init: ") + SDL_GetError());
    }
    ~SdlSession() {
        if (window) SDL_DestroyWindow(window);
        if (loader) SDL_Vulkan_UnloadLibrary();
        SDL_Quit();
    }
    SdlSession(const SdlSession&) = delete;
    SdlSession& operator=(const SdlSession&) = delete;
};

VkImageMemoryBarrier imageBarrier(VkImage image, VkImageLayout from, VkImageLayout to, VkAccessFlags srcAccess,
                                  VkAccessFlags dstAccess) {
    VkImageMemoryBarrier b{};
    b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    b.srcAccessMask = srcAccess;
    b.dstAccessMask = dstAccess;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    return b;
}

// Everything the host makes on the device (the swapchain, the main render passes, the slots, the
// scene and the terminal image), destroyed after the GPU is idle and before the Device.
class VulkanHost {
public:
    explicit VulkanHost(wb::vulkan::Device& dev)
        : dev_(dev), d_(dev.device()), vk_(dev), dynamic_(vk_.vkCmdBeginRendering != nullptr) {}
    ~VulkanHost() {
        dev_.waitIdle();
        destroySwapchain();
        for (Slot& s : slots_) {
            if (s.acquired) vk_.vkDestroySemaphore(d_, s.acquired, nullptr);
            if (s.fence) vk_.vkDestroyFence(d_, s.fence, nullptr);
            if (s.pool) vk_.vkDestroyCommandPool(d_, s.pool, nullptr);
        }
        for (MainTarget& t : targets_)
            if (t.renderPass) vk_.vkDestroyRenderPass(d_, t.renderPass, nullptr);
        scene.reset();
        destroyVkImage(vk_, d_, terminal_);
    }
    VulkanHost(const VulkanHost&) = delete;
    VulkanHost& operator=(const VulkanHost&) = delete;

    std::unique_ptr<SceneRendererVk> scene;

    // The swapchain format and the slots; the renderer's targets come after (initialTargets()).
    void init() {
        format_ = chooseSurfaceFormat(true);
        slots_.resize(kFramesInFlight);
        for (Slot& s : slots_) {
            VkCommandPoolCreateInfo pi{};
            pi.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
            pi.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
            pi.queueFamilyIndex = dev_.queueFamily();
            vkCheck(vk_.vkCreateCommandPool(d_, &pi, nullptr, &s.pool), "vkCreateCommandPool");
            VkCommandBufferAllocateInfo ai{};
            ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            ai.commandPool = s.pool;
            ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            ai.commandBufferCount = 1;
            vkCheck(vk_.vkAllocateCommandBuffers(d_, &ai, &s.cmd), "vkAllocateCommandBuffers");
            VkFenceCreateInfo fi{};
            fi.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
            vkCheck(vk_.vkCreateFence(d_, &fi, nullptr, &s.fence), "vkCreateFence");
            s.acquired = makeSemaphore();
        }
        outOfDate_ = true;  // the first frame creates the swapchain
    }

    bool dynamicRendering() const { return dynamic_; }
    // The renderer's target descriptions at create: the terminal (TargetId 0), then the main
    // window's for the swapchain's format (TargetId 1).
    std::vector<wb::vulkan::TargetDesc> initialTargets() {
        std::vector<wb::vulkan::TargetDesc> t;
        t.push_back({.format = kImageFormat});
        t.push_back({.format = format_, .renderPass = mainPassFor(format_)});
        targets_.back().id = wb::vulkan::TargetId{1};
        return t;
    }

    // The window's pixel size changed (or may have).
    void resized() { outOfDate_ = true; }

    // The background (vulkan.md section 11, the host's own swapchain): wait for the device, then
    // destroy the swapchain and the surface. The scene's images and the terminal survive.
    // Harmless after a lost surface (both are already gone).
    void surfaceLost() {
        if (!dev_.waitIdle()) throw std::runtime_error("vkDeviceWaitIdle failed");
        for (Slot& s : slots_) s.submitted = false;  // idle: every fence's work is done
        destroySwapchain();
        if (dev_.surface()) dev_.destroySurface(dev_.surface());
        lostFrames_ = -1;
    }
    // The foreground: a new surface, then its swapchain at the next frame (a new swapchain format
    // gets its own renderer target there).
    void surfaceBack() {
        if (dev_.surface()) return;
        if (dev_.createSurface() == VK_NULL_HANDLE)
            throw std::runtime_error(std::string("no surface on resume: ") + SDL_GetError());
        outOfDate_ = true;
        lostFrames_ = -1;
    }

    // Test hook: the next acquire reports VK_ERROR_SURFACE_LOST_KHR (as a present racing Android's
    // surface destruction does).
    void injectSurfaceLost() { injectLost_ = true; }
    // How many times a surface or swapchain call reported the surface lost.
    std::uint64_t surfaceLosses() const { return surfaceLosses_; }
    // How many times the swapchain was (re)created (the tour's steady-after-rotation check).
    std::uint64_t swapchainCreations() const { return swapchainCreations_; }

    // The terminal image, at the terminal's pixel size: made when first needed, and made again only
    // if that size changes. True when it was (re)made now (nothing rendered into it yet).
    bool ensureTerminal(wb::vulkan::Renderer& renderer, wb::Context& ctx, VkExtent2D size) {
        if (size.width == 0 || size.height == 0) return false;
        if (terminal_.image && size.width == terminal_.extent.width && size.height == terminal_.extent.height)
            return false;
        if (terminal_.image) {
            if (!dev_.waitIdle()) throw std::runtime_error("vkDeviceWaitIdle failed");
            for (Slot& s : slots_) s.submitted = false;
            renderer.forgetImageView(terminal_.view);
            renderer.setExternalTexture(terminalId_, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            destroyVkImage(vk_, d_, terminal_);
        }
        // A new view may reuse the old handle: the scene's sets must not take it for the old one.
        if (scene) scene->forgetTerminal();
        terminal_ = makeVkImage(vk_, dev_, kImageFormat, size,
                                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
        terminalLayout_ = VK_IMAGE_LAYOUT_UNDEFINED;
        if (terminalId_ == wb::TextureId::Invalid) {
            terminalId_ = renderer.registerExternal(ctx, terminal_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                                    static_cast<int>(size.width), static_cast<int>(size.height));
            if (terminalId_ == wb::TextureId::Invalid) throw std::runtime_error("registerExternal failed");
        } else {
            renderer.setExternalTexture(terminalId_, terminal_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        }
        return true;
    }

    // Starts a frame: waits on the slot's fence, (re)creates the swapchain and the scene's images
    // when needed, acquires an image and begins the slot's command buffer. False when there is
    // nothing to draw into (no surface, a zero-size window, an out-of-date swapchain, no image in
    // time): the next frame retries.
    bool begin(wb::vulkan::Renderer& renderer, VkExtent2D windowPixels) {
        Slot& cur = slots_[slotIndex_];
        // The renderer's slot promise: the work recorded with this slot before has completed.
        if (cur.submitted) vkCheck(vk_.vkWaitForFences(d_, 1, &cur.fence, VK_TRUE, UINT64_MAX), "vkWaitForFences");
        cur.submitted = false;
        if (!dev_.surface()) {
            // Lost, not backgrounded: the background event is on its way; without one, a failure.
            if (lostFrames_ >= 0 && ++lostFrames_ > kSurfaceLostFrames)
                throw std::runtime_error("the surface was lost and no background followed");
            return false;
        }
        try {
            return acquire(renderer, windowPixels);
        } catch (const SurfaceGone& e) {
            onSurfaceLost(e.what());
            return false;
        }
    }

private:
    static constexpr std::uint64_t kAcquireTimeoutNs = 250'000'000;  // a quarter of a second

    bool acquire(wb::vulkan::Renderer& renderer, VkExtent2D windowPixels) {
        Slot& cur = slots_[slotIndex_];
        if (windowPixels.width != lastWindowPixels_.width || windowPixels.height != lastWindowPixels_.height) {
            lastWindowPixels_ = windowPixels;
            outOfDate_ = true;
        }
        if (checkExtent_) checkExtent(windowPixels);
        if (outOfDate_ && !recreateSwapchain(renderer, windowPixels)) return false;

        const VkResult r = std::exchange(injectLost_, false)
                               ? VK_ERROR_SURFACE_LOST_KHR
                               : vk_.vkAcquireNextImageKHR(d_, swapchain_, kAcquireTimeoutNs, cur.acquired,
                                                           VK_NULL_HANDLE, &image_);
        // Some Android drivers never return from an unbounded acquire when the surface goes at the
        // wrong moment, which would stop the event pump too: no image in time skips the frame.
        if (r == VK_TIMEOUT || r == VK_NOT_READY) return false;
        if (r == VK_ERROR_OUT_OF_DATE_KHR) {
            outOfDate_ = true;
            return false;
        }
        if (r == VK_SUBOPTIMAL_KHR) checkExtent_ = true;
        else surfaceCheck(r, "vkAcquireNextImageKHR");

        vkCheck(vk_.vkResetCommandPool(d_, cur.pool, 0), "vkResetCommandPool");
        VkCommandBufferBeginInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkCheck(vk_.vkBeginCommandBuffer(cur.cmd, &bi), "vkBeginCommandBuffer");
        return true;
    }


public:
    std::uint32_t slot() const { return slotIndex_; }
    VkCommandBuffer cmd() const { return slots_[slotIndex_].cmd; }
    VkImageView terminalView() const { return terminal_.view; }
    bool terminalRendered() const { return terminalLayout_ != VK_IMAGE_LAYOUT_UNDEFINED; }
    // Whether the scene image holds a scene (in SHADER_READ_ONLY_OPTIMAL) for prepare.
    bool sceneReady() const { return scene && sceneReadyAt_ == scene->recreations() && sceneDrawn_; }

    // The terminal window into the terminal image (outside any pass, after prepare).
    bool renderTerminal(wb::vulkan::Renderer& renderer, const wb::vulkan::Frame& frame, wb::WindowId window) {
        wb::vulkan::ImageTarget t;
        t.target = kTerminalTarget;
        t.image = terminal_.image;
        t.view = terminal_.view;
        t.extent = terminal_.extent;
        t.oldLayout = terminalLayout_;
        t.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        t.clear = true;
        t.slot = slotIndex_;
        const bool ok = renderer.renderToImage(frame, window, cmd(), t);
        if (ok) terminalLayout_ = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        return ok;
    }

    // After the scene pass: the scene image to the swapchain image, the scene image back to
    // SHADER_READ_ONLY_OPTIMAL (for the next frame's prepare), then the main pass with the main
    // window drawn over the scene; ends, submits and presents.
    bool finish(wb::vulkan::Renderer& renderer, const wb::vulkan::Frame& frame, wb::WindowId mainWindow) {
        const VkCommandBuffer c = cmd();
        const VkImage swapImage = images_[image_];
        const VkImageMemoryBarrier toDst =
            imageBarrier(swapImage, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
                         VK_ACCESS_TRANSFER_WRITE_BIT);
        // TRANSFER is the stage the submit waits for the acquire at.
        vk_.vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                                 nullptr, 1, &toDst);
        VkImageBlit blit{};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.srcOffsets[1] = {static_cast<std::int32_t>(extent_.width), static_cast<std::int32_t>(extent_.height), 1};
        blit.dstSubresource = blit.srcSubresource;
        blit.dstOffsets[1] = blit.srcOffsets[1];
        vk_.vkCmdBlitImage(c, scene->sceneImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, swapImage,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_NEAREST);
        const VkImageMemoryBarrier after[2]{
            imageBarrier(scene->sceneImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, VK_ACCESS_SHADER_READ_BIT),
            imageBarrier(swapImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                         VK_ACCESS_TRANSFER_WRITE_BIT,
                         VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT),
        };
        vk_.vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                 VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                 0, 0, nullptr, 0, nullptr, 2, after);
        sceneDrawn_ = true;
        sceneReadyAt_ = scene->recreations();

        const MainTarget& target = targets_[currentTarget_];
        bool ok = true;
        if (dynamic_) {
            VkRenderingAttachmentInfo color{};
            color.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            color.imageView = views_[image_];
            color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            color.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            VkRenderingInfo ri{};
            ri.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
            ri.renderArea = {{0, 0}, extent_};
            ri.layerCount = 1;
            ri.colorAttachmentCount = 1;
            ri.pColorAttachments = &color;
            vk_.vkCmdBeginRendering(c, &ri);
            ok = renderer.draw(frame, mainWindow, c, {target.id, extent_, slotIndex_});
            vk_.vkCmdEndRendering(c);
            const VkImageMemoryBarrier toPresent =
                imageBarrier(swapImage, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                             VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0);
            vk_.vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                     VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &toPresent);
        } else {
            VkRenderPassBeginInfo rp{};
            rp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
            rp.renderPass = target.renderPass;
            rp.framebuffer = framebuffers_[image_];
            rp.renderArea = {{0, 0}, extent_};
            vk_.vkCmdBeginRenderPass(c, &rp, VK_SUBPASS_CONTENTS_INLINE);
            ok = renderer.draw(frame, mainWindow, c, {target.id, extent_, slotIndex_});
            vk_.vkCmdEndRenderPass(c);
        }
        vkCheck(vk_.vkEndCommandBuffer(c), "vkEndCommandBuffer");

        Slot& cur = slots_[slotIndex_];
        const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        VkSubmitInfo si{};
        si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        si.waitSemaphoreCount = 1;
        si.pWaitSemaphores = &cur.acquired;
        si.pWaitDstStageMask = &waitStage;
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cur.cmd;
        si.signalSemaphoreCount = 1;
        si.pSignalSemaphores = &rendered_[image_];
        vkCheck(vk_.vkResetFences(d_, 1, &cur.fence), "vkResetFences");
        // A VK_ERROR_DEVICE_LOST here would start the recovery in docs/guides/vulkan.md ("Device
        // loss"); the example stops instead.
        vkCheck(vk_.vkQueueSubmit(dev_.queue(), 1, &si, cur.fence), "vkQueueSubmit");
        cur.submitted = true;
        slotIndex_ = (slotIndex_ + 1) % kFramesInFlight;

        VkPresentInfoKHR pi{};
        pi.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        pi.waitSemaphoreCount = 1;
        pi.pWaitSemaphores = &rendered_[image_];
        pi.swapchainCount = 1;
        pi.pSwapchains = &swapchain_;
        pi.pImageIndices = &image_;
        const VkResult r = vk_.vkQueuePresentKHR(dev_.queue(), &pi);
        if (r == VK_ERROR_OUT_OF_DATE_KHR) outOfDate_ = true;
        else if (r == VK_SUBOPTIMAL_KHR) checkExtent_ = true;
        else if (r == VK_ERROR_SURFACE_LOST_KHR) onSurfaceLost("vkQueuePresentKHR: the surface was lost");
        else vkCheck(r, "vkQueuePresentKHR");
        return ok;
    }

private:
    struct Slot {
        VkCommandPool pool = VK_NULL_HANDLE;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;
        VkSemaphore acquired = VK_NULL_HANDLE;
        bool submitted = false;
    };
    // The renderer's target for one swapchain format, with the host's render pass for it (none
    // under dynamic rendering). Declared at startup and when the swapchain's format changes.
    struct MainTarget {
        VkFormat format = VK_FORMAT_UNDEFINED;
        VkRenderPass renderPass = VK_NULL_HANDLE;
        wb::vulkan::TargetId id{};
    };

    VkSemaphore makeSemaphore() {
        VkSemaphoreCreateInfo si{};
        si.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        VkSemaphore s = VK_NULL_HANDLE;
        vkCheck(vk_.vkCreateSemaphore(d_, &si, nullptr, &s), "vkCreateSemaphore");
        return s;
    }

    // The main pass: the swapchain image, loaded (the blitted scene is under the UI), left for
    // presentation. The renderer draws in its subpass 0.
    VkRenderPass mainPassFor(VkFormat fmt) {
        MainTarget t{fmt, VK_NULL_HANDLE, {}};
        if (!dynamic_) {
            VkAttachmentDescription attachment{};
            attachment.format = fmt;
            attachment.samples = VK_SAMPLE_COUNT_1_BIT;
            attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            attachment.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            attachment.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
            const VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
            VkSubpassDescription subpass{};
            subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
            subpass.colorAttachmentCount = 1;
            subpass.pColorAttachments = &ref;
            // The blit's barrier already made the image a colour attachment; this orders the
            // pass's load after it.
            VkSubpassDependency dependency{};
            dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
            dependency.dstSubpass = 0;
            dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
            dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
            dependency.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            VkRenderPassCreateInfo ri{};
            ri.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
            ri.attachmentCount = 1;
            ri.pAttachments = &attachment;
            ri.subpassCount = 1;
            ri.pSubpasses = &subpass;
            ri.dependencyCount = 1;
            ri.pDependencies = &dependency;
            vkCheck(vk_.vkCreateRenderPass(d_, &ri, nullptr, &t.renderPass), "vkCreateRenderPass");
        }
        targets_.push_back(t);
        currentTarget_ = targets_.size() - 1;
        return t.renderPass;
    }

    // UNORM, so WidgetBox's sRGB-encoded colours reach the display as they are (as wb::vulkan's
    // Presenter and the SDL3 renderer do), and a blit target.
    // At startup a surface without one means no usable Vulkan here (77); later, a failure.
    VkFormat chooseSurfaceFormat(bool startup) {
        std::uint32_t count = 0;
        surfaceCheck(vk_.vkGetPhysicalDeviceSurfaceFormatsKHR(dev_.physicalDevice(), dev_.surface(), &count, nullptr),
                "vkGetPhysicalDeviceSurfaceFormatsKHR");
        std::vector<VkSurfaceFormatKHR> formats(count);
        surfaceCheck(vk_.vkGetPhysicalDeviceSurfaceFormatsKHR(dev_.physicalDevice(), dev_.surface(), &count,
                                                              formats.data()),
                "vkGetPhysicalDeviceSurfaceFormatsKHR");
        for (const VkSurfaceFormatKHR& f : formats)
            if ((f.format == VK_FORMAT_B8G8R8A8_UNORM || f.format == VK_FORMAT_R8G8B8A8_UNORM) &&
                f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
                return f.format;
        if (startup) throw Unavailable("the surface offers no 8-bit UNORM format");
        throw std::runtime_error("the new surface offers no 8-bit UNORM format");
    }

    // The renderer's target for the swapchain's format: the one declared for it, or a new one.
    void selectTarget(wb::vulkan::Renderer& renderer, VkFormat fmt) {
        for (std::size_t i = 0; i < targets_.size(); ++i) {
            if (targets_[i].format == fmt) {
                currentTarget_ = i;
                return;
            }
        }
        const VkRenderPass pass = mainPassFor(fmt);
        std::string error;
        const std::optional<wb::vulkan::TargetId> id = renderer.addTarget({.format = fmt, .renderPass = pass}, &error);
        if (!id) throw std::runtime_error("Renderer::addTarget: " + error);
        targets_.back().id = *id;
    }

    void createSwapchain(wb::vulkan::Renderer& renderer, VkExtent2D windowPixels) {
        VkSurfaceCapabilitiesKHR caps{};
        surfaceCheck(vk_.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(dev_.physicalDevice(), dev_.surface(), &caps),
                "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
        // A surface that leaves the extent to the application (Wayland, headless) reports 0xFFFFFFFF.
        extent_ = caps.currentExtent.width != UINT32_MAX ? caps.currentExtent : windowPixels;
        if (extent_.width == 0 || extent_.height == 0) return;  // minimised: retried every frame
        if (!(caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT))
            throw std::runtime_error("the swapchain cannot be a blit destination");
        // A surface made on resume may offer another format: a renderer target for it.
        format_ = chooseSurfaceFormat(false);
        selectTarget(renderer, format_);
        std::uint32_t count = caps.minImageCount + 1;
        if (caps.maxImageCount != 0 && count > caps.maxImageCount) count = caps.maxImageCount;
        VkSwapchainCreateInfoKHR ci{};
        ci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
        ci.surface = dev_.surface();
        ci.minImageCount = count;
        ci.imageFormat = format_;
        ci.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
        ci.imageExtent = extent_;
        ci.imageArrayLayers = 1;
        ci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        ci.preTransform = (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
                              ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR
                              : caps.currentTransform;
        ci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        for (const VkCompositeAlphaFlagBitsKHR bit :
             {VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
              VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR, VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR}) {
            if (caps.supportedCompositeAlpha & bit) {
                ci.compositeAlpha = bit;
                break;
            }
        }
        ci.presentMode = VK_PRESENT_MODE_FIFO_KHR;
        ci.clipped = VK_TRUE;
        surfaceCheck(vk_.vkCreateSwapchainKHR(d_, &ci, nullptr, &swapchain_), "vkCreateSwapchainKHR");
        std::uint32_t n = 0;
        vkCheck(vk_.vkGetSwapchainImagesKHR(d_, swapchain_, &n, nullptr), "vkGetSwapchainImagesKHR");
        images_.resize(n);
        vkCheck(vk_.vkGetSwapchainImagesKHR(d_, swapchain_, &n, images_.data()), "vkGetSwapchainImagesKHR");
        for (VkImage img : images_) {
            VkImageViewCreateInfo vi{};
            vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            vi.image = img;
            vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
            vi.format = format_;
            vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            VkImageView view = VK_NULL_HANDLE;
            vkCheck(vk_.vkCreateImageView(d_, &vi, nullptr, &view), "vkCreateImageView");
            views_.push_back(view);
            if (!dynamic_) {
                VkFramebufferCreateInfo fi{};
                fi.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
                fi.renderPass = targets_[currentTarget_].renderPass;
                fi.attachmentCount = 1;
                fi.pAttachments = &view;
                fi.width = extent_.width;
                fi.height = extent_.height;
                fi.layers = 1;
                VkFramebuffer fb = VK_NULL_HANDLE;
                vkCheck(vk_.vkCreateFramebuffer(d_, &fi, nullptr, &fb), "vkCreateFramebuffer");
                framebuffers_.push_back(fb);
            }
            rendered_.push_back(makeSemaphore());
        }
        outOfDate_ = false;
    }

    // The surface was lost: let go of the swapchain and the surface (as the Presenter does), then
    // skip frames until the background event (surfaceLost() is then harmless) and the foreground
    // (surfaceBack() makes a new surface).
    void onSurfaceLost(const char* why) {
        SDL_Log("game-ui surface lost (%s); waiting for the background", why);
        ++surfaceLosses_;
        if (!dev_.waitIdle()) throw std::runtime_error("vkDeviceWaitIdle failed");
        for (Slot& s : slots_) s.submitted = false;
        destroySwapchain();
        if (dev_.surface()) dev_.destroySurface(dev_.surface());
        outOfDate_ = true;
        lostFrames_ = 0;
    }

    void destroySwapchain() {
        for (VkFramebuffer fb : framebuffers_) vk_.vkDestroyFramebuffer(d_, fb, nullptr);
        for (VkImageView v : views_) vk_.vkDestroyImageView(d_, v, nullptr);
        for (VkSemaphore s : rendered_) vk_.vkDestroySemaphore(d_, s, nullptr);
        if (swapchain_) vk_.vkDestroySwapchainKHR(d_, swapchain_, nullptr);
        framebuffers_.clear();
        views_.clear();
        rendered_.clear();
        images_.clear();
        swapchain_ = VK_NULL_HANDLE;
    }

    // After a SUBOPTIMAL result: recreated only when the surface's extent changed (a rotated
    // Android surface stays SUBOPTIMAL with the IDENTITY transform; wb::vulkan's Presenter uses
    // the same rule).
    void checkExtent(VkExtent2D windowPixels) {
        checkExtent_ = false;
        if (outOfDate_) return;
        VkSurfaceCapabilitiesKHR caps{};
        surfaceCheck(vk_.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(dev_.physicalDevice(), dev_.surface(), &caps),
                "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
        const VkExtent2D e = caps.currentExtent.width != UINT32_MAX ? caps.currentExtent : windowPixels;
        if (e.width != extent_.width || e.height != extent_.height) outOfDate_ = true;
    }

    // The swapchain at the window's size, and the scene's images at the swapchain's (re-created
    // only when that size changed). False while the window has no size.
    bool recreateSwapchain(wb::vulkan::Renderer& renderer, VkExtent2D windowPixels) {
        ++swapchainCreations_;
        if (!dev_.waitIdle()) throw std::runtime_error("vkDeviceWaitIdle failed");
        for (Slot& s : slots_) s.submitted = false;
        destroySwapchain();
        createSwapchain(renderer, windowPixels);
        if (outOfDate_) return false;
        if (!scene->resize(extent_)) throw std::runtime_error("the scene's images could not be created");
        return true;
    }

    wb::vulkan::Device& dev_;
    VkDevice d_;
    VkApi vk_;
    bool dynamic_;
    VkFormat format_ = VK_FORMAT_UNDEFINED;
    std::vector<MainTarget> targets_;
    std::size_t currentTarget_ = 0;
    std::vector<Slot> slots_;
    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    VkExtent2D extent_{};
    VkExtent2D lastWindowPixels_{};
    std::vector<VkImage> images_;
    std::vector<VkImageView> views_;
    std::vector<VkFramebuffer> framebuffers_;
    std::vector<VkSemaphore> rendered_;  // per swapchain image
    bool outOfDate_ = true;
    bool checkExtent_ = false;
    std::uint32_t slotIndex_ = 0;
    std::uint32_t image_ = 0;
    VkHostImage terminal_;
    VkImageLayout terminalLayout_ = VK_IMAGE_LAYOUT_UNDEFINED;
    wb::TextureId terminalId_ = wb::TextureId::Invalid;
    bool sceneDrawn_ = false;
    std::uint64_t sceneReadyAt_ = 0;
    bool injectLost_ = false;
    std::uint64_t surfaceLosses_ = 0;
    std::uint64_t swapchainCreations_ = 0;
    int lostFrames_ = -1;  // frames skipped since the surface was lost; -1: not lost
};

std::string focusName(const wb::Window& w) {
    const wb::Widget* f = w.focusedWidget();
    if (!f) return "none";
    std::string name(f->typeName());
    if (!f->tag().empty()) name += "." + std::string(f->tag());
    return name;
}

VkExtent2D pixelSizeOf(SDL_Window* w) {
    int pw = 0, ph = 0;
    if (!SDL_GetWindowSizeInPixels(w, &pw, &ph)) return {};
    return {static_cast<std::uint32_t>(pw > 0 ? pw : 0), static_cast<std::uint32_t>(ph > 0 ? ph : 0)};
}

wb::Size sizeOf(VkExtent2D e) { return {static_cast<float>(e.width), static_cast<float>(e.height)}; }

int run(const Options& o) {
    // 1. SDL, the loader, the window and the device whose queue presents to its surface.
    SdlSession sdl;
    if (!SDL_Vulkan_LoadLibrary(nullptr)) throw Unavailable(std::string("no Vulkan loader: ") + SDL_GetError());
    sdl.loader = true;
    const auto gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(SDL_Vulkan_GetVkGetInstanceProcAddr());
    if (!gipa) throw Unavailable(std::string("no vkGetInstanceProcAddr: ") + SDL_GetError());
    Uint32 extensionCount = 0;
    const char* const* extensions = SDL_Vulkan_GetInstanceExtensions(&extensionCount);
    if (!extensions) throw Unavailable(std::string("no surface instance extensions: ") + SDL_GetError());
    sdl.window = SDL_CreateWindow("WidgetBox game UI (Vulkan)", kWindowW, kWindowH,
                                  SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!sdl.window) throw std::runtime_error(std::string("SDL_CreateWindow: ") + SDL_GetError());

    wb::vulkan::DeviceCreateInfo di;
    di.getInstanceProcAddr = gipa;
    for (Uint32 i = 0; i < extensionCount; ++i) di.instanceExtensions.emplace_back(extensions[i]);
    di.validation = true;  // where the layer is installed; every message fails an --exit run
    di.onMessage = [](wb::vulkan::MessageSeverity, std::string_view text) {
        SDL_Log("game-ui validation: %.*s", static_cast<int>(text.size()), text.data());
    };
    SDL_Window* sdlWindow = sdl.window;
    di.createSurface = [sdlWindow](VkInstance instance) {
        VkSurfaceKHR s = VK_NULL_HANDLE;
        if (!SDL_Vulkan_CreateSurface(sdlWindow, instance, nullptr, &s)) return VkSurfaceKHR{VK_NULL_HANDLE};
        return s;
    };
    std::string error;
    const std::unique_ptr<wb::vulkan::Device> device = wb::vulkan::Device::create(di, &error);
    if (!device) throw Unavailable("no Vulkan device for the window's surface: " + error);
    if (device->surface() == VK_NULL_HANDLE) throw Unavailable(std::string("no surface: ") + SDL_GetError());

    // 2. The lifecycle watch (removed before the device goes).
    Lifecycle life;
    life.device = device.get();
    life.owner = SDL_GetCurrentThreadID();
    struct Watch {
        Lifecycle& life;
        bool on;
        ~Watch() {
            if (on) SDL_RemoveEventWatch(&lifecycleWatch, &life);
        }
    } watch{life, SDL_AddEventWatch(&lifecycleWatch, &life)};

    // 3. The host's objects and the scene. Declared after the device, so destroyed before it.
    VulkanHost host(*device);
    host.init();
    const GameWorld meshWorld;
    const SceneMesh mesh = buildSceneMesh(meshWorld);
    host.scene = SceneRendererVk::create(*device, kImageFormat, mesh, kFramesInFlight);
    if (!host.scene) throw std::runtime_error("the scene renderer could not be created");

    // 4. The renderer on the host's device, with the host's targets: the terminal image (TargetId
    //    0, renderToImage) and the swapchain's format (TargetId 1; another per new format).
    wb::vulkan::RendererCreateInfo ri = device->rendererInfo(kFramesInFlight);
    ri.dynamicRendering = host.dynamicRendering();
    ri.targets = host.initialTargets();
    const std::unique_ptr<wb::vulkan::Renderer> renderer = wb::vulkan::Renderer::create(ri, &error);
    if (!renderer) throw std::runtime_error("Renderer::create: " + error);
    // The renderer's destructor never waits for the GPU: this waits first, on every way out.
    struct WaitIdle {
        wb::vulkan::Device& device;
        ~WaitIdle() { device.waitIdle(); }
    } waitIdle{*device};
    SDL_Log("game-ui vulkan device=%.*s dynamic-rendering=%d validation=%d",
            static_cast<int>(device->deviceName().size()), device->deviceName().data(),
            host.dynamicRendering() ? 1 : 0, device->validationActive() ? 1 : 0);

    // 5. The Context, its platform and the game. Destroyed first (reverse order).
    wb::sdl3::Platform platform;
    platform.setManageLifecycle(false);  // the host applies the lifecycle itself (below)
    wb::Context ctx;
    wb::Window& main = ctx.createWindow({.title = "WidgetBox game UI", .size{kWindowW, kWindowH}});
    platform.attachWindow(main, sdl.window);
    ctx.setPlatform(&platform);
    ctx.setRenderer(renderer.get());
    ctx.setWakeHook(platform.wakeHook());
#if WB_SDL3_HAS_TEXT
    wb::text::install(ctx);
#endif
    platform.syncWindows(ctx);
#if WB_SDL3_HAS_NATIVE
    // After the Context (destroyed before it) and destroyed before the SDL window (SdlSession);
    // ~NativeLink detaches the window first.
    wb::native::Platform native(ctx);
    native.setWake(platform.wakeHook());
    wb::sdl3::NativeLink nativeLink(ctx, platform, native);
    nativeLink.attach(main);
    native.refresh();
    nativeLink.poll();
#endif

    GameWorld world;
    std::string themeText;
    GameUiOptions uiOptions{.tour = o.tour};
    setTheme(uiOptions, themeText);
    GameUi ui(ctx, main, world, uiOptions);

    bool running = true;
    platform.setCloseRequestHandler([&running](wb::WindowId) { running = false; });

    // The GPU counters of the last frame, for the tour's lines and the pause check.
    wb::vulkan::Renderer::Stats statsBefore = renderer->stats(), lastFrame{};
    const auto rayAt = [&](wb::Vec2 p, wb::Size viewport, bool down, bool up) {
        return routeTerminalRay(ui, world, p, viewport, main.layoutSize(), down, up);
    };

    // The lifecycle as the loop applied it.
    bool suspended = false;
    std::uint64_t suspends = 0, resumes = 0;
    std::string lastResumed;  // "screen=<s> focus=<w>" of the last resume
    Uint64 last = SDL_GetTicksNS();
    const auto suspendNow = [&] {
        host.surfaceLost();
        ctx.suspend();
        suspended = true;
        ++suspends;
        SDL_Log("game-ui suspended screen=%s", screenName(ui.top()));
    };
    const auto resumeNow = [&] {
        host.surfaceBack();
        ctx.resume();
        suspended = false;
        ++resumes;
        last = SDL_GetTicksNS();  // GameUi clamps dt too (GameWorld::kMaxDt)
        lastResumed = std::string("screen=") + screenName(ui.top()) + " focus=" + focusName(main);
        SDL_Log("game-ui resumed %s", lastResumed.c_str());
    };
    // The tour's lifecycle check: what it expects the resume to log, the counts before, and the
    // renderer's texture images (a resume re-creates none).
    std::string expectResumed;
    std::uint64_t suspendsBefore = 0, resumesBefore = 0, imagesBefore = 0, lossesBefore = 0;
    // The round trip's background and foreground, pushed once the injected surface loss happened.
    bool pushLifecyclePair = false;
    bool injectedLoss = false;  // the round trip is the tour's own (the desktop), not the device's
    const auto pushPair = [] {
        SDL_Event ev{};
        ev.type = SDL_EVENT_DID_ENTER_BACKGROUND;
        SDL_PushEvent(&ev);
        ev.type = SDL_EVENT_WILL_ENTER_FOREGROUND;
        SDL_PushEvent(&ev);
    };

    DrawnFrames drawn;
    std::optional<Tour> tour;
    if (o.tour) {
        tour.emplace(TourHost{
            .ctx = ctx,
            .main = main,
            .ui = ui,
            .world = world,
            .renderer = "vulkan",
            .rayPointer =
                [&](wb::Vec2 p, bool down, bool up) {
                    if (rayAt(p, main.layoutSize(), down, up)) return;
                    const auto a = down ? wb::PointerAction::Down : up ? wb::PointerAction::Up : wb::PointerAction::Move;
                    ctx.queueEvent(main.id(), wb::PointerEvent{a, wb::PointerType::Mouse, p, 0, 0});
                },
            .windowPixels = [sdlWindow] { return sizeOf(pixelSizeOf(sdlWindow)); },
            .sceneImage = [&host] { return sizeOf(host.scene->extent()); },
            .sceneRecreations = [&host] { return host.scene->recreations(); },
            .lifecycleBegin =
                [&](bool inject) {
                    expectResumed = std::string("screen=") + screenName(ui.top()) + " focus=" + focusName(main);
                    suspendsBefore = suspends;
                    resumesBefore = resumes;
                    imagesBefore = renderer->stats().imagesCreated;
                    lossesBefore = host.surfaceLosses();
                    injectedLoss = inject;
                    if (!inject) return;  // Android: the device's HOME and return
                    // Android's HOME as the host meets it: the surface dies first (the next
                    // acquire reports VK_ERROR_SURFACE_LOST_KHR), then the background and the
                    // foreground arrive through SDL's queue, so the host's own watch sees the pair
                    // (both before the loop applies them).
                    host.injectSurfaceLost();
                    pushLifecyclePair = true;
                },
            .lifecycleCheck =
                [&]() -> std::string {
                    if (suspends != suspendsBefore + 1 || resumes != resumesBefore + 1)
                        return "suspended " + std::to_string(suspends - suspendsBefore) + " and resumed " +
                               std::to_string(resumes - resumesBefore) + " times (want 1 and 1)";
                    if (suspended || ctx.suspended()) return "still suspended";
                    if (life.paused) return "the host is still paused";
                    // A real HOME may or may not race a present into VK_ERROR_SURFACE_LOST_KHR.
                    if (injectedLoss && (pushLifecyclePair || host.surfaceLosses() != lossesBefore + 1))
                        return "the injected surface loss did not happen once";
                    if (lastResumed != expectResumed)
                        return "resumed '" + lastResumed + "', want '" + expectResumed + "'";
                    if (const std::uint64_t made = renderer->stats().imagesCreated - imagesBefore; made != 0)
                        return "the resume re-created " + std::to_string(made) + " WidgetBox textures";
                    return "";
                },
            .resumes = [&resumes] { return resumes; },
            .onStep =
                [&](const char* step) -> std::string {
                    SDL_Log("game-ui gpu step=%s layer-passes=%llu blur-passes=%llu backdrop-captures=%llu "
                            "layer-textures-live=%llu (last frame)",
                            step, static_cast<unsigned long long>(lastFrame.layerPasses),
                            static_cast<unsigned long long>(lastFrame.blurPasses),
                            static_cast<unsigned long long>(lastFrame.backdropCaptures),
                            static_cast<unsigned long long>(renderer->stats().layerTexturesLive));
                    if (std::string_view(step) == "pause" && lastFrame.backdropCaptures == 0)
                        return "the pause menu's backdrop captured nothing on the GPU";
                    return drawn.endStep(step, host.swapchainCreations(), "swapchain-creations");
                },
        });
    }

    SceneFrame sceneFrame;
    wb::vulkan::Frame frame;  // the last one taken, drawn again while render() gives no new one
    bool allRecorded = true;
    bool recreated = false;  // Android: an activity re-creation, until a frame is drawn after it
    for (std::uint64_t n = 0; running && !ui.finished();) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT) running = false;
            if (e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) host.resized();
#if WB_SDL3_HAS_NATIVE
            nativeLink.processEvent(e);  // the native settings, re-read on focus (the foreground: the link)
#endif
            // The host's ray input on the in-world terminal, per pointer (mouse or finger).
            if (routeTerminalEvent(ui, world, e, sdlWindow, main.layoutSize())) continue;
            platform.processEvent(ctx, e);
        }
#if WB_SDL3_HAS_NATIVE
        // Before the suspended check below: Android asks a host in the background to wait for an
        // activity re-creation too. After one, no frame in this iteration (NativeLink::Polled).
        const wb::sdl3::NativeLink::Polled polled = nativeLink.poll();
        if (polled.lifecycleMissed) {
            // SDL gave this re-creation no background or foreground (a resume reached SDL first):
            // the same swapchain and surface teardown and rebuild as for a pair the watch saw.
            SDL_Log("game-ui re-creation without lifecycle events: applying background and foreground");
            ++life.backgrounds;
            ++life.foregrounds;
        }
        if (polled.reattached) {
            SDL_Log("game-ui activity re-created");
            recreated = true;
            continue;
        }
#endif
        // The lifecycle the watch recorded, in order: a background then a foreground seen in one
        // drain suspends, then resumes. The newest event decides where the loop ends up.
        const int backgrounds = life.backgrounds.exchange(0);
        const int foregrounds = life.foregrounds.exchange(0);
        if (backgrounds > 0 || foregrounds > 0) {
            if (backgrounds > 0 && !suspended) suspendNow();
            if (foregrounds > 0 && suspended) resumeNow();
            if (life.inBackground) {
                if (!suspended) suspendNow();
            } else {
                life.paused = false;  // the watch paused it; the foreground always resumes rendering
            }
        }
        if (suspended || life.paused) {
            SDL_WaitEventTimeout(nullptr, 100);
            continue;
        }
        if (o.frames && n >= o.frames) break;
        if (tour) {
            tour->frame();
            if (tour->done() && (o.exitAfter || tour->failed())) break;
        }

        platform.syncWindows(ctx);
        const Uint64 now = SDL_GetTicksNS();
        // Smoke runs (--exit) step a fixed 1/60 s, so they are the same on every machine.
        const float dt = o.exitAfter ? kFixedDt : static_cast<float>(static_cast<double>(now - last) / 1e9);
        last = now;
        ui.update(dt);
        ctx.update(dt);
        ctx.render();
        if (wb::vulkan::Frame next = renderer->takeFrame(); !next.empty()) frame = std::move(next);

        // The terminal's image, made outside any command buffer when the HUD first needs it.
        HudScreen* hud = ui.hud();
        bool terminalFresh = false;  // made this frame: the quad waits for the next one
        if (hud) {
            const wb::Size tp = hud->terminal().pixelSize();
            terminalFresh = host.ensureTerminal(*renderer, ctx,
                                                {static_cast<std::uint32_t>(tp.w), static_cast<std::uint32_t>(tp.h)});
            if (terminalFresh) hud->terminal().invalidateRender();
        }
        if (frame.empty() || !host.begin(*renderer, pixelSizeOf(sdlWindow))) {
            drawn.frame(false);
            if (pushLifecyclePair && host.surfaceLosses() > lossesBefore) {
                pushLifecyclePair = false;
                pushPair();
            }
            SDL_WaitEventTimeout(nullptr, 16);  // nothing shown (minimised, no surface): do not spin
            continue;
        }
        sceneFrame.build(world, mesh, sizeOf(host.scene->extent()));

        // prepare, with frame N-1's scene under the main window's backdrops.
        const wb::vulkan::SceneImage scenes[1]{{main.id(), host.scene->sceneView(), host.scene->extent()}};
        wb::vulkan::PrepareInfo prep;
        if (host.sceneReady()) prep.scenes = scenes;
        allRecorded = renderer->prepare(frame, host.cmd(), host.slot(), prep) && allRecorded;
        // The terminal, when its content changed.
        bool terminalPass = false;
        if (hud && host.terminalView() && hud->terminal().needsRender()) {
            terminalPass = host.renderTerminal(*renderer, frame, hud->terminal().window().id());
            allRecorded = terminalPass && allRecorded;
        }
        // The scene; the quad samples the terminal once an image made before this frame holds it.
        const bool sampleTerminal = hud && host.terminalRendered() && !terminalFresh;
        host.scene->record(host.cmd(), host.slot(), sceneFrame, sampleTerminal ? host.terminalView() : VK_NULL_HANDLE);
        allRecorded = host.finish(*renderer, frame, main.id()) && allRecorded;
        if (terminalPass) hud->terminal().markRendered();

        const wb::vulkan::Renderer::Stats& now2 = renderer->stats();
        lastFrame.layerPasses = now2.layerPasses - statsBefore.layerPasses;
        lastFrame.blurPasses = now2.blurPasses - statsBefore.blurPasses;
        lastFrame.backdropCaptures = now2.backdropCaptures - statsBefore.backdropCaptures;
        statsBefore = now2;
        drawn.frame(true);
        if (std::exchange(recreated, false)) SDL_Log("game-ui frame-after-recreation");
        ++n;
    }
    device->waitIdle();
    frame = wb::vulkan::Frame{};

    if (tour && tour->failed()) return 1;
    if (tour && o.exitAfter && !tour->done()) {
        SDL_Log("game-ui-check-failed tour the frame limit came before the tour's end");
        return 1;
    }
    if (o.exitAfter) {
        if (const std::uint64_t m = device->messageCount(wb::vulkan::MessageSeverity::Warning); m != 0) {
            SDL_Log("game-ui-check-failed vulkan %llu validation messages", static_cast<unsigned long long>(m));
            return 1;
        }
        if (!allRecorded) {
            SDL_Log("game-ui-check-failed vulkan a prepare, renderToImage or draw recorded nothing");
            return 1;
        }
    }
    platform.setCloseRequestHandler(nullptr);
    return ui.exitCode();
}

}  // namespace

int runVulkan(const Options& o) {
    try {
        return run(o);
    } catch (const Unavailable& e) {
        SDL_Log("game-ui no-vulkan (%s)", e.what());
        const char* require = SDL_getenv("WB_REQUIRE_GPU");
        return (require && *require) ? 1 : 77;
    }
}

}  // namespace game::host

#if defined(__GNUC__)
// LeakSanitizer builds: third-party leaks of SDL video init and the Vulkan driver, as in
// tests/mobile/vulkan_smoke_app.cpp (examples/CMakeLists.txt also applies the suppression file).
extern "C" __attribute__((used)) const char* __lsan_default_suppressions() {
    return "leak:libdbus-1.so\nleak:pthread_once\n";
}
#endif
