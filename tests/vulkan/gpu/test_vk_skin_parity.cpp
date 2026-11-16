// Skin parity (3d, Decisions "Crispness and parity"; spec section 6: skins are content):
// wb::sdl3::Renderer (on an SDL_GPU "vulkan" device) and wb::vulkan::Renderer on the same physical
// device (3b's vt::ParitySession, so the NVIDIA two-device skip applies), both host pass modes and
// both 8-bit target formats, every target cleared to transparent black so alpha is compared too.
// - Every skin parity scene (parity_scenes.hpp: nine-slices at densities 1, 1.5, 2 and 3, marks,
//   revealed fills, a nearest skin, tints and a cross-fade at 0.5) at scales 1, 1.5, 2 and 3.
// - The reference skin screen, a Context window, at Context time 0 and 1.25 (driven through
//   Context::update at 60 frames a second, its hover toggle every 10 frames).
// Both within 1 per channel per pixel. A failed comparison dumps both images (vt::dumpFailure);
// with WB_PARITY_MEASURE=1 every comparison's maximum difference is printed.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "parity_scenes.hpp"
#include "vk_support.hpp"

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

// Skins are content: the renderers agree within 1 (spec section 6).
constexpr int kSkinTolerance = 1;

const char* modeName(Mode mode) { return mode == Mode::RenderPass ? "renderpass" : "dynamic"; }

std::string where(const FormatPair& format, Mode mode, float scale) {
    return std::string(format.name) + " " + modeName(mode) + " " + std::to_string(scale).substr(0, 4) + "x";
}

// Compares `a` and `b` (4-byte texels, `extent`) within kSkinTolerance: on failure a CHECK naming
// `what` and a dump of both images. With WB_PARITY_MEASURE set, prints the difference.
void expectWithin(const std::string& what, const Image& a, const Image& b, VkExtent2D extent,
                  const FormatPair& format) {
    const vt::PixelDiff d = vt::maxDiff(a, b, extent.width);
    if (const char* m = std::getenv("WB_PARITY_MEASURE"); m != nullptr && *m != '\0' && *m != '0')
        MESSAGE("measure: skin | " << what << " | " << d.diff);
    if (d.diff <= kSkinTolerance) return;
    std::string tag;
    for (const char c : what) tag += (c == ' ' || c == ',' || c == '/') ? '_' : c;
    const std::string dump = vt::dumpFailure(tag, a, b, extent, format.bgra, what + "\n" + vt::str(d));
    CHECK_MESSAGE(d.diff <= kSkinTolerance, what << ": " << vt::str(d) << " (tolerance " << kSkinTolerance << "); "
                                                 << dump);
}

// Both renderers on one ParitySession.
struct Pair {
    RenderFixture vf;
    SdlReference sf;
    explicit Pair(const vt::ParitySession& session) : vf(*session.dev), sf(session.sdl) {}
};

// Forwards every call to both renderers, so one Context paint feeds both (as
// test_vk_effect_parity.cpp's Tee). It overrides every virtual of wb::RendererBackend: a virtual
// added there later must be forwarded here too.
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
    ctx.prepareFrame();
    SDL_GPUTexture* st = r.sf.makeTarget(format.sdl, extent);
    SDL_GPUCommandBuffer* scmd = r.sf.acquire();
    r.sf.renderer->beginFrame(scmd);
    r.sf.renderer->setTarget(w.id(), {st, format.sdl, extent.width, extent.height, true, kSdlClear});
    ctx.render();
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
#define WB_EACH_FORMAT_AND_MODE(format, mode)     \
    WB_VK_EACH_MODE(mode)                         \
    FormatPair format = kRgba;                    \
    SUBCASE("R8G8B8A8_UNORM") { format = kRgba; } \
    SUBCASE("B8G8R8A8_UNORM") { format = kBgra; }

// Texels of a 4-byte image that are opaque red (an atlas neighbour) in either byte order.
std::size_t redTexels(const Image& img) {
    std::size_t n = 0;
    for (std::size_t i = 0; i + 3 < img.size(); i += 4) {
        const bool red = img[i + 1] == 0 && img[i + 3] == 255 && ((img[i] == 255 && img[i + 2] == 0) ||
                                                                  (img[i] == 0 && img[i + 2] == 255));
        n += red;
    }
    return n;
}

}  // namespace

TEST_CASE("every skin parity scene matches between renderers within 1") {
    WB_EACH_FORMAT_AND_MODE(format, mode)
    const vt::ParitySession session;
    if (!session.run()) return;
    Pair r(session);
    if (!r.vf.supports(mode)) {
        MESSAGE("the device has no dynamic rendering: this mode was not exercised");
        return;
    }
    for (wb::RendererBackend* b : {static_cast<wb::RendererBackend*>(r.vf.renderer.get()),
                                   static_cast<wb::RendererBackend*>(r.sf.renderer.get())}) {
        vt::createParityTextures(*b);
        vt::createSkinParityTextures(*b);
    }
    int checked = 0;
    for (const float scale : {1.f, 1.5f, 2.f, 3.f}) {
        const auto px = static_cast<std::uint32_t>(std::lround(vt::kParitySize * scale));
        const VkExtent2D extent{px, px};
        for (const vt::ParityScene& scene : vt::skinParityScenes()) {
            CAPTURE(scene.name);
            wb::DrawList dl;
            scene.build(dl, scale);
            const Image a = r.sf.renderList(dl, format.sdl, extent, kSdlClear);
            const Image b = r.vf.renderList(dl, format.vk, mode, kVkClear, extent);
            // The scene drew skins (both renderers could agree on drawing nothing), and no atlas
            // neighbour showed through.
            CHECK(vt::nonZeroTexels(b) > static_cast<std::size_t>(500 * scale * scale));
            CHECK(redTexels(a) == 0);
            CHECK(redTexels(b) == 0);
            expectWithin(std::string(scene.name) + ", SDL3 vs wb::vulkan, " + where(format, mode, scale), a, b,
                         extent, format);
            ++checked;
        }
    }
    CHECK(checked == 36);
}

TEST_CASE("the reference skin screen matches between renderers at time 0 and time 1.25") {
    WB_EACH_FORMAT_AND_MODE(format, mode)
    const vt::ParitySession session;
    if (!session.run()) return;
    Pair r(session);
    if (!r.vf.supports(mode)) {
        MESSAGE("the device has no dynamic rendering: this mode was not exercised");
        return;
    }
    Tee tee(*r.sf.renderer, *r.vf.renderer);
    wb::Context ctx;
    ctx.setRenderer(&tee);
    const std::unique_ptr<wb::test::SkinScreen> screen = vt::buildSkinScreen(ctx);
    const wb::Window& w = *screen->win;
    const VkExtent2D extent{static_cast<std::uint32_t>(std::lround(800 * 1.5)),
                            static_cast<std::uint32_t>(std::lround(1400 * 1.5))};
    std::optional<Image> first;
    for (const double t : {0.0, 1.25}) {
        CAPTURE(t);
        // 60 frames a second up to t, the hover toggle before each (as the allocation cases drive
        // it): at 1.25 the fading buttons are 5 frames into the cross-fade of the toggle at frame 70.
        while (ctx.time() < t) {
            screen->toggle();
            const double step = std::min(1.0 / 60, t - ctx.time());
            ctx.update(screen->frame == 75 ? t - ctx.time() : step);
        }
        REQUIRE(ctx.time() == t);
        if (t > 0) CHECK(screen->fading.front()->style().skinMix < 1.f);  // a cross-fade in flight
        const Images img = renderContext(r, ctx, w, format, mode, extent);
        expectWithin("the skin screen at " + std::to_string(t).substr(0, 4) + " s, SDL3 vs wb::vulkan, " +
                         where(format, mode, 1.5f),
                     img.sdl, img.vk, extent, format);
        if (first) CHECK(vt::maxDiff(*first, img.vk, extent.width).diff > 0);  // it animated
        first = img.vk;
    }
    ctx.setRenderer(nullptr);
}
