// Pixel parity with the SDL3 renderer (Decisions "Parity"): every scene, and a Context window at
// four dpi scales, rendered through wb::sdl3::Renderer (on an SDL_GPU "vulkan" device) and through
// wb::vulkan::Renderer on the same physical device, into cleared 1-sample targets of the same
// format; every channel of every pixel within 1.
#include <cstdint>
#include <span>
#include <string>
#include <vector>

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
};

constexpr FormatPair kRgba{VK_FORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, "R8G8B8A8_UNORM"};
constexpr FormatPair kBgra{VK_FORMAT_B8G8R8A8_UNORM, SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM, "B8G8R8A8_UNORM"};
constexpr FormatPair kSrgb{VK_FORMAT_R8G8B8A8_SRGB, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB, "R8G8B8A8_SRGB"};
constexpr VkExtent2D kSceneExtent{vt::kParitySize, vt::kParitySize};

// Renders every parity scene through both renderers on `format` (cleared to transparent black, so
// alpha is compared too) and checks each within 1.
void checkScenes(const FormatPair& format, Mode mode) {
    RenderFixture vf(vt::parityDevice());
    if (!vf.supports(mode)) {
        MESSAGE("the device has no dynamic rendering: this mode was not exercised");
        return;
    }
    SdlReference sf;
    vt::createParityTextures(*vf.renderer);
    vt::createParityTextures(*sf.renderer);
    for (const vt::ParityScene& scene : vt::parityScenes()) {
        wb::DrawList dl;
        scene.build(dl);
        const auto reference = sf.renderList(dl, format.sdl, kSceneExtent, {0, 0, 0, 0});
        const auto actual = vf.renderList(dl, format.vk, mode, {{0, 0, 0, 0}}, kSceneExtent);
        const vt::PixelDiff d = vt::maxDiff(reference, actual, kSceneExtent.width);
        CHECK_MESSAGE(d.diff <= 1, "scene \"" << scene.name << "\" on " << std::string(format.name) << ", SDL3 vs wb::vulkan: "
                                              << vt::str(d));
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
    for (const float scale : {1.0f, 1.5f, 2.0f, 3.0f}) {
        CAPTURE(scale);
        RenderFixture vf(vt::parityDevice());
        SdlReference sf;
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
        CHECK_MESSAGE(d.diff <= 1, "Context window at " << scale << "x, SDL3 vs wb::vulkan: " << vt::str(d));
        ctx.setRenderer(nullptr);
    }
}

TEST_CASE("an sRGB target matches the SDL3 renderer's sRGB target within 1") {
    WB_VK_EACH_MODE(mode)
    checkScenes(kSrgb, mode);

    // Blending happens in linear light on both: 50 % white over black is 188, not 128 (the
    // documented difference from a UNORM target).
    RenderFixture vf(vt::parityDevice());
    if (!vf.supports(mode)) return;
    SdlReference sf;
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
