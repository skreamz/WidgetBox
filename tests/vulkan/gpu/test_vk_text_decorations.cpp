// Text decorations (Style::textOutline, Style::textShadow) on the Vulkan renderer: the outline
// and shadow glyph quads are ordinary R8 atlas quads, so a real frame shows outline-coloured
// pixels just outside the plain glyph's coverage and shadow pixels at the offset.
#if defined(WB_VK_HAS_TEXT) && WB_VK_HAS_TEXT

#include <cstdint>
#include <cstdlib>
#include <memory>
#include <optional>
#include <vector>

#include "vk_support.hpp"
#include "widgetbox/text.hpp"
#include "widgetbox/widgetbox.hpp"

namespace vt = wb::vulkan::test;
using vt::HostTarget;
using vt::Mode;
using vt::RenderFixture;
using wb::vulkan::Frame;
using wb::vulkan::TargetId;

namespace {

constexpr VkFormat kFormat = VK_FORMAT_R8G8B8A8_UNORM;
constexpr int kSize = 128;
constexpr VkExtent2D kExtent{kSize, kSize};
constexpr VkClearColorValue kClear{{0, 0, 0, 0}};

using Image = std::vector<std::uint8_t>;

// One frame of a window holding a white "I" Label (font size 60, no padding) with `patch` applied,
// on a transparent black 128 px target.
Image renderLabel(RenderFixture& f, const wb::StylePatch& patch) {
    wb::Context ctx;
    ctx.setRenderer(f.renderer.get());
    auto t = std::make_shared<wb::Theme>(*wb::themes::dark());
    t->rule({"Label"}, {.foreground = wb::Color{255, 255, 255, 255}, .padding = wb::Insets{}, .fontSize = 60});
    ctx.setTheme(t);
    wb::text::install(ctx);
    auto& w = ctx.createWindow({.size{kSize, kSize}});
    auto& l = w.root().add<wb::Canvas>().add<wb::Label>("I");
    l.layout().offsets = {30, 10, 98, 118};
    l.setStylePatch(patch);
    const TargetId id = f.target(kFormat, Mode::RenderPass);
    const HostTarget target = f.makeTarget(kFormat, kExtent);
    ctx.update(0);
    ctx.render();
    Frame fr = f.renderer->takeFrame();
    REQUIRE_FALSE(fr.empty());
    VkCommandBuffer cmd = f.begin();
    CHECK(f.renderer->prepare(fr, cmd, 0));
    f.beginPass(cmd, target, Mode::RenderPass, kClear);
    CHECK(f.renderer->draw(fr, w.id(), cmd, {id, kExtent, 0}));
    f.endPass(cmd, Mode::RenderPass);
    f.submitAndWait(cmd);
    Image img = f.read(target);
    ctx.setRenderer(nullptr);
    return img;
}

struct Rgba {
    int r, g, b, a;
};

Rgba at(const Image& img, int x, int y) {
    const std::size_t i = (static_cast<std::size_t>(y) * kSize + static_cast<std::size_t>(x)) * 4;
    return {img[i], img[i + 1], img[i + 2], img[i + 3]};
}

// Whether the plain glyph covers (x, y) at all; outside the target counts as uncovered.
bool covered(const Image& plain, int x, int y) {
    return x >= 0 && y >= 0 && x < kSize && y < kSize && at(plain, x, y).a > 0;
}

// The distance (Chebyshev, at most `limit + 1`) from (x, y) to the nearest covered texel.
int distanceToGlyph(const Image& plain, int x, int y, int limit) {
    for (int d = 0; d <= limit; ++d)
        for (int dy = -d; dy <= d; ++dy)
            for (int dx = -d; dx <= d; ++dx)
                if ((std::abs(dx) == d || std::abs(dy) == d) && covered(plain, x + dx, y + dy)) return d;
    return limit + 1;
}

}  // namespace

TEST_CASE("vk a text outline draws outline pixels just outside the glyph, under the fill") {
    RenderFixture f;
    const Image plain = renderLabel(f, {});
    const Image outlined =
        renderLabel(f, {.textOutline = wb::TextOutline{2, wb::Color{255, 0, 0, 255}}});
    int glyph = 0, ring = 0, stray = 0, eaten = 0;
    for (int y = 0; y < kSize; ++y) {
        for (int x = 0; x < kSize; ++x) {
            const Rgba p = at(plain, x, y), o = at(outlined, x, y);
            if (p.a == 255) {
                ++glyph;
                // The fill is drawn on top: fully covered texels stay white.
                if (o.r != 255 || o.g != 255 || o.b != 255) ++eaten;
                continue;
            }
            if (p.a > 0) continue;  // the glyph's anti-aliased edge blends the two
            const bool red = o.a > 128 && o.r > 200 && o.g < 40 && o.b < 40;
            const int d = distanceToGlyph(plain, x, y, 4);
            if (red && d <= 2) ++ring;
            if (o.a > 0 && d > 3) ++stray;
        }
    }
    REQUIRE(glyph > 100);
    CHECK(eaten == 0);
    CHECK(ring > 40);  // a red ring around the stem's edges
    CHECK(stray == 0);  // nothing far from the glyph
}

TEST_CASE("vk a text shadow draws shadow pixels at its offset") {
    RenderFixture f;
    const Image plain = renderLabel(f, {});
    const Image shadowed =
        renderLabel(f, {.textShadow = wb::TextShadow{{8, 5}, 0, wb::Color{0, 0, 255, 255}}});
    int checked = 0, blue = 0, untouched = 0;
    for (int y = 0; y < kSize; ++y) {
        for (int x = 0; x < kSize; ++x) {
            const Rgba p = at(plain, x, y);
            if (p.a != 255 || covered(plain, x + 8, y + 5) || x + 8 >= kSize || y + 5 >= kSize) continue;
            // The glyph moved by the offset, where the glyph itself does not reach: shadow blue.
            ++checked;
            const Rgba s = at(shadowed, x + 8, y + 5);
            if (s.a == 255 && s.b == 255 && s.r == 0 && s.g == 0) ++blue;
        }
    }
    for (int y = 0; y < kSize; ++y)
        for (int x = 0; x < kSize; ++x) {
            // Where neither the glyph nor its offset copy reaches, nothing is drawn.
            if (covered(plain, x, y) || covered(plain, x - 8, y - 5)) continue;
            if (at(shadowed, x, y).a == 0) ++untouched;
        }
    REQUIRE(checked > 50);
    CHECK(blue == checked);
    CHECK(untouched == kSize * kSize - [&] {
        int n = 0;
        for (int y = 0; y < kSize; ++y)
            for (int x = 0; x < kSize; ++x) n += covered(plain, x, y) || covered(plain, x - 8, y - 5);
        return n;
    }());
}

#endif
