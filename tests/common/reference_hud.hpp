#pragma once
// The spec's reference HUD (Layer 3f, section 8): the scene the steady-state tests
// (test_reference_hud.cpp, test_alloc_world_hud.cpp) and the HUD benchmark (hud_bench.cpp) run.
// A 1280 x 720 window holds
// - 2 ValueBars (health, changed every 10 frames; stamina, steady);
// - a Counter, counting every 30 frames;
// - a Circle Minimap with 12 markers, 4 of them moving every frame, following the camera;
// - a Compass with 6 markers, its heading turning 1 degree a frame with the camera;
// - a WorldAnchorLayer with 20 anchors (14 Label name plates, 4 of them Offscreen::Edge, and 6
//   small ValueBars) under a perspective camera orbiting the scene 1 degree a frame;
// - a TransientLayer (capacity 128) spawning 2 world numbers a frame that live 0.9 s, so about
//   100 are live at 60 frames a second;
// - a TouchControls with a VirtualStick and two TouchButtons, the input family Touch.
// The 16 Hide anchors sit in a cluster the camera always sees, so in steady state no anchor
// shows or hides (which would lay out again); the 4 Edge anchors lie outside the orbit, so they
// move between on screen, the edge and behind the camera. ReferenceHud::step does the host's
// work for a frame; the caller then runs update, prepareFrame and render.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include "hud_window.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/hud.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/touch_controls.hpp"
#include "widgetbox/widgets.hpp"

namespace wb::test {

// The orbiting camera: at kOrbitRadius from the scene's centre, kHeight above it, looking at
// kLookAt, with a vertical field of view of 60 degrees over the window's 16:9.
struct ReferenceCamera {
    static constexpr float kOrbitRadius = 30, kHeight = 8, kTanHalfFov = 0.57735027f, kAspect = 1280.f / 720.f;
    static constexpr Vec3 kLookAt{0, 1, 0};
    float angleDegrees = 0;  // the camera at (R sin a, kHeight, R cos a)

    Vec3 position() const {
        const float a = angleDegrees * 3.14159265f / 180;
        return {kOrbitRadius * std::sin(a), kHeight, kOrbitRadius * std::cos(a)};
    }
    // Degrees clockwise from north (-z) that the camera looks along.
    float heading() const {
        const float h = std::fmod(360 - std::fmod(angleDegrees, 360.f), 360.f);
        return h < 0 ? h + 360 : h;
    }
    std::optional<Projection> project(Vec3 p) const {
        const Vec3 c = position();
        Vec3 f{kLookAt.x - c.x, kLookAt.y - c.y, kLookAt.z - c.z};
        const float fl = std::sqrt(f.x * f.x + f.y * f.y + f.z * f.z);
        f = {f.x / fl, f.y / fl, f.z / fl};
        // right = forward x up (0, 1, 0); up' = right x forward.
        Vec3 r{-f.z, 0, f.x};
        const float rl = std::sqrt(r.x * r.x + r.z * r.z);
        r = {r.x / rl, 0, r.z / rl};
        const Vec3 u{r.y * f.z - r.z * f.y, r.z * f.x - r.x * f.z, r.x * f.y - r.y * f.x};
        const Vec3 d{p.x - c.x, p.y - c.y, p.z - c.z};
        const float x = d.x * r.x + d.y * r.y + d.z * r.z;
        const float y = d.x * u.x + d.y * u.y + d.z * u.z;
        const float z = d.x * f.x + d.y * f.y + d.z * f.z;
        const float w = std::max(std::abs(z), 1e-4f);
        return Projection{{x / (w * kTanHalfFov * kAspect) * 0.5f + 0.5f, 0.5f - y / (w * kTanHalfFov) * 0.5f},
                          z <= 0, std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z)};
    }
};

struct ReferenceHud {
    static constexpr int kWarmUpFrames = 30, kMeasuredFrames = 120;  // 3a's convention
    // One orbit: the scene's period, after which every string and glyph size it shows has been
    // shaped once.
    static constexpr int kCycleFrames = 360;
    static constexpr std::size_t kPlates = 14, kEdgePlates = 4, kAnchorBars = 6, kMarkers = 12,
                                 kMovingMarkers = 4, kCompassMarkers = 6, kTransientCapacity = 128;

    Window* window = nullptr;
    Canvas* canvas = nullptr;  // holds everything below
    ValueBar* health = nullptr;
    ValueBar* stamina = nullptr;
    Counter* score = nullptr;
    Minimap* minimap = nullptr;
    std::array<MarkerId, kMarkers> markers{};
    Compass* compass = nullptr;
    WorldAnchorLayer* anchors = nullptr;
    std::array<Widget*, kPlates - kEdgePlates + kAnchorBars> hideAnchors{};  // the cluster
    std::array<Widget*, kEdgePlates> edgeAnchors{};
    std::array<Vec3, kAnchorBars> barPositions{};  // where the transients spawn
    TransientLayer* transients = nullptr;
    TransientKindId damage{};
    TouchControls* touch = nullptr;
    VirtualStick* stick = nullptr;
    TouchButton* buttonA = nullptr;
    TouchButton* buttonB = nullptr;
    std::unique_ptr<ReferenceCamera> camera;  // the projectors read it
    int frame = 0;
    double seconds = 0;

    // The host's work for one frame of dt seconds: the camera orbits 1 degree, the minimap
    // follows it and its 4 moving markers move, the compass turns, every 10th frame the health
    // bar changes and every 30th the counter counts, 2 numbers spawn; then both layers reproject.
    void step(float dt) {
        ++frame;
        seconds += dt;
        camera->angleDegrees = std::fmod(camera->angleDegrees + 1, 360.f);
        const Vec3 c = camera->position();
        const float heading = camera->heading();
        minimap->setView({c.x, c.z}, heading);
        for (std::size_t i = 0; i < kMovingMarkers; ++i) {
            const float t = static_cast<float>(seconds) * (0.5f + 0.25f * static_cast<float>(i)) +
                            static_cast<float>(i) * 1.5708f;
            const float radius = 10 + 6 * static_cast<float>(i);
            minimap->moveMarker(markers[i], {radius * std::cos(t), radius * std::sin(t)});
        }
        compass->setHeading(heading);
        if (frame % 10 == 0) health->setValue(100.f - static_cast<float>((frame / 10) % 8) * 11);
        if (frame % 30 == 0) score->setValue(score->value() + 250);
        for (int k = 0; k < 2; ++k) {
            const auto i = static_cast<std::size_t>((frame * 2 + k) % static_cast<int>(kAnchorBars));
            const Vec3 at = barPositions[i];
            transients->spawnNumber(Vec3{at.x, at.y + 1, at.z}, -static_cast<std::int64_t>((frame * 37 + k * 11) % 250 + 1),
                                    damage);
        }
        anchors->reproject();
        transients->reproject();
    }
};

// Builds the reference HUD on `ctx` (set the renderer first) and lays it out once.
inline ReferenceHud buildReferenceHud(Context& ctx) {
    ReferenceHud h;
    h.camera = std::make_unique<ReferenceCamera>();
    const ReferenceCamera* cam = h.camera.get();
    const WorldProjector project = [cam](Vec3 p) { return cam->project(p); };

    h.window = &ctx.createWindow({.size{1280, 720}, .clearBackground = true});
    auto& root = h.window->root().add<Canvas>();
    h.canvas = &root.add<Canvas>();
    h.canvas->layout().anchors = {0, 0, 1, 1};

    // Bars and the counter, top left.
    h.health = &h.canvas->add<ValueBar>();
    h.health->layout().offsets = {16, 16, 276, 32};
    h.health->setRange(0, 100).setValueImmediate(100);
    h.stamina = &h.canvas->add<ValueBar>();
    h.stamina->layout().offsets = {16, 40, 216, 52};
    h.stamina->setRange(0, 100).setValueImmediate(70);
    h.score = &h.canvas->add<Counter>();
    h.score->layout().offsets = {16, 60, 276, 88};
    h.score->setGrouping(true).setPrefix("Score ").setReserveDigits(7).setSeconds(0.25f);

    // The minimap, top right, over the checkerboard map of world (-64, -64, 128, 128) in x, z.
    h.minimap = &h.canvas->add<Minimap>();
    h.minimap->layout().offsets = {1104, 16, 1264, 176};
    h.minimap->setMap(createHudMap(ctx), {-64, -64, 128, 128}).setRange(48);
    for (std::size_t i = 0; i < ReferenceHud::kMarkers; ++i) {
        const float a = static_cast<float>(i) * 0.5236f;  // 30 degrees apart
        const float r = 8 + 5 * static_cast<float>(i);
        MinimapMarker m{.world{r * std::cos(a), r * std::sin(a)},
                        .size{6, 6},
                        .tint{static_cast<std::uint8_t>(120 + 10 * i), 200, 255, 255}};
        if (i % 3 == 0) m.heading = static_cast<float>(i) * 30;
        h.markers[i] = h.minimap->addMarker(m);
    }

    // The compass, top centre.
    h.compass = &h.canvas->add<Compass>();
    h.compass->layout().offsets = {440, 12, 840, 44};
    for (std::size_t i = 0; i < ReferenceHud::kCompassMarkers; ++i)
        h.compass->addMarker({.bearing = 15 + 60 * static_cast<float>(i),
                              .tint{255, static_cast<std::uint8_t>(120 + 20 * i), 120, 255},
                              .clampToEdge = i % 2 == 0});

    // The world anchors: 10 name plates and 6 small bars in a cluster of radius 5 about the
    // camera's look-at point, then 4 Edge plates 60 out, beyond the orbit (14 Labels and 6
    // ValueBars in all).
    h.anchors = &h.canvas->add<WorldAnchorLayer>();
    h.anchors->layout().anchors = {0, 0, 1, 1};
    h.anchors->setProjector(project);
    const std::size_t cluster = h.hideAnchors.size();
    std::size_t bars = 0;
    for (std::size_t i = 0; i < cluster; ++i) {
        const float a = static_cast<float>(i) * 6.2831853f / static_cast<float>(cluster);
        const Vec3 at{5 * std::cos(a), static_cast<float>(i % 3), 5 * std::sin(a)};
        const WorldAnchor anchor{.position = at,
                                 .fadeNear = 40,
                                 .fadeFar = 90,
                                 .scaleNear = 26,
                                 .scaleFar = 36,
                                 .minScale = 0.7f};
        // Bars at 1, 4, 6, 9, 12 and 14: 6 of the 16, spread round the ring.
        if (const std::size_t k = i % 8; (k == 1 || k == 4 || k == 6) && bars < ReferenceHud::kAnchorBars) {
            auto& bar = h.anchors->addAnchored<ValueBar>(anchor);
            bar.layout().preferred = Size{48, 6};
            bar.setRange(0, 100).setValueImmediate(static_cast<float>(30 + 10 * bars));
            h.barPositions[bars++] = at;
            h.hideAnchors[i] = &bar;
        } else {
            h.hideAnchors[i] = &h.anchors->addAnchored<Label>(anchor, "Enemy " + std::to_string(i + 1));
        }
    }
    const std::array<Vec3, ReferenceHud::kEdgePlates> edgeAt{Vec3{0, 1, -60}, Vec3{60, 1, 0}, Vec3{0, 1, 60},
                                                         Vec3{-60, 1, 0}};
    const std::array<const char*, ReferenceHud::kEdgePlates> edgeNames{"North gate", "East tower", "South camp",
                                                                      "West bridge"};
    for (std::size_t i = 0; i < ReferenceHud::kEdgePlates; ++i)
        h.edgeAnchors[i] =
            &h.anchors->addAnchored<Label>({.position = edgeAt[i], .offscreen = Offscreen::Edge}, edgeNames[i]);

    // The damage numbers, spawned at the bars.
    h.transients = &h.canvas->add<TransientLayer>();
    h.transients->layout().anchors = {0, 0, 1, 1};
    h.transients->setCapacity(ReferenceHud::kTransientCapacity).setProjector(project).setSeed(7);
    h.damage = h.transients->addKind({.seconds = 0.9f, .spread = 24});

    // The touch controls: a stick bottom left, two buttons bottom right.
    h.touch = &h.canvas->add<TouchControls>();
    h.touch->layout().anchors = {0, 0, 1, 1};
    h.stick = &h.touch->add<VirtualStick>();
    h.stick->layout().offsets = {40, 520, 200, 680};
    h.buttonA = &h.touch->add<TouchButton>("A");
    h.buttonA->layout().offsets = {1100, 600, 1180, 680};
    h.buttonA->setGamepadButton(GamepadButton::A);
    h.buttonB = &h.touch->add<TouchButton>("B");
    h.buttonB->layout().offsets = {1180, 520, 1260, 600};
    h.buttonB->setGamepadButton(GamepadButton::B);
    ctx.setInputFamily(InputFamily::Touch);

    ctx.update(0);
    h.anchors->reproject();  // placed at the next layout
    h.transients->reproject();
    return h;
}

}  // namespace wb::test
