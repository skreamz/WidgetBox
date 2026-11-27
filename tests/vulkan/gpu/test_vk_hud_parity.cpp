// The HUD widgets across the renderers (Layer 3f, Decisions "GPU, parity and crispness"): the HUD
// window (parity_scenes.hpp, buildParityHudWindow: a minimap over a checkerboard map with
// markers, a compass, world anchors with an edge indicator and live transients) on
// wb::sdl3::Renderer (on an SDL_GPU "vulkan" device) and wb::vulkan::Renderer on the same
// physical device (3b's vt::ParitySession), both host pass modes and both 8-bit target formats,
// every target cleared to transparent black, at 1x, 1.5x, 2x and 3x: every channel of every pixel
// within 1. And the crispness case on wb::vulkan: a Rect minimap at heading 0 and scale 2 samples
// its map 1:1, matching Painter::image of the same region clipped to the same rect.
// A failed comparison dumps both images; WB_PARITY_MEASURE=1 prints every difference.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

#include "parity_context.hpp"
#include "parity_scenes.hpp"
#include "vk_support.hpp"

namespace vt = wb::vulkan::test;
using vt::Mode;
using namespace vt::parity;

namespace {

constexpr int kParity = 1;  // the renderers against each other

// Texels that differ from the first one (the window's background) by more than 8.
std::size_t inked(const std::vector<std::uint8_t>& img) {
    std::size_t n = 0;
    for (std::size_t i = 0; i + 3 < img.size(); i += 4) {
        int d = 0;
        for (std::size_t k = 0; k < 4; ++k) d = std::max(d, std::abs(int(img[i + k]) - int(img[k])));
        n += d > 8;
    }
    return n;
}

}  // namespace

TEST_CASE("the HUD window matches across renderers at 1, 1.5, 2 and 3") {
    WB_EACH_FORMAT_AND_MODE(format, mode)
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
        const wb::test::HudWindow h = vt::buildParityHudWindow(ctx, scale);
        REQUIRE(h.anchors->atEdge(*h.edge));
        REQUIRE(h.transients->liveCount() == 4);
        const VkExtent2D extent{static_cast<std::uint32_t>(std::lround(320 * scale)),
                                static_cast<std::uint32_t>(std::lround(200 * scale))};
        const Images img = renderContext(r, ctx, *h.window, format, mode, extent);
        // The map, the compass, the labels and the transients drew (a blank window matches itself).
        CHECK(static_cast<double>(inked(img.sdl)) > 9000.0 * scale * scale);
        CHECK(static_cast<double>(inked(img.vk)) > 9000.0 * scale * scale);
        expectWithin("hud", "the HUD window, SDL3 vs wb::vulkan, " + where(format, mode, scale), img.sdl, img.vk,
                     extent, format, kParity);
        ctx.setRenderer(nullptr);
    }
}

TEST_CASE("the minimap samples its map 1:1 at scale 2") {
    vt::RenderFixture f;
    wb::Context ctx;
    ctx.setRenderer(f.renderer.get());
    namespace hud = wb::test;
    wb::Window& w = hud::buildCrispnessWindow(ctx);
    ctx.render();
    wb::vulkan::Frame frame = f.renderer->takeFrame();
    REQUIRE_FALSE(frame.empty());
    const VkExtent2D extent{hud::kCrispPixelW, hud::kCrispPixelH};
    const vt::HostTarget t = f.makeTarget(VK_FORMAT_R8G8B8A8_UNORM, extent);
    VkCommandBuffer cmd = f.begin();
    CHECK(f.renderer->prepare(frame, cmd, 0));
    f.beginPass(cmd, t, Mode::RenderPass);
    CHECK(f.renderer->draw(frame, w.id(), cmd, {f.target(VK_FORMAT_R8G8B8A8_UNORM, Mode::RenderPass), extent, 0}));
    f.endPass(cmd, Mode::RenderPass);
    f.submitAndWait(cmd);
    const std::vector<std::uint8_t> img = f.read(t);
    // The interior pixels against the reference's.
    int worst = 0, worstX = 0, worstY = 0, distinct = 0;
    for (int y = hud::kCrispInteriorLo; y < hud::kCrispInteriorHi; ++y) {
        for (int x = hud::kCrispInteriorLo; x < hud::kCrispInteriorHi; ++x) {
            const vt::Px a = f.px(img, x, y), b = f.px(img, x + hud::kCrispShift, y);
            for (std::size_t c = 0; c < 4; ++c) {
                const int d = std::abs(a[c] - b[c]);
                if (d > worst) {
                    worst = d;
                    worstX = x;
                    worstY = y;
                }
            }
            if (x > hud::kCrispInteriorLo && f.px(img, x - 1, y) != a) ++distinct;
        }
    }
    if (const char* m = std::getenv("WB_PARITY_MEASURE"); m != nullptr && *m != '\0' && *m != '0')
        MESSAGE("measure: minimap-crispness | wb::vulkan 2x | " << worst);
    CHECK_MESSAGE(worst <= 1, "max difference " << worst << " at " << worstX << ", " << worstY << ": "
                                                << vt::str(f.px(img, worstX, worstY)) << " vs "
                                                << vt::str(f.px(img, worstX + hud::kCrispShift, worstY)));
    CHECK(distinct > 44 * 40);  // the map drew: its cells change colour along every row
    ctx.setRenderer(nullptr);
}
