// Device loss and recovery (Decisions "Device loss") and the surface lifecycle of a Presenter
// (Decisions "Android lifecycle"). The surface cases need VK_EXT_headless_surface, which the
// NVIDIA proprietary driver lacks: they run on RADV
// (VK_DRIVER_FILES=/usr/share/vulkan/icd.d/radeon_icd.json) or lavapipe.
//
// Cases that replace the shared device's VkDevice (Device::recreateDevice) leave device() on the
// new one; nothing made on the old one survives them.

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "renderer_detail.hpp"
#include "vk_support.hpp"
#include "widgetbox/widgetbox.hpp"
#if defined(WB_VK_HAS_TEXT) && WB_VK_HAS_TEXT
#include "widgetbox/text.hpp"
#endif

namespace vt = wb::vulkan::test;
using wb::vulkan::Frame;
using wb::vulkan::ImageTarget;
using wb::vulkan::Presenter;
using wb::vulkan::PresenterCreateInfo;
using wb::vulkan::Renderer;
using wb::vulkan::RendererCreateInfo;
using wb::vulkan::TargetDesc;
using wb::vulkan::TargetId;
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

constexpr VkFormat kUnorm = VK_FORMAT_R8G8B8A8_UNORM;
constexpr VkImageLayout kRead = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
constexpr VkExtent2D kSceneExtent{240, 160};
constexpr VkClearColorValue kGreen{{0, 1, 0, 1}};
constexpr VkClearColorValue kBlack{{0, 0, 0, 1}};
constexpr wb::WindowId kWindow{1};

// A host image (COLOR_ATTACHMENT for render to image, SAMPLED for an external, TRANSFER_DST for
// the test's clear) and its view, released with the fixture.
struct HostImage {
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkExtent2D extent{};
};

HostImage makeHostImage(vt::VkFixture& f, VkExtent2D extent) {
    HostImage h;
    h.image = f.makeImage(kUnorm, extent,
                          VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                              VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    h.view = f.viewOf(h.image, kUnorm);
    h.extent = extent;
    return h;
}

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

// Clears `h` (UNDEFINED) to `color` in its own submission and leaves it in SHADER_READ_ONLY_OPTIMAL
// (an external image's contents).
HostImage greenImage(vt::VkFixture& f, VkExtent2D extent = {16, 16}) {
    const HostImage h = makeHostImage(f, extent);
    const vt::DeviceFns& d = f.fns.device;
    VkCommandBuffer cmd = f.begin();
    const VkImageMemoryBarrier toDst = barrier(h.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                               0, VK_ACCESS_TRANSFER_WRITE_BIT);
    d.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                           nullptr, 1, &toDst);
    const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    d.vkCmdClearColorImage(cmd, h.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &kGreen, 1, &range);
    const VkImageMemoryBarrier toRead = barrier(h.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, kRead,
                                                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
    d.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr,
                           0, nullptr, 1, &toRead);
    f.submitAndWait(cmd);
    return h;
}

// A null-renderPass RGBA8 target for renderToImage.
TargetDesc imageDesc() {
    TargetDesc desc;
    desc.format = kUnorm;
    return desc;
}

// `info` with the one target imageTarget adds (recreate lists the host's added targets too).
RendererCreateInfo withImageTarget(RendererCreateInfo info) {
    info.targets.push_back(imageDesc());
    return info;
}

TargetId imageTarget(Renderer& r) {
    std::string error;
    const std::optional<TargetId> id = r.addTarget(imageDesc(), &error);
    REQUIRE_MESSAGE(id.has_value(), error);
    return *id;
}

ImageTarget imageInfo(TargetId target, const HostImage& h, std::uint32_t slot = 0) {
    ImageTarget t;
    t.target = target;
    t.image = h.image;
    t.view = h.view;
    t.extent = h.extent;
    t.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    t.newLayout = kRead;
    t.clear = true;
    t.clearColor = kBlack;
    t.slot = slot;
    return t;
}

// The scene's 8 x 8 RGBA8 texture: opaque red.
std::vector<std::byte> redPixels() {
    std::vector<std::byte> px(8 * 8 * 4);
    for (std::size_t i = 0; i < px.size(); i += 4) {
        px[i] = std::byte{255};
        px[i + 3] = std::byte{255};
    }
    return px;
}

// A 240 x 160 window: text (through wb::text when built), a Button, the 8 x 8 texture `image` and,
// when valid, the external `external`, each shown at 32 x 32.
wb::Window& buildScene(wb::Context& ctx, wb::TextureId image, wb::TextureId external) {
#if defined(WB_VK_HAS_TEXT) && WB_VK_HAS_TEXT
    wb::text::install(ctx);
#endif
    const wb::Size size{static_cast<float>(kSceneExtent.width), static_cast<float>(kSceneExtent.height)};
    wb::Window& w = ctx.createWindow({.size = size, .clearBackground = true});
    auto& panel = w.root().add<wb::Panel>();
    panel.add<wb::Label>("Score 42");
    panel.add<wb::Button>("OK");
    panel.add<wb::Image>(image, wb::Size{32, 32}).setFit(wb::ImageFit::Fill);
    if (external != wb::TextureId::Invalid) panel.add<wb::Image>(external, wb::Size{32, 32}).setFit(wb::ImageFit::Fill);
    return w;
}

// One Context frame (update, render, takeFrame) drawn into a fresh image with renderToImage in
// `slot`, waited and read back.
std::vector<std::uint8_t> renderWindow(Renderer& r, vt::VkFixture& f, wb::Context& ctx, wb::WindowId window,
                                       TargetId target, std::uint32_t slot = 0) {
    const HostImage out = makeHostImage(f, kSceneExtent);
    ctx.update(1.0 / 60);
    ctx.render();
    Frame frame = r.takeFrame();
    REQUIRE_FALSE(frame.empty());
    VkCommandBuffer cmd = f.begin();
    CHECK(r.prepare(frame, cmd, slot));
    CHECK(r.renderToImage(frame, window, cmd, imageInfo(target, out, slot)));
    f.submitAndWait(cmd);
    return f.readback(out.image, kUnorm, out.extent, kRead);
}

// Texels of a 4-byte RGBA image that are (nearly) pure red or pure green.
std::size_t countNear(const std::vector<std::uint8_t>& img, const vt::Px& want) {
    std::size_t n = 0;
    for (std::size_t i = 0; i + 3 < img.size(); i += 4) {
        const vt::Px p{img[i], img[i + 1], img[i + 2], img[i + 3]};
        n += vt::pxNear(p, want, 8);
    }
    return n;
}
constexpr vt::Px kRedPx{255, 0, 0, 255};
constexpr vt::Px kGreenPx{0, 255, 0, 255};

void checkSame(const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b, std::string_view tag) {
    REQUIRE(a.size() == b.size());
    const vt::PixelDiff d = vt::maxDiff(a, b, kSceneExtent.width);
    CHECK_MESSAGE(d.diff == 0, vt::str(d) << "; " << vt::dumpFailure(tag, a, b, kSceneExtent, false, vt::str(d)));
}

}  // namespace

TEST_CASE("an embedded host recovers from device loss and redraws the same pixels") {
    vt::ValidationScope validation;
    wb::vulkan::Device& dev = vt::device();
    std::string error;
    auto renderer = Renderer::create(dev.rendererInfo(2), &error);
    REQUIRE_MESSAGE(renderer != nullptr, error);
    const TargetId target = imageTarget(*renderer);
    wb::Context ctx;
    ctx.setRenderer(renderer.get());
    const wb::TextureId image = ctx.createTexture({8, 8, wb::PixelFormat::RGBA8}, redPixels());
    wb::TextureId external{};
    wb::WindowId window{};
    std::vector<std::uint8_t> a;
    std::uint64_t live = 0;
    {
        vt::VkFixture f(dev);
        const HostImage ext = greenImage(f);
        external = renderer->registerExternal(ctx, ext.view, kRead, 16, 16);
        window = buildScene(ctx, image, external).id();
        a = renderWindow(*renderer, f, ctx, window, target);
        CHECK(countNear(a, kRedPx) >= 32 * 32);
        CHECK(countNear(a, kGreenPx) >= 32 * 32);
        live = renderer->stats().imagesLive;
        CHECK(live == RendererAccess::state(*renderer).textures.size());

        // The host saw VK_ERROR_DEVICE_LOST from a submit of its own.
        renderer->setDeviceLost();
        CHECK(renderer->deviceLost());
        ctx.deviceLost();
        renderer->releaseDevice();
        renderer->releaseDevice();  // idempotent
        CHECK(renderer->deviceLost());
        CHECK(renderer->stats().imagesLive == 0);
        CHECK_FALSE(renderer->hasTexture(image));
    }  // the host's own objects go before its device is replaced
    REQUIRE_MESSAGE(dev.recreateDevice(&error), error);
    REQUIRE_MESSAGE(renderer->recreate(withImageTarget(dev.rendererInfo(2)), &error), error);
    CHECK_FALSE(renderer->deviceLost());
    CHECK_FALSE(renderer->hasExternalTexture(external));
    ctx.resume();

    vt::VkFixture f(dev);
    const HostImage ext = greenImage(f);
    renderer->setExternalTexture(external, ext.view, kRead);
    const std::vector<std::uint8_t> b = renderWindow(*renderer, f, ctx, window, target);
    checkSame(a, b, "embedded-recovery");
    CHECK(renderer->hasExternalTexture(external));
    CHECK(renderer->hasTexture(image));
    // The Context's registry textures (its built-in white, the image and any text atlas pages);
    // the external is not a renderer image and the fallback white is not counted.
    CHECK(renderer->stats().imagesLive == live);
    CHECK(renderer->stats().imagesLive == RendererAccess::state(*renderer).textures.size());
}

TEST_CASE("recreateDevice refuses while a child still holds objects") {
    vt::ValidationScope validation;
    wb::vulkan::Device& dev = vt::device();
    std::string error;
    auto renderer = Renderer::create(dev.rendererInfo(2), &error);
    REQUIRE_MESSAGE(renderer != nullptr, error);
    const VkDevice before = dev.device();
    CHECK_FALSE(dev.recreateDevice(&error));
    CHECK_FALSE(error.empty());
    MESSAGE(error);
    CHECK(dev.device() == before);
    {
        // The old device is intact: the renderer still records and the host still submits.
        vt::VkFixture f(dev);
        const TargetId target = imageTarget(*renderer);
        const HostImage out = makeHostImage(f, {64, 64});
        wb::DrawList dl;
        wb::Painter(dl, 1, {0, 0, 64, 64}).fillRect({0, 0, 64, 64}, {255, 0, 0, 255});
        const wb::FrameOutput fo{kWindow, {64, 64}, 1, &dl};
        renderer->render({&fo, 1});
        Frame frame = renderer->takeFrame();
        VkCommandBuffer cmd = f.begin();
        CHECK(renderer->prepare(frame, cmd, 0));
        CHECK(renderer->renderToImage(frame, kWindow, cmd, imageInfo(target, out)));
        f.submitAndWait(cmd);
        CHECK(countNear(f.readback(out.image, kUnorm, out.extent, kRead), kRedPx) == 64 * 64);
    }
    renderer->releaseDevice();
    error.clear();
    REQUIRE_MESSAGE(dev.recreateDevice(&error), error);
    CHECK(error.empty());
    CHECK(renderer->recreate(withImageTarget(dev.rendererInfo(2)), &error));
}

TEST_CASE("recreate keeps target ids and rejects mismatched targets") {
    vt::RenderFixture f;
    const VkRenderPass pass = f.renderPass(kUnorm);
    std::vector<TargetDesc> declared(2);
    declared[0].format = kUnorm;
    declared[0].renderPass = pass;
    declared[1].format = VK_FORMAT_B8G8R8A8_UNORM;  // null render pass
    f.makeRenderer([&](RendererCreateInfo& info) { info.targets = declared; });
    const TargetId added = imageTarget(*f.renderer);
    CHECK(added == TargetId{2});
    // A target the host adds with its own render pass: on recreate it is listed with the pass on
    // the new device (here the same one) and rebuilt under its id.
    TargetDesc hostPass;
    hostPass.format = kUnorm;
    hostPass.renderPass = pass;
    std::string error;
    const std::optional<TargetId> addedWithPass = f.renderer->addTarget(hostPass, &error);
    REQUIRE_MESSAGE(addedWithPass.has_value(), error);
    CHECK(*addedWithPass == TargetId{3});

    // Draws `target` (declared with `pass`) into a fresh 64 x 64 RGBA8 target: a red frame.
    auto drawRed = [&](TargetId t) {
        wb::DrawList dl;
        wb::Painter(dl, 1, {0, 0, 64, 64}).fillRect({0, 0, 64, 64}, {255, 0, 0, 255});
        const wb::FrameOutput fo = vt::RenderFixture::frame(dl);
        f.renderer->render({&fo, 1});
        Frame frame = f.renderer->takeFrame();
        const vt::HostTarget host = f.makeTarget();
        VkCommandBuffer cmd = f.begin();
        CHECK(f.renderer->prepare(frame, cmd, 0));
        f.beginPass(cmd, host, vt::Mode::RenderPass);
        const bool drawn = f.renderer->draw(frame, kWindow, cmd, {t, host.extent, 0});
        f.endPass(cmd, vt::Mode::RenderPass);
        vt::Submitted s = f.submit(cmd);
        f.wait(s);
        const std::vector<std::uint8_t> img = f.read(host);
        return drawn && countNear(img, kRedPx) == 64 * 64;
    };
    CHECK(drawRed(TargetId{0}));
    CHECK(drawRed(TargetId{3}));
    const std::uint64_t pipelines = f.renderer->stats().pipelinesCreated;

    RendererCreateInfo info = f.dev.rendererInfo(2);
    info.targets = declared;
    info.targets.push_back(imageDesc());
    info.targets.push_back(hostPass);
    SUBCASE("the same targets") {
        REQUIRE_MESSAGE(f.renderer->recreate(info, &error), error);
        // Every target is rebuilt under its id: the two declared at create and the two added.
        CHECK(f.renderer->stats().pipelinesCreated == pipelines + vt::kSetupPipelines + 4 * vt::kPipelinesPerTarget);
        CHECK(drawRed(TargetId{0}));
        CHECK(drawRed(TargetId{3}));
        const std::optional<TargetId> next = f.renderer->addTarget(declared[1], &error);
        CHECK(next == TargetId{4});
    }
    SUBCASE("an added target left out") {
        info.targets.pop_back();
        CHECK_FALSE(f.renderer->recreate(info, &error));
    }
    SUBCASE("an added target with a null render pass where it had one") {
        info.targets.back().renderPass = VK_NULL_HANDLE;
        CHECK_FALSE(f.renderer->recreate(info, &error));
    }
    SUBCASE("a different format") {
        info.targets[1].format = VK_FORMAT_R8G8B8A8_SRGB;
        CHECK_FALSE(f.renderer->recreate(info, &error));
    }
    SUBCASE("only the targets declared at create") {
        info.targets.resize(2);
        CHECK_FALSE(f.renderer->recreate(info, &error));
    }
    SUBCASE("a render pass where a null one was declared") {
        info.targets[1].renderPass = pass;
        info.targets[1].format = kUnorm;
        CHECK_FALSE(f.renderer->recreate(info, &error));
    }
    if (f.renderer->stats().pipelinesCreated == pipelines) {
        // A refused recreate destroys nothing: the renderer still draws on its device.
        CHECK_FALSE(error.empty());
        MESSAGE(error);
        CHECK_FALSE(f.renderer->deviceLost());
        CHECK(drawRed(TargetId{0}));
        CHECK(drawRed(TargetId{3}));
    }
}

TEST_CASE("recreate takes the same target with a white scale that is no scale") {
    // NaN is unequal to itself, and the declaration is compared with the host's.
    constexpr float kNan = std::numeric_limits<float>::quiet_NaN();
    vt::RenderFixture f;
    TargetDesc desc;
    desc.format = VK_FORMAT_R16G16B16A16_SFLOAT;
    desc.renderPass = f.renderPass(desc.format);
    for (const float scale : {0.f, -1.f, kNan, std::numeric_limits<float>::infinity()}) {
        CAPTURE(scale);
        desc.sdrWhiteScale = scale;
        f.makeRenderer([&](RendererCreateInfo& info) { info.targets = {desc}; });
        RendererCreateInfo info = f.dev.rendererInfo(2);
        info.targets = {desc};
        std::string error;
        CHECK_MESSAGE(f.renderer->recreate(info, &error), error);
        // A usable scale is still another declaration.
        info.targets[0].sdrWhiteScale = 2.5f;
        CHECK_FALSE(f.renderer->recreate(info, &error));
    }
}

TEST_CASE("a loss between prepare and draw records nothing more") {
    vt::RenderFixture f;
    const TargetId image = imageTarget(*f.renderer);
    const HostImage out = makeHostImage(f, {64, 64});
    wb::DrawList dl;
    wb::Painter(dl, 1, {0, 0, 64, 64}).fillRect({0, 0, 64, 64}, {255, 0, 0, 255});
    const wb::FrameOutput fo = vt::RenderFixture::frame(dl);
    f.renderer->render({&fo, 1});
    Frame frame = f.renderer->takeFrame();
    const vt::HostTarget host = f.makeTarget();
    const TargetId target = f.target(kUnorm, vt::Mode::RenderPass);  // addTarget refuses once lost
    VkCommandBuffer cmd = f.begin();
    CHECK(f.renderer->prepare(frame, cmd, 0));
    const std::uint64_t draws = f.renderer->stats().drawCalls;
    f.renderer->setDeviceLost();
    CHECK(f.renderer->deviceLost());
    CHECK_FALSE(f.renderer->prepare(frame, cmd, 0));
    f.beginPass(cmd, host, vt::Mode::RenderPass);
    CHECK_FALSE(f.renderer->draw(frame, kWindow, cmd, {target, host.extent, 0}));
    f.endPass(cmd, vt::Mode::RenderPass);
    CHECK_FALSE(f.renderer->renderToImage(frame, kWindow, cmd, imageInfo(image, out)));
    CHECK(f.renderer->stats().drawCalls == draws);
    vt::Submitted s = f.submit(cmd);
    f.wait(s);
}

TEST_CASE("a failed recreate leaves the renderer failed and a later recreate succeeds") {
    vt::RenderFixture f;
    const TargetId target = imageTarget(*f.renderer);
    wb::Context ctx;
    ctx.setRenderer(f.renderer.get());
    const wb::TextureId image = ctx.createTexture({8, 8, wb::PixelFormat::RGBA8}, redPixels());
    const wb::WindowId window = buildScene(ctx, image, wb::TextureId::Invalid).id();
    CHECK(countNear(renderWindow(*f.renderer, f, ctx, window, target), kRedPx) >= 32 * 32);

    f.renderer->setDeviceLost();
    ctx.deviceLost();
    RendererAccess::injectRecreateFailure(*f.renderer);
    std::string error;
    CHECK_FALSE(f.renderer->recreate(withImageTarget(f.dev.rendererInfo(2)), &error));
    CHECK_FALSE(error.empty());
    MESSAGE(error);
    CHECK(f.renderer->deviceLost());
    CHECK_FALSE(f.renderer->hasTexture(image));
    wb::DrawList dl;
    wb::Painter(dl, 1, {0, 0, 64, 64}).fillRect({0, 0, 64, 64}, {255, 0, 0, 255});
    const wb::FrameOutput fo = vt::RenderFixture::frame(dl);
    f.renderer->render({&fo, 1});
    Frame frame = f.renderer->takeFrame();
    {
        VkCommandBuffer cmd = f.begin();
        CHECK_FALSE(f.renderer->prepare(frame, cmd, 0));
        f.submitAndWait(cmd);
    }

    REQUIRE_MESSAGE(f.renderer->recreate(withImageTarget(f.dev.rendererInfo(2)), &error), error);
    CHECK_FALSE(f.renderer->deviceLost());
    ctx.resume();
    CHECK(countNear(renderWindow(*f.renderer, f, ctx, window, target), kRedPx) >= 32 * 32);
    CHECK(f.renderer->hasTexture(image));
}

TEST_CASE("addTarget on a released or failed renderer is refused until a recreate succeeds") {
    vt::RenderFixture f;
    SUBCASE("after releaseDevice") { f.renderer->releaseDevice(); }
    SUBCASE("after a failed recreate") {
        f.renderer->setDeviceLost();
        RendererAccess::injectRecreateFailure(*f.renderer);
        CHECK_FALSE(f.renderer->recreate(f.dev.rendererInfo(2)));
    }
    TargetDesc desc;
    desc.format = kUnorm;
    const std::uint64_t pipelines = f.renderer->stats().pipelinesCreated;
    std::string error;
    CHECK_FALSE(f.renderer->addTarget(desc, &error).has_value());
    CHECK_MESSAGE(error.find("lost") != std::string::npos, error);
    CHECK(f.renderer->stats().pipelinesCreated == pipelines);
    REQUIRE_MESSAGE(f.renderer->recreate(f.dev.rendererInfo(2), &error), error);
    const std::optional<TargetId> id = f.renderer->addTarget(desc, &error);
    REQUIRE_MESSAGE(id.has_value(), error);
    CHECK(*id == TargetId{0});
}

TEST_CASE("frames taken before recreate are refused") {
    vt::RenderFixture f;
    RendererCreateInfo info = f.dev.rendererInfo(2);
    info.targets.resize(1);
    info.targets[0].format = kUnorm;
    info.targets[0].renderPass = f.renderPass(kUnorm);
    f.makeRenderer([&](RendererCreateInfo& i) { i.targets = info.targets; });
    const TargetId target{0};
    wb::DrawList dl;
    wb::Painter(dl, 1, {0, 0, 64, 64}).fillRect({0, 0, 64, 64}, {255, 0, 0, 255});
    const wb::FrameOutput fo = vt::RenderFixture::frame(dl);
    f.renderer->render({&fo, 1});
    Frame old = f.renderer->takeFrame();
    std::string error;
    REQUIRE_MESSAGE(f.renderer->recreate(info, &error), error);

    const vt::HostTarget host = f.makeTarget();
    VkCommandBuffer cmd = f.begin();
    CHECK_FALSE(f.renderer->prepare(old, cmd, 0));
    f.renderer->render({&fo, 1});
    Frame fresh = f.renderer->takeFrame();
    CHECK(fresh.number() > old.number());
    CHECK(f.renderer->prepare(fresh, cmd, 0));
    f.beginPass(cmd, host, vt::Mode::RenderPass);
    CHECK_FALSE(f.renderer->draw(old, kWindow, cmd, {target, host.extent, 0}));
    CHECK(f.renderer->draw(fresh, kWindow, cmd, {target, host.extent, 0}));
    f.endPass(cmd, vt::Mode::RenderPass);
    vt::Submitted s = f.submit(cmd);
    f.wait(s);
    CHECK(countNear(f.read(host), kRedPx) == 64 * 64);
}

TEST_CASE("external ids are skipped after recreate until rebound") {
    // With the renderer's own render pass, render to image also caches a framebuffer, which
    // recreate must forget with the externals (the render pass it was made for is rebuilt).
    bool dynamic = true;
    SUBCASE("dynamic rendering") { dynamic = true; }
    SUBCASE("own render pass") { dynamic = false; }
    vt::RenderFixture f;
    if (dynamic && !f.dev.dynamicRendering()) return;
    RendererCreateInfo info = withImageTarget(f.dev.rendererInfo(2));
    info.dynamicRendering = info.dynamicRendering && dynamic;
    if (!dynamic) f.makeRenderer([](RendererCreateInfo& i) { i.dynamicRendering = false; });
    const TargetId target = imageTarget(*f.renderer);
    const HostImage ext = greenImage(f);
    const HostImage out = makeHostImage(f, {64, 64});
    constexpr wb::TextureId kExternal{7};
    wb::DrawList dl;
    wb::Painter(dl, 1, {0, 0, 64, 64}).image(kExternal, {0, 0, 64, 64}, {0, 0, 1, 1});
    const wb::FrameOutput fo = vt::RenderFixture::frame(dl);
    auto draw = [&] {
        f.renderer->render({&fo, 1});
        Frame frame = f.renderer->takeFrame();
        VkCommandBuffer cmd = f.begin();
        CHECK(f.renderer->prepare(frame, cmd, 0));
        CHECK(f.renderer->renderToImage(frame, kWindow, cmd, imageInfo(target, out)));
        f.submitAndWait(cmd);
        return countNear(f.readback(out.image, kUnorm, out.extent, kRead), kGreenPx);
    };
    f.renderer->setExternalTexture(kExternal, ext.view, kRead);
    CHECK(draw() == 64 * 64);
    CHECK(f.renderer->hasExternalTexture(kExternal));
    const std::uint64_t framebuffers = f.renderer->stats().framebuffersCreated;
    CHECK(RendererAccess::state(*f.renderer).framebuffers.size() == (dynamic ? 0u : 1u));

    std::string error;
    REQUIRE_MESSAGE(f.renderer->recreate(info, &error), error);
    CHECK_FALSE(f.renderer->hasExternalTexture(kExternal));
    CHECK(RendererAccess::state(*f.renderer).externals.empty());
    CHECK(RendererAccess::state(*f.renderer).framebuffers.empty());
    CHECK(draw() == 0);  // skipped: the black clear shows
    CHECK_FALSE(f.renderer->hasExternalTexture(kExternal));
    CHECK(f.renderer->stats().framebuffersCreated == framebuffers + (dynamic ? 0u : 1u));

    f.renderer->setExternalTexture(kExternal, ext.view, kRead);
    CHECK(draw() == 64 * 64);
    CHECK(f.renderer->hasExternalTexture(kExternal));
}

TEST_CASE("destroying a renderer and a Context after device loss is validation clean") {
    bool rendererFirst = true;
    SUBCASE("the renderer first") { rendererFirst = true; }
    SUBCASE("the Context first") { rendererFirst = false; }
    vt::ValidationScope validation;
    wb::vulkan::Device& dev = vt::device();
    std::string error;
    auto renderer = Renderer::create(dev.rendererInfo(2), &error);
    REQUIRE_MESSAGE(renderer != nullptr, error);
    auto ctx = std::make_unique<wb::Context>();
    ctx->setRenderer(renderer.get());
    const wb::TextureId image = ctx->createTexture({8, 8, wb::PixelFormat::RGBA8}, redPixels());
    const wb::WindowId window = buildScene(*ctx, image, wb::TextureId::Invalid).id();
    {
        vt::VkFixture f(dev);
        CHECK(countNear(renderWindow(*renderer, f, *ctx, window, imageTarget(*renderer)), kRedPx) >= 32 * 32);
    }
    DeviceAccess::injectDeviceLost(dev);
    CHECK(dev.lost());
    CHECK_FALSE(dev.waitIdle());
    renderer->setDeviceLost();
    ctx->deviceLost();
    if (rendererFirst) {
        renderer.reset();
        ctx.reset();
    } else {
        ctx.reset();
        renderer.reset();
    }
    // The lost VkDevice is destroyed (and a new one made): nothing may be left on it.
    REQUIRE_MESSAGE(dev.recreateDevice(&error), error);
    CHECK_FALSE(dev.lost());
    CHECK(dev.waitIdle());
}

namespace {

// A Context scene presented through a Renderer and a Presenter on a headless surface of
// device(), with a render-to-image target for readback. Nothing is built when the surface is
// skipped (run() is false then).
struct LifecycleFixture {
    vt::ValidationScope validation;
    wb::vulkan::Device& dev = vt::device();
    vt::HeadlessSurface surface{dev};
    std::unique_ptr<Renderer> renderer;
    wb::Context ctx;
    TargetId target{};
    wb::TextureId image{};
    wb::WindowId window{};
    std::unique_ptr<Presenter> presenter;

    explicit LifecycleFixture(bool dynamicRendering = true) {
        if (!surface.skipped.empty()) return;
        std::string error;
        RendererCreateInfo ri = dev.rendererInfo(2);
        ri.dynamicRendering = ri.dynamicRendering && dynamicRendering;
        renderer = Renderer::create(ri, &error);
        REQUIRE_MESSAGE(renderer != nullptr, error);
        target = imageTarget(*renderer);
        ctx.setRenderer(renderer.get());
        image = ctx.createTexture({8, 8, wb::PixelFormat::RGBA8}, redPixels());
    }
    ~LifecycleFixture() {
        presenter.reset();
        ctx.setRenderer(nullptr);
    }
    LifecycleFixture(const LifecycleFixture&) = delete;
    LifecycleFixture& operator=(const LifecycleFixture&) = delete;

    bool run() const { return surface.run(); }

    void present(VkSurfaceKHR s) {
        PresenterCreateInfo pi;
        pi.surface = s;
        pi.window = window;
        pi.extent = kSceneExtent;
        std::string error;
        presenter = Presenter::create(dev, *renderer, pi, &error);
        REQUIRE_MESSAGE(presenter != nullptr, error);
    }

    Status frame() {
        ctx.update(1.0 / 60);
        ctx.render();
        Frame f = renderer->takeFrame();
        return presenter->present(f);
    }
};

}  // namespace

TEST_CASE("an injected device loss is recovered and redraws the same pixels") {
    bool dynamic = true;
    SUBCASE("dynamic rendering") { dynamic = true; }
    SUBCASE("render pass") { dynamic = false; }
    LifecycleFixture lf(dynamic);
    if (!lf.run()) return;
    if (dynamic && !lf.dev.dynamicRendering()) return;  // the render-pass subcase covers this device
    Renderer& r = *lf.renderer;
    wb::TextureId external{};
    std::vector<std::uint8_t> a;
    std::uint64_t live = 0;
    std::string error;
    {
        vt::VkFixture f(lf.dev);
        const HostImage ext = greenImage(f);
        external = r.registerExternal(lf.ctx, ext.view, kRead, 16, 16);
        lf.window = buildScene(lf.ctx, lf.image, external).id();
        lf.present(lf.surface.surface);
        CHECK(lf.frame() == Status::Presented);
        CHECK(lf.frame() == Status::Presented);
        lf.presenter->waitIdle();
        a = renderWindow(r, f, lf.ctx, lf.window, lf.target);
        CHECK(countNear(a, kRedPx) >= 32 * 32);
        CHECK(countNear(a, kGreenPx) >= 32 * 32);
        live = r.stats().imagesLive;

        DeviceAccess::injectDeviceLost(lf.dev);
        CHECK(lf.frame() == Status::DeviceLost);
        CHECK(r.deviceLost());
        CHECK(lf.frame() == Status::DeviceLost);
        // Without the releaseDevice calls the device stays as it is.
        const VkDevice before = lf.dev.device();
        CHECK_FALSE(lf.dev.recreateDevice(&error));
        CHECK_FALSE(error.empty());
        CHECK(lf.dev.device() == before);
    }  // the host's own objects go before the device is replaced

    // Decisions "Device loss", standalone.
    lf.ctx.deviceLost();
    lf.presenter->releaseDevice();
    lf.presenter->releaseDevice();  // idempotent
    error.clear();
    CHECK_FALSE(lf.dev.recreateDevice(&error));  // the renderer still holds objects
    CHECK_FALSE(error.empty());
    r.releaseDevice();
    REQUIRE_MESSAGE(lf.dev.recreateDevice(&error), error);
    CHECK_FALSE(lf.dev.lost());
    // The Presenter's target is its own: info.targets lists only the host's image target.
    REQUIRE_MESSAGE(r.recreate(withImageTarget(lf.dev.rendererInfo(2)), &error), error);
    REQUIRE(lf.presenter->recreate(lf.dev, r));
    lf.ctx.resume();

    vt::VkFixture f(lf.dev);
    const HostImage ext = greenImage(f);
    r.setExternalTexture(external, ext.view, kRead);
    CHECK(lf.frame() == Status::Presented);
    CHECK(lf.frame() == Status::Presented);
    lf.presenter->waitIdle();
    const std::vector<std::uint8_t> b = renderWindow(r, f, lf.ctx, lf.window, lf.target);
    checkSame(a, b, dynamic ? "standalone-recovery-dynamic" : "standalone-recovery-pass");
    CHECK(r.stats().imagesLive == live);
    CHECK(r.stats().imagesLive == RendererAccess::state(r).textures.size());
    CHECK(lf.frame() == Status::Presented);
    lf.presenter->waitIdle();
}

TEST_CASE("a destroyed Presenter's render-pass targets are never rebuilt") {
    LifecycleFixture lf(false);
    if (!lf.run()) return;
    lf.window = buildScene(lf.ctx, lf.image, wb::TextureId::Invalid).id();
    lf.present(lf.surface.surface);
    CHECK(lf.frame() == Status::Presented);
    REQUIRE(lf.presenter->target().has_value());
    const TargetId presented = *lf.presenter->target();
    lf.presenter.reset();  // destroys the render pass the target was declared with
    const auto& targets = RendererAccess::state(*lf.renderer).targets;
    REQUIRE(static_cast<std::size_t>(presented) < targets.size());
    CHECK(targets[static_cast<std::size_t>(presented)].pipeline == VK_NULL_HANDLE);
    std::string error;
    // Rebuilding from the destroyed render pass would be a validation error (or a crash).
    lf.ctx.deviceLost();
    REQUIRE_MESSAGE(lf.renderer->recreate(withImageTarget(lf.dev.rendererInfo(2)), &error), error);
    CHECK(targets[static_cast<std::size_t>(presented)].pipeline == VK_NULL_HANDLE);
    lf.ctx.resume();
    vt::VkFixture f(lf.dev);
    CHECK(countNear(renderWindow(*lf.renderer, f, lf.ctx, lf.window, lf.target), kRedPx) >= 32 * 32);
    // A new Presenter declares its own target again.
    lf.present(lf.surface.surface);
    CHECK(lf.frame() == Status::Presented);
    lf.presenter->waitIdle();
}

TEST_CASE("a destroyed Presenter's targets are retired under dynamic rendering too") {
    LifecycleFixture lf;
    if (!lf.run()) return;
    if (!lf.dev.dynamicRendering()) {
        MESSAGE("the device has no dynamic rendering: covered by the render-pass case");
        return;
    }
    lf.window = buildScene(lf.ctx, lf.image, wb::TextureId::Invalid).id();
    for (int i = 0; i < 3; ++i) {
        lf.present(lf.surface.surface);
        CHECK(lf.frame() == Status::Presented);
        lf.presenter.reset();
    }
    const std::uint64_t pipelines = lf.renderer->stats().pipelinesCreated;
    std::string error;
    lf.ctx.deviceLost();
    REQUIRE_MESSAGE(lf.renderer->recreate(withImageTarget(lf.dev.rendererInfo(2)), &error), error);
    // Only the host's render-to-image target: no orphan pipeline per destroyed Presenter.
    CHECK(lf.renderer->stats().pipelinesCreated == pipelines + vt::kSetupPipelines + vt::kPipelinesPerTarget);
    lf.ctx.resume();
    vt::VkFixture f(lf.dev);
    CHECK(countNear(renderWindow(*lf.renderer, f, lf.ctx, lf.window, lf.target), kRedPx) >= 32 * 32);
}

TEST_CASE("surfaceLost and setSurface resume presenting without re-creating any texture") {
    LifecycleFixture lf;
    if (!lf.run()) return;
    lf.window = buildScene(lf.ctx, lf.image, wb::TextureId::Invalid).id();
    lf.present(lf.surface.surface);
    CHECK(lf.frame() == Status::Presented);
    CHECK(lf.frame() == Status::Presented);
    const std::uint64_t images = lf.renderer->stats().imagesCreated;
    const std::uint64_t pipelines = lf.renderer->stats().pipelinesCreated;
    const std::uint64_t swapchains = lf.presenter->stats().swapchainsCreated;

    // Decisions "Android lifecycle": entering the background ...
    lf.presenter->setPaused(true);
    lf.ctx.suspend();
    lf.presenter->surfaceLost();
    lf.dev.destroySurface(lf.surface.release());
    CHECK(lf.frame() == Status::Skipped);
    // ... and returning.
    vt::HeadlessSurface next(lf.dev);
    REQUIRE(next.surface != VK_NULL_HANDLE);
    CHECK(lf.presenter->setSurface(next.surface));
    lf.presenter->setPaused(false);
    lf.ctx.resume();
    CHECK(lf.frame() == Status::Presented);
    CHECK(lf.frame() == Status::Presented);
    CHECK(lf.renderer->stats().imagesCreated == images);
    CHECK(lf.renderer->stats().pipelinesCreated == pipelines);
    CHECK(lf.presenter->stats().swapchainsCreated == swapchains + 1);
    lf.presenter->waitIdle();
    lf.presenter.reset();  // before `next` destroys its surface
}

TEST_CASE("Presenter::target is empty while there is no swapchain") {
    LifecycleFixture lf;
    if (!lf.run()) return;
    lf.window = buildScene(lf.ctx, lf.image, wb::TextureId::Invalid).id();
    lf.present(lf.surface.surface);
    CHECK(lf.frame() == Status::Presented);
    const std::optional<TargetId> presented = lf.presenter->target();
    REQUIRE(presented.has_value());
    CHECK(*presented != lf.target);  // its own, not the host's TargetId{0}
    lf.presenter->surfaceLost();
    CHECK_FALSE(lf.presenter->target().has_value());
    CHECK(lf.presenter->setSurface(lf.surface.surface));
    CHECK(lf.presenter->target() == presented);
    CHECK(lf.frame() == Status::Presented);
    lf.presenter->waitIdle();
}

TEST_CASE("a texture created while suspended appears after resume") {
    LifecycleFixture lf;
    if (!lf.run()) return;
    lf.window = buildScene(lf.ctx, lf.image, wb::TextureId::Invalid).id();
    lf.present(lf.surface.surface);
    CHECK(lf.frame() == Status::Presented);
    lf.presenter->setPaused(true);
    lf.ctx.suspend();
    lf.presenter->surfaceLost();
    std::vector<std::byte> green(8 * 8 * 4);
    for (std::size_t i = 0; i < green.size(); i += 4) {
        green[i + 1] = std::byte{255};
        green[i + 3] = std::byte{255};
    }
    const wb::TextureId late = lf.ctx.createTexture({8, 8, wb::PixelFormat::RGBA8}, green);
    lf.ctx.windows().back()->root().children().front()->add<wb::Image>(late, wb::Size{32, 32}).setFit(
        wb::ImageFit::Fill);
    CHECK(lf.frame() == Status::Skipped);
    CHECK_FALSE(lf.renderer->hasTexture(late));
    CHECK(lf.presenter->setSurface(lf.surface.surface));
    lf.presenter->setPaused(false);
    lf.ctx.resume();
    CHECK(lf.frame() == Status::Presented);
    CHECK(lf.renderer->hasTexture(late));
    lf.presenter->waitIdle();
    vt::VkFixture f(lf.dev);
    CHECK(countNear(renderWindow(*lf.renderer, f, lf.ctx, lf.window, lf.target), kGreenPx) >= 32 * 32);
}

TEST_CASE("present after surfaceLost skips") {
    LifecycleFixture lf;
    if (!lf.run()) return;
    lf.window = buildScene(lf.ctx, lf.image, wb::TextureId::Invalid).id();
    lf.present(lf.surface.surface);
    for (int i = 0; i < 3; ++i) CHECK(lf.frame() == Status::Presented);
    lf.presenter->surfaceLost();
    const std::uint64_t waits = lf.presenter->stats().fenceWaits;
    const std::uint64_t presented = lf.presenter->stats().framesPresented;
    for (int i = 0; i < 3; ++i) CHECK(lf.frame() == Status::Skipped);
    CHECK(lf.presenter->stats().fenceWaits == waits);
    CHECK(lf.presenter->stats().framesPresented == presented);
    lf.presenter->resize(kSceneExtent);  // no surface: still nothing to recreate
    CHECK(lf.frame() == Status::Skipped);
    CHECK(lf.presenter->setSurface(lf.surface.surface));
    CHECK(lf.frame() == Status::Presented);
    lf.presenter->waitIdle();
}

TEST_CASE("a lost surface returns SurfaceLost, skips until setSurface and recovers without re-creating a texture") {
    bool atAcquire = true;
    SUBCASE("at acquire") { atAcquire = true; }
    SUBCASE("at present") { atAcquire = false; }
    LifecycleFixture lf;
    if (!lf.run()) return;
    lf.window = buildScene(lf.ctx, lf.image, wb::TextureId::Invalid).id();
    lf.present(lf.surface.surface);
    CHECK(lf.frame() == Status::Presented);
    CHECK(lf.frame() == Status::Presented);
    const std::uint64_t images = lf.renderer->stats().imagesCreated;
    const std::uint64_t pipelines = lf.renderer->stats().pipelinesCreated;
    const std::uint64_t swapchains = lf.presenter->stats().swapchainsCreated;
    const std::uint64_t presented = lf.presenter->stats().framesPresented;

    // Android under SDL3: the surface goes before the app has seen the pause.
    if (atAcquire) PresenterAccess::injectAcquireSurfaceLost(*lf.presenter, 1);
    else PresenterAccess::injectPresentSurfaceLost(*lf.presenter, 1);
    CHECK(lf.frame() == Status::SurfaceLost);
    CHECK_FALSE(lf.renderer->deviceLost());
    CHECK_FALSE(lf.dev.lost());
    // Then, until setSurface, nothing touches the old surface: no fence wait, no present.
    const std::uint64_t waits = lf.presenter->stats().fenceWaits;
    for (int i = 0; i < 3; ++i) CHECK(lf.frame() == Status::Skipped);
    lf.presenter->resize(kSceneExtent);
    CHECK(lf.frame() == Status::Skipped);
    CHECK(lf.presenter->stats().fenceWaits == waits);
    CHECK(lf.presenter->stats().swapchainsCreated == swapchains);
    CHECK(lf.presenter->stats().framesPresented == presented);  // a lost present is not counted

    // The pause arrives: the host's steps as usual (surfaceLost again is harmless) ...
    lf.presenter->setPaused(true);
    lf.ctx.suspend();
    lf.presenter->surfaceLost();
    lf.dev.destroySurface(lf.surface.release());
    CHECK(lf.frame() == Status::Skipped);
    // ... and returning.
    vt::HeadlessSurface next(lf.dev);
    REQUIRE(next.surface != VK_NULL_HANDLE);
    CHECK(lf.presenter->setSurface(next.surface));
    lf.presenter->setPaused(false);
    lf.ctx.resume();
    CHECK(lf.frame() == Status::Presented);
    CHECK(lf.frame() == Status::Presented);
    CHECK(lf.renderer->stats().imagesCreated == images);  // textures-created 0
    CHECK(lf.renderer->stats().pipelinesCreated == pipelines);
    CHECK(lf.presenter->stats().swapchainsCreated == swapchains + 1);
    lf.presenter->waitIdle();
    vt::VkFixture f(lf.dev);
    CHECK(countNear(renderWindow(*lf.renderer, f, lf.ctx, lf.window, lf.target), kRedPx) >= 32 * 32);
    lf.presenter.reset();  // before `next` destroys its surface
}

TEST_CASE("an acquire that times out skips the frame, keeps the prepared texture work and recovers") {
    LifecycleFixture lf;
    if (!lf.run()) return;
    lf.window = buildScene(lf.ctx, lf.image, wb::TextureId::Invalid).id();
    lf.present(lf.surface.surface);
    // Some Android drivers never return from an unbounded acquire once the surface goes at the
    // wrong moment: the first frames, with the scene's texture uploads, time out instead.
    PresenterAccess::injectAcquireTimeout(*lf.presenter, 2);
    const std::uint64_t presented = lf.presenter->stats().framesPresented;
    CHECK(lf.frame() == Status::Skipped);
    CHECK(lf.frame() == Status::Skipped);
    CHECK(lf.presenter->stats().framesPresented == presented);
    CHECK_FALSE(lf.renderer->deviceLost());
    CHECK_FALSE(lf.dev.lost());
    const std::uint64_t images = lf.renderer->stats().imagesCreated;
    const std::uint64_t swapchains = lf.presenter->stats().swapchainsCreated;
    CHECK(lf.frame() == Status::Presented);
    CHECK(lf.frame() == Status::Presented);
    CHECK(lf.renderer->stats().imagesCreated == images);  // the uploads were not made again
    CHECK(lf.presenter->stats().swapchainsCreated == swapchains);  // a timeout keeps the swapchain
    CHECK(lf.presenter->stats().framesPresented == presented + 2);
    // The real acquires are bounded: at most a second, never an endless wait.
    CHECK(PresenterAccess::lastAcquireTimeout(*lf.presenter) > 0);
    CHECK(PresenterAccess::lastAcquireTimeout(*lf.presenter) <= 1'000'000'000);
    lf.presenter->waitIdle();
    vt::VkFixture f(lf.dev);
    CHECK(countNear(renderWindow(*lf.renderer, f, lf.ctx, lf.window, lf.target), kRedPx) >= 32 * 32);
}

TEST_CASE("a surface lost while querying its formats returns SurfaceLost, not Failed") {
    bool inPresent = true;
    SUBCASE("recreation inside present") { inPresent = true; }
    SUBCASE("setSurface") { inPresent = false; }
    LifecycleFixture lf;
    if (!lf.run()) return;
    lf.window = buildScene(lf.ctx, lf.image, wb::TextureId::Invalid).id();
    lf.present(lf.surface.surface);
    CHECK(lf.frame() == Status::Presented);
    const std::uint64_t swapchains = lf.presenter->stats().swapchainsCreated;

    // vkGetPhysicalDeviceSurfaceFormatsKHR reports VK_ERROR_SURFACE_LOST_KHR during a swapchain
    // creation: the same path as a lost surface at the capabilities query, acquire or present.
    PresenterAccess::injectFormatsSurfaceLost(*lf.presenter, 1);
    if (inPresent) {
        PresenterAccess::injectOutOfDate(*lf.presenter, 1);  // the acquire's recreation queries the formats
        CHECK(lf.frame() == Status::SurfaceLost);
    } else {
        CHECK_FALSE(lf.presenter->setSurface(lf.surface.surface));
    }
    CHECK_FALSE(lf.renderer->deviceLost());
    // The surface is forgotten: skips until setSurface, with no swapchain made on it.
    for (int i = 0; i < 3; ++i) CHECK(lf.frame() == Status::Skipped);
    CHECK(lf.presenter->stats().swapchainsCreated == swapchains);

    CHECK(lf.presenter->setSurface(lf.surface.surface));
    CHECK(lf.frame() == Status::Presented);
    CHECK(lf.presenter->stats().swapchainsCreated == swapchains + 1);
    lf.presenter->waitIdle();
}

TEST_CASE("setSurface twice replaces the swapchain") {
    LifecycleFixture lf;
    if (!lf.run()) return;
    lf.window = buildScene(lf.ctx, lf.image, wb::TextureId::Invalid).id();
    lf.present(lf.surface.surface);
    CHECK(lf.frame() == Status::Presented);
    const std::uint64_t swapchains = lf.presenter->stats().swapchainsCreated;
    vt::HeadlessSurface second(lf.dev);
    vt::HeadlessSurface third(lf.dev);
    REQUIRE(second.surface != VK_NULL_HANDLE);
    REQUIRE(third.surface != VK_NULL_HANDLE);
    CHECK(lf.presenter->setSurface(second.surface));
    CHECK(lf.presenter->setSurface(third.surface));
    CHECK(lf.presenter->stats().swapchainsCreated == swapchains + 2);
    // Neither earlier surface is referenced any more: destroying them before the next present is
    // validation clean.
    lf.dev.destroySurface(second.release());
    lf.dev.destroySurface(lf.surface.release());
    CHECK(lf.frame() == Status::Presented);
    CHECK(lf.frame() == Status::Presented);
    lf.presenter->waitIdle();
    lf.presenter.reset();  // before `third` destroys its surface
}

TEST_CASE("surfaceLost while paused resumes cleanly") {
    LifecycleFixture lf;
    if (!lf.run()) return;
    lf.window = buildScene(lf.ctx, lf.image, wb::TextureId::Invalid).id();
    lf.present(lf.surface.surface);
    CHECK(lf.frame() == Status::Presented);
    lf.presenter->setPaused(true);
    CHECK(lf.frame() == Status::Skipped);
    lf.presenter->surfaceLost();
    lf.presenter->surfaceLost();  // twice is harmless
    CHECK(lf.frame() == Status::Skipped);
    CHECK(lf.presenter->setSurface(lf.surface.surface));
    CHECK(lf.frame() == Status::Skipped);  // still paused
    lf.presenter->setPaused(false);
    for (int i = 0; i < 3; ++i) CHECK(lf.frame() == Status::Presented);
    lf.presenter->waitIdle();
}

TEST_CASE("Device::createSurface calls the factory again and destroySurface forgets the device's surface") {
    {
        vt::HeadlessSurface probe;
        if (!probe.run()) return;
    }
    vt::ValidationScope scope;  // validation messages raised while the device is created count
    vt::SoleDevice sole([](wb::vulkan::DeviceCreateInfo& info) { info.createSurface = &vt::createHeadlessSurface; });
    REQUIRE(sole.dev != nullptr);
    wb::vulkan::Device& dev = *sole.dev;
    const VkSurfaceKHR first = dev.surface();
    REQUIRE(first != VK_NULL_HANDLE);
    const VkSurfaceKHR extra = dev.createSurface();
    CHECK(extra != VK_NULL_HANDLE);
    CHECK(extra != first);
    CHECK(dev.surface() == first);  // a second surface is the host's to destroy
    dev.destroySurface(extra);
    dev.destroySurface(first);
    CHECK(dev.surface() == VK_NULL_HANDLE);
    const VkSurfaceKHR again = dev.createSurface();
    CHECK(again != VK_NULL_HANDLE);
    CHECK(dev.surface() == again);  // the device's surface again, destroyed with it
    // Recreating the device keeps the instance and the surface.
    std::string error;
    REQUIRE_MESSAGE(dev.recreateDevice(&error), error);
    CHECK(dev.surface() == again);
}
