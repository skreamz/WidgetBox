#pragma once
// The parity scenes (Decisions "Parity"): raw DrawLists that cover every effect and the paths that
// position them, and a Context window of widgets. test_vk_parity.cpp renders them through
// wb::sdl3::Renderer and wb::vulkan::Renderer and compares; later tasks reuse them. 3c adds the
// effect scenes, clipped and nested layers and the reference effect screen, which
// test_vk_effect_parity.cpp compares the same way. 3d adds the skin scenes, which
// test_vk_skin_parity.cpp compares (with the reference skin screen of tests/alloc/skin_screen.hpp).
// 3e adds the game input window (button prompts of every family, a held stick and a pressed touch
// button), which test_vk_game_input_parity.cpp compares. 3f adds the HUD window (a minimap, a
// compass, world anchors with an edge indicator and transients), which test_vk_hud_parity.cpp
// compares.
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

#include "game_input_window.hpp"
#include "hud_window.hpp"
#include "widgetbox/hud.hpp"
#include "widgetbox/widgetbox.hpp"
#if defined(WB_VK_HAS_TEXT) && WB_VK_HAS_TEXT
#include "widgetbox/text.hpp"
#endif

namespace wb::vulkan::test {

// The scenes are drawn into a 128 x 128 layout-unit viewport: a 128 x 128 target at scale 1,
// 128 s x 128 s at scale s.
inline constexpr int kParitySize = 128;

struct ParityScene {
    std::string_view name;
    void (*paint)(Painter&);
    // Translucent draws overlap one another somewhere in the scene (R22): an isolate layer of it
    // matches the plain drawing within 2 instead of 1, since the plain drawing rounds each blend to
    // 8 bits and the layer rounds once. Cross-renderer comparisons do not depend on it.
    bool overlapsTranslucency = false;

    // The scene painted at `scale` into `dl` (the target is kParitySize * scale square), all of it
    // inside an isolate layer over the whole viewport when `isolate`.
    void build(DrawList& dl, float scale = 1, bool isolate = false) const;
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

inline void fills(Painter& p) {
    p.fillRect({8, 8, 64, 64}, {255, 0, 0, 255});
    p.fillRect({40, 40, 64, 64}, {0, 128, 255, 160});
    p.fillRect({24.5f, 60.25f, 80, 30.5f}, {40, 220, 90, 77});
    p.fillRect({90, 4, 30, 120}, {255, 255, 255, 25});
}

inline void gradient(Painter& p) {
    p.fillGradient({4, 4, 120, 56}, {255, 0, 0, 255}, {0, 0, 255, 255}, {0, 255, 0, 255}, {255, 255, 0, 255});
    p.fillGradient({4, 68, 120, 56}, {0, 0, 0, 0}, {255, 255, 255, 128}, {200, 30, 30, 255}, {0, 0, 0, 0});
}

inline void rounded(Painter& p) {
    p.fillRoundedRect({8, 8, 70, 50}, 12, {230, 120, 20, 255});
    p.strokeRoundedRect({8.5f, 66.5f, 100, 50}, 16, 3, {20, 200, 240, 255});
    p.fillRoundedRect({60.25f, 30.75f, 60, 60}, 30, {255, 255, 255, 140});
    p.strokeRoundedRect({60.25f, 30.75f, 60, 60}, 30, 1.5f, {0, 0, 0, 200});
}

inline void nineSlice(Painter& p) {
    p.nineSlice(kParityRgba, {6, 6, 116, 50}, Insets{3, 3, 3, 3}, Size{8, 8}, Color{255, 255, 255, 255});
    p.nineSlice(kParityRgba, {10.5f, 64.5f, 60, 58}, Insets{2, 2, 2, 2}, Size{8, 8}, Color{200, 255, 200, 255});
}

inline void images(Painter& p) {
    p.image(kParityRgba, {4, 4, 56, 56}, {0, 0, 1, 1});
    p.image(kParityRgba, {66.5f, 4.5f, 40, 56}, {0.1f, 0.2f, 0.7f, 0.6f}, {255, 200, 100, 180});
    const Rect dst[]{{4, 66, 56, 56}, {66, 66, 24, 56}, {94, 66, 30, 30}};
    const Rect uv[]{{0, 0, 1, 1}, {0.25f, 0, 0.5f, 1}, {0.5f, 0.5f, 0.5f, 0.5f}};
    p.glyphs(kParityR8, dst, uv, {255, 64, 0, 230});
}

inline void sdfText(Painter& p) {
    const Rect dst[]{{4, 4, 16, 16}, {24, 4, 32, 32}, {60, 4, 64, 64}, {4, 72, 50, 50}};
    const Rect uv[]{{0, 0, 1, 1}, {0, 0, 1, 1}, {0, 0, 1, 1}, {0, 0, 1, 1}};
    p.glyphs(kParitySdf, dst, uv, {255, 255, 255, 255}, Effect::SdfText);
    p.glyphs(kParitySdf, {&dst[3], 1}, {&uv[3], 1}, {255, 220, 0, 160}, Effect::SdfText);
}

inline void shadows(Painter& p) {
    p.fillRect(kFull, {255, 255, 255, 255});
    p.shadow({8, 8, 40, 30}, 0, 0, {0, 0}, {0, 0, 0, 255});
    p.shadow({64, 8, 50, 36}, 8, 6, {2, 3}, {0, 0, 0, 200});
    const Rect r{30, 72, 60, 30};
    p.pushTransform(about(r.center(), Affine2::rotation(30)));
    p.shadow(r, 6, 6, {0, 0}, {20, 40, 160, 255});
    p.popTransform();
}

inline void clips(Painter& p) {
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

inline void polyline(Painter& p) {
    const Vec2 zigzag[]{{8, 100}, {30, 20}, {52, 110}, {74, 30.5f}, {96.5f, 100}, {120, 12}};
    p.strokePolyline(zigzag, 3.5f, {255, 255, 255, 255});
    const Vec2 thin[]{{4, 64}, {124, 70.25f}, {64, 124}};
    p.strokePolyline(thin, 1, {255, 0, 128, 200});
}

// 3a: a widget subtree drawn through a rotation, a scale and an opacity.
inline void transformOpacity(Painter& p) {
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

inline void ParityScene::build(DrawList& dl, float scale, bool isolate) const {
    Painter p(dl, scale, parity_detail::kFull);
    if (isolate) p.beginLayer(Effects{.isolate = true}, parity_detail::kFull, 1);
    paint(p);
    if (isolate) p.endLayer();
}

// The overlapsTranslucency flags (R22), by content:
// - fills: the blue (alpha 160), green (77) and white (25) rects overlap each other.
// - gradient: the two gradients do not touch; the translucent corners lie over the clear colour.
// - rounded: the white (140) disc and its translucent (200) stroke overlap, and both overlap the
//   anti-aliased edge of the orange fill.
// - nine-slice: the two frames do not touch; their translucent insides lie over the clear colour.
// - images: no image overlaps another; the translucent texels lie over the clear colour.
// - SDF text: the yellow (160) disc is drawn over the white one's anti-aliased edge.
// - shadows: every shadow lies over the opaque white fill, so each pixel rounds once from an
//   opaque base; where the blurred tails of the offset and rotated shadows meet they stack, but
//   unflagged the scene measured at most 1 on RADV (all modes, formats and scales, 3 runs), so it
//   is held to the within-1 bar.
// - clips: the translucent (200) rounded rect lies over the opaque blue fill only (clips are
//   scissors rounded out to whole pixels, so the fill covers every pixel the clip lets through).
// - polyline: the translucent (200) thin line crosses the zigzag's anti-aliased edges, and the
//   zigzag's joins overlap their own anti-aliased edges.
// - transform and opacity: everything under the 0.6 opacity is translucent and overlaps.
inline std::span<const ParityScene> parityScenes() {
    static constexpr ParityScene kScenes[]{
        {"solid and translucent overlapping fills", &parity_detail::fills, true},
        {"gradient", &parity_detail::gradient, false},
        {"rounded fill and stroke", &parity_detail::rounded, true},
        {"nine-slice", &parity_detail::nineSlice, false},
        {"RGBA8 and R8 images", &parity_detail::images, false},
        {"SDF text", &parity_detail::sdfText, true},
        {"shadows with blur 0 and 6 and one rotated 30 degrees", &parity_detail::shadows, false},
        {"nested fractional clips", &parity_detail::clips, false},
        {"polyline", &parity_detail::polyline, true},
        {"transform and opacity", &parity_detail::transformOpacity, true},
    };
    return kScenes;
}

// The Context case's window: 240 x 160 layout units at dpi scale `scale` (pixel size 240 s x
// 160 s), cleared to the theme background, with a Panel holding a Button, a Label, a Checkbox, a
// Slider, a ProgressBar, a ValueBar and a Counter at rest (no animation in flight). Installs
// wb::text on `ctx` when WB_VK_HAS_TEXT. The window is ctx.windows().back(); the panel (which
// holds every widget) is returned, so a case can give it effects.
inline Panel& buildParityWindow(Context& ctx, float scale) {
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
    return panel;
}

// ---- 3c: effect scenes (Task 7) ----

// An opaque, square-cornered fill over its bounds (no anti-aliased edge for text to overlap).
struct OpaqueBox : Canvas {
    Color fill{40, 44, 52, 255};
    void paintContent(Painter& p) override { p.fillRect(bounds(), fill); }
};

// The text crispness window (R22: real-font text over opaque fills only, so an isolate layer of
// it is within 1 of the plain drawing): 240 x 160 layout units at dpi scale `scale`, cleared to
// the theme background, with an OpaqueBox inset 8 units holding a Column of Labels (letters,
// digits and punctuation) and a Counter. Installs wb::text on `ctx` when WB_VK_HAS_TEXT. Returns
// the box, so a case can give it effects; the window is ctx.windows().back().
inline OpaqueBox& buildParityTextWindow(Context& ctx, float scale) {
#if defined(WB_VK_HAS_TEXT) && WB_VK_HAS_TEXT
    text::install(ctx);
#endif
    Window& w = ctx.createWindow({.size{240, 160}, .dpiScale = scale, .clearBackground = true});
    auto& canvas = w.root().add<Canvas>();
    auto& box = canvas.add<OpaqueBox>();
    box.layout().offsets = {8, 8, 232, 152};
    auto& column = box.add<Column>();
    column.setPadding({6, 6, 6, 6}).setSpacing(2);
    column.layout().offsets = {0, 0, 224, 144};
    column.add<Label>("Score");
    column.add<Label>("The quick brown fox jumps");
    column.add<Label>("over 13 lazy dogs: 42% (ok?)");
    column.add<Label>("WAVY Tj fi ffl @#&");
    auto& counter = column.add<Counter>();
    counter.setSeconds(0);
    counter.setValueImmediate(1234567);
    return box;
}

// What an effect scene's layer holds, inside `r` (layout units): an opaque rounded rect with an
// opaque gradient bar, coverage "glyphs" from the R8 ramp and an RGBA8 image on it, so colour
// effects see colours, edges and translucent texels, and spreads see an alpha with holes.
inline void effectContent(Painter& p, Rect r) {
    p.fillRoundedRect(r, 10, {230, 120, 20, 255});
    p.fillGradient({r.x + 6, r.y + 6, r.w - 12, 14}, {255, 0, 0, 255}, {0, 0, 255, 255}, {0, 255, 0, 255},
                   {255, 255, 0, 255});
    const Rect dst[]{{r.x + 6, r.y + 26, 20, 24}, {r.x + 30, r.y + 26, 12, 24}};
    const Rect uv[]{{0, 0, 1, 1}, {0.25f, 0, 0.5f, 1}};
    p.glyphs(kParityR8, dst, uv, {20, 20, 40, 255});
    p.image(kParityRgba, {r.x + 44, r.y + 40, 16, 16}, {0, 0, 1, 1});
}

// The background of an effect scene: the left half opaque, the right half white stripes 2 units
// wide over the clear colour (so a halo or a backdrop crosses both, and alpha is compared).
inline void effectBackground(Painter& p) {
    p.fillRect({0, 0, kParitySize / 2, kParitySize}, {30, 40, 60, 255});
    for (int x = kParitySize / 2; x < kParitySize; x += 6)
        p.fillRect({static_cast<float>(x), 0, 2, kParitySize}, {255, 255, 255, 255});
}

// How far apart the two renderers may draw an effect scene (Decisions "Crispness and parity"):
// colour effects and deforms within 2, blurred spreads and backdrops within 4.
enum class EffectTolerance : std::uint8_t { Colour, Spread };

struct EffectScene {
    std::string_view name;
    EffectTolerance tolerance = EffectTolerance::Colour;
    Effects fx{};      // a layer over kEffectRect with these effects, or (fx.backdrop) a backdrop
    float time = 0;    // LayerFx::time (Context::time() at paint)
};

inline constexpr Rect kEffectRect{32, 32, 64, 64};

// The scene at `scale` (a target kParitySize * scale square): the background, then a layer over
// kEffectRect holding effectContent; or, for a backdrop, the backdrop over kEffectRect and coverage
// glyphs on it. Without `withEffect`, the same content drawn plain (no layer, no backdrop).
inline void buildEffectScene(const EffectScene& scene, DrawList& dl, float scale, bool withEffect = true) {
    Painter p(dl, scale, parity_detail::kFull);
    effectBackground(p);
    if (scene.fx.backdrop) {
        if (withEffect) p.backdrop(*scene.fx.backdrop, kEffectRect, 12);
        const Rect dst[]{{44, 52, 20, 24}};
        const Rect uv[]{{0, 0, 1, 1}};
        p.glyphs(kParityR8, dst, uv, {255, 255, 255, 255});
        return;
    }
    if (withEffect) p.beginLayer(scene.fx, kEffectRect, 1);
    effectContent(p, kEffectRect);
    if (withEffect) p.endLayer();
    for (DrawLayer& l : dl.layers) l.fx.time = scene.time;
}

// One scene per built-in effect (and the combinations whose order matters). Every backdrop scene
// is drawn with corner radius 12.
inline std::span<const EffectScene> effectScenes() {
    using T = EffectTolerance;
    using CK = ColorEffectKind;
    using DK = DeformKind;
    static const EffectScene kScenes[]{
        {"tint", T::Colour, {.color = ColorEffect{.kind = CK::Tint, .color = {0, 80, 255, 255}, .amount = 0.6f}}},
        {"desaturate", T::Colour, {.color = ColorEffect{.kind = CK::Desaturate, .amount = 0.8f}}},
        {"dissolve", T::Colour,
         {.color = ColorEffect{.kind = CK::Dissolve, .color = {255, 220, 0, 255}, .amount = 0.45f, .seed = 7}}},
        {"shine mid-pass", T::Colour,
         {.color = ColorEffect{
              .kind = CK::Shine, .color = {255, 255, 255, 200}, .angle = 30, .width = 24, .speed = 1}},
         0.45f},
        {"shine held", T::Colour,
         {.color = ColorEffect{.kind = CK::Shine,
                               .color = {255, 240, 160, 255},
                               .amount = 0.3f,
                               .angle = -20,
                               .width = 16,
                               .speed = 0}}},
        {"wobble", T::Colour,
         {.deform = DeformEffect{.kind = DK::Wobble, .amplitude = 4, .frequency = 1.5f, .speed = 1}}, 0.3f},
        {"ripple", T::Colour,
         {.deform = DeformEffect{.kind = DK::Ripple, .amplitude = 5, .frequency = 1, .speed = 0, .phase = 0.25f}}},
        {"scale pulse", T::Colour,
         {.deform = DeformEffect{.kind = DK::ScalePulse, .amplitude = 20, .speed = 0, .phase = 0.25f}}},
        {"glow", T::Spread, {.spread = SpreadEffect{.color = {80, 255, 120, 255}, .radius = 8}}},
        {"strong glow", T::Spread,
         {.spread = SpreadEffect{.color = {255, 80, 200, 255}, .radius = 5, .strength = 2.5f}}},
        {"outline", T::Spread,
         {.spread = SpreadEffect{.kind = SpreadKind::Outline, .color = {255, 0, 0, 255}, .radius = 3}}},
        {"drop shadow", T::Spread,
         {.spread = SpreadEffect{
              .kind = SpreadKind::DropShadow, .color = {0, 0, 0, 200}, .radius = 4, .offset = {5, 6}}}},
        {"glow under dissolve", T::Spread,
         {.spread = SpreadEffect{.color = {0, 200, 255, 255}, .radius = 6},
          .color = ColorEffect{.kind = CK::Dissolve, .amount = 0.3f, .seed = 3}}},
        {"glow under a wobble", T::Spread,
         {.spread = SpreadEffect{.color = {255, 255, 255, 255}, .radius = 6},
          .deform = DeformEffect{.kind = DK::Wobble, .amplitude = 3, .speed = 0, .phase = 0.2f}}},
        {"backdrop", T::Spread, {.backdrop = BackdropBlur{.radius = 8}}},
        {"tinted backdrop", T::Spread, {.backdrop = BackdropBlur{.radius = 5, .tint = {20, 40, 200, 90}}}},
    };
    return kScenes;
}

// Clipped and nested layers, each painted once plain and once through its layers; no group
// opacity, so the two must agree (R22: within 1 without overlapping translucency).
struct LayerScene {
    std::string_view name;
    void (*paint)(Painter&, bool layered);
    bool overlapsTranslucency = false;

    void build(DrawList& dl, float scale = 1, bool layered = false) const {
        Painter p(dl, scale, parity_detail::kFull);
        paint(p, layered);
    }
};

namespace parity_detail {

// Opaque content with anti-aliased edges inside `r`: a rounded rect, a rotated square and glyphs
// over an opaque bar. No translucent draw overlaps another.
inline void opaqueContent(Painter& p, Rect r, Color c) {
    p.fillRoundedRect(r, 9, c);
    const Vec2 centre{r.x + r.w * 0.7f, r.y + r.h * 0.35f};
    p.pushTransform(about(centre, Affine2::rotation(25)));
    p.fillRect({centre.x - 8, centre.y - 8, 16, 16}, {250, 250, 240, 255});
    p.popTransform();
    p.fillRect({r.x + 4, r.y + r.h - 22, r.w - 8, 16}, {245, 245, 245, 255});
    const Rect dst[]{{r.x + 6, r.y + r.h - 20, 10, 12}, {r.x + 18, r.y + r.h - 20, 10, 12}};
    const Rect uv[]{{0, 0, 1, 1}, {0.25f, 0, 0.5f, 1}};
    p.glyphs(kParityR8, dst, uv, {20, 20, 40, 255});
}

inline void layerInClip(Painter& p, bool layered) {
    p.fillRect(kFull, {30, 40, 60, 255});
    p.pushClip({10.5f, 12.25f, 90.3f, 80.7f});
    if (layered) p.beginLayer(Effects{.isolate = true}, {4, 4, 120, 120}, 1);
    opaqueContent(p, {4, 4, 120, 120}, {40, 90, 200, 255});
    if (layered) p.endLayer();
    p.popClip();
}

inline void clipInLayer(Painter& p, bool layered) {
    p.fillRect(kFull, {30, 40, 60, 255});
    if (layered) p.beginLayer(Effects{.isolate = true}, {8.5f, 8.5f, 110, 110}, 1);
    p.fillRect({8.5f, 8.5f, 110, 110}, {200, 60, 40, 255});
    p.pushClip({20.25f, 18.75f, 70.5f, 60.4f});
    opaqueContent(p, {14, 14, 96, 90}, {40, 160, 90, 255});
    p.popClip();
    if (layered) p.endLayer();
}

inline void nestedThree(Painter& p, bool layered) {
    p.fillRect(kFull, {30, 40, 60, 255});
    if (layered) p.beginLayer(Effects{.isolate = true}, {6, 6, 116, 116}, 1);
    p.fillRoundedRect({6, 6, 116, 116}, 14, {40, 90, 200, 255});
    if (layered) p.beginLayer(Effects{.isolate = true}, {20.5f, 18.25f, 80, 70}, 2);
    opaqueContent(p, {20.5f, 18.25f, 80, 70}, {220, 60, 40, 255});
    p.pushClip({30, 30, 40, 30});
    if (layered) p.beginLayer(Effects{.isolate = true}, {30, 30, 60, 60}, 3);
    p.fillRoundedRect({26.5f, 26.5f, 50, 40}, 8, {250, 200, 40, 255});
    if (layered) p.endLayer();
    p.popClip();
    if (layered) p.endLayer();
    if (layered) p.endLayer();
}

inline void rotatedLayer(Painter& p, bool layered) {
    p.fillRect(kFull, {30, 40, 60, 255});
    p.pushTransform(about({64, 64}, Affine2::rotation(20) * Affine2::scaling({1.1f, 1.1f})));
    if (layered) p.beginLayer(Effects{.isolate = true}, {24, 24, 80, 80}, 1);
    opaqueContent(p, {24, 24, 80, 80}, {40, 160, 90, 255});
    if (layered) p.endLayer();
    p.popTransform();
}

inline void offscreenAndSiblings(Painter& p, bool layered) {
    p.fillRect(kFull, {30, 40, 60, 255});
    if (layered) p.beginLayer(Effects{.isolate = true}, {-30, -20, 90, 70}, 1);
    opaqueContent(p, {-30, -20, 90, 70}, {200, 60, 40, 255});
    if (layered) p.endLayer();
    if (layered) p.beginLayer(Effects{.isolate = true}, {70.3f, 60.6f, 80, 80}, 2);
    opaqueContent(p, {70.3f, 60.6f, 80, 80}, {40, 90, 200, 255});
    if (layered) p.endLayer();
    // A translucent shape over the opaque background only, inside a layer of its own.
    if (layered) p.beginLayer(Effects{.isolate = true}, {8, 80, 50, 40}, 3);
    p.fillRoundedRect({8.5f, 80.5f, 49, 39}, 10, {255, 255, 255, 120});
    if (layered) p.endLayer();
}

}  // namespace parity_detail

inline std::span<const LayerScene> layerScenes() {
    static constexpr LayerScene kScenes[]{
        {"an isolate layer in a fractional clip", &parity_detail::layerInClip},
        {"a fractional clip in an isolate layer", &parity_detail::clipInLayer},
        {"three nested layers, the innermost clipped", &parity_detail::nestedThree},
        {"a layer under a rotation and a scale", &parity_detail::rotatedLayer},
        {"a layer partly off the target and fractional siblings", &parity_detail::offscreenAndSiblings},
    };
    return kScenes;
}

// ---- The reference effect screen (plan, "Performance budget") as a Context window ----

// Fills its bounds with a rounded rect of `fill`.
struct EffectTile : Canvas {
    Color fill{90, 140, 220, 255};
    void paintContent(Painter& p) override { p.fillRoundedRect(bounds(), 8, fill); }
};

// Vertical white stripes on a dark ground: something for the backdrop to blur.
struct StripedCanvas : Canvas {
    void paintContent(Painter& p) override {
        const Rect b = bounds();
        p.fillRect(b, {25, 30, 45, 255});
        for (float x = b.x; x < b.x + b.w; x += 8) p.fillRect({x, b.y, 3, b.h}, {230, 230, 230, 255});
    }
};

struct EffectScreen {
    Window* window = nullptr;
    std::array<EffectTile*, 12> tiles{};
};

// The plan's reference effect screen: 12 labelled tiles, 4 with glow, 2 with shine, 2 with
// wobble, 1 with backdrop, 1 with dissolve and 2 isolated, on a striped 480 x 300 window at dpi
// scale `scale`, every one animating (shine and wobble through Context::time(), the others through
// animateEffectScreen). Installs wb::text on `ctx` when WB_VK_HAS_TEXT.
inline EffectScreen buildEffectScreen(Context& ctx, float scale) {
#if defined(WB_VK_HAS_TEXT) && WB_VK_HAS_TEXT
    text::install(ctx);
#endif
    EffectScreen s;
    s.window = &ctx.createWindow({.size{480, 300}, .dpiScale = scale, .clearBackground = true});
    auto& canvas = s.window->root().add<StripedCanvas>();
    for (std::size_t i = 0; i < s.tiles.size(); ++i) {
        auto& t = canvas.add<EffectTile>();
        const float x = 16 + static_cast<float>(i % 4) * 116, y = 16 + static_cast<float>(i / 4) * 94;
        t.layout().offsets = {x, y, x + 96, y + 70};
        t.add<Label>("Effect");
        s.tiles[i] = &t;
    }
    s.tiles[4]->setEffects(Effects{.color = ColorEffect{.kind = ColorEffectKind::Shine, .speed = 1}});
    s.tiles[5]->setEffects(Effects{.color = ColorEffect{.kind = ColorEffectKind::Shine, .color = {255, 230, 120, 200},
                                                        .angle = -15, .width = 18, .speed = 0.6f}});
    s.tiles[6]->setEffects(Effects{.deform = DeformEffect{.kind = DeformKind::Wobble}});
    s.tiles[7]->setEffects(Effects{.deform = DeformEffect{.kind = DeformKind::Wobble, .amplitude = 3, .speed = 0.7f}});
    s.tiles[8]->fill = {255, 255, 255, 40};
    s.tiles[8]->setEffects(Effects{.backdrop = BackdropBlur{.radius = 10, .tint = {0, 0, 0, 40}}});
    s.tiles[10]->fill = {200, 90, 60, 255};
    s.tiles[11]->fill = {60, 200, 120, 255};
    return s;
}

// The effect screen's parameters at time `t` (seconds): glow radii, the dissolve amount and the
// isolated tiles' opacity, set before painting the frame for `t`.
inline void animateEffectScreen(EffectScreen& s, double t) {
    const auto wave = [t](double period, double phase) {
        return static_cast<float>(0.5 + 0.5 * std::sin(2 * 3.14159265358979 * (t / period + phase)));
    };
    const Color glows[]{{255, 255, 255, 255}, {80, 255, 120, 255}, {255, 80, 200, 255}, {255, 200, 40, 255}};
    for (std::size_t i = 0; i < 4; ++i)
        s.tiles[i]->setEffects(Effects{
            .spread = SpreadEffect{.color = glows[i], .radius = 4 + 6 * wave(2, 0.2 * static_cast<double>(i))}});
    s.tiles[9]->setEffects(Effects{.color = ColorEffect{.kind = ColorEffectKind::Dissolve, .color = {255, 120, 0, 255},
                                                        .amount = 0.2f + 0.5f * wave(3, 0), .seed = 11}});
    s.tiles[10]->setEffects(Effects{.isolate = true});
    s.tiles[10]->setOpacity(0.4f + 0.5f * wave(2.5, 0));
    s.tiles[11]->setEffects(Effects{.isolate = true});
    s.tiles[11]->setOpacity(0.4f + 0.5f * wave(2.5, 0.5));
}

// ---- 3d: skin scenes (Task 10) ----

// The skin atlas, 64 x 32 RGBA8 (straight alpha), every texel outside the three regions opaque red
// (an atlas neighbour that must never show):
// - frame A at {2, 2, 24, 24}: a 6-texel opaque border of distinct colours round a translucent
//   inside;
// - frame B at {28, 2, 24, 24}: opaque throughout, other colours (the cross-fade's other image);
// - a mark at {54, 2, 8, 8}: a near-white disc, opaque inside, half covered on its rim, clear
//   outside.
inline constexpr TextureId kParitySkinAtlas{5};
inline constexpr Size kSkinAtlasSize{64, 32};
inline constexpr Rect kSkinFrameA{2, 2, 24, 24};
inline constexpr Rect kSkinFrameB{28, 2, 24, 24};
inline constexpr Rect kSkinMark{54, 2, 8, 8};

inline void createSkinParityTextures(RendererBackend& r) {
    constexpr int w = 64, h = 32;
    std::vector<std::byte> px(std::size_t{w} * h * 4);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int c[4]{255, 0, 0, 255};
            if (x >= 2 && x < 26 && y >= 2 && y < 26) {
                const int u = x - 2, v = y - 2;
                const bool border = u < 6 || v < 6 || u >= 18 || v >= 18;
                c[0] = 20 + 9 * u;
                c[1] = 30 + 8 * v;
                c[2] = 220 - 6 * u;
                c[3] = border ? 255 : 120 + 2 * (u + v);
            } else if (x >= 28 && x < 52 && y >= 2 && y < 26) {
                const int u = x - 28, v = y - 2;
                c[0] = 240 - 8 * u;
                c[1] = 200 - 5 * v;
                c[2] = 40 + 4 * (u + v);
                c[3] = 255;
            } else if (x >= 54 && x < 62 && y >= 2 && y < 10) {
                const float dx = static_cast<float>(x - 54) + 0.5f - 4, dy = static_cast<float>(y - 2) + 0.5f - 4;
                const float d2 = dx * dx + dy * dy;
                c[0] = 250;
                c[1] = 250;
                c[2] = 240;
                c[3] = d2 <= 6.25f ? 255 : (d2 <= 12.5f ? 128 : 0);
            }
            const std::size_t i = (static_cast<std::size_t>(y) * w + static_cast<std::size_t>(x)) * 4;
            for (std::size_t k = 0; k < 4; ++k) px[i + k] = static_cast<std::byte>(c[k]);
        }
    }
    r.createTexture(kParitySkinAtlas, {w, h, PixelFormat::RGBA8}, px);
}

// The skin scenes are built by hand: each mirrors the Painter calls of the skin paint helpers
// (src/core/skin_paint.cpp: detail::paintSkinOrFill for skins, revealed fills and cross-fades,
// detail::paintMark for marks), without a Context.
namespace parity_detail {

// A region of the skin atlas as a skin draws it (the paint helpers' Painter::nineSlice call).
inline NineSliceDraw skinOf(Rect region, Insets slice, float density = 1, Color tint = {255, 255, 255, 255},
                            TextureFilter filter = TextureFilter::Linear) {
    return {kParitySkinAtlas, kSkinAtlasSize, region, slice, density, tint, filter};
}

// Frame A and B at `density`: at its natural size (whole pixels at every scale), stretched,
// narrow and tall, and smaller than its slices.
inline void nineSlicesAt(Painter& p, float density) {
    const NineSliceDraw a = skinOf(kSkinFrameA, {6, 6, 6, 6}, density);
    const float n = 24 / density;
    p.nineSlice({4, 4, n, n}, a);
    p.nineSlice({40.5f, 6.25f, 80.3f, 50.5f}, a);
    p.nineSlice({8.75f, 70.5f, 26, 50}, a);
    p.nineSlice({44, 66, 7.5f, 6.25f}, a);
    p.nineSlice({64.4f, 64.6f, 58, 58}, skinOf(kSkinFrameB, {5, 4, 7, 3}, density));
}
template <int TwiceDensity>
void nineSlicesAtDensity(Painter& p) {
    nineSlicesAt(p, static_cast<float>(TwiceDensity) / 2);
}

// Marks: the mark region stretched over square boxes (a checkbox's tick), one at a mix.
inline void marks(Painter& p) {
    const Color tint{255, 220, 120, 255};
    p.nineSlice({6, 6, 16, 16}, skinOf(kSkinMark, {}, 1, tint));
    p.nineSlice({30.5f, 8.25f, 13.5f, 13.5f}, skinOf(kSkinMark, {}, 1, tint));
    p.nineSlice({52, 4, 40, 40}, skinOf(kSkinMark, {}, 1, {120, 255, 200, 255}));
    p.nineSlice({100.3f, 10.7f, 9, 9}, skinOf(kSkinMark, {}, 2));
    p.nineSlice({10, 60, 60, 60}, skinOf(kSkinMark, {}, 1, {255, 255, 255, 180}));
}

// Revealed fills (SkinFit::Reveal): the skin over the whole box, clipped to the fill's extent.
inline void revealedFills(Painter& p) {
    const NineSliceDraw a = skinOf(kSkinFrameA, {6, 6, 6, 6});
    const NineSliceDraw b = skinOf(kSkinFrameB, {4, 4, 4, 4});
    const auto reveal = [&p](Rect box, Rect span, const NineSliceDraw& d) {
        p.pushClip(span);
        p.nineSlice(box, d);
        p.popClip();
    };
    reveal({8, 10, 112, 18}, {8, 10, 70.4f, 18}, a);
    reveal({8, 40, 112, 18}, {8, 40, 33.3f, 18}, b);
    reveal({20, 64, 22, 60}, {20, 82.4f, 22, 41.6f}, a);
    reveal({60.5f, 70.25f, 60, 20.5f}, {60.5f, 70.25f, 59.9f, 20.5f}, b);
}

// A skin sampled nearest: at its natural size, magnified by fractions and minified.
inline void nearestSkin(Painter& p) {
    const TextureFilter n = TextureFilter::Nearest;
    p.nineSlice({6, 6, 24, 24}, skinOf(kSkinFrameA, {6, 6, 6, 6}, 1, {255, 255, 255, 255}, n));
    p.nineSlice({36.5f, 4.25f, 85.3f, 57.7f}, skinOf(kSkinFrameB, {6, 6, 6, 6}, 1, {255, 255, 255, 255}, n));
    p.nineSlice({6, 70, 40, 52}, skinOf(kSkinFrameA, {3, 6, 9, 2}, 1, {255, 255, 255, 255}, n));
    p.nineSlice({60, 70, 16, 16}, skinOf(kSkinFrameA, {6, 6, 6, 6}, 1.5f, {255, 255, 255, 255}, n));
    p.nineSlice({84.2f, 72.6f, 37, 37}, skinOf(kSkinMark, {}, 1, {255, 255, 255, 255}, n));
}

// Tints (Style::skinTint, markTint): opaque and translucent, over the clear colour and over
// another skin.
inline void tints(Painter& p) {
    p.nineSlice({4, 4, 56, 56}, skinOf(kSkinFrameA, {6, 6, 6, 6}, 1, {255, 128, 64, 255}));
    p.nineSlice({64, 8, 60, 50}, skinOf(kSkinFrameB, {6, 6, 6, 6}, 1, {128, 255, 255, 200}));
    p.nineSlice({10, 70, 40, 40}, skinOf(kSkinMark, {}, 1, {0, 255, 128, 128}));
    p.nineSlice({60, 66, 60, 56}, skinOf(kSkinFrameB, {6, 6, 6, 6}, 1.5f));
    p.nineSlice({70.5f, 74.5f, 40, 40}, skinOf(kSkinFrameA, {6, 6, 6, 6}, 1, {255, 255, 255, 96}));
}

// A cross-fade at 0.5, as paintSkinOrFill draws it: the outgoing skin at full opacity, then the
// incoming one over it with its tint's alpha halved (128).
inline void crossFade(Painter& p) {
    const auto fade = [&p](Rect box, float density) {
        p.nineSlice(box, skinOf(kSkinFrameB, {6, 6, 6, 6}, density));
        p.nineSlice(box, skinOf(kSkinFrameA, {6, 6, 6, 6}, density, {255, 255, 255, 128}));
    };
    fade({4, 4, 24, 24}, 1);
    fade({34.5f, 6.5f, 88, 54}, 1);
    fade({8, 68, 16, 16}, 1.5f);
    fade({40.25f, 66.75f, 80, 56}, 2);
}

}  // namespace parity_detail

// The skin scenes (Decisions "Crispness and parity": skins are content, within 1 between the
// renderers): every one samples kParitySkinAtlas, so atlas neighbours are opaque red throughout.
inline std::span<const ParityScene> skinParityScenes() {
    static constexpr ParityScene kScenes[]{
        {"nine-slices at density 1", &parity_detail::nineSlicesAtDensity<2>},
        {"nine-slices at density 1.5", &parity_detail::nineSlicesAtDensity<3>},
        {"nine-slices at density 2", &parity_detail::nineSlicesAtDensity<4>},
        {"nine-slices at density 3", &parity_detail::nineSlicesAtDensity<6>},
        {"marks", &parity_detail::marks},
        {"revealed fills", &parity_detail::revealedFills},
        {"a nearest skin", &parity_detail::nearestSkin},
        {"tints", &parity_detail::tints},
        {"a cross-fade at 0.5", &parity_detail::crossFade},
    };
    return kScenes;
}

// ---- 3e: button prompts and touch controls (Task 10) ----

// The game input window of tests/common/game_input_window.hpp at dpi scale `scale` (240 x 160
// layout units): a prompt for each family (Xbox, PlayStation, Nintendo and the generic pad's
// built-in glyphs, and a keycap) and a TouchControls layer with a held VirtualStick (knob off
// centre) and a pressed TouchButton. Installs wb::text on `ctx` when WB_VK_HAS_TEXT. The window
// is ctx.windows().back().
inline ::wb::test::GameInputWindow buildParityGameInputWindow(Context& ctx, float scale) {
#if defined(WB_VK_HAS_TEXT) && WB_VK_HAS_TEXT
    text::install(ctx);
#endif
    return ::wb::test::buildGameInputWindow(ctx, scale);
}

// ---- 3f: the HUD (Task 8) ----

// The HUD window of tests/common/hud_window.hpp at dpi scale `scale` (320 x 200 layout units): a
// Circle minimap over a checkerboard map with 3 markers (one clamped), a compass with 2 markers,
// a WorldAnchorLayer with 2 Labels on screen and an Edge Label at the right edge, and a
// TransientLayer with 3 numbers and 1 text at fixed ages. Installs wb::text on `ctx` when
// WB_VK_HAS_TEXT. The window is ctx.windows().back().
inline ::wb::test::HudWindow buildParityHudWindow(Context& ctx, float scale) {
#if defined(WB_VK_HAS_TEXT) && WB_VK_HAS_TEXT
    text::install(ctx);
#endif
    return ::wb::test::buildHudWindow(ctx, scale);
}

}  // namespace wb::vulkan::test
