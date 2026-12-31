// Effects on the Vulkan renderer (3c): the SDL3 renderer's effect cases
// (tests/sdl3/gpu/test_gpu_effects.cpp) ported with their values, on a 128 x 128 R8G8B8A8_UNORM
// target, plus the Vulkan-only cases: plain content without prepare, render to image, frames in
// flight, device recovery, both host pass modes and the allocation budget. Every case runs on the
// validated device (VkFixture fails it on any validation message) unless it says otherwise.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "alloc_counter.hpp"
#include "renderer_detail.hpp"
#include "skin_screen.hpp"
#include "vk_support.hpp"
#include "widgetbox/detail/effect_plan.hpp"
#include "widgetbox/effects.hpp"
#include "widgetbox/widgetbox.hpp"

namespace vt = wb::vulkan::test;
using vt::HostTarget;
using vt::Mode;
using vt::Px;
using vt::pxNear;
using vt::RenderFixture;
using vt::Submitted;
using wb::vulkan::Frame;
using wb::vulkan::ImageTarget;
using wb::vulkan::PrepareInfo;
using wb::vulkan::Renderer;
using wb::vulkan::SceneImage;
using wb::vulkan::TargetDesc;
using wb::vulkan::TargetId;
using wb::vulkan::detail::RendererAccess;

namespace wb::vulkan::test {
// tests/shaders/hash_noise.frag, embedded by tests/CMakeLists.txt.
extern const unsigned char hash_noise_frag_spv[];
extern const std::size_t hash_noise_frag_spv_size;
}  // namespace wb::vulkan::test

namespace {

constexpr VkFormat kFormat = VK_FORMAT_R8G8B8A8_UNORM;
constexpr int kSize = 128;
constexpr VkExtent2D kExtent{kSize, kSize};
constexpr wb::Color kWhite{255, 255, 255, 255};
constexpr VkClearColorValue kClear{{0, 0, 0, 0}};
constexpr VkClearColorValue kBlack{{0, 0, 0, 1}};
constexpr VkImageLayout kRead = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
constexpr wb::WindowId kWindow{1};

using Image = std::vector<std::uint8_t>;
using Stats = wb::vulkan::Renderer::Stats;

#define WB_CHECK_PX(actual, expected, tolerance) \
    CHECK_MESSAGE(pxNear((actual), (expected), (tolerance)), "got " << (actual) << ", want " << (expected))

Image render(RenderFixture& f, const wb::DrawList& dl, VkClearColorValue clear = kClear, Mode mode = Mode::RenderPass,
             VkFormat format = kFormat) {
    return f.renderList(dl, format, mode, clear, kExtent);
}

// The layout-unit viewport of a 128 px target at `scale`.
wb::Rect viewport(float scale) { return {0, 0, kSize / scale, kSize / scale}; }

int maxDiff(const Image& a, const Image& b) { return vt::maxDiff(a, b, kSize).diff; }

// A mixed scene filling most of the viewport `s` layout units wide: opaque, translucent,
// anti-aliased, gradient and shadow primitives, translucent draws overlapping each other.
void scene(wb::Painter& p, float s) {
    const auto at = [s](float x, float y, float w, float h) { return wb::Rect{x * s, y * s, w * s, h * s}; };
    p.fillRect(at(0.05f, 0.05f, 0.4f, 0.3f), {200, 40, 40, 255});
    p.fillRoundedRect(at(0.2f, 0.2f, 0.5f, 0.4f), 0.07f * s, {40, 160, 230, 200});
    p.fillGradient(at(0.08f, 0.62f, 0.7f, 0.2f), {255, 255, 0, 255}, {0, 255, 255, 255}, {255, 0, 255, 128},
                   {0, 0, 0, 64});
    p.strokeRoundedRect(at(0.3f, 0.1f, 0.4f, 0.6f), 0.05f * s, 0.02f * s, {255, 255, 255, 180});
    p.shadow(at(0.55f, 0.55f, 0.2f, 0.15f), 0.03f * s, 0.05f * s, {0.02f * s, 0.03f * s}, {0, 0, 0, 160});
}

// A scene with no overlapping translucent draws (R22): opaque fills, anti-aliased edges of opaque
// shapes, coverage "glyphs" (an R8 atlas, as text draws) and one translucent shape, each over an
// opaque fill or the clear colour only, filling most of the viewport `s` layout units wide.
void crispScene(wb::Painter& p, float s, wb::TextureId glyphAtlas) {
    const auto at = [s](float x, float y, float w, float h) { return wb::Rect{x * s, y * s, w * s, h * s}; };
    p.fillRect(at(0.05f, 0.05f, 0.9f, 0.4f), {30, 40, 60, 255});
    p.fillRoundedRect(at(0.1f, 0.1f, 0.35f, 0.3f), 0.06f * s, {200, 40, 40, 255});
    p.strokeRoundedRect(at(0.52f, 0.08f, 0.38f, 0.32f), 0.05f * s, 0.02f * s, {240, 240, 240, 255});
    p.fillRoundedRect(at(0.6f, 0.16f, 0.22f, 0.16f), 0.04f * s, {40, 160, 230, 150});
    p.fillRoundedRect(at(0.1f, 0.55f, 0.3f, 0.35f), 0.08f * s, {40, 200, 90, 255});
    std::array<wb::Rect, 4> dst{}, uv{};
    for (std::size_t g = 0; g < dst.size(); ++g) {
        dst[g] = at(0.5f + 0.11f * static_cast<float>(g), 0.6f, 0.09f, 0.12f);
        uv[g] = {0, 0, 1, 1};
    }
    p.fillRect(at(0.47f, 0.55f, 0.5f, 0.25f), {250, 250, 245, 255});
    p.glyphs(glyphAtlas, dst, uv, {20, 20, 30, 255});
}

// An 8 x 8 R8 "glyph": coverage rising from the left to the right, with a hole in row 4.
std::vector<std::byte> glyphPixels() {
    std::vector<std::byte> px(64);
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x)
            px[static_cast<std::size_t>(y * 8 + x)] = static_cast<std::byte>(y == 4 && x > 2 ? 0 : x * 36 + 3);
    return px;
}

// A white 32 px square at (48, 48) through a layer with `fx`, at scale 1.
wb::DrawList squareWith(const wb::Effects& fx, wb::Color c = kWhite, wb::Rect r = {48, 48, 32, 32},
                        std::uint64_t key = 1) {
    wb::DrawList dl;
    wb::Painter p(dl, 1, viewport(1));
    p.beginLayer(fx, r, key);
    p.fillRect(r, c);
    p.endLayer();
    return dl;
}

wb::DrawList plainSquare(wb::Color c = kWhite, wb::Rect r = {48, 48, 32, 32}) {
    wb::DrawList dl;
    wb::Painter p(dl, 1, viewport(1));
    p.fillRect(r, c);
    return dl;
}

// Vertical stripes 2 px wide, white on an opaque black background, over the whole target.
void stripes(wb::Painter& p) {
    p.fillRect({0, 0, kSize, kSize}, {0, 0, 0, 255});
    for (int x = 0; x < kSize; x += 4) p.fillRect({static_cast<float>(x), 0, 2, kSize}, kWhite);
}

// A host image usable as a render-to-image target and as a sampled scene image, and its view.
struct HostImage {
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
};
HostImage makeHostImage(vt::VkFixture& f) {
    HostImage h;
    h.image = f.makeImage(kFormat, kExtent, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    h.view = f.viewOf(h.image, kFormat);
    return h;
}

ImageTarget imageInfo(TargetId target, const HostImage& h, VkClearColorValue clear, std::uint32_t slot = 0) {
    ImageTarget t;
    t.target = target;
    t.image = h.image;
    t.view = h.view;
    t.extent = kExtent;
    t.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    t.newLayout = kRead;
    t.clear = true;
    t.clearColor = clear;
    t.slot = slot;
    return t;
}

// Window 1 of `dl` drawn into `h` with renderToImage (a null-renderPass target), prepared with
// `info`; left in SHADER_READ_ONLY_OPTIMAL, read back.
Image renderToImage(RenderFixture& f, const wb::DrawList& dl, const HostImage& h, VkClearColorValue clear,
                    const PrepareInfo& info = {}) {
    const TargetId target = f.target(kFormat, Mode::Dynamic);
    const wb::FrameOutput fo = RenderFixture::frame(dl, kWindow, kSize, kSize);
    f.renderer->render({&fo, 1});
    Frame frame = f.renderer->takeFrame();
    VkCommandBuffer cmd = f.begin();
    CHECK(f.renderer->prepare(frame, cmd, 0, info));
    CHECK(f.renderer->renderToImage(frame, kWindow, cmd, imageInfo(target, h, clear)));
    f.submitAndWait(cmd);
    return f.readback(h.image, kFormat, kExtent, kRead);
}

// Fills its bounds with a rounded rect, so a layer has content.
struct Tile : wb::Canvas {
    void paintContent(wb::Painter& p) override { p.fillRoundedRect(bounds(), 6, {90, 140, 220, 255}); }
};

// Draws a 1 x 1 red texture it creates itself over its bounds.
struct MakesTexture : wb::Widget {
    wb::TextureId id = wb::TextureId::Invalid;
    void paintContent(wb::Painter& p) override {
        if (id == wb::TextureId::Invalid) {
            const std::byte red[4]{std::byte{255}, std::byte{0}, std::byte{0}, std::byte{255}};
            id = context()->createTexture({1, 1, wb::PixelFormat::RGBA8}, red);
        }
        p.image(id, bounds(), {0, 0, 1, 1});
    }
};

template <class W>
W& addAt(wb::Widget& canvas, wb::Insets edges) {
    auto& m = canvas.add<W>();
    m.layout().offsets = edges;
    return m;
}

}  // namespace

TEST_CASE("vk an isolate layer matches the plain drawing") {
    // No overlapping translucent draws: within 1 at every scale (R22, the crispness bar).
    RenderFixture f;
    const wb::TextureId atlas{40};
    f.renderer->createTexture(atlas, {8, 8, wb::PixelFormat::R8}, glyphPixels());
    for (const float scale : {1.f, 1.5f, 2.f, 3.f}) {
        for (const VkClearColorValue clear : {kClear, VkClearColorValue{{0.2f, 0.3f, 0.4f, 1.f}}}) {
            CAPTURE(scale);
            CAPTURE(clear.float32[3]);
            const float s = kSize / scale;
            wb::DrawList plain, layered;
            {
                wb::Painter p(plain, scale, viewport(scale));
                crispScene(p, s, atlas);
            }
            {
                wb::Painter p(layered, scale, viewport(scale));
                p.beginLayer(wb::Effects{.isolate = true}, {0, 0, s, s}, 1);
                crispScene(p, s, atlas);
                p.endLayer();
            }
            REQUIRE(layered.layers.size() == 1);
            const Image a = render(f, plain, clear);
            const Stats before = f.renderer->stats();
            const Image b = render(f, layered, clear);
            const Stats after = f.renderer->stats();
            CHECK(after.layerPasses + after.layerCacheHits == before.layerPasses + before.layerCacheHits + 1);
            const vt::PixelDiff d = vt::maxDiff(a, b, kSize);
            CHECK_MESSAGE(d.diff <= 1, vt::str(d));
        }
    }
}

TEST_CASE("vk an isolate layer over overlapping translucent draws matches the plain drawing within 2") {
    // Overlapping translucent draws (R22): the plain drawing rounds every blend to 8 bits, the
    // layer (16-bit float, R19) rounds once at its composite, so they may differ by 2 there.
    RenderFixture f;
    for (const float scale : {1.f, 1.5f, 2.f, 3.f}) {
        for (const VkClearColorValue clear : {kClear, VkClearColorValue{{0.2f, 0.3f, 0.4f, 1.f}}}) {
            CAPTURE(scale);
            CAPTURE(clear.float32[3]);
            const float s = kSize / scale;
            wb::DrawList plain, layered;
            {
                wb::Painter p(plain, scale, viewport(scale));
                scene(p, s);
            }
            {
                wb::Painter p(layered, scale, viewport(scale));
                p.beginLayer(wb::Effects{.isolate = true}, {0, 0, s, s}, 1);
                scene(p, s);
                p.endLayer();
            }
            REQUIRE(layered.layers.size() == 1);
            const Image a = render(f, plain, clear);
            const Stats before = f.renderer->stats();
            const Image b = render(f, layered, clear);
            const Stats after = f.renderer->stats();
            CHECK(after.layerPasses + after.layerCacheHits == before.layerPasses + before.layerCacheHits + 1);
            const vt::PixelDiff d = vt::maxDiff(a, b, kSize);
            CHECK_MESSAGE(d.diff <= 2, vt::str(d));
        }
    }
}

TEST_CASE("vk an opaque layer composites onto an sRGB target in the target's encoding") {
    RenderFixture f;
    constexpr VkFormat kSrgb = VK_FORMAT_R8G8B8A8_SRGB;
    const wb::Color c{200, 100, 50, 255};
    const Image plain = render(f, plainSquare(c), kBlack, Mode::RenderPass, kSrgb);
    const Image layered = render(f, squareWith(wb::Effects{.isolate = true}, c), kBlack, Mode::RenderPass, kSrgb);
    WB_CHECK_PX(f.px(layered, 64, 64), (Px{200, 100, 50, 255}), 1);
    CHECK(maxDiff(plain, layered) <= 1);
}

TEST_CASE("vk two windows' layers render in one frame") {
    RenderFixture f;
    const wb::DrawList a = squareWith(wb::Effects{.spread = wb::SpreadEffect{.radius = 8}});
    const wb::DrawList b = squareWith(wb::Effects{.spread = wb::SpreadEffect{.color = {255, 0, 0, 255}, .radius = 8}},
                                      {0, 0, 255, 255});
    const TargetId id = f.target(kFormat, Mode::RenderPass);
    const HostTarget ta = f.makeTarget(kFormat, kExtent), tb = f.makeTarget(kFormat, kExtent);
    const wb::FrameOutput frames[2]{RenderFixture::frame(a, wb::WindowId{1}, kSize, kSize),
                                    RenderFixture::frame(b, wb::WindowId{2}, kSize, kSize)};
    f.renderer->render(frames);
    Frame frame = f.renderer->takeFrame();
    VkCommandBuffer cmd = f.begin();
    CHECK(f.renderer->prepare(frame, cmd, 0));
    f.beginPass(cmd, ta, Mode::RenderPass, kClear);
    CHECK(f.renderer->draw(frame, wb::WindowId{1}, cmd, {id, kExtent, 0}));
    f.endPass(cmd, Mode::RenderPass);
    f.beginPass(cmd, tb, Mode::RenderPass, kClear);
    CHECK(f.renderer->draw(frame, wb::WindowId{2}, cmd, {id, kExtent, 0}));
    f.endPass(cmd, Mode::RenderPass);
    f.submitAndWait(cmd);
    const Image ia = f.read(ta);
    CHECK(f.px(ia, 64, 64) == Px{255, 255, 255, 255});
    const Px haloA = f.px(ia, 83, 64);
    CHECK(haloA[3] > 0);
    CHECK(haloA[0] == haloA[3]);  // white
    const Image ib = f.read(tb);
    CHECK(f.px(ib, 64, 64) == Px{0, 0, 255, 255});
    const Px haloB = f.px(ib, 83, 64);
    CHECK(haloB[3] > 0);
    CHECK(haloB[0] == haloB[3]);  // red
    CHECK(haloB[1] == 0);
    CHECK(f.renderer->stats().layerPasses == 2);  // one cache entry per window
}

TEST_CASE("vk group opacity composites once") {
    RenderFixture f;
    const auto paint = [](wb::DrawList& dl, bool isolate) {
        wb::Painter p(dl, 1, viewport(1));
        p.pushOpacity(0.5f);
        if (isolate) p.beginLayer(wb::Effects{.isolate = true}, {0, 0, kSize, kSize}, 1);
        p.fillRect({20, 20, 60, 60}, kWhite);
        p.fillRect({50, 50, 60, 60}, kWhite);
        if (isolate) p.endLayer();
        p.popOpacity();
    };
    wb::DrawList plain, layered;
    paint(plain, false);
    paint(layered, true);
    const Image group = render(f, layered, kBlack);
    WB_CHECK_PX(f.px(group, 30, 30), (Px{128, 128, 128, 255}), 1);
    WB_CHECK_PX(f.px(group, 65, 65), (Px{128, 128, 128, 255}), 1);  // the overlap: once, not twice
    WB_CHECK_PX(f.px(group, 100, 100), (Px{128, 128, 128, 255}), 1);
    WB_CHECK_PX(f.px(render(f, plain, kBlack), 65, 65), (Px{191, 191, 191, 255}), 1);
}

TEST_CASE("vk glow lights the halo and leaves the content") {
    RenderFixture f;
    const Image img = render(f, squareWith(wb::Effects{.spread = wb::SpreadEffect{.radius = 8}}));
    const Image plain = render(f, plainSquare());
    const Px halo = f.px(img, 83, 64);  // 3.5 px outside the right edge
    CHECK(halo[3] > 0);
    CHECK(halo[3] < 255);
    CHECK(std::abs(halo[0] - halo[3]) <= 1);  // white, premultiplied
    CHECK(f.px(img, 64, 64) == f.px(plain, 64, 64));
    CHECK(f.px(img, 49, 49) == f.px(plain, 49, 49));
    CHECK(f.px(img, 120, 64) == Px{0, 0, 0, 0});  // past the halo
}

TEST_CASE("vk outline draws a band of the given width") {
    RenderFixture f;
    const wb::SpreadEffect outline{.kind = wb::SpreadKind::Outline, .color = {255, 0, 0, 255}, .radius = 3};
    const Image img = render(f, squareWith(wb::Effects{.spread = outline}));
    WB_CHECK_PX(f.px(img, 80, 64), (Px{255, 0, 0, 255}), 1);
    WB_CHECK_PX(f.px(img, 64, 46), (Px{255, 0, 0, 255}), 1);
    CHECK(f.px(img, 84, 64) == Px{0, 0, 0, 0});
    CHECK(f.px(img, 64, 64) == Px{255, 255, 255, 255});
}

TEST_CASE("vk a 20 px outline in three dilate passes matches the single-pass disc") {
    RenderFixture f;
    constexpr float kR = 20;
    const wb::SpreadEffect outline{.kind = wb::SpreadKind::Outline, .color = {255, 0, 0, 255}, .radius = kR};
    const Stats before = f.renderer->stats();
    const Image img = render(f, squareWith(wb::Effects{.spread = outline}));
    CHECK(f.renderer->stats().blurPasses - before.blurPasses == 3);  // ceil((20 + 1) / 8)
    // One pass over a disc of radius r weighs each covered texel q by clamp(r + 0.5 - |p - q|):
    // around an opaque square that is clamp(r + 0.5 - d) with d the distance to its nearest texel.
    int worst = 0, edge = 0;
    for (int y = 0; y < kSize; ++y)
        for (int x = 0; x < kSize; ++x) {
            if (x >= 48 && x < 80 && y >= 48 && y < 80) continue;  // the content
            const float dx = static_cast<float>(std::max({48 - x, 0, x - 79}));
            const float dy = static_cast<float>(std::max({48 - y, 0, y - 79}));
            const float a = std::clamp(kR + 0.5f - std::hypot(dx, dy), 0.f, 1.f);
            const int want = static_cast<int>(std::lround(255 * a));
            const Px got = f.px(img, x, y);
            worst = std::max({worst, std::abs(got[3] - want), std::abs(got[0] - want)});
            edge += want > 0 && want < 255 ? 1 : 0;
        }
    CAPTURE(edge);
    CHECK(edge > 100);  // the disc's antialiased rim was checked
    CHECK(worst <= 1);
}

TEST_CASE("vk drop shadow is offset") {
    RenderFixture f;
    const wb::SpreadEffect shadow{
        .kind = wb::SpreadKind::DropShadow, .color = {0, 0, 0, 255}, .radius = 4, .offset = {6, 0}};
    const Image img = render(f, squareWith(wb::Effects{.spread = shadow}));
    const int right = f.px(img, 83, 64)[3], left = f.px(img, 44, 64)[3];
    CAPTURE(right);
    CAPTURE(left);
    CHECK(right > left + 100);
    CHECK(right > 200);
    CHECK(f.px(img, 64, 64) == Px{255, 255, 255, 255});
}

TEST_CASE("vk tint and desaturate move colours toward their targets") {
    RenderFixture f;
    const wb::Color red{255, 0, 0, 255};
    const auto colour = [&](wb::ColorEffect c) {
        return f.px(render(f, squareWith(wb::Effects{.color = c}, red)), 64, 64);
    };
    WB_CHECK_PX(colour({.kind = wb::ColorEffectKind::Desaturate, .amount = 1}), (Px{54, 54, 54, 255}), 2);
    WB_CHECK_PX(colour({.kind = wb::ColorEffectKind::Desaturate, .amount = 0}), (Px{255, 0, 0, 255}), 1);
    WB_CHECK_PX(colour({.kind = wb::ColorEffectKind::Tint, .color = {0, 0, 255, 255}, .amount = 1}),
                (Px{0, 0, 255, 255}), 2);
    WB_CHECK_PX(colour({.kind = wb::ColorEffectKind::Tint, .color = {0, 0, 255, 255}, .amount = 0.5f}),
                (Px{128, 0, 128, 255}), 2);
}

TEST_CASE("vk dissolve removes the noise cells below the amount") {
    RenderFixture f;
    constexpr std::uint32_t kSeed = 1234;
    for (const float scale : {1.f, 2.f}) {
        CAPTURE(scale);
        const auto paint = [scale](float amount) {
            wb::DrawList dl;
            wb::Painter p(dl, scale, viewport(scale));
            const wb::Rect r{32 / scale, 32 / scale, 64 / scale, 64 / scale};
            const wb::Effects fx{.spread = wb::SpreadEffect{.color = {0, 255, 0, 255}, .radius = 4},
                                 .color = wb::ColorEffect{.kind = wb::ColorEffectKind::Dissolve,
                                                          .amount = amount,
                                                          .seed = kSeed}};
            p.beginLayer(fx, r, 1);
            p.fillRect(r, kWhite);
            p.endLayer();
            return dl;
        };
        const wb::DrawList none = paint(0);
        REQUIRE(none.layers.size() == 1);
        const wb::IRect rect = none.layers[0].rect;
        const Image whole = render(f, none);
        for (const float amount : {0.f, 0.5f, 1.f}) {
            CAPTURE(amount);
            const Image img = render(f, paint(amount));
            const int cell = static_cast<int>(8 * scale);
            int removed = 0, kept = 0, removedHalo = 0;
            for (int cy = 0; cy * cell < rect.h; ++cy) {
                for (int cx = 0; cx * cell < rect.w; ++cx) {
                    const int x = rect.x + cx * cell + cell / 2, y = rect.y + cy * cell + cell / 2;
                    if (x < 0 || y < 0 || x >= kSize || y >= kSize || cx * cell + cell / 2 >= rect.w ||
                        cy * cell + cell / 2 >= rect.h)
                        continue;
                    CAPTURE(cx);
                    CAPTURE(cy);
                    const bool gone = wb::detail::hashNoise(static_cast<std::uint32_t>(cx),
                                                            static_cast<std::uint32_t>(cy), kSeed) < amount;
                    if (gone) {
                        ++removed;
                        const Px before = f.px(whole, x, y);
                        if (before[3] > 0 && before != Px{255, 255, 255, 255}) ++removedHalo;
                        CHECK(f.px(img, x, y) == Px{0, 0, 0, 0});
                    } else {
                        ++kept;
                        WB_CHECK_PX(f.px(img, x, y), f.px(whole, x, y), 1);
                    }
                }
            }
            if (amount == 0.f) CHECK(removed == 0);
            if (amount == 1.f) CHECK(kept == 0);
            if (amount == 0.5f) {
                CHECK(removed > 0);
                CHECK(kept > 0);
            }
            if (amount > 0.f) CHECK(removedHalo > 0);
        }
    }
}

TEST_CASE("vk a dissolve pattern stays fixed to the widget as a scroll clip cuts it") {
    RenderFixture f;
    // A 64 px square at y `top` dissolving, inside a scroll view whose clip starts at `clipTop`.
    const auto paint = [](float top, float clipTop) {
        wb::DrawList dl;
        wb::Painter p(dl, 1, viewport(1));
        p.pushClip({0, clipTop, kSize, kSize - clipTop});
        const wb::Rect r{24, top, 64, 64};
        p.beginLayer(wb::Effects{.color = wb::ColorEffect{.kind = wb::ColorEffectKind::Dissolve,
                                                          .color = {255, 0, 0, 255},
                                                          .amount = 0.5f,
                                                          .seed = 77}},
                     r, 1);
        p.fillRect(r, kWhite);
        p.endLayer();
        p.popClip();
        return dl;
    };
    const Image whole = render(f, paint(40, 0));
    // Scrolled up 20 px under a clip from y 46: the layer's rect starts at the clip, 26 px into
    // the widget, yet each pixel of the widget shows what it showed before the scroll.
    const wb::DrawList cutList = paint(20, 46);
    REQUIRE(cutList.layers.size() == 1);
    CHECK(cutList.layers[0].rect.y == 46);
    const Image cut = render(f, cutList);
    int compared = 0, removed = 0;
    for (int y = 46; y < 84; ++y)
        for (int x = 24; x < 88; ++x) {
            CAPTURE(x);
            CAPTURE(y);
            const Px want = f.px(whole, x, y + 20);
            CHECK(f.px(cut, x, y) == want);
            ++compared;
            removed += want[3] == 0 ? 1 : 0;
        }
    CHECK(compared == 38 * 64);
    CHECK(removed > 0);
    CHECK(removed < compared);
}

TEST_CASE("vk the GPU hashNoise matches the CPU reference") {
    // Drawn with the renderer's own pipeline layout, vertex shader, offscreen render pass and
    // uniform set layouts (set 1 viewport, set 3 the noise uniforms), into a 4 x 1 pool image
    // (R16G16B16A16_SFLOAT).
    RenderFixture f;
    wb::vulkan::detail::RendererState& s = RendererAccess::state(*f.renderer);
    const wb::vulkan::detail::DeviceFns& d = s.dfn;
    const VkDevice dev = s.device();
    namespace t = wb::vulkan::test;
    std::vector<std::uint32_t> code(t::hash_noise_frag_spv_size / 4);
    std::memcpy(code.data(), t::hash_noise_frag_spv, code.size() * 4);
    VkShaderModuleCreateInfo mi{};
    mi.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    mi.codeSize = code.size() * 4;
    mi.pCode = code.data();
    VkShaderModule frag = VK_NULL_HANDLE;
    REQUIRE(d.vkCreateShaderModule(dev, &mi, nullptr, &frag) == VK_SUCCESS);
    VkPipeline pipeline = VK_NULL_HANDLE;
    REQUIRE(s.createPipeline(frag, s.pipelineLayout, s.effectRenderPass, 0, false, wb::vulkan::detail::kLayerFormat,
                             VK_SAMPLE_COUNT_1_BIT,
                             1, VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED, pipeline));

    // A 4 x 1 target from the renderer's pool (its framebuffer is of the offscreen pass).
    const int index = s.acquireLayerImage(4, 1);
    REQUIRE(index >= 0);
    const wb::vulkan::detail::PoolImage& target = s.layerPool[static_cast<std::size_t>(index)];
    // Uniforms: [0] viewport (1, 1, 0, 0), then one record per triple.
    const VkDeviceSize stride = std::max<VkDeviceSize>(s.uniformAlign, 256);
    wb::vulkan::detail::GpuBuffer ub;
    REQUIRE(s.createBuffer(stride * 4 + 256, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, ub));
    const wb::detail::VertexUniforms unit{.viewport = {1, 1, 0, 0}};
    std::memcpy(ub.mapped, &unit, sizeof unit);
    const std::array<std::array<std::uint32_t, 3>, 3> triples{{{0, 0, 0}, {12, 34, 7}, {4000000000u, 1, 123456789}}};
    for (std::size_t i = 0; i < triples.size(); ++i) {
        const std::uint32_t u[4]{triples[i][0], triples[i][1], triples[i][2], 0};
        std::memcpy(ub.mapped + stride * (i + 1), u, sizeof u);
    }
    s.flush(ub, 0, ub.size);
    wb::vulkan::detail::DescriptorRef vset = s.allocateSet(s.vertexUniformLayout);
    wb::vulkan::detail::DescriptorRef fset = s.allocateSet(s.fragmentUniformLayout);
    REQUIRE(vset.set != VK_NULL_HANDLE);
    REQUIRE(fset.set != VK_NULL_HANDLE);
    s.writeUniformSet(vset, ub.buffer, sizeof unit);
    s.writeUniformSet(fset, ub.buffer, 16);
    // The unit quad.
    const wb::Vertex quad[4]{{{0, 0}, {0, 0}, 0xffffffffu},
                             {{1, 0}, {1, 0}, 0xffffffffu},
                             {{0, 1}, {0, 1}, 0xffffffffu},
                             {{1, 1}, {1, 1}, 0xffffffffu}};
    const std::uint32_t indices[6]{0, 1, 2, 2, 1, 3};
    wb::vulkan::detail::GpuBuffer vb, ib;
    REQUIRE(s.createBuffer(sizeof quad, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vb));
    REQUIRE(s.createBuffer(sizeof indices, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, ib));
    std::memcpy(vb.mapped, quad, sizeof quad);
    std::memcpy(ib.mapped, indices, sizeof indices);
    s.flush(vb, 0, vb.size);
    s.flush(ib, 0, ib.size);

    VkCommandBuffer cmd = f.begin();
    VkClearValue clear{};
    VkRenderPassBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    bi.renderPass = s.effectRenderPass;
    bi.framebuffer = target.framebuffer;
    bi.renderArea = {{0, 0}, {4, 1}};
    bi.clearValueCount = 1;
    bi.pClearValues = &clear;
    d.vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
    d.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    const VkViewport vp{0, 1, 4, -1, 0, 1};
    d.vkCmdSetViewport(cmd, 0, 1, &vp);
    const VkDeviceSize zero = 0;
    d.vkCmdBindVertexBuffers(cmd, 0, 1, &vb.buffer, &zero);
    d.vkCmdBindIndexBuffer(cmd, ib.buffer, 0, VK_INDEX_TYPE_UINT32);
    const std::uint32_t vertexOffset = 0;
    d.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, s.pipelineLayout, 1, 1, &vset.set, 1,
                              &vertexOffset);
    for (std::size_t i = 0; i < triples.size(); ++i) {
        const VkRect2D scissor{{static_cast<std::int32_t>(i), 0}, {1, 1}};
        d.vkCmdSetScissor(cmd, 0, 1, &scissor);
        const VkDescriptorSet sets[2]{s.fallbackWhite.set.set, fset.set};
        const auto offset = static_cast<std::uint32_t>(stride * (i + 1));
        d.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, s.pipelineLayout, 2, 2, sets, 1, &offset);
        d.vkCmdDrawIndexed(cmd, 6, 1, 0, 0, 0);
    }
    d.vkCmdEndRenderPass(cmd);
    f.submitAndWait(cmd);
    // The pool's half floats; each channel holds n / 255 (n an integer), recovered exactly by
    // rounding (a half's error is far below half a step).
    const Image img = f.readback(target.texture.image, VK_FORMAT_R16G16B16A16_SFLOAT, {4, 1}, kRead);
    const auto channel = [&](std::size_t texel, std::size_t c) {
        const std::size_t o = (texel * 4 + c) * 2;
        const unsigned h = static_cast<unsigned>(img[o] | img[o + 1] << 8);
        const int exponent = static_cast<int>((h >> 10) & 31u);
        const float mantissa = static_cast<float>(h & 1023u);
        const float v = exponent == 0 ? std::ldexp(mantissa, -24) : std::ldexp(1024.f + mantissa, exponent - 25);
        return static_cast<std::uint32_t>(std::lround(v * 255.f));
    };
    for (std::size_t i = 0; i < triples.size(); ++i) {
        const auto& tr = triples[i];
        CAPTURE(tr[0]);
        CAPTURE(tr[1]);
        CAPTURE(tr[2]);
        const auto cpu = static_cast<std::uint32_t>(wb::detail::hashNoise(tr[0], tr[1], tr[2]) * 16777216.f);
        const std::uint32_t gpu = channel(i, 0) << 16 | channel(i, 1) << 8 | channel(i, 2);
        CHECK(gpu == cpu);
    }
    s.releaseLayerImage(index);
    s.freeSet(vset);
    s.freeSet(fset);
    s.destroyBuffer(ub);
    s.destroyBuffer(vb);
    s.destroyBuffer(ib);
    d.vkDestroyPipeline(dev, pipeline, nullptr);
    d.vkDestroyShaderModule(dev, frag, nullptr);
}

TEST_CASE("vk shine passes once per period") {
    RenderFixture f;
    const wb::ColorEffect shine{
        .kind = wb::ColorEffectKind::Shine, .color = kWhite, .angle = 0, .width = 24, .speed = 1};
    wb::DrawList dl = squareWith(wb::Effects{.color = shine}, {100, 100, 100, 255}, {32, 32, 64, 64});
    REQUIRE(dl.layers.size() == 1);
    const Image start = render(f, dl);
    WB_CHECK_PX(f.px(start, 64, 64), (Px{100, 100, 100, 255}), 1);
    WB_CHECK_PX(f.px(start, 33, 64), (Px{100, 100, 100, 255}), 1);
    dl.layers[0].fx.time = 0.5f;
    const Stats before = f.renderer->stats();
    const Image half = render(f, dl);
    CHECK(f.renderer->stats().layerPasses == before.layerPasses);  // the composite animates alone
    CHECK(f.px(half, 64, 64)[0] >= 250);
    CHECK(f.px(half, 70, 64)[0] > 100);
    WB_CHECK_PX(f.px(half, 40, 64), (Px{100, 100, 100, 255}), 1);
    WB_CHECK_PX(f.px(half, 90, 64), (Px{100, 100, 100, 255}), 1);
    CHECK(f.px(half, 64, 20) == Px{0, 0, 0, 0});
    dl.layers[0].fx.time = 1.f;
    WB_CHECK_PX(f.px(render(f, dl), 64, 64), (Px{100, 100, 100, 255}), 1);
}

TEST_CASE("vk wobble moves edges and keeps the centre") {
    RenderFixture f;
    const wb::Rect r{32, 32, 64, 64};
    const wb::DeformEffect wobble{.kind = wb::DeformKind::Wobble, .amplitude = 4, .frequency = 1.5f, .speed = 0};
    const Image img = render(f, squareWith(wb::Effects{.deform = wobble}, kWhite, r));
    const Image plain = render(f, plainSquare(kWhite, r));
    int differing = 0;
    for (int y = 32; y < 96; ++y)
        if (f.px(img, 33, y) != f.px(plain, 33, y)) ++differing;
    CHECK(differing > 0);
    CHECK(f.px(img, 64, 64) == f.px(plain, 64, 64));
    CHECK(f.px(img, 64, 64) == Px{255, 255, 255, 255});
}

TEST_CASE("vk ripple and scale pulse displace by their functions") {
    RenderFixture f;
    const wb::Rect r{44, 44, 40, 40};
    SUBCASE("scale pulse at its peak scales about the centre by 1 + amplitude / 100") {
        const wb::DeformEffect pulse{
            .kind = wb::DeformKind::ScalePulse, .amplitude = 50, .speed = 0, .phase = 0.25f};
        const Image img = render(f, squareWith(wb::Effects{.deform = pulse}, kWhite, r));
        CHECK(f.px(img, 64, 64) == Px{255, 255, 255, 255});
        CHECK(f.px(img, 91, 64) == Px{255, 255, 255, 255});
        CHECK(f.px(img, 36, 64) == Px{255, 255, 255, 255});
        CHECK(f.px(img, 64, 92) == Px{255, 255, 255, 255});
        CHECK(f.px(img, 97, 64) == Px{0, 0, 0, 0});
        CHECK(f.px(img, 30, 64) == Px{0, 0, 0, 0});
    }
    SUBCASE("ripple moves every vertex along its radius by amplitude * sin(2 pi phase)") {
        const wb::DeformEffect ripple{
            .kind = wb::DeformKind::Ripple, .amplitude = 6, .frequency = 0, .speed = 0, .phase = 0.25f};
        const Image img = render(f, squareWith(wb::Effects{.deform = ripple}, kWhite, r));
        CHECK(f.px(img, 64, 64) == Px{255, 255, 255, 255});
        CHECK(f.px(img, 88, 64) == Px{255, 255, 255, 255});
        CHECK(f.px(img, 64, 39) == Px{255, 255, 255, 255});
        CHECK(f.px(img, 92, 64) == Px{0, 0, 0, 0});
        CHECK(f.px(img, 64, 35) == Px{0, 0, 0, 0});
    }
}

TEST_CASE("vk backdrop blurs what is behind the panel") {
    RenderFixture f;
    wb::DrawList plain, dl;
    {
        wb::Painter p(plain, 1, viewport(1));
        stripes(p);
    }
    {
        wb::Painter p(dl, 1, viewport(1));
        stripes(p);
        p.backdrop(wb::BackdropBlur{.radius = 8}, {32, 32, 64, 64}, 12);
    }
    const Stats before = f.renderer->stats();
    const Image sharp = render(f, plain, kBlack);
    const Image img = render(f, dl, kBlack);
    const Stats after = f.renderer->stats();
    CHECK(after.backdropCaptures == before.backdropCaptures + 1);
    CHECK(after.blurPasses == before.blurPasses + 2);
    for (int x = 56; x < 72; ++x) {
        CAPTURE(x);
        const Px p = f.px(img, x, 64);
        CHECK(p[0] > 100);
        CHECK(p[0] < 155);
        CHECK(std::abs(p[0] - f.px(img, x + 1, 64)[0]) < 12);
        CHECK(p[3] == 255);
    }
    for (const auto [x, y] : {std::array{10, 10}, std::array{100, 64}, std::array{33, 33}, std::array{94, 94},
                              std::array{64, 20}}) {
        CAPTURE(x);
        CAPTURE(y);
        CHECK(f.px(img, x, y) == f.px(sharp, x, y));
    }
}

TEST_CASE("vk a scene image is blurred into the backdrop") {
    RenderFixture f;
    const HostImage sceneImg = makeHostImage(f);
    wb::DrawList pattern;
    {
        wb::Painter p(pattern, 1, viewport(1));
        stripes(p);
    }
    renderToImage(f, pattern, sceneImg, kBlack);  // the host's "3D scene", left SHADER_READ_ONLY_OPTIMAL

    wb::DrawList dl;
    {
        wb::Painter p(dl, 1, viewport(1));
        p.backdrop(wb::BackdropBlur{.radius = 8}, {32, 32, 64, 64}, 12);
    }
    const TargetId id = f.target(kFormat, Mode::RenderPass);
    const auto drawWith = [&](const PrepareInfo& info) {
        const HostTarget t = f.makeTarget(kFormat, kExtent);
        const wb::FrameOutput fo = RenderFixture::frame(dl, kWindow, kSize, kSize);
        f.renderer->render({&fo, 1});
        Frame frame = f.renderer->takeFrame();
        VkCommandBuffer cmd = f.begin();
        CHECK(f.renderer->prepare(frame, cmd, 0, info));
        f.beginPass(cmd, t, Mode::RenderPass, kBlack);
        CHECK(f.renderer->draw(frame, kWindow, cmd, {id, kExtent, 0}));
        f.endPass(cmd, Mode::RenderPass);
        f.submitAndWait(cmd);
        return f.read(t);
    };
    const SceneImage sceneOf{kWindow, sceneImg.view, kExtent};
    const Image img = drawWith(PrepareInfo{{&sceneOf, 1}});
    for (int x = 56; x < 72; ++x) {
        CAPTURE(x);
        const Px p = f.px(img, x, 64);
        CHECK(p[0] > 100);
        CHECK(p[0] < 155);
    }
    // WidgetBox draws nothing outside the panel: the scene is only captured.
    CHECK(f.px(img, 10, 10) == Px{0, 0, 0, 255});
    CHECK(f.px(img, 33, 33) == Px{0, 0, 0, 255});
    // A scene named for another window is not this one's.
    const SceneImage other{wb::WindowId{7}, sceneImg.view, kExtent};
    CHECK(f.px(drawWith(PrepareInfo{{&other, 1}}), 64, 64) == Px{0, 0, 0, 255});
    // Without a scene image the capture holds only WidgetBox content: nothing here.
    CHECK(f.px(drawWith({}), 64, 64) == Px{0, 0, 0, 255});
}

TEST_CASE("vk an unchanged layer is rendered once") {
    RenderFixture f;
    const wb::DrawList dl = squareWith(wb::Effects{.spread = wb::SpreadEffect{.radius = 6}});
    const Image first = render(f, dl);
    const Stats s0 = f.renderer->stats();
    CHECK(s0.layerPasses == 1);
    CHECK(s0.blurPasses == 2);
    CHECK(s0.layerCacheHits == 0);
    for (int i = 0; i < 4; ++i) {
        const Image again = render(f, dl);
        CHECK(maxDiff(first, again) == 0);
    }
    const Stats s1 = f.renderer->stats();
    CHECK(s1.layerPasses == 1);
    CHECK(s1.blurPasses == 2);
    CHECK(s1.layerCacheHits == 4);
    CHECK(s1.layerTexturesCreated == s0.layerTexturesCreated);
}

TEST_CASE("vk updating a texture a cached layer samples re-renders it") {
    RenderFixture f;
    const wb::TextureId tex{5};
    const std::byte red[4]{std::byte{255}, std::byte{0}, std::byte{0}, std::byte{255}};
    const std::byte green[4]{std::byte{0}, std::byte{255}, std::byte{0}, std::byte{255}};
    f.renderer->createTexture(tex, {1, 1, wb::PixelFormat::RGBA8}, red);
    wb::DrawList dl;
    {
        wb::Painter p(dl, 1, viewport(1));
        p.beginLayer(wb::Effects{.isolate = true}, {32, 32, 64, 64}, 3);
        p.image(tex, {32, 32, 64, 64}, {0, 0, 1, 1});
        p.endLayer();
    }
    CHECK(f.px(render(f, dl), 64, 64) == Px{255, 0, 0, 255});
    CHECK(f.px(render(f, dl), 64, 64) == Px{255, 0, 0, 255});
    const Stats cached = f.renderer->stats();
    CHECK(cached.layerPasses == 1);
    CHECK(cached.layerCacheHits == 1);
    f.renderer->updateTexture(tex, 0, 0, 1, 1, green);
    CHECK(f.px(render(f, dl), 64, 64) == Px{0, 255, 0, 255});
    CHECK(f.renderer->stats().layerPasses == 2);
}

TEST_CASE("vk nearest sampling draws hard texel edges") {
    RenderFixture f;
    // A 2 x 2 texture drawn over 64 x 64 px: Nearest gives four flat 32 px quadrants.
    const wb::TextureId tex{5};
    const std::array<Px, 4> texels{Px{255, 0, 0, 255}, Px{0, 255, 0, 255}, Px{0, 0, 255, 255},
                                   Px{255, 255, 0, 255}};
    std::vector<std::byte> pixels;
    for (const Px& t : texels)
        for (const int c : t) pixels.push_back(static_cast<std::byte>(c));
    f.renderer->createTexture(tex, {2, 2, wb::PixelFormat::RGBA8}, pixels);
    const auto drawn = [&](wb::TextureFilter filter) {
        wb::DrawList dl;
        wb::Painter p(dl, 1, viewport(1));
        p.image(tex, {16, 16, 64, 64}, {0, 0, 1, 1}, kWhite, filter);
        return render(f, dl);
    };
    const Image img = drawn(wb::TextureFilter::Nearest);
    int wrong = 0;
    for (int y = 16; y < 80; ++y)
        for (int x = 16; x < 80; ++x) {
            const std::size_t texel = static_cast<std::size_t>((y - 16) / 32 * 2 + (x - 16) / 32);
            if (f.px(img, x, y) != texels[texel]) ++wrong;
        }
    CHECK(wrong == 0);
    // Linear blends across the quadrant edges.
    const Image soft = drawn(wb::TextureFilter::Linear);
    CHECK(f.px(soft, 47, 30) != texels[0]);
}

TEST_CASE("vk updating a texture a cached layer does not sample keeps it cached") {
    RenderFixture f;
    const wb::TextureId sampled{5}, other{6};
    const std::byte red[4]{std::byte{255}, std::byte{0}, std::byte{0}, std::byte{255}};
    const std::byte green[4]{std::byte{0}, std::byte{255}, std::byte{0}, std::byte{255}};
    f.renderer->createTexture(sampled, {1, 1, wb::PixelFormat::RGBA8}, red);
    f.renderer->createTexture(other, {1, 1, wb::PixelFormat::RGBA8}, red);
    wb::DrawList dl;
    {
        wb::Painter p(dl, 1, viewport(1));
        p.beginLayer(wb::Effects{.isolate = true}, {32, 32, 64, 64}, 3);
        p.image(sampled, {32, 32, 64, 64}, {0, 0, 1, 1});
        p.endLayer();
        p.image(other, {0, 0, 16, 16}, {0, 0, 1, 1});  // the window samples it, the layer does not
    }
    CHECK(f.px(render(f, dl), 64, 64) == Px{255, 0, 0, 255});
    const Stats before = f.renderer->stats();
    CHECK(before.layerPasses == 1);
    f.renderer->updateTexture(other, 0, 0, 1, 1, green);
    const Image img = render(f, dl);
    CHECK(f.px(img, 8, 8) == Px{0, 255, 0, 255});
    CHECK(f.px(img, 64, 64) == Px{255, 0, 0, 255});
    const Stats after = f.renderer->stats();
    CHECK(after.layerPasses - before.layerPasses == 0);
    CHECK(after.layerCacheHits == before.layerCacheHits + 1);
}

namespace {

// A kSize x kSize host image the renderer samples as an external, cleared to `color` and left in
// SHADER_READ_ONLY_OPTIMAL, and its view (both released with the fixture).
HostImage clearedImage(vt::VkFixture& f, VkClearColorValue color) {
    HostImage h;
    h.image = f.makeImage(kFormat, kExtent, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    h.view = f.viewOf(h.image, kFormat);
    const auto barrier = [&](VkImageLayout from, VkImageLayout to, VkAccessFlags src, VkAccessFlags dst) {
        VkImageMemoryBarrier b{};
        b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        b.srcAccessMask = src;
        b.dstAccessMask = dst;
        b.oldLayout = from;
        b.newLayout = to;
        b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = h.image;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        return b;
    };
    const vt::DeviceFns& d = f.fns.device;
    VkCommandBuffer cmd = f.begin();
    const VkImageMemoryBarrier toDst =
        barrier(VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
    d.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                           nullptr, 1, &toDst);
    const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    d.vkCmdClearColorImage(cmd, h.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1, &range);
    const VkImageMemoryBarrier toRead =
        barrier(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, kRead, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
    d.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr,
                           0, nullptr, 1, &toRead);
    f.submitAndWait(cmd);
    return h;
}

}  // namespace

TEST_CASE("vk rebinding an external every frame re-renders only the layers that sample it") {
    RenderFixture f;
    const HostImage a = clearedImage(f, {{1, 0, 0, 1}});
    const HostImage b = clearedImage(f, {{0, 0, 1, 1}});
    const wb::TextureId external{5}, plain{6};
    const std::byte green[4]{std::byte{0}, std::byte{255}, std::byte{0}, std::byte{255}};
    f.renderer->createTexture(plain, {1, 1, wb::PixelFormat::RGBA8}, green);
    wb::DrawList dl;
    {
        wb::Painter p(dl, 1, viewport(1));
        p.beginLayer(wb::Effects{.isolate = true}, {8, 8, 40, 40}, 3);  // samples the external
        p.image(external, {8, 8, 40, 40}, {0, 0, 1, 1});
        p.endLayer();
        p.beginLayer(wb::Effects{.isolate = true}, {64, 8, 40, 40}, 4);  // samples the plain texture
        p.image(plain, {64, 8, 40, 40}, {0, 0, 1, 1});
        p.endLayer();
        p.beginLayer(wb::Effects{.isolate = true}, {8, 64, 40, 40}, 5);  // samples nothing
        p.fillRect({8, 64, 40, 40}, {200, 100, 50, 255});
        p.endLayer();
    }
    f.renderer->setExternalTexture(external, a.view, kRead);
    render(f, dl);
    CHECK(f.renderer->stats().layerPasses == 3);
    for (int frame = 0; frame < 6; ++frame) {
        f.renderer->setExternalTexture(external, frame % 2 == 0 ? b.view : a.view, kRead);
        const Stats before = f.renderer->stats();
        const Image img = render(f, dl);
        CHECK(f.px(img, 28, 28) == (frame % 2 == 0 ? Px{0, 0, 255, 255} : Px{255, 0, 0, 255}));
        CHECK(f.px(img, 84, 28) == Px{0, 255, 0, 255});
        CHECK(f.px(img, 28, 84) == Px{200, 100, 50, 255});
        const Stats after = f.renderer->stats();
        CHECK(after.layerPasses == before.layerPasses + 1);
        CHECK(after.layerCacheHits == before.layerCacheHits + 2);
    }
    f.renderer->setExternalTexture(external, VK_NULL_HANDLE, kRead);
}

namespace {

// A 2 x 2 RGBA texture: red, green, blue and white texels.
void createQuadTexture(RenderFixture& f, wb::TextureId tex) {
    const std::byte px4[16]{std::byte{255}, std::byte{0},   std::byte{0},   std::byte{255},
                            std::byte{0},   std::byte{255}, std::byte{0},   std::byte{255},
                            std::byte{0},   std::byte{0},   std::byte{255}, std::byte{255},
                            std::byte{255}, std::byte{255}, std::byte{255}, std::byte{255}};
    f.renderer->createTexture(tex, {2, 2, wb::PixelFormat::RGBA8}, px4);
}

// Frame `frame` of a list mixing filters within the frame, from frame to frame, and in and out of
// a layer, sampling `tex`.
wb::DrawList mixedFilters(int frame, wb::TextureId tex) {
    wb::DrawList dl;
    wb::Painter p(dl, 1, viewport(1));
    const auto first = frame % 2 == 0 ? wb::TextureFilter::Nearest : wb::TextureFilter::Linear;
    const auto second = frame % 3 == 0 ? wb::TextureFilter::Nearest : wb::TextureFilter::Linear;
    p.image(tex, {0, 0, 40, 40}, {0, 0, 1, 1}, kWhite, first);
    p.image(tex, {40, 0, 40, 40}, {0, 0, 1, 1}, kWhite, second);
    p.beginLayer(wb::Effects{.isolate = true}, {0, 64, 64, 64}, 3);
    p.image(tex, {0, 64, 64, 64}, {0, 0, 1, 1}, kWhite, second);
    p.image(tex, {16, 80, 32, 32}, {0, 0, 1, 1}, kWhite, first);
    p.endLayer();
    return dl;
}

}  // namespace

TEST_CASE("vk no sampler or pipeline is created after setup") {
    RenderFixture f;
    const Stats setup = f.renderer->stats();
    CHECK(setup.samplersCreated == 2);  // linear and nearest, with the renderer
    const wb::TextureId tex{5};
    createQuadTexture(f, tex);
    std::uint64_t pipelines = 0;
    for (int frame = 0; frame < 60; ++frame) {
        render(f, mixedFilters(frame, tex));
        if (frame == 0) pipelines = f.renderer->stats().pipelinesCreated;
    }
    CHECK(pipelines > 0);
    CHECK(f.renderer->stats().pipelinesCreated == pipelines);
    CHECK(f.renderer->stats().samplersCreated == 2);
}

TEST_CASE("nearest draws and external bindings are validation clean in RenderPass and Dynamic modes") {
    WB_VK_EACH_MODE(mode)
    RenderFixture f;
    if (!f.supports(mode)) {
        MESSAGE("the device has no dynamic rendering: this mode was not exercised");
        return;
    }
    const HostImage a = clearedImage(f, {{1, 0, 0, 1}});
    const HostImage b = clearedImage(f, {{0, 0, 1, 1}});
    const wb::TextureId tex{5}, external{6};
    createQuadTexture(f, tex);
    for (int frame = 0; frame < 4; ++frame) {
        // The external rebound, with both filters, in a layer and in the window.
        f.renderer->setExternalTexture(external, frame % 2 == 0 ? a.view : b.view, kRead);
        wb::DrawList dl = mixedFilters(frame, tex);
        {
            wb::Painter p(dl, 1, viewport(1));
            p.image(external, {80, 0, 40, 40}, {0, 0, 1, 1}, kWhite, wb::TextureFilter::Nearest);
            p.beginLayer(wb::Effects{.isolate = true}, {80, 64, 40, 40}, 4);
            p.image(external, {80, 64, 40, 40}, {0, 0, 1, 1}, kWhite, wb::TextureFilter::Linear);
            p.image(external, {90, 74, 20, 20}, {0, 0, 1, 1}, kWhite, wb::TextureFilter::Nearest);
            p.endLayer();
        }
        const Image img = render(f, dl, kBlack, mode);
        const Px want = frame % 2 == 0 ? Px{255, 0, 0, 255} : Px{0, 0, 255, 255};
        CHECK(f.px(img, 100, 20) == want);
        CHECK(f.px(img, 100, 84) == want);
        CHECK(f.px(img, 8, 8) == Px{255, 0, 0, 255});  // the quad texture's first texel
    }
    // Unbound: the id draws nothing, and the views can go.
    f.renderer->setExternalTexture(external, VK_NULL_HANDLE, kRead);
    const Image after = render(f, mixedFilters(0, tex), kBlack, mode);
    CHECK(f.px(after, 100, 20) == Px{0, 0, 0, 255});
}

TEST_CASE("vk a moved layer re-renders") {
    RenderFixture f;
    const auto at = [](float x, bool layered) {
        wb::DrawList dl;
        wb::Painter p(dl, 1, viewport(1));
        if (layered) p.beginLayer(wb::Effects{.spread = wb::SpreadEffect{.radius = 4}}, {x, 40, 30, 30}, 4);
        p.fillRoundedRect({x, 40, 30, 30}, 6, {200, 120, 40, 255});
        if (layered) p.endLayer();
        return dl;
    };
    const Image a = render(f, at(20, true));
    CHECK(f.px(a, 35, 55) == Px{200, 120, 40, 255});
    const Image b = render(f, at(60, true));
    CHECK(f.px(b, 75, 55) == Px{200, 120, 40, 255});
    CHECK(f.px(b, 35, 55) == Px{0, 0, 0, 0});
    CHECK(maxDiff(a, render(f, at(20, true))) == 0);
    const Stats before = f.renderer->stats();
    const Image c = render(f, at(60.5f, true));
    CHECK(f.renderer->stats().layerPasses == before.layerPasses + 1);
    const Image plainC = render(f, at(60.5f, false));
    for (int y = 36; y < 76; ++y)
        for (int x = 56; x < 96; ++x) {
            if (f.px(plainC, x, y)[3] != 255) continue;
            CAPTURE(x);
            CAPTURE(y);
            WB_CHECK_PX(f.px(c, x, y), f.px(plainC, x, y), 1);
        }
}

TEST_CASE("vk a layer larger than the cap draws plain content") {
    RenderFixture f;
    RendererAccess::injectLayerExtentLimit(*f.renderer, 32);
    wb::DrawList plain, layered;
    {
        wb::Painter p(plain, 1, viewport(1));
        scene(p, kSize);
        p.fillRect({100, 100, 10, 10}, {54, 54, 54, 255});
    }
    {
        wb::Painter p(layered, 1, viewport(1));
        p.beginLayer(wb::Effects{.spread = wb::SpreadEffect{.radius = 4},
                                 .color = wb::ColorEffect{.kind = wb::ColorEffectKind::Desaturate}},
                     {0, 0, kSize, kSize}, 1);
        scene(p, kSize);
        p.endLayer();
        p.beginLayer(wb::Effects{.color = wb::ColorEffect{.kind = wb::ColorEffectKind::Desaturate}},
                     {100, 100, 10, 10}, 2);
        p.fillRect({100, 100, 10, 10}, {255, 0, 0, 255});
        p.endLayer();
    }
    const Stats before = f.renderer->stats();
    const vt::PixelDiff d = vt::maxDiff(render(f, plain, kBlack), render(f, layered, kBlack), kSize);
    CHECK_MESSAGE(d.diff <= 2, vt::str(d));
    const Stats after = f.renderer->stats();
    CHECK(after.layerPasses == before.layerPasses + 1);
    CHECK(after.blurPasses == before.blurPasses);
}

TEST_CASE("vk a layer that contains a backdrop is never cached") {
    RenderFixture f;
    const auto paint = [](wb::Color background) {
        wb::DrawList dl;
        wb::Painter p(dl, 1, viewport(1));
        p.fillRect({0, 0, kSize, kSize}, background);
        p.beginLayer(wb::Effects{.isolate = true}, {32, 32, 64, 64}, 8);
        p.backdrop(wb::BackdropBlur{.radius = 4}, {32, 32, 64, 64}, 0);
        p.fillRect({40, 40, 8, 8}, {255, 0, 0, 255});
        p.endLayer();
        return dl;
    };
    const wb::DrawList dark = paint({0, 0, 0, 255}), light = paint({255, 255, 255, 255});
    REQUIRE(dark.layers.size() == 2);
    CHECK(dark.layers[1].contentHash == light.layers[1].contentHash);
    CHECK(f.px(render(f, dark), 64, 64) == Px{0, 0, 0, 255});
    CHECK(f.px(render(f, light), 64, 64) == Px{255, 255, 255, 255});
    CHECK(f.px(render(f, dark), 64, 64) == Px{0, 0, 0, 255});
    CHECK(f.renderer->stats().layerPasses == 3);
    CHECK(f.renderer->stats().layerCacheHits == 0);
}

TEST_CASE("vk no pipeline is created after the renderer is set up") {
    RenderFixture f;
    const TargetId id = f.target(kFormat, Mode::RenderPass);
    wb::Context ctx;
    ctx.setRenderer(f.renderer.get());
    auto& w = ctx.createWindow({.size{kSize, kSize}});
    auto& canvas = w.root().add<wb::Canvas>();
    std::vector<MakesTexture*> tiles;
    for (int i = 0; i < 4; ++i) {
        const float x = 8 + static_cast<float>(i % 2) * 60, y = 8 + static_cast<float>(i / 2) * 60;
        tiles.push_back(&addAt<MakesTexture>(canvas, {x, y, x + 50, y + 50}));
    }
    const std::array<wb::Effects, 7> kinds{
        wb::Effects{.spread = wb::SpreadEffect{}},
        wb::Effects{.spread = wb::SpreadEffect{.kind = wb::SpreadKind::Outline, .radius = 2}},
        wb::Effects{.color = wb::ColorEffect{.kind = wb::ColorEffectKind::Dissolve, .amount = 0.4f}},
        wb::Effects{.deform = wb::DeformEffect{}},
        wb::Effects{.backdrop = wb::BackdropBlur{}},
        wb::Effects{.isolate = true},
        wb::Effects{}};
    const HostTarget t = f.makeTarget(kFormat, kExtent);
    const std::uint64_t pipelines = f.renderer->stats().pipelinesCreated;
    CHECK(pipelines > 0);
    for (int frame = 0; frame < 60; ++frame) {
        for (std::size_t i = 0; i < tiles.size(); ++i)
            tiles[i]->setEffects(kinds[(static_cast<std::size_t>(frame) + i) % kinds.size()]);
        ctx.update(1.0 / 60);
        ctx.render();
        Frame fr = f.renderer->takeFrame();
        VkCommandBuffer cmd = f.begin();
        const auto slot = static_cast<std::uint32_t>(frame % 2);
        CHECK(f.renderer->prepare(fr, cmd, slot));
        f.beginPass(cmd, t, Mode::RenderPass);
        CHECK(f.renderer->draw(fr, w.id(), cmd, {id, kExtent, slot}));
        f.endPass(cmd, Mode::RenderPass);
        f.submitAndWait(cmd);
    }
    CHECK(f.renderer->stats().pipelinesCreated == pipelines);
    CHECK(f.renderer->stats().layerPasses > 0);
    CHECK(f.renderer->stats().backdropCaptures > 0);
    ctx.setRenderer(nullptr);
}

TEST_CASE("vk prepare creates the frame's layer textures and draw creates none") {
    RenderFixture f;
    const TargetId id = f.target(kFormat, Mode::RenderPass);
    wb::Context ctx;
    ctx.setRenderer(f.renderer.get());
    auto& w = ctx.createWindow({.size{kSize, kSize}});
    auto& canvas = w.root().add<wb::Canvas>();
    auto& tile = addAt<MakesTexture>(canvas, {20, 20, 80, 80});
    tile.setEffects(wb::Effects{.spread = wb::SpreadEffect{.radius = 6}});
    auto& panel = addAt<MakesTexture>(canvas, {70, 70, 120, 120});
    panel.setEffects(wb::Effects{.backdrop = wb::BackdropBlur{}});
    const HostTarget t = f.makeTarget(kFormat, kExtent);
    for (int frame = 0; frame < 2; ++frame) {
        ctx.update(1.0 / 60);
        ctx.render();
        Frame fr = f.renderer->takeFrame();
        VkCommandBuffer cmd = f.begin();
        CHECK(f.renderer->prepare(fr, cmd, 0));
        const std::uint64_t created = f.renderer->stats().layerTexturesCreated;
        if (frame == 0) CHECK(created > 0);
        f.beginPass(cmd, t, Mode::RenderPass);
        CHECK(f.renderer->draw(fr, w.id(), cmd, {id, kExtent, 0}));
        f.endPass(cmd, Mode::RenderPass);
        f.submitAndWait(cmd);
        CHECK(f.renderer->stats().layerTexturesCreated == created);
    }
    CHECK(f.renderer->stats().layerTexturesLive > 0);
    ctx.setRenderer(nullptr);
}

// A layer nested in an isolate layer: opaque content with anti-aliased edges, no overlapping
// translucency (R22).
void nestedScene(wb::Painter& p, bool layered) {
    p.fillRect({4, 4, 120, 120}, {30, 40, 60, 255});
    if (layered) p.beginLayer(wb::Effects{.isolate = true}, {16, 16, 96, 96}, 1);
    p.fillRoundedRect({16, 16, 96, 96}, 12, {40, 90, 200, 255});
    if (layered) p.beginLayer(wb::Effects{.isolate = true}, {36, 36, 50, 40}, 2);
    p.fillRoundedRect({36.5f, 36.5f, 49, 39}, 9, {220, 60, 40, 255});
    if (layered) p.endLayer();
    if (layered) p.endLayer();
}

// A glowing green square drawn before a backdrop panel over it, on black.
wb::DrawList glowUnderBackdrop() {
    wb::DrawList dl;
    wb::Painter p(dl, 1, viewport(1));
    p.fillRect({0, 0, kSize, kSize}, {0, 0, 0, 255});
    p.beginLayer(wb::Effects{.spread = wb::SpreadEffect{.color = {0, 255, 0, 255}, .radius = 8}}, {24, 24, 24, 24}, 1);
    p.fillRect({24, 24, 24, 24}, {0, 255, 0, 255});
    p.endLayer();
    p.backdrop(wb::BackdropBlur{.radius = 8}, {16, 16, 64, 64}, 8);
    return dl;
}

TEST_CASE("vk a layer nested in an isolate layer matches the plain drawing") {
    RenderFixture f;
    wb::DrawList plain, layered;
    {
        wb::Painter p(plain, 1, viewport(1));
        nestedScene(p, false);
    }
    {
        wb::Painter p(layered, 1, viewport(1));
        nestedScene(p, true);
    }
    REQUIRE(layered.layers.size() == 2);
    for (const VkClearColorValue clear : {kClear, VkClearColorValue{{0.2f, 0.3f, 0.4f, 1.f}}}) {
        CAPTURE(clear.float32[3]);
        const Image a = render(f, plain, clear);
        const Image b = render(f, layered, clear);
        CHECK(f.px(b, 60, 55) == Px{220, 60, 40, 255});  // the nested layer is composited
        const vt::PixelDiff d = vt::maxDiff(a, b, kSize);
        CHECK_MESSAGE(d.diff <= 1, vt::str(d));
    }
}

TEST_CASE("vk a backdrop blurs a glowing layer drawn before it") {
    RenderFixture f;
    const Image img = render(f, glowUnderBackdrop(), kBlack);
    const Px centre = f.px(img, 36, 36);  // the square's centre, under the panel
    CAPTURE(centre);
    CHECK(centre[1] > 100);
    CHECK(centre[0] <= 2);
    CHECK(centre[3] == 255);
    CHECK(f.px(img, 52, 36)[1] > 0);  // the glow, 4 px outside the square, blurred too
    CHECK(f.px(img, 100, 100) == Px{0, 0, 0, 255});  // outside the panel and the glow
}

TEST_CASE("vk a glowing layer under a backdrop matches the SDL3 renderer within 4") {
    const vt::ParitySession session;
    if (!session.run()) return;
    RenderFixture vf(*session.dev);
    vt::SdlReference sf(session.sdl);
    const wb::DrawList dl = glowUnderBackdrop();
    const Image reference = sf.renderList(dl, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, kExtent, {0, 0, 0, 1});
    const Image actual = vf.renderList(dl, kFormat, Mode::RenderPass, kBlack, kExtent);
    CHECK(vf.px(actual, 36, 36)[1] > 100);
    const vt::PixelDiff d = vt::maxDiff(reference, actual, kSize);
    CHECK_MESSAGE(d.diff <= 4, vt::str(d));
}

TEST_CASE("a frame drawn after a later frame's prepare draws plain content") {
    RenderFixture f;
    const TargetId id = f.target(kFormat, Mode::RenderPass);
    const wb::DrawList n = squareWith(wb::Effects{.spread = wb::SpreadEffect{.radius = 8},
                                                  .color = wb::ColorEffect{.kind = wb::ColorEffectKind::Tint,
                                                                           .color = {255, 0, 0, 255},
                                                                           .amount = 1}});
    const wb::DrawList next = squareWith(wb::Effects{.spread = wb::SpreadEffect{.radius = 8}}, {0, 0, 255, 255});
    const wb::FrameOutput fn = RenderFixture::frame(n, kWindow, kSize, kSize);
    f.renderer->render({&fn, 1});
    Frame frameN = f.renderer->takeFrame();
    const wb::FrameOutput fnext = RenderFixture::frame(next, kWindow, kSize, kSize);
    f.renderer->render({&fnext, 1});
    Frame frameNext = f.renderer->takeFrame();

    // Frame N prepared on slot 0, then N + 1 prepared and drawn on slot 1 (the same layer key, so
    // it re-renders the image N's prepare wrote).
    VkCommandBuffer cmd = f.begin();
    CHECK(f.renderer->prepare(frameN, cmd, 0));
    f.submitAndWait(cmd);
    const HostTarget tNext = f.makeTarget(kFormat, kExtent);
    cmd = f.begin();
    CHECK(f.renderer->prepare(frameNext, cmd, 1));
    f.beginPass(cmd, tNext, Mode::RenderPass, kClear);
    CHECK(f.renderer->draw(frameNext, kWindow, cmd, {id, kExtent, 1}));
    f.endPass(cmd, Mode::RenderPass);
    f.submitAndWait(cmd);
    CHECK(f.px(f.read(tNext), 64, 64) == Px{0, 0, 255, 255});

    // Then N drawn on slot 0: plain content, not N + 1's images.
    const HostTarget tN = f.makeTarget(kFormat, kExtent);
    cmd = f.begin();
    f.beginPass(cmd, tN, Mode::RenderPass, kClear);
    CHECK(f.renderer->draw(frameN, kWindow, cmd, {id, kExtent, 0}));
    f.endPass(cmd, Mode::RenderPass);
    f.submitAndWait(cmd);
    CHECK(maxDiff(f.read(tN), render(f, plainSquare())) == 0);
}

// --- Vulkan only ---

TEST_CASE("draw without prepare composites nothing and draws plain content") {
    RenderFixture f;
    const TargetId id = f.target(kFormat, Mode::RenderPass);
    const wb::DrawList glow = squareWith(wb::Effects{.spread = wb::SpreadEffect{.radius = 8},
                                                     .color = wb::ColorEffect{.kind = wb::ColorEffectKind::Tint,
                                                                              .color = {255, 0, 0, 255},
                                                                              .amount = 1}});
    // A first prepared frame (the fallback white is uploaded by the first prepare).
    const Image prepared = render(f, glow);
    CHECK(f.px(prepared, 83, 64)[3] > 0);
    WB_CHECK_PX(f.px(prepared, 64, 64), (Px{255, 0, 0, 255}), 2);
    const Stats before = f.renderer->stats();

    const wb::FrameOutput fo = RenderFixture::frame(glow, kWindow, kSize, kSize);
    f.renderer->render({&fo, 1});
    Frame frame = f.renderer->takeFrame();
    const HostTarget t = f.makeTarget(kFormat, kExtent);
    VkCommandBuffer cmd = f.begin();
    f.beginPass(cmd, t, Mode::RenderPass, kClear);
    CHECK(f.renderer->draw(frame, kWindow, cmd, {id, kExtent, 0}));
    f.endPass(cmd, Mode::RenderPass);
    f.submitAndWait(cmd);
    const Image img = f.read(t);
    CHECK(maxDiff(img, render(f, plainSquare())) == 0);  // no glow, no tint
    const Stats after = f.renderer->stats();
    CHECK(after.layerCacheHits == before.layerCacheHits + 0);
    CHECK(after.layerPasses == before.layerPasses);
}

TEST_CASE("renderToImage applies effects") {
    RenderFixture f;
    const wb::DrawList dl = squareWith(wb::Effects{.spread = wb::SpreadEffect{.radius = 8},
                                                   .color = wb::ColorEffect{.kind = wb::ColorEffectKind::Desaturate,
                                                                            .amount = 1}},
                                       {255, 0, 0, 255});
    const Image drawn = render(f, dl);
    const HostImage h = makeHostImage(f);
    const Image img = renderToImage(f, dl, h, kClear);
    WB_CHECK_PX(f.px(img, 64, 64), (Px{54, 54, 54, 255}), 2);
    CHECK(f.px(img, 83, 64)[3] > 0);
    CHECK(maxDiff(img, drawn) == 0);
}

TEST_CASE("a frame prepared on slot 0 and another on slot 1 keep their own layer textures until retired") {
    RenderFixture f;
    const TargetId id = f.target(kFormat, Mode::RenderPass);
    const wb::Effects glow{.spread = wb::SpreadEffect{.color = {0, 255, 0, 255}, .radius = 6}};
    const wb::DrawList a = squareWith(glow, {255, 0, 0, 255});
    const wb::DrawList b = squareWith(glow, {0, 0, 255, 255}, {40, 40, 48, 48});  // a bigger layer
    const HostTarget ta = f.makeTarget(kFormat, kExtent), tb = f.makeTarget(kFormat, kExtent);
    const auto record = [&](const wb::DrawList& dl, const HostTarget& t, std::uint32_t slot) {
        const wb::FrameOutput fo = RenderFixture::frame(dl, kWindow, kSize, kSize);
        f.renderer->render({&fo, 1});
        Frame frame = f.renderer->takeFrame();
        VkCommandBuffer cmd = f.begin();
        CHECK(f.renderer->prepare(frame, cmd, slot));
        f.beginPass(cmd, t, Mode::RenderPass, kClear);
        CHECK(f.renderer->draw(frame, kWindow, cmd, {id, kExtent, slot}));
        f.endPass(cmd, Mode::RenderPass);
        return f.submit(cmd);
    };
    // Both in flight at once: the second re-renders the layer into another texture while the
    // first may still sample its own.
    Submitted sa = record(a, ta, 0);
    Submitted sb = record(b, tb, 1);
    f.wait(sa);
    f.wait(sb);
    const Image ia = f.read(ta), ib = f.read(tb);
    CHECK(f.px(ia, 64, 64) == Px{255, 0, 0, 255});
    CHECK(f.px(ia, 83, 64)[1] > 0);
    CHECK(f.px(ia, 90, 90) == Px{0, 0, 0, 0});  // only the smaller layer's glow
    CHECK(f.px(ib, 64, 64) == Px{0, 0, 255, 255});
    CHECK(f.px(ib, 86, 86) == Px{0, 0, 255, 255});
    const std::uint64_t live = f.renderer->stats().layerTexturesLive;
    CHECK(live > 0);

    // Frames without layers, two in flight: the pool's textures age out and are destroyed only
    // when the slot that released them retires (validation would report an image destroyed in use).
    const wb::DrawList plain = plainSquare();
    Submitted inFlight[2]{};
    for (int i = 0; i < 130; ++i) {
        const auto slot = static_cast<std::uint32_t>(i % 2);
        if (inFlight[slot].fence) f.wait(inFlight[slot]);
        inFlight[slot] = record(plain, slot == 0 ? ta : tb, slot);
    }
    for (Submitted& s : inFlight)
        if (s.fence) f.wait(s);
    CHECK(f.renderer->stats().layerTexturesLive == 0);
    CHECK(f.px(f.read(ta), 64, 64) == Px{255, 255, 255, 255});
}

TEST_CASE("a recovered device re-renders every layer") {
    vt::ValidationScope validation;
    wb::vulkan::Device& dev = vt::device();
    std::string error;
    auto renderer = Renderer::create(dev.rendererInfo(2), &error);
    REQUIRE_MESSAGE(renderer != nullptr, error);
    TargetDesc desc;
    desc.format = kFormat;
    const std::optional<TargetId> target = renderer->addTarget(desc, &error);
    REQUIRE_MESSAGE(target.has_value(), error);
    wb::DrawList dl;
    {
        wb::Painter p(dl, 1, viewport(1));
        p.beginLayer(wb::Effects{.spread = wb::SpreadEffect{.radius = 6}}, {20, 20, 40, 40}, 1);
        p.fillRect({20, 20, 40, 40}, {255, 0, 0, 255});
        p.endLayer();
        p.beginLayer(wb::Effects{.isolate = true}, {70, 70, 40, 40}, 2);
        p.fillRect({70, 70, 40, 40}, {0, 0, 255, 255});
        p.endLayer();
        p.backdrop(wb::BackdropBlur{.radius = 4}, {10, 80, 40, 40}, 4);
    }
    const auto draw = [&](vt::VkFixture& f) {
        const HostImage h = makeHostImage(f);
        const wb::FrameOutput fo = RenderFixture::frame(dl, kWindow, kSize, kSize);
        renderer->render({&fo, 1});
        Frame frame = renderer->takeFrame();
        VkCommandBuffer cmd = f.begin();
        CHECK(renderer->prepare(frame, cmd, 0));
        CHECK(renderer->renderToImage(frame, kWindow, cmd, imageInfo(*target, h, kClear)));
        f.submitAndWait(cmd);
        return f.readback(h.image, kFormat, kExtent, kRead);
    };
    Image a;
    {
        vt::VkFixture f(dev);
        a = draw(f);
        CHECK(renderer->stats().layerPasses == 2);
        draw(f);
        CHECK(renderer->stats().layerPasses == 2);  // cached
        CHECK(renderer->stats().layerTexturesLive > 0);
        renderer->setDeviceLost();
        renderer->releaseDevice();
        CHECK(renderer->stats().layerTexturesLive == 0);
    }
    REQUIRE_MESSAGE(dev.recreateDevice(&error), error);
    wb::vulkan::RendererCreateInfo info = dev.rendererInfo(2);
    info.targets.push_back(desc);
    REQUIRE_MESSAGE(renderer->recreate(info, &error), error);
    vt::VkFixture f(dev);
    const Stats before = renderer->stats();
    const Image b = draw(f);
    CHECK(renderer->stats().layerPasses == before.layerPasses + 2);
    CHECK(renderer->stats().backdropCaptures == before.backdropCaptures + 1);
    const vt::PixelDiff d = vt::maxDiff(a, b, kSize);
    CHECK_MESSAGE(d.diff == 0, vt::str(d));
}

TEST_CASE("layer passes are validation clean in RenderPass and Dynamic modes") {
    WB_VK_EACH_MODE(mode)
    RenderFixture f;
    if (!f.supports(mode)) {
        MESSAGE("the device has no dynamic rendering: this mode was not exercised");
        return;
    }
    wb::DrawList dl;
    {
        wb::Painter p(dl, 1, viewport(1));
        stripes(p);
        p.beginLayer(wb::Effects{.spread = wb::SpreadEffect{.radius = 6}}, {8, 8, 56, 56}, 1);
        p.fillRect({8, 8, 56, 56}, {40, 160, 230, 255});
        p.beginLayer(wb::Effects{.spread = wb::SpreadEffect{.kind = wb::SpreadKind::Outline, .radius = 2},
                                 .color = wb::ColorEffect{.kind = wb::ColorEffectKind::Dissolve, .amount = 0.3f}},
                     {16, 16, 24, 24}, 2);
        p.fillRect({16, 16, 24, 24}, {255, 255, 0, 255});
        p.endLayer();
        p.backdrop(wb::BackdropBlur{.radius = 4, .tint = {0, 0, 0, 40}}, {30, 30, 30, 30}, 6);
        p.endLayer();
        p.beginLayer(wb::Effects{.deform = wb::DeformEffect{.kind = wb::DeformKind::Wobble}}, {70, 70, 40, 40}, 3);
        p.fillRect({70, 70, 40, 40}, {255, 0, 0, 255});
        p.endLayer();
        p.backdrop(wb::BackdropBlur{.radius = 8}, {64, 8, 56, 40}, 8);
    }
    const Image first = render(f, dl, kBlack, mode);
    const Image second = render(f, dl, kBlack, mode);
    CHECK(vt::nonZeroTexels(first) > 0);
    CHECK(maxDiff(first, second) == 0);
    CHECK(f.renderer->stats().backdropCaptures == 4);
    CHECK(f.renderer->stats().layerCacheHits > 0);
}

namespace {

// The reference effect screen (plan, "Performance budget") on `dev`: 4 glows, 2 shines, 2
// wobbles, a backdrop, a dissolve and 2 isolated widgets, all animating, 960 x 600. Per frame:
// update, render, takeFrame, prepare, a host pass with draw, submit and wait. Returns the
// allocations counted around the WidgetBox calls of the 120 measured frames (after 30 warm-up).
std::size_t effectScreenAllocations(wb::vulkan::Device& dev) {
    RenderFixture f(dev);
    const TargetId id = f.target(kFormat, Mode::RenderPass);
    wb::Context ctx;
    ctx.setRenderer(f.renderer.get());
    auto& win = ctx.createWindow({.size{640, 400}, .dpiScale = 1.5f});
    auto& canvas = win.root().add<wb::Canvas>();
    std::vector<Tile*> tiles;
    for (int i = 0; i < 12; ++i) {
        auto& t = canvas.add<Tile>();
        const float x = 20 + static_cast<float>(i % 4) * 150, y = 20 + static_cast<float>(i / 4) * 120;
        t.layout().offsets = {x, y, x + 110, y + 70};
        t.add<wb::Label>("Effect");
        tiles.push_back(&t);
    }
    const wb::ColorEffect shine{.kind = wb::ColorEffectKind::Shine, .speed = 1};
    tiles[4]->setEffects(wb::Effects{.color = shine});
    tiles[5]->setEffects(wb::Effects{.spread = wb::SpreadEffect{}, .color = shine});
    tiles[6]->setEffects(wb::Effects{.deform = wb::DeformEffect{}});
    tiles[7]->setEffects(wb::Effects{.deform = wb::DeformEffect{.kind = wb::DeformKind::Ripple}});
    tiles[8]->setEffects(wb::Effects{.backdrop = wb::BackdropBlur{.tint = {0, 0, 0, 40}}});
    tiles[10]->setEffects(wb::Effects{.isolate = true});
    tiles[11]->setEffects(wb::Effects{.isolate = true});
    constexpr VkExtent2D kScreen{960, 600};
    const HostTarget t = f.makeTarget(kFormat, kScreen);

    int frame = 0;
    std::size_t counted = 0;
    const auto step = [&] {
        const auto slot = static_cast<std::uint32_t>(frame % 2);
        VkCommandBuffer cmd = f.begin();  // the test's own Vulkan calls are not counted
        std::size_t before = wb::test::allocations();
        const int k = frame % 24;
        for (int i = 0; i < 4; ++i)
            tiles[static_cast<std::size_t>(i)]->setEffects(
                wb::Effects{.spread = wb::SpreadEffect{.radius = 4 + static_cast<float>((k + i) % 8)}});
        tiles[9]->setEffects(wb::Effects{
            .color = wb::ColorEffect{.kind = wb::ColorEffectKind::Dissolve, .amount = static_cast<float>(k) / 24}});
        tiles[10]->setOpacity(0.5f + static_cast<float>(k) / 48);
        tiles[11]->setOpacity(1.f - static_cast<float>(k) / 48);
        ++frame;
        ctx.update(1.0 / 60);
        ctx.render();
        Frame fr = f.renderer->takeFrame();
        const bool prepared = f.renderer->prepare(fr, cmd, slot);
        counted += wb::test::allocations() - before;
        f.beginPass(cmd, t, Mode::RenderPass);
        before = wb::test::allocations();
        const bool drawn = f.renderer->draw(fr, win.id(), cmd, {id, kScreen, slot});
        counted += wb::test::allocations() - before;
        f.endPass(cmd, Mode::RenderPass);
        f.submitAndWait(cmd);
        before = wb::test::allocations();
        fr = Frame{};
        counted += wb::test::allocations() - before;
        CHECK(prepared);
        CHECK(drawn);
    };
    for (int i = 0; i < 30; ++i) step();
    counted = 0;
    const Stats before = f.renderer->stats();
    for (int i = 0; i < 120; ++i) step();
    const Stats after = f.renderer->stats();
    CHECK(after.pipelinesCreated == before.pipelinesCreated);
    CHECK(after.layerTexturesCreated == before.layerTexturesCreated);
    CHECK(after.buffersGrown == before.buffersGrown);
    CHECK(after.descriptorPoolsCreated == before.descriptorPoolsCreated);
    CHECK(after.layerPasses > before.layerPasses);
    CHECK(after.layerCacheHits > before.layerCacheHits);
    CHECK(after.backdropCaptures == before.backdropCaptures + 120);
    // The pass budget: at most layers + 2 * blurred spreads + outline passes + 3 * backdrops per
    // frame (11 + 2 * 5 + 0 + 3).
    CHECK(after.layerPasses + after.blurPasses + after.backdropCaptures -
              (before.layerPasses + before.blurPasses + before.backdropCaptures) <=
          120u * 24u);
    ctx.setRenderer(nullptr);
    return counted;
}

}  // namespace

TEST_CASE("the Vulkan renderer prepares and draws the effect screen without allocating per frame") {
    {
        INFO("validated device, not counted");
        effectScreenAllocations(vt::device());
    }
    const vt::AllocationDevice alloc;
    REQUIRE(alloc.dev != nullptr);
    const std::size_t counted = effectScreenAllocations(*alloc.dev);
    CHECK_MESSAGE(counted == 0, "on " << alloc.dev->deviceName());
}

namespace {

// The reference skin screen (skin_screen.hpp) on `dev`, its looping flipbooks sampled Nearest and
// everything else Linear, 1200 x 2100. Per frame: update, render, takeFrame, prepare, a host pass
// with draw, submit and wait. Returns the allocations counted around the WidgetBox calls of the
// 120 measured frames (after 30 warm-up).
std::size_t skinScreenAllocations(wb::vulkan::Device& dev) {
    RenderFixture f(dev);
    const TargetId id = f.target(kFormat, Mode::RenderPass);
    wb::Context ctx;
    ctx.setRenderer(f.renderer.get());
    const wb::test::SkinIds ids = wb::test::createSkinTextures(ctx);
    wb::test::SkinScreen screen(ctx, ids, wb::TextureFilter::Nearest);
    REQUIRE(screen.ringButton->hasFocus());
    constexpr VkExtent2D kScreen{1200, 2100};  // the window's pixel size at scale 1.5
    const HostTarget t = f.makeTarget(kFormat, kScreen);

    std::size_t counted = 0;
    const auto step = [&] {
        const auto slot = static_cast<std::uint32_t>(screen.frame % 2);
        VkCommandBuffer cmd = f.begin();  // the test's own Vulkan calls are not counted
        std::size_t before = wb::test::allocations();
        screen.toggle();
        ctx.update(1.0 / 60);
        ctx.render();
        Frame fr = f.renderer->takeFrame();
        const bool prepared = f.renderer->prepare(fr, cmd, slot);
        counted += wb::test::allocations() - before;
        f.beginPass(cmd, t, Mode::RenderPass);
        before = wb::test::allocations();
        const bool drawn = f.renderer->draw(fr, screen.win->id(), cmd, {id, kScreen, slot});
        counted += wb::test::allocations() - before;
        f.endPass(cmd, Mode::RenderPass);
        f.submitAndWait(cmd);
        before = wb::test::allocations();
        fr = Frame{};
        counted += wb::test::allocations() - before;
        CHECK(prepared);
        CHECK(drawn);
    };
    for (int i = 0; i < 30; ++i) step();
    counted = 0;
    const int layoutPasses = screen.layoutPasses();
    const std::size_t registered = wb::test::registeredTextures(ctx);
    const Stats before = f.renderer->stats();
    for (int i = 0; i < 120; ++i) step();
    const Stats after = f.renderer->stats();
    CHECK(screen.layoutPasses() == layoutPasses);
    CHECK(wb::test::registeredTextures(ctx) == registered);
    CHECK(after.imagesCreated == before.imagesCreated);
    CHECK(before.imagesCreated >= wb::test::kSkinRoles);
    CHECK(after.pipelinesCreated == before.pipelinesCreated);
    CHECK(after.samplersCreated == 2);
    CHECK(after.layerTexturesCreated == before.layerTexturesCreated);
    CHECK(after.buffersGrown == before.buffersGrown);
    CHECK(after.descriptorPoolsCreated == before.descriptorPoolsCreated);
    CHECK(after.drawCalls > before.drawCalls);
    ctx.setRenderer(nullptr);
    return counted;
}

}  // namespace

TEST_CASE("the Vulkan renderer draws the skin screen without allocating per frame") {
    {
        INFO("validated device, not counted");
        skinScreenAllocations(vt::device());
    }
    const vt::AllocationDevice alloc;
    REQUIRE(alloc.dev != nullptr);
    const std::size_t counted = skinScreenAllocations(*alloc.dev);
    CHECK_MESSAGE(counted == 0, "on " << alloc.dev->deviceName());
}
