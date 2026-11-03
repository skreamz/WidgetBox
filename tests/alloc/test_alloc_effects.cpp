#include <cstddef>
#include <vector>

#include <doctest/doctest.h>

#include "alloc_counter.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/effects.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/widgets.hpp"

namespace {

// A Canvas that fills its bounds, so a layer has content.
struct Tile : wb::Canvas {
    void paintContent(wb::Painter& p) override { p.fillRoundedRect(bounds(), 6, {90, 140, 220, 255}); }
};

}  // namespace

// The reference effect screen (plan, "Performance budget"): 4 glows, 2 shines, 2 wobbles, a
// backdrop, a dissolve and 2 isolated widgets, all animating.
TEST_CASE("painting layered, spread, wobbling and backdrop widgets allocates nothing per frame") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{640, 400}, .dpiScale = 1.5f});
    auto& canvas = win.root().add<wb::Canvas>();
    std::vector<Tile*> tiles;
    for (int i = 0; i < 12; ++i) {
        auto& t = canvas.add<Tile>();
        const float x = 20 + static_cast<float>(i % 4) * 150, y = 20 + static_cast<float>(i / 4) * 120;
        t.layout().offsets = {x, y, x + 110, y + 70};
        t.add<wb::Label>("Effect");
        tiles.push_back(&t);
    }
    const wb::ColorEffect shine{.kind = wb::ColorEffectKind::Shine, .speed = 1};
    tiles[4]->setEffects(wb::Effects{.color = shine});
    tiles[5]->setEffects(wb::Effects{.spread = wb::SpreadEffect{}, .color = shine});
    tiles[6]->setEffects(wb::Effects{.deform = wb::DeformEffect{}});
    tiles[7]->setEffects(wb::Effects{.deform = wb::DeformEffect{.kind = wb::DeformKind::Ripple}});
    tiles[8]->setEffects(wb::Effects{.backdrop = wb::BackdropBlur{.tint = {0, 0, 0, 40}}});
    tiles[10]->setEffects(wb::Effects{.isolate = true});
    tiles[11]->setEffects(wb::Effects{.isolate = true});
    int frame = 0;
    auto step = [&] {
        // The glows breathe (radius 4 to 11), the dissolve sweeps and the isolated pair fades;
        // shine and the deforms are time-driven. One cycle is 24 frames.
        const int k = frame % 24;
        for (int i = 0; i < 4; ++i)
            tiles[static_cast<std::size_t>(i)]->setEffects(
                wb::Effects{.spread = wb::SpreadEffect{.radius = 4 + static_cast<float>((k + i) % 8)}});
        tiles[9]->setEffects(wb::Effects{
            .color = wb::ColorEffect{.kind = wb::ColorEffectKind::Dissolve, .amount = static_cast<float>(k) / 24}});
        tiles[10]->setOpacity(0.5f + static_cast<float>(k) / 48);
        tiles[11]->setOpacity(1.f - static_cast<float>(k) / 48);
        ++frame;
        ctx.update(1.0 / 60);
        return ctx.paintWindow(win).layers.size();
    };
    // 30 warm-up frames: more than a whole cycle.
    for (int i = 0; i < 30; ++i) step();
    const std::size_t before = wb::test::allocations();
    std::size_t layers = 0;
    for (int i = 0; i < 120; ++i) layers += step();
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    // 11 layers (every tile but the backdrop) and the backdrop's entry, every frame.
    CHECK(layers == 120u * 12u);
}
