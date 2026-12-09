#pragma once
// The reference skin screen (plan, "Performance budget"), shared by the allocation cases of the
// core and the SDL3 renderer (tests/alloc/test_alloc_skins.cpp) and of the Vulkan renderer
// (tests/vulkan/gpu/test_vk_effects.cpp): 4 checkboxes and 4 radios with image marks, 2 sliders
// with skinned track, fill and thumb, 2 progress bars with revealed fills, 2 scroll areas with
// thumb and track skins, 2 dropdowns with arrow marks, 4 buttons with per-state skins
// cross-fading on a hover toggle every 10 frames, 2 looping flipbook buttons and 1 one-shot, 1
// named-texture skin and 1 focused button with a ring skin. The window is tall enough for the
// column to give every widget its natural size.
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/skin.hpp"
#include "widgetbox/widgets.hpp"

namespace wb::test {

// The screen's textures by role: the index into SkinScreen's ids.
enum SkinRole : std::size_t {
    kCheckMark,
    kRadioMark,
    kSliderTrack,
    kSliderFill,
    kSliderThumb,
    kRevealFill,
    kScrollThumb,
    kScrollTrack,
    kArrowMark,
    kFadeRest,
    kFadeHover,
    kLoopSheet,
    kOnceSheet,
    kRingSkin,
    kNamedSheet,
    kSkinRoles
};

using SkinIds = std::array<TextureId, kSkinRoles>;

// Frames per role's sheet (16 x 16 px each, in one row); the named sheet is 64 x 64 instead.
inline std::uint16_t skinFrames(std::size_t role) {
    return static_cast<std::uint16_t>(role == kLoopSheet ? 8 : role == kOnceSheet ? 6 : 1);
}

// The size of each role's texture in pixels.
inline Size skinTextureSize(std::size_t role) {
    if (role == kNamedSheet) return {64, 64};
    return {16.f * static_cast<float>(skinFrames(role)), 16};
}

struct SkinScreen {
    Context& ctx;
    Window* win = nullptr;
    CountingLeaf* leaf = nullptr;
    std::vector<Button*> fading;
    Button* ringButton = nullptr;
    TextureName name{TextureName::Invalid};
    int frame = 0;

    // Builds the screen in `c` with each role's image from `ids`; the looping flipbooks sample
    // with `loopFilter`. Focuses the ring button visibly (three updates).
    SkinScreen(Context& c, const SkinIds& ids, TextureFilter loopFilter = TextureFilter::Linear) : ctx(c) {
        const auto image = [&](std::size_t role, bool loop = true) {
            NineSlice n;
            n.texture = ids[role];
            n.textureSize = skinTextureSize(role);
            n.region = {0, 0, 16, 16};
            n.slice = {4, 4, 4, 4};
            n.frames = {.count = skinFrames(role), .fps = 12, .loop = loop};
            return n;
        };
        const auto skin = [&](std::size_t role) { return PartSkin{.skin = image(role)}; };
        const auto mark = [&](std::size_t role) { return PartSkin{.mark = image(role)}; };
        const TextureId namedId = ids[kNamedSheet];
        ctx.setTextureResolver([namedId](std::string_view n) -> std::optional<TextureRef> {
            if (n != "named") return std::nullopt;
            return TextureRef{namedId, {64, 64}, {16, 16, 32, 32}, 1};
        });
        win = &ctx.createWindow({.size{800, 1400}, .dpiScale = 1.5f});
        auto& grid = win->root().add<Panel>();
        leaf = &grid.add<CountingLeaf>();
        for (int i = 0; i < 4; ++i) grid.add<Checkbox>("Check", i % 2 == 0).setSkin("indicator", {}, mark(kCheckMark));
        for (int i = 0; i < 4; ++i) grid.add<Radio>("Radio", i == 0).setSkin("indicator", {}, mark(kRadioMark));
        for (int i = 0; i < 2; ++i) {
            auto& s = grid.add<Slider>(0.f, 1.f, 0.4f);
            s.setSkin("track", {}, skin(kSliderTrack))
                .setSkin("fill", {}, skin(kSliderFill))
                .setSkin("thumb", {}, skin(kSliderThumb));
        }
        for (int i = 0; i < 2; ++i) {
            auto& b = grid.add<ProgressBar>();
            b.setValue(0.6f);
            b.setSkin("fill", {}, PartSkin{.skin = image(kRevealFill), .skinFit = SkinFit::Reveal});
        }
        for (int i = 0; i < 2; ++i) {
            auto& a = grid.add<ScrollArea>();
            a.layout().minSize = {100, 60};
            a.layout().preferred = Size{100, 60};  // shorter than its content: the bar shows
            a.add<Label>("Line").layout().minSize = {80, 200};
            a.setSkin("thumb", {}, skin(kScrollThumb)).setSkin("track", {}, skin(kScrollTrack));
        }
        for (int i = 0; i < 2; ++i)
            grid.add<Dropdown>(std::vector<std::string>{"One", "Two"}).setSkin("arrow", {}, mark(kArrowMark));
        for (int i = 0; i < 4; ++i) {
            auto& b = grid.add<Button>("Fade");
            b.setSkin("", {}, skin(kFadeRest)).setSkin("", WidgetState::Hovered, skin(kFadeHover));
            fading.push_back(&b);
        }
        for (int i = 0; i < 2; ++i)
            grid.add<Button>("Loop").setSkin(PartSkin{.skin = image(kLoopSheet), .imageFilter = loopFilter});
        grid.add<Button>("Once").setSkin(PartSkin{.skin = image(kOnceSheet, false)});
        NineSlice named;
        named.name = ctx.textureName("named");
        named.region = {0, 0, 16, 16};
        named.frames = {.count = 2, .fps = 12};
        name = named.name;
        grid.add<Button>("Named").setSkin(PartSkin{.skin = named});
        ringButton = &grid.add<Button>("Focus");
        ringButton->setSkin(PartSkin{.focusRingSkin = image(kRingSkin)});
        ctx.update(0);
        ringButton->focus();
        ctx.queueEvent(win->id(), KeyEvent{Key::Tab, true, false, {}});  // focus visible
        ctx.update(0);
        ringButton->focus();
        ctx.update(0);
    }

    // The hover toggle (every 10 frames the 4 buttons cross-fade; the transition spans several
    // frames), then the frame count. Call once per frame, before update().
    void toggle() {
        if (frame % 10 == 0) {
            const WidgetStates s = (frame / 10) % 2 == 0 ? WidgetState::Hovered : WidgetState::Normal;
            for (Button* b : fading) setState(*b, s);
        }
        ++frame;
    }

    int layoutPasses() const { return leaf->measures + leaf->arranges; }
};

// Creates each role's texture in `c` (its size, one opaque colour per role) and returns the ids.
inline SkinIds createSkinTextures(Context& c) {
    SkinIds ids{};
    for (std::size_t role = 0; role < kSkinRoles; ++role) {
        const Size s = skinTextureSize(role);
        const int w = static_cast<int>(s.w), h = static_cast<int>(s.h);
        std::vector<std::byte> px(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
        for (std::size_t i = 0; i < px.size(); i += 4) {
            px[i] = static_cast<std::byte>(40 + 13 * role);
            px[i + 1] = static_cast<std::byte>(200 - 9 * role);
            px[i + 2] = static_cast<std::byte>((i / 4) % 256);
            px[i + 3] = std::byte{255};
        }
        ids[role] = c.createTexture({w, h, PixelFormat::RGBA8}, px);
    }
    return ids;
}

}  // namespace wb::test
