#pragma once
// The HUD window (Layer 3f) that the GPU parity cases draw: a minimap, a compass, world anchors
// with an edge indicator and live transients, all on core widgets. The SDL3 GPU suite
// (test_gpu_hud.cpp) and the Vulkan parity suite (parity_scenes.hpp, test_vk_hud_parity.cpp) both
// build it. The caller installs wb::text when it has it.
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include "widgetbox/context.hpp"
#include "widgetbox/hud.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widgets.hpp"

namespace wb::test {

// The HUD's checkerboard map: kHudMapSize square RGBA8, opaque cells of kHudMapCell texels
// alternating between two colours that also vary across the texture (so a sampling offset of
// any size shows at a cell edge).
inline constexpr int kHudMapSize = 64;
inline constexpr int kHudMapCell = 8;

inline std::vector<std::byte> hudMapPixels() {
    std::vector<std::byte> px(static_cast<std::size_t>(kHudMapSize) * kHudMapSize * 4);
    for (int y = 0; y < kHudMapSize; ++y) {
        for (int x = 0; x < kHudMapSize; ++x) {
            const bool dark = ((x / kHudMapCell) + (y / kHudMapCell)) % 2 == 0;
            const std::size_t i = (static_cast<std::size_t>(y) * kHudMapSize + static_cast<std::size_t>(x)) * 4;
            px[i + 0] = static_cast<std::byte>(dark ? 30 + x : 200 - x);
            px[i + 1] = static_cast<std::byte>(dark ? 40 + 2 * y : 230 - y);
            px[i + 2] = static_cast<std::byte>(dark ? 120 : 60 + x + y);
            px[i + 3] = std::byte{255};
        }
    }
    return px;
}

// The checkerboard map created on `ctx`.
inline TextureId createHudMap(Context& ctx) {
    const std::vector<std::byte> px = hudMapPixels();
    return ctx.createTexture({kHudMapSize, kHudMapSize, PixelFormat::RGBA8}, px);
}

// The HUD's fixed projector: x and y in window layout units of a 320 x 200 window, z the
// distance (in front of the camera when positive).
inline std::optional<Projection> hudProject(Vec3 p) {
    return Projection{{p.x / 320, p.y / 200}, p.z <= 0, p.z < 0 ? -p.z : p.z};
}

// What buildHudWindow made.
struct HudWindow {
    Window* window = nullptr;
    Canvas* content = nullptr;  // holds everything below
    TextureId map = TextureId::Invalid;
    Minimap* minimap = nullptr;
    Compass* compass = nullptr;
    WorldAnchorLayer* anchors = nullptr;
    Label* edge = nullptr;  // the Edge anchor, at the right edge
    TransientLayer* transients = nullptr;
};

// 320 x 200 layout units at dpi scale `scale` (pixel size 320 s x 200 s), cleared to the theme
// background, inside a Canvas:
// - a Circle Minimap (96 x 96, bottom left) of the checkerboard map over world (0, 0, 256, 256),
//   centred on (128, 128) at heading 30, range 64, with 3 markers: one with a heading, one
//   plain, one far outside the range (clamped to the edge);
// - a Compass (240 x 28, top centre) at heading 350 with 2 markers (one outside the field of
//   view, clamped);
// - a WorldAnchorLayer (the whole window) with hudProject, holding 2 Labels on screen and an
//   Offscreen::Edge Label whose target lies right of the window;
// - a TransientLayer (the whole window) with 3 numbers and 1 text: two spawned 0.375 s and two
//   0.25 s before it returns, so every pop has finished (popSeconds 0.12) and none fades yet
//   (fadeFrom 0.6 of 0.9 s). Every dt is a binary fraction, so the ages are exact.
inline HudWindow buildHudWindow(Context& ctx, float scale) {
    HudWindow h;
    h.window = &ctx.createWindow({.size{320, 200}, .dpiScale = scale, .clearBackground = true});
    auto& canvas = h.window->root().add<Canvas>();
    h.content = &canvas.add<Canvas>();
    h.content->layout().anchors = {0, 0, 1, 1};

    h.map = createHudMap(ctx);
    h.minimap = &h.content->add<Minimap>();
    h.minimap->layout().offsets = {8, 96, 104, 192};
    h.minimap->setMap(h.map, {0, 0, 256, 256}).setView({128, 128}, 30).setRange(64);
    h.minimap->addMarker({.world{150, 100}, .size{8, 8}, .tint{255, 255, 255, 255}, .heading = 45});
    h.minimap->addMarker({.world{100, 150}, .size{6, 6}, .tint{120, 255, 120, 255}});
    h.minimap->addMarker({.world{400, 128}, .size{8, 8}, .tint{255, 160, 160, 255}, .clampToEdge = true});

    h.compass = &h.content->add<Compass>();
    h.compass->layout().offsets = {40, 6, 280, 34};
    h.compass->setHeading(350);
    h.compass->addMarker({.bearing = 20, .tint{255, 220, 120, 255}});
    h.compass->addMarker({.bearing = 200, .tint{120, 200, 255, 255}, .clampToEdge = true});

    h.anchors = &h.content->add<WorldAnchorLayer>();
    h.anchors->layout().anchors = {0, 0, 1, 1};
    h.anchors->setProjector(&hudProject);
    h.anchors->addAnchored<Label>({.position{160, 110, 5}}, "Base");
    h.anchors->addAnchored<Label>({.position{236, 150, 30}}, "Gate");
    h.edge = &h.anchors->addAnchored<Label>({.position{520, 90, 12}, .offscreen = Offscreen::Edge}, "Far");

    h.transients = &h.content->add<TransientLayer>();
    h.transients->layout().anchors = {0, 0, 1, 1};

    ctx.update(0);
    h.anchors->reproject();
    h.transients->spawnNumber(Vec2{150, 70}, 125);
    h.transients->spawnText(Vec2{200, 80}, "Crit");
    ctx.update(0.125f);
    h.transients->spawnNumber(Vec2{250, 110}, -40);
    h.transients->spawnNumber(Vec2{120, 130}, 7);
    ctx.update(0.25f);
    return h;
}

// ---- The crispness case ----
// At scale 2 a Rect Minimap at heading 0 must sample its map 1:1: it is compared with
// Painter::image of the same texture region, clipped to the same rect (MapReference), kCrispShift
// pixels to its right. Both are kCrispSize units square (48 pixels) with their tops at kCrispAt;
// range kCrispRange over half the size gives 0.5 units (one pixel) per world unit, and the map's
// 64 world units are its 64 texels. The view centre keeps the map over the whole content box.
inline constexpr float kCrispScale = 2;
inline constexpr Size kCrispWindow{72, 40};      // layout units: 144 x 80 pixels
inline constexpr int kCrispPixelW = 144, kCrispPixelH = 80;
inline constexpr float kCrispAt = 8, kCrispSize = 24, kCrispRefX = 40;  // units
inline constexpr int kCrispShift = 64;           // pixels from the minimap to the reference
inline constexpr float kCrispRange = 24;
inline constexpr Vec2 kCrispCentre{30, 34};
inline constexpr float kCrispK = 0.5f;           // layout units per world unit
// The interior compared, in pixels of the minimap: 2 px inside its 48 px rect at (16, 16).
inline constexpr int kCrispInteriorLo = 18, kCrispInteriorHi = 62;

// Draws `map` over the world rect a Minimap at heading 0 maps it to, clipped to its bounds. The
// map spans `mapBounds` of the world, viewed at `centre` with `k` layout units per world unit.
struct MapReference : Widget {
    TextureId map = TextureId::Invalid;
    Rect mapBounds{};
    Vec2 centre{};
    float k = 1;
    void paintContent(Painter& p) override {
        const Rect b = bounds();
        const Vec2 c = b.center();
        p.pushClip(b);
        p.image(map,
                {c.x + k * (mapBounds.x - centre.x), c.y + k * (mapBounds.y - centre.y), k * mapBounds.w,
                 k * mapBounds.h},
                {0, 0, 1, 1});
        p.popClip();
    }
};

// The crispness window on `ctx` (kCrispWindow at kCrispScale, cleared): sets a theme whose
// Minimap has no padding, border or background and an invisible player arrow, so only the map
// draws inside its content box (its bounds); then the Rect minimap and its MapReference over the
// checkerboard map. Laid out (ctx.update(0)).
inline Window& buildCrispnessWindow(Context& ctx) {
    auto theme = std::make_shared<Theme>(ctx.theme());
    theme->rule({"Minimap"}, {.background = Color{0, 0, 0, 0},
                              .border = Color{0, 0, 0, 0},
                              .borderWidth = 0.f,
                              .padding = Insets::all(0)});
    theme->rule({"Minimap", "", {}, "player"}, {.background = Color{0, 0, 0, 0}});
    ctx.setTheme(theme);
    Window& w = ctx.createWindow({.size = kCrispWindow, .dpiScale = kCrispScale, .clearBackground = true});
    auto& canvas = w.root().add<Canvas>();
    const TextureId map = createHudMap(ctx);
    const Rect world{0, 0, kHudMapSize, kHudMapSize};
    auto& mini = canvas.add<Minimap>();
    mini.layout().offsets = {kCrispAt, kCrispAt, kCrispAt + kCrispSize, kCrispAt + kCrispSize};
    mini.setShape(MinimapShape::Rect).setMap(map, world).setView(kCrispCentre, 0).setRange(kCrispRange);
    auto& ref = canvas.add<MapReference>();
    ref.layout().offsets = {kCrispRefX, kCrispAt, kCrispRefX + kCrispSize, kCrispAt + kCrispSize};
    ref.map = map;
    ref.mapBounds = world;
    ref.centre = kCrispCentre;
    ref.k = kCrispK;
    ctx.update(0);
    return w;
}

}  // namespace wb::test
