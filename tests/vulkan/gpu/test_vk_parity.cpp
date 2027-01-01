// Pixel parity with the SDL3 renderer (Decisions "Parity"): every scene, and a Context window at
// four dpi scales, rendered through wb::sdl3::Renderer (on an SDL_GPU "vulkan" device) and through
// wb::vulkan::Renderer on the same physical device, into cleared 1-sample targets of the same
// format; every channel of every pixel within 1. The device is vt::ParitySession's: not the
// NVIDIA proprietary driver, whose images corrupt with two devices in one process (skipped with a
// message when it is the only driver, unless WB_PARITY_ALLOW_NVIDIA=1).
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "parity_context.hpp"
#include "parity_scenes.hpp"
#include "vk_support.hpp"

namespace vt = wb::vulkan::test;
using vt::Mode;
using vt::Px;
using vt::RenderFixture;
using vt::SdlReference;

namespace {

struct FormatPair {
    VkFormat vk;
    SDL_GPUTextureFormat sdl;
    const char* name;
    bool bgra = false;
};

constexpr FormatPair kRgba{VK_FORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, "R8G8B8A8_UNORM"};
constexpr FormatPair kBgra{VK_FORMAT_B8G8R8A8_UNORM, SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM, "B8G8R8A8_UNORM", true};
constexpr FormatPair kSrgb{VK_FORMAT_R8G8B8A8_SRGB, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB, "R8G8B8A8_SRGB"};
constexpr VkExtent2D kSceneExtent{vt::kParitySize, vt::kParitySize};

// What a failure dump records beside the images: both devices, how much the wb::vulkan renderer
// recorded for this render (counters before and after it) and the non-clear texels of each image.
std::string failureInfo(const vt::ParitySession& session, const RenderFixture& vf, const wb::vulkan::Renderer::Stats& before,
                        const wb::vulkan::Renderer::Stats& after, const std::string& input,
                        const std::vector<std::uint8_t>& reference, const std::vector<std::uint8_t>& actual,
                        const vt::PixelDiff& d) {
    std::string info = "a = SDL3 on \"" + session.name + "\", b = wb::vulkan on \"" +
                       std::string(vf.dev.deviceName()) + "\"\n" + vt::str(d) + "\ninput: " + input + "\nnon-zero texels a " + std::to_string(vt::nonZeroTexels(reference)) +
                       ", b " + std::to_string(vt::nonZeroTexels(actual)) + "\nwb::vulkan stats before:\n" +
                       vt::str(before) + "wb::vulkan stats after:\n" + vt::str(after);
    return info;
}

const char* modeName(Mode mode) { return mode == Mode::RenderPass ? "renderpass" : "dynamic"; }

// Renders every parity scene through both renderers on `format` (cleared to transparent black, so
// alpha is compared too) and checks each within 1.
void checkScenes(const FormatPair& format, Mode mode) {
    const vt::ParitySession session;
    if (!session.run()) return;
    RenderFixture vf(*session.dev);
    if (!vf.supports(mode)) {
        MESSAGE("the device has no dynamic rendering: this mode was not exercised");
        return;
    }
    SdlReference sf(session.sdl);
    vt::createParityTextures(*vf.renderer);
    vt::createParityTextures(*sf.renderer);
    for (const vt::ParityScene& scene : vt::parityScenes()) {
        wb::DrawList dl;
        scene.build(dl);
        const auto reference = sf.renderList(dl, format.sdl, kSceneExtent, {0, 0, 0, 0});
        const wb::vulkan::Renderer::Stats before = vf.renderer->stats();
        const auto actual = vf.renderList(dl, format.vk, mode, {{0, 0, 0, 0}}, kSceneExtent);
        const vt::PixelDiff d = vt::maxDiff(reference, actual, kSceneExtent.width);
        if (d.diff <= 1) continue;
        const std::string dump =
            vt::dumpFailure(std::string(scene.name) + "_" + format.name + "_" + modeName(mode), reference, actual,
                            kSceneExtent, format.bgra,
                            failureInfo(session, vf, before, vf.renderer->stats(), std::to_string(dl.commands.size()) + " draw commands", reference, actual, d));
        CHECK_MESSAGE(d.diff <= 1, "scene \"" << scene.name << "\" on " << std::string(format.name)
                                              << ", SDL3 vs wb::vulkan: " << vt::str(d) << "; " << dump);
    }
}

// Forwards every call to both renderers, so one Context paint feeds both.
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
    void render(std::span<const wb::FrameOutput> outputs) override {
        a.render(outputs);
        b.render(outputs);
    }
};

}  // namespace

TEST_CASE("every parity scene matches the SDL3 renderer within 1 per channel") {
    WB_VK_EACH_MODE(mode)
    SUBCASE("R8G8B8A8_UNORM") { checkScenes(kRgba, mode); }
    SUBCASE("B8G8R8A8_UNORM") { checkScenes(kBgra, mode); }
}

TEST_CASE("a Context window matches the SDL3 renderer at 1x, 1.5x, 2x and 3x") {
    const vt::ParitySession session;
    if (!session.run()) return;
    for (const float scale : {1.0f, 1.5f, 2.0f, 3.0f}) {
        CAPTURE(scale);
        RenderFixture vf(*session.dev);
        SdlReference sf(session.sdl);
        Tee tee(*sf.renderer, *vf.renderer);
        wb::Context ctx;
        ctx.setRenderer(&tee);
        vt::buildParityWindow(ctx, scale);
        const wb::Window& w = *ctx.windows().back();
        ctx.update(0);
        // Paint (and create every texture) before SDL's command buffer exists.
        ctx.prepareFrame();

        // Crisp: drawn at the window's pixel size, 240 s x 160 s, never resampled.
        const VkExtent2D extent{static_cast<std::uint32_t>(240 * scale), static_cast<std::uint32_t>(160 * scale)};
        const auto sdlFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        SDL_GPUTexture* st = sf.makeTarget(sdlFormat, extent);
        SDL_GPUCommandBuffer* scmd = sf.acquire();
        sf.renderer->beginFrame(scmd);
        sf.renderer->setTarget(w.id(), {st, sdlFormat, extent.width, extent.height, true, {0, 0, 0, 1}});
        ctx.render();  // records SDL's frame and captures wb::vulkan's
        sf.submitAndWait(scmd);
        const auto reference = sf.download(st, extent);

        // Crisp: the frame is painted at the target's pixel size. The window clears its background,
        // so every texel of the target is painted; one painted at 1x would leave everything beyond
        // 240 x 160 at the target's clear colour (opaque black).
        if (scale > 1.0f) {
            const Px clearColor{0, 0, 0, 255};
            std::size_t beyond = 0, cleared = 0;
            for (std::uint32_t y = 0; y < extent.height; ++y)
                for (std::uint32_t x = 0; x < extent.width; ++x) {
                    if (x < 240 && y < 160) continue;
                    const std::size_t i = (std::size_t{y} * extent.width + x) * 4;
                    ++beyond;
                    cleared += Px{reference[i], reference[i + 1], reference[i + 2], reference[i + 3]} == clearColor;
                }
            CHECK_MESSAGE(cleared == 0, cleared << " of " << beyond << " texels beyond 240 x 160 were never painted at "
                                                << scale << "x");
        }

        const wb::vulkan::Renderer::Stats before = vf.renderer->stats();
        wb::vulkan::Frame frame = vf.renderer->takeFrame();
        REQUIRE_FALSE(frame.empty());
        const wb::vulkan::TargetId target = vf.target(VK_FORMAT_R8G8B8A8_UNORM, Mode::RenderPass);
        const vt::HostTarget t = vf.makeTarget(VK_FORMAT_R8G8B8A8_UNORM, extent);
        VkCommandBuffer cmd = vf.begin();
        CHECK(vf.renderer->prepare(frame, cmd, 0));
        vf.beginPass(cmd, t, Mode::RenderPass);
        CHECK(vf.renderer->draw(frame, w.id(), cmd, {target, extent, 0}));
        vf.endPass(cmd, Mode::RenderPass);
        vf.submitAndWait(cmd);
        const auto actual = vf.read(t);

        const vt::PixelDiff d = vt::maxDiff(reference, actual, extent.width);
        if (d.diff > 1) {
            const std::string dump = vt::dumpFailure(
                "context_" + std::to_string(static_cast<int>(scale * 10)), reference, actual, extent, false,
                failureInfo(session, vf, before, vf.renderer->stats(), "the parity window", reference, actual, d));
            CHECK_MESSAGE(d.diff <= 1, "Context window at " << scale << "x, SDL3 vs wb::vulkan: " << vt::str(d) << "; "
                                                            << dump);
        }
        ctx.setRenderer(nullptr);
    }
}

TEST_CASE("a float target matches the SDL3 renderer's float target") {
    // Every parity scene (fills, gradients, images, distance-field text, shadows) in linear light.
    WB_VK_EACH_MODE(mode)
    const vt::ParitySession session;
    if (!session.run()) return;
    vt::parity::Pair r(session);
    if (!r.vf.supports(mode)) {
        MESSAGE("the device has no dynamic rendering: this mode was not exercised");
        return;
    }
    for (const float white : {1.f, 2.5f}) {
        const vt::parity::FormatPair format = vt::parity::halfFloats(white);
        for (const vt::ParityScene& scene : vt::parityScenes()) {
            wb::DrawList dl;
            scene.build(dl);
            vt::parity::expectFloatsWithin(std::string(scene.name) + " at white " + std::to_string(white),
                                           r.sdl(dl, format, kSceneExtent), r.vk(dl, format, mode, kSceneExtent),
                                           kSceneExtent, vt::parity::kFloatTolerance);
        }
    }
}

TEST_CASE("a Context window's text matches the SDL3 renderer on a float target") {
#if !(defined(WB_VK_HAS_TEXT) && WB_VK_HAS_TEXT)
    vt::skipCase("wb::text is not built (WIDGETBOX_TEXT off): no real-font text to compare");
    return;
#else
    const vt::ParitySession session;
    if (!session.run()) return;
    for (const float white : {1.f, 2.5f}) {
        vt::parity::Pair r(session);
        vt::parity::Tee tee(*r.sf.renderer, *r.vf.renderer);
        wb::Context ctx;
        ctx.setRenderer(&tee);
        vt::buildParityTextWindow(ctx, 1);
        ctx.update(0);
        const VkExtent2D extent{240, 160};
        const vt::parity::Images img = vt::parity::renderContext(r, ctx, *ctx.windows().back(),
                                                                 vt::parity::halfFloats(white), Mode::RenderPass, extent);
        vt::parity::expectFloatsWithin("the text window at white " + std::to_string(white), img.sdl, img.vk, extent,
                                       vt::parity::kFloatTolerance);
        ctx.setRenderer(nullptr);
    }
#endif
}

TEST_CASE("an sRGB target matches the SDL3 renderer's sRGB target within 1") {
    WB_VK_EACH_MODE(mode)
    checkScenes(kSrgb, mode);

    // Blending happens in linear light on both: 50 % white over black is 188, not 128 (the
    // documented difference from a UNORM target).
    const vt::ParitySession session;
    if (!session.run()) return;
    RenderFixture vf(*session.dev);
    if (!vf.supports(mode)) return;
    SdlReference sf(session.sdl);
    vt::createParityTextures(*vf.renderer);
    vt::createParityTextures(*sf.renderer);
    wb::DrawList dl;
    wb::Painter p(dl, 1, {0, 0, 64, 64});
    p.fillRect({0, 0, 64, 64}, {255, 255, 255, 128});
    const auto reference = sf.renderList(dl, kSrgb.sdl, {64, 64}, {0, 0, 0, 1});
    const auto actual = vf.renderList(dl, kSrgb.vk, mode, {{0, 0, 0, 1}}, {64, 64});
    const Px want{188, 188, 188, 255};
    CHECK_MESSAGE(vf.px(reference, 32, 32) == want, "SDL3: " << vt::str(vf.px(reference, 32, 32)));
    CHECK_MESSAGE(vf.px(actual, 32, 32) == want, "wb::vulkan: " << vt::str(vf.px(actual, 32, 32)));
}
