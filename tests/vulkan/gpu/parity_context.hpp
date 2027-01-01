#pragma once
// The cross-renderer parity harness shared by test_vk_effect_parity.cpp,
// test_vk_skin_parity.cpp and test_vk_game_input_parity.cpp: both renderers on one
// vt::ParitySession, the target formats, a Tee that feeds one Context frame to both renderers,
// the within-tolerance comparison with its failure dump, and the isolate-layer identity check of
// a Context window. A RendererBackend virtual added later is forwarded in Tee, here, once.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <limits>
#include <span>
#include <string>
#include <vector>

#include "float_texels.hpp"
#include "parity_scenes.hpp"
#include "vk_support.hpp"
#include "widgetbox/effects.hpp"

namespace wb::vulkan::test::parity {

struct FormatPair {
    VkFormat vk;
    SDL_GPUTextureFormat sdl;
    const char* name;
    bool bgra = false;
    float white = 1.f;  // both targets' sdrWhiteScale
};

inline constexpr FormatPair kRgba{VK_FORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, "R8G8B8A8_UNORM"};
inline constexpr FormatPair kBgra{VK_FORMAT_B8G8R8A8_UNORM, SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM, "B8G8R8A8_UNORM",
                                  true};
// A linear-light target of half floats whose white is `white`.
inline constexpr FormatPair halfFloats(float white) {
    return {VK_FORMAT_R16G16B16A16_SFLOAT, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, "R16G16B16A16_FLOAT", false, white};
}
inline constexpr SDL_FColor kSdlClear{0, 0, 0, 0};
inline constexpr VkClearColorValue kVkClear{{0, 0, 0, 0}};

inline const char* modeName(Mode mode) { return mode == Mode::RenderPass ? "renderpass" : "dynamic"; }

// A square target of `size` layout units at `scale`.
inline VkExtent2D extentAt(float size, float scale) {
    const auto px = static_cast<std::uint32_t>(std::lround(size * scale));
    return {px, px};
}

inline std::string where(const FormatPair& format, Mode mode, float scale) {
    return std::string(format.name) + " " + modeName(mode) + " " + std::to_string(scale).substr(0, 4) + "x";
}

// Compares `a` and `b` (4-byte texels, `extent`) within `tolerance`: on failure a CHECK naming
// `what` and a dump of both images. With WB_PARITY_MEASURE set, prints the difference as
// "measure: <category> | <what> | <diff>".
inline void expectWithin(const char* category, const std::string& what, const std::vector<std::uint8_t>& a,
                         const std::vector<std::uint8_t>& b, VkExtent2D extent, const FormatPair& format,
                         int tolerance) {
    const PixelDiff d = maxDiff(a, b, extent.width);
    if (const char* m = std::getenv("WB_PARITY_MEASURE"); m != nullptr && *m != '\0' && *m != '0')
        MESSAGE("measure: " << std::string(category) << " | " << what << " | " << d.diff);
    if (d.diff <= tolerance) return;
    std::string tag;
    for (const char c : what) tag += (c == ' ' || c == ',' || c == '/') ? '_' : c;
    const std::string dump = dumpFailure(tag, a, b, extent, format.bgra, what + "\n" + str(d));
    CHECK_MESSAGE(d.diff <= tolerance, what << ": " << str(d) << " (tolerance " << tolerance << "); " << dump);
}

// Compares two images of half-float texels: every channel within `tolerance` (linear light), and some
// texel drawn. NaN is a difference.
inline void expectFloatsWithin(const std::string& what, const std::vector<std::uint8_t>& a,
                               const std::vector<std::uint8_t>& b, VkExtent2D extent, float tolerance) {
    constexpr auto kKind = ::wb::test::FloatTexel::Rgba16;
    const std::size_t texels = std::size_t{extent.width} * extent.height;
    REQUIRE(a.size() == texels * ::wb::test::floatTexelBytes(kKind));
    REQUIRE(b.size() == a.size());
    float worst = 0, brightest = 0;
    std::size_t at = 0, channel = 0;
    for (std::size_t i = 0; i < texels; ++i) {
        const auto x = ::wb::test::floatTexel(a, kKind, i), y = ::wb::test::floatTexel(b, kKind, i);
        for (std::size_t c = 0; c < 4; ++c) {
            float d = std::abs(x[c] - y[c]);
            if (std::isnan(d)) d = std::numeric_limits<float>::infinity();
            if (c < 3) brightest = std::max(brightest, x[c]);
            if (d <= worst) continue;
            worst = d;
            at = i;
            channel = c;
        }
    }
    if (const char* m = std::getenv("WB_PARITY_MEASURE"); m != nullptr && *m != '\0' && *m != '0')
        MESSAGE("measure: float | " << what << " | " << worst << " | brightest " << brightest);
    CHECK_MESSAGE(brightest > 0.f, what << ": nothing was drawn");
    CHECK_MESSAGE(worst <= tolerance, what << ": differs by " << worst << " at (" << at % extent.width << ", "
                                           << at / extent.width << ") channel " << channel << ": "
                                           << ::wb::test::floatTexel(a, kKind, at)[channel] << " vs "
                                           << ::wb::test::floatTexel(b, kKind, at)[channel]);
}

// How far the two renderers may be apart on a float target.
inline constexpr float kFloatTolerance = 0.004f;

// Both renderers on one ParitySession, with the parity textures created on each.
struct Pair {
    RenderFixture vf;
    SdlReference sf;
    explicit Pair(const ParitySession& session) : vf(*session.dev), sf(session.sdl) {
        createParityTextures(*vf.renderer);
        createParityTextures(*sf.renderer);
    }
    std::vector<std::uint8_t> sdl(const DrawList& dl, const FormatPair& f, VkExtent2D extent) {
        return sf.renderList(dl, f.sdl, extent, kSdlClear, f.white);
    }
    std::vector<std::uint8_t> vk(const DrawList& dl, const FormatPair& f, Mode mode, VkExtent2D extent) {
        return vf.renderList(dl, f.vk, mode, kVkClear, extent, f.white);
    }
};

// Forwards every call to both renderers, so one Context paint feeds both. It overrides every
// virtual of wb::RendererBackend (the texture calls, R17's prepareFrame and render): a virtual
// added there later must be forwarded here too, or one Context frame would reach the renderers
// differently from a real host's.
struct Tee final : RendererBackend {
    RendererBackend& a;
    RendererBackend& b;
    Tee(RendererBackend& first, RendererBackend& second) : a(first), b(second) {}
    void createTexture(TextureId id, const TextureDesc& desc, std::span<const std::byte> px) override {
        a.createTexture(id, desc, px);
        b.createTexture(id, desc, px);
    }
    void updateTexture(TextureId id, int x, int y, int w, int h, std::span<const std::byte> px) override {
        a.updateTexture(id, x, y, w, h, px);
        b.updateTexture(id, x, y, w, h, px);
    }
    void destroyTexture(TextureId id) override {
        a.destroyTexture(id);
        b.destroyTexture(id);
    }
    void prepareFrame(std::span<const FrameOutput> outputs) override {
        a.prepareFrame(outputs);
        b.prepareFrame(outputs);
    }
    void render(std::span<const FrameOutput> outputs) override {
        a.render(outputs);
        b.render(outputs);
    }
};

struct Images {
    std::vector<std::uint8_t> sdl, vk;
};

// One frame of `ctx` (prepared, then rendered once into both renderers through the Tee) into a
// fresh `extent` target of `format` on each, cleared to transparent black; both read back.
inline Images renderContext(Pair& r, Context& ctx, const Window& w, const FormatPair& format, Mode mode,
                            VkExtent2D extent) {
    Images out;
    ctx.prepareFrame();  // paints, and creates every texture, before SDL's command buffer exists
    SDL_GPUTexture* st = r.sf.makeTarget(format.sdl, extent);
    SDL_GPUCommandBuffer* scmd = r.sf.acquire();
    r.sf.renderer->beginFrame(scmd);
    r.sf.renderer->setTarget(w.id(), {st, format.sdl, extent.width, extent.height, true, kSdlClear, nullptr,
                                         format.white});
    ctx.render();  // records SDL's frame and captures wb::vulkan's
    r.sf.submitAndWait(scmd);
    out.sdl = r.sf.download(st, extent, SDL_GPUTextureFormatTexelBlockSize(format.sdl));

    Frame frame = r.vf.renderer->takeFrame();
    REQUIRE_FALSE(frame.empty());
    const TargetId target = r.vf.target(format.vk, mode, format.white);
    const HostTarget t = r.vf.makeTarget(format.vk, extent);
    VkCommandBuffer cmd = r.vf.begin();
    CHECK(r.vf.renderer->prepare(frame, cmd, 0));
    r.vf.beginPass(cmd, t, mode, kVkClear);
    CHECK(r.vf.renderer->draw(frame, w.id(), cmd, {target, extent, 0}));
    r.vf.endPass(cmd, mode);
    r.vf.submitAndWait(cmd);
    out.vk = r.vf.read(t);
    return out;
}

// Builds a Context window (240 x 160 layout units) on both renderers at scales 1, 1.5, 2 and 3
// (`build(ctx, scale)` returns the widget to isolate), renders it plain and with that widget
// isolated, and compares each renderer's layer with its plain drawing within `tolerance` and the
// two renderers' layers within 1 (WB_PARITY_MEASURE prints them as `category`). `checkPlain(plain,
// extent, scale)`, when given, checks the plain frame first. Shared by test_vk_effect_parity.cpp
// and test_vk_game_input_parity.cpp.
template <class Build>
void checkWindowIdentity(const FormatPair& format, Mode mode, const char* name, const char* category,
                         int tolerance, Build build,
                         const std::function<void(const Images&, VkExtent2D, float)>& checkPlain = {}) {
    const ParitySession session;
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
        expectWithin(category, "SDL3 layer vs plain, " + at, plain.sdl, layered.sdl, extent, format, tolerance);
        expectWithin(category, "wb::vulkan layer vs plain, " + at, plain.vk, layered.vk, extent, format, tolerance);
        expectWithin("identity-cross", "layers, SDL3 vs wb::vulkan, " + at, layered.sdl, layered.vk, extent, format,
                     1);
        ctx.setRenderer(nullptr);
    }
}

}  // namespace wb::vulkan::test::parity

// Runs the rest of the test case once per host pass mode and target format, each in its own
// SUBCASE, with `format` and `mode` set.
#define WB_EACH_FORMAT_AND_MODE(format, mode)                                       \
    WB_VK_EACH_MODE(mode)                                                           \
    ::wb::vulkan::test::parity::FormatPair format = ::wb::vulkan::test::parity::kRgba; \
    SUBCASE("R8G8B8A8_UNORM") { format = ::wb::vulkan::test::parity::kRgba; }      \
    SUBCASE("B8G8R8A8_UNORM") { format = ::wb::vulkan::test::parity::kBgra; }
