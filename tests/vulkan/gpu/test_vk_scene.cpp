// An app's own picture under the UI (Presenter::setScene) and the world screens in it
// (setWorldScreen): the twin of tests/sdl3/gpu/test_gpu_scene.cpp, and what only Vulkan has: turned
// windows, slots, HDR and lost images. These cases need headless surfaces. Their device validates
// synchronization too. The images are read through the onDrawn hook, as in
// test_vk_presenter_turn.cpp.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "alloc_counter.hpp"
#include "image_copy.hpp"
#include "renderer_access.hpp"
#include "renderer_detail.hpp"
#include "vk_support.hpp"
#include "widgetbox/sdl3.hpp"
#include "widgetbox/widgetbox.hpp"
#include "widgetbox/world_screen.hpp"

namespace wb::vulkan::test {
// tests/shaders/compiled/custom_tint.frag.spv, embedded by tests/CMakeLists.txt.
extern const unsigned char custom_tint_frag_spv[];
extern const std::size_t custom_tint_frag_spv_size;
}  // namespace wb::vulkan::test

namespace vt = wb::vulkan::test;
using vt::Px;
using vt::pxNear;
using wb::WindowId;
using wb::vulkan::Device;
using wb::vulkan::Frame;
using wb::vulkan::Presenter;
using wb::vulkan::PresenterCreateInfo;
using wb::vulkan::Renderer;
using wb::vulkan::Scene;
using wb::vulkan::SceneFrame;
using wb::vulkan::WorldImage;
using wb::vulkan::detail::DeviceAccess;
using wb::vulkan::detail::PresenterAccess;
using wb::vulkan::detail::RendererAccess;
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

constexpr std::uint32_t kW = 128, kH = 96;  // the main window's size, and its surface's unless a test says so
constexpr Px kBlack{0, 0, 0, 255};
constexpr VkSurfaceTransformFlagBitsKHR kIdentity = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
constexpr VkImageLayout kAttachment = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
constexpr VkImageLayout kRead = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
constexpr VkImageLayout kCopySrc = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
constexpr VkImageLayout kCopyDst = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;

bool same(VkExtent2D a, VkExtent2D b) { return a.width == b.width && a.height == b.height; }

struct Shot {
    std::vector<std::uint8_t> bytes;  // RGBA
    std::uint32_t w = 0;
    Px at(std::uint32_t x, std::uint32_t y) const {
        const std::size_t i = (std::size_t{y} * w + x) * 4;
        return {bytes[i], bytes[i + 1], bytes[i + 2], bytes[i + 3]};
    }
};

Px px(wb::Color c) { return {c.r, c.g, c.b, 255}; }

VkClearColorValue clearValue(wb::Color c) {
    return {{static_cast<float>(c.r) / 255.f, static_cast<float>(c.g) / 255.f, static_cast<float>(c.b) / 255.f,
             static_cast<float>(c.a) / 255.f}};
}

// Fills its bounds.
struct Fill : wb::Widget {
    wb::Color color{255, 255, 255, 255};
    void paintContent(wb::Painter& p) override { p.fillRect(bounds(), color); }
};

template <class W>
W& place(W& w, float l, float t, float r, float b) {
    w.layout().offsets = {l, t, r, b};
    return w;
}

wb::Effects glass(float radius, wb::Color tint = {0, 0, 0, 0}) {
    return {.backdrop = wb::BackdropBlur{.radius = radius, .tint = tint}};
}

// Every combination the presenter draws in.
struct Setup {
    bool dynamic = true;  // dynamic rendering
    std::uint32_t frames = 2;  // in flight
    bool hdr = false;
};
// A TEST_CASE whose body, given `setup`, runs in every combination, its own subcases too. They are
// nested for that: of two subcases side by side doctest enters only one in a run.
#define WB_VK_SCENE_CASE(name) WB_VK_SCENE_CASE_IN(name, DOCTEST_ANONYMOUS(sceneCase))
#define WB_VK_SCENE_CASE_IN(name, body)                                      \
    static void body(Setup setup);                                          \
    TEST_CASE(name) {                                                       \
        if (!presents()) return;                                            \
        SUBCASE("dynamic rendering, 1 frame in flight") body({true, 1});    \
        SUBCASE("dynamic rendering, 2 frames in flight") body({true, 2});   \
        SUBCASE("dynamic rendering, 3 frames in flight") body({true, 3});   \
        SUBCASE("render pass, 1 frame in flight") body({false, 1});         \
        SUBCASE("render pass, 2 frames in flight") body({false, 2});        \
        SUBCASE("render pass, 3 frames in flight") body({false, 3});        \
    }                                                                       \
    static void body(Setup setup)

// Whether this GPU has headless surfaces; if not the case is skipped, before anything is built.
bool presents() {
    const vt::HeadlessSurface probe;
    return probe.run();
}

// The only device alive, validated with synchronization validation, which the layer reads from the
// environment when the instance is made.
struct SyncDevice {
    std::optional<vt::SoleDevice> sole;
    SyncDevice() {
        SDL_setenv_unsafe("VK_LAYER_VALIDATE_SYNC", "1", 1);
        sole.emplace(nullptr);
        SDL_unsetenv_unsafe("VK_LAYER_VALIDATE_SYNC");
        REQUIRE(sole->dev != nullptr);
    }
};

VkImageMemoryBarrier barrier(VkImage image, VkImageLayout from, VkImageLayout to, VkAccessFlags srcAccess,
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

// A window's surface, what it reports, and the last image drawn for it.
struct View {
    vt::HeadlessSurface surface;
    VkExtent2D size;
    VkSurfaceTransformFlagBitsKHR transform = kIdentity;
    std::optional<vt::ImageCopy> copy;
    VkExtent2D drawn{};  // the size of the image copied last
    View(Device& dev, VkExtent2D extent) : surface(dev), size(extent) {}
};

// A Context on a Renderer and its Presenter, with a main window that paints a background when it
// may.
struct Host {
    vt::ValidationScope validation;  // first: it looks after everything is gone
    std::optional<SyncDevice> own;
    Device& dev;
    Setup setup;
    std::optional<vt::VkFixture> vk;
    std::unique_ptr<Renderer> renderer;
    std::map<WindowId, std::unique_ptr<View>> views;
    std::unique_ptr<Presenter> presenter;
    wb::Context ctx;
    wb::Window* main = nullptr;
    wb::Canvas* canvas = nullptr;

    // On `device`, or on a SyncDevice of its own.
    explicit Host(Setup s = {}, Device* device = nullptr)
        : dev(device ? *device : *own.emplace().sole->dev), setup(s) {
        setup.dynamic = setup.dynamic && dev.dynamicRendering();
        vk.emplace(dev);
        std::string error;
        renderer = Renderer::create(info(), &error);
        REQUIRE_MESSAGE(renderer != nullptr, error);
        ctx.setRenderer(renderer.get());
        main = &ctx.createWindow({.size{static_cast<float>(kW), static_cast<float>(kH)}, .clearBackground = true});
        canvas = &main->root().add<wb::Canvas>();
        View& v = *views.emplace(main->id(), std::make_unique<View>(dev, VkExtent2D{kW, kH})).first->second;
        PresenterCreateInfo pi;
        pi.surface = v.surface.surface;
        pi.window = main->id();
        pi.extent = v.size;
        pi.hdr = setup.hdr;
        pi.sdrWhiteScale = 2.5f;
        pi.clearColor = {{0, 1, 0, 1}};  // never seen under a scene
        presenter = Presenter::create(dev, *renderer, pi, &error);
        REQUIRE_MESSAGE(presenter != nullptr, error);
        watch(main->id());
    }
    ~Host() {
        presenter.reset();
        ctx.setRenderer(nullptr);
    }
    Host(const Host&) = delete;
    Host& operator=(const Host&) = delete;

    const vt::DeviceFns& fns() const { return vk->fns.device; }
    wb::vulkan::RendererCreateInfo info() const {
        wb::vulkan::RendererCreateInfo ri = dev.rendererInfo(setup.frames);
        ri.dynamicRendering = setup.dynamic;
        return ri;
    }
    View& view(WindowId id) { return *views.at(id); }
    // The surface reports the View's size and transform, and its images are copied.
    void watch(WindowId id) {
        View& v = view(id);
        v.copy.emplace(*vk, VkExtent2D{256, 256}, setup.hdr ? 8 : 4);
        PresenterAccess::setCapabilities(
            *presenter,
            [&v](VkSurfaceCapabilitiesKHR& caps) {
                caps.currentExtent = v.size;
                caps.currentTransform = v.transform;
                caps.supportedTransforms = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR | VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR |
                                           VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR |
                                           VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR;
            },
            id);
        PresenterAccess::onDrawn(
            *presenter,
            [this, id, &v](VkCommandBuffer cmd, VkImage image) {
                v.drawn = presenter->extent(id);
                v.copy->record(cmd, image, v.drawn);
            },
            id);
    }
    // Presents the window too, on a surface of w x h.
    void show(WindowId id, std::uint32_t w, std::uint32_t h) {
        View& v = *views.insert_or_assign(id, std::make_unique<View>(dev, VkExtent2D{w, h})).first->second;
        std::string error;
        REQUIRE_MESSAGE(presenter->addWindow({v.surface.surface, id, v.size}, &error), error);
        watch(id);
    }
    // The window's surface changes size or turns.
    void change(WindowId id, VkExtent2D size, VkSurfaceTransformFlagBitsKHR transform = kIdentity) {
        view(id).size = size;
        view(id).transform = transform;
        presenter->resize(id, size);
    }
    Frame take() {
        ctx.requestRedraw();
        ctx.update(0);
        ctx.render();
        return renderer->takeFrame();
    }
    Status frame() {
        Frame f = take();
        return presenter->present(f);
    }
    // The image last drawn for the window, as RGBA.
    Shot read(WindowId id) {
        presenter->waitIdle();
        const View& v = view(id);
        Shot s{v.copy->read(), v.drawn.width};
        s.bytes.resize(std::size_t{v.drawn.width} * v.drawn.height * 4);
        if (presenter->format(id) == VK_FORMAT_B8G8R8A8_UNORM)
            for (std::size_t i = 0; i < s.bytes.size(); i += 4) std::swap(s.bytes[i], s.bytes[i + 2]);
        return s;
    }
    Shot shot() {
        CHECK(frame() == Status::Presented);
        return read(main->id());
    }
    void onGpu(const std::function<void(VkCommandBuffer)>& work) {
        VkCommandBuffer cmd = vk->begin();
        work(cmd);
        vk->submitAndWait(cmd);
    }
    // A world screen's texture; it must have one.
    Shot world(WindowId id) {
        presenter->waitIdle();
        const WorldImage w = presenter->worldTexture(id);
        REQUIRE(w.view != VK_NULL_HANDLE);
        CHECK(w.layout == kRead);
        return {vk->readback(PresenterAccess::worldImage(*presenter, id), Presenter::kSceneFormat, w.extent, kRead),
                w.extent.width};
    }
    bool hasWorld(WindowId id) const { return presenter->worldTexture(id).view != VK_NULL_HANDLE; }
    // Overwrites a world screen's texture, so that drawing it again shows.
    void stainWorld(WindowId id, wb::Color c) {
        presenter->waitIdle();
        const WorldImage w = presenter->worldTexture(id);
        REQUIRE(w.view != VK_NULL_HANDLE);
        const VkImage image = PresenterAccess::worldImage(*presenter, id);
        onGpu([&](VkCommandBuffer cmd) {
            transition(cmd, image, kRead, kAttachment);
            VkImageView target = vk->viewOf(image, Presenter::kSceneFormat);
            clearPass(cmd, target, w.extent, c);
            transition(cmd, image, kAttachment, kRead);
        });
    }
    void transition(VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to) const {
        const VkImageMemoryBarrier b = barrier(image, from, to, VK_ACCESS_MEMORY_WRITE_BIT,
                                               VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT);
        fns().vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0,
                                   nullptr, 0, nullptr, 1, &b);
    }
    // Clears an image in COLOR_ATTACHMENT_OPTIMAL in a dynamic rendering pass.
    void clearPass(VkCommandBuffer cmd, VkImageView target, VkExtent2D extent, wb::Color c) const {
        VkRenderingAttachmentInfo color{};
        color.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        color.imageView = target;
        color.imageLayout = kAttachment;
        color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        color.clearValue.color = clearValue(c);
        VkRenderingInfo ri{};
        ri.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
        ri.renderArea = {{0, 0}, extent};
        ri.layerCount = 1;
        ri.colorAttachmentCount = 1;
        ri.pColorAttachments = &color;
        fns().vkCmdBeginRendering(cmd, &ri);
        fns().vkCmdEndRendering(cmd);
    }
    // A scene's image to TRANSFER_DST_OPTIMAL and back, with the barriers the header asks for.
    void toCopy(const SceneFrame& f) const {
        const VkImageMemoryBarrier b =
            barrier(f.image, kAttachment, kCopyDst, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
        fns().vkCmdPipelineBarrier(f.cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                   0, 0, nullptr, 0, nullptr, 1, &b);
    }
    void fromCopy(const SceneFrame& f) const {
        const VkImageMemoryBarrier b =
            barrier(f.image, kCopyDst, kAttachment, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
        fns().vkCmdPipelineBarrier(f.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                   0, 0, nullptr, 0, nullptr, 1, &b);
    }
    // Fills a scene's image: in a pass where the renderer uses dynamic rendering, else as a copy.
    void clear(const SceneFrame& f, wb::Color c) const {
        if (setup.dynamic) return clearPass(f.cmd, f.view, f.extent, c);
        toCopy(f);
        const VkClearColorValue value = clearValue(c);
        const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        fns().vkCmdClearColorImage(f.cmd, f.image, kCopyDst, &value, 1, &range);
        fromCopy(f);
    }
    // Copies the world screen's texture, if it has one, to the scene's top left.
    void showWorld(const SceneFrame& f, WindowId id) const {
        const WorldImage w = f.presenter.worldTexture(id);
        if (w.view == VK_NULL_HANDLE) return;
        const VkImage image = PresenterAccess::worldImage(f.presenter, id);
        toCopy(f);
        // As a shader that samples it: at FRAGMENT_SHADER, in the layout it says.
        const VkImageMemoryBarrier out = barrier(image, w.layout, kCopySrc, 0, VK_ACCESS_TRANSFER_READ_BIT);
        fns().vkCmdPipelineBarrier(f.cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                                   nullptr, 0, nullptr, 1, &out);
        VkImageCopy copy{};
        copy.srcSubresource = copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.extent = {w.extent.width, w.extent.height, 1};
        fns().vkCmdCopyImage(f.cmd, image, kCopySrc, f.image, kCopyDst, 1, &copy);
        const VkImageMemoryBarrier back = barrier(image, kCopySrc, w.layout, 0, VK_ACCESS_SHADER_READ_BIT);
        fns().vkCmdPipelineBarrier(f.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0,
                                   nullptr, 0, nullptr, 1, &back);
        fromCopy(f);
    }
    // A scene of one colour.
    Scene plain(const wb::Color& color) {
        return {.record = [this, &color](const SceneFrame& f) { clear(f, color); }};
    }
    // Recovers from a loss as Device::recreateDevice says; `failFirst` lets the renderer's first
    // attempt fail.
    void recover(bool failFirst = false) {
        ctx.deviceLost();
        presenter->releaseDevice();
        renderer->releaseDevice();
        for (auto& [id, v] : views) v->copy.reset();
        vk.reset();
        std::string error;
        REQUIRE_MESSAGE(dev.recreateDevice(&error), error);
        if (failFirst) {
            RendererAccess::injectRecreateFailure(*renderer);
            CHECK_FALSE(renderer->recreate(info(), &error));
            CHECK_FALSE(presenter->recreate(dev, *renderer));
        }
        REQUIRE_MESSAGE(renderer->recreate(info(), &error), error);
        vk.emplace(dev);
        for (auto& [id, v] : views) v->copy.emplace(*vk, VkExtent2D{256, 256}, setup.hdr ? 8 : 4);
        REQUIRE(presenter->recreate(dev, *renderer));
        ctx.resume();
    }
};

// Pixels a scene copies into its image.
struct Pixels {
    Host& h;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    static constexpr VkDeviceSize kBytes = 256 * 256 * 4;
    explicit Pixels(Host& host) : h(host) {
        const VkDevice d = h.dev.device();
        VkBufferCreateInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bi.size = kBytes;
        bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        REQUIRE(h.fns().vkCreateBuffer(d, &bi, nullptr, &buffer) == VK_SUCCESS);
        VkMemoryRequirements needs{};
        h.fns().vkGetBufferMemoryRequirements(d, buffer, &needs);
        VkMemoryAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        ai.allocationSize = needs.size;
        ai.memoryTypeIndex = h.vk->memoryType(
            needs.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        REQUIRE(h.fns().vkAllocateMemory(d, &ai, nullptr, &memory) == VK_SUCCESS);
        REQUIRE(h.fns().vkBindBufferMemory(d, buffer, memory, 0) == VK_SUCCESS);
    }
    bool waits = true;  // before they are destroyed: a frame may still copy from them
    ~Pixels() {
        if (waits) h.dev.waitIdle();
        h.fns().vkDestroyBuffer(h.dev.device(), buffer, nullptr);
        h.fns().vkFreeMemory(h.dev.device(), memory, nullptr);
    }
    Pixels(const Pixels&) = delete;
    Pixels& operator=(const Pixels&) = delete;
    void set(const std::vector<std::uint8_t>& rgba) {
        h.dev.waitIdle();  // an earlier frame may still copy from it
        void* mapped = nullptr;
        REQUIRE(h.fns().vkMapMemory(h.dev.device(), memory, 0, VK_WHOLE_SIZE, 0, &mapped) == VK_SUCCESS);
        std::memcpy(mapped, rgba.data(), rgba.size());
        h.fns().vkUnmapMemory(h.dev.device(), memory);
    }
    // Copies them to an image in TRANSFER_DST_OPTIMAL.
    void copyTo(VkCommandBuffer cmd, VkImage image, VkExtent2D extent) const {
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {extent.width, extent.height, 1};
        h.fns().vkCmdCopyBufferToImage(cmd, buffer, image, kCopyDst, 1, &copy);
    }
    void copyTo(const SceneFrame& f) const {
        h.toCopy(f);
        copyTo(f.cmd, f.image, f.extent);
        h.fromCopy(f);
    }
};

// Every pixel tells where it is: (x, y, 77).
std::vector<std::uint8_t> positions(VkExtent2D e) {
    std::vector<std::uint8_t> out;
    for (std::uint32_t y = 0; y < e.height; ++y)
        for (std::uint32_t x = 0; x < e.width; ++x)
            out.insert(out.end(), {static_cast<std::uint8_t>(x), static_cast<std::uint8_t>(y), 77, 255});
    return out;
}

// The next image the renderer makes, a scene's of this size, starts out magenta, so that one shown
// before anything was drawn into it is seen. (Filling memory and freeing it before is no test:
// drivers hand it out zeroed.) The renderer's own function table is changed for that one image.
struct Stain {
    Host* host = nullptr;
    VkExtent2D extent{};
    PFN_vkBindImageMemory bind = nullptr;
    int used = 0;
};
Stain staining;
VKAPI_ATTR VkResult VKAPI_CALL bindStained(VkDevice device, VkImage image, VkDeviceMemory memory, VkDeviceSize offset);
void stain(Host& h, VkExtent2D extent) {
    auto& bind = RendererAccess::state(*h.renderer).dfn.vkBindImageMemory;
    staining = {&h, extent, bind};
    bind = &bindStained;
}
VKAPI_ATTR VkResult VKAPI_CALL bindStained(VkDevice device, VkImage image, VkDeviceMemory memory, VkDeviceSize offset) {
    Host& h = *staining.host;
    RendererAccess::state(*h.renderer).dfn.vkBindImageMemory = staining.bind;
    const VkResult bound = staining.bind(device, image, memory, offset);
    std::vector<std::uint8_t> magenta;
    for (std::uint32_t i = 0; i < staining.extent.width * staining.extent.height; ++i)
        magenta.insert(magenta.end(), {255, 0, 255, 255});
    Pixels pixels(h);
    pixels.set(magenta);
    h.onGpu([&](VkCommandBuffer cmd) {
        h.transition(cmd, image, VK_IMAGE_LAYOUT_UNDEFINED, kCopyDst);
        pixels.copyTo(cmd, image, staining.extent);
        h.transition(cmd, image, kCopyDst, kRead);
    });
    ++staining.used;
    return bound;
}

// A world screen filled with one colour.
struct Terminal {
    std::unique_ptr<wb::WorldScreen> screen;
    Fill* fill;
    WindowId id;
    Terminal(wb::Context& ctx, float w, float h, wb::Color color)
        : screen(std::make_unique<wb::WorldScreen>(ctx, wb::WorldScreenDesc{.size{w, h}, .pixelsPerUnit = 1})),
          fill(&screen->content().add<Fill>()),
          id(screen->window().id()) {
        fill->layout().anchors = {0, 0, 1, 1};
        fill->color = color;
    }
};

// Makes a world screen and hands it to the presenter when it is first painted.
struct MakesScreen : wb::Widget {
    Presenter* presenter = nullptr;
    std::unique_ptr<Terminal> terminal;
    void paintContent(wb::Painter&) override {
        if (terminal) return;
        terminal = std::make_unique<Terminal>(*context(), 40.f, 30.f, wb::Color{10, 200, 30, 255});
        presenter->setWorldScreen(*terminal->screen);
    }
};

// The upright picture in an image drawn for `t`.
Shot turnedBack(const Shot& image, VkExtent2D upright, VkSurfaceTransformFlagBitsKHR t) {
    Shot out{std::vector<std::uint8_t>(image.bytes.size()), upright.width};
    for (std::uint32_t y = 0; y < upright.height; ++y)
        for (std::uint32_t x = 0; x < upright.width; ++x) {
            const VkRect2D at{{static_cast<std::int32_t>(x), static_cast<std::int32_t>(y)}, {1, 1}};
            const VkOffset2D from = wb::vulkan::detail::turnedRect(at, upright, t).offset;
            const std::size_t i = static_cast<std::size_t>(from.y) * image.w + static_cast<std::size_t>(from.x);
            std::memcpy(&out.bytes[(std::size_t{y} * upright.width + x) * 4], &image.bytes[i * 4], 4);
        }
    return out;
}

float half(std::uint16_t h) {
    const int exponent = (h >> 10) & 31, mantissa = h & 1023;
    const float v = exponent == 0 ? std::ldexp(static_cast<float>(mantissa), -24)
                                  : std::ldexp(static_cast<float>(mantissa + 1024), exponent - 25);
    return (h & 0x8000) != 0 ? -v : v;
}

float toLinear(int encoded) {
    const float c = static_cast<float>(encoded) / 255.f;
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

}  // namespace

#define WB_CHECK_PX(actual, expected, tolerance) \
    CHECK_MESSAGE(pxNear((actual), (expected), (tolerance)), "got " << vt::str(actual) << ", want " << vt::str(expected))

WB_VK_SCENE_CASE("vk scene: world, scene, UI show what this frame drew before them") {
    Host h(setup);
    const Terminal terminal(h.ctx, 64, 48, {});
    h.presenter->setWorldScreen(*terminal.screen);
    wb::Color sky;
    std::vector<std::uint32_t> slots;
    h.presenter->setScene(h.main->id(), {.record = [&](const SceneFrame& f) {
        CHECK(&f.presenter == h.presenter.get());
        CHECK(f.window == h.main->id());
        CHECK(same(f.extent, {kW, kH}));
        slots.push_back(f.slot);
        h.clear(f, sky);
        CHECK(same(f.presenter.worldTexture(terminal.id).extent, {64, 48}));
        h.showWorld(f, terminal.id);
    }});
    // Glass over the middle of the terminal, and over the bare scene.
    for (const wb::Insets at : {wb::Insets{16, 12, 48, 36}, wb::Insets{88, 60, 120, 88}})
        place(h.canvas->add<wb::Widget>(), at.left, at.top, at.right, at.bottom).setEffects(glass(2));
    place(h.canvas->add<Fill>(), 100, 4, 110, 14).color = {1, 2, 3, 255};

    std::vector<std::uint32_t> wantSlots;
    for (std::uint32_t i = 0; i < 6; ++i) {
        CAPTURE(i);
        const auto step = static_cast<std::uint8_t>(i * 30);
        terminal.fill->color = {static_cast<std::uint8_t>(40 + step), 200, 10, 255};
        // Also a scene that leaves alpha at 0: only its colour counts, in the blur too.
        sky = {20, static_cast<std::uint8_t>(220 - step), 90, static_cast<std::uint8_t>(i % 2 == 0 ? 255 : 0)};
        // Two frames before each look, so that frames in flight overlap.
        CHECK(h.frame() == Status::Presented);
        const Shot s = h.shot();
        CHECK(s.at(4, 4) == px(terminal.fill->color));
        CHECK(s.at(70, 90) == px(sky));
        CHECK(s.at(105, 9) == Px{1, 2, 3, 255});
        WB_CHECK_PX(s.at(32, 24), px(terminal.fill->color), 1);
        WB_CHECK_PX(s.at(104, 74), px(sky), 1);
        wantSlots.insert(wantSlots.end(), {2 * i % setup.frames, (2 * i + 1) % setup.frames});
    }
    CHECK(slots == wantSlots);
}

WB_VK_SCENE_CASE("vk scene: the scene is shown exactly") {
    Host h(setup);
    Pixels pixels(h);
    std::mt19937 random(12);
    std::vector<std::uint8_t> colours(std::size_t{kW} * kH * 4);
    for (std::size_t i = 0; i < colours.size(); ++i) {
        colours[i] = static_cast<std::uint8_t>(random() & 0xffu);
        // Opaque, transparent and between.
        if (i % 4 == 3 && i % 3 != 0) colours[i] = static_cast<std::uint8_t>(i % 3 == 1 ? 0 : 255);
    }
    pixels.set(colours);
    h.presenter->setScene(h.main->id(), {.record = [&](const SceneFrame& f) { pixels.copyTo(f); }});
    const Shot s = h.shot();
    std::size_t wrong = 0;
    for (std::size_t i = 0; i < colours.size(); ++i) wrong += s.bytes[i] != (i % 4 == 3 ? 255 : colours[i]) ? 1u : 0u;
    CHECK(wrong == 0);
}

WB_VK_SCENE_CASE("vk scene: a scene takes the background's place, and gives it back") {
    Host h(setup);
    const WindowId id = h.main->id();
    const Px background = h.shot().at(60, 60);
    const wb::Color color{200, 0, 100, 255};
    CHECK(background != px(color));
    CHECK_FALSE(h.renderer->hasScene(id));
    h.presenter->setScene(id, h.plain(color));
    CHECK(h.renderer->hasScene(id));
    CHECK(h.shot().at(60, 60) == px(color));
    h.presenter->setScene(id, {});
    CHECK_FALSE(h.renderer->hasScene(id));
    CHECK(h.shot().at(60, 60) == background);

    // A window that is not added yet, or removed.
    wb::Window& second = h.ctx.createWindow({.size{50, 40}});
    h.presenter->setScene(second.id(), h.plain(color));
    CHECK(h.renderer->hasScene(second.id()));
    CHECK(h.shot().at(60, 60) == background);
    SUBCASE("added, it has its scene, which goes with it") {
        h.show(second.id(), 50, 40);
        CHECK(h.frame() == Status::Presented);
        CHECK(h.read(second.id()).at(49, 39) == px(color));
        h.presenter->removeWindow(second.id());
        CHECK_FALSE(h.renderer->hasScene(second.id()));
        h.show(second.id(), 50, 40);
        CHECK(h.frame() == Status::Presented);
        CHECK(h.read(second.id()).at(49, 39) != px(color));
    }
    SUBCASE("never added") {
        h.presenter->removeWindow(second.id());
        CHECK_FALSE(h.renderer->hasScene(second.id()));
    }
    SUBCASE("the presenter destroyed") {
        h.presenter.reset();
        CHECK_FALSE(h.renderer->hasScene(second.id()));
    }
}

WB_VK_SCENE_CASE("vk scene: a new scene image is black") {
    Host h(setup);
    int recorded = 0;
    h.presenter->setScene(h.main->id(), {.record = [&](const SceneFrame&) { ++recorded; }});
    stain(h, {kW, kH});
    CHECK(h.shot().at(5, 5) == kBlack);
    CHECK(staining.used == 1);
    CHECK(recorded == 1);
}

WB_VK_SCENE_CASE("vk scene: a still world screen is drawn once") {
    // No scene uses it: it is drawn all the same.
    Host h(setup);
    const wb::Color color{10, 200, 30, 255}, stain{255, 0, 255, 255};
    Terminal t(h.ctx, 40, 30, color);
    h.presenter->setWorldScreen(*t.screen);
    CHECK_FALSE(h.hasWorld(t.id));
    // What the texture holds after a frame when it held `stain` before it.
    const auto after = [&] {
        h.stainWorld(t.id, stain);
        CHECK(h.frame() == Status::Presented);
        return h.world(t.id).at(39, 29);
    };
    CHECK(h.frame() == Status::Presented);
    CHECK(h.world(t.id).at(39, 29) == px(color));
    CHECK(after() == px(stain));  // not drawn again

    t.fill->color = {60, 70, 80, 255};
    CHECK(after() == Px{60, 70, 80, 255});
    CHECK(after() == px(stain));
    t.screen->invalidateRender();
    CHECK(after() == Px{60, 70, 80, 255});
    h.presenter->setWorldScreen(*t.screen);  // again: nothing changes
    CHECK(after() == px(stain));

    SUBCASE("resized, its texture follows") {
        t.screen->window().resize({50, 20});
        CHECK(h.frame() == Status::Presented);
        CHECK(same(h.presenter->worldTexture(t.id).extent, {50, 20}));
        CHECK(h.world(t.id).at(49, 19) == Px{60, 70, 80, 255});
    }
    SUBCASE("its window destroyed, the texture goes") {
        t.screen.reset();
        CHECK(h.frame() == Status::Presented);
        CHECK_FALSE(h.hasWorld(t.id));
        CHECK(PresenterAccess::worldScreens(*h.presenter) == 0);
    }
    SUBCASE("a device given up right after a frame that drew it") {
        t.fill->color = {1, 2, 3, 255};
        CHECK(h.frame() == Status::Presented);
        h.recover();
        CHECK(h.frame() == Status::Presented);
        CHECK(h.world(t.id).at(39, 29) == Px{1, 2, 3, 255});
    }
    SUBCASE("removed, the texture goes, and set again it comes back") {
        h.presenter->removeWorldScreen(t.id);
        CHECK_FALSE(h.hasWorld(t.id));
        CHECK(h.frame() == Status::Presented);
        CHECK_FALSE(h.hasWorld(t.id));
        h.presenter->setWorldScreen(*t.screen);
        CHECK(h.frame() == Status::Presented);
        CHECK(h.world(t.id).at(39, 29) == Px{60, 70, 80, 255});
    }
}

WB_VK_SCENE_CASE("vk scene: a world screen draws its own effects") {
    Host h(setup);
    Terminal t(h.ctx, 40, 30, {0, 0, 255, 255});
    place(t.screen->content().add<wb::Widget>(), 10, 8, 30, 22).setEffects(glass(2, {255, 0, 0, 128}));
    h.presenter->setWorldScreen(*t.screen);
    CHECK(h.frame() == Status::Presented);
    const Shot s = h.world(t.id);
    CHECK(s.at(2, 2) == Px{0, 0, 255, 255});
    WB_CHECK_PX(s.at(20, 15), (Px{128, 0, 127, 255}), 2);
}

WB_VK_SCENE_CASE("vk scene: a world screen whose effects failed is drawn again") {
    Host h(setup);
    const wb::Color blue{0, 0, 255, 255}, stain{0, 255, 0, 255};
    Terminal t(h.ctx, 40, 30, blue);
    place(t.screen->content().add<wb::Widget>(), 10, 8, 30, 22).setEffects(glass(2, {255, 0, 0, 128}));
    h.presenter->setWorldScreen(*t.screen);
    const auto middle = [&] {
        CHECK(h.frame() == Status::Presented);
        return h.world(t.id).at(20, 15);
    };
    const auto stained = [&] {
        h.stainWorld(t.id, stain);
        return middle();
    };
    SUBCASE("an image that could not be made: in the next frame, then no more") {
        RendererAccess::injectLayerImageFailures(*h.renderer, 1);
        CHECK(middle() == px(blue));
        WB_CHECK_PX(middle(), (Px{128, 0, 127, 255}), 2);
        CHECK(stained() == px(stain));
    }
    SUBCASE("a layer that is too large stays plain: drawn once") {
        RendererAccess::injectLayerExtentLimit(*h.renderer, 8);
        CHECK(middle() == px(blue));
        CHECK(stained() == px(stain));
    }
}

WB_VK_SCENE_CASE("vk scene: a world screen's pipelines are made before its first frame") {
    Host h(setup);
    std::vector<std::uint32_t> spirv(vt::custom_tint_frag_spv_size / 4);
    std::memcpy(spirv.data(), vt::custom_tint_frag_spv, spirv.size() * 4);
    std::string error;
    const wb::ShaderId shader = h.renderer->registerShader(spirv, &error);
    REQUIRE_MESSAGE(shader != wb::ShaderId::Invalid, error);
    CHECK(h.frame() == Status::Presented);
    Terminal t(h.ctx, 40, 30, {10, 200, 30, 255});
    wb::CustomShader tint;
    tint.id = shader;
    tint.params = {0.5f, 1, 1, 1};
    t.fill->setEffects(wb::Effects{.shader = tint});
    const auto made = [&] { return h.renderer->stats().pipelinesCreated; };
    auto before = made();
    h.presenter->setWorldScreen(*t.screen);
    CHECK(made() == before + vt::kPipelinesPerTarget + 1);
    before = made();
    CHECK(h.frame() == Status::Presented);
    CHECK(made() == before);
    WB_CHECK_PX(h.world(t.id).at(20, 15), (Px{5, 200, 30, 255}), 1);

    h.recover();
    before = made();
    CHECK(h.frame() == Status::Presented);
    CHECK(made() == before);
    WB_CHECK_PX(h.world(t.id).at(20, 15), (Px{5, 200, 30, 255}), 1);

    // Another screen, or this one again, needs no more.
    h.presenter->removeWorldScreen(t.id);
    h.presenter->setWorldScreen(*t.screen);
    CHECK(made() == before);
}

WB_VK_SCENE_CASE("vk scene: a world screen made while a frame is painted") {
    Host h(setup);
    auto& maker = place(h.canvas->add<MakesScreen>(), 0, 0, 10, 10);
    maker.presenter = h.presenter.get();
    Frame first = h.take();  // without the new window
    REQUIRE(maker.terminal != nullptr);
    CHECK(PresenterAccess::worldScreens(*h.presenter) == 1);
    CHECK(h.presenter->present(first) == Status::Presented);
    SUBCASE("drawn by the next frame") {
        CHECK(h.frame() == Status::Presented);
        CHECK(h.world(maker.terminal->id).at(39, 29) == Px{10, 200, 30, 255});
        for (int i = 0; i < 3; ++i) CHECK(h.frame() == Status::Presented);
        CHECK(PresenterAccess::worldScreens(*h.presenter) == 1);
    }
    SUBCASE("the same frame presented again is no second frame") {
        for (int i = 0; i < 3; ++i) CHECK(h.presenter->present(first) == Status::Presented);
        CHECK(PresenterAccess::worldScreens(*h.presenter) == 1);
        CHECK(h.frame() == Status::Presented);
        CHECK(h.hasWorld(maker.terminal->id));
        // Nor does an older frame's absence count once it was there.
        CHECK(h.presenter->present(first) == Status::Failed);
        CHECK(h.hasWorld(maker.terminal->id));
    }
    SUBCASE("destroyed before any frame had it, it is forgotten") {
        maker.terminal->screen.reset();
        CHECK(h.frame() == Status::Presented);
        CHECK(PresenterAccess::worldScreens(*h.presenter) == 0);
    }
    SUBCASE("set and destroyed between frames") {
        CHECK(h.frame() == Status::Presented);
        {
            Terminal t(h.ctx, 40, 30, {});
            h.presenter->setWorldScreen(*t.screen);
        }
        CHECK(h.frame() == Status::Presented);
        CHECK(h.frame() == Status::Presented);
        CHECK(PresenterAccess::worldScreens(*h.presenter) == 1);  // the first one
    }
}

WB_VK_SCENE_CASE("vk scene: the scene follows the window's size, and is drawn 1:1 whatever the image's") {
    Host h(setup);
    Pixels pixels(h);
    std::vector<std::string> log;
    const auto size = [](VkExtent2D e) { return std::to_string(e.width) + "x" + std::to_string(e.height); };
    h.presenter->setScene(h.main->id(), {.prepare =
                                             [&](VkExtent2D e) {
                                                 log.push_back("prepare " + size(e));
                                                 pixels.set(positions(e));
                                             },
                                         .record =
                                             [&](const SceneFrame& f) {
                                                 log.push_back("record " + size(f.extent));
                                                 pixels.copyTo(f);
                                             }});
    place(h.canvas->add<Fill>(), 10, 10, 20, 20).color = {250, 250, 1, 255};
    place(h.canvas->add<wb::Widget>(), 40, 40, 60, 60).setEffects(glass(1));
    const auto check = [&](const Shot& s, std::uint32_t w, std::uint32_t height) {
        // Within the window and the image.
        std::size_t wrong = 0;
        for (std::uint32_t y = 0; y < height; ++y)
            for (std::uint32_t x = 0; x < w; ++x) {
                const bool blurred = x >= 40 && x < 60 && y >= 40 && y < 60;
                const bool fill = x >= 10 && x < 20 && y >= 10 && y < 20;
                const Px want = fill ? Px{250, 250, 1, 255} : Px{static_cast<int>(x), static_cast<int>(y), 77, 255};
                wrong += pxNear(s.at(x, y), want, blurred ? 2 : 0) ? 0u : 1u;
            }
        CHECK(wrong == 0);
    };
    check(h.shot(), kW, kH);

    // The window is smaller, the swapchain has not followed: black beside it.
    h.main->resize({100, 80});
    Shot s = h.shot();
    check(s, 100, 80);
    CHECK(s.at(100, 40) == kBlack);
    CHECK(s.at(50, 80) == kBlack);
    h.change(h.main->id(), {100, 80});
    check(h.shot(), 100, 80);

    // The window is larger than the swapchain.
    h.main->resize({160, 120});
    check(h.shot(), 100, 80);
    h.change(h.main->id(), {160, 120});
    check(h.shot(), 160, 120);
    CHECK(log == std::vector<std::string>{"prepare 128x96", "record 128x96", "prepare 100x80", "record 100x80",
                                          "prepare 100x80", "record 100x80", "prepare 160x120", "record 160x120",
                                          "prepare 160x120", "record 160x120"});
}

WB_VK_SCENE_CASE("vk scene: no scene is drawn without the texture its pipeline needs") {
    // As after a frame in which the white texture could not be uploaded (no staging memory).
    Host h(setup);
    auto& state = RendererAccess::state(*h.renderer);
    const wb::Color color{70, 80, 90, 255};
    const Scene plain = h.plain(color);
    bool lacks = false;
    h.presenter->setScene(h.main->id(), {.record = [&](const SceneFrame& f) {
        plain.record(f);
        if (lacks) state.fallbackUploaded = false;
    }});
    CHECK(h.shot().at(60, 60) == px(color));
    lacks = true;
    CHECK(h.frame() == Status::Failed);
    CHECK(h.read(h.main->id()).at(60, 60) == Px{0, 0, 0, 255});
    lacks = false;
    CHECK(h.shot().at(60, 60) == px(color));
}

WB_VK_SCENE_CASE("vk scene: the scene under a turned window") {
    Host h(setup);
    Pixels pixels(h);
    h.presenter->setScene(h.main->id(), {.prepare = [&](VkExtent2D e) { pixels.set(positions(e)); },
                                         .record =
                                             [&](const SceneFrame& f) {
                                                 CHECK(same(f.extent, {kW, kH}));
                                                 pixels.copyTo(f);
                                             }});
    place(h.canvas->add<Fill>(), 10.25f, 10.25f, 40, 25).color = {250, 250, 1, 255};
    place(h.canvas->add<wb::Widget>(), 30, 20, 90, 60).setEffects(glass(4, {255, 0, 0, 60}));
    const Shot upright = h.shot();
    CHECK(upright.at(120, 90) == Px{120, 90, 77, 255});
    for (const VkSurfaceTransformFlagBitsKHR t : {VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR,
                                                  VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR,
                                                  VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR}) {
        CAPTURE(static_cast<int>(t));
        h.change(h.main->id(), {kW, kH}, t);
        const Shot turned = h.shot();
        CHECK(same(h.presenter->extent(), wb::vulkan::detail::uprightExtent({kW, kH}, t)));
        const vt::PixelDiff d = vt::maxDiff(upright.bytes, turnedBack(turned, {kW, kH}, t).bytes, kW);
        CHECK_MESSAGE(d.diff <= 1, "upright vs turned back: " << vt::str(d));
    }
}

WB_VK_SCENE_CASE("vk scene: a scene and a second window") {
    Host h(setup);
    wb::Window& second = h.ctx.createWindow({.size{50, 40}, .clearBackground = true});
    const WindowId id = h.main->id(), other = second.id();
    h.show(other, 50, 40);
    const wb::Color a{200, 10, 10, 255}, b{10, 10, 200, 255};
    const Px background = [&] {
        CHECK(h.frame() == Status::Presented);
        return h.read(other).at(49, 39);
    }();
    std::vector<WindowId> called;
    const auto scene = [&](const wb::Color& color) {
        return Scene{.record = [&](const SceneFrame& f) {
            called.push_back(f.window);
            CHECK(same(f.extent, f.window == other ? VkExtent2D{50, 40} : VkExtent2D{kW, kH}));
            h.clear(f, color);
        }};
    };
    h.presenter->setScene(id, scene(a));
    CHECK(h.shot().at(60, 60) == px(a));
    CHECK(h.read(other).at(49, 39) == background);
    CHECK(called == std::vector<WindowId>{id});  // only the window that has one

    h.presenter->setScene(other, scene(b));
    called.clear();
    CHECK(h.shot().at(60, 60) == px(a));
    CHECK(h.read(other).at(49, 39) == px(b));
    CHECK(called.size() == 2);
    called.clear();

    SUBCASE("one without an image leaves the other alone") {
        PresenterAccess::injectAcquireTimeout(*h.presenter, 1, other);
        CHECK(h.shot().at(60, 60) == px(a));
        CHECK(h.presenter->status(other) == Status::Skipped);
        CHECK(called == std::vector<WindowId>{id});
    }
    SUBCASE("one closed leaves the other alone") {
        h.presenter->removeWindow(other);
        h.ctx.destroyWindow(second);
        for (int i = 0; i < 4; ++i) CHECK(h.shot().at(60, 60) == px(a));
        CHECK(called == std::vector<WindowId>(4, id));
    }
    SUBCASE("a throw in the first still draws the second") {
        h.presenter->setScene(id, {.record = [](const SceneFrame&) { throw std::runtime_error("first"); }});
        h.presenter->setScene(other, scene(a));
        CHECK_THROWS_WITH(h.frame(), "first");
        CHECK(h.presenter->status(other) == Status::Presented);
        CHECK(h.read(other).at(49, 39) == px(a));
    }
}

WB_VK_SCENE_CASE("vk scene: no image, no record") {
    Host h(setup);
    const WindowId id = h.main->id();
    int prepared = 0, recorded = 0;
    const wb::Color color{5, 6, 7, 255};
    Terminal t(h.ctx, 40, 30, {10, 200, 30, 255});
    h.presenter->setWorldScreen(*t.screen);
    h.presenter->setScene(id, {.prepare = [&](VkExtent2D) { ++prepared; },
                               .record =
                                   [&](const SceneFrame& f) {
                                       ++recorded;
                                       h.clear(f, color);
                                       h.showWorld(f, t.id);
                                   }});
    CHECK(h.shot().at(3, 3) == Px{10, 200, 30, 255});
    CHECK(prepared == 1);
    CHECK(recorded == 1);

    // A frame without an image has the screen's new content and a new texture; the next one neither.
    t.fill->color = {60, 70, 80, 255};
    const std::vector<std::byte> red{std::byte{255}, std::byte{0}, std::byte{0}, std::byte{255}};
    const wb::TextureId texture = h.ctx.createTexture({1, 1, wb::PixelFormat::RGBA8}, red);
    place(h.canvas->add<wb::Image>(texture, wb::Size{20, 20}), 80, 60, 100, 80);
    std::optional<Status> want;
    int notPrepared = 0;
    SUBCASE("timed out") {
        PresenterAccess::injectAcquireTimeout(*h.presenter, 1);
        want = Status::Skipped;
    }
    SUBCASE("out of date") {
        PresenterAccess::injectOutOfDate(*h.presenter, 1);
        want = Status::OutOfDate;
    }
    SUBCASE("surface lost") {
        PresenterAccess::injectAcquireSurfaceLost(*h.presenter, 1);
        want = Status::SurfaceLost;
    }
    SUBCASE("timed out, and nothing reached the queue") {
        PresenterAccess::injectAcquireTimeout(*h.presenter, 1);
        PresenterAccess::injectSubmitFailure(*h.presenter, 1);
        want = Status::Failed;
    }
    SUBCASE("without an area nothing is asked of the scene") {
        h.change(id, {0, 0});
        notPrepared = 1;
        want = Status::Skipped;
    }
    SUBCASE("paused neither") {
        h.presenter->setPaused(true);
        notPrepared = 1;
        want = Status::Skipped;
    }
    REQUIRE(want);
    CHECK(h.frame() == *want);
    CHECK(prepared == 2 - notPrepared);
    CHECK(recorded == 1);
    if (want == Status::Skipped && notPrepared == 0) CHECK(h.world(t.id).at(3, 3) == Px{60, 70, 80, 255});

    // The surface back, at its size.
    h.presenter->setPaused(false);
    h.change(id, {kW, kH});
    if (want == Status::SurfaceLost) {
        REQUIRE(h.presenter->setSurface(h.view(id).surface.surface));
        h.watch(id);
    }
    CHECK(h.frame() == Status::Presented);
    const Shot s = h.read(id);
    CHECK(s.at(3, 3) == Px{60, 70, 80, 255});
    CHECK(s.at(60, 60) == px(color));
    CHECK(s.at(90, 70) == Px{255, 0, 0, 255});
}

WB_VK_SCENE_CASE("vk scene: a frame whose submit failed") {
    Host h(setup);
    const WindowId id = h.main->id();
    Terminal t(h.ctx, 40, 30, {10, 200, 30, 255});
    h.presenter->setWorldScreen(*t.screen);
    const wb::Color color{5, 6, 7, 255};
    bool draw = true;
    h.presenter->setScene(id, {.record = [&](const SceneFrame& f) {
        if (!draw) return;
        h.clear(f, color);
        h.showWorld(f, t.id);
    }});
    SUBCASE("the first frame") {}
    SUBCASE("a later one") {
        for (int i = 0; i < 3; ++i) CHECK(h.frame() == Status::Presented);
    }
    t.fill->color = {60, 70, 80, 255};
    SUBCASE("nothing ran: the world screen is drawn again, by a frame that does not change it") {
        PresenterAccess::injectSubmitFailure(*h.presenter, 2);
        Frame f = h.take();
        CHECK(h.presenter->present(f) == Status::Failed);
        CHECK_FALSE(h.hasWorld(t.id));
        CHECK(h.presenter->present(f) == Status::Presented);
        CHECK(h.world(t.id).at(39, 29) == Px{60, 70, 80, 255});
        const Shot s = h.read(id);
        CHECK(s.at(3, 3) == Px{60, 70, 80, 255});
        CHECK(s.at(60, 60) == px(color));
    }
    SUBCASE("nothing ran: a scene that draws nothing afterwards shows black") {
        h.presenter->setScene(id, {.record = [](const SceneFrame&) {}});
        stain(h, {kW, kH});
        PresenterAccess::injectSubmitFailure(*h.presenter, 2);
        CHECK(h.frame() == Status::Failed);
        CHECK(h.shot().at(60, 60) == kBlack);
        CHECK(staining.used == 1);
    }
    SUBCASE("only the work ran: it is not done twice") {
        PresenterAccess::injectSubmitFailure(*h.presenter, 1);
        CHECK(h.frame() == Status::Failed);
        CHECK(h.world(t.id).at(39, 29) == Px{60, 70, 80, 255});
        h.stainWorld(t.id, {1, 2, 3, 255});
        CHECK(h.shot().at(3, 3) == Px{1, 2, 3, 255});
    }
}

WB_VK_SCENE_CASE("vk scene: a throw from prepare or record") {
    Host h(setup);
    const wb::Color color{70, 80, 90, 255};
    std::string bad;
    h.presenter->setScene(h.main->id(), {.prepare =
                                             [&](VkExtent2D) {
                                                 if (bad == "prepare") throw std::runtime_error("prepare");
                                             },
                                         .record =
                                             [&](const SceneFrame& f) {
                                                 if (bad == "record") throw std::runtime_error("record");
                                                 h.clear(f, color);
                                             }});
    place(h.canvas->add<Fill>(), 10, 10, 20, 20).color = {250, 250, 1, 255};
    SUBCASE("prepare: nothing is acquired or drawn") {
        bad = "prepare";
        CHECK_THROWS_WITH(h.frame(), "prepare");
        CHECK(h.presenter->stats().framesPresented == 0);
        CHECK(h.renderer->stats().framesPrepared == 0);
    }
    SUBCASE("record: the rest of the frame is drawn and presented") {
        bad = "record";
        CHECK_THROWS_WITH(h.frame(), "record");
        CHECK(h.presenter->status(h.main->id()) == Status::Presented);
        CHECK(h.presenter->stats().framesPresented == 1);
        const Shot s = h.read(h.main->id());
        CHECK(s.at(15, 15) == Px{250, 250, 1, 255});
        CHECK(s.at(60, 60) == kBlack);
    }
    bad.clear();
    for (int i = 0; i < 4; ++i) {
        const Shot s = h.shot();
        CHECK(s.at(60, 60) == px(color));
        CHECK(s.at(15, 15) == Px{250, 250, 1, 255});
    }
}

WB_VK_SCENE_CASE("vk scene: device loss") {
    Host h(setup);
    const wb::Color color{70, 80, 90, 255};
    Terminal t(h.ctx, 40, 30, {10, 200, 30, 255});
    h.presenter->setWorldScreen(*t.screen);
    std::unique_ptr<Pixels> mine;  // an object of the game's
    std::vector<std::string> log;
    h.presenter->setScene(h.main->id(), {.prepare =
                                             [&](VkExtent2D e) {
                                                 log.emplace_back("prepare");
                                                 if (mine) return;
                                                 mine = std::make_unique<Pixels>(h);
                                                 mine->waits = false;
                                                 std::vector<std::uint8_t> all;
                                                 for (std::uint32_t i = 0; i < e.width * e.height; ++i)
                                                     all.insert(all.end(), {color.r, color.g, color.b, 0});
                                                 mine->set(all);
                                             },
                                         .record =
                                             [&](const SceneFrame& f) {
                                                 log.emplace_back("record");
                                                 mine->copyTo(f);
                                                 h.showWorld(f, t.id);
                                             },
                                         .deviceLost =
                                             [&] {
                                                 log.emplace_back("lost");
                                                 // The old device is still there to destroy things on.
                                                 REQUIRE(h.dev.device() != VK_NULL_HANDLE);
                                                 mine.reset();
                                                 // Refused in here.
                                                 CHECK_FALSE(h.dev.recreateDevice());
                                                 CHECK_FALSE(h.presenter->recreate(h.dev, *h.renderer));
                                                 h.presenter->releaseDevice();
                                                 h.renderer->releaseDevice();
                                             }});
    CHECK(h.frame() == Status::Presented);
    CHECK(log == std::vector<std::string>{"prepare", "record"});
    log.clear();

    std::optional<bool> failFirst;
    bool loses = true;
    SUBCASE("a device given up without a loss: idle all the same") {
        failFirst = false;
        loses = false;
    }
    SUBCASE("at once") { failFirst = false; }
    SUBCASE("after an attempt that failed: told once") { failFirst = true; }
    if (!failFirst) {
        mine->waits = true;
        mine.reset();
        return;
    }
    if (loses) {
        DeviceAccess::injectDeviceLost(h.dev);
        CHECK(h.frame() == Status::DeviceLost);
        CHECK(log.empty());
    }
    h.recover(*failFirst);
    CHECK(log == std::vector<std::string>{"lost"});
    CHECK(h.renderer->hasScene(h.main->id()));
    CHECK_FALSE(h.hasWorld(t.id));
    const Shot s = h.shot();
    CHECK(log == std::vector<std::string>{"lost", "prepare", "record"});
    CHECK(s.at(60, 60) == px(color));
    CHECK(s.at(39, 29) == Px{10, 200, 30, 255});
    mine->waits = true;
    mine.reset();
}

WB_VK_SCENE_CASE("vk scene: what deviceLost may do with windows") {
    Host h(setup);
    Presenter& p = *h.presenter;
    const wb::Color color{70, 80, 90, 255};
    const WindowId id = h.main->id();
    wb::Window& second = h.ctx.createWindow({.size{50, 40}});
    const WindowId other = second.id(), third{4000};
    h.show(other, 50, 40);
    std::function<void()> mainLost, otherLost;
    p.setScene(id, {.record = [&](const SceneFrame& f) { h.clear(f, color); },
                    .deviceLost = [&] {
                        if (mainLost) mainLost();
                    }});
    p.setScene(other, {.record = [&](const SceneFrame& f) { h.clear(f, color); },
                       .deviceLost = [&] {
                           if (otherLost) otherLost();
                       }});
    CHECK(h.frame() == Status::Presented);
    std::vector<WindowId> left{id};
    // The surface goes at once, as a host's window does.
    const auto close = [&] {
        p.removeWindow(other);
        CHECK_FALSE(h.renderer->hasScene(other));
        h.views.erase(other);
        h.ctx.destroyWindow(second);
    };
    std::unique_ptr<View> made;
    SUBCASE("remove its own window") { otherLost = close; }
    SUBCASE("remove another scene's window") { mainLost = close; }
    SUBCASE("remove a window without a scene") {
        p.setScene(other, {});
        mainLost = close;
    }
    SUBCASE("add a window") {
        otherLost = [&] {
            close();
            made = std::make_unique<View>(h.dev, VkExtent2D{30, 20});
            std::string error;
            CHECK_MESSAGE(p.addWindow({made->surface.surface, third, made->size}, &error), error);
        };
        left = {id, third};
    }
    SUBCASE("a new surface") {
        otherLost = [&] {
            p.surfaceLost(other);
            auto next = std::make_unique<View>(h.dev, VkExtent2D{50, 40});
            CHECK(p.setSurface(other, next->surface.surface));
            std::swap(h.view(other).surface.surface, next->surface.surface);  // the old one goes with `next`
        };
        left = {id, other};
    }
    SUBCASE("a new surface without surfaceLost") {
        otherLost = [&] {
            auto next = std::make_unique<View>(h.dev, VkExtent2D{50, 40});
            CHECK(p.setSurface(other, next->surface.surface));
            std::swap(h.view(other).surface.surface, next->surface.surface);
        };
        left = {id, other};
    }
    SUBCASE("vsync, scenes and world screens") {
        otherLost = [&] {
            p.setVsync(false);
            Terminal t(h.ctx, 40, 30, color);
            p.setWorldScreen(*t.screen);
            p.removeWorldScreen(t.id);
            p.setScene(id, h.plain(color));
            p.setScene(other, h.plain(color));  // its own
        };
        left = {id, other};
    }
    h.recover();
    CHECK(p.windows() == left);
    CHECK(h.shot().at(60, 60) == px(color));
    if (left.back() == other) CHECK(p.status(other) == Status::Presented);
    if (made) CHECK(same(p.extent(third), {30, 20}));
    if (made) p.removeWindow(third);
    // Refused outside of it, while the presenter is lost.
    h.ctx.deviceLost();
    p.releaseDevice();
    const vt::HeadlessSurface extra(h.dev);
    CHECK_FALSE(p.addWindow({extra.surface, WindowId{4001}, {30, 20}}));
    h.recover();
    CHECK(h.shot().at(60, 60) == px(color));
}

WB_VK_SCENE_CASE("vk scene: a throw from deviceLost does not stop the recovery") {
    Host h(setup);
    std::vector<std::string> said;
    RendererAccess::state(*h.renderer).warnings = &said;
    h.presenter->setScene(h.main->id(), {.record = [](const SceneFrame&) {},
                                         .deviceLost = [] { throw std::runtime_error("oops"); }});
    CHECK(h.frame() == Status::Presented);
    h.recover();
    REQUIRE(said.size() == 1);
    CHECK(said[0].find("oops") != std::string::npos);
    CHECK(h.frame() == Status::Presented);
    RendererAccess::state(*h.renderer).warnings = nullptr;
}

WB_VK_SCENE_CASE("vk scene: a scene changed from its own callbacks") {
    Host h(setup);
    const wb::Color first{70, 80, 90, 255}, second{1, 100, 200, 255};
    auto token = std::make_shared<int>(7);
    const std::weak_ptr<int> alive = token;
    const WindowId id = h.main->id();
    Presenter& p = *h.presenter;
    const Renderer& r = *h.renderer;

    SUBCASE("record removes it: the frame still shows it") {
        p.setScene(id, {.record = [&, held = std::move(token)](const SceneFrame& f) {
            p.setScene(id, {});
            h.clear(f, first);
            CHECK(*held == 7);  // the running callback is alive
            CHECK_FALSE(r.hasScene(id));
        }});
        CHECK(h.shot().at(60, 60) == px(first));
        CHECK(alive.expired());
        CHECK(h.shot().at(60, 60) != px(first));
    }
    SUBCASE("prepare removes it: black, and record is not called") {
        int recorded = 0;
        bool remove = false;
        p.setScene(id, {.prepare =
                            [&, held = std::move(token)](VkExtent2D) {
                                if (!remove) return;
                                p.setScene(id, {});
                                CHECK(*held == 7);
                            },
                        .record =
                            [&](const SceneFrame& f) {
                                ++recorded;
                                h.clear(f, first);
                            }});
        CHECK(h.shot().at(60, 60) == px(first));
        remove = true;
        CHECK(h.shot().at(60, 60) == kBlack);
        CHECK(recorded == 1);
        CHECK(alive.expired());
    }
    SUBCASE("prepare replaces it") {
        int frame = 0, recorded = 0, replaceIn = 0;
        bool removeFirst = false;
        p.setScene(id, {.prepare =
                            [&](VkExtent2D) {
                                if (++frame != replaceIn) return;
                                if (removeFirst) p.setScene(id, {});
                                p.setScene(id, h.plain(second));
                            },
                        .record =
                            [&](const SceneFrame& f) {
                                ++recorded;
                                h.clear(f, first);
                            }});
        SUBCASE("the frame shows the last picture") {
            replaceIn = 2;
            SUBCASE("at once") {}
            SUBCASE("removed, then set") { removeFirst = true; }
            CHECK(h.shot().at(60, 60) == px(first));
            CHECK(h.shot().at(60, 60) == px(first));
            CHECK(recorded == 1);
        }
        SUBCASE("in its first frame there is none: black") {
            replaceIn = 1;
            stain(h, {kW, kH});
            CHECK(h.shot().at(60, 60) == kBlack);
            CHECK(staining.used == 1);
            CHECK(recorded == 0);
        }
        SUBCASE("resized in that frame: black") {
            replaceIn = 2;
            CHECK(h.shot().at(60, 60) == px(first));
            h.main->resize({100, 80});
            stain(h, {100, 80});
            CHECK(h.shot().at(60, 60) == kBlack);
            CHECK(staining.used == 1);
            CHECK(recorded == 1);
        }
        CHECK(h.shot().at(60, 60) == px(second));
    }
    SUBCASE("record replaces it: the new one is prepared first") {
        std::string log;
        p.setScene(id, {.record = [&](const SceneFrame& f) {
            h.clear(f, first);
            p.setScene(id, {.prepare = [&](VkExtent2D) { log += "p"; },
                            .record =
                                [&](const SceneFrame& g) {
                                    log += "r";
                                    h.clear(g, second);
                                }});
        }});
        CHECK(h.shot().at(60, 60) == px(first));
        CHECK(log.empty());
        CHECK(h.shot().at(60, 60) == px(second));
        CHECK(log == "pr");
    }
    SUBCASE("one scene removes another before it is recorded") {
        wb::Window& other = h.ctx.createWindow({.size{50, 40}});
        h.show(other.id(), 50, 40);
        bool recorded = false;
        p.setScene(id, {.record = [&](const SceneFrame& f) {
            h.clear(f, first);
            p.setScene(other.id(), {});
        }});
        p.setScene(other.id(), {.record = [&](const SceneFrame&) { recorded = true; }});
        CHECK(h.shot().at(60, 60) == px(first));
        CHECK_FALSE(recorded);
        CHECK(h.read(other.id()).at(5, 5) == kBlack);
    }
    SUBCASE("one scene removes another that has a picture: it is shown once more") {
        wb::Window& other = h.ctx.createWindow({.size{50, 40}});
        h.show(other.id(), 50, 40);
        bool remove = false;
        int recorded = 0;
        p.setScene(id, {.record = [&](const SceneFrame& f) {
            h.clear(f, first);
            if (remove) p.setScene(other.id(), {});
        }});
        p.setScene(other.id(), {.record = [&](const SceneFrame& f) {
            h.clear(f, second);
            ++recorded;
        }});
        CHECK(h.shot().at(60, 60) == px(first));
        CHECK(h.read(other.id()).at(5, 5) == px(second));
        remove = true;
        CHECK(h.shot().at(60, 60) == px(first));
        CHECK(h.read(other.id()).at(5, 5) == px(second));
        CHECK(recorded == 1);
        CHECK(h.shot().at(60, 60) == px(first));
        CHECK(h.read(other.id()).at(5, 5) != px(second));
    }
}

// Makes the renderer's next calls of a device function fail (its own function table is changed),
// counting them. One at a time.
template <class Fn>
struct Failing;
template <class... Args>
struct Failing<VkResult(VKAPI_PTR*)(Args...)> {
    using Fn = VkResult(VKAPI_PTR*)(Args...);
    static inline Fn real = nullptr;
    static inline int failures = 0, calls = 0;
    Fn& entry;
    explicit Failing(Fn& f) : entry(f) {
        real = f;
        failures = calls = 0;
        entry = [](Args... args) -> VkResult {
            ++calls;
            if (failures == 0) return real(args...);
            --failures;
            return VK_ERROR_OUT_OF_DEVICE_MEMORY;
        };
    }
    ~Failing() { entry = real; }
    Failing(const Failing&) = delete;
    Failing& operator=(const Failing&) = delete;
};

WB_VK_SCENE_CASE("vk scene: an image that cannot be made is said once") {
    std::vector<std::string> said;  // outlives the renderer, which writes to it
    Host h(setup);
    auto& state = RendererAccess::state(*h.renderer);
    state.warnings = &said;
    const WindowId id = h.main->id();
    const wb::Color color{70, 80, 90, 255};
    place(h.canvas->add<Fill>(), 0, 0, 10, 10).color = {1, 2, 3, 255};
    CHECK(h.frame() == Status::Presented);  // the UI's own texture is made
    int prepared = 0;
    const auto scene = [&] {
        return Scene{.prepare = [&](VkExtent2D) { ++prepared; }, .record = [&](const SceneFrame& f) { h.clear(f, color); }};
    };
    h.presenter->setScene(id, scene());
    // The UI is drawn over black, and no callback runs.
    const auto without = [&] {
        const int before = prepared;
        for (int i = 0; i < 3; ++i) {
            const Shot s = h.shot();
            CHECK(s.at(5, 5) == Px{1, 2, 3, 255});
            CHECK(s.at(60, 60) == kBlack);
        }
        CHECK(prepared == before);
    };
    SUBCASE("too large") {
        const int limit = state.imageExtentLimit;
        state.imageExtentLimit = 100;
        without();
        REQUIRE(said.size() == 1);
        CHECK(said[0].find("128 x 96") != std::string::npos);
        h.presenter->setScene(id, scene());  // still the same trouble
        without();
        CHECK(said.size() == 1);
        state.imageExtentLimit = limit;
        CHECK(h.shot().at(60, 60) == px(color));
        CHECK(said.size() == 1);
        h.change(id, {120, 90});
        h.main->resize({120, 90});
        state.imageExtentLimit = 100;
        without();
        CHECK(said.size() == 2);
    }
    SUBCASE("no memory") {
        Failing<PFN_vkCreateImage> images(state.dfn.vkCreateImage);
        images.failures = 3;
        without();
        CHECK(images.failures == 0);
        CHECK(said.size() == 1);
        CHECK(h.shot().at(60, 60) == px(color));
        CHECK(said.size() == 1);
    }
    SUBCASE("a world screen's") {
        CHECK(h.shot().at(60, 60) == px(color));
        Terminal t(h.ctx, 40, 30, {10, 200, 30, 255});
        h.presenter->setWorldScreen(*t.screen);
        state.imageExtentLimit = 35;
        h.presenter->setScene(id, {});
        for (int i = 0; i < 3; ++i) CHECK(h.frame() == Status::Presented);
        CHECK_FALSE(h.hasWorld(t.id));
        CHECK(said.size() == 1);
    }
}

WB_VK_SCENE_CASE("vk scene: a world screen's pipelines that cannot be made are not tried in every frame") {
    std::vector<std::string> said;  // outlives the renderer, which writes to it
    Host h(setup);
    auto& state = RendererAccess::state(*h.renderer);
    state.warnings = &said;
    Terminal t(h.ctx, 40, 30, {10, 200, 30, 255}), other(h.ctx, 20, 20, {10, 200, 30, 255});
    CHECK(h.frame() == Status::Presented);
    {
        Failing<PFN_vkCreateGraphicsPipelines> pipelines(state.dfn.vkCreateGraphicsPipelines);
        pipelines.failures = 1;
        h.presenter->setWorldScreen(*t.screen);
        CHECK(pipelines.calls == 1);
        CHECK(said.size() == 1);
        for (int i = 0; i < 3; ++i) {
            h.presenter->setWorldScreen(*t.screen);  // the same one: changes nothing
            CHECK(h.frame() == Status::Presented);
        }
        CHECK(pipelines.calls == 1);
        CHECK(said.size() == 1);
        CHECK_FALSE(h.hasWorld(t.id));
    }
    bool again = false;
    SUBCASE("again with another screen") {
        h.presenter->setWorldScreen(*other.screen);
        again = true;
    }
    SUBCASE("again with the same one after its removal") {
        h.presenter->removeWorldScreen(t.id);
        h.presenter->setWorldScreen(*t.screen);
        again = true;
    }
    SUBCASE("again on a new device") {
        h.recover();
        again = true;
    }
    if (!again) {
        CHECK(h.frame() == Status::Presented);
        CHECK_FALSE(h.hasWorld(t.id));
        return;
    }
    CHECK(h.frame() == Status::Presented);
    CHECK(h.world(t.id).at(5, 5) == Px{10, 200, 30, 255});
    CHECK(said.size() == 1);
}

WB_VK_SCENE_CASE("vk scene: no image view swizzles") {
    // A portability-subset device may refuse one (imageViewFormatSwizzle, VUID 04465).
    static PFN_vkCreateImageView real;
    static int views, swizzled;
    Host h(setup);
    views = swizzled = 0;
    PFN_vkCreateImageView& entry = RendererAccess::state(*h.renderer).dfn.vkCreateImageView;
    real = entry;
    entry = [](VkDevice device, const VkImageViewCreateInfo* info, const VkAllocationCallbacks* allocator,
               VkImageView* view) -> VkResult {
        const auto is = [](VkComponentSwizzle s, VkComponentSwizzle own) {
            return s == VK_COMPONENT_SWIZZLE_IDENTITY || s == own;
        };
        const VkComponentMapping& c = info->components;
        ++views;
        if (!is(c.r, VK_COMPONENT_SWIZZLE_R) || !is(c.g, VK_COMPONENT_SWIZZLE_G) || !is(c.b, VK_COMPONENT_SWIZZLE_B) ||
            !is(c.a, VK_COMPONENT_SWIZZLE_A))
            ++swizzled;
        return real(device, info, allocator, view);
    };
    Terminal t(h.ctx, 40, 30, {10, 200, 30, 255});
    h.presenter->setWorldScreen(*t.screen);
    const wb::Color color{70, 80, 90, 0};
    h.presenter->setScene(h.main->id(), h.plain(color));
    place(h.canvas->add<wb::Widget>(), 16, 12, 48, 36).setEffects(glass(2));
    CHECK(h.shot().at(60, 60) == Px{70, 80, 90, 255});
    CHECK(views > 2);
    CHECK(swizzled == 0);
    entry = real;
}

WB_VK_SCENE_CASE("vk scene: what a scene's callbacks may do with windows") {
    Host h(setup);
    Presenter& p = *h.presenter;
    const wb::Color color{70, 80, 90, 255}, blue{0, 0, 200, 255};
    const WindowId id = h.main->id();
    wb::Window& second = h.ctx.createWindow({.size{50, 40}});
    const WindowId other = second.id();
    h.show(other, 50, 40);
    std::string when;
    std::function<void()> act;
    const auto now = [&](const char* at) {
        if (when == at) std::exchange(act, nullptr)();
        if (when == at) when.clear();
    };
    p.setScene(id, {.prepare = [&](VkExtent2D) { now("prepare"); },
                    .record =
                        [&](const SceneFrame& f) {
                            h.clear(f, color);
                            now("record");
                        }});
    p.setScene(other, h.plain(blue));
    for (int i = 0; i < 3; ++i) CHECK(h.frame() == Status::Presented);
    for (const char* at : {"prepare", "record"}) {
        CAPTURE(at);
        when = at;
        // Another window, whose surface is destroyed right after.
        act = [&] {
            p.removeWindow(other);
            h.views.erase(other);
        };
        CHECK(h.shot().at(60, 60) == px(color));
        CHECK(p.windows() == std::vector<WindowId>{id});
        CHECK_FALSE(h.renderer->hasScene(other));

        // Added again, it is shown from the next frame on.
        when = at;
        act = [&] {
            h.show(other, 50, 40);
            p.setScene(other, h.plain(blue));
        };
        CHECK(h.shot().at(60, 60) == px(color));
        CHECK(p.status(other) == Status::Skipped);
        CHECK(h.shot().at(60, 60) == px(color));
        CHECK(p.status(other) == Status::Presented);
        CHECK(h.read(other).at(49, 39) == px(blue));

        // Its surface lost, then another one.
        when = at;
        act = [&] {
            p.surfaceLost(other);
            std::swap(h.view(other).surface.surface, std::make_unique<vt::HeadlessSurface>(h.dev)->surface);
        };
        CHECK(h.shot().at(60, 60) == px(color));
        CHECK(p.status(other) == Status::Skipped);
        when = at;
        act = [&] {
            vt::HeadlessSurface next(h.dev);
            CHECK(p.setSurface(other, h.view(other).surface.surface));
            CHECK(p.setSurface(other, next.surface));  // and again: the first goes with `next`
            std::swap(h.view(other).surface.surface, next.surface);
        };
        CHECK(h.shot().at(60, 60) == px(color));
        for (int i = 0; i < 4; ++i) CHECK(h.shot().at(60, 60) == px(color));
        CHECK(p.status(other) == Status::Presented);
        CHECK(h.read(other).at(49, 39) == px(blue));

        // From the next frame on.
        when = at;
        act = [&] {
            p.setVsync(!p.vsync());
            p.resize(id, {kW, kH});
        };
        for (int i = 0; i < 3; ++i) CHECK(h.shot().at(60, 60) == px(color));
    }
    // Its own window, last.
    SUBCASE("its own, in prepare") { when = "prepare"; }
    SUBCASE("its own, in record") { when = "record"; }
    act = [&] {
        p.removeWindow(id);
        h.views.erase(id);
    };
    CHECK(h.frame() == Status::Presented);
    CHECK(p.windows() == std::vector<WindowId>{other});
    for (int i = 0; i < 4; ++i) CHECK(h.frame() == Status::Presented);
    CHECK(h.read(other).at(49, 39) == px(blue));
}

WB_VK_SCENE_CASE("vk scene: what a scene's callbacks may ask of the renderer") {
    Host h(setup);
    const wb::Color color{70, 80, 90, 255};
    Presenter& p = *h.presenter;
    const WindowId id = h.main->id();

    SUBCASE("a world screen removed in record is still there for that record") {
        Terminal t(h.ctx, 40, 30, {10, 200, 30, 255});
        p.setWorldScreen(*t.screen);
        p.setScene(id, {.record = [&](const SceneFrame& f) {
            h.clear(f, color);
            h.showWorld(f, t.id);
            p.removeWorldScreen(t.id);
        }});
        CHECK(h.shot().at(5, 5) == Px{10, 200, 30, 255});
        for (int i = 0; i < 3; ++i) CHECK(h.shot().at(5, 5) == px(color));
    }
    SUBCASE("textures: from the next frame on") {
        const auto one = [](std::uint8_t red) {
            return std::vector<std::byte>{std::byte{red}, std::byte{0}, std::byte{0}, std::byte{255}};
        };
        const wb::TextureId texture = h.ctx.createTexture({1, 1, wb::PixelFormat::RGBA8}, one(10));
        place(h.canvas->add<wb::Image>(texture, wb::Size{40, 40}), 0, 0, 40, 40);
        std::string when, what;
        const auto act = [&](const char* now) {
            if (when != now) return;
            when.clear();
            if (what == "update") h.ctx.updateTexture(texture, 0, 0, 1, 1, one(99));
            if (what == "destroy") h.ctx.destroyTexture(texture);
        };
        p.setScene(id, {.prepare = [&](VkExtent2D) { act("prepare"); },
                        .record =
                            [&](const SceneFrame& f) {
                                h.clear(f, color);
                                act("record");
                            }});
        SUBCASE("prepare") { when = "prepare"; }
        SUBCASE("record") { when = "record"; }
        const std::string at = when;
        what = "update";
        CHECK(h.shot().at(20, 20) == Px{10, 0, 0, 255});
        CHECK(h.shot().at(20, 20) == Px{99, 0, 0, 255});
        when = at;
        what = "destroy";
        CHECK(h.shot().at(20, 20) == Px{99, 0, 0, 255});
        CHECK(h.shot().at(20, 20) == px(color));
    }
    SUBCASE("what is refused") {
        // A cached layer that a trim inside the frame would take away.
        auto& layer = place(h.canvas->add<Fill>(), 0, 0, 40, 40);
        layer.color = {10, 20, 30, 255};
        layer.setEffects(wb::Effects{.isolate = true});
        int calls = 0;
        Frame frame;
        const auto refused = [&] {
            ++calls;
            CHECK(p.present(frame) == Status::Skipped);
            p.releaseDevice();
            CHECK_FALSE(p.recreate(h.dev, *h.renderer));
            CHECK(h.renderer->trimMemory() == 0);
            h.renderer->releaseDevice();
            CHECK_FALSE(h.renderer->deviceLost());
            std::string error;
            CHECK_FALSE(h.renderer->recreate(h.info(), &error));
            CHECK_FALSE(error.empty());
            CHECK_FALSE(h.dev.recreateDevice());
        };
        p.setScene(id, {.prepare = [&](VkExtent2D) { refused(); },
                        .record =
                            [&](const SceneFrame& f) {
                                refused();
                                h.clear(f, color);
                            }});
        for (int i = 0; i < 2; ++i) {
            frame = h.take();
            CHECK(p.present(frame) == Status::Presented);
            const Shot s = h.read(id);
            WB_CHECK_PX(s.at(20, 20), (Px{10, 20, 30, 255}), 1);
            CHECK(s.at(60, 60) == px(color));
        }
        CHECK(calls == 4);
        CHECK(p.stats().framesPresented == 2);
        CHECK(h.renderer->trimMemory() > 0);
    }
}

WB_VK_SCENE_CASE("vk scene: images go when the frames that used them are done") {
    // No frame is waited for in here: validation reports an image destroyed too early.
    Host h(setup);
    Presenter& p = *h.presenter;
    const WindowId id = h.main->id();
    const wb::Color color{70, 80, 90, 255};
    Terminal t(h.ctx, 40, 30, {10, 200, 30, 255});
    const auto scene = [&] {
        return Scene{.record = [&](const SceneFrame& f) {
            h.clear(f, color);
            h.showWorld(f, t.id);
        }};
    };
    p.setWorldScreen(*t.screen);
    p.setScene(id, scene());
    for (int i = 0; i < 24; ++i) {
        CAPTURE(i);
        t.fill->color.r = static_cast<std::uint8_t>(i);
        CHECK(h.frame() == Status::Presented);
        switch (i % 6) {
            case 0: p.setScene(id, scene()); break;
            case 1: t.screen->window().resize({static_cast<float>(41 + i), 30}); break;
            case 2: h.main->resize({static_cast<float>(100 + i), 80}); break;
            case 3:
                p.removeWorldScreen(t.id);
                p.setWorldScreen(*t.screen);
                break;
            case 4: p.setScene(id, {}); break;
            default: p.setScene(id, scene()); break;
        }
    }
    CHECK(h.shot().at(60, 60) == px(color));
}

WB_VK_SCENE_CASE("vk scene: a scene stays when the surface goes") {
    // An Android pause and return.
    Host h(setup);
    const WindowId id = h.main->id();
    const wb::Color color{70, 80, 90, 255};
    Terminal t(h.ctx, 40, 30, {10, 200, 30, 255});
    h.presenter->setWorldScreen(*t.screen);
    int recorded = 0, lost = 0;
    h.presenter->setScene(id, {.record =
                                   [&](const SceneFrame& f) {
                                       ++recorded;
                                       h.clear(f, color);
                                       h.showWorld(f, t.id);
                                   },
                               .deviceLost = [&] { ++lost; }});
    CHECK(h.shot().at(60, 60) == px(color));
    h.presenter->setPaused(true);
    h.presenter->surfaceLost();
    h.views.at(id)->surface.~HeadlessSurface();
    new (&h.views.at(id)->surface) vt::HeadlessSurface(h.dev);
    CHECK(h.frame() == Status::Skipped);
    REQUIRE(h.presenter->setSurface(h.view(id).surface.surface));
    h.presenter->setPaused(false);
    const Shot s = h.shot();
    CHECK(s.at(60, 60) == px(color));
    CHECK(s.at(5, 5) == Px{10, 200, 30, 255});
    CHECK(recorded == 2);
    CHECK(lost == 0);
}

WB_VK_SCENE_CASE("vk scene: HDR") {
    setup.hdr = true;
    std::string skipped;
    {
        Host h(setup);
        if (!h.presenter->hdrActive()) {
            skipped = "skipped: the surface offers no HDR format";
        } else {
            wb::Color color{255, 255, 255, 255};
            h.presenter->setScene(h.main->id(), h.plain(color));
            place(h.canvas->add<Fill>(), 0, 0, 20, 20).color = {255, 255, 255, 255};
            const auto at = [&](std::size_t x, std::size_t y) {
                CHECK(h.frame() == Status::Presented);
                h.presenter->waitIdle();
                const std::vector<std::uint8_t> bytes = h.view(h.main->id()).copy->read();
                std::array<std::uint16_t, 4> texel;
                std::memcpy(texel.data(), &bytes[(y * kW + x) * 8], 8);
                return std::array<float, 4>{half(texel[0]), half(texel[1]), half(texel[2]), half(texel[3])};
            };
            CHECK(at(60, 60)[0] == doctest::Approx(2.5f).epsilon(0.002));  // sdrWhiteScale
            CHECK(at(10, 10)[0] == doctest::Approx(2.5f).epsilon(0.002));  // as the UI's
            for (const std::uint8_t alpha : std::initializer_list<std::uint8_t>{255, 128, 0}) {
                CAPTURE(static_cast<int>(alpha));
                color = {200, 100, 30, alpha};
                const std::array<float, 4> got = at(60, 60);
                CHECK(got[0] == doctest::Approx(2.5f * toLinear(200)).epsilon(0.01));
                CHECK(got[1] == doctest::Approx(2.5f * toLinear(100)).epsilon(0.01));
                CHECK(got[2] == doctest::Approx(2.5f * toLinear(30)).epsilon(0.01));
                CHECK(got[3] == 1.f);
            }
        }
    }
    if (!skipped.empty()) vt::skipCase(skipped);
}

TEST_CASE("vk scene: opaque and in its colour on every target format") {
    // What no headless surface here has: the scene drawn, as into a swapchain image, into an image
    // of a float and of an sRGB format.
    if (!presents()) return;
    struct Format {
        VkFormat format;
        float white;
    };
    std::string skipped;
    {
        Host h;
        if (!h.setup.dynamic) skipped = "skipped: the device has no dynamic rendering";
        const WindowId id = h.main->id();
        for (const Format& to : {Format{VK_FORMAT_R16G16B16A16_SFLOAT, 2.5f}, Format{VK_FORMAT_R8G8B8A8_SRGB, 1.f},
                                 Format{VK_FORMAT_R8G8B8A8_UNORM, 1.f}}) {
            if (!skipped.empty()) break;
            CAPTURE(static_cast<int>(to.format));
            wb::vulkan::TargetDesc desc;
            desc.format = to.format;
            desc.sdrWhiteScale = to.white;
            std::string error;
            const std::optional<wb::vulkan::TargetId> target = h.renderer->addTarget(desc, &error);
            REQUIRE_MESSAGE(target.has_value(), error);
            const VkImage image = h.vk->makeImage(to.format, {kW, kH}, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
            VkImageView view = h.vk->viewOf(image, to.format);
            PresenterAccess::onDrawn(*h.presenter, [&](VkCommandBuffer cmd, VkImage) {
                const std::optional<wb::vulkan::detail::UnderImage> scene =
                    PresenterAccess::sceneImage(*h.presenter, id);
                REQUIRE(scene.has_value());
                h.transition(cmd, image, VK_IMAGE_LAYOUT_UNDEFINED, kAttachment);
                VkRenderingAttachmentInfo color{};
                color.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
                color.imageView = view;
                color.imageLayout = kAttachment;
                color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
                color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
                VkRenderingInfo ri{};
                ri.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
                ri.renderArea = {{0, 0}, {kW, kH}};
                ri.layerCount = 1;
                ri.colorAttachmentCount = 1;
                ri.pColorAttachments = &color;
                h.fns().vkCmdBeginRendering(cmd, &ri);
                CHECK(RendererAccess::impl(*h.renderer)
                          .drawUnder(*scene, cmd,
                                     RendererAccess::state(*h.renderer).targets[static_cast<std::size_t>(*target)],
                                     {kW, kH}, kIdentity, 0));
                h.fns().vkCmdEndRendering(cmd);
            });
            wb::Color color;
            h.presenter->setScene(id, h.plain(color));
            for (const std::uint8_t alpha : std::initializer_list<std::uint8_t>{255, 128, 0}) {
                CAPTURE(static_cast<int>(alpha));
                color = {200, 100, 30, alpha};
                h.presenter->waitIdle();
                CHECK(h.frame() == Status::Presented);
                h.presenter->waitIdle();
                const std::vector<std::uint8_t> bytes = h.vk->readback(image, to.format, {kW, kH}, kAttachment);
                const std::size_t at = 60 * kW + 60;
                if (to.format != VK_FORMAT_R16G16B16A16_SFLOAT) {
                    const Px got = Shot{bytes, kW}.at(60, 60);
                    WB_CHECK_PX(got, (Px{200, 100, 30, 255}), to.format == VK_FORMAT_R8G8B8A8_SRGB ? 1 : 0);
                    CHECK(Shot{bytes, kW}.at(0, 0) == got);
                    CHECK(Shot{bytes, kW}.at(kW - 1, 0) == got);
                    CHECK(Shot{bytes, kW}.at(0, kH - 1) == got);
                    CHECK(Shot{bytes, kW}.at(kW - 1, kH - 1) == got);
                    continue;
                }
                std::array<std::uint16_t, 4> texel;
                std::memcpy(texel.data(), &bytes[at * 8], 8);
                CHECK(half(texel[0]) == doctest::Approx(2.5f * toLinear(200)).epsilon(0.01));
                CHECK(half(texel[1]) == doctest::Approx(2.5f * toLinear(100)).epsilon(0.01));
                CHECK(half(texel[2]) == doctest::Approx(2.5f * toLinear(30)).epsilon(0.01));
                CHECK(half(texel[3]) == 1.f);
            }
        }
    }
    if (!skipped.empty()) vt::skipCase(skipped);
}

TEST_CASE("vk scene: a white scale that is no scale is 1 for the scene and the UI") {
    // As the case above, in a float image with the UI over the scene: drawn as the Presenter draws
    // them into a swapchain image.
    if (!presents()) return;
    std::string skipped;
    {
        Host h;
        if (!h.setup.dynamic) skipped = "skipped: the device has no dynamic rendering";
        const WindowId id = h.main->id();
        place(h.canvas->add<Fill>(), 0, 0, 20, 20).color = {255, 255, 255, 255};
        const wb::Color white{255, 255, 255, 255};
        std::uint32_t slot = 0;
        h.presenter->setScene(id, {.record = [&](const SceneFrame& f) {
            slot = f.slot;
            h.clear(f, white);
        }});
        constexpr VkFormat kFloat = VK_FORMAT_R16G16B16A16_SFLOAT;
        for (const float scale : {0.f, -1.f, std::numeric_limits<float>::quiet_NaN(),
                                  std::numeric_limits<float>::infinity()}) {
            if (!skipped.empty()) break;
            CAPTURE(scale);
            wb::vulkan::TargetDesc desc;
            desc.format = kFloat;
            desc.sdrWhiteScale = scale;
            std::string error;
            const std::optional<wb::vulkan::TargetId> target = h.renderer->addTarget(desc, &error);
            REQUIRE_MESSAGE(target.has_value(), error);
            const VkImage image = h.vk->makeImage(kFloat, {kW, kH}, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
            VkImageView view = h.vk->viewOf(image, kFloat);
            Frame frame;
            PresenterAccess::onDrawn(*h.presenter, [&](VkCommandBuffer cmd, VkImage) {
                const std::optional<wb::vulkan::detail::UnderImage> scene =
                    PresenterAccess::sceneImage(*h.presenter, id);
                REQUIRE(scene.has_value());
                h.transition(cmd, image, VK_IMAGE_LAYOUT_UNDEFINED, kAttachment);
                VkRenderingAttachmentInfo color{};
                color.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
                color.imageView = view;
                color.imageLayout = kAttachment;
                color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
                color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
                VkRenderingInfo ri{};
                ri.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
                ri.renderArea = {{0, 0}, {kW, kH}};
                ri.layerCount = 1;
                ri.colorAttachmentCount = 1;
                ri.pColorAttachments = &color;
                h.fns().vkCmdBeginRendering(cmd, &ri);
                CHECK(RendererAccess::impl(*h.renderer)
                          .drawUnder(*scene, cmd,
                                     RendererAccess::state(*h.renderer).targets[static_cast<std::size_t>(*target)],
                                     {kW, kH}, kIdentity, slot));
                CHECK(h.renderer->draw(frame, id, cmd, {*target, {kW, kH}, slot}));
                h.fns().vkCmdEndRendering(cmd);
            });
            const auto shown = [&] {
                frame = h.take();
                CHECK(h.presenter->present(frame) == Status::Presented);
                h.presenter->waitIdle();
                return h.vk->readback(image, kFloat, {kW, kH}, kAttachment);
            };
            const auto made = [&] {
                const Renderer::Stats& s = h.renderer->stats();
                return std::array<std::uint64_t, 10>{
                    s.pipelinesCreated,     s.samplersCreated,     s.imagesCreated,       s.buffersGrown,
                    s.descriptorPoolsCreated, s.renderPassesCreated, s.framebuffersCreated, s.layerTexturesCreated,
                    h.presenter->stats().swapchainsCreated, RendererAccess::state(*h.renderer).targets.size()};
            };
            shown();  // each slot's buffers grow to what the frame needs
            shown();
            const std::vector<std::uint8_t> first = shown();
            const auto before = made();
            const std::vector<std::uint8_t> second = shown();
            CHECK(made() == before);
            CHECK(first == second);
            for (const std::size_t at : {std::size_t{10}, std::size_t{60}}) {  // the UI, the scene
                CAPTURE(at);
                std::array<std::uint16_t, 4> texel;
                std::memcpy(texel.data(), &second[(at * kW + at) * 8], 8);
                for (std::size_t c = 0; c < 4; ++c) CHECK(half(texel[c]) == doctest::Approx(1.f).epsilon(0.002));
            }
        }
    }
    if (!skipped.empty()) vt::skipCase(skipped);
}

WB_VK_SCENE_CASE("vk scene: the pixels of SDL's renderer") {
    const vt::ParitySession session;  // skipped where two devices in one process do not work
    if (!session.run()) return;
    Host h(setup, session.dev);
    Pixels pixels(h);
    // The same window and world screen in a Context on SDL's renderer.
    const std::unique_ptr<wb::sdl3::Renderer> sdl = wb::sdl3::Renderer::createOwning({.debug = true});
    REQUIRE_MESSAGE(sdl != nullptr, SDL_GetError());
    vt::SdlReference reference(sdl->device());  // its targets and downloads only
    SDL_GPUTexture* const image = reference.makeTarget(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, {kW, kH});
    wb::Context other;
    other.setRenderer(sdl.get());
    wb::Window& window = other.createWindow(
        {.size{static_cast<float>(kW), static_cast<float>(kH)}, .clearBackground = true});
    wb::sdl3::detail::RendererAccess::standIn(*sdl, window.id(),
                                              {image, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, kW, kH, true, {0, 0, 0, 1}});
    const auto fill = [](wb::Canvas& canvas) {
        place(canvas.add<Fill>(), 70.25f, 6.5f, 90, 20).color = {250, 250, 1, 180};
        place(canvas.add<wb::Widget>(), 20, 10, 60, 50).setEffects(glass(4, {255, 0, 0, 60}));
        auto& round = place(canvas.add<Fill>(), 90, 50, 110, 70);
        round.color = {30, 60, 250, 255};
        wb::SpreadEffect glow;
        glow.kind = wb::SpreadKind::Glow;
        glow.radius = 5;
        glow.color = {0, 255, 0, 255};
        round.setEffects(wb::Effects{.spread = glow});
        place(canvas.add<wb::Widget>(), 85, 45, 125, 90).setEffects(glass(6));
    };
    fill(*h.canvas);
    fill(window.root().add<wb::Canvas>());
    Terminal mine(h.ctx, 64, 48, {}), theirs(other, 64, 48, {});
    for (const Terminal* t : {&mine, &theirs})
        place(t->screen->content().add<wb::Widget>(), 8, 8, 40, 30).setEffects(glass(3, {0, 0, 255, 90}));
    h.presenter->setWorldScreen(*mine.screen);
    sdl->setWorldScreen(*theirs.screen);

    const std::vector<std::uint8_t> under = positions({kW, kH});
    pixels.set(under);
    SDL_GPUTransferBufferCreateInfo bi{};
    bi.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    bi.size = static_cast<Uint32>(under.size());
    SDL_GPUTransferBuffer* const upload = SDL_CreateGPUTransferBuffer(sdl->device(), &bi);
    REQUIRE_MESSAGE(upload != nullptr, SDL_GetError());
    std::memcpy(SDL_MapGPUTransferBuffer(sdl->device(), upload, false), under.data(), under.size());
    SDL_UnmapGPUTransferBuffer(sdl->device(), upload);
    h.presenter->setScene(h.main->id(), {.record = [&](const SceneFrame& f) {
        pixels.copyTo(f);
        h.showWorld(f, mine.id);
    }});
    sdl->setScene(window.id(), {.record = [&](const wb::sdl3::SceneFrame& f) {
        SDL_GPUCopyPass* pass = SDL_BeginGPUCopyPass(f.cmd);
        SDL_GPUTextureTransferInfo from{};
        from.transfer_buffer = upload;
        SDL_GPUTextureRegion to{};
        to.texture = f.color;
        to.w = f.width;
        to.h = f.height;
        to.d = 1;
        SDL_UploadToGPUTexture(pass, &from, &to, false);
        SDL_EndGPUCopyPass(pass);
        SDL_GPUBlitInfo blit{};
        blit.source.texture = f.renderer.worldTexture(theirs.id);
        blit.source.w = blit.destination.w = 64;
        blit.source.h = blit.destination.h = 48;
        blit.destination.texture = f.color;
        blit.load_op = SDL_GPU_LOADOP_LOAD;
        blit.filter = SDL_GPU_FILTER_NEAREST;
        SDL_BlitGPUTexture(f.cmd, &blit);
    }});
    for (int i = 0; i < 3; ++i) {
        CAPTURE(i);
        mine.fill->color = theirs.fill->color = {static_cast<std::uint8_t>(40 + 80 * i), 200, 10, 255};
        const Shot got = h.shot();
        other.requestRedraw();
        other.update(0);
        other.render();
        const std::vector<std::uint8_t> want = reference.download(image, {kW, kH});
        const vt::PixelDiff d = vt::maxDiff(want, got.bytes, kW);
        CHECK_MESSAGE(d.diff <= 1, "SDL3 vs wb::vulkan: " << vt::str(d));
        CHECK(got.at(2, 2) == px(mine.fill->color));
        CHECK(got.at(120, 30) == Px{120, 30, 77, 255});
    }
    SDL_ReleaseGPUTransferBuffer(sdl->device(), upload);
    other.setRenderer(nullptr);
}

WB_VK_SCENE_CASE("vk scene: the callbacks go while the device exists") {
    Host h(setup);
    auto pixels = std::make_shared<Pixels>(h);  // validation reports it if it outlives the device
    pixels->set(positions({kW, kH}));
    const std::weak_ptr<Pixels> alive = pixels;
    bool told = false;
    h.presenter->setScene(h.main->id(), {.record = [pixels](const SceneFrame& f) { pixels->copyTo(f); },
                                         .deviceLost = [&told] { told = true; }});
    pixels.reset();
    CHECK(h.frame() == Status::Presented);
    h.presenter.reset();
    CHECK(alive.expired());
    CHECK_FALSE(told);
}

WB_VK_SCENE_CASE("vk scene: the UI painted on another thread") {
    // hasScene is asked while the render thread presents and changes the scenes. Run it under
    // ThreadSanitizer by hand: the suite is not built with it.
    Host h(setup);
    const WindowId id = h.main->id();
    const wb::Color color{70, 80, 90, 255};
    Terminal t(h.ctx, 40, 30, {10, 200, 30, 255});
    h.presenter->setWorldScreen(*t.screen);
    std::mutex mutex;
    Frame ready;
    std::atomic<bool> stop{false};
    std::atomic<int> painted{0};
    std::thread ui([&] {
        while (!stop.load()) {
            t.fill->color.r = static_cast<std::uint8_t>(painted.load());
            Frame f = h.take();
            const std::lock_guard lock(mutex);
            ready = std::move(f);
            painted.fetch_add(1);
        }
    });
    int shown = 0;
    while (shown < 60) {
        Frame f;
        {
            const std::lock_guard lock(mutex);
            f = std::move(ready);
        }
        if (f.empty()) {
            std::this_thread::yield();
            continue;
        }
        if (shown % 3 == 0) h.presenter->setScene(id, {});
        if (shown % 3 == 1) h.presenter->setScene(id, h.plain(color));
        if (shown % 3 == 2)
            h.presenter->setScene(id, {.record = [&](const SceneFrame& s) {
                h.clear(s, color);
                h.showWorld(s, t.id);
                h.presenter->setScene(id, h.plain(color));
            }});
        CHECK(h.presenter->present(f) == Status::Presented);
        ++shown;
    }
    stop.store(true);
    ui.join();
    h.presenter->setScene(id, h.plain(color));
    CHECK(h.shot().at(60, 60) == px(color));
}

TEST_CASE("vk scene: a steady frame allocates nothing") {
    if (!presents()) return;
    const auto steady = [](Device& dev, Setup setup) {
        Host h(setup, &dev);
        const Terminal t(h.ctx, 64, 48, {});
        h.presenter->setWorldScreen(*t.screen);
        const wb::Color color{70, 80, 90, 255};
        h.presenter->setScene(h.main->id(), {.prepare = [](VkExtent2D) {},
                                             .record =
                                                 [&](const SceneFrame& f) {
                                                     h.clear(f, color);
                                                     h.showWorld(f, t.id);
                                                 }});
        place(h.canvas->add<wb::Widget>(), 16, 12, 48, 36).setEffects(glass(2));
        const auto step = [&](int i) {
            t.fill->color = {static_cast<std::uint8_t>(i), 100, 50, 255};
            if (h.frame() != Status::Presented) FAIL_CHECK("frame " << i << " was not presented");
        };
        for (int i = 0; i < 30; ++i) step(i);
        const std::size_t before = wb::test::allocations();
        for (int i = 0; i < 100; ++i) step(i);
        return wb::test::allocations() - before;
    };
    const vt::AllocationDevice alloc(vt::surfaceExtensions());
    REQUIRE(alloc.dev != nullptr);
    for (const std::uint32_t frames : {1u, 2u, 3u}) {
        CAPTURE(frames);
        CHECK(steady(*alloc.dev, {true, frames}) == 0);
        CHECK(steady(*alloc.dev, {false, frames}) == 0);
    }
}
