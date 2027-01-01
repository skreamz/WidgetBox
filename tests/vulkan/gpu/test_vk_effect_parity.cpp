// Effect parity and crispness (3c, Decisions "Crispness and parity"): wb::sdl3::Renderer (on an
// SDL_GPU "vulkan" device) and wb::vulkan::Renderer on the same physical device (3b's
// vt::ParitySession, so the NVIDIA two-device skip applies), both host pass modes and both 8-bit
// target formats, every target cleared to transparent black so alpha is compared too.
// - Layer identity: every parity scene, a Context window of real-font text over an opaque fill
//   and the parity Context window, drawn plain and wrapped in an isolate layer at scales 1, 1.5, 2
//   and 3. On each renderer the layer matches the plain drawing within 1, or within 2 for scenes
//   flagged as overlapping translucent draws (R22); the two renderers' layers match within 1.
// - Effects: the renderers match within 2 for colour effects and deforms, within 4 for blurred
//   spreads and backdrops.
// - Clipped and nested layers match the plain drawing (as identity) and each other within 1.
// - The reference effect screen, a Context window, matches between the renderers within 4 at
//   Context time 0 and 1.25 (driven through Context::update).
// - On float targets, in linear light at a white of 1 and 2.5, the renderers match within 0.004 for
//   layers, every effect, a backdrop over a scene image and a custom shader.
// A failed comparison dumps both images (vt::dumpFailure). With WB_PARITY_MEASURE=1 every
// comparison's maximum difference is printed ("measure: <category> | <case> | <diff>"), which is
// how docs/guides/effects.md's numbers were measured.
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "parity_context.hpp"
#include "parity_scenes.hpp"
#include "vk_support.hpp"
#include "widgetbox/effects.hpp"
#include "widgetbox/sdl3.hpp"

namespace wb::vulkan::test {
// tests/shaders/compiled/custom_tint.frag.spv, embedded by tests/CMakeLists.txt.
extern const unsigned char custom_tint_frag_spv[];
extern const std::size_t custom_tint_frag_spv_size;
}  // namespace wb::vulkan::test

namespace vt = wb::vulkan::test;
using vt::Mode;
using namespace vt::parity;

namespace {

using Image = std::vector<std::uint8_t>;

// The tolerances (Decisions "Crispness and parity", R22).
constexpr int kIdentity = 1;            // a layer vs the plain drawing; layers across renderers
constexpr int kIdentityOverlapping = 2; // a layer vs the plain drawing where translucent draws overlap
constexpr int kColour = 2;              // colour effects and deforms across renderers
constexpr int kSpread = 4;              // blurred spreads and backdrops across renderers

}  // namespace

TEST_CASE("every parity scene wrapped in an isolate layer matches its plain drawing on both renderers") {
    WB_EACH_FORMAT_AND_MODE(format, mode)
    const vt::ParitySession session;
    if (!session.run()) return;
    Pair r(session);
    if (!r.vf.supports(mode)) {
        MESSAGE("the device has no dynamic rendering: this mode was not exercised");
        return;
    }
    for (const float scale : {1.f, 1.5f, 2.f, 3.f}) {
        const VkExtent2D extent = extentAt(vt::kParitySize, scale);
        for (const vt::ParityScene& scene : vt::parityScenes()) {
            CAPTURE(scene.name);
            wb::DrawList plain, layered;
            scene.build(plain, scale, false);
            scene.build(layered, scale, true);
            REQUIRE(layered.layers.size() == 1);
            const Image sp = r.sdl(plain, format, extent), sl = r.sdl(layered, format, extent);
            const Image vp = r.vk(plain, format, mode, extent), vl = r.vk(layered, format, mode, extent);
            const int tolerance = scene.overlapsTranslucency ? kIdentityOverlapping : kIdentity;
            const std::string at = std::string(scene.name) + " " + where(format, mode, scale);
            const char* category = scene.overlapsTranslucency ? "identity-overlapping" : "identity";
            expectWithin(category, "SDL3 layer vs plain, " + at, sp, sl, extent, format, tolerance);
            expectWithin(category, "wb::vulkan layer vs plain, " + at, vp, vl, extent, format, tolerance);
            expectWithin("identity-cross", "layers, SDL3 vs wb::vulkan, " + at, sl, vl, extent, format, kIdentity);
        }
    }
}


TEST_CASE("real-font text wrapped in an isolate layer matches its plain drawing on both renderers") {
    // Labels and a Counter over an opaque fill at 1x, 1.5x, 2x and 3x: the crispness bar for text
    // (R22: no overlapping translucency, within 1).
    // Without wb::text the Labels draw nothing, so the case would pass with no text: it is skipped
    // ("Not Run" under ctest) instead.
#if !(defined(WB_VK_HAS_TEXT) && WB_VK_HAS_TEXT)
    vt::skipCase("wb::text is not built (WIDGETBOX_TEXT off): no real-font text to compare");
    return;
#else
    WB_EACH_FORMAT_AND_MODE(format, mode)
    // The text is drawn: inside the box (inset 2 px from its edges), texels other than the box's
    // fill. The five lines measured 3175 such texels at 1x, 5982 at 1.5x, 9753 at 2x and 18962 at
    // 3x (RADV, both renderers); requiring 1500 * scale^2 leaves margin for other fonts' hinting
    // while an empty window (0) fails.
    const auto glyphsDrawn = [&format](const Images& plain, VkExtent2D extent, float scale) {
        const wb::Color fill = vt::OpaqueBox{}.fill;
        const vt::Px want = format.bgra ? vt::Px{fill.b, fill.g, fill.r, fill.a} : vt::Px{fill.r, fill.g, fill.b, fill.a};
        const auto x0 = static_cast<std::uint32_t>(8 * scale) + 2, x1 = static_cast<std::uint32_t>(232 * scale) - 2;
        const auto y0 = static_cast<std::uint32_t>(8 * scale) + 2, y1 = static_cast<std::uint32_t>(152 * scale) - 2;
        for (const Image* img : {&plain.sdl, &plain.vk}) {
            std::size_t ink = 0;
            for (std::uint32_t y = y0; y < y1; ++y)
                for (std::uint32_t x = x0; x < x1; ++x) {
                    const std::size_t i = (std::size_t{y} * extent.width + x) * 4;
                    ink += vt::Px{(*img)[i], (*img)[i + 1], (*img)[i + 2], (*img)[i + 3]} != want;
                }
            if (const char* m = std::getenv("WB_PARITY_MEASURE"); m != nullptr && *m != '\0' && *m != '0')
                MESSAGE("measure: text-ink | " << scale << "x | " << ink);
            CHECK_MESSAGE(static_cast<double>(ink) >= 1500.0 * scale * scale,
                          ink << " texels of text in the plain frame at " << scale << "x");
        }
    };
    checkWindowIdentity(
        format, mode, "the text window", "identity-text", kIdentity,
        [](wb::Context& ctx, float scale) -> wb::Widget& { return vt::buildParityTextWindow(ctx, scale); },
        glyphsDrawn);
#endif
}

TEST_CASE("the parity window wrapped in an isolate layer matches its plain drawing on both renderers") {
    // Overlapping translucency (R22, within 2): the checkbox's and the slider thumb's fills and
    // border strokes overlap along their anti-aliased edges. Measured 1 on RADV and 2 on the
    // NVIDIA proprietary driver. Its text is held to 1 by the case above.
    WB_EACH_FORMAT_AND_MODE(format, mode)
    checkWindowIdentity(format, mode, "the parity window", "identity-window", kIdentityOverlapping,
                        [](wb::Context& ctx, float scale) -> wb::Widget& { return vt::buildParityWindow(ctx, scale); });
}

namespace {

// Every effect scene of `tolerance` through both renderers at scales 1 and 2.
void checkEffects(vt::EffectTolerance tolerance, const FormatPair& format, Mode mode) {
    const vt::ParitySession session;
    if (!session.run()) return;
    Pair r(session);
    if (!r.vf.supports(mode)) {
        MESSAGE("the device has no dynamic rendering: this mode was not exercised");
        return;
    }
    int checked = 0;
    for (const float scale : {1.f, 2.f}) {
        const VkExtent2D extent = extentAt(vt::kParitySize, scale);
        for (const vt::EffectScene& scene : vt::effectScenes()) {
            if (scene.tolerance != tolerance) continue;
            CAPTURE(scene.name);
            wb::DrawList dl;
            vt::buildEffectScene(scene, dl, scale);
            REQUIRE(dl.layers.size() == 1);
            const wb::vulkan::Renderer::Stats before = r.vf.renderer->stats();
            const Image a = r.sdl(dl, format, extent);
            const Image b = r.vk(dl, format, mode, extent);
            const wb::vulkan::Renderer::Stats after = r.vf.renderer->stats();
            // The effect ran: a layer pass (or cache hit), or a backdrop capture.
            CHECK(after.layerPasses + after.layerCacheHits + after.backdropCaptures >
                  before.layerPasses + before.layerCacheHits + before.backdropCaptures);
            // ... and visibly changed the content (both renderers could agree on drawing nothing).
            wb::DrawList without;
            vt::buildEffectScene(scene, without, scale, false);
            CHECK(vt::maxDiff(b, r.vk(without, format, mode, extent), extent.width).diff > 32);
            const bool spread = tolerance == vt::EffectTolerance::Spread;
            expectWithin(spread ? "spread" : "colour",
                         std::string(scene.name) + ", SDL3 vs wb::vulkan, " + where(format, mode, scale), a, b, extent,
                         format, spread ? kSpread : kColour);
            ++checked;
        }
    }
    CHECK(checked > 0);
}

}  // namespace

TEST_CASE("colour effects match between renderers within 2") {
    // Tint, desaturate, dissolve, shine (moving and held) and the three deforms.
    WB_EACH_FORMAT_AND_MODE(format, mode)
    checkEffects(vt::EffectTolerance::Colour, format, mode);
}

TEST_CASE("spread and backdrop effects match between renderers within 4") {
    // Glow (normal and strong), outline, drop shadow, a glow under dissolve and under a wobble,
    // and two backdrops.
    WB_EACH_FORMAT_AND_MODE(format, mode)
    checkEffects(vt::EffectTolerance::Spread, format, mode);
}

TEST_CASE("clipped and nested layers match the plain drawing") {
    WB_EACH_FORMAT_AND_MODE(format, mode)
    const vt::ParitySession session;
    if (!session.run()) return;
    Pair r(session);
    if (!r.vf.supports(mode)) {
        MESSAGE("the device has no dynamic rendering: this mode was not exercised");
        return;
    }
    for (const float scale : {1.f, 1.5f, 2.f, 3.f}) {
        const VkExtent2D extent = extentAt(vt::kParitySize, scale);
        for (const vt::LayerScene& scene : vt::layerScenes()) {
            CAPTURE(scene.name);
            wb::DrawList plain, layered;
            scene.build(plain, scale, false);
            scene.build(layered, scale, true);
            REQUIRE_FALSE(layered.layers.empty());
            const Image sp = r.sdl(plain, format, extent), sl = r.sdl(layered, format, extent);
            const Image vp = r.vk(plain, format, mode, extent), vl = r.vk(layered, format, mode, extent);
            const int tolerance = scene.overlapsTranslucency ? kIdentityOverlapping : kIdentity;
            const std::string at = std::string(scene.name) + " " + where(format, mode, scale);
            expectWithin("nested", "SDL3 layers vs plain, " + at, sp, sl, extent, format, tolerance);
            expectWithin("nested", "wb::vulkan layers vs plain, " + at, vp, vl, extent, format, tolerance);
            expectWithin("identity-cross", "layers, SDL3 vs wb::vulkan, " + at, sl, vl, extent, format, kIdentity);
        }
    }
}

TEST_CASE("the reference effect screen matches between renderers at time 0 and time 1.25") {
    WB_EACH_FORMAT_AND_MODE(format, mode)
    const vt::ParitySession session;
    if (!session.run()) return;
    for (const float scale : {1.f, 1.5f}) {
        CAPTURE(scale);
        Pair r(session);
        if (!r.vf.supports(mode)) {
            MESSAGE("the device has no dynamic rendering: this mode was not exercised");
            return;
        }
        Tee tee(*r.sf.renderer, *r.vf.renderer);
        wb::Context ctx;
        ctx.setRenderer(&tee);
        vt::EffectScreen screen = vt::buildEffectScreen(ctx, scale);
        const VkExtent2D extent{static_cast<std::uint32_t>(std::lround(480 * scale)),
                                static_cast<std::uint32_t>(std::lround(300 * scale))};
        std::optional<Image> first;
        for (const double t : {0.0, 1.25}) {
            CAPTURE(t);
            ctx.update(t - ctx.time());  // the injectable clock: Context::time() is exactly t
            REQUIRE(ctx.time() == t);
            vt::animateEffectScreen(screen, t);
            const wb::vulkan::Renderer::Stats before = r.vf.renderer->stats();
            const Images img = renderContext(r, ctx, *screen.window, format, mode, extent);
            const wb::vulkan::Renderer::Stats after = r.vf.renderer->stats();
            CHECK(after.backdropCaptures == before.backdropCaptures + 1);
            CHECK(after.layerPasses + after.layerCacheHits >= before.layerPasses + before.layerCacheHits + 11);
            expectWithin("screen",
                         "the effect screen at " + std::to_string(t).substr(0, 4) + " s, SDL3 vs wb::vulkan, " +
                             where(format, mode, scale),
                         img.sdl, img.vk, extent, format, kSpread);
            if (first) CHECK(vt::maxDiff(*first, img.vk, extent.width).diff > 0);  // it animated
            first = img.vk;
        }
        ctx.setRenderer(nullptr);
    }
}

TEST_CASE("layers and effects match between renderers on a float target") {
    WB_VK_EACH_MODE(mode)
    const vt::ParitySession session;
    if (!session.run()) return;
    Pair r(session);
    if (!r.vf.supports(mode)) {
        MESSAGE("the device has no dynamic rendering: this mode was not exercised");
        return;
    }
    const VkExtent2D extent = extentAt(vt::kParitySize, 1);
    for (const float white : {1.f, 2.5f}) {
        const FormatPair format = halfFloats(white);
        const auto compare = [&](std::string_view name, const wb::DrawList& dl) {
            REQUIRE_FALSE(dl.layers.empty());
            expectFloatsWithin(std::string(name) + " at white " + std::to_string(white), r.sdl(dl, format, extent),
                               r.vk(dl, format, mode, extent), extent, kFloatTolerance);
        };
        for (const vt::ParityScene& scene : vt::parityScenes()) {
            wb::DrawList dl;
            scene.build(dl, 1, true);
            compare(scene.name, dl);
        }
        for (const vt::LayerScene& scene : vt::layerScenes()) {
            wb::DrawList dl;
            scene.build(dl, 1, true);
            compare(scene.name, dl);
        }
        for (const vt::EffectScene& scene : vt::effectScenes()) {
            wb::DrawList dl;
            vt::buildEffectScene(scene, dl, 1);
            compare(scene.name, dl);
        }
    }
}

TEST_CASE("a custom shader matches between renderers on a float target") {
    const vt::ParitySession session;
    if (!session.run()) return;
    Pair r(session);
    // SDL takes SPIR-V on its Vulkan device; the id comes from one counter for both.
    wb::sdl3::CustomShaderDesc desc;
    desc.spirv = {reinterpret_cast<const std::byte*>(vt::custom_tint_frag_spv), vt::custom_tint_frag_spv_size};
    std::vector<std::uint32_t> words(vt::custom_tint_frag_spv_size / 4);
    std::memcpy(words.data(), vt::custom_tint_frag_spv, words.size() * 4);
    std::string error;
    wb::CustomShader shader;
    shader.id = r.sf.renderer->registerShader(desc, &error);
    REQUIRE_MESSAGE(shader.id != wb::ShaderId::Invalid, error);
    REQUIRE_MESSAGE(r.vf.renderer->registerShaderAs(shader.id, words, &error) == shader.id, error);
    shader.params[0] = 0.3f;
    shader.params[1] = 0.8f;
    shader.params[2] = 0.5f;
    shader.params[3] = 0.9f;
    wb::DrawList dl;
    {
        wb::Painter p(dl, 1, {0, 0, vt::kParitySize, vt::kParitySize});
        p.beginLayer(wb::Effects{.shader = shader}, {8, 8, 112, 112}, 1);
        p.fillRect({10, 10, 50, 40}, {200, 100, 50, 255});
        p.fillRoundedRect({60, 20, 50, 60}, 9, {40, 160, 230, 150});
        p.fillRoundedRect({20, 70, 40, 40}, 12, {250, 240, 20, 255});
        p.endLayer();
    }
    const VkExtent2D extent = extentAt(vt::kParitySize, 1);
    for (const float white : {1.f, 2.5f}) {
        const FormatPair format = halfFloats(white);
        expectFloatsWithin("a custom shader at white " + std::to_string(white), r.sdl(dl, format, extent),
                           r.vk(dl, format, Mode::RenderPass, extent), extent, kFloatTolerance);
    }
}

TEST_CASE("a backdrop over a scene image matches between renderers on a float target") {
    const vt::ParitySession session;
    if (!session.run()) return;
    Pair r(session);
    const VkExtent2D extent = extentAt(vt::kParitySize, 1);
    const wb::Rect full{0, 0, vt::kParitySize, vt::kParitySize};
    // The host's scene: its values count as sRGB-encoded whatever wrote them, here WidgetBox itself.
    wb::DrawList pattern, panel;
    {
        wb::Painter p(pattern, 1, full);
        p.fillGradient(full, {255, 40, 0, 255}, {0, 255, 90, 255}, {20, 0, 255, 255}, {255, 255, 255, 255});
        for (int x = 0; x < vt::kParitySize; x += 16) p.fillRect({static_cast<float>(x), 0, 6, full.h}, {0, 0, 0, 255});
    }
    {
        wb::Painter p(panel, 1, full);
        p.fillRect({0, 50, full.w, 12}, {128, 128, 128, 255});
        p.backdrop(wb::BackdropBlur{.radius = 6, .tint = {20, 40, 200, 90}}, {32, 32, 64, 64}, 12);
    }
    const auto frameOf = [&](const wb::DrawList& dl) { return vt::RenderFixture::frame(dl, wb::WindowId{1}, 128, 128); };
    for (const FormatPair& sceneFormat : {kRgba, halfFloats(1)}) {
        SDL_GPUTexture* sdlScene =
            r.sf.makeTarget(sceneFormat.sdl, extent, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);
        const VkImage image = r.vf.makeImage(sceneFormat.vk, extent,
                                             VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
        const VkImageView view = r.vf.viewOf(image, sceneFormat.vk);
        {
            SDL_GPUCommandBuffer* cmd = r.sf.acquire();
            r.sf.renderer->beginFrame(cmd);
            r.sf.renderer->setTarget(wb::WindowId{1}, {sdlScene, sceneFormat.sdl, extent.width, extent.height, true});
            const wb::FrameOutput fo = frameOf(pattern);
            r.sf.renderer->render({&fo, 1});
            r.sf.submitAndWait(cmd);
        }
        {
            wb::vulkan::ImageTarget t;
            t.target = r.vf.target(sceneFormat.vk, Mode::Dynamic);
            t.image = image;
            t.view = view;
            t.extent = extent;
            t.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            t.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            t.clear = true;
            const wb::FrameOutput fo = frameOf(pattern);
            r.vf.renderer->render({&fo, 1});
            wb::vulkan::Frame frame = r.vf.renderer->takeFrame();
            VkCommandBuffer cmd = r.vf.begin();
            CHECK(r.vf.renderer->prepare(frame, cmd, 0));
            CHECK(r.vf.renderer->renderToImage(frame, wb::WindowId{1}, cmd, t));
            r.vf.submitAndWait(cmd);
        }
        for (const float white : {1.f, 2.5f}) {
            const FormatPair format = halfFloats(white);
            const wb::FrameOutput fo = frameOf(panel);
            SDL_GPUTexture* st = r.sf.makeTarget(format.sdl, extent);
            SDL_GPUCommandBuffer* scmd = r.sf.acquire();
            r.sf.renderer->beginFrame(scmd);
            r.sf.renderer->setTarget(wb::WindowId{1}, {st, format.sdl, extent.width, extent.height, true, kSdlClear,
                                                       sdlScene, white});
            r.sf.renderer->render({&fo, 1});
            r.sf.submitAndWait(scmd);
            const Image a = r.sf.download(st, extent, SDL_GPUTextureFormatTexelBlockSize(format.sdl));

            const wb::vulkan::SceneImage scene{wb::WindowId{1}, view, extent};
            const wb::vulkan::TargetId target = r.vf.target(format.vk, Mode::RenderPass, white);
            const vt::HostTarget t = r.vf.makeTarget(format.vk, extent);
            r.vf.renderer->render({&fo, 1});
            wb::vulkan::Frame frame = r.vf.renderer->takeFrame();
            VkCommandBuffer cmd = r.vf.begin();
            CHECK(r.vf.renderer->prepare(frame, cmd, 0, wb::vulkan::PrepareInfo{{&scene, 1}}));
            r.vf.beginPass(cmd, t, Mode::RenderPass, kVkClear);
            CHECK(r.vf.renderer->draw(frame, wb::WindowId{1}, cmd, {target, extent, 0}));
            r.vf.endPass(cmd, Mode::RenderPass);
            r.vf.submitAndWait(cmd);
            expectFloatsWithin(std::string("a backdrop over a scene of ") + sceneFormat.name + " at white " +
                                   std::to_string(white),
                               a, r.vf.read(t), extent, kFloatTolerance);
        }
    }
}
