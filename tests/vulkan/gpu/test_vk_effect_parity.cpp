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
// A failed comparison dumps both images (vt::dumpFailure). With WB_PARITY_MEASURE=1 every
// comparison's maximum difference is printed ("measure: <category> | <case> | <diff>"), which is
// how docs/guides/effects.md's numbers were measured.
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "parity_scenes.hpp"
#include "vk_support.hpp"
#include "widgetbox/effects.hpp"

namespace vt = wb::vulkan::test;
using vt::Mode;
using vt::RenderFixture;
using vt::SdlReference;

namespace {

using Image = std::vector<std::uint8_t>;

struct FormatPair {
    VkFormat vk;
    SDL_GPUTextureFormat sdl;
    const char* name;
    bool bgra = false;
};

constexpr FormatPair kRgba{VK_FORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, "R8G8B8A8_UNORM"};
constexpr FormatPair kBgra{VK_FORMAT_B8G8R8A8_UNORM, SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM, "B8G8R8A8_UNORM", true};
constexpr SDL_FColor kSdlClear{0, 0, 0, 0};
constexpr VkClearColorValue kVkClear{{0, 0, 0, 0}};

// The tolerances (Decisions "Crispness and parity", R22).
constexpr int kIdentity = 1;            // a layer vs the plain drawing; layers across renderers
constexpr int kIdentityOverlapping = 2; // a layer vs the plain drawing where translucent draws overlap
constexpr int kColour = 2;              // colour effects and deforms across renderers
constexpr int kSpread = 4;              // blurred spreads and backdrops across renderers

const char* modeName(Mode mode) { return mode == Mode::RenderPass ? "renderpass" : "dynamic"; }

VkExtent2D extentAt(float size, float scale) {
    const auto px = static_cast<std::uint32_t>(std::lround(size * scale));
    return {px, px};
}

// Compares `a` and `b` (4-byte texels, `extent`) within `tolerance`: on failure a CHECK naming
// `what` and a dump of both images. With WB_PARITY_MEASURE set, prints the difference.
void expectWithin(const char* category, const std::string& what, const Image& a, const Image& b, VkExtent2D extent,
                  const FormatPair& format, int tolerance) {
    const vt::PixelDiff d = vt::maxDiff(a, b, extent.width);
    if (const char* m = std::getenv("WB_PARITY_MEASURE"); m != nullptr && *m != '\0' && *m != '0')
        MESSAGE("measure: " << std::string(category) << " | " << what << " | " << d.diff);
    if (d.diff <= tolerance) return;
    std::string tag;
    for (const char c : what) tag += (c == ' ' || c == ',' || c == '/') ? '_' : c;
    const std::string dump = vt::dumpFailure(tag, a, b, extent, format.bgra, what + "\n" + vt::str(d));
    CHECK_MESSAGE(d.diff <= tolerance, what << ": " << vt::str(d) << " (tolerance " << tolerance << "); " << dump);
}

// Both renderers on one ParitySession, with the parity textures created on each.
struct Pair {
    RenderFixture vf;
    SdlReference sf;
    explicit Pair(const vt::ParitySession& session) : vf(*session.dev), sf(session.sdl) {
        vt::createParityTextures(*vf.renderer);
        vt::createParityTextures(*sf.renderer);
    }
    Image sdl(const wb::DrawList& dl, const FormatPair& f, VkExtent2D extent) {
        return sf.renderList(dl, f.sdl, extent, kSdlClear);
    }
    Image vk(const wb::DrawList& dl, const FormatPair& f, Mode mode, VkExtent2D extent) {
        return vf.renderList(dl, f.vk, mode, kVkClear, extent);
    }
};

// Forwards every call to both renderers, so one Context paint feeds both. It overrides every
// virtual of wb::RendererBackend (the texture calls, R17's prepareFrame and render): a virtual
// added there later must be forwarded here too, or one Context frame would reach the renderers
// differently from a real host's.
struct Tee final : wb::RendererBackend {
    wb::RendererBackend& a;
    wb::RendererBackend& b;
    Tee(wb::RendererBackend& first, wb::RendererBackend& second) : a(first), b(second) {}
    void createTexture(wb::TextureId id, const wb::TextureDesc& desc, std::span<const std::byte> px) override {
        a.createTexture(id, desc, px);
        b.createTexture(id, desc, px);
    }
    void updateTexture(wb::TextureId id, int x, int y, int w, int h, std::span<const std::byte> px) override {
        a.updateTexture(id, x, y, w, h, px);
        b.updateTexture(id, x, y, w, h, px);
    }
    void destroyTexture(wb::TextureId id) override {
        a.destroyTexture(id);
        b.destroyTexture(id);
    }
    void prepareFrame(std::span<const wb::FrameOutput> outputs) override {
        a.prepareFrame(outputs);
        b.prepareFrame(outputs);
    }
    void render(std::span<const wb::FrameOutput> outputs) override {
        a.render(outputs);
        b.render(outputs);
    }
};

struct Images {
    Image sdl, vk;
};

// One frame of `ctx` (prepared, then rendered once into both renderers through the Tee) into a
// fresh `extent` target of `format` on each, cleared to transparent black; both read back.
Images renderContext(Pair& r, wb::Context& ctx, const wb::Window& w, const FormatPair& format, Mode mode,
                     VkExtent2D extent) {
    Images out;
    ctx.prepareFrame();  // paints, and creates every texture, before SDL's command buffer exists
    SDL_GPUTexture* st = r.sf.makeTarget(format.sdl, extent);
    SDL_GPUCommandBuffer* scmd = r.sf.acquire();
    r.sf.renderer->beginFrame(scmd);
    r.sf.renderer->setTarget(w.id(), {st, format.sdl, extent.width, extent.height, true, kSdlClear});
    ctx.render();  // records SDL's frame and captures wb::vulkan's
    r.sf.submitAndWait(scmd);
    out.sdl = r.sf.download(st, extent);

    wb::vulkan::Frame frame = r.vf.renderer->takeFrame();
    REQUIRE_FALSE(frame.empty());
    const wb::vulkan::TargetId target = r.vf.target(format.vk, mode);
    const vt::HostTarget t = r.vf.makeTarget(format.vk, extent);
    VkCommandBuffer cmd = r.vf.begin();
    CHECK(r.vf.renderer->prepare(frame, cmd, 0));
    r.vf.beginPass(cmd, t, mode, kVkClear);
    CHECK(r.vf.renderer->draw(frame, w.id(), cmd, {target, extent, 0}));
    r.vf.endPass(cmd, mode);
    r.vf.submitAndWait(cmd);
    out.vk = r.vf.read(t);
    return out;
}

// Runs the rest of the test case once per host pass mode and target format, each in its own
// SUBCASE, with `format` and `mode` set.
#define WB_EACH_FORMAT_AND_MODE(format, mode)            \
    WB_VK_EACH_MODE(mode)                                \
    FormatPair format = kRgba;                           \
    SUBCASE("R8G8B8A8_UNORM") { format = kRgba; }        \
    SUBCASE("B8G8R8A8_UNORM") { format = kBgra; }

std::string where(const FormatPair& format, Mode mode, float scale) {
    return std::string(format.name) + " " + modeName(mode) + " " + std::to_string(scale).substr(0, 4) + "x";
}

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

namespace {

// Builds a Context window on both renderers at each scale (`build` returns the widget to isolate),
// renders it plain and with that widget isolated, and compares each renderer's layer with its
// plain drawing within `tolerance` and the two renderers' layers within 1. `checkPlain(plain,
// extent, scale)`, when given, checks the plain frame first.
template <class Build>
void checkWindowIdentity(const FormatPair& format, Mode mode, const char* name, int tolerance, Build build,
                         const std::function<void(const Images&, VkExtent2D, float)>& checkPlain = {}) {
    const vt::ParitySession session;
    if (!session.run()) return;
    for (const float scale : {1.f, 1.5f, 2.f, 3.f}) {
        CAPTURE(scale);
        Pair r(session);
        if (!r.vf.supports(mode)) {
            MESSAGE("the device has no dynamic rendering: this mode was not exercised");
            return;
        }
        Tee tee(*r.sf.renderer, *r.vf.renderer);
        wb::Context ctx;
        ctx.setRenderer(&tee);
        wb::Widget& isolated = build(ctx, scale);
        const wb::Window& w = *ctx.windows().back();
        const VkExtent2D extent{static_cast<std::uint32_t>(240 * scale), static_cast<std::uint32_t>(160 * scale)};
        ctx.update(0);
        const Images plain = renderContext(r, ctx, w, format, mode, extent);
        if (checkPlain) checkPlain(plain, extent, scale);
        isolated.setEffects(wb::Effects{.isolate = true});
        ctx.update(0);
        const wb::vulkan::Renderer::Stats before = r.vf.renderer->stats();
        const Images layered = renderContext(r, ctx, w, format, mode, extent);
        CHECK(r.vf.renderer->stats().layerPasses == before.layerPasses + 1);  // it went through a layer
        const std::string at = std::string(name) + " " + where(format, mode, scale);
        const char* category = tolerance == kIdentity ? "identity-text" : "identity-window";
        expectWithin(category, "SDL3 layer vs plain, " + at, plain.sdl, layered.sdl, extent, format, tolerance);
        expectWithin(category, "wb::vulkan layer vs plain, " + at, plain.vk, layered.vk, extent, format, tolerance);
        expectWithin("identity-cross", "layers, SDL3 vs wb::vulkan, " + at, layered.sdl, layered.vk, extent, format,
                     kIdentity);
        ctx.setRenderer(nullptr);
    }
}

}  // namespace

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
        format, mode, "the text window", kIdentity,
        [](wb::Context& ctx, float scale) -> wb::Widget& { return vt::buildParityTextWindow(ctx, scale); },
        glyphsDrawn);
#endif
}

TEST_CASE("the parity window wrapped in an isolate layer matches its plain drawing on both renderers") {
    // Overlapping translucency (R22, within 2): the checkbox's and the slider thumb's fills and
    // border strokes overlap along their anti-aliased edges. Measured 1 on RADV and 2 on the
    // NVIDIA proprietary driver. Its text is held to 1 by the case above.
    WB_EACH_FORMAT_AND_MODE(format, mode)
    checkWindowIdentity(format, mode, "the parity window", kIdentityOverlapping,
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
