// wb::vulkan::Presenter on a headless surface (Decisions "Standalone presentation"): the
// swapchain, frames in flight, resize, out-of-date and suboptimal handling, the format choice and
// zero allocation per presented frame. The NVIDIA proprietary driver has no headless surfaces, so
// these cases run on RADV (VK_DRIVER_FILES=/usr/share/vulkan/icd.d/radeon_icd.json) or lavapipe.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "alloc_counter.hpp"
#include "renderer_detail.hpp"
#include "vk_support.hpp"
#include "widgetbox/widgetbox.hpp"

namespace vt = wb::vulkan::test;
using wb::vulkan::Frame;
using wb::vulkan::Presenter;
using wb::vulkan::PresenterCreateInfo;
using wb::vulkan::Renderer;
using wb::vulkan::detail::PresenterAccess;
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

constexpr VkExtent2D kExtent{320, 200};

// A Context window of widgets with a Counter that changes every frame, presented through a
// Renderer and a Presenter on a headless surface of `dev`. Nothing is built when the surface is
// skipped (run() is false then).
struct PresentFixture {
    vt::ValidationScope validation;
    wb::vulkan::Device& dev;
    vt::HeadlessSurface surface;
    std::unique_ptr<Renderer> renderer;
    wb::Context ctx;
    wb::Window* window = nullptr;
    wb::Counter* counter = nullptr;
    std::unique_ptr<Presenter> presenter;

    // `dynamicRendering` false makes the renderer (and so the presenter) use render passes.
    explicit PresentFixture(wb::vulkan::Device& d = vt::device(),
                            const std::function<void(PresenterCreateInfo&)>& tweak = {}, bool dynamicRendering = true)
        : dev(d), surface(d) {
        if (!surface.skipped.empty()) return;
        std::string error;
        wb::vulkan::RendererCreateInfo ri = dev.rendererInfo(2);
        ri.dynamicRendering = ri.dynamicRendering && dynamicRendering;
        renderer = Renderer::create(ri, &error);
        REQUIRE_MESSAGE(renderer != nullptr, error);
        ctx.setRenderer(renderer.get());
        window = &ctx.createWindow({.size{static_cast<float>(kExtent.width), static_cast<float>(kExtent.height)}});
        auto& panel = window->root().add<wb::Panel>();
        panel.add<wb::Button>("OK");
        panel.add<wb::Label>("Score");
        counter = &panel.add<wb::Counter>();
        counter->setReserveDigits(6).setSeconds(0);
        counter->setValueImmediate(100000);
        presenter = Presenter::create(dev, *renderer, info(tweak), &error);
        REQUIRE_MESSAGE(presenter != nullptr, error);
    }

    ~PresentFixture() {
        presenter.reset();
        ctx.setRenderer(nullptr);
    }

    PresentFixture(const PresentFixture&) = delete;
    PresentFixture& operator=(const PresentFixture&) = delete;

    bool run() const { return surface.run(); }

    PresenterCreateInfo info(const std::function<void(PresenterCreateInfo&)>& tweak = {}) const {
        PresenterCreateInfo pi;
        pi.surface = surface.surface;
        pi.window = window->id();
        pi.extent = kExtent;
        if (tweak) tweak(pi);
        return pi;
    }

    // A new counter value per frame; any five consecutive frames show every digit, so warm-up
    // frames shape every glyph (a first-seen glyph is a text-cache miss, not steady state).
    void step(int i) const {
        static constexpr std::int64_t kValues[]{123456, 789012, 345678, 901234, 567890};
        counter->setValue(kValues[i % 5]);
    }

    // update, render, takeFrame and present.
    Status frame(int i = 0) {
        step(i);
        ctx.update(1.0 / 60);
        ctx.render();
        Frame f = renderer->takeFrame();
        return presenter->present(f);
    }
};

// The (format, colour space) pairs the surface offers.
std::vector<VkSurfaceFormatKHR> surfaceFormats(const PresentFixture& f) {
    wb::vulkan::detail::InstanceFns fns{};
    std::string error;
    REQUIRE_MESSAGE(
        wb::vulkan::detail::loadInstance(vt::getInstanceProcAddr(), f.dev.instance(), fns, error), error);
    std::uint32_t count = 0;
    fns.vkGetPhysicalDeviceSurfaceFormatsKHR(f.dev.physicalDevice(), f.surface.surface, &count, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(count);
    fns.vkGetPhysicalDeviceSurfaceFormatsKHR(f.dev.physicalDevice(), f.surface.surface, &count, formats.data());
    formats.resize(count);
    return formats;
}

}  // namespace

// The rest of the case runs once with dynamic rendering (when the device has it) and once with
// the presenter's own render pass.
#define WB_VK_EACH_PASS(dynamic)                       \
    bool dynamic = false;                              \
    SUBCASE("render pass") { dynamic = false; }        \
    SUBCASE("dynamic rendering") { dynamic = true; }

TEST_CASE("the presenter presents frames on a headless surface") {
    WB_VK_EACH_PASS(dynamic)
    PresentFixture f(vt::device(), {}, dynamic);
    if (!f.run()) return;
    if (dynamic && !f.dev.dynamicRendering()) return;  // the render-pass subcase covers this device
    for (int i = 0; i < 10; ++i) CHECK(f.frame(i) == Status::Presented);
    CHECK(f.presenter->stats().framesPresented == 10);
    CHECK(f.presenter->stats().swapchainsCreated == 1);
    CHECK(f.presenter->extent().width == kExtent.width);
    CHECK(f.presenter->extent().height == kExtent.height);
    f.presenter->waitIdle();
}

TEST_CASE("SDR picks a UNORM format in SRGB_NONLINEAR, and HDR falls back without an extended linear space") {
    {
        PresentFixture f;
        if (!f.run()) return;
        const VkFormat format = f.presenter->format();
        CHECK((format == VK_FORMAT_B8G8R8A8_UNORM || format == VK_FORMAT_R8G8B8A8_UNORM));
        CHECK(f.presenter->colorSpace() == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR);
        CHECK_FALSE(f.presenter->hdrActive());
        CHECK(f.frame() == Status::Presented);
    }
    PresentFixture f(vt::device(), [](PresenterCreateInfo& pi) {
        pi.hdr = true;
        pi.sdrWhiteScale = 2.5f;
    });
    REQUIRE(f.presenter != nullptr);
    bool offersHdr = false;
    for (const VkSurfaceFormatKHR& sf : surfaceFormats(f))
        offersHdr = offersHdr || (sf.format == VK_FORMAT_R16G16B16A16_SFLOAT &&
                                  sf.colorSpace == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT);
    if (offersHdr) {
        MESSAGE("the surface offers EXTENDED_SRGB_LINEAR: HDR is active");
        CHECK(f.presenter->hdrActive());
        CHECK(f.presenter->format() == VK_FORMAT_R16G16B16A16_SFLOAT);
        CHECK(f.presenter->colorSpace() == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT);
    } else {
        CHECK_FALSE(f.presenter->hdrActive());
        const VkFormat format = f.presenter->format();
        CHECK((format == VK_FORMAT_B8G8R8A8_UNORM || format == VK_FORMAT_R8G8B8A8_UNORM));
        CHECK(f.presenter->colorSpace() == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR);
    }
    CHECK(f.frame() == Status::Presented);
}

TEST_CASE("resize recreates the swapchain before the next frame") {
    WB_VK_EACH_PASS(dynamic)
    PresentFixture f(vt::device(), {}, dynamic);
    if (!f.run()) return;
    CHECK(f.frame(0) == Status::Presented);
    const std::uint64_t pipelines = f.renderer->stats().pipelinesCreated;
    f.presenter->resize({640, 400});
    CHECK(f.frame(1) == Status::Presented);
    CHECK(f.presenter->extent().width == 640);
    CHECK(f.presenter->extent().height == 400);
    CHECK(f.presenter->stats().swapchainsCreated == 2);
    CHECK(f.renderer->stats().pipelinesCreated == pipelines);  // same format: no new target
    CHECK(f.frame(2) == Status::Presented);
    CHECK(f.presenter->stats().swapchainsCreated == 2);
}

TEST_CASE("a zero extent skips frames until resized") {
    PresentFixture f;
    if (!f.run()) return;
    CHECK(f.frame(0) == Status::Presented);
    const std::uint64_t presented = f.presenter->stats().framesPresented;
    const std::uint64_t waits = f.presenter->stats().fenceWaits;
    f.presenter->resize({0, 0});
    for (int i = 1; i <= 3; ++i) CHECK(f.frame(i) == Status::Skipped);
    CHECK(f.presenter->stats().framesPresented == presented);
    CHECK(f.presenter->stats().fenceWaits == waits);  // nothing recorded, nothing waited
    f.presenter->resize(kExtent);
    CHECK(f.frame(4) == Status::Presented);
    CHECK(f.presenter->stats().framesPresented == presented + 1);
}

namespace {

// PresenterAccess::injectOutOfDate(50) on `dev`: 50 OutOfDate, then Presented, and 51
// swapchains. Returns the allocations counted around present over the last 40 out-of-date
// frames.
std::size_t outOfDateStorm(wb::vulkan::Device& dev) {
    PresentFixture f(dev);
    REQUIRE(f.presenter != nullptr);
    PresenterAccess::injectOutOfDate(*f.presenter, 50);
    std::size_t counted = 0;
    for (int i = 0; i < 50; ++i) {
        f.step(i);
        f.ctx.update(1.0 / 60);
        f.ctx.render();
        Frame frame = f.renderer->takeFrame();
        const std::size_t before = wb::test::allocations();
        const Status s = f.presenter->present(frame);
        const std::size_t after = wb::test::allocations();
        if (i >= 10) counted += after - before;
        CHECK(s == Status::OutOfDate);
    }
    CHECK(f.frame(50) == Status::Presented);
    CHECK(f.presenter->stats().swapchainsCreated == 51);
    CHECK(f.presenter->stats().framesPresented == 1);
    return counted;
}

}  // namespace

TEST_CASE("fifty out-of-date acquires recreate fifty times and then present") {
    {
        vt::HeadlessSurface probe;
        if (!probe.run()) return;
    }
    {
        INFO("validated device, not counted");
        outOfDateStorm(vt::device());
    }
    const vt::AllocationDevice alloc(vt::surfaceExtensions());
    REQUIRE(alloc.dev != nullptr);
    const std::size_t counted = outOfDateStorm(*alloc.dev);
    CHECK_MESSAGE(counted == 0, "on " << alloc.dev->deviceName());
}

TEST_CASE("a suboptimal present at an unchanged extent does not recreate") {
    PresentFixture f;
    if (!f.run()) return;
    CHECK(f.frame(0) == Status::Presented);
    const std::uint64_t swapchains = f.presenter->stats().swapchainsCreated;
    PresenterAccess::injectSuboptimal(*f.presenter, 10);
    for (int i = 1; i <= 10; ++i) CHECK(f.frame(i) == Status::Presented);
    CHECK(f.presenter->stats().swapchainsCreated == swapchains);
    CHECK(f.presenter->stats().framesPresented == 11);
    CHECK(f.frame(11) == Status::Presented);
    CHECK(f.presenter->stats().swapchainsCreated == swapchains);
}

TEST_CASE("a second Presenter on one Renderer fails with a message") {
    PresentFixture f;
    if (!f.run()) return;
    CHECK(f.frame(0) == Status::Presented);
    std::string error;
    const auto second = Presenter::create(f.dev, *f.renderer, f.info(), &error);
    CHECK(second == nullptr);
    CHECK_FALSE(error.empty());
    MESSAGE(error);
    for (int i = 1; i <= 3; ++i) CHECK(f.frame(i) == Status::Presented);
    CHECK(f.presenter->stats().framesPresented == 4);
}

TEST_CASE("paused presents nothing and keeps texture ops queued") {
    PresentFixture f;
    if (!f.run()) return;
    CHECK(f.frame(0) == Status::Presented);
    const std::uint64_t images = f.renderer->stats().imagesCreated;
    const std::uint64_t waits = f.presenter->stats().fenceWaits;
    f.presenter->setPaused(true);
    CHECK(f.presenter->paused());
    const std::byte red[4]{std::byte{255}, std::byte{0}, std::byte{0}, std::byte{255}};
    const wb::TextureId id = f.ctx.createTexture({1, 1, wb::PixelFormat::RGBA8}, red);
    CHECK(f.frame(1) == Status::Skipped);
    CHECK(f.frame(2) == Status::Skipped);
    CHECK(f.renderer->stats().imagesCreated == images);
    CHECK_FALSE(f.renderer->hasTexture(id));
    CHECK(f.presenter->stats().fenceWaits == waits);
    CHECK(f.presenter->stats().framesPresented == 1);
    f.presenter->setPaused(false);
    CHECK_FALSE(f.presenter->paused());
    CHECK(f.frame(3) == Status::Presented);
    CHECK(f.renderer->stats().imagesCreated == images + 1);
    CHECK(f.renderer->hasTexture(id));
}

TEST_CASE("present waits only for its own slot") {
    PresentFixture f;
    if (!f.run()) return;
    // The renderer has 2 frames in flight: the first two presents use fresh slots and wait on
    // no fence (one never submitted would be a validation error).
    CHECK(f.frame(0) == Status::Presented);
    CHECK(f.frame(1) == Status::Presented);
    CHECK(f.presenter->stats().fenceWaits == 0);
    for (int i = 2; i < 20; ++i) CHECK(f.frame(i) == Status::Presented);
    CHECK(f.presenter->stats().fenceWaits <= 20);
    CHECK(f.presenter->stats().fenceWaits == 18);  // one per present after the first use of each slot
    CHECK(f.presenter->stats().framesPresented == 20);
}

namespace {

// 5 warm-up and 100 measured presented frames on `dev`; the allocations counted around update,
// render, takeFrame, present and the frame's release of the measured ones.
std::size_t steadyPresentAllocations(wb::vulkan::Device& dev) {
    PresentFixture f(dev);
    REQUIRE(f.presenter != nullptr);
    std::size_t counted = 0;
    auto frameAt = [&](int i) {
        const std::size_t before = wb::test::allocations();
        f.step(i);
        f.ctx.update(1.0 / 60);
        f.ctx.render();
        Frame frame = f.renderer->takeFrame();
        const Status s = f.presenter->present(frame);
        frame = Frame{};
        counted += wb::test::allocations() - before;
        CHECK(s == Status::Presented);
    };
    for (int i = 0; i < 5; ++i) frameAt(i);
    counted = 0;
    const Renderer::Stats before = f.renderer->stats();
    for (int i = 5; i < 105; ++i) frameAt(i);
    const Renderer::Stats& after = f.renderer->stats();
    CHECK(after.buffersGrown == before.buffersGrown);
    CHECK(after.framesAllocated == before.framesAllocated);
    CHECK(after.pipelinesCreated == before.pipelinesCreated);
    CHECK(f.presenter->stats().framesPresented == 105);
    CHECK(f.presenter->stats().swapchainsCreated == 1);
    return counted;
}

}  // namespace

TEST_CASE("a steady-state presented frame allocates nothing") {
    {
        vt::HeadlessSurface probe;
        if (!probe.run()) return;
    }
    {
        INFO("validated device, not counted");
        steadyPresentAllocations(vt::device());
    }
    const vt::AllocationDevice alloc(vt::surfaceExtensions());
    REQUIRE(alloc.dev != nullptr);
    const std::size_t counted = steadyPresentAllocations(*alloc.dev);
    CHECK_MESSAGE(counted == 0, "on " << alloc.dev->deviceName());
}

TEST_CASE("a zero create extent on a surface that leaves the extent open skips until resized") {
    PresentFixture f(vt::device(), [](PresenterCreateInfo& pi) { pi.extent = {}; });
    if (!f.run()) return;
    CHECK(f.presenter->stats().swapchainsCreated == 0);
    CHECK(f.frame(0) == Status::Skipped);
    CHECK(f.frame(1) == Status::Skipped);
    CHECK(f.presenter->stats().fenceWaits == 0);
    f.presenter->resize(kExtent);
    CHECK(f.frame(2) == Status::Presented);
    CHECK(f.presenter->stats().swapchainsCreated == 1);
    CHECK(f.presenter->extent().width == kExtent.width);
}

TEST_CASE("out-of-date at present recreates before the next frame") {
    PresentFixture f;
    if (!f.run()) return;
    CHECK(f.frame(0) == Status::Presented);
    PresenterAccess::injectPresentOutOfDate(*f.presenter, 1);
    CHECK(f.frame(1) == Status::OutOfDate);
    CHECK(f.presenter->stats().swapchainsCreated == 1);  // not yet: before the next frame
    CHECK(f.frame(2) == Status::Presented);
    CHECK(f.presenter->stats().swapchainsCreated == 2);
    CHECK(f.presenter->stats().framesPresented == 2);
    for (int i = 3; i < 6; ++i) CHECK(f.frame(i) == Status::Presented);
    CHECK(f.presenter->stats().swapchainsCreated == 2);
}

TEST_CASE("a failed submit leaves no fence or semaphore waiting and presenting resumes") {
    PresentFixture f;
    if (!f.run()) return;
    for (int i = 0; i < 3; ++i) CHECK(f.frame(i) == Status::Presented);
    SUBCASE("the frame's submit fails once, the retry without the present semaphore succeeds") {
        PresenterAccess::injectSubmitFailure(*f.presenter, 1);
        CHECK(f.frame(3) == Status::Failed);
    }
    SUBCASE("both submits fail: the acquire semaphore is replaced") {
        PresenterAccess::injectSubmitFailure(*f.presenter, 2);
        CHECK(f.frame(3) == Status::Failed);
    }
    SUBCASE("the submit after an out-of-date acquire fails") {
        PresenterAccess::injectOutOfDate(*f.presenter, 1);
        PresenterAccess::injectSubmitFailure(*f.presenter, 1);
        CHECK(f.frame(3) == Status::Failed);
    }
    f.presenter->waitIdle();  // returns: no slot waits on a fence nothing will signal
    // Every slot is used again (the renderer has 2), each waiting only on fences of real submits.
    for (int i = 4; i < 8; ++i) CHECK(f.frame(i) == Status::Presented);
    CHECK(f.presenter->stats().swapchainsCreated == 2);
    CHECK(f.presenter->stats().framesPresented == 7);
    f.presenter->waitIdle();
}

TEST_CASE("texture work of a frame whose submits fail is applied again by a later frame") {
    PresentFixture f;
    if (!f.run()) return;
    for (int i = 0; i < 3; ++i) CHECK(f.frame(i) == Status::Presented);
    std::vector<std::byte> red(8 * 8 * 4);
    for (std::size_t i = 0; i < red.size(); i += 4) {
        red[i] = std::byte{255};
        red[i + 3] = std::byte{255};
    }
    const wb::TextureId id = f.ctx.createTexture({8, 8, wb::PixelFormat::RGBA8}, red);
    f.window->root().add<wb::Image>(id, wb::Size{32, 32});
    const std::uint64_t uploaded = f.renderer->stats().uploadBytes;
    SUBCASE("both submits of the frame fail") {
        PresenterAccess::injectSubmitFailure(*f.presenter, 2);
        CHECK(f.frame(3) == Status::Failed);
    }
    SUBCASE("the submit after an out-of-date acquire fails") {
        PresenterAccess::injectOutOfDate(*f.presenter, 1);
        PresenterAccess::injectSubmitFailure(*f.presenter, 1);
        CHECK(f.frame(3) == Status::Failed);
    }
    SUBCASE("the same Frame is presented again after Failed") {
        // Its prepare was already done once: the replay must not wait for a new frame number.
        f.step(3);
        f.ctx.update(1.0 / 60);
        f.ctx.render();
        Frame frame = f.renderer->takeFrame();
        PresenterAccess::injectSubmitFailure(*f.presenter, 2);
        CHECK(f.presenter->present(frame) == Status::Failed);
        CHECK(f.presenter->present(frame) == Status::Presented);
    }
    // The texture was created on the CPU side, but its upload never reached the queue: the next
    // prepare uploads it again before sampling it (validation reports an image sampled in
    // UNDEFINED). Uploaded twice: by the failed frame and by the replay.
    CHECK(f.renderer->hasTexture(id));
    for (int i = 4; i < 8; ++i) CHECK(f.frame(i) == Status::Presented);
    CHECK(f.renderer->stats().uploadBytes >= uploaded + 2 * red.size());
    f.presenter->waitIdle();
}

TEST_CASE("presenting one Frame again and again grows no buffer after warm-up") {
    PresentFixture f;
    if (!f.run()) return;
    f.step(0);
    f.ctx.update(1.0 / 60);
    f.ctx.render();
    Frame frame = f.renderer->takeFrame();
    int presented = 0;
    for (int i = 0; i < 8; ++i) presented += f.presenter->present(frame) == Status::Presented ? 1 : 0;
    const Renderer::Stats warm = f.renderer->stats();
    for (int i = 0; i < 1000; ++i) presented += f.presenter->present(frame) == Status::Presented ? 1 : 0;
    const Renderer::Stats& after = f.renderer->stats();
    CHECK(presented == 1008);
    CHECK_MESSAGE(after.buffersGrown == warm.buffersGrown,
                  "grown " << warm.buffersGrown << " -> " << after.buffersGrown);
    CHECK(after.framesPrepared == warm.framesPrepared);
    f.presenter->waitIdle();
}

TEST_CASE("a Frame presented again after Failed stages its replay from the start of its slot") {
    PresentFixture f;
    if (!f.run()) return;
    for (int i = 0; i < 3; ++i) CHECK(f.frame(i) == Status::Presented);
    std::vector<std::byte> pixels(64 * 64 * 4, std::byte{255});
    const wb::TextureId id = f.ctx.createTexture({64, 64, wb::PixelFormat::RGBA8}, pixels);
    f.window->root().add<wb::Image>(id, wb::Size{32, 32});
    f.step(3);
    f.ctx.update(1.0 / 60);
    f.ctx.render();
    Frame frame = f.renderer->takeFrame();
    const auto staged = [&] {
        std::uint64_t used = 0;
        for (const auto& slot : wb::vulkan::detail::RendererAccess::state(*f.renderer).slots)
            used += slot.staging.offsets.used();
        return used;
    };
    PresenterAccess::injectSubmitFailure(*f.presenter, 2);
    CHECK(f.presenter->present(frame) == Status::Failed);
    const std::uint64_t failed = staged();
    CHECK(failed >= pixels.size());
    // The failed command buffer never ran: the slot starts over instead of appending behind it.
    CHECK(f.presenter->present(frame) == Status::Presented);
    CHECK(staged() <= failed);
    CHECK(f.renderer->hasTexture(id));
    f.presenter->waitIdle();
}

namespace {

// A w x h RGBA8 texture of one opaque colour.
std::vector<std::byte> solid(int w, int h, std::uint8_t r, std::uint8_t g, std::uint8_t b) {
    std::vector<std::byte> px(static_cast<std::size_t>(w * h) * 4);
    for (std::size_t i = 0; i < px.size(); i += 4) {
        px[i] = std::byte{r};
        px[i + 1] = std::byte{g};
        px[i + 2] = std::byte{b};
        px[i + 3] = std::byte{255};
    }
    return px;
}

// Texels of a 4-byte RGBA image within 8 of `want` in every channel.
std::size_t countNear(const std::vector<std::uint8_t>& img, const vt::Px& want) {
    std::size_t n = 0;
    for (std::size_t i = 0; i + 3 < img.size(); i += 4)
        n += vt::pxNear({img[i], img[i + 1], img[i + 2], img[i + 3]}, want, 8);
    return n;
}

}  // namespace

TEST_CASE("replayed texture work keeps its order with later ops and survives two failed frames") {
    PresentFixture f;
    if (!f.run()) return;
    const wb::TextureId shown = f.ctx.createTexture({8, 8, wb::PixelFormat::RGBA8}, solid(8, 8, 255, 0, 0));
    f.window->root().add<wb::Image>(shown, wb::Size{32, 32}).setFit(wb::ImageFit::Fill);
    for (int i = 0; i < 3; ++i) CHECK(f.frame(i) == Status::Presented);
    REQUIRE(f.renderer->hasTexture(shown));

    // Failed frame 1: a full Update of an existing image (replayed through the non-fresh path)
    // and the Create of a texture that a later op destroys.
    f.ctx.updateTexture(shown, 0, 0, 8, 8, solid(8, 8, 0, 255, 0));
    const wb::TextureId doomed = f.ctx.createTexture({4, 4, wb::PixelFormat::RGBA8}, solid(4, 4, 255, 0, 0));
    PresenterAccess::injectSubmitFailure(*f.presenter, 2);
    CHECK(f.frame(3) == Status::Failed);
    CHECK(f.renderer->hasTexture(doomed));
    // Ops queued after the failure: a partial Update over the replayed one and the Destroy of the
    // replayed Create. Failed frame 2 replays frame 1's ops before them, and fails too.
    f.ctx.updateTexture(shown, 4, 0, 4, 8, solid(4, 8, 0, 0, 255));
    f.ctx.destroyTexture(doomed);
    PresenterAccess::injectSubmitFailure(*f.presenter, 2);
    CHECK(f.frame(4) == Status::Failed);
    for (int i = 5; i < 8; ++i) CHECK(f.frame(i) == Status::Presented);
    CHECK_FALSE(f.renderer->hasTexture(doomed));
    f.presenter->waitIdle();

    // The texture shows the replayed full Update (green) under the later partial one (blue).
    wb::vulkan::TargetDesc desc;
    desc.format = VK_FORMAT_R8G8B8A8_UNORM;
    std::string error;
    const std::optional<wb::vulkan::TargetId> target = f.renderer->addTarget(desc, &error);
    REQUIRE_MESSAGE(target.has_value(), error);
    vt::VkFixture fx(f.dev);
    const VkImage image = fx.makeImage(VK_FORMAT_R8G8B8A8_UNORM, kExtent, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    wb::vulkan::ImageTarget it;
    it.target = *target;
    it.image = image;
    it.view = fx.viewOf(image, VK_FORMAT_R8G8B8A8_UNORM);
    it.extent = kExtent;
    it.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    it.clearColor = {{0, 0, 0, 1}};
    f.ctx.update(1.0 / 60);
    f.ctx.render();
    Frame frame = f.renderer->takeFrame();
    VkCommandBuffer cmd = fx.begin();
    CHECK(f.renderer->prepare(frame, cmd, 0));
    CHECK(f.renderer->renderToImage(frame, f.window->id(), cmd, it));
    fx.submitAndWait(cmd);
    const std::vector<std::uint8_t> img =
        fx.readback(image, VK_FORMAT_R8G8B8A8_UNORM, kExtent, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    CHECK(countNear(img, {0, 255, 0, 255}) >= 8 * 16);
    CHECK(countNear(img, {0, 0, 255, 255}) >= 8 * 16);
    CHECK(countNear(img, {255, 0, 0, 255}) == 0);
}

TEST_CASE("a format change found during recreation declares a new target") {
    PresentFixture f;
    if (!f.run()) return;
    CHECK(f.frame(0) == Status::Presented);
    const VkFormat first = f.presenter->format();
    const VkFormat other = first == VK_FORMAT_B8G8R8A8_UNORM ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_B8G8R8A8_UNORM;
    bool offered = false;
    for (const VkSurfaceFormatKHR& sf : surfaceFormats(f))
        offered = offered || (sf.format == other && sf.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR);
    if (!offered) {
        MESSAGE("the surface offers one UNORM format only: no format change to test");
        return;
    }
    const std::optional<wb::vulkan::TargetId> firstTarget = f.presenter->target();
    REQUIRE(firstTarget.has_value());
    const std::uint64_t pipelines = f.renderer->stats().pipelinesCreated;
    PresenterAccess::setFormatFilter(*f.presenter,
                                     [first](const VkSurfaceFormatKHR& sf) { return sf.format != first; });
    PresenterAccess::injectOutOfDate(*f.presenter, 1);
    CHECK(f.frame(1) == Status::OutOfDate);
    CHECK(f.presenter->format() == other);
    REQUIRE(f.presenter->target().has_value());
    CHECK(f.presenter->target() != firstTarget);
    CHECK(f.renderer->stats().pipelinesCreated == pipelines + vt::kPipelinesPerTarget);
    CHECK(f.frame(2) == Status::Presented);
    // Back to the first format: its target is reused, no pipeline is built.
    PresenterAccess::setFormatFilter(*f.presenter, {});
    PresenterAccess::injectOutOfDate(*f.presenter, 1);
    CHECK(f.frame(3) == Status::OutOfDate);
    CHECK(f.presenter->format() == first);
    CHECK(f.presenter->target() == firstTarget);
    CHECK(f.renderer->stats().pipelinesCreated == pipelines + vt::kPipelinesPerTarget);
    CHECK(f.frame(4) == Status::Presented);
}
