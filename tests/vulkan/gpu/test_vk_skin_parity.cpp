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
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "parity_context.hpp"
#include "parity_scenes.hpp"
#include "skin_screen.hpp"
#include "vk_support.hpp"
#if defined(WB_VK_HAS_TEXT) && WB_VK_HAS_TEXT
#include "widgetbox/text.hpp"
#endif

namespace vt = wb::vulkan::test;
using vt::Mode;
using vt::RenderFixture;
using vt::SdlReference;
using namespace vt::parity;

namespace {

using Image = std::vector<std::uint8_t>;

// Skins are content: the renderers agree within 1 (spec section 6).
constexpr int kSkinTolerance = 1;

// The reference skin screen (tests/alloc/skin_screen.hpp, plan "Performance budget") as a Context
// window: its textures created in `ctx` (one opaque colour per role), the looping flipbooks
// sampled nearest, everything else linear. Installs wb::text on `ctx` when WB_VK_HAS_TEXT. The
// window is screen->win (800 x 1400 layout units at dpi scale 1.5).
std::unique_ptr<wb::test::SkinScreen> buildSkinScreen(wb::Context& ctx) {
#if defined(WB_VK_HAS_TEXT) && WB_VK_HAS_TEXT
    wb::text::install(ctx);
#endif
    const wb::test::SkinIds ids = wb::test::createSkinTextures(ctx);
    return std::make_unique<wb::test::SkinScreen>(ctx, ids, wb::TextureFilter::Nearest);
}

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
    vt::createSkinParityTextures(*r.vf.renderer);  // Pair created the 3a parity textures
    vt::createSkinParityTextures(*r.sf.renderer);
    int checked = 0;
    for (const float scale : {1.f, 1.5f, 2.f, 3.f}) {
        const VkExtent2D extent = extentAt(vt::kParitySize, scale);
        for (const vt::ParityScene& scene : vt::skinParityScenes()) {
            CAPTURE(scene.name);
            wb::DrawList dl;
            scene.build(dl, scale);
            const Image a = r.sdl(dl, format, extent);
            const Image b = r.vk(dl, format, mode, extent);
            // The scene drew skins (both renderers could agree on drawing nothing), and no atlas
            // neighbour showed through.
            CHECK(vt::nonZeroTexels(b) > static_cast<std::size_t>(500 * scale * scale));
            CHECK(redTexels(a) == 0);
            CHECK(redTexels(b) == 0);
            expectWithin("skin", std::string(scene.name) + ", SDL3 vs wb::vulkan, " + where(format, mode, scale), a,
                         b, extent, format, kSkinTolerance);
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
    const std::unique_ptr<wb::test::SkinScreen> screen = buildSkinScreen(ctx);
    const wb::Window& w = *screen->win;
    const VkExtent2D extent{static_cast<std::uint32_t>(std::lround(800 * 1.5)),
                            static_cast<std::uint32_t>(std::lround(1400 * 1.5))};
    std::optional<Image> first;
    for (const double t : {0.0, 1.25}) {
        CAPTURE(t);
        // 60 frames a second up to t, the hover toggle before each (as the allocation cases drive
        // it), the last step landing exactly on t: at 1.25 the fading buttons are 5 frames into
        // the cross-fade of the toggle at frame 70.
        const int frames = static_cast<int>(std::lround(t * 60));
        while (screen->frame < frames) {
            screen->toggle();
            ctx.update(screen->frame == frames ? t - ctx.time() : 1.0 / 60);
        }
        REQUIRE(ctx.time() == t);
        if (t > 0) CHECK(screen->fading.front()->style().skinMix < 1.f);  // a cross-fade in flight
        const Images img = renderContext(r, ctx, w, format, mode, extent);
        expectWithin("skin-screen", "the skin screen at " + std::to_string(t).substr(0, 4) + " s, SDL3 vs wb::vulkan, " +
                         where(format, mode, 1.5f),
                     img.sdl, img.vk, extent, format, kSkinTolerance);
        if (first) CHECK(vt::maxDiff(*first, img.vk, extent.width).diff > 0);  // it animated
        first = img.vk;
    }
    ctx.setRenderer(nullptr);
}
