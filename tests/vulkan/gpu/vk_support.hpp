#pragma once

#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <SDL3/SDL.h>

#include "dispatch.hpp"
#include "widgetbox/draw.hpp"
#include "widgetbox/sdl3.hpp"
#include "widgetbox/vulkan.hpp"

namespace wb::vulkan::test {

// Defined in vk_main.cpp. The loader comes from SDL (SDL_Vulkan_LoadLibrary) once per process,
// just before doctest runs the first test.
PFN_vkGetInstanceProcAddr getInstanceProcAddr();

// The process's validated Device (validation = true when VK_LAYER_KHRONOS_validation is
// installed), created before the first test and destroyed after the run. Its WARNING and ERROR
// messages are appended to a log that ValidationScope and VkFixture read.
Device& device();

// An unvalidated Device for allocation-counting cases (Decisions "Allocation tests"): the
// validation layer would allocate through the counter. Null (and the case fails) on error.
std::unique_ptr<Device> allocationDevice(std::vector<std::string> instanceExtensions = {});

// The validated device's WARNING and ERROR messages so far, and the text of those after `index`.
std::size_t validationMessageCount();
std::string validationMessagesSince(std::size_t index);

// Fails the case if the validated device logged a WARNING or ERROR while the scope was alive.
// resetBaseline() forgets what was logged so far (a case that provokes an error on purpose).
struct ValidationScope {
    std::size_t start = validationMessageCount();
    ValidationScope() = default;
    ValidationScope(const ValidationScope&) = delete;
    ValidationScope& operator=(const ValidationScope&) = delete;
    ~ValidationScope() {
        const std::string v = validationMessagesSince(start);
        CHECK_MESSAGE(v.empty(), "Vulkan validation:\n" << v);
    }
    void resetBaseline() { start = validationMessageCount(); }
};

// The instance and device function tables for `dev`, resolved through the process's loader.
struct Dispatch {
    detail::InstanceFns instance{};
    detail::DeviceFns device{};
};
bool loadDispatch(const Device& dev, Dispatch& out, std::string& error);

// Bytes per texel of the formats the tests read back (0 for any other).
std::uint32_t texelBytes(VkFormat format);

// A command pool on the device's queue family, images and views released with the fixture, and
// one-shot submission. Fails the case on any validation message logged while it is alive.
struct VkFixture {
    Device& dev;
    Dispatch fns{};
    VkCommandPool pool = VK_NULL_HANDLE;

    explicit VkFixture(Device& d = device());
    ~VkFixture();
    VkFixture(const VkFixture&) = delete;
    VkFixture& operator=(const VkFixture&) = delete;

    // A primary command buffer, begun for one submission.
    VkCommandBuffer begin();
    // Ends, submits and waits for `cmd`, then frees it.
    void submitAndWait(VkCommandBuffer cmd);
    // A 2D, optimal-tiling image in dedicated device-local memory, in UNDEFINED layout.
    // TRANSFER_SRC is always added to `usage`, so readback works (of a 1-sample image).
    VkImage makeImage(VkFormat format, VkExtent2D extent, VkImageUsageFlags usage,
                      VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT);
    VkImageView viewOf(VkImage image, VkFormat format, VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT);
    // The image's texels, tightly packed rows. The image goes back to `current` afterwards (or
    // stays TRANSFER_SRC_OPTIMAL when `current` is UNDEFINED).
    std::vector<std::uint8_t> readback(VkImage image, VkFormat format, VkExtent2D extent, VkImageLayout current,
                                       VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT);
    // The depth aspect of a D32_SFLOAT image, one float per texel; `current` as for readback.
    std::vector<float> readbackDepth(VkImage image, VkExtent2D extent, VkImageLayout current);

    // A memory type index with `required` among `typeBits`, or UINT32_MAX.
    std::uint32_t memoryType(std::uint32_t typeBits, VkMemoryPropertyFlags required) const;

   private:
    std::size_t validationStart_ = validationMessageCount();
    std::vector<VkImage> images_;
    std::vector<VkDeviceMemory> memories_;
    std::vector<VkImageView> views_;
};

// How the host's pass is begun: a VkRenderPass the target was declared with, or dynamic
// rendering (a null-renderPass target).
enum class Mode { RenderPass, Dynamic };

using Px = std::array<int, 4>;

inline bool pxNear(const Px& a, const Px& b, int tolerance) {
    for (std::size_t i = 0; i < 4; ++i)
        if (a[i] < b[i] - tolerance || a[i] > b[i] + tolerance) return false;
    return true;
}

// The largest per-channel difference between two images of 4-byte texels and the first pixel
// where it occurs (x, y and both texels).
struct PixelDiff {
    int diff = 0;
    int x = 0, y = 0;
    Px a{}, b{};
};
PixelDiff maxDiff(const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b, std::uint32_t width);
// "{r, g, b, a}".
std::string str(const Px& p);
// "max diff <d> at (x, y): <a> vs <b>".
std::string str(const PixelDiff& d);
// The counters of a wb::vulkan::Renderer::Stats, one "name value" per line.
std::string str(const Renderer::Stats& s);
// Texels of a 4-byte image that are not all zero.
std::size_t nonZeroTexels(const std::vector<std::uint8_t>& img);

// Writes a failed comparison under the build tree's tests/tmp: `a` and `b` (4-byte texels,
// `extent`, BGRA byte order when `bgra`) as RGBA PAM images and `info` as text, in files named
// after `tag` and a per-process number. Returns "wrote <paths>" for the failure message.
std::string dumpFailure(std::string_view tag, const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b,
                        VkExtent2D extent, bool bgra, const std::string& info);

// A host colour attachment: a 1-sample image with COLOR_ATTACHMENT usage and its view, released
// with the fixture.
struct HostTarget {
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkExtent2D extent{};
};

// A command buffer submitted with its own fence, not waited yet.
struct Submitted {
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
};

// A VkFixture with a wb::vulkan::Renderer and the host side of a frame: targets, passes,
// submission and readback.
struct RenderFixture : VkFixture {
    std::unique_ptr<Renderer> renderer;

    // The renderer is created from dev.rendererInfo(2), adjusted by `tweak` when given.
    explicit RenderFixture(Device& d = device(), const std::function<void(RendererCreateInfo&)>& tweak = {});
    ~RenderFixture();

    // Replaces the renderer (and forgets the targets added to the old one).
    void makeRenderer(const std::function<void(RendererCreateInfo&)>& tweak = {});
    // Dynamic needs a device with dynamic rendering.
    bool supports(Mode mode) const;
    // A single-attachment render pass for `format` (clear, store, UNDEFINED to
    // COLOR_ATTACHMENT_OPTIMAL), made once per format.
    VkRenderPass renderPass(VkFormat format);
    // The renderer's target for (format, mode): declared with renderPass(format), or with a null
    // render pass for Dynamic. Added on first use.
    TargetId target(VkFormat format, Mode mode);
    HostTarget makeTarget(VkFormat format = VK_FORMAT_R8G8B8A8_UNORM, VkExtent2D extent = {64, 64});
    // Begins the host's pass on `t`, cleared to `clear`: renderPass(t.format) with a framebuffer
    // (made once per target), or dynamic rendering after a barrier from UNDEFINED.
    void beginPass(VkCommandBuffer cmd, const HostTarget& t, Mode mode, VkClearColorValue clear = {{0, 0, 0, 1}});
    void endPass(VkCommandBuffer cmd, Mode mode);
    // Ends and submits `cmd` with a new fence.
    Submitted submit(VkCommandBuffer cmd);
    // Waits for the fence, then destroys it and frees the command buffer.
    void wait(Submitted& s);
    // The target's texels; it must be in COLOR_ATTACHMENT_OPTIMAL (as endPass leaves it).
    std::vector<std::uint8_t> read(const HostTarget& t);

    // Window 1 of a frame: render, takeFrame, prepare in slot 0, a host pass on a fresh target
    // cleared to `clear`, draw, submit and wait; then the target's texels.
    std::vector<std::uint8_t> renderList(const DrawList& dl, VkFormat format = VK_FORMAT_R8G8B8A8_UNORM,
                                         Mode mode = Mode::RenderPass, VkClearColorValue clear = {{0, 0, 0, 1}},
                                         VkExtent2D extent = {64, 64});

    // {r, g, b, a} at (x, y) of a 4-byte RGBA image read last (its width).
    Px px(const std::vector<std::uint8_t>& img, int x, int y) const {
        const std::size_t i = (static_cast<std::size_t>(y) * readWidth_ + static_cast<std::size_t>(x)) * 4;
        return {img[i], img[i + 1], img[i + 2], img[i + 3]};
    }

    static FrameOutput frame(const DrawList& dl, WindowId id = WindowId{1}, int w = 64, int h = 64) {
        return {id, {static_cast<float>(w), static_cast<float>(h)}, 1, &dl};
    }

   private:
    std::size_t readWidth_ = 64;
    std::map<VkFormat, VkRenderPass> renderPasses_;
    std::map<std::pair<VkFormat, Mode>, TargetId> targets_;
    std::map<VkImageView, VkFramebuffer> framebuffers_;
};

// The SDL3 reference of the parity cases (Decisions "Parity"): the process's SDL_GPU device with
// the "vulkan" driver (created on first use, released after the run; not in debug mode, it is the
// reference and not under test), or null with the reason in `error`. WB_PARITY_SDL_LOW_POWER=1
// asks SDL for its low-power device (a soak knob: on a hybrid laptop it puts the reference on the
// other GPU, so parityDevice() makes a second Device).
SDL_GPUDevice* sdlReferenceDevice(std::string* error = nullptr);
// SDL_PROP_GPU_DEVICE_NAME_STRING of that device ("" when unknown).
std::string sdlReferenceDeviceName();
// The wb::vulkan Device on the SDL reference's physical device: device() when the names match,
// otherwise a second validated Device made with preferredDeviceName = SDL's name (once per
// process, logging to the same validation log). Fails the case when no such device exists. When
// SDL cannot name its device (older than 3.4), device() if it is the only physical device, else
// the case fails.
Device& parityDevice();

// wb::sdl3::Renderer (borrowing) on the SDL reference device, with targets and readback. Fails
// the case on any SDL_LOG_CATEGORY_GPU warning logged while it is alive.
struct SdlReference {
    SDL_GPUDevice* device = nullptr;
    std::unique_ptr<sdl3::Renderer> renderer;

    SdlReference();
    ~SdlReference();
    SdlReference(const SdlReference&) = delete;
    SdlReference& operator=(const SdlReference&) = delete;

    // A colour-target texture released with the fixture.
    SDL_GPUTexture* makeTarget(SDL_GPUTextureFormat format, VkExtent2D extent);
    SDL_GPUCommandBuffer* acquire();
    void submitAndWait(SDL_GPUCommandBuffer* cmd);
    // The target's texels (4 bytes each, rows tightly packed).
    std::vector<std::uint8_t> download(SDL_GPUTexture* t, VkExtent2D extent);
    // Window 1 of `dl` into a fresh target cleared to `clear`, read back.
    std::vector<std::uint8_t> renderList(const DrawList& dl, SDL_GPUTextureFormat format, VkExtent2D extent,
                                         SDL_FColor clear);

   private:
    static void log(void* self, int category, SDL_LogPriority priority, const char* message);
    std::vector<SDL_GPUTexture*> targets_;
    SDL_LogOutputFunction prevLog_ = nullptr;
    void* prevLogData_ = nullptr;
    std::string warnings_;
};

// Runs the rest of the test case once per Mode, each in its own doctest SUBCASE, with `mode` set.
#define WB_VK_EACH_MODE(mode)                                                           \
    ::wb::vulkan::test::Mode mode = ::wb::vulkan::test::Mode::RenderPass;               \
    SUBCASE("render pass") { mode = ::wb::vulkan::test::Mode::RenderPass; }             \
    SUBCASE("dynamic rendering") { mode = ::wb::vulkan::test::Mode::Dynamic; }

}  // namespace wb::vulkan::test
