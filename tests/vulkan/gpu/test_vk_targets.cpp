// Target encodings (Decisions "HDR output in the shared shader"): float targets in linear light
// scaled by the SDR white, 10-bit UNORM, a multisampled host pass, and a host depth attachment
// left untouched.
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <string>
#include <vector>

#include "parity_scenes.hpp"
#include "vk_support.hpp"

namespace vt = wb::vulkan::test;
using vt::HostTarget;
using vt::Mode;
using vt::Px;
using vt::RenderFixture;
using wb::vulkan::Frame;
using wb::vulkan::TargetDesc;
using wb::vulkan::TargetId;

namespace {

constexpr VkExtent2D kExtent{64, 64};
constexpr wb::Rect kFull{0, 0, 64, 64};

#define WB_VK_REQUIRE_MODE(f, mode)                                                     \
    if (!(f).supports(mode)) {                                                          \
        MESSAGE("the device has no dynamic rendering: this mode was not exercised");    \
        return;                                                                         \
    }

// Adds a target for `desc` (its render pass: the fixture's single-attachment pass for RenderPass,
// null for Dynamic), renders `dl` as window 1 into a fresh target cleared to `clear` and returns
// its texels.
std::vector<std::uint8_t> renderWith(RenderFixture& f, const wb::DrawList& dl, TargetDesc desc, Mode mode,
                                     VkClearColorValue clear = {{0, 0, 0, 1}}) {
    desc.renderPass = mode == Mode::RenderPass ? f.renderPass(desc.format) : VK_NULL_HANDLE;
    std::string error;
    const std::optional<TargetId> id = f.renderer->addTarget(desc, &error);
    REQUIRE_MESSAGE(id.has_value(), error);
    const HostTarget t = f.makeTarget(desc.format, kExtent);
    const wb::FrameOutput fo = RenderFixture::frame(dl);
    f.renderer->render({&fo, 1});
    Frame frame = f.renderer->takeFrame();
    VkCommandBuffer cmd = f.begin();
    CHECK(f.renderer->prepare(frame, cmd, 0));
    f.beginPass(cmd, t, mode, clear);
    CHECK(f.renderer->draw(frame, wb::WindowId{1}, cmd, {*id, kExtent, 0}));
    f.endPass(cmd, mode);
    f.submitAndWait(cmd);
    return f.read(t);
}

float halfToFloat(std::uint16_t h) {
    const int exponent = (h >> 10) & 0x1f;
    const int mantissa = h & 0x3ff;
    float v = 0;
    if (exponent == 0) v = std::ldexp(static_cast<float>(mantissa), -24);
    else if (exponent == 31) v = mantissa ? std::numeric_limits<float>::quiet_NaN() : std::numeric_limits<float>::infinity();
    else v = std::ldexp(static_cast<float>(mantissa + 1024), exponent - 25);
    return (h & 0x8000) ? -v : v;
}

// {r, g, b, a} at (x, y) of a 64-wide R16G16B16A16_SFLOAT image.
std::array<float, 4> halfPx(const std::vector<std::uint8_t>& img, int x, int y) {
    const std::size_t i = (static_cast<std::size_t>(y) * kExtent.width + static_cast<std::size_t>(x)) * 8;
    std::array<float, 4> out{};
    for (std::size_t c = 0; c < 4; ++c) {
        std::uint16_t h = 0;
        std::memcpy(&h, img.data() + i + c * 2, 2);
        out[c] = halfToFloat(h);
    }
    return out;
}

// The four quadrants of a float-target scene.
wb::DrawList floatScene() {
    wb::DrawList dl;
    wb::Painter p(dl, 1, kFull);
    p.fillRect({0, 0, 32, 32}, {255, 255, 255, 255});
    p.fillRect({32, 0, 32, 32}, {128, 128, 128, 255});
    p.fillRect({0, 32, 32, 32}, {255, 255, 255, 128});
    p.image(wb::TextureId{2}, {32, 32, 32, 32}, {0, 0, 1, 1});
    return dl;
}

// A host render pass and framebuffer the case creates, destroyed (after the GPU is idle) when
// the case ends, also when a REQUIRE ends it early.
struct HostPassObjects {
    vt::VkFixture& f;
    VkRenderPass rp = VK_NULL_HANDLE;
    VkFramebuffer fb = VK_NULL_HANDLE;
    explicit HostPassObjects(vt::VkFixture& fixture) : f(fixture) {}
    HostPassObjects(const HostPassObjects&) = delete;
    HostPassObjects& operator=(const HostPassObjects&) = delete;
    ~HostPassObjects() {
        const VkDevice d = f.dev.device();
        f.fns.device.vkDeviceWaitIdle(d);
        if (fb) f.fns.device.vkDestroyFramebuffer(d, fb, nullptr);
        if (rp) f.fns.device.vkDestroyRenderPass(d, rp, nullptr);
    }
};

const std::byte kWhiteRgba[4]{std::byte{255}, std::byte{255}, std::byte{255}, std::byte{255}};

// Pixels whose 5 x 5 neighbourhood in `img` (4-byte texels, `w` x `h`) has no step above 8 between
// adjacent pixels in any channel: inside a shape or a smooth ramp, at least 2 px from an edge.
std::vector<bool> awayFromEdges(const std::vector<std::uint8_t>& img, int w, int h) {
    auto at = [&](int x, int y, int c) { return int{img[(static_cast<std::size_t>(y) * w + x) * 4 + c]}; };
    std::vector<bool> step(static_cast<std::size_t>(w * h), false);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            for (int c = 0; c < 4; ++c) {
                if (x + 1 < w && std::abs(at(x, y, c) - at(x + 1, y, c)) > 8) step[y * w + x] = step[y * w + x + 1] = true;
                if (y + 1 < h && std::abs(at(x, y, c) - at(x, y + 1, c)) > 8)
                    step[y * w + x] = step[(y + 1) * w + x] = true;
            }
    std::vector<bool> out(static_cast<std::size_t>(w * h), false);
    for (int y = 2; y < h - 2; ++y)
        for (int x = 2; x < w - 2; ++x) {
            bool clear = true;
            for (int dy = -2; dy <= 2 && clear; ++dy)
                for (int dx = -2; dx <= 2 && clear; ++dx) clear = !step[(y + dy) * w + x + dx];
            out[y * w + x] = clear;
        }
    return out;
}

}  // namespace

TEST_CASE("a float target writes linear light scaled by the SDR white") {
    WB_VK_EACH_MODE(mode)
    RenderFixture f;
    WB_VK_REQUIRE_MODE(f, mode)
    f.renderer->createTexture(wb::TextureId{2}, {1, 1, wb::PixelFormat::RGBA8}, kWhiteRgba);
    TargetDesc desc;
    desc.format = VK_FORMAT_R16G16B16A16_SFLOAT;
    desc.sdrWhiteScale = 2.5f;
    const auto img = renderWith(f, floatScene(), desc, mode);
    const auto white = halfPx(img, 16, 16);
    const auto grey = halfPx(img, 48, 16);
    const auto half = halfPx(img, 16, 48);
    const auto texture = halfPx(img, 48, 48);
    for (std::size_t c = 0; c < 3; ++c) {
        CAPTURE(c);
        CHECK(white[c] == doctest::Approx(2.5).epsilon(1e-3));
        // sRGB 128 is 0.2158 linear; times 2.5.
        CHECK(grey[c] == doctest::Approx(0.5397).epsilon(0.004));
        // 50 % of 2.5 over black.
        CHECK(half[c] == doctest::Approx(1.25).epsilon(0.004));
        CHECK(texture[c] == doctest::Approx(2.5).epsilon(1e-3));
    }
    CHECK(white[3] == doctest::Approx(1.0).epsilon(1e-3));
}

TEST_CASE("a non-finite SDR white scale is 1") {
    WB_VK_EACH_MODE(mode)
    RenderFixture f;
    WB_VK_REQUIRE_MODE(f, mode)
    f.renderer->createTexture(wb::TextureId{2}, {1, 1, wb::PixelFormat::RGBA8}, kWhiteRgba);
    TargetDesc desc;
    desc.format = VK_FORMAT_R16G16B16A16_SFLOAT;
    desc.sdrWhiteScale = std::numeric_limits<float>::quiet_NaN();
    const auto img = renderWith(f, floatScene(), desc, mode);
    const auto white = halfPx(img, 16, 16);
    const auto texture = halfPx(img, 48, 48);
    for (std::size_t c = 0; c < 3; ++c) {
        CAPTURE(c);
        CHECK(white[c] == doctest::Approx(1.0).epsilon(1e-3));
        CHECK(texture[c] == doctest::Approx(1.0).epsilon(1e-3));
    }
}

TEST_CASE("a 10-bit UNORM target stores the encoded colour") {
    WB_VK_EACH_MODE(mode)
    RenderFixture f;
    WB_VK_REQUIRE_MODE(f, mode)
    wb::DrawList dl;
    wb::Painter p(dl, 1, kFull);
    p.fillRect(kFull, {200, 100, 50, 255});
    TargetDesc desc;
    desc.format = VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    const auto img = renderWith(f, dl, desc, mode);
    std::uint32_t texel = 0;
    std::memcpy(&texel, img.data() + (32 * kExtent.width + 32) * 4, 4);
    const int r = static_cast<int>(texel & 0x3ff), g = static_cast<int>((texel >> 10) & 0x3ff),
              b = static_cast<int>((texel >> 20) & 0x3ff), a = static_cast<int>(texel >> 30);
    CHECK(std::abs(r - 802) <= 1);
    CHECK(std::abs(g - 401) <= 1);
    CHECK(std::abs(b - 201) <= 1);
    CHECK(a == 3);
}

TEST_CASE("a 4x multisampled host pass resolves to the 1x image within 1 inside shapes") {
    RenderFixture f;
    const VkDevice d = f.dev.device();
    constexpr VkFormat kFormat = VK_FORMAT_R8G8B8A8_UNORM;
    constexpr VkExtent2D kSize{vt::kParitySize, vt::kParitySize};

    // The host's pass: a 4x attachment cleared and resolved into a 1x one.
    VkAttachmentDescription attachments[2]{};
    attachments[0].format = kFormat;
    attachments[0].samples = VK_SAMPLE_COUNT_4_BIT;
    attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachments[0].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    attachments[0].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    attachments[1] = attachments[0];
    attachments[1].samples = VK_SAMPLE_COUNT_1_BIT;
    attachments[1].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachments[1].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    const VkAttachmentReference color{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    const VkAttachmentReference resolve{1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &color;
    subpass.pResolveAttachments = &resolve;
    VkSubpassDependency deps[2]{};
    deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    deps[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    deps[1].dstStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    deps[1].dstAccessMask = VK_ACCESS_MEMORY_READ_BIT;
    VkRenderPassCreateInfo rpi{};
    rpi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    rpi.attachmentCount = 2;
    rpi.pAttachments = attachments;
    rpi.subpassCount = 1;
    rpi.pSubpasses = &subpass;
    rpi.dependencyCount = 2;
    rpi.pDependencies = deps;
    HostPassObjects owned(f);
    VkRenderPass& rp = owned.rp;
    REQUIRE(f.fns.device.vkCreateRenderPass(d, &rpi, nullptr, &rp) == VK_SUCCESS);

    const VkImage msImage = f.makeImage(kFormat, kSize, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, VK_SAMPLE_COUNT_4_BIT);
    const VkImage resolved = f.makeImage(kFormat, kSize, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    const VkImageView views[2]{f.viewOf(msImage, kFormat), f.viewOf(resolved, kFormat)};
    VkFramebufferCreateInfo fbi{};
    fbi.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    fbi.renderPass = rp;
    fbi.attachmentCount = 2;
    fbi.pAttachments = views;
    fbi.width = kSize.width;
    fbi.height = kSize.height;
    fbi.layers = 1;
    VkFramebuffer& fb = owned.fb;
    REQUIRE(f.fns.device.vkCreateFramebuffer(d, &fbi, nullptr, &fb) == VK_SUCCESS);

    TargetDesc desc;
    desc.format = kFormat;
    desc.samples = VK_SAMPLE_COUNT_4_BIT;
    desc.renderPass = rp;
    std::string error;
    const std::optional<TargetId> msTarget = f.renderer->addTarget(desc, &error);
    REQUIRE_MESSAGE(msTarget.has_value(), error);
    vt::createParityTextures(*f.renderer);

    for (const vt::ParityScene& scene : vt::parityScenes()) {
        wb::DrawList dl;
        scene.build(dl);
        const auto single = f.renderList(dl, kFormat, Mode::RenderPass, {{0, 0, 0, 1}}, kSize);

        const wb::FrameOutput fo = RenderFixture::frame(dl, wb::WindowId{1}, vt::kParitySize, vt::kParitySize);
        f.renderer->render({&fo, 1});
        Frame frame = f.renderer->takeFrame();
        VkCommandBuffer cmd = f.begin();
        CHECK(f.renderer->prepare(frame, cmd, 0));
        VkClearValue clear{};
        clear.color = {{0, 0, 0, 1}};
        VkRenderPassBeginInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        bi.renderPass = rp;
        bi.framebuffer = fb;
        bi.renderArea = {{0, 0}, kSize};
        bi.clearValueCount = 1;
        bi.pClearValues = &clear;
        f.fns.device.vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
        CHECK(f.renderer->draw(frame, wb::WindowId{1}, cmd, {*msTarget, kSize, 0}));
        f.fns.device.vkCmdEndRenderPass(cmd);
        f.submitAndWait(cmd);
        const auto multi = f.readback(resolved, kFormat, kSize, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);

        const auto inside = awayFromEdges(single, vt::kParitySize, vt::kParitySize);
        int compared = 0, worst = 0, worstX = 0, worstY = 0;
        for (int y = 0; y < vt::kParitySize; ++y)
            for (int x = 0; x < vt::kParitySize; ++x) {
                if (!inside[y * vt::kParitySize + x]) continue;
                ++compared;
                for (int c = 0; c < 4; ++c) {
                    const std::size_t i = (static_cast<std::size_t>(y) * vt::kParitySize + x) * 4 + c;
                    const int diff = std::abs(int{single[i]} - int{multi[i]});
                    if (diff > worst) {
                        worst = diff;
                        worstX = x;
                        worstY = y;
                    }
                }
            }
        CHECK_MESSAGE(compared > 0, "scene \"" << scene.name << "\" has no pixel 2 px from an edge");
        CHECK_MESSAGE(worst <= 1, "scene \"" << scene.name << "\": 4x vs 1x differs by " << worst << " at (" << worstX
                                             << ", " << worstY << ")");
    }
}

TEST_CASE("a host depth attachment is left untouched") {
    WB_VK_EACH_MODE(mode)
    RenderFixture f;
    WB_VK_REQUIRE_MODE(f, mode)
    const VkDevice d = f.dev.device();
    constexpr VkFormat kColor = VK_FORMAT_R8G8B8A8_UNORM;
    constexpr VkFormat kDepth = VK_FORMAT_D32_SFLOAT;
    VkFormatProperties props{};
    f.fns.instance.vkGetPhysicalDeviceFormatProperties(f.dev.physicalDevice(), kDepth, &props);
    if (!(props.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)) {
        MESSAGE("the device has no D32_SFLOAT depth attachment: not exercised");
        return;
    }
    const HostTarget color = f.makeTarget(kColor, kExtent);
    const VkImage depth = f.makeImage(kDepth, kExtent, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
    const VkImageView depthView = f.viewOf(depth, kDepth, VK_IMAGE_ASPECT_DEPTH_BIT);
    VkClearValue clears[2]{};
    clears[0].color = {{0, 0, 0, 1}};
    clears[1].depthStencil = {0.25f, 0};

    TargetDesc desc;
    desc.format = kColor;
    HostPassObjects owned(f);
    VkRenderPass& rp = owned.rp;
    VkFramebuffer& fb = owned.fb;
    if (mode == Mode::RenderPass) {
        VkAttachmentDescription attachments[2]{};
        attachments[0].format = kColor;
        attachments[0].samples = VK_SAMPLE_COUNT_1_BIT;
        attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachments[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachments[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        attachments[0].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        attachments[1] = attachments[0];
        attachments[1].format = kDepth;
        attachments[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        const VkAttachmentReference colorRef{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        const VkAttachmentReference depthRef{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &colorRef;
        subpass.pDepthStencilAttachment = &depthRef;
        VkSubpassDependency deps[2]{};
        deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
        deps[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                               VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        deps[0].dstStageMask = deps[0].srcStageMask;
        deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        deps[1].srcStageMask = deps[0].srcStageMask;
        deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        deps[1].dstStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        deps[1].dstAccessMask = VK_ACCESS_MEMORY_READ_BIT;
        VkRenderPassCreateInfo rpi{};
        rpi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        rpi.attachmentCount = 2;
        rpi.pAttachments = attachments;
        rpi.subpassCount = 1;
        rpi.pSubpasses = &subpass;
        rpi.dependencyCount = 2;
        rpi.pDependencies = deps;
        REQUIRE(f.fns.device.vkCreateRenderPass(d, &rpi, nullptr, &rp) == VK_SUCCESS);
        const VkImageView views[2]{color.view, depthView};
        VkFramebufferCreateInfo fbi{};
        fbi.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fbi.renderPass = rp;
        fbi.attachmentCount = 2;
        fbi.pAttachments = views;
        fbi.width = kExtent.width;
        fbi.height = kExtent.height;
        fbi.layers = 1;
        REQUIRE(f.fns.device.vkCreateFramebuffer(d, &fbi, nullptr, &fb) == VK_SUCCESS);
        desc.renderPass = rp;
    } else {
        // Dynamic rendering: the desc names the depth format the host binds.
        desc.depthFormat = kDepth;
    }
    std::string error;
    const std::optional<TargetId> target = f.renderer->addTarget(desc, &error);
    REQUIRE_MESSAGE(target.has_value(), error);

    wb::DrawList dl;
    wb::Painter p(dl, 1, kFull);
    p.fillRect(kFull, {255, 0, 0, 255});
    p.fillRoundedRect({8, 8, 48, 48}, 10, {0, 255, 0, 128});
    const wb::FrameOutput fo = RenderFixture::frame(dl);
    f.renderer->render({&fo, 1});
    Frame frame = f.renderer->takeFrame();
    VkCommandBuffer cmd = f.begin();
    CHECK(f.renderer->prepare(frame, cmd, 0));
    if (mode == Mode::RenderPass) {
        VkRenderPassBeginInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        bi.renderPass = rp;
        bi.framebuffer = fb;
        bi.renderArea = {{0, 0}, kExtent};
        bi.clearValueCount = 2;
        bi.pClearValues = clears;
        f.fns.device.vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
    } else {
        VkImageMemoryBarrier barriers[2]{};
        for (VkImageMemoryBarrier& b : barriers) {
            b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        }
        barriers[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        barriers[0].newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        barriers[0].image = color.image;
        barriers[0].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        barriers[1].dstAccessMask =
            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        barriers[1].newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        barriers[1].image = depth;
        barriers[1].subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
        f.fns.device.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                          VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                              VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                              VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                                          0, 0, nullptr, 0, nullptr, 2, barriers);
        VkRenderingAttachmentInfo colorInfo{};
        colorInfo.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        colorInfo.imageView = color.view;
        colorInfo.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        colorInfo.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        colorInfo.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        colorInfo.clearValue = clears[0];
        VkRenderingAttachmentInfo depthInfo = colorInfo;
        depthInfo.imageView = depthView;
        depthInfo.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        depthInfo.clearValue = clears[1];
        VkRenderingInfo ri{};
        ri.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
        ri.renderArea = {{0, 0}, kExtent};
        ri.layerCount = 1;
        ri.colorAttachmentCount = 1;
        ri.pColorAttachments = &colorInfo;
        ri.pDepthAttachment = &depthInfo;
        f.fns.device.vkCmdBeginRendering(cmd, &ri);
    }
    CHECK(f.renderer->draw(frame, wb::WindowId{1}, cmd, {*target, kExtent, 0}));
    if (mode == Mode::RenderPass) f.fns.device.vkCmdEndRenderPass(cmd);
    else f.fns.device.vkCmdEndRendering(cmd);
    f.submitAndWait(cmd);

    const auto pixels = f.read(color);
    CHECK(f.px(pixels, 60, 60) == Px{255, 0, 0, 255});  // WidgetBox drew
    const std::vector<float> depths =
        f.readbackDepth(depth, kExtent, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    REQUIRE(depths.size() == std::size_t{kExtent.width} * kExtent.height);
    std::size_t changed = 0;
    for (const float v : depths) changed += v != 0.25f ? 1 : 0;
    CHECK_MESSAGE(changed == 0, changed << " depth texels changed, e.g. (32, 32) = " << depths[32 * 64 + 32]);

}
