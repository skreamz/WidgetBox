// wb::vulkan::Renderer's render to image (a window drawn into a host image) and external images
// (a host VkImageView sampled as a widget texture) (Decisions "Render to image", "External
// images", "Targets and pipelines").
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "parity_scenes.hpp"
#include "renderer_detail.hpp"
#include "vk_support.hpp"
#include "widgetbox/widgetbox.hpp"

namespace vt = wb::vulkan::test;
using vt::HostTarget;
using vt::Mode;
using vt::Px;
using vt::RenderFixture;
using vt::Submitted;
using wb::vulkan::Frame;
using wb::vulkan::ImageTarget;
using wb::vulkan::RendererCreateInfo;
using wb::vulkan::TargetDesc;
using wb::vulkan::TargetId;

namespace {

constexpr VkFormat kUnorm = VK_FORMAT_R8G8B8A8_UNORM;
constexpr VkExtent2D kExtent{64, 64};
constexpr wb::WindowId kWindow{1};
constexpr VkImageLayout kRead = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
constexpr VkClearColorValue kBlue{{0, 0, 1, 1}};
constexpr VkClearColorValue kRed{{1, 0, 0, 1}};
constexpr VkClearColorValue kGreen{{0, 1, 0, 1}};
constexpr Px kBluePx{0, 0, 255, 255};
constexpr Px kRedPx{255, 0, 0, 255};
constexpr Px kGreenPx{0, 255, 0, 255};
constexpr Px kBlackPx{0, 0, 0, 255};

// A host image: COLOR_ATTACHMENT (render to image), SAMPLED (an external) and TRANSFER_DST
// (cleared by the test), with its view; released with the fixture.
struct HostImage {
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkExtent2D extent{};
};

HostImage makeHostImage(vt::VkFixture& f, VkExtent2D extent = kExtent) {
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

// Records the host clearing `image` (in `from`) to `color` with vkCmdClearColorImage, leaving it
// in `to`.
void recordClear(vt::VkFixture& f, VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkClearColorValue color,
                 VkImageLayout to) {
    const vt::DeviceFns& d = f.fns.device;
    const VkImageMemoryBarrier toDst = barrier(image, from, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                               VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    d.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                           nullptr, 1, &toDst);
    const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    d.vkCmdClearColorImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1, &range);
    if (to == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) return;
    const VkImageMemoryBarrier toFinal = barrier(image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, to,
                                                 VK_ACCESS_TRANSFER_WRITE_BIT,
                                                 VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT);
    d.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                           nullptr, 1, &toFinal);
}

// Clears `image` (UNDEFINED) to `color` in its own submission, leaving it in `to`.
void clearImage(vt::VkFixture& f, VkImage image, VkClearColorValue color, VkImageLayout to) {
    VkCommandBuffer cmd = f.begin();
    recordClear(f, cmd, image, VK_IMAGE_LAYOUT_UNDEFINED, color, to);
    f.submitAndWait(cmd);
}

// A null-renderPass target for renderToImage.
TargetId imageTarget(RenderFixture& f, VkFormat format = kUnorm, VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT) {
    TargetDesc desc;
    desc.format = format;
    desc.samples = samples;
    std::string error;
    const std::optional<TargetId> id = f.renderer->addTarget(desc, &error);
    REQUIRE_MESSAGE(id.has_value(), error);
    return *id;
}

// Replaces f's renderer with one without dynamic rendering when !dynamic. False (the case is not
// exercised) when dynamic rendering is asked for and the device has none.
bool useRenderer(RenderFixture& f, bool dynamic) {
    if (dynamic) {
        if (f.dev.dynamicRendering()) return true;
        MESSAGE("the device has no dynamic rendering: this mode was not exercised");
        return false;
    }
    f.makeRenderer([](RendererCreateInfo& info) { info.dynamicRendering = false; });
    return true;
}

// Runs the rest of the case once with dynamic rendering and once with the renderer's own render
// pass, each in its own SUBCASE, with `dynamic` set.
#define WB_VK_EACH_IMAGE_PATH(dynamic)                    \
    bool dynamic = true;                                  \
    SUBCASE("dynamic rendering") { dynamic = true; }      \
    SUBCASE("own render pass") { dynamic = false; }

ImageTarget imageInfo(TargetId target, const HostImage& h, VkImageLayout oldLayout, bool clear,
                      VkClearColorValue clearColor = {}, std::uint32_t slot = 0) {
    ImageTarget t;
    t.target = target;
    t.image = h.image;
    t.view = h.view;
    t.extent = h.extent;
    t.oldLayout = oldLayout;
    t.newLayout = kRead;
    t.clear = clear;
    t.clearColor = clearColor;
    t.slot = slot;
    return t;
}

// A 64 x 64 window list: a 10 x 10 red rect at (20, 20), nothing else.
wb::DrawList redRectList() {
    wb::DrawList dl;
    wb::Painter p(dl, 1, {0, 0, 64, 64});
    p.fillRect({20, 20, 10, 10}, {255, 0, 0, 255});
    return dl;
}

// Texels of `img` (64 x 64) that differ from red inside the rect at (20, 20) or from `outside`
// elsewhere.
int redRectMismatches(const RenderFixture& f, const std::vector<std::uint8_t>& img, const Px& outside) {
    int bad = 0;
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x) {
            const bool inside = x >= 20 && x < 30 && y >= 20 && y < 30;
            bad += f.px(img, x, y) != (inside ? kRedPx : outside);
        }
    return bad;
}

// The image redRectMismatches expects (64 x 64): red inside the rect at (20, 20), `outside`
// elsewhere.
std::vector<std::uint8_t> redRectImage(const Px& outside) {
    std::vector<std::uint8_t> img(std::size_t{64} * 64 * 4);
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x) {
            const bool inside = x >= 20 && x < 30 && y >= 20 && y < 30;
            const Px& p = inside ? kRedPx : outside;
            for (std::size_t c = 0; c < 4; ++c)
                img[(static_cast<std::size_t>(y) * 64 + static_cast<std::size_t>(x)) * 4 + c] =
                    static_cast<std::uint8_t>(p[c]);
        }
    return img;
}

// Checks redRectMismatches(img) == 0; on a mismatch the expected and actual images and the
// renderer's stats are dumped under tests/tmp, named after `tag`.
void checkRedRect(RenderFixture& f, const std::vector<std::uint8_t>& img, const Px& outside, const std::string& tag) {
    const int bad = redRectMismatches(f, img, outside);
    if (bad == 0) return;
    const std::vector<std::uint8_t> expected = redRectImage(outside);
    const vt::PixelDiff d = vt::maxDiff(expected, img, 64);
    const std::string dump = vt::dumpFailure(tag, expected, img, kExtent, false,
                                             "a = expected, b = actual\n" + std::to_string(bad) + " mismatches\n" +
                                                 vt::str(d) + "\n" + vt::str(f.renderer->stats()));
    CHECK_MESSAGE(bad == 0, tag << ": " << bad << " mismatches, " << vt::str(d) << "; " << dump);
}

// Records `dl` as window 1 into `h` with renderToImage (prepared in `slot`), after the host clears
// `h` (UNDEFINED) to `pre`, then submits and waits and reads `h` back.
std::vector<std::uint8_t> renderListToImage(RenderFixture& f, const wb::DrawList& dl, TargetId target,
                                            const HostImage& h, VkClearColorValue pre, bool clear,
                                            VkClearColorValue clearColor, std::uint32_t slot = 0) {
    const wb::FrameOutput fo = RenderFixture::frame(dl);
    f.renderer->render({&fo, 1});
    Frame frame = f.renderer->takeFrame();
    VkCommandBuffer cmd = f.begin();
    recordClear(f, cmd, h.image, VK_IMAGE_LAYOUT_UNDEFINED, pre, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    CHECK(f.renderer->prepare(frame, cmd, slot));
    CHECK(f.renderer->renderToImage(frame, kWindow, cmd,
                                    imageInfo(target, h, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, clear, clearColor, slot)));
    f.submitAndWait(cmd);
    return f.readback(h.image, kUnorm, h.extent, kRead);
}

// Draws texture `id` over `inset` of its bounds (all of them when zero).
struct ImageWidget : wb::Widget {
    wb::TextureId id = wb::TextureId::Invalid;
    float inset = 0;
    void paintContent(wb::Painter& p) override {
        const wb::Rect b = bounds();
        p.image(id, {b.x + inset, b.y + inset, b.w - 2 * inset, b.h - 2 * inset}, {0, 0, 1, 1});
    }
};

// Fills its bounds with `color`.
struct FillWidget : wb::Widget {
    wb::Color color{};
    void paintContent(wb::Painter& p) override { p.fillRect(bounds(), color); }
};

// One frame of the Context: update, render, takeFrame, prepare in `slot`, a host pass on `t`
// with draw of `window`; submitted, not waited.
Submitted recordWindow(RenderFixture& f, wb::Context& ctx, wb::WindowId window, const HostTarget& t, std::uint32_t slot) {
    ctx.update(0);
    ctx.render();
    Frame frame = f.renderer->takeFrame();
    REQUIRE_FALSE(frame.empty());
    VkCommandBuffer cmd = f.begin();
    CHECK(f.renderer->prepare(frame, cmd, slot));
    f.beginPass(cmd, t, Mode::RenderPass);
    CHECK(f.renderer->draw(frame, window, cmd, {f.target(kUnorm, Mode::RenderPass), t.extent, slot}));
    f.endPass(cmd, Mode::RenderPass);
    return f.submit(cmd);
}

// recordWindow on a fresh target, waited and read back.
std::vector<std::uint8_t> renderWindow(RenderFixture& f, wb::Context& ctx, wb::WindowId window) {
    const HostTarget t = f.makeTarget();
    Submitted s = recordWindow(f, ctx, window, t, 0);
    f.wait(s);
    return f.read(t);
}

// A Context window of 64 x 64 showing external `id` over its whole area.
wb::Window& imageWindow(wb::Context& ctx, wb::TextureId id) {
    wb::Window& w = ctx.createWindow({.size{64, 64}});
    w.root().add<ImageWidget>().id = id;
    return w;
}

}  // namespace

TEST_CASE("renderToImage draws a window into a host image and leaves it in the requested layout") {
    WB_VK_EACH_IMAGE_PATH(dynamic)
    RenderFixture f;
    if (!useRenderer(f, dynamic)) return;
    const TargetId hostTarget = f.target(kUnorm, Mode::RenderPass);
    const TargetId toImage = imageTarget(f);
    wb::Context ctx;
    ctx.setRenderer(f.renderer.get());
    vt::buildParityWindow(ctx, 1);
    const wb::Window& w = *ctx.windows().back();
    ctx.update(0);
    ctx.render();
    Frame frame = f.renderer->takeFrame();
    REQUIRE_FALSE(frame.empty());

    const VkExtent2D extent{240, 160};
    const HostTarget t = f.makeTarget(kUnorm, extent);
    const HostImage h = makeHostImage(f, extent);
    VkCommandBuffer cmd = f.begin();
    CHECK(f.renderer->prepare(frame, cmd, 0));
    CHECK(f.renderer->renderToImage(frame, w.id(), cmd,
                                    imageInfo(toImage, h, VK_IMAGE_LAYOUT_UNDEFINED, true, {{0, 0, 0, 1}})));
    f.beginPass(cmd, t, Mode::RenderPass);
    CHECK(f.renderer->draw(frame, w.id(), cmd, {hostTarget, extent, 0}));
    f.endPass(cmd, Mode::RenderPass);
    f.submitAndWait(cmd);
    const auto reference = f.read(t);
    const auto actual = f.readback(h.image, kUnorm, extent, kRead);  // from SHADER_READ_ONLY_OPTIMAL
    const vt::PixelDiff d = vt::maxDiff(reference, actual, extent.width);
    if (d.diff != 0) {
        const std::string dump = vt::dumpFailure(dynamic ? "render_to_image_dynamic" : "render_to_image_own_pass",
                                                 reference, actual, extent, false,
                                                 "a = draw, b = renderToImage\n" + vt::str(d) + "\n" +
                                                     vt::str(f.renderer->stats()));
        CHECK_MESSAGE(d.diff == 0, "renderToImage vs draw: " << vt::str(d) << "; " << dump);
    }
    CHECK(vt::nonZeroTexels(actual) == std::size_t{extent.width} * extent.height);
    ctx.setRenderer(nullptr);
}

TEST_CASE("renderToImage without clear loads the existing contents") {
    WB_VK_EACH_IMAGE_PATH(dynamic)
    RenderFixture f;
    if (!useRenderer(f, dynamic)) return;
    const TargetId target = imageTarget(f);
    const HostImage h = makeHostImage(f);
    const auto img = renderListToImage(f, redRectList(), target, h, kBlue, false, kGreen);
    CHECK(redRectMismatches(f, img, kBluePx) == 0);
    CHECK(f.px(img, 25, 25) == kRedPx);
    CHECK(f.px(img, 5, 5) == kBluePx);

    // With clear, the clear colour replaces the contents.
    const auto cleared = renderListToImage(f, redRectList(), target, h, kBlue, true, kGreen);
    CHECK(redRectMismatches(f, cleared, kGreenPx) == 0);
}

TEST_CASE("renderToImage without dynamic rendering uses the renderer's own render pass") {
    RenderFixture f;
    f.makeRenderer([](RendererCreateInfo& info) { info.dynamicRendering = false; });
    const TargetId target = imageTarget(f);
    CHECK(f.renderer->stats().renderPassesCreated == vt::kSetupRenderPasses + 1);  // one LOAD_OP_LOAD pass serves both
    const HostImage h = makeHostImage(f);
    const wb::DrawList dl = redRectList();

    // Loaded over blue, and cleared to blue over green: the same pixels.
    const auto loaded = renderListToImage(f, dl, target, h, kBlue, false, kRed);
    const auto cleared = renderListToImage(f, dl, target, h, kGreen, true, kBlue);
    checkRedRect(f, loaded, kBluePx, "own_pass_loaded");
    checkRedRect(f, cleared, kBluePx, "own_pass_cleared");
    CHECK(f.renderer->stats().framebuffersCreated == 1);

    // Ten more frames into the same view reuse its framebuffer.
    for (std::uint32_t i = 0; i < 10; ++i) {
        const auto img = renderListToImage(f, dl, target, h, kBlue, false, kRed, i % 2);
        checkRedRect(f, img, kBluePx, "own_pass_frame_" + std::to_string(i));
    }
    CHECK(f.renderer->stats().framebuffersCreated == 1);
    CHECK(f.renderer->stats().renderPassesCreated == vt::kSetupRenderPasses + 1);

    // A forgotten view's framebuffer is released (with its slot) and made again on the next use.
    f.renderer->forgetImageView(h.view);
    const auto again = renderListToImage(f, dl, target, h, kBlue, false, kRed, 1);
    checkRedRect(f, again, kBluePx, "own_pass_after_forget");
    CHECK(f.renderer->stats().framebuffersCreated == 2);
}

TEST_CASE("renderToImage refuses a host-render-pass target and a multisampled target") {
    WB_VK_EACH_IMAGE_PATH(dynamic)
    RenderFixture f;
    if (!useRenderer(f, dynamic)) return;
    const TargetId hostPass = f.target(kUnorm, Mode::RenderPass);
    const TargetId multisampled = imageTarget(f, kUnorm, VK_SAMPLE_COUNT_4_BIT);
    const TargetId good = imageTarget(f);
    const HostImage h = makeHostImage(f);
    const wb::DrawList dl = redRectList();
    const wb::FrameOutput fo = RenderFixture::frame(dl);
    f.renderer->render({&fo, 1});
    Frame frame = f.renderer->takeFrame();

    VkCommandBuffer cmd = f.begin();
    recordClear(f, cmd, h.image, VK_IMAGE_LAYOUT_UNDEFINED, kBlue, kRead);
    CHECK(f.renderer->prepare(frame, cmd, 0));
    const wb::vulkan::Renderer::Stats before = f.renderer->stats();
    CHECK_FALSE(f.renderer->renderToImage(frame, kWindow, cmd, imageInfo(hostPass, h, kRead, true, kRed)));
    CHECK_FALSE(f.renderer->renderToImage(frame, kWindow, cmd, imageInfo(multisampled, h, kRead, true, kRed)));
    ImageTarget noView = imageInfo(good, h, kRead, true, kRed);
    noView.view = VK_NULL_HANDLE;
    CHECK_FALSE(f.renderer->renderToImage(frame, kWindow, cmd, noView));
    ImageTarget undefinedAfter = imageInfo(good, h, kRead, true, kRed);
    undefinedAfter.newLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    CHECK_FALSE(f.renderer->renderToImage(frame, kWindow, cmd, undefinedAfter));
    CHECK_FALSE(f.renderer->renderToImage(frame, wb::WindowId{9}, cmd, imageInfo(good, h, kRead, true, kRed)));
    f.submitAndWait(cmd);
    const wb::vulkan::Renderer::Stats& after = f.renderer->stats();
    CHECK(after.drawCalls == before.drawCalls);
    CHECK(after.framebuffersCreated == before.framebuffersCreated);
    // Nothing was recorded: the image keeps the host's blue, in the host's layout.
    const auto img = f.readback(h.image, kUnorm, kExtent, kRead);
    CHECK(f.px(img, 25, 25) == kBluePx);
    CHECK(f.px(img, 5, 5) == kBluePx);
}

TEST_CASE("an external image draws through Painter::image") {
    RenderFixture f;
    wb::Context ctx;
    ctx.setRenderer(f.renderer.get());
    const HostImage x = makeHostImage(f, {16, 16});
    clearImage(f, x.image, {{0, 128.0f / 255.0f, 0, 1}}, kRead);

    const wb::TextureId id = f.renderer->registerExternal(ctx, x.view, kRead, 16, 16);
    REQUIRE(id != wb::TextureId::Invalid);
    const wb::Window& w = imageWindow(ctx, id);
    const auto img = renderWindow(f, ctx, w.id());
    CHECK(f.px(img, 32, 32) == Px{0, 128, 0, 255});
    CHECK(f.px(img, 1, 62) == Px{0, 128, 0, 255});
    CHECK(f.renderer->hasExternalTexture(id));
    CHECK_FALSE(f.renderer->hasTexture(id));
    // The renderer never creates an image for it: its only one is the Context's built-in white.
    CHECK(f.renderer->stats().imagesCreated == 1);
    CHECK(f.renderer->hasTexture(wb::TextureId{1}));

    ctx.destroyTexture(id);  // unbind before the host destroys its view
    ctx.setRenderer(nullptr);
}

TEST_CASE("a window rendered to an image is drawn as an external texture in another window") {
    RenderFixture f;
    const TargetId toImage = imageTarget(f);
    wb::Context ctx;
    ctx.setRenderer(f.renderer.get());
    const HostImage screen = makeHostImage(f);
    const wb::TextureId id = f.renderer->registerExternal(ctx, screen.view, kRead, 64, 64);
    REQUIRE(id != wb::TextureId::Invalid);

    wb::Window& b = ctx.createWindow({.size{64, 64}});
    b.root().add<FillWidget>().color = {200, 40, 40, 255};
    wb::Window& a = ctx.createWindow({.size{64, 64}});
    auto& shown = a.root().add<ImageWidget>();
    shown.id = id;
    shown.inset = 16;
    ctx.update(0);
    ctx.render();
    Frame frame = f.renderer->takeFrame();

    // One command buffer: prepare, B into the image, then A (sampling it) in the host's pass.
    const HostTarget t = f.makeTarget();
    VkCommandBuffer cmd = f.begin();
    CHECK(f.renderer->prepare(frame, cmd, 0));
    CHECK(f.renderer->renderToImage(frame, b.id(), cmd, imageInfo(toImage, screen, VK_IMAGE_LAYOUT_UNDEFINED, true)));
    f.beginPass(cmd, t, Mode::RenderPass);
    CHECK(f.renderer->draw(frame, a.id(), cmd, {f.target(kUnorm, Mode::RenderPass), kExtent, 0}));
    f.endPass(cmd, Mode::RenderPass);
    f.submitAndWait(cmd);
    const auto img = f.read(t);
    CHECK(f.px(img, 32, 32) == Px{200, 40, 40, 255});
    CHECK(f.px(img, 17, 46) == Px{200, 40, 40, 255});
    CHECK(f.px(img, 4, 4) == kBlackPx);  // outside the image
    ctx.destroyTexture(id);
    ctx.setRenderer(nullptr);
}

TEST_CASE("a layer sampling an external image is never cached and shows the host's new contents") {
    RenderFixture f;
    const HostImage x = makeHostImage(f);
    clearImage(f, x.image, kGreen, kRead);
    const wb::TextureId id{40};
    f.renderer->setExternalTexture(id, x.view, kRead);
    wb::DrawList dl;
    {
        wb::Painter p(dl, 1, {0, 0, 64, 64});
        p.beginLayer(wb::Effects{.isolate = true}, {0, 0, 64, 64}, 9);
        p.image(id, {0, 0, 64, 64}, {0, 0, 1, 1});
        p.endLayer();
    }
    const auto frame = [&] { return f.px(f.renderList(dl, kUnorm, Mode::RenderPass, {{0, 0, 0, 1}}, kExtent), 32, 32); };
    CHECK(frame() == kGreenPx);
    CHECK(frame() == kGreenPx);
    // The host draws into its image without telling WidgetBox (R18): the layer shows it.
    clearImage(f, x.image, kRed, kRead);
    CHECK(frame() == kRedPx);
    const wb::vulkan::Renderer::Stats s = f.renderer->stats();
    CHECK(s.layerPasses == 3);
    CHECK(s.layerCacheHits == 0);
    f.renderer->setExternalTexture(id, VK_NULL_HANDLE, kRead);
}

TEST_CASE("setExternalTexture swaps the view for later frames only") {
    RenderFixture f;
    wb::Context ctx;
    ctx.setRenderer(f.renderer.get());
    const HostImage x = makeHostImage(f), y = makeHostImage(f);
    clearImage(f, x.image, kRed, kRead);
    clearImage(f, y.image, kGreen, kRead);
    const wb::TextureId id = f.renderer->registerExternal(ctx, x.view, kRead, 64, 64);
    REQUIRE(id != wb::TextureId::Invalid);
    const wb::Window& w = imageWindow(ctx, id);
    const HostTarget ta = f.makeTarget(), tb = f.makeTarget();

    Submitted first = recordWindow(f, ctx, w.id(), ta, 0);  // samples X, submitted
    f.renderer->setExternalTexture(id, y.view, kRead);
    Submitted second = recordWindow(f, ctx, w.id(), tb, 1);
    f.wait(first);
    f.wait(second);
    CHECK(f.px(f.read(ta), 32, 32) == kRedPx);
    CHECK(f.px(f.read(tb), 32, 32) == kGreenPx);
    ctx.destroyTexture(id);
    ctx.setRenderer(nullptr);
}

TEST_CASE("rebinding an external used by a frame in flight defers the old descriptor") {
    RenderFixture f;
    const vt::ValidationScope validation;
    wb::Context ctx;
    ctx.setRenderer(f.renderer.get());
    const HostImage x = makeHostImage(f), y = makeHostImage(f);
    clearImage(f, x.image, kRed, kRead);
    clearImage(f, y.image, kGreen, kRead);
    const wb::TextureId id = f.renderer->registerExternal(ctx, x.view, kRead, 64, 64);
    REQUIRE(id != wb::TextureId::Invalid);
    const wb::Window& w = imageWindow(ctx, id);
    const HostTarget ta = f.makeTarget(), tb = f.makeTarget();
    const auto& state = wb::vulkan::detail::RendererAccess::state(*f.renderer);
    const auto heldSets = [&](std::size_t slot) { return state.slots[slot].setReleases.size(); };

    Submitted first = recordWindow(f, ctx, w.id(), ta, 0);  // samples X's set, not waited on
    const std::uint64_t pools = f.renderer->stats().descriptorPoolsCreated;
    f.renderer->setExternalTexture(id, y.view, kRead);
    Submitted second = recordWindow(f, ctx, w.id(), tb, 1);  // its prepare applies the rebind
    CHECK(f.renderer->stats().descriptorPoolsCreated == pools);
    CHECK(heldSets(1) == 2);  // X's linear and nearest sets, freed when slot 1 retires

    f.wait(first);
    Submitted third = recordWindow(f, ctx, w.id(), ta, 0);
    CHECK(heldSets(1) == 2);
    f.wait(second);
    Submitted fourth = recordWindow(f, ctx, w.id(), tb, 1);  // slot 1's previous work waited: freed
    CHECK(heldSets(1) == 0);
    f.wait(third);
    f.wait(fourth);
    CHECK(f.px(f.read(ta), 32, 32) == kGreenPx);
    CHECK(f.px(f.read(tb), 32, 32) == kGreenPx);
    CHECK(f.renderer->stats().descriptorPoolsCreated == pools);
    ctx.destroyTexture(id);
    ctx.setRenderer(nullptr);
}

TEST_CASE("an unbound or destroyed external id is skipped") {
    RenderFixture f;
    wb::Context ctx;
    ctx.setRenderer(f.renderer.get());
    const HostImage x = makeHostImage(f);
    clearImage(f, x.image, kRed, kRead);
    const wb::TextureId id = f.renderer->registerExternal(ctx, x.view, kRead, 64, 64);
    REQUIRE(id != wb::TextureId::Invalid);
    const wb::Window& w = imageWindow(ctx, id);
    CHECK(f.px(renderWindow(f, ctx, w.id()), 32, 32) == kRedPx);

    f.renderer->setExternalTexture(id, VK_NULL_HANDLE, kRead);
    CHECK(f.px(renderWindow(f, ctx, w.id()), 32, 32) == kBlackPx);
    CHECK_FALSE(f.renderer->hasExternalTexture(id));

    f.renderer->setExternalTexture(id, x.view, kRead);
    CHECK(f.px(renderWindow(f, ctx, w.id()), 32, 32) == kRedPx);
    CHECK(f.renderer->hasExternalTexture(id));

    ctx.destroyTexture(id);
    CHECK(f.px(renderWindow(f, ctx, w.id()), 32, 32) == kBlackPx);
    CHECK_FALSE(f.renderer->hasExternalTexture(id));
    CHECK(f.px(renderWindow(f, ctx, w.id()), 32, 32) == kBlackPx);

    // The built-in white and Invalid are never bound.
    f.renderer->setExternalTexture(wb::TextureId{1}, x.view, kRead);
    f.renderer->setExternalTexture(wb::TextureId::Invalid, x.view, kRead);
    renderWindow(f, ctx, w.id());
    CHECK_FALSE(f.renderer->hasExternalTexture(wb::TextureId{1}));
    CHECK_FALSE(f.renderer->hasExternalTexture(wb::TextureId::Invalid));
    ctx.setRenderer(nullptr);
}

TEST_CASE("an external replaces a created texture and createTexture replaces an external") {
    RenderFixture f;
    const HostImage x = makeHostImage(f);
    clearImage(f, x.image, kRed, kRead);
    const wb::TextureId id{7};
    const std::byte green[4]{std::byte{0}, std::byte{255}, std::byte{0}, std::byte{255}};
    f.renderer->createTexture(id, {1, 1, wb::PixelFormat::RGBA8}, green);
    wb::DrawList dl;
    wb::Painter p(dl, 1, {0, 0, 64, 64});
    p.image(id, {0, 0, 64, 64}, {0, 0, 1, 1});
    CHECK(f.px(f.renderList(dl), 32, 32) == kGreenPx);
    const std::uint64_t live = f.renderer->stats().imagesLive;

    f.renderer->setExternalTexture(id, x.view, kRead);
    CHECK(f.px(f.renderList(dl), 32, 32) == kRedPx);
    CHECK(f.renderer->hasExternalTexture(id));
    CHECK_FALSE(f.renderer->hasTexture(id));
    f.renderList(dl);  // the replaced texture's slot retires: it is released
    CHECK(f.renderer->stats().imagesLive == live - 1);

    f.renderer->createTexture(id, {1, 1, wb::PixelFormat::RGBA8}, green);
    CHECK(f.px(f.renderList(dl), 32, 32) == kGreenPx);
    CHECK_FALSE(f.renderer->hasExternalTexture(id));
    CHECK(f.renderer->hasTexture(id));
}

TEST_CASE("registerExternal rejects a null view or a non-positive size") {
    RenderFixture f;
    wb::Context ctx;
    ctx.setRenderer(f.renderer.get());
    const HostImage x = makeHostImage(f);
    CHECK(f.renderer->registerExternal(ctx, VK_NULL_HANDLE, kRead, 64, 64) == wb::TextureId::Invalid);
    CHECK(f.renderer->registerExternal(ctx, x.view, kRead, 0, 64) == wb::TextureId::Invalid);
    CHECK(f.renderer->registerExternal(ctx, x.view, kRead, 64, -1) == wb::TextureId::Invalid);
    ctx.setRenderer(nullptr);
}

TEST_CASE("an empty window drawn to an image keeps the slot's framebuffers until the slot retires") {
    // An empty draw list still begins the slot: otherwise a framebuffer it recorded with and then
    // forgot would be destroyed by the next non-empty draw of the same frame and slot, while the
    // unsubmitted command buffer still uses it.
    RenderFixture f(vt::device(), [](RendererCreateInfo& info) { info.dynamicRendering = false; });
    const TargetId target = imageTarget(f);
    const HostImage first = makeHostImage(f);
    const HostImage second = makeHostImage(f);
    const wb::DrawList red = redRectList();
    // Frame 1, prepared in slot 0 and completed.
    CHECK(redRectMismatches(f, renderListToImage(f, red, target, first, kBlue, true, kGreen), kGreenPx) == 0);

    // Frame 2, not prepared: window 1 is empty, window 2 is the red rect, both in slot 0.
    const wb::DrawList empty;
    const wb::FrameOutput outputs[]{RenderFixture::frame(empty, kWindow), RenderFixture::frame(red, wb::WindowId{2})};
    f.renderer->render(outputs);
    Frame frame = f.renderer->takeFrame();
    VkCommandBuffer cmd = f.begin();
    CHECK(f.renderer->renderToImage(frame, kWindow, cmd, imageInfo(target, first, kRead, true, kBlue)));
    f.renderer->forgetImageView(first.view);
    CHECK(f.renderer->renderToImage(frame, wb::WindowId{2}, cmd,
                                    imageInfo(target, second, VK_IMAGE_LAYOUT_UNDEFINED, true, kGreen)));
    f.submitAndWait(cmd);
    CHECK(f.px(f.readback(first.image, kUnorm, first.extent, kRead), 0, 0) == kBluePx);
    CHECK(redRectMismatches(f, f.readback(second.image, kUnorm, second.extent, kRead), kGreenPx) == 0);

    // The forgotten framebuffer goes when slot 0 begins its next frame.
    const wb::vulkan::detail::RendererState& s = wb::vulkan::detail::RendererAccess::state(*f.renderer);
    CHECK(s.slots[0].framebufferReleases.size() == 1);
    for (const wb::vulkan::detail::CachedFramebuffer& fb : s.framebuffers) CHECK(fb.view != first.view);
    CHECK(redRectMismatches(f, renderListToImage(f, red, target, second, kBlue, true, kGreen), kGreenPx) == 0);
    CHECK(s.slots[0].framebufferReleases.empty());
}
