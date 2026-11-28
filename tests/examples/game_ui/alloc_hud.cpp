#include <cmath>
#include <cstddef>
#include <string>

#include <doctest/doctest.h>

#include "alloc_counter.hpp"
#include "core/scene.hpp"
#include "core/screens/hud_screen.hpp"
#include "core/textures.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/theme_file.hpp"

using namespace game;

namespace {

void aimAt(GameWorld& w, std::size_t i) {
    Camera& cam = w.camera();
    const wb::Vec3 e = w.enemies()[i].pos;
    const float dx = e.x - cam.position.x, dy = e.y + 1.f - cam.position.y, dz = e.z - cam.position.z;
    cam.yaw = std::atan2(dx, -dz);
    cam.pitch = std::atan2(dy, std::sqrt(dx * dx + dz * dz));
}

}  // namespace

TEST_CASE("the live hud allocates nothing per frame") {
    wb::Context ctx;
    GameWorld world;
    GameTextures textures = GameTextures::create(ctx, world);
    ctx.setTextureResolver(textures.resolver());
    wb::ThemeFile theme(ctx, WB_EXAMPLES_DIR "/game_ui/assets/game_ui.wbtheme", {.watch = false});
    REQUIRE(theme.ok());
    ctx.setTheme(theme.theme());
    wb::Window& win = ctx.createWindow({.size{960, 600}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& hud = canvas.add<HudScreen>(ctx, world, textures);
    hud.layout().anchors = {0, 0, 1, 1};
    const SceneMesh mesh = buildSceneMesh(world);
    SceneFrame frame;
    constexpr float dt = 1.f / 60;
    const wb::Size view{960, 600};

    // One frame of the game: the camera looks into the sky (shots miss) unless `target` names an
    // enemy to aim at; `fire` pulls the trigger; every 30th frame the player takes a scratch.
    int n = 0;
    auto frameOf = [&](bool fire, int target) {
        Camera& cam = world.camera();
        if (target >= 0) {
            aimAt(world, static_cast<std::size_t>(target));
        } else {
            cam.pitch = 0.9f;
            cam.yaw += 0.01f;
        }
        if (++n % 30 == 0) world.damagePlayer(2);
        world.update(dt, {.move = {0.3f, 0.2f}, .turn = 0, .fire = fire});
        frame.build(world, mesh, view);
        hud.sync(dt);
        ctx.update(dt);
        ctx.prepareFrame();
    };

    // Warm-up: 30 frames, then a whole magazine into the sky with one aimed shot at each enemy
    // (every glyph and band of the ammo counter, the damage numbers' pop), the reload, and one
    // full orbit of the slowest enemy (1 rad/s).
    for (int i = 0; i < 30; ++i) frameOf(false, -1);
    for (int i = 0; i < 30 * 10; ++i) {
        const int shot = i / 10;
        frameOf(i % 10 == 0, i % 10 == 0 && shot < 6 ? shot : -1);
    }
    for (int i = 0; i < 400; ++i) frameOf(false, -1);
    REQUIRE(world.ammo() == 30);
    for (const Enemy& e : world.enemies()) REQUIRE(e.health == 75);

    const std::size_t before = wb::test::allocations();
    for (int i = 0; i < 120; ++i) {
        const bool shoot = i % 10 == 0;
        frameOf(shoot, shoot ? (i / 10) % 6 : -1);
    }
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    // The measured frames did hit: 12 shots, 2 per enemy, none killed.
    for (const Enemy& e : world.enemies()) {
        CHECK(e.alive);
        CHECK(e.health == 25);
    }
    CHECK(hud.anchorCount() == 7);
    CHECK(hud.liveTransients() > 0);
}
