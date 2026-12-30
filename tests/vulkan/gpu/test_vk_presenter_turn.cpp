// The Presenter on a turned display (PresenterCreateInfo::preRotate). No headless surface is ever
// turned, so the surface's capabilities are injected: the swapchain gets the size it would have and
// the picture is drawn as it would be, but it is created with IDENTITY. As test_vk_presenter.cpp
// these cases need headless surfaces.

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "renderer_detail.hpp"
#include "vk_support.hpp"
#include "widgetbox/draw.hpp"

namespace vt = wb::vulkan::test;
using wb::WindowId;
using wb::vulkan::Frame;
using wb::vulkan::Presenter;
using wb::vulkan::PresenterCreateInfo;
using wb::vulkan::Renderer;
using wb::vulkan::detail::PresenterAccess;
using wb::vulkan::detail::uprightExtent;
using Status = wb::vulkan::Presenter::Status;

namespace doctest {
template <>
struct StringMaker<Status> {
    static String convert(Status s) {
        switch (s) {
            case Status::Presented: return "Presented";
            case Status::Skipped: return "Skipped";
            case Status::OutOfDate: return "OutOfDate";
            case Status::DeviceLost: return "DeviceLost";
            case Status::SurfaceLost: return "SurfaceLost";
            case Status::Failed: return "Failed";
        }
        return "?";
    }
};
}  // namespace doctest

namespace {

using Pixels = std::vector<std::uint8_t>;

constexpr VkExtent2D kSize{200, 120};      // the windows' upright size
constexpr VkExtent2D kExchanged{120, 200};
constexpr WindowId kFirst{1};
constexpr WindowId kSecond{2};
constexpr VkSurfaceTransformFlagBitsKHR kIdentity = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
constexpr VkSurfaceTransformFlagBitsKHR k90 = VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR;
constexpr VkSurfaceTransformFlagBitsKHR k180 = VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR;
constexpr VkSurfaceTransformFlagBitsKHR k270 = VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR;

bool same(VkExtent2D a, VkExtent2D b) { return a.width == b.width && a.height == b.height; }

// What the window's surface reports.
struct Display {
    VkExtent2D size = kSize;
    VkSurfaceTransformFlagBitsKHR transform = kIdentity;
    VkSurfaceTransformFlagsKHR supported = kIdentity | k90 | k180 | k270;
};

// A host-visible buffer a frame's image is copied to.
struct ImageCopy {
    vt::VkFixture& vk;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    static constexpr VkDeviceSize kBytes = VkDeviceSize{kSize.width} * kSize.height * 4;

    explicit ImageCopy(vt::VkFixture& fixture) : vk(fixture) {
        const VkDevice d = vk.dev.device();
        VkBufferCreateInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bi.size = kBytes;
        bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        REQUIRE(vk.fns.device.vkCreateBuffer(d, &bi, nullptr, &buffer) == VK_SUCCESS);
        VkMemoryRequirements needs{};
        vk.fns.device.vkGetBufferMemoryRequirements(d, buffer, &needs);
        VkMemoryAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        ai.allocationSize = needs.size;
        ai.memoryTypeIndex = vk.memoryType(
            needs.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        REQUIRE(vk.fns.device.vkAllocateMemory(d, &ai, nullptr, &memory) == VK_SUCCESS);
        REQUIRE(vk.fns.device.vkBindBufferMemory(d, buffer, memory, 0) == VK_SUCCESS);
    }
    ~ImageCopy() {
        vk.fns.device.vkDestroyBuffer(vk.dev.device(), buffer, nullptr);
        vk.fns.device.vkFreeMemory(vk.dev.device(), memory, nullptr);
    }
    ImageCopy(const ImageCopy&) = delete;
    ImageCopy& operator=(const ImageCopy&) = delete;

    // Records the copy of a swapchain image of `extent`, ready to be presented before and after.
    void record(VkCommandBuffer cmd, VkImage image, VkExtent2D extent) const {
        VkImageMemoryBarrier barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = image;
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vk.fns.device.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                                           0, nullptr, 0, nullptr, 1, &barrier);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {extent.width, extent.height, 1};
        vk.fns.device.vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &copy);
        barrier.srcAccessMask = 0;
        barrier.dstAccessMask = 0;
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        VkBufferMemoryBarrier toHost{};
        toHost.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
        toHost.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        toHost.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        toHost.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toHost.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toHost.buffer = buffer;
        toHost.size = VK_WHOLE_SIZE;
        vk.fns.device.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                           VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0,
                                           nullptr, 1, &toHost, 1, &barrier);
    }
    // What the last copy holds, once its frame is done.
    Pixels read() const {
        void* mapped = nullptr;
        REQUIRE(vk.fns.device.vkMapMemory(vk.dev.device(), memory, 0, VK_WHOLE_SIZE, 0, &mapped) == VK_SUCCESS);
        Pixels out(static_cast<std::size_t>(kBytes));
        std::memcpy(out.data(), mapped, out.size());
        vk.fns.device.vkUnmapMemory(vk.dev.device(), memory);
        return out;
    }
};

// A picture that differs from itself in every orientation; no edge lies on a pixel's centre.
wb::DrawList picture(wb::Color back) {
    wb::DrawList dl;
    wb::Painter p(dl, 1, {0, 0, static_cast<float>(kSize.width), static_cast<float>(kSize.height)});
    p.fillRect({0, 0, 200, 120}, back);
    p.fillGradient({10.25f, 8.25f, 90, 40}, {255, 0, 0, 255}, {0, 0, 255, 255}, {0, 255, 0, 255}, {255, 255, 0, 128});
    p.fillRoundedRect({130.25f, 10.25f, 50, 30}, 9, {230, 120, 20, 255});
    p.strokeRoundedRect({12.25f, 70.25f, 60, 36}, 8, 3, {20, 200, 240, 255});
    p.pushClip({110.5f, 60.25f, 40.25f, 45.5f});
    p.fillRect({0, 0, 400, 400}, {250, 250, 50, 255});
    p.popClip();
    return dl;
}

// Two windows of kSize on headless surfaces that report `display1` and `display2`, each frame's
// images copied for the test. Nothing is built when the surfaces are skipped (run() is false then).
struct TurnedWindows {
    vt::ValidationScope validation;
    vt::HeadlessSurface surface1, surface2;
    std::optional<vt::VkFixture> vk;
    std::unique_ptr<Renderer> renderer;
    std::optional<ImageCopy> copy1, copy2;
    Display display1, display2;
    wb::DrawList list1 = picture({30, 40, 60, 255}), list2 = picture({90, 20, 50, 255});
    std::unique_ptr<Presenter> presenter;

    // `requested` is the size the host gives for the first window.
    explicit TurnedWindows(bool dynamicRendering = true, bool preRotate = true, VkExtent2D requested = kSize) {
        if (!surface1.skipped.empty()) return;
        vk.emplace();
        copy1.emplace(*vk);
        copy2.emplace(*vk);
        std::string error;
        wb::vulkan::RendererCreateInfo ri = vk->dev.rendererInfo(2);
        ri.dynamicRendering = ri.dynamicRendering && dynamicRendering;
        renderer = Renderer::create(ri, &error);
        REQUIRE_MESSAGE(renderer != nullptr, error);
        PresenterCreateInfo pi;
        pi.surface = surface1.surface;
        pi.window = kFirst;
        pi.extent = requested;
        pi.preRotate = preRotate;
        presenter = Presenter::create(vk->dev, *renderer, pi, &error);
        REQUIRE_MESSAGE(presenter != nullptr, error);
        REQUIRE_MESSAGE(presenter->addWindow({surface2.surface, kSecond, kSize}, &error), error);
        inject(kFirst, display1, *copy1);
        inject(kSecond, display2, *copy2);
    }
    TurnedWindows(const TurnedWindows&) = delete;
    TurnedWindows& operator=(const TurnedWindows&) = delete;

    bool run() const { return surface1.run(); }

    void inject(WindowId window, const Display& display, const ImageCopy& copy) {
        PresenterAccess::setCapabilities(
            *presenter,
            [&display](VkSurfaceCapabilitiesKHR& caps) {
                caps.currentExtent = display.size;
                caps.currentTransform = display.transform;
                caps.supportedTransforms = display.supported;
            },
            window);
        PresenterAccess::onDrawn(
            *presenter,
            [this, window, &copy](VkCommandBuffer cmd, VkImage image) {
                copy.record(cmd, image, presenter->extent(window));
            },
            window);
    }

    // One frame that shows both windows.
    void present() {
        const wb::Size size{static_cast<float>(kSize.width), static_cast<float>(kSize.height)};
        const std::array<wb::FrameOutput, 2> outputs{{{kFirst, size, 1, &list1}, {kSecond, size, 1, &list2}}};
        renderer->render(outputs);
        Frame f = renderer->takeFrame();
        CHECK(presenter->present(f) == Status::Presented);
        CHECK(presenter->status(kFirst) == Status::Presented);
        CHECK(presenter->status(kSecond) == Status::Presented);
    }

    // The first window's display changes, and its next present says so as a device does.
    void turn(Display to) {
        display1 = to;
        PresenterAccess::injectSuboptimal(*presenter, 1);
        present();
    }

    std::uint64_t swapchains() const { return presenter->stats().swapchainsCreated; }
};

// The upright picture in an image drawn for `t`.
Pixels turnedBack(const Pixels& image, VkSurfaceTransformFlagBitsKHR t) {
    const std::uint32_t stride = uprightExtent(kSize, t).width;
    Pixels out(image.size());
    for (std::uint32_t y = 0; y < kSize.height; ++y)
        for (std::uint32_t x = 0; x < kSize.width; ++x) {
            const VkRect2D upright{{static_cast<std::int32_t>(x), static_cast<std::int32_t>(y)}, {1, 1}};
            const VkOffset2D at = wb::vulkan::detail::turnedRect(upright, kSize, t).offset;
            const auto from = static_cast<std::size_t>(at.y) * stride + static_cast<std::size_t>(at.x);
            std::memcpy(&out[(std::size_t{y} * kSize.width + x) * 4], &image[from * 4], 4);
        }
    return out;
}

}  // namespace

// The rest of the case runs once with dynamic rendering (when the device has it) and once with
// the presenter's own render pass.
#define WB_VK_EACH_PASS(dynamic)                       \
    bool dynamic = false;                              \
    SUBCASE("render pass") { dynamic = false; }        \
    SUBCASE("dynamic rendering") { dynamic = true; }

TEST_CASE("a turned swapchain") {
    WB_VK_EACH_PASS(dynamic)
    TurnedWindows f(dynamic);
    if (!f.run()) return;
    if (dynamic && !f.vk->dev.dynamicRendering()) return;  // the render-pass subcase covers this device
    f.present();
    f.presenter->waitIdle();
    const Pixels upright1 = f.copy1->read(), upright2 = f.copy2->read();
    CHECK(vt::nonZeroTexels(upright1) == std::size_t{kSize.width} * kSize.height);
    CHECK(vt::maxDiff(upright1, upright2, kSize.width).diff > 1);  // the windows can be told apart

    VkSurfaceTransformFlagBitsKHR before = kIdentity;
    for (const VkSurfaceTransformFlagBitsKHR t : {k90, k180, k270}) {
        CAPTURE(static_cast<int>(t));
        // The frame in which the display turns still has the swapchain, and the picture, from before.
        f.turn({kSize, t});
        f.presenter->waitIdle();
        CHECK(same(f.presenter->extent(), uprightExtent(kSize, before)));
        const vt::PixelDiff turning = vt::maxDiff(upright1, turnedBack(f.copy1->read(), before), kSize.width);
        CHECK_MESSAGE(turning.diff <= 1, "while it turns: " << vt::str(turning));
        before = t;

        f.present();
        f.presenter->waitIdle();
        CHECK(same(f.presenter->extent(), uprightExtent(kSize, t)));
        // The hook makes the swapchain with IDENTITY; a real one is created with these.
        const wb::vulkan::detail::SwapchainRequest request = PresenterAccess::requested(*f.presenter);
        CHECK(same(request.imageExtent, uprightExtent(kSize, t)));
        CHECK(static_cast<int>(request.preTransform) == static_cast<int>(t));
        const wb::vulkan::detail::SwapchainShape shape = PresenterAccess::shape(*f.presenter);
        CHECK(same(shape.upright, kSize));
        CHECK(static_cast<int>(shape.transform) == static_cast<int>(t));
        const vt::PixelDiff d = vt::maxDiff(upright1, turnedBack(f.copy1->read(), t), kSize.width);
        CHECK_MESSAGE(d.diff <= 1, "upright vs turned back: " << vt::str(d));
        // The other window's display did not turn.
        CHECK(same(f.presenter->extent(kSecond), kSize));
        const vt::PixelDiff other = vt::maxDiff(upright2, f.copy2->read(), kSize.width);
        CHECK_MESSAGE(other.diff == 0, "the other window: " << vt::str(other));
    }
}

TEST_CASE("a turned swapchain needs no resize from the host") {
    TurnedWindows f(true, true, kExchanged);  // the first window's size before the turn
    if (!f.run()) return;
    f.present();
    f.presenter->waitIdle();
    const Pixels upright = f.copy1->read();  // its surface has kSize by now
    for (const VkSurfaceTransformFlagBitsKHR t : {k90, k270}) {
        CAPTURE(static_cast<int>(t));
        f.turn({kExchanged, kIdentity});  // held upright, then on its side
        f.present();
        CHECK(same(f.presenter->extent(), kExchanged));
        f.turn({kSize, t});
        f.present();
        f.presenter->waitIdle();
        CHECK(same(f.presenter->extent(), kExchanged));
        CHECK(same(PresenterAccess::shape(*f.presenter).upright, kSize));
        const vt::PixelDiff d = vt::maxDiff(upright, turnedBack(f.copy1->read(), t), kSize.width);
        CHECK_MESSAGE(d.diff <= 1, "upright vs turned back: " << vt::str(d));
    }
}

TEST_CASE("a turned swapchain is left to the compositor without preRotate") {
    TurnedWindows f(true, false);
    if (!f.run()) return;
    f.present();
    f.presenter->waitIdle();
    const Pixels upright = f.copy1->read();
    const std::uint64_t swapchains = f.swapchains();
    for (const VkSurfaceTransformFlagBitsKHR t : {k90, k180, k270}) {
        CAPTURE(static_cast<int>(t));
        f.turn({kSize, t});
        f.present();
        f.presenter->waitIdle();
        CHECK(same(f.presenter->extent(), kSize));
        CHECK(static_cast<int>(PresenterAccess::shape(*f.presenter).transform) == static_cast<int>(kIdentity));
        CHECK(f.copy1->read() == upright);
        // Nor does a turn rebuild it where the surface no longer takes IDENTITY.
        f.turn({kSize, t, t});
        f.present();
        f.presenter->waitIdle();
        CHECK(f.copy1->read() == upright);
    }
    CHECK(f.swapchains() == swapchains);
}

TEST_CASE("a turned swapchain is rebuilt only when it must be") {
    TurnedWindows f;
    if (!f.run()) return;
    f.present();
    std::uint64_t swapchains = f.swapchains();
    const auto rebuilt = [&f, &swapchains] {
        const std::uint64_t before = swapchains;
        swapchains = f.swapchains();
        return swapchains - before;
    };
    const auto suboptimalFrames = [&f] {
        PresenterAccess::injectSuboptimal(*f.presenter, 60);
        for (int i = 0; i < 61; ++i) f.present();
    };
    suboptimalFrames();
    CHECK(rebuilt() == 0);
    f.turn({kSize, k180});  // the same size
    f.present();
    CHECK(rebuilt() == 1);
    f.turn({kSize, k90});
    f.present();
    CHECK(rebuilt() == 1);
    CHECK(same(f.presenter->extent(), kExchanged));
    suboptimalFrames();
    CHECK(rebuilt() == 0);
    f.turn({kSize, k270});  // from one side to the other: the same size
    f.present();
    CHECK(rebuilt() == 1);
    // A resize to the size it has, and a real one.
    f.presenter->resize(kSize);
    f.present();
    CHECK(rebuilt() == 0);
    f.display1.size = {180, 100};
    f.presenter->resize({180, 100});
    f.present();
    CHECK(rebuilt() == 1);
    CHECK(same(f.presenter->extent(), {100, 180}));
    f.presenter->waitIdle();
}
