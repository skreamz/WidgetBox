#pragma once
// The parity scenes (Decisions "Parity"): raw DrawLists that cover every effect and the paths that
// position them, and a Context window of widgets. test_vk_parity.cpp renders them through
// wb::sdl3::Renderer and wb::vulkan::Renderer and compares; later tasks reuse them.
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

#include "widgetbox/hud.hpp"
#include "widgetbox/widgetbox.hpp"
#if defined(WB_VK_HAS_TEXT) && WB_VK_HAS_TEXT
#include "widgetbox/text.hpp"
#endif

namespace wb::vulkan::test {

// The scenes are drawn into a 128 x 128 target at scale 1.
inline constexpr int kParitySize = 128;

struct ParityScene {
    std::string_view name;
    void (*build)(DrawList&);
};

// The textures the scenes sample, created on `r` under fixed ids (as a Context would):
inline constexpr TextureId kParityWhite{1};  // the built-in 1 x 1 white
inline constexpr TextureId kParityRgba{2};   // 8 x 8 RGBA8, straight alpha, colours and alphas vary
inline constexpr TextureId kParityR8{3};     // 8 x 8 R8 coverage ramp
inline constexpr TextureId kParitySdf{4};    // 16 x 16 R8 distance field of a disc (0.5 at radius 5)

inline void createParityTextures(RendererBackend& r) {
    const std::byte white[4]{std::byte{255}, std::byte{255}, std::byte{255}, std::byte{255}};
    r.createTexture(kParityWhite, {1, 1, PixelFormat::RGBA8}, white);
    std::vector<std::byte> rgba(8 * 8 * 4);
    std::vector<std::byte> r8(8 * 8);
    for (int y = 0; y < 8; ++y) {
        for (int x = 0; x < 8; ++x) {
            const std::size_t i = static_cast<std::size_t>(y * 8 + x);
            rgba[i * 4 + 0] = static_cast<std::byte>(x * 36);
            rgba[i * 4 + 1] = static_cast<std::byte>(y * 36);
            rgba[i * 4 + 2] = static_cast<std::byte>(255 - x * 30);
            // The border is opaque (the nine-slice frame), the inside is translucent.
            const bool border = x == 0 || y == 0 || x == 7 || y == 7;
            rgba[i * 4 + 3] = static_cast<std::byte>(border ? 255 : 64 + (x + y) * 12);
            r8[i] = static_cast<std::byte>((x * 8 + y) * 4);
        }
    }
    r.createTexture(kParityRgba, {8, 8, PixelFormat::RGBA8}, rgba);
    r.createTexture(kParityR8, {8, 8, PixelFormat::R8}, r8);
    std::vector<std::byte> sdf(16 * 16);
    for (int y = 0; y < 16; ++y) {
        for (int x = 0; x < 16; ++x) {
            const float dx = static_cast<float>(x) + 0.5f - 8.0f, dy = static_cast<float>(y) + 0.5f - 8.0f;
            const float d = 0.5f + (5.0f - std::sqrt(dx * dx + dy * dy)) / 8.0f;
            const float v = d < 0.0f ? 0.0f : (d > 1.0f ? 1.0f : d);
            sdf[static_cast<std::size_t>(y * 16 + x)] = static_cast<std::byte>(static_cast<int>(v * 255.0f + 0.5f));
        }
    }
    r.createTexture(kParitySdf, {16, 16, PixelFormat::R8}, sdf);
}

namespace parity_detail {

inline constexpr Rect kFull{0, 0, kParitySize, kParitySize};

inline Affine2 about(Vec2 c, const Affine2& m) {
    return Affine2::translation(c) * m * Affine2::translation({-c.x, -c.y});
}

inline void fills(DrawList& dl) {
    Painter p(dl, 1, kFull);
    p.fillRect({8, 8, 64, 64}, {255, 0, 0, 255});
    p.fillRect({40, 40, 64, 64}, {0, 128, 255, 160});
    p.fillRect({24.5f, 60.25f, 80, 30.5f}, {40, 220, 90, 77});
    p.fillRect({90, 4, 30, 120}, {255, 255, 255, 25});
}

inline void gradient(DrawList& dl) {
    Painter p(dl, 1, kFull);
    p.fillGradient({4, 4, 120, 56}, {255, 0, 0, 255}, {0, 0, 255, 255}, {0, 255, 0, 255}, {255, 255, 0, 255});
    p.fillGradient({4, 68, 120, 56}, {0, 0, 0, 0}, {255, 255, 255, 128}, {200, 30, 30, 255}, {0, 0, 0, 0});
}

inline void rounded(DrawList& dl) {
    Painter p(dl, 1, kFull);
    p.fillRoundedRect({8, 8, 70, 50}, 12, {230, 120, 20, 255});
    p.strokeRoundedRect({8.5f, 66.5f, 100, 50}, 16, 3, {20, 200, 240, 255});
    p.fillRoundedRect({60.25f, 30.75f, 60, 60}, 30, {255, 255, 255, 140});
    p.strokeRoundedRect({60.25f, 30.75f, 60, 60}, 30, 1.5f, {0, 0, 0, 200});
}

inline void nineSlice(DrawList& dl) {
    Painter p(dl, 1, kFull);
    p.nineSlice(kParityRgba, {6, 6, 116, 50}, Insets{3, 3, 3, 3}, Size{8, 8}, Color{255, 255, 255, 255});
    p.nineSlice(kParityRgba, {10.5f, 64.5f, 60, 58}, Insets{2, 2, 2, 2}, Size{8, 8}, Color{200, 255, 200, 255});
}

inline void images(DrawList& dl) {
    Painter p(dl, 1, kFull);
    p.image(kParityRgba, {4, 4, 56, 56}, {0, 0, 1, 1});
    p.image(kParityRgba, {66.5f, 4.5f, 40, 56}, {0.1f, 0.2f, 0.7f, 0.6f}, {255, 200, 100, 180});
    const Rect dst[]{{4, 66, 56, 56}, {66, 66, 24, 56}, {94, 66, 30, 30}};
    const Rect uv[]{{0, 0, 1, 1}, {0.25f, 0, 0.5f, 1}, {0.5f, 0.5f, 0.5f, 0.5f}};
    p.glyphs(kParityR8, dst, uv, {255, 64, 0, 230});
}

inline void sdfText(DrawList& dl) {
    Painter p(dl, 1, kFull);
    const Rect dst[]{{4, 4, 16, 16}, {24, 4, 32, 32}, {60, 4, 64, 64}, {4, 72, 50, 50}};
    const Rect uv[]{{0, 0, 1, 1}, {0, 0, 1, 1}, {0, 0, 1, 1}, {0, 0, 1, 1}};
    p.glyphs(kParitySdf, dst, uv, {255, 255, 255, 255}, Effect::SdfText);
    p.glyphs(kParitySdf, {&dst[3], 1}, {&uv[3], 1}, {255, 220, 0, 160}, Effect::SdfText);
}

inline void shadows(DrawList& dl) {
    Painter p(dl, 1, kFull);
    p.fillRect(kFull, {255, 255, 255, 255});
    p.shadow({8, 8, 40, 30}, 0, 0, {0, 0}, {0, 0, 0, 255});
    p.shadow({64, 8, 50, 36}, 8, 6, {2, 3}, {0, 0, 0, 200});
    const Rect r{30, 72, 60, 30};
    p.pushTransform(about(r.center(), Affine2::rotation(30)));
    p.shadow(r, 6, 6, {0, 0}, {20, 40, 160, 255});
    p.popTransform();
}

inline void clips(DrawList& dl) {
    Painter p(dl, 1, kFull);
    p.pushClip({10.5f, 10.25f, 100.3f, 90.7f});
    p.fillRect(kFull, {60, 60, 200, 255});
    p.pushClip({30.75f, 20.5f, 120, 50.25f});
    p.fillRect(kFull, {250, 250, 50, 255});
    p.pushClip({40.4f, 30.6f, 10.2f, 70});
    p.fillRect(kFull, {200, 0, 0, 255});
    p.popClip();
    p.popClip();
    p.fillRoundedRect({0, 80, 128, 48}, 10, {0, 200, 100, 200});
    p.popClip();
}

inline void polyline(DrawList& dl) {
    Painter p(dl, 1, kFull);
    const Vec2 zigzag[]{{8, 100}, {30, 20}, {52, 110}, {74, 30.5f}, {96.5f, 100}, {120, 12}};
    p.strokePolyline(zigzag, 3.5f, {255, 255, 255, 255});
    const Vec2 thin[]{{4, 64}, {124, 70.25f}, {64, 124}};
    p.strokePolyline(thin, 1, {255, 0, 128, 200});
}

// 3a: a widget subtree drawn through a rotation, a scale and an opacity.
inline void transformOpacity(DrawList& dl) {
    Painter p(dl, 1, kFull);
    p.fillRect({0, 0, 128, 64}, {30, 30, 30, 255});
    const Vec2 c{64, 64};
    p.pushTransform(about(c, Affine2::rotation(15) * Affine2::scaling({1.3f, 1.3f})));
    p.pushOpacity(0.6f);
    p.fillRoundedRect({34, 44, 60, 40}, 8, {240, 240, 240, 255});
    p.strokeRoundedRect({34, 44, 60, 40}, 8, 2, {255, 80, 0, 255});
    p.image(kParityRgba, {44, 52, 24, 24}, {0, 0, 1, 1});
    p.pushOpacity(0.5f);
    p.fillRect({70, 54, 16, 16}, {0, 160, 255, 255});
    p.popOpacity();
    p.popOpacity();
    p.popTransform();
}

}  // namespace parity_detail

inline std::span<const ParityScene> parityScenes() {
    static constexpr ParityScene kScenes[]{
        {"solid and translucent overlapping fills", &parity_detail::fills},
        {"gradient", &parity_detail::gradient},
        {"rounded fill and stroke", &parity_detail::rounded},
        {"nine-slice", &parity_detail::nineSlice},
        {"RGBA8 and R8 images", &parity_detail::images},
        {"SDF text", &parity_detail::sdfText},
        {"shadows with blur 0 and 6 and one rotated 30 degrees", &parity_detail::shadows},
        {"nested fractional clips", &parity_detail::clips},
        {"polyline", &parity_detail::polyline},
        {"transform and opacity", &parity_detail::transformOpacity},
    };
    return kScenes;
}

// The Context case's window: 240 x 160 layout units at dpi scale `scale` (pixel size 240 s x
// 160 s), cleared to the theme background, with a Panel holding a Button, a Label, a Checkbox, a
// Slider, a ProgressBar, a ValueBar and a Counter at rest (no animation in flight). Installs
// wb::text on `ctx` when WB_VK_HAS_TEXT. The window is ctx.windows().back().
inline void buildParityWindow(Context& ctx, float scale) {
#if defined(WB_VK_HAS_TEXT) && WB_VK_HAS_TEXT
    text::install(ctx);
#endif
    Window& w = ctx.createWindow({.size{240, 160}, .dpiScale = scale, .clearBackground = true});
    auto& panel = w.root().add<Panel>();
    panel.add<Button>("OK");
    panel.add<Label>("Score");
    panel.add<Checkbox>("Sound", true);
    panel.add<Slider>().setValue(0.35f);
    panel.add<ProgressBar>().setValue(0.6f);
    auto& bar = panel.add<ValueBar>();
    bar.setRange(0, 100);
    bar.setValueImmediate(72);
    auto& counter = panel.add<Counter>();
    counter.setSeconds(0);
    counter.setValueImmediate(12345);
}

}  // namespace wb::vulkan::test
