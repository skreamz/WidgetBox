// Button prompts and touch controls across the renderers (Layer 3e, Decisions "Crispness and
// parity"): the game input window (parity_scenes.hpp, buildParityGameInputWindow: one prompt per
// family, a held virtual stick and a pressed touch button) on wb::sdl3::Renderer (on an SDL_GPU
// "vulkan" device) and wb::vulkan::Renderer on the same physical device (3b's vt::ParitySession),
// both host pass modes and both 8-bit target formats, every target cleared to transparent black.
// - Crispness: drawn plain and wrapped in an isolate layer at 1x, 1.5x, 2x and 3x, each
//   renderer's layer matches its plain drawing (within 2: R22, the glyph rims and the knob lie on
//   anti-aliased or translucent fills) and the two layers match within 1.
// - Parity: the plain window matches between the renderers within 1 at every scale.
// Measured on RADV (every mode, format and scale): layer vs plain 1, the renderers 0.
// A failed comparison dumps both images; WB_PARITY_MEASURE=1 prints every difference.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <cstdint>
#include <string>
#include <vector>

#include "parity_context.hpp"
#include "parity_scenes.hpp"
#include "vk_support.hpp"

namespace vt = wb::vulkan::test;
using vt::Mode;
using namespace vt::parity;

namespace {

constexpr int kCrispness = 2;  // a layer vs the plain drawing (R22: overlapping translucency)
constexpr int kParity = 1;     // the renderers against each other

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

TEST_CASE("prompt glyphs and touch controls match the plain drawing at 1x, 1.5x, 2x and 3x") {
    WB_EACH_FORMAT_AND_MODE(format, mode)
    checkWindowIdentity(
        format, mode, "the game input window", "identity-game-input", kCrispness,
        [](wb::Context& ctx, float scale) -> wb::Widget& {
            const wb::test::GameInputWindow g = vt::buildParityGameInputWindow(ctx, scale);
            REQUIRE(g.stick->active());
            REQUIRE(g.button->down());
            return *g.content;
        },
        [](const Images& plain, VkExtent2D, float scale) {
            // The prompts, the stick and the button drew (a blank window would match itself).
            CHECK(static_cast<double>(inked(plain.sdl)) > 2500.0 * scale * scale);
            CHECK(static_cast<double>(inked(plain.vk)) > 2500.0 * scale * scale);
        });
}

TEST_CASE("the game input parity window matches between renderers within 1") {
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
        const wb::test::GameInputWindow g = vt::buildParityGameInputWindow(ctx, scale);
        REQUIRE(g.stick->active());
        REQUIRE(g.button->down());
        const VkExtent2D extent{static_cast<std::uint32_t>(240 * scale), static_cast<std::uint32_t>(160 * scale)};
        ctx.update(0);
        const Images img = renderContext(r, ctx, *g.window, format, mode, extent);
        CHECK(static_cast<double>(inked(img.vk)) > 2500.0 * scale * scale);
        expectWithin("game-input", "the game input window, SDL3 vs wb::vulkan, " + where(format, mode, scale),
                     img.sdl, img.vk, extent, format, kParity);
        ctx.setRenderer(nullptr);
    }
}
