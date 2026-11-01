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

#include "dispatch.hpp"
#include "widgetbox/draw.hpp"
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
    // A 2D, 1-sample, optimal-tiling image in dedicated device-local memory, in UNDEFINED layout.
    // TRANSFER_SRC is always added to `usage`, so readback works.
    VkImage makeImage(VkFormat format, VkExtent2D extent, VkImageUsageFlags usage);
    VkImageView viewOf(VkImage image, VkFormat format);
    // The image's texels, tightly packed rows. The image goes back to `current` afterwards (or
    // stays TRANSFER_SRC_OPTIMAL when `current` is UNDEFINED).
    std::vector<std::uint8_t> readback(VkImage image, VkFormat format, VkExtent2D extent, VkImageLayout current);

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

// Runs the rest of the test case once per Mode, each in its own doctest SUBCASE, with `mode` set.
#define WB_VK_EACH_MODE(mode)                                                           \
    ::wb::vulkan::test::Mode mode = ::wb::vulkan::test::Mode::RenderPass;               \
    SUBCASE("render pass") { mode = ::wb::vulkan::test::Mode::RenderPass; }             \
    SUBCASE("dynamic rendering") { mode = ::wb::vulkan::test::Mode::Dynamic; }

}  // namespace wb::vulkan::test
