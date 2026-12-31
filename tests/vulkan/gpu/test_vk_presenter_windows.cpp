// One wb::vulkan::Presenter for several windows: one submit and one present per frame, each
// window's trouble its own, windows added and removed while frames are in flight, a failed
// submit, device loss and vsync. As test_vk_presenter.cpp these cases need headless surfaces, so
// they run on RADV (VK_DRIVER_FILES=/usr/share/vulkan/icd.d/radeon_icd.json) or lavapipe.

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "alloc_counter.hpp"
#include "renderer_detail.hpp"
#include "vk_support.hpp"
#include "widgetbox/widgetbox.hpp"

namespace vt = wb::vulkan::test;
using wb::WindowId;
using wb::vulkan::Frame;
using wb::vulkan::Presenter;
using wb::vulkan::PresenterCreateInfo;
using wb::vulkan::Renderer;
using wb::vulkan::detail::DeviceAccess;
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

constexpr VkExtent2D kFirst{320, 200};
constexpr VkExtent2D kSecond{180, 240};
constexpr WindowId kNoSuchWindow{4711};

bool same(VkExtent2D a, VkExtent2D b) { return a.width == b.width && a.height == b.height; }

// One Context window with a Counter that changes every frame.
struct View {
    wb::Window* window = nullptr;
    wb::Counter* counter = nullptr;
    WindowId id{};

    View(wb::Context& ctx, VkExtent2D size) {
        window = &ctx.createWindow({.size{static_cast<float>(size.width), static_cast<float>(size.height)}});
        id = window->id();
        auto& panel = window->root().add<wb::Panel>();
        panel.add<wb::Button>("OK");
        counter = &panel.add<wb::Counter>();
        counter->setReserveDigits(6).setSeconds(0);
        counter->setValueImmediate(100000);
    }
};

// Two Context windows of different sizes, each on its own headless surface, presented by one
// Presenter: `first` given at create, `second` with addWindow. Nothing is built when the surfaces
// are skipped (run() is false then).
struct TwoWindows {
    vt::ValidationScope validation;
    wb::vulkan::Device& dev;
    vt::HeadlessSurface surface1, surface2;
    std::unique_ptr<Renderer> renderer;
    wb::Context ctx;
    std::optional<View> view1, view2;
    WindowId first{}, second{};
    std::unique_ptr<Presenter> presenter;

    explicit TwoWindows(wb::vulkan::Device& d = vt::device(), bool dynamicRendering = true,
                        const VkAllocationCallbacks* allocator = nullptr)
        : dev(d), surface1(d), surface2(d) {
        if (!surface1.skipped.empty()) return;
        std::string error;
        wb::vulkan::RendererCreateInfo ri = dev.rendererInfo(2);
        ri.dynamicRendering = ri.dynamicRendering && dynamicRendering;
        ri.allocator = allocator;
        renderer = Renderer::create(ri, &error);
        REQUIRE_MESSAGE(renderer != nullptr, error);
        ctx.setRenderer(renderer.get());
        view1.emplace(ctx, kFirst);
        view2.emplace(ctx, kSecond);
        first = view1->id;
        second = view2->id;
        PresenterCreateInfo pi;
        pi.surface = surface1.surface;
        pi.window = first;
        pi.extent = kFirst;
        presenter = Presenter::create(dev, *renderer, pi, &error);
        REQUIRE_MESSAGE(presenter != nullptr, error);
        REQUIRE_MESSAGE(presenter->addWindow({surface2.surface, second, kSecond}, &error), error);
    }

    ~TwoWindows() {
        presenter.reset();
        ctx.setRenderer(nullptr);
    }

    TwoWindows(const TwoWindows&) = delete;
    TwoWindows& operator=(const TwoWindows&) = delete;

    bool run() const { return surface1.run(); }

    // A new value per frame: any five consecutive frames show every digit.
    Frame take(int i) {
        static constexpr std::int64_t kValues[]{123456, 789012, 345678, 901234, 567890};
        view1->counter->setValue(kValues[i % 5]);
        view2->counter->setValue(kValues[(i + 1) % 5]);
        ctx.update(1.0 / 60);
        ctx.render();
        return renderer->takeFrame();
    }

    Status frame(int i = 0) {
        Frame f = take(i);
        return presenter->present(f);
    }

    // `frames` frames that show both windows.
    void bothPresented(int frames) {
        for (int i = 0; i < frames; ++i) {
            CHECK(frame(i) == Status::Presented);
            CHECK(presenter->status(first) == Status::Presented);
            CHECK(presenter->status(second) == Status::Presented);
        }
    }

    // An 8 x 8 opaque texture shown in both windows, new to the next frame.
    wb::TextureId addPicture() {
        const std::vector<std::byte> pixels(8 * 8 * 4, std::byte{255});
        const wb::TextureId id = ctx.createTexture({8, 8, wb::PixelFormat::RGBA8}, pixels);
        for (const View* v : {&*view1, &*view2}) v->window->root().add<wb::Image>(id, wb::Size{32, 32});
        return id;
    }
};

// Host allocations made through a VkAllocationCallbacks and not freed yet: a driver makes at least
// one per object created with it.
struct CountingAllocator {
    std::atomic<std::int64_t> live{0};
    VkAllocationCallbacks callbacks{};

    CountingAllocator() {
        callbacks.pUserData = this;
        callbacks.pfnAllocation = &allocate;
        callbacks.pfnReallocation = &reallocate;
        callbacks.pfnFree = &release;
    }

   private:
    // In front of every block, at the end of a prefix of `offset` bytes.
    struct Header {
        std::size_t size;
        std::size_t offset;
    };
    static Header headerOf(const void* p) {
        Header h{};
        std::memcpy(&h, static_cast<const std::byte*>(p) - sizeof(Header), sizeof(Header));
        return h;
    }
    static VKAPI_ATTR void* VKAPI_CALL allocate(void* self, std::size_t size, std::size_t alignment,
                                                VkSystemAllocationScope) {
        const Header h{size, std::max(alignment, std::max(sizeof(Header), alignof(std::max_align_t)))};
        auto* block = static_cast<std::byte*>(::operator new(h.offset + size, std::align_val_t{h.offset}));
        std::memcpy(block + h.offset - sizeof(Header), &h, sizeof(Header));
        ++static_cast<CountingAllocator*>(self)->live;
        return block + h.offset;
    }
    static VKAPI_ATTR void VKAPI_CALL release(void* self, void* p) {
        if (!p) return;
        const Header h = headerOf(p);
        --static_cast<CountingAllocator*>(self)->live;
        ::operator delete(static_cast<std::byte*>(p) - h.offset, std::align_val_t{h.offset});
    }
    static VKAPI_ATTR void* VKAPI_CALL reallocate(void* self, void* p, std::size_t size, std::size_t alignment,
                                                  VkSystemAllocationScope scope) {
        if (size == 0) {
            release(self, p);
            return nullptr;
        }
        void* moved = allocate(self, size, alignment, scope);
        if (p) std::memcpy(moved, p, std::min(size, headerOf(p).size));
        release(self, p);
        return moved;
    }
};

}  // namespace

// The rest of the case runs once with dynamic rendering (when the device has it) and once with
// the presenter's own render pass.
#define WB_VK_EACH_PASS(dynamic)                       \
    bool dynamic = false;                              \
    SUBCASE("render pass") { dynamic = false; }        \
    SUBCASE("dynamic rendering") { dynamic = true; }

TEST_CASE("presenter windows: two windows, one submit") {
    WB_VK_EACH_PASS(dynamic)
    TwoWindows f(vt::device(), dynamic);
    if (!f.run()) return;
    if (dynamic && !f.dev.dynamicRendering()) return;  // the render-pass subcase covers this device
    CHECK(f.presenter->windows() == std::vector<WindowId>{f.first, f.second});
    CHECK(f.presenter->status(f.second) == Status::Skipped);  // nothing presented yet
    f.bothPresented(10);
    // 2 frames in flight: every frame after the second waits once, whatever the number of windows.
    CHECK(f.presenter->stats().fenceWaits == 8);
    CHECK(f.presenter->stats().framesPresented == 20);
    CHECK(f.presenter->stats().swapchainsCreated == 2);
    CHECK(same(f.presenter->extent(), kFirst));
    CHECK(same(f.presenter->extent(f.first), kFirst));
    CHECK(same(f.presenter->extent(f.second), kSecond));
    CHECK(f.presenter->format(f.second) == f.presenter->format());
    CHECK(f.presenter->colorSpace(f.second) == f.presenter->colorSpace());
    CHECK(f.presenter->hdrActive(f.second) == f.presenter->hdrActive());

    // Each window has its own size.
    f.presenter->resize(f.second, {200, 100});
    f.bothPresented(2);
    CHECK(same(f.presenter->extent(f.second), {200, 100}));
    CHECK(same(f.presenter->extent(f.first), kFirst));
    CHECK(f.presenter->stats().swapchainsCreated == 3);
    f.presenter->waitIdle();
}

TEST_CASE("presenter windows: a format's target is declared once for every window") {
    WB_VK_EACH_PASS(dynamic)
    TwoWindows f(vt::device(), dynamic);
    if (!f.run()) return;
    if (dynamic && !f.dev.dynamicRendering()) return;
    CHECK(f.renderer->stats().pipelinesCreated == vt::kSetupPipelines + vt::kPipelinesPerTarget);
    REQUIRE(f.presenter->target(f.second).has_value());
    CHECK(f.presenter->target(f.second) == f.presenter->target());
    // The second window changes format: the first keeps its target, and both draw.
    const VkFormat shared = f.presenter->format();
    PresenterAccess::setFormatFilter(
        *f.presenter, [shared](const VkSurfaceFormatKHR& sf) { return sf.format != shared; }, f.second);
    PresenterAccess::injectOutOfDate(*f.presenter, 1, f.second);
    CHECK(f.frame() == Status::Presented);
    if (f.presenter->status(f.second) == Status::OutOfDate && f.presenter->format(f.second) == shared) {
        MESSAGE("the surface offers one UNORM format only: no second format to test");
        return;
    }
    CHECK(f.presenter->format() == shared);
    CHECK(f.presenter->target(f.second) != f.presenter->target());
    CHECK(f.renderer->stats().pipelinesCreated == vt::kSetupPipelines + 2 * vt::kPipelinesPerTarget);
    f.bothPresented(4);
    f.presenter->waitIdle();
}

TEST_CASE("presenter windows: one window's trouble stays its own") {
    TwoWindows f;
    if (!f.run()) return;
    f.bothPresented(3);
    Presenter& p = *f.presenter;
    const std::uint64_t swapchains = p.stats().swapchainsCreated;
    const std::uint64_t presented = p.stats().framesPresented;
    for (const bool firstInTrouble : {true, false}) {
        CAPTURE(firstInTrouble);
        const WindowId bad = firstInTrouble ? f.first : f.second;
        const WindowId good = firstInTrouble ? f.second : f.first;
        const VkSurfaceKHR badSurface = firstInTrouble ? f.surface1.surface : f.surface2.surface;
        const std::uint64_t made = p.stats().swapchainsCreated;
        const std::uint64_t shown = p.stats().framesPresented;

        PresenterAccess::injectOutOfDate(p, 1, bad);
        CHECK(f.frame(0) == Status::Presented);
        CHECK(p.status(bad) == Status::OutOfDate);
        CHECK(p.status(good) == Status::Presented);
        CHECK(p.stats().swapchainsCreated == made + 1);  // recreated at once
        f.bothPresented(3);

        PresenterAccess::injectPresentOutOfDate(p, 1, bad);
        CHECK(f.frame(0) == Status::Presented);
        CHECK(p.status(bad) == Status::OutOfDate);
        CHECK(p.status(good) == Status::Presented);
        CHECK(p.stats().swapchainsCreated == made + 1);  // recreated before the next frame
        f.bothPresented(3);
        CHECK(p.stats().swapchainsCreated == made + 2);

        PresenterAccess::injectAcquireTimeout(p, 1, bad);
        CHECK(f.frame(0) == Status::Presented);
        CHECK(p.status(bad) == Status::Skipped);
        CHECK(p.status(good) == Status::Presented);
        // The quarter of a second is waited once a frame: a window after one that timed out takes
        // an image only if there is one.
        CHECK((PresenterAccess::lastAcquireTimeout(p, good) == 0) == firstInTrouble);
        f.bothPresented(3);
        CHECK(p.stats().swapchainsCreated == made + 2);  // a timeout keeps the swapchain

        p.resize(bad, {0, 0});
        for (int i = 0; i < 3; ++i) {
            CHECK(f.frame(i) == Status::Presented);
            CHECK(p.status(bad) == Status::Skipped);
            CHECK(p.status(good) == Status::Presented);
        }
        p.resize(bad, firstInTrouble ? kFirst : kSecond);
        f.bothPresented(3);
        CHECK(p.stats().framesPresented == shown + 2 * 12 + 6);

        for (const bool atAcquire : {true, false}) {
            CAPTURE(atAcquire);
            if (atAcquire) PresenterAccess::injectAcquireSurfaceLost(p, 1, bad);
            else PresenterAccess::injectPresentSurfaceLost(p, 1, bad);
            CHECK(f.frame(0) == Status::Presented);
            CHECK(p.status(bad) == Status::SurfaceLost);
            CHECK(p.status(good) == Status::Presented);
            CHECK_FALSE(p.target(bad).has_value());
            CHECK(p.target(good).has_value());
            for (int i = 0; i < 3; ++i) {
                CHECK(f.frame(i) == Status::Presented);
                CHECK(p.status(bad) == Status::Skipped);
                CHECK(p.status(good) == Status::Presented);
            }
            CHECK(p.setSurface(bad, badSurface));
            f.bothPresented(3);
        }

        // The host's own surfaceLost, too.
        p.surfaceLost(bad);
        CHECK(f.frame(0) == Status::Presented);
        CHECK(p.status(bad) == Status::Skipped);
        CHECK(p.status(good) == Status::Presented);
        CHECK(p.setSurface(bad, badSurface));
        f.bothPresented(3);
    }
    CHECK_FALSE(f.renderer->deviceLost());
    CHECK(p.stats().swapchainsCreated > swapchains);
    CHECK(p.stats().framesPresented > presented);
    p.waitIdle();
}

TEST_CASE("presenter windows: a window that keeps timing out costs the others one wait") {
    TwoWindows f;
    if (!f.run()) return;
    Presenter& p = *f.presenter;
    f.bothPresented(3);
    const auto waited = [&p](WindowId w) { return PresenterAccess::lastAcquireTimeout(p, w); };
    const std::uint64_t whole = waited(f.first);
    CHECK(whole > 0);
    for (const bool firstStuck : {true, false}) {
        CAPTURE(firstStuck);
        const WindowId stuck = firstStuck ? f.first : f.second;
        const WindowId good = firstStuck ? f.second : f.first;
        PresenterAccess::injectAcquireTimeout(p, 6, stuck);
        for (int i = 0; i < 6; ++i) {
            CAPTURE(i);
            CHECK(f.frame(i) == Status::Presented);
            CHECK(p.status(good) == Status::Presented);
            CHECK(p.status(stuck) == Status::Skipped);
            CHECK(waited(stuck) == (i == 0 ? whole : 0));
            // The good one waits as ever, but for the frame that has already waited.
            CHECK(waited(good) == (i == 0 && firstStuck ? 0 : whole));
        }
        // An image at last, taken without a wait: from then on it is waited for again.
        f.bothPresented(1);
        CHECK(waited(stuck) == 0);
        f.bothPresented(2);
        CHECK(waited(stuck) == whole);
        CHECK(waited(good) == whole);
    }

    // Both stuck: one wait in all, not one a frame.
    PresenterAccess::injectAcquireTimeout(p, 4, f.first);
    PresenterAccess::injectAcquireTimeout(p, 6, f.second);
    for (int i = 0; i < 4; ++i) {
        CAPTURE(i);
        CHECK(f.frame(i) == Status::Skipped);
        CHECK(waited(f.first) == (i == 0 ? whole : 0));
        CHECK(waited(f.second) == 0);
    }
    // The only window to show waits in full, however often it timed out.
    p.resize({0, 0});
    for (int i = 0; i < 2; ++i) {
        CHECK(f.frame(i) == Status::Skipped);
        CHECK(waited(f.second) == whole);
    }
    p.resize(kFirst);
    f.bothPresented(2);
    CHECK(waited(f.first) == whole);
    CHECK(waited(f.second) == whole);
    p.waitIdle();
}

TEST_CASE("presenter windows: a new swapchain is waited for, whatever its window did before") {
    TwoWindows f;
    if (!f.run()) return;
    Presenter& p = *f.presenter;
    f.bothPresented(3);
    const std::uint64_t whole = PresenterAccess::lastAcquireTimeout(p, f.first);
    CHECK(whole > 0);
    enum class How { SetSurface, Recreate, Resize };
    for (const How how : {How::SetSurface, How::Recreate, How::Resize}) {
        CAPTURE(static_cast<int>(how));
        PresenterAccess::injectAcquireTimeout(p, 1, f.second);
        CHECK(f.frame(0) == Status::Presented);
        CHECK(p.status(f.second) == Status::Skipped);
        const std::uint64_t swapchains = p.stats().swapchainsCreated;
        if (how == How::SetSurface) CHECK(p.setSurface(f.second, f.surface2.surface));
        if (how == How::Recreate) REQUIRE(p.recreate(f.dev, *f.renderer));
        if (how == How::Resize) p.resize(f.second, {200, 100});
        f.bothPresented(1);
        CHECK(p.stats().swapchainsCreated > swapchains);
        CHECK(PresenterAccess::lastAcquireTimeout(p, f.second) == whole);
        f.bothPresented(2);
    }
    p.waitIdle();
}

TEST_CASE("presenter windows: a swapchain that gave no images is made again by the next present") {
    WB_VK_EACH_PASS(dynamic)
    TwoWindows f(vt::device(), dynamic);
    if (!f.run()) return;
    if (dynamic && !f.dev.dynamicRendering()) return;
    Presenter& p = *f.presenter;
    f.bothPresented(3);
    PresenterAccess::injectImagesFailure(p, 1, f.second);
    p.resize(f.second, {200, 100});  // the only reason for the rebuild
    CHECK(f.frame(0) == Status::Failed);
    CHECK(p.status(f.first) == Status::Presented);
    CHECK(p.status(f.second) == Status::Failed);
    CHECK_FALSE(p.target(f.second).has_value());
    f.bothPresented(3);
    CHECK(same(p.extent(f.second), {200, 100}));
    p.waitIdle();
}

TEST_CASE("presenter windows: the return value puts a failure first and the create window last") {
    TwoWindows f;
    if (!f.run()) return;
    Presenter& p = *f.presenter;
    f.bothPresented(2);
    // A swapchain that cannot be made: that window failed, the other one is on screen.
    PresenterAccess::setFormatFilter(p, [](const VkSurfaceFormatKHR&) { return false; }, f.second);
    p.resize(f.second, kFirst);
    CHECK(f.frame(0) == Status::Failed);
    CHECK(p.status(f.first) == Status::Presented);
    CHECK(p.status(f.second) == Status::Failed);
    PresenterAccess::setFormatFilter(p, {}, f.second);
    f.bothPresented(2);
    // No window presented: what happened to the create window.
    p.resize({0, 0});
    PresenterAccess::injectOutOfDate(p, 1, f.second);
    CHECK(f.frame(0) == Status::Skipped);
    CHECK(p.status(f.second) == Status::OutOfDate);
    p.resize(kFirst);
    PresenterAccess::injectOutOfDate(p, 1);
    PresenterAccess::injectAcquireTimeout(p, 1, f.second);
    CHECK(f.frame(0) == Status::OutOfDate);
    CHECK(p.status(f.second) == Status::Skipped);
    f.bothPresented(3);
    // Also once it was removed and added again, which makes it the newest one.
    p.removeWindow(f.first);
    REQUIRE(p.addWindow({f.surface1.surface, f.first, {}}));
    PresenterAccess::injectOutOfDate(p, 1, f.second);
    CHECK(f.frame(0) == Status::Skipped);
    CHECK(p.status(f.second) == Status::OutOfDate);
    p.resize(kFirst);
    f.bothPresented(3);
    // Paused: nothing for any window.
    p.setPaused(true);
    CHECK(f.frame(0) == Status::Skipped);
    CHECK(p.status(f.first) == Status::Skipped);
    CHECK(p.status(f.second) == Status::Skipped);
    p.setPaused(false);
    f.bothPresented(3);
    p.waitIdle();
}

TEST_CASE("presenter windows: a window the frame does not have is left out") {
    TwoWindows f;
    if (!f.run()) return;
    Presenter& p = *f.presenter;
    const vt::HeadlessSurface extra(f.dev);
    REQUIRE(extra.surface != VK_NULL_HANDLE);
    REQUIRE(p.addWindow({extra.surface, kNoSuchWindow, kSecond}));
    f.bothPresented(4);
    CHECK(p.status(kNoSuchWindow) == Status::Skipped);
    CHECK(p.stats().framesPresented == 8);
    // The only window is drawn as with one window all along: a cleared image, and Failed.
    p.removeWindow(f.first);
    p.removeWindow(f.second);
    CHECK(f.frame(0) == Status::Failed);
    CHECK(p.status(kNoSuchWindow) == Status::Failed);
    CHECK(p.stats().framesPresented == 9);
    p.removeWindow(kNoSuchWindow);  // before `extra` destroys its surface
    CHECK(f.frame(1) == Status::Skipped);
    CHECK(p.windows().empty());
}

TEST_CASE("presenter windows: a frame from another renderer fails, whatever windows it has") {
    TwoWindows f;
    if (!f.run()) return;
    Presenter& p = *f.presenter;
    f.bothPresented(3);
    std::string error;
    const std::unique_ptr<Renderer> other = Renderer::create(f.dev.rendererInfo(2), &error);
    REQUIRE_MESSAGE(other != nullptr, error);
    const wb::DrawList nothing;
    for (const WindowId window : {f.first, kNoSuchWindow}) {
        CAPTURE(static_cast<int>(window));
        const wb::FrameOutput output = vt::RenderFixture::frame(nothing, window);
        other->render({&output, 1});
        Frame foreign = other->takeFrame();
        REQUIRE_FALSE(foreign.empty());
        CHECK(p.present(foreign) == Status::Failed);
        CHECK(p.status(f.first) == Status::Failed);
        CHECK(p.status(f.second) == Status::Failed);
        f.bothPresented(3);
    }
    p.waitIdle();
}

TEST_CASE("presenter windows: a present that runs out of memory rebuilds the swapchain") {
    TwoWindows f;
    if (!f.run()) return;
    Presenter& p = *f.presenter;
    f.bothPresented(3);
    const std::uint64_t made = p.stats().swapchainsCreated;
    SUBCASE("one of two windows") {
        PresenterAccess::injectPresentOutOfMemory(p, 1, f.second);
        CHECK(f.frame(0) == Status::Failed);
        CHECK(p.status(f.first) == Status::Presented);
        CHECK(p.status(f.second) == Status::Failed);
        f.bothPresented(3);
    }
    SUBCASE("the only window") {
        p.removeWindow(f.second);
        PresenterAccess::injectPresentOutOfMemory(p, 1);
        CHECK(f.frame(0) == Status::Failed);
        for (int i = 0; i < 3; ++i) CHECK(f.frame(i) == Status::Presented);
    }
    // The image it did not take back goes with its swapchain.
    CHECK(p.stats().swapchainsCreated == made + 1);
    p.waitIdle();
}

TEST_CASE("presenter windows: recreate goes on without a window it cannot rebuild") {
    WB_VK_EACH_PASS(dynamic)
    TwoWindows f(vt::device(), dynamic);
    if (!f.run()) return;
    if (dynamic && !f.dev.dynamicRendering()) return;
    Presenter& p = *f.presenter;
    f.bothPresented(3);
    const auto nothing = [](const VkSurfaceFormatKHR&) { return false; };
    for (const bool firstFails : {true, false}) {
        CAPTURE(firstFails);
        const WindowId bad = firstFails ? f.first : f.second;
        const WindowId good = firstFails ? f.second : f.first;
        PresenterAccess::setFormatFilter(p, nothing, bad);
        REQUIRE(p.recreate(f.dev, *f.renderer));
        CHECK(p.status(bad) == Status::Failed);
        CHECK_FALSE(p.target(bad).has_value());
        CHECK(p.target(good).has_value());
        CHECK(f.frame(0) == Status::Failed);  // tried again, in vain
        CHECK(p.status(bad) == Status::Failed);
        CHECK(p.status(good) == Status::Presented);
        PresenterAccess::setFormatFilter(p, {}, bad);
        f.bothPresented(3);
    }
    // None could be rebuilt: lost, until a later recreate.
    PresenterAccess::setFormatFilter(p, nothing, f.first);
    PresenterAccess::setFormatFilter(p, nothing, f.second);
    CHECK_FALSE(p.recreate(f.dev, *f.renderer));
    CHECK(p.windows() == std::vector<WindowId>{f.first, f.second});
    PresenterAccess::setFormatFilter(p, {}, f.first);
    PresenterAccess::setFormatFilter(p, {}, f.second);
    REQUIRE(p.recreate(f.dev, *f.renderer));
    f.bothPresented(3);
    // The only window: as ever.
    p.removeWindow(f.second);
    PresenterAccess::setFormatFilter(p, nothing, f.first);
    CHECK_FALSE(p.recreate(f.dev, *f.renderer));
    p.waitIdle();
}

TEST_CASE("presenter windows: a recreate that fails leaves every window lost") {
    TwoWindows f;
    if (!f.run()) return;
    Presenter& p = *f.presenter;
    f.bothPresented(3);
    const auto statusIs = [&](Status s) {
        CHECK(p.status(f.first) == s);
        CHECK(p.status(f.second) == s);
    };
    const auto offer = [&](bool formats) {
        for (const WindowId w : {f.first, f.second})
            PresenterAccess::setFormatFilter(p, [formats](const VkSurfaceFormatKHR&) { return formats; }, w);
    };
    DeviceAccess::injectDeviceLost(f.dev);
    CHECK(f.frame() == Status::DeviceLost);
    f.ctx.deviceLost();
    p.releaseDevice();
    f.renderer->releaseDevice();
    std::string error;
    REQUIRE_MESSAGE(f.dev.recreateDevice(&error), error);
    REQUIRE_MESSAGE(f.renderer->recreate(f.dev.rendererInfo(2), &error), error);
    offer(false);
    CHECK_FALSE(p.recreate(f.dev, *f.renderer));
    statusIs(Status::DeviceLost);
    offer(true);
    REQUIRE(p.recreate(f.dev, *f.renderer));
    statusIs(Status::Skipped);  // no frame of the new device yet
    f.ctx.resume();
    f.bothPresented(3);
    // Also one that nothing was lost before.
    offer(false);
    CHECK_FALSE(p.recreate(f.dev, *f.renderer));
    statusIs(Status::DeviceLost);
    p.waitIdle();
}

TEST_CASE("presenter windows: windows come and go") {
    {
        const vt::HeadlessSurface probe;
        if (!probe.run()) return;
    }
    CountingAllocator objects;
    {
        TwoWindows f(vt::device(), true, &objects.callbacks);
        Presenter& p = *f.presenter;
        f.bothPresented(20);  // the driver's command pools have grown to what two windows need
        p.removeWindow(f.second);
        CHECK(p.windows() == std::vector<WindowId>{f.first});
        for (int i = 0; i < 10; ++i) CHECK(f.frame(i) == Status::Presented);
        const std::int64_t start = objects.live;
        const std::uint64_t pipelines = f.renderer->stats().pipelinesCreated;
        for (int i = 0; i < 100; ++i) {
            // Destroyed right after removeWindow: validation reports a swapchain or a frame that
            // still uses it.
            vt::HeadlessSurface surface(f.dev);
            REQUIRE(surface.surface != VK_NULL_HANDLE);
            REQUIRE(p.addWindow({surface.surface, f.second, kSecond}));
            if (i == 0) CHECK(objects.live > start);
            for (int k = 0; k < i % 4; ++k) {
                CHECK(f.frame(i + k) == Status::Presented);
                CHECK(p.status(f.second) == Status::Presented);
            }
            p.removeWindow(f.second);
            CHECK(f.frame(i) == Status::Presented);
        }
        CHECK(objects.live == start);
        CHECK(f.renderer->stats().pipelinesCreated == pipelines);

        // The create window goes: the rest works, and what means the create window does nothing.
        REQUIRE(p.addWindow({f.surface2.surface, f.second, kSecond}));
        f.bothPresented(3);
        p.removeWindow(f.first);
        p.removeWindow(f.first);  // unknown by now
        for (int i = 0; i < 5; ++i) CHECK(f.frame(i) == Status::Presented);
        CHECK(p.status(f.second) == Status::Presented);
        CHECK(p.status(f.first) == Status::Skipped);
        p.resize({64, 64});
        p.surfaceLost();
        CHECK_FALSE(p.setSurface(f.surface1.surface));
        CHECK_FALSE(p.target().has_value());
        CHECK(p.format() == VK_FORMAT_UNDEFINED);
        CHECK(same(p.extent(), {0, 0}));
        CHECK(p.transform() == VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR);
        CHECK_FALSE(p.hdrActive());
        CHECK(f.frame(5) == Status::Presented);
        CHECK(same(p.extent(f.second), kSecond));
        // And comes back under its id.
        REQUIRE(p.addWindow({f.surface1.surface, f.first, kFirst}));
        CHECK(same(p.extent(), kFirst));
        f.bothPresented(3);
    }
    CHECK(objects.live == 0);
}

TEST_CASE("presenter windows: addWindow says why it refuses and changes nothing") {
    TwoWindows f;
    if (!f.run()) return;
    Presenter& p = *f.presenter;
    const vt::HeadlessSurface extra(f.dev);
    REQUIRE(extra.surface != VK_NULL_HANDLE);
    std::string error;
    SUBCASE("a null surface") { CHECK_FALSE(p.addWindow({VK_NULL_HANDLE, kNoSuchWindow, kFirst}, &error)); }
    SUBCASE("a window it has") { CHECK_FALSE(p.addWindow({extra.surface, f.first, kFirst}, &error)); }
    SUBCASE("a lost device") {
        DeviceAccess::injectDeviceLost(f.dev);
        CHECK(f.frame() == Status::DeviceLost);
        CHECK(p.status(f.first) == Status::DeviceLost);
        CHECK(p.status(f.second) == Status::DeviceLost);
        CHECK_FALSE(p.addWindow({extra.surface, kNoSuchWindow, kFirst}, &error));
    }
    CHECK_FALSE(error.empty());
    CHECK_FALSE(p.addWindow({VK_NULL_HANDLE, kNoSuchWindow, kFirst}));  // no string to fill
    CHECK(p.windows() == std::vector<WindowId>{f.first, f.second});
    if (f.renderer->deviceLost()) {
        // Leave the shared device usable for the next case.
        f.ctx.deviceLost();
        p.releaseDevice();
        p.removeWindow(f.second);  // a window can go while nothing is on the device
        CHECK(p.windows() == std::vector<WindowId>{f.first});
        f.renderer->releaseDevice();
        REQUIRE_MESSAGE(f.dev.recreateDevice(&error), error);
        return;
    }
    f.bothPresented(3);
}

TEST_CASE("presenter windows: a zero extent waits for resize") {
    TwoWindows f;
    if (!f.run()) return;
    Presenter& p = *f.presenter;
    p.removeWindow(f.second);
    REQUIRE(p.addWindow({f.surface2.surface, f.second, {}}));
    CHECK_FALSE(p.target(f.second).has_value());
    CHECK(f.frame() == Status::Presented);
    CHECK(p.status(f.second) == Status::Skipped);
    p.resize(f.second, kSecond);
    f.bothPresented(3);
}

TEST_CASE("presenter windows: a submit failure with two windows") {
    TwoWindows f;
    if (!f.run()) return;
    Presenter& p = *f.presenter;
    f.bothPresented(3);
    const std::uint64_t swapchains = p.stats().swapchainsCreated;
    const std::uint64_t presented = p.stats().framesPresented;
    const std::uint64_t uploaded = f.renderer->stats().uploadBytes;
    const wb::TextureId picture = f.addPicture();
    std::uint64_t uploads = 1;     // of the picture, until both windows show it
    std::uint64_t recreated = 2;   // swapchains: an acquired image goes only with its swapchain
    SUBCASE("the retry without the present semaphores succeeds") {
        PresenterAccess::injectSubmitFailure(p, 1);
        CHECK(f.frame(3) == Status::Failed);
        CHECK(p.status(f.first) == Status::Failed);
        CHECK(p.status(f.second) == Status::Failed);
    }
    SUBCASE("both submits fail: every acquire semaphore is replaced") {
        PresenterAccess::injectSubmitFailure(p, 2);
        CHECK(f.frame(3) == Status::Failed);
        CHECK(p.status(f.first) == Status::Failed);
        CHECK(p.status(f.second) == Status::Failed);
        uploads = 2;
    }
    SUBCASE("one window got no image, the retry succeeds") {
        PresenterAccess::injectAcquireTimeout(p, 1, f.first);
        PresenterAccess::injectSubmitFailure(p, 1);
        CHECK(f.frame(3) == Status::Failed);
        CHECK(p.status(f.first) == Status::Skipped);
        CHECK(p.status(f.second) == Status::Failed);
        recreated = 1;
    }
    SUBCASE("one window was out of date, both submits fail") {
        PresenterAccess::injectOutOfDate(p, 1, f.second);
        PresenterAccess::injectSubmitFailure(p, 2);
        CHECK(f.frame(3) == Status::Failed);
        CHECK(p.status(f.first) == Status::Failed);
        CHECK(p.status(f.second) == Status::Failed);
        uploads = 2;
    }
    SUBCASE("one surface was lost, both submits fail") {
        PresenterAccess::injectAcquireSurfaceLost(p, 1, f.second);
        PresenterAccess::injectSubmitFailure(p, 2);
        CHECK(f.frame(3) == Status::Failed);
        CHECK(p.status(f.first) == Status::Failed);
        CHECK(p.status(f.second) == Status::SurfaceLost);
        CHECK(p.setSurface(f.second, f.surface2.surface));
        uploads = 2;
    }
    p.waitIdle();  // returns: no slot waits on a fence nothing will signal
    // Every slot is used again, each window with semaphores nothing has left signalled.
    f.bothPresented(6);
    CHECK(f.renderer->hasTexture(picture));
    CHECK(p.stats().framesPresented == presented + 12);
    CHECK(p.stats().swapchainsCreated == swapchains + recreated);
    CHECK(f.renderer->stats().uploadBytes == uploaded + uploads * 8 * 8 * 4);
    p.waitIdle();
}

TEST_CASE("presenter windows: device loss with two windows") {
    WB_VK_EACH_PASS(dynamic)
    TwoWindows f(vt::device(), dynamic);
    if (!f.run()) return;
    if (dynamic && !f.dev.dynamicRendering()) return;
    Presenter& p = *f.presenter;
    f.addPicture();
    f.bothPresented(3);
    const std::optional<wb::vulkan::TargetId> target = p.target();
    DeviceAccess::injectDeviceLost(f.dev);
    CHECK(f.frame() == Status::DeviceLost);
    CHECK(p.status(f.first) == Status::DeviceLost);
    CHECK(p.status(f.second) == Status::DeviceLost);
    f.ctx.deviceLost();
    p.releaseDevice();
    f.renderer->releaseDevice();
    std::string error;
    REQUIRE_MESSAGE(f.dev.recreateDevice(&error), error);
    wb::vulkan::RendererCreateInfo ri = f.dev.rendererInfo(3);  // another number of slots
    ri.dynamicRendering = ri.dynamicRendering && dynamic;
    REQUIRE_MESSAGE(f.renderer->recreate(ri, &error), error);
    REQUIRE(p.recreate(f.dev, *f.renderer));
    f.ctx.resume();
    CHECK(p.windows() == std::vector<WindowId>{f.first, f.second});
    CHECK(p.target() == target);
    CHECK(p.target(f.second) == target);
    CHECK(same(p.extent(f.first), kFirst));
    CHECK(same(p.extent(f.second), kSecond));
    f.bothPresented(8);
    p.waitIdle();
}

TEST_CASE("presenter windows: vsync") {
    TwoWindows f;
    if (!f.run()) return;
    Presenter& p = *f.presenter;
    CHECK(p.vsync());
    f.bothPresented(3);
    const std::uint64_t made = p.stats().swapchainsCreated;
    p.setVsync(true);  // as it is: nothing to rebuild
    f.bothPresented(1);
    CHECK(p.stats().swapchainsCreated == made);
    CHECK(PresenterAccess::presentMode(p, f.second) == VK_PRESENT_MODE_FIFO_KHR);

    p.setVsync(false);
    const bool offersMore = !p.vsync();  // already the answer, before the next frame
    if (!offersMore) MESSAGE("the surface offers FIFO only");
    CHECK(p.stats().swapchainsCreated == made);
    f.bothPresented(4);
    CHECK(p.stats().swapchainsCreated == made + 2);
    CHECK((PresenterAccess::presentMode(p, f.first) != VK_PRESENT_MODE_FIFO_KHR) == offersMore);
    CHECK((PresenterAccess::presentMode(p, f.second) != VK_PRESENT_MODE_FIFO_KHR) == offersMore);

    // One surface with nothing but FIFO is enough for vsync() to say so.
    PresenterAccess::offerOnlyFifo(p, f.second);
    CHECK(p.vsync());
    p.surfaceLost(f.second);
    CHECK(p.vsync() == !offersMore);  // no surface, no say
    CHECK(p.setSurface(f.second, f.surface2.surface));
    f.bothPresented(3);
    CHECK(PresenterAccess::presentMode(p, f.second) == VK_PRESENT_MODE_FIFO_KHR);
    CHECK((PresenterAccess::presentMode(p, f.first) != VK_PRESENT_MODE_FIFO_KHR) == offersMore);

    p.setVsync(true);
    CHECK(p.vsync());
    f.bothPresented(3);
    CHECK(PresenterAccess::presentMode(p, f.first) == VK_PRESENT_MODE_FIFO_KHR);
    p.waitIdle();
}

TEST_CASE("presenter windows: resize from another thread while windows come and go") {
    TwoWindows f;
    if (!f.run()) return;
    Presenter& p = *f.presenter;
    std::atomic<bool> stop{false};
    std::thread sizes([&] {
        for (std::uint32_t i = 0; !stop.load(); ++i) {
            p.resize(f.second, {kSecond.width + i % 2, kSecond.height});
            p.resize({kFirst.width + i % 2, kFirst.height});
            std::this_thread::yield();
        }
    });
    int failures = 0;
    for (int i = 0; i < 40; ++i) {
        failures += f.frame(i) == Status::Presented ? 0 : 1;
        p.removeWindow(f.second);
        failures += f.frame(i) == Status::Presented ? 0 : 1;
        failures += p.addWindow({f.surface2.surface, f.second, kSecond}) ? 0 : 1;
    }
    stop = true;
    sizes.join();  // before any check that could end the case
    CHECK(failures == 0);
    p.resize(f.second, kSecond);
    p.resize(kFirst);
    f.bothPresented(2);
    CHECK(same(p.extent(f.first), kFirst));
    CHECK(same(p.extent(f.second), kSecond));
}

namespace {

// Allocations around update, render, takeFrame, present and the frame's release, over 100 frames
// of two windows after 5 warm-up ones.
std::size_t steadyAllocations(wb::vulkan::Device& dev) {
    TwoWindows f(dev);
    REQUIRE(f.presenter != nullptr);
    std::size_t counted = 0;
    for (int i = 0; i < 105; ++i) {
        const std::size_t before = wb::test::allocations();
        {
            Frame frame = f.take(i);
            const Status s = f.presenter->present(frame);
            if (s != Status::Presented) FAIL_CHECK("frame " << i << " was not presented");
        }
        if (i >= 5) counted += wb::test::allocations() - before;
    }
    CHECK(f.presenter->stats().framesPresented == 210);
    return counted;
}

}  // namespace

TEST_CASE("presenter windows: two windows allocate nothing in a steady frame") {
    {
        const vt::HeadlessSurface probe;
        if (!probe.run()) return;
    }
    {
        INFO("validated device, not counted");
        steadyAllocations(vt::device());
    }
    const vt::AllocationDevice alloc(vt::surfaceExtensions());
    REQUIRE(alloc.dev != nullptr);
    const std::size_t counted = steadyAllocations(*alloc.dev);
    CHECK_MESSAGE(counted == 0, "on " << alloc.dev->deviceName());
}
