// Skins on wb::vulkan::Renderer (3d, Decisions "Crispness and parity"): the SDL3 renderer's skin
// cases (tests/sdl3/gpu/test_gpu_skins.cpp) with the same names and values, plus device loss with
// a skin bound to an external through the resolver. Every skin is drawn by real widgets through a
// Context, on R8G8B8A8_UNORM targets cleared to transparent black; validation is an assertion in
// every case (vt::VkFixture, vt::ValidationScope).
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "renderer_detail.hpp"
#include "vk_support.hpp"
#include "widgetbox/effects.hpp"
#include "widgetbox/skin.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widgetbox.hpp"

namespace wb::vulkan::test {
// tests/shaders/compiled/custom_tint.frag.spv, embedded by tests/CMakeLists.txt.
extern const unsigned char custom_tint_frag_spv[];
extern const std::size_t custom_tint_frag_spv_size;
}  // namespace wb::vulkan::test

namespace vt = wb::vulkan::test;
using vt::HostTarget;
using vt::Mode;
using vt::Px;
using vt::pxNear;
using vt::RenderFixture;
using wb::vulkan::Frame;
using wb::vulkan::ImageTarget;
using wb::vulkan::Renderer;
using wb::vulkan::RendererCreateInfo;
using wb::vulkan::TargetDesc;
using wb::vulkan::TargetId;

namespace {

using Image = std::vector<std::uint8_t>;

constexpr VkFormat kUnorm = VK_FORMAT_R8G8B8A8_UNORM;
constexpr VkClearColorValue kClear{{0, 0, 0, 0}};
constexpr VkImageLayout kRead = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
constexpr int kArt = 24;  // the art is 24 x 24 texels, sliced 6 on every side

// The art's texels: opaque, every one distinct.
Px artTexel(int x, int y) { return {8 + 10 * x, 8 + 10 * y, (37 * x + 59 * y) % 256, 255}; }
// The cross-fade's other image: opaque, other colours.
Px otherTexel(int x, int y) { return {250 - 9 * x, 30 + 7 * y, 200 - 5 * x - 3 * y, 255}; }

// The bleed atlas: 40 x 40 opaque red, with the art's region {8, 8, 24, 24} holding texels whose
// red is at most kBleedRed.
constexpr int kAtlas = 40;
constexpr int kBleedRed = 4 * (kArt - 1);
Px atlasTexel(int x, int y) {
    const bool inside = x >= 8 && x < 8 + kArt && y >= 8 && y < 8 + kArt;
    if (!inside) return {255, 0, 0, 255};
    return {4 * (x - 8), 8 + 10 * (y - 8), 200, 255};
}

template <class Texel>
std::vector<std::byte> pixels(int w, int h, Texel texel) {
    std::vector<std::byte> px(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const Px p = texel(x, y);
            for (std::size_t c = 0; c < 4; ++c)
                px[(static_cast<std::size_t>(y * w + x)) * 4 + c] = static_cast<std::byte>(p[c]);
        }
    return px;
}

std::vector<std::byte> solid(int w, int h, Px c) {
    return pixels(w, h, [c](int, int) { return c; });
}

// A widget that draws nothing but its own skin (Widget::paint), styled as "SkinBox".
struct SkinBox : wb::Widget {
    std::string_view typeName() const override { return "SkinBox"; }
};

// A SkinBox at `edges` (left, top, right, bottom) on `canvas`, skinned with `skin`.
SkinBox& boxAt(wb::Widget& canvas, wb::Insets edges, const wb::PartSkin& skin) {
    auto& b = canvas.add<SkinBox>();
    b.layout().offsets = edges;
    b.setSkin(skin);
    return b;
}

wb::Insets edgesOf(wb::Rect r) { return {r.x, r.y, r.x + r.w, r.y + r.h}; }

wb::NineSlice skinOf(wb::TextureId tex, wb::Size size, float density = 1, wb::Rect region = {}) {
    wb::NineSlice n;
    n.texture = tex;
    n.textureSize = size;
    n.region = region;
    n.slice = {6, 6, 6, 6};
    n.density = density;
    return n;
}

// One frame of `ctx` (render, takeFrame, prepare, a render-pass host pass on a fresh `extent`
// target cleared to transparent black, draw), waited and read back.
Image renderCtx(RenderFixture& f, wb::Context& ctx, const wb::Window& w, VkExtent2D extent) {
    ctx.render();
    Frame frame = f.renderer->takeFrame();
    REQUIRE_FALSE(frame.empty());
    const HostTarget t = f.makeTarget(kUnorm, extent);
    VkCommandBuffer cmd = f.begin();
    CHECK(f.renderer->prepare(frame, cmd, 0));
    f.beginPass(cmd, t, Mode::RenderPass, kClear);
    CHECK(f.renderer->draw(frame, w.id(), cmd, {f.target(kUnorm, Mode::RenderPass), extent, 0}));
    f.endPass(cmd, Mode::RenderPass);
    f.submitAndWait(cmd);
    return f.read(t);
}

VkExtent2D square(int px) { return {static_cast<std::uint32_t>(px), static_cast<std::uint32_t>(px)}; }

// Checks that the w x h pixels of `img` at (x0, y0) equal want(x, y) within `tolerance`, naming
// the first mismatch.
template <class Want>
void expectPixels(const RenderFixture& f, const Image& img, int x0, int y0, int w, int h, Want want, int tolerance,
                  const std::string& what) {
    int wrong = 0;
    std::string first;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const Px got = f.px(img, x0 + x, y0 + y), expected = want(x, y);
            if (pxNear(got, expected, tolerance)) continue;
            if (wrong++ == 0)
                first = "(" + std::to_string(x) + ", " + std::to_string(y) + "): got " + vt::str(got) + ", want " +
                        vt::str(expected);
        }
    CHECK_MESSAGE(wrong == 0, what << ": " << wrong << " pixels differ, first at " << first);
}

// A host image: COLOR_ATTACHMENT (render to image), SAMPLED (an external) and TRANSFER_DST (cleared
// by the test), with its view; released with the fixture.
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

// A host image of `extent` cleared to `color` in its own submission and left in
// SHADER_READ_ONLY_OPTIMAL (an external image's contents).
HostImage clearedImage(vt::VkFixture& f, VkExtent2D extent, const Px& color) {
    const HostImage h = makeHostImage(f, extent);
    const vt::DeviceFns& d = f.fns.device;
    VkCommandBuffer cmd = f.begin();
    const VkImageMemoryBarrier toDst = barrier(h.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                               0, VK_ACCESS_TRANSFER_WRITE_BIT);
    d.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                           nullptr, 1, &toDst);
    VkClearColorValue c{};
    for (std::size_t i = 0; i < 4; ++i) c.float32[i] = static_cast<float>(color[i]) / 255.0f;
    const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    d.vkCmdClearColorImage(cmd, h.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &c, 1, &range);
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

TargetId imageTarget(Renderer& r) {
    std::string error;
    const std::optional<TargetId> id = r.addTarget(imageDesc(), &error);
    REQUIRE_MESSAGE(id.has_value(), error);
    return *id;
}

ImageTarget imageInfo(TargetId target, const HostImage& h) {
    ImageTarget t;
    t.target = target;
    t.image = h.image;
    t.view = h.view;
    t.extent = h.extent;
    t.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    t.newLayout = kRead;
    t.clear = true;
    t.clearColor = kClear;
    return t;
}

// The host draws texture `tex` (w x h texels) 1:1 into a new host image with renderToImage (its
// own window id, nearest), leaving it in SHADER_READ_ONLY_OPTIMAL: an external holding the
// texture's texels.
HostImage copyToHostImage(RenderFixture& f, wb::TextureId tex, int w, int h) {
    const HostImage out = makeHostImage(f, {static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h)});
    const TargetId target = imageTarget(*f.renderer);
    const auto fw = static_cast<float>(w), fh = static_cast<float>(h);
    wb::DrawList dl;
    {
        wb::Painter p(dl, 1, {0, 0, fw, fh});
        p.image(tex, {0, 0, fw, fh}, {0, 0, 1, 1}, {255, 255, 255, 255}, wb::TextureFilter::Nearest);
    }
    constexpr wb::WindowId kHost{77};
    const wb::FrameOutput fo{kHost, {fw, fh}, 1, &dl};
    f.renderer->render({&fo, 1});
    Frame frame = f.renderer->takeFrame();
    VkCommandBuffer cmd = f.begin();
    CHECK(f.renderer->prepare(frame, cmd, 0));
    CHECK(f.renderer->renderToImage(frame, kHost, cmd, imageInfo(target, out)));
    f.submitAndWait(cmd);
    return out;
}

std::vector<std::uint32_t> tintSpirv() {
    std::vector<std::uint32_t> words(vt::custom_tint_frag_spv_size / 4);
    std::memcpy(words.data(), vt::custom_tint_frag_spv, words.size() * 4);
    return words;
}

// Pixels of `img` equal to `want` within `tolerance`.
std::size_t count(const Image& img, const Px& want, int tolerance) {
    std::size_t n = 0;
    for (std::size_t i = 0; i + 3 < img.size(); i += 4)
        n += pxNear(Px{img[i], img[i + 1], img[i + 2], img[i + 3]}, want, tolerance);
    return n;
}

}  // namespace

TEST_CASE("a skin at its own density is texel-exact") {
    // The art's density equals the scale, so every cell is 1:1: the corners, the edges and the
    // centre all land texel for pixel, sampled linear and nearest.
    RenderFixture f;
    for (const float scale : {1.f, 1.5f, 2.f, 3.f}) {
        CAPTURE(scale);
        wb::Context ctx;
        ctx.setRenderer(f.renderer.get());
        const wb::TextureId art =
            ctx.createTexture({kArt, kArt, wb::PixelFormat::RGBA8}, pixels(kArt, kArt, artTexel));
        auto& w = ctx.createWindow({.size{96, 96}, .dpiScale = scale});
        auto& canvas = w.root().add<wb::Canvas>();
        // Whole pixels at every scale: 12 and 48 px from the corner, 24 px wide.
        const float side = kArt / scale;
        boxAt(canvas, edgesOf({12 / scale, 12 / scale, side, side}),
              wb::PartSkin{.skin = skinOf(art, {kArt, kArt}, scale)});
        boxAt(canvas, edgesOf({48 / scale, 12 / scale, side, side}),
              wb::PartSkin{.skin = skinOf(art, {kArt, kArt}, scale), .imageFilter = wb::TextureFilter::Nearest});
        ctx.update(0);
        const Image img = renderCtx(f, ctx, w, square(static_cast<int>(std::lround(96 * scale))));
        expectPixels(f, img, 12, 12, kArt, kArt, artTexel, 0, "linear");
        expectPixels(f, img, 48, 12, kArt, kArt, artTexel, 0, "nearest");
        ctx.setRenderer(nullptr);
    }
}

TEST_CASE("an atlas neighbour never bleeds into a scaled skin") {
    // The region's neighbours are opaque red; the art's red is at most kBleedRed. Skins magnified,
    // minified (0.75) and stretched at fractional positions, linear and nearest.
    RenderFixture f;
    for (const float scale : {0.75f, 1.5f, 2.f, 3.f}) {
        CAPTURE(scale);
        wb::Context ctx;
        ctx.setRenderer(f.renderer.get());
        const wb::TextureId atlas =
            ctx.createTexture({kAtlas, kAtlas, wb::PixelFormat::RGBA8}, pixels(kAtlas, kAtlas, atlasTexel));
        auto& w = ctx.createWindow({.size{128, 64}, .dpiScale = scale});
        auto& canvas = w.root().add<wb::Canvas>();
        const wb::NineSlice skin = skinOf(atlas, {kAtlas, kAtlas}, 1, {8, 8, kArt, kArt});
        const wb::Rect boxes[]{{3.3f, 4.7f, 24, 24}, {30.5f, 2.25f, 60, 40}, {94.2f, 6.6f, 14, 12},
                               {100, 24.4f, 20, 36}, {4.6f, 34.3f, 22.7f, 25.1f}};
        for (const wb::Rect& b : boxes) boxAt(canvas, edgesOf(b), wb::PartSkin{.skin = skin});
        boxAt(canvas, edgesOf({40.4f, 44.6f, 50.3f, 17.1f}),
              wb::PartSkin{.skin = skin, .imageFilter = wb::TextureFilter::Nearest});
        ctx.update(0);
        const VkExtent2D extent{static_cast<std::uint32_t>(std::lround(128 * scale)),
                                static_cast<std::uint32_t>(std::lround(64 * scale))};
        const Image img = renderCtx(f, ctx, w, extent);
        int maxRed = 0, drawn = 0;
        for (std::size_t i = 0; i + 3 < img.size(); i += 4) {
            maxRed = std::max(maxRed, int{img[i]});
            drawn += img[i + 3] != 0;
        }
        CHECK(maxRed <= kBleedRed);
        CHECK(drawn > static_cast<int>(2000 * scale * scale));  // the skins drew
        ctx.setRenderer(nullptr);
    }
}

TEST_CASE("a tinted skin multiplies its texels within 1") {
    RenderFixture f;
    wb::Context ctx;
    ctx.setRenderer(f.renderer.get());
    const wb::TextureId art = ctx.createTexture({kArt, kArt, wb::PixelFormat::RGBA8}, pixels(kArt, kArt, artTexel));
    auto& w = ctx.createWindow({.size{64, 64}});
    auto& canvas = w.root().add<wb::Canvas>();
    const wb::Color tint{200, 100, 50, 255};
    boxAt(canvas, edgesOf({8, 8, kArt, kArt}), wb::PartSkin{.skin = skinOf(art, {kArt, kArt}), .skinTint = tint});
    ctx.update(0);
    const Image img = renderCtx(f, ctx, w, square(64));
    const auto tinted = [&tint](int x, int y) {
        const Px a = artTexel(x, y);
        const auto times = [](int c, int k) { return static_cast<int>(std::lround(c * k / 255.0)); };
        return Px{times(a[0], tint.r), times(a[1], tint.g), times(a[2], tint.b), 255};
    };
    expectPixels(f, img, 8, 8, kArt, kArt, tinted, 1, "tinted");
    ctx.setRenderer(nullptr);
}

TEST_CASE("a cross-fade at 0.5 matches the reference blend within 1") {
    // The skin changes with the Disabled state over a 1 s linear transition: half-way through, the
    // outgoing skin is drawn opaque and the incoming one over it at 0.5.
    RenderFixture f;
    wb::Context ctx;
    ctx.setRenderer(f.renderer.get());
    auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    theme->rule({.type = "SkinBox"}, {.transitionSeconds = 1, .transitionEase = wb::Ease::Linear});
    ctx.setTheme(theme);
    const wb::TextureId from =
        ctx.createTexture({kArt, kArt, wb::PixelFormat::RGBA8}, pixels(kArt, kArt, artTexel));
    const wb::TextureId to = ctx.createTexture({kArt, kArt, wb::PixelFormat::RGBA8}, pixels(kArt, kArt, otherTexel));
    auto& w = ctx.createWindow({.size{64, 64}});
    auto& canvas = w.root().add<wb::Canvas>();
    auto& box = boxAt(canvas, edgesOf({8, 8, kArt, kArt}), wb::PartSkin{.skin = skinOf(from, {kArt, kArt})});
    box.setSkin("", wb::WidgetState::Disabled, wb::PartSkin{.skin = skinOf(to, {kArt, kArt})});
    ctx.update(0);
    box.setEnabled(false);
    ctx.update(0);
    ctx.update(0.5);
    REQUIRE(box.style().skinMix == doctest::Approx(0.5f));
    REQUIRE(box.style().skinFrom.has_value());
    const Image img = renderCtx(f, ctx, w, square(64));
    const auto blend = [](int x, int y) {
        const Px a = artTexel(x, y), b = otherTexel(x, y);
        Px out{};
        for (std::size_t c = 0; c < 4; ++c) out[c] = static_cast<int>(std::lround(0.5 * a[c] + 0.5 * b[c]));
        return out;
    };
    expectPixels(f, img, 8, 8, kArt, kArt, blend, 1, "cross-fade");
    ctx.setRenderer(nullptr);
}

TEST_CASE("an external texture draws as a nine-slice skin") {
    // The host's image (a VkImageView registered with registerExternal) holds the art; drawn as a
    // stretched nine-slice it matches the same skin drawn from a texture the Context created.
    RenderFixture f;
    wb::Context ctx;
    ctx.setRenderer(f.renderer.get());
    const wb::TextureId art = ctx.createTexture({kArt, kArt, wb::PixelFormat::RGBA8}, pixels(kArt, kArt, artTexel));
    const HostImage host = copyToHostImage(f, art, kArt, kArt);
    CHECK(f.readback(host.image, kUnorm, host.extent, kRead) == [] {
        const std::vector<std::byte> px = pixels(kArt, kArt, artTexel);
        Image out(px.size());
        for (std::size_t i = 0; i < px.size(); ++i) out[i] = static_cast<std::uint8_t>(px[i]);
        return out;
    }());
    const wb::TextureId external = f.renderer->registerExternal(ctx, host.view, kRead, kArt, kArt);
    REQUIRE(external != wb::TextureId::Invalid);
    auto& w = ctx.createWindow({.size{128, 64}});
    auto& canvas = w.root().add<wb::Canvas>();
    boxAt(canvas, edgesOf({4.5f, 4.25f, 56, 50}), wb::PartSkin{.skin = skinOf(external, {kArt, kArt})});
    boxAt(canvas, edgesOf({68.5f, 4.25f, 56, 50}), wb::PartSkin{.skin = skinOf(art, {kArt, kArt})});
    ctx.update(0);
    const Image img = renderCtx(f, ctx, w, {128, 64});
    expectPixels(f, img, 0, 0, 64, 64, [&](int x, int y) { return f.px(img, 64 + x, y); }, 0, "external vs created");
    CHECK(f.px(img, 30, 30)[3] == 255);  // it drew
    ctx.destroyTexture(external);       // unbind before the host destroys its view
    ctx.setRenderer(nullptr);
}

TEST_CASE("a skin whose name rebinds to a new external shows it in the next frame") {
    RenderFixture f;
    wb::Context ctx;
    ctx.setRenderer(f.renderer.get());
    constexpr Px kGreen{0, 204, 0, 255}, kBlue{0, 0, 221, 255};
    const HostImage first = clearedImage(f, {16, 16}, kGreen);
    const HostImage second = clearedImage(f, {16, 16}, kBlue);
    wb::TextureId bound = f.renderer->registerExternal(ctx, first.view, kRead, 16, 16);
    int calls = 0;
    ctx.setTextureResolver([&](std::string_view name) -> std::optional<wb::TextureRef> {
        ++calls;
        if (name != "viewport") return std::nullopt;
        return wb::TextureRef{bound, {16, 16}, {}, 1};
    });
    auto& w = ctx.createWindow({.size{64, 64}});
    auto& canvas = w.root().add<wb::Canvas>();
    wb::NineSlice named;
    named.name = ctx.textureName("viewport");
    boxAt(canvas, edgesOf({16, 16, 32, 32}), wb::PartSkin{.skin = named});
    ctx.update(0);
    CHECK(f.px(renderCtx(f, ctx, w, square(64)), 32, 32) == kGreen);
    CHECK(calls == 1);

    // The host registers a new external and rebinds the name: the very next frame shows it.
    const wb::TextureId old = bound;
    bound = f.renderer->registerExternal(ctx, second.view, kRead, 16, 16);
    ctx.refreshTextureName("viewport");
    ctx.update(1.0 / 60);
    CHECK(calls == 2);
    CHECK(f.px(renderCtx(f, ctx, w, square(64)), 32, 32) == kBlue);
    ctx.destroyTexture(old);
    ctx.destroyTexture(bound);
    ctx.setRenderer(nullptr);
}

TEST_CASE("a skin bound to an external survives device loss through the resolver") {
    // 3b's injected loss on an embedded host: the old external dies with the device, and only
    // resume() asks the resolver again (Context::resume marks every name pending); the resolver
    // then registers the host's new image. The stale id is not destroyed until after that frame,
    // since destroyTexture would itself mark the name pending.
    vt::ValidationScope validation;
    wb::vulkan::Device& dev = vt::device();
    std::string error;
    auto renderer = Renderer::create(dev.rendererInfo(2), &error);
    REQUIRE_MESSAGE(renderer != nullptr, error);
    const TargetId target = imageTarget(*renderer);
    constexpr Px kGreen{0, 204, 0, 255};
    constexpr VkExtent2D kExtent{64, 64};
    wb::Context ctx;
    ctx.setRenderer(renderer.get());
    VkImageView view = VK_NULL_HANDLE;  // the host's current image, or none
    wb::TextureId bound = wb::TextureId::Invalid;
    int calls = 0, registrations = 0;
    ctx.setTextureResolver([&](std::string_view name) -> std::optional<wb::TextureRef> {
        ++calls;
        if (name != "viewport" || view == VK_NULL_HANDLE) return std::nullopt;
        if (bound == wb::TextureId::Invalid) {
            bound = renderer->registerExternal(ctx, view, kRead, 16, 16);
            ++registrations;
        }
        return wb::TextureRef{bound, {16, 16}, {}, 1};
    });
    wb::Window& w = ctx.createWindow({.size{64, 64}});
    auto& canvas = w.root().add<wb::Canvas>();
    wb::NineSlice named;
    named.name = ctx.textureName("viewport");
    boxAt(canvas, edgesOf({16, 16, 32, 32}), wb::PartSkin{.skin = named});
    // One frame (update, render, prepare, renderToImage into a fresh host image), read back.
    const auto frame = [&](vt::VkFixture& f) {
        const HostImage out = makeHostImage(f, kExtent);
        ctx.update(1.0 / 60);
        ctx.render();
        Frame fr = renderer->takeFrame();
        REQUIRE_FALSE(fr.empty());
        VkCommandBuffer cmd = f.begin();
        CHECK(renderer->prepare(fr, cmd, 0));
        CHECK(renderer->renderToImage(fr, w.id(), cmd, imageInfo(target, out)));
        f.submitAndWait(cmd);
        return f.readback(out.image, kUnorm, out.extent, kRead);
    };
    Image before;
    wb::TextureId stale = wb::TextureId::Invalid;
    {
        vt::VkFixture f(dev);
        const HostImage ext = clearedImage(f, {16, 16}, kGreen);
        view = ext.view;
        before = frame(f);
        CHECK(calls == 1);
        CHECK(registrations == 1);
        CHECK(count(before, kGreen, 0) == 32 * 32);

        wb::vulkan::detail::DeviceAccess::injectDeviceLost(dev);
        CHECK(dev.lost());
        CHECK_FALSE(dev.waitIdle());
        renderer->setDeviceLost();  // the host saw VK_ERROR_DEVICE_LOST
        ctx.deviceLost();
        renderer->releaseDevice();
        // The host's image goes with the device: it forgets the binding (destroying the stale id
        // only after recovery) and has no image until it makes a new one.
        stale = std::exchange(bound, wb::TextureId::Invalid);
        view = VK_NULL_HANDLE;
        ctx.update(1.0 / 60);
        CHECK(calls == 1);  // nothing asks the resolver while the device is lost
    }  // the host's own objects go before its device is replaced
    REQUIRE_MESSAGE(dev.recreateDevice(&error), error);
    RendererCreateInfo info = dev.rendererInfo(2);
    info.targets.push_back(imageDesc());
    REQUIRE_MESSAGE(renderer->recreate(info, &error), error);

    vt::VkFixture f(dev);
    const HostImage ext = clearedImage(f, {16, 16}, kGreen);
    view = ext.view;
    CHECK(calls == 1);
    ctx.resume();
    const Image after = frame(f);
    CHECK(calls == 2);  // resume() asked again
    CHECK(registrations == 2);
    CHECK(bound != stale);
    CHECK(renderer->hasExternalTexture(bound));
    const vt::PixelDiff d = vt::maxDiff(before, after, kExtent.width);
    CHECK_MESSAGE(d.diff == 0, vt::str(d));
    ctx.destroyTexture(stale);
    ctx.destroyTexture(bound);
    ctx.setRenderer(nullptr);
}

TEST_CASE("a part with a custom shader composites through it") {
    // A theme part rule gives Slider::thumb a skin and 3c's custom_tint shader (red times 0): the
    // thumb is drawn through a layer and composited by the shader.
    RenderFixture f;
    std::string error;
    const wb::ShaderId id = f.renderer->registerShader(tintSpirv(), &error);
    REQUIRE_MESSAGE(id != wb::ShaderId::Invalid, error);
    constexpr Px kArtColour{200, 150, 100, 255}, kShaded{0, 150, 100, 255};
    const auto frame = [&](bool shaded) {
        wb::Context ctx;
        ctx.setRenderer(f.renderer.get());
        const wb::TextureId art = ctx.createTexture({8, 8, wb::PixelFormat::RGBA8}, solid(8, 8, kArtColour));
        wb::NineSlice n;
        n.texture = art;
        n.textureSize = {8, 8};
        wb::StylePatch thumb{.borderWidth = 0.f, .skin = n, .clearShadow = true};
        if (shaded) {
            wb::CustomShader s;
            s.id = id;
            s.params = {0, 1, 1, 1};
            thumb.shader = s;
        }
        auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
        theme->rule({.type = "Slider", .part = "thumb"}, thumb);
        ctx.setTheme(theme);
        auto& w = ctx.createWindow({.size{128, 48}});
        w.root().add<wb::Slider>(0.f, 1.f, 0.5f);
        ctx.update(0);
        const Renderer::Stats before = f.renderer->stats();
        Image img = renderCtx(f, ctx, w, {128, 48});
        CHECK(f.renderer->stats().layerPasses + f.renderer->stats().layerCacheHits ==
              before.layerPasses + before.layerCacheHits + (shaded ? 1 : 0));
        ctx.setRenderer(nullptr);
        return img;
    };
    const Image plain = frame(false), shaded = frame(true);
    const std::size_t thumbPixels = count(plain, kArtColour, 0);
    CHECK(thumbPixels >= 100);
    CHECK(count(shaded, kArtColour, 1) == 0);
    CHECK(count(shaded, kShaded, 1) == thumbPixels);
}
