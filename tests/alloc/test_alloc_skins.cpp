#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

#include <doctest/doctest.h>

#include "alloc_counter.hpp"
#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/skin.hpp"
#include "widgetbox/widgets.hpp"

namespace {

wb::NineSlice image(std::uint32_t id, std::uint16_t frames = 1, bool loop = true) {
    wb::NineSlice n;
    n.texture = static_cast<wb::TextureId>(id);
    n.textureSize = {16.f * frames, 16};
    n.region = {0, 0, 16, 16};
    n.slice = {4, 4, 4, 4};
    n.frames = {.count = frames, .fps = 12, .loop = loop};
    return n;
}

wb::PartSkin skin(std::uint32_t id) { return {.skin = image(id)}; }
wb::PartSkin mark(std::uint32_t id) { return {.mark = image(id)}; }

}  // namespace

// The reference skin screen (plan, "Performance budget"): 4 checkboxes and 4 radios with image
// marks, 2 sliders with skinned track, fill and thumb, 2 progress bars with revealed fills, 2
// scroll areas with thumb and track skins, 2 dropdowns with arrow marks, 4 buttons with
// per-state skins cross-fading on a hover toggle every 10 frames, 2 looping flipbook buttons and
// 1 one-shot, 1 named-texture skin and 1 focused button with a ring skin. The window is tall
// enough for the column to give every widget its natural size, and each measured frame checks
// that every texture the screen claims to exercise is drawn.
TEST_CASE("painting skinned animated and cross-fading widgets allocates nothing per frame") {
    wb::Context ctx;
    ctx.setTextureResolver([](std::string_view name) -> std::optional<wb::TextureRef> {
        if (name != "named") return std::nullopt;
        return wb::TextureRef{static_cast<wb::TextureId>(90), {64, 64}, {16, 16, 32, 32}, 1};
    });
    auto& win = ctx.createWindow({.size{800, 1400}, .dpiScale = 1.5f});
    auto& grid = win.root().add<wb::Panel>();
    auto& leaf = grid.add<wb::test::CountingLeaf>();
    for (int i = 0; i < 4; ++i) grid.add<wb::Checkbox>("Check", i % 2 == 0).setSkin("indicator", 0, mark(10));
    for (int i = 0; i < 4; ++i) grid.add<wb::Radio>("Radio", i == 0).setSkin("indicator", 0, mark(11));
    for (int i = 0; i < 2; ++i) {
        auto& s = grid.add<wb::Slider>(0.f, 1.f, 0.4f);
        s.setSkin("track", 0, skin(12)).setSkin("fill", 0, skin(13)).setSkin("thumb", 0, skin(14));
    }
    for (int i = 0; i < 2; ++i) {
        auto& b = grid.add<wb::ProgressBar>();
        b.setValue(0.6f);
        b.setSkin("fill", 0, wb::PartSkin{.skin = image(15), .skinFit = wb::SkinFit::Reveal});
    }
    for (int i = 0; i < 2; ++i) {
        auto& a = grid.add<wb::ScrollArea>();
        a.layout().minSize = {100, 60};
        a.layout().preferred = wb::Size{100, 60};  // shorter than its content: the bar shows
        a.add<wb::Label>("Line").layout().minSize = {80, 200};
        a.setSkin("thumb", 0, skin(16)).setSkin("track", 0, skin(17));
    }
    for (int i = 0; i < 2; ++i)
        grid.add<wb::Dropdown>(std::vector<std::string>{"One", "Two"}).setSkin("arrow", 0, mark(18));
    std::vector<wb::Button*> fading;
    for (int i = 0; i < 4; ++i) {
        auto& b = grid.add<wb::Button>("Fade");
        b.setSkin("", 0, skin(20)).setSkin("", wb::Hovered, skin(21));
        fading.push_back(&b);
    }
    for (int i = 0; i < 2; ++i) grid.add<wb::Button>("Loop").setSkin(wb::PartSkin{.skin = image(30, 8)});
    grid.add<wb::Button>("Once").setSkin(wb::PartSkin{.skin = image(31, 6, false)});
    wb::NineSlice named;
    named.name = ctx.textureName("named");
    named.region = {0, 0, 16, 16};
    named.frames = {.count = 2, .fps = 12};
    grid.add<wb::Button>("Named").setSkin(wb::PartSkin{.skin = named});
    auto& focusedButton = grid.add<wb::Button>("Focus");
    focusedButton.setSkin(wb::PartSkin{.focusRingSkin = image(40)});
    ctx.update(0);
    focusedButton.focus();
    ctx.queueEvent(win.id(), wb::KeyEvent{wb::Key::Tab, true, false, {}});  // focus visible
    ctx.update(0);
    focusedButton.focus();
    ctx.update(0);
    REQUIRE(win.focusVisible());
    REQUIRE(focusedButton.hasFocus());

    // The textures the screen exercises: drawn in every measured frame, except the Fade buttons'
    // resting and hovered skins (20, 21), which alternate and are each drawn in some frame.
    constexpr std::array<std::uint32_t, 15> kTextures{10, 11, 12, 13, 14, 15, 16, 17, 18, 20, 21, 30, 31, 40, 90};
    std::array<int, kTextures.size()> framesWith{};
    int measured = 0;
    bool measuring = false;

    const std::size_t textures = wb::test::registeredTextures(ctx);
    const wb::TextureName name = named.name;
    int frame = 0;
    std::size_t drawn = 0;
    bool resolved = true;
    auto step = [&] {
        // The hover toggle: the 4 buttons cross-fade (their transition spans several frames).
        if (frame % 10 == 0) {
            const std::uint8_t s = (frame / 10) % 2 == 0 ? wb::Hovered : wb::Normal;
            for (wb::Button* b : fading) wb::test::setState(*b, s);
        }
        ++frame;
        ctx.update(1.0 / 60);  // no texture names pending
        resolved = resolved && ctx.lookupTexture(name) != nullptr;
        const wb::DrawList& dl = ctx.paintWindow(win);
        drawn += dl.commands.size();
        if (!measuring) return;
        ++measured;
        for (std::size_t t = 0; t < kTextures.size(); ++t) {
            bool seen = false;
            for (const wb::DrawCmd& c : dl.commands)
                seen = seen || (c.indexCount > 0 && c.texture == static_cast<wb::TextureId>(kTextures[t]));
            if (seen) ++framesWith[t];
        }
    };
    for (int i = 0; i < 30; ++i) step();
    const int layoutPasses = leaf.measures + leaf.arranges;
    REQUIRE(fading[0]->style().transitionSeconds > 0);  // the hover toggles cross-fade
    measuring = true;
    const std::size_t before = wb::test::allocations();
    for (int i = 0; i < 120; ++i) step();
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    REQUIRE(measured == 120);
    for (std::size_t t = 0; t < kTextures.size(); ++t) {
        CAPTURE(kTextures[t]);
        if (kTextures[t] == 20 || kTextures[t] == 21) CHECK(framesWith[t] > 0);
        else CHECK(framesWith[t] == measured);
    }
    CHECK(leaf.measures + leaf.arranges == layoutPasses);
    CHECK(wb::test::registeredTextures(ctx) == textures);
    CHECK(resolved);
    CHECK(drawn > 0);
}
