#include <cmath>
#include <cstddef>
#include <optional>

#include <doctest/doctest.h>

#include "core/math.hpp"
#include "game_fixture.hpp"
#include "widgetbox/effects.hpp"

using namespace game;
using game::test::GameFixture;

namespace {

constexpr float kPi = 3.14159265f;

// Turns the camera so it looks at enemy i's centre of mass (the shots go there).
void aimAt(GameWorld& w, std::size_t i) {
    Camera& cam = w.camera();
    const wb::Vec3 e = w.enemies()[i].pos;
    const float dx = e.x - cam.position.x, dy = e.y + 1.f - cam.position.y, dz = e.z - cam.position.z;
    cam.yaw = std::atan2(dx, -dz);
    cam.pitch = std::atan2(dy, std::sqrt(dx * dx + dz * dz));
}

// Holds the mouse button on the HUD, aiming at enemy i every frame, until `until` holds or 4 s
// passed.
template <class F>
void fireAt(GameFixture& f, std::size_t i, F until) {
    f.mouse(wb::PointerAction::Move, {480, 420});
    f.mouse(wb::PointerAction::Down, {480, 420});
    for (int n = 0; n < 240 && !until(); ++n) {
        aimAt(f.world, i);
        f.step(1.0 / 60);
    }
    f.mouse(wb::PointerAction::Up, {480, 420});
}

float degreesOf(float radians) {
    float d = std::fmod(radians * 180.f / kPi, 360.f);
    return d < 0 ? d + 360.f : d;
}

wb::Rect drawn(const wb::Widget& w) { return w.windowTransform().mapBounds(w.bounds()); }

}  // namespace

TEST_CASE("the hud mirrors the world") {
    GameFixture f;
    f.toHud();
    HudScreen& hud = f.hud();
    fireAt(f, 0, [&] { return f.world.enemies()[0].health < 100; });
    REQUIRE(f.world.enemies()[0].health < 100);
    f.world.damagePlayer(130);  // the shield, then 30 health
    f.run(0.5);
    CHECK(f.world.health() == doctest::Approx(70));
    CHECK(hud.health().value() == doctest::Approx(f.world.health()));
    CHECK(hud.shield().value() == doctest::Approx(f.world.shield()));
    CHECK(hud.stamina().value() == doctest::Approx(f.world.stamina()));
    CHECK(f.world.ammo() < 30);
    CHECK(hud.ammo().value() == f.world.ammo());
    CHECK(hud.score().value() == f.world.score());
    // The plate of the hit enemy shows its health.
    REQUIRE(hud.plate(0));

    // The minimap turns with the player; the compass marker points at the quest.
    f.world.camera().yaw = 1.f;
    f.run(0.1);
    const float heading = degreesOf(f.world.playerHeading());
    CHECK(hud.minimap().heading() == doctest::Approx(heading).epsilon(1e-4));
    CHECK(hud.compass().heading() == doctest::Approx(heading).epsilon(1e-4));
    const wb::Vec3 p = f.world.camera().position, q = f.world.questPos();
    const wb::CompassMarker* m = hud.compass().marker(hud.questBearing());
    REQUIRE(m);
    // Quest at (12, -14) from the player at (0, 10): east of north, so between 0 and 90 degrees.
    const float want = degreesOf(std::atan2(q.x - p.x, -(q.z - p.z)));
    CHECK(m->bearing == doctest::Approx(want).epsilon(1e-3));
    CHECK(m->bearing > 0);
    CHECK(m->bearing < 90);
    CHECK(hud.minimap().center().x == doctest::Approx(p.x));
    CHECK(hud.minimap().center().y == doctest::Approx(p.z));
}

TEST_CASE("name plates sit on their enemies") {
    GameFixture f;
    f.toHud();
    HudScreen& hud = f.hud();
    int checked = 0;
    for (int frame = 0; frame < 30; ++frame) {
        f.step(1.0 / 60);
        const wb::Size view = f.win.layoutSize();
        const Mat4 vp = f.world.camera().viewProj(view);
        for (std::size_t i = 0; i < HudScreen::kPlates; ++i) {
            const wb::Widget* plate = hud.plate(i);
            REQUIRE(plate);
            if (!hud.anchors().onScreen(*plate)) continue;
            const Enemy& e = f.world.enemies()[i];
            const auto pr = projectPoint(vp, {e.pos.x, e.pos.y + HudScreen::kPlateHeight, e.pos.z}, view);
            REQUIRE(pr);
            const wb::Vec2 want{pr->viewport.x * view.w, pr->viewport.y * view.h};
            const wb::Rect r = drawn(*plate);
            const wb::Vec2 pivot{r.x + r.w * 0.5f, r.y + r.h};  // pivot (0.5, 1)
            CHECK(std::fabs(pivot.x - want.x) <= 1.f);
            CHECK(std::fabs(pivot.y - want.y) <= 1.f);
            ++checked;
        }
    }
    CHECK(checked > 30);
}

TEST_CASE("the quest marker clamps to the edge when behind") {
    GameFixture f;
    f.toHud();
    HudScreen& hud = f.hud();
    const wb::Vec3 p = f.world.camera().position, q = f.world.questPos();
    const float toward = std::atan2(q.x - p.x, -(q.z - p.z));
    f.world.camera().yaw = toward;
    f.run(0.1);
    CHECK(hud.anchors().onScreen(hud.questMarker()));
    CHECK_FALSE(hud.anchors().atEdge(hud.questMarker()));
    f.world.camera().yaw = toward + kPi;  // the quest is behind
    f.run(0.1);
    CHECK(hud.anchors().atEdge(hud.questMarker()));
    CHECK_FALSE(hud.anchors().onScreen(hud.questMarker()));
    // Behind turns the edge ray down, so the marker sits on the lower half.
    const wb::Rect r = drawn(hud.questMarker());
    CHECK(r.y + r.h / 2 > f.win.layoutSize().h / 2);
}

TEST_CASE("a kill removes its plate and leaves 6 anchors") {
    GameFixture f;
    f.toHud();
    HudScreen& hud = f.hud();
    CHECK(hud.anchorCount() == 7);
    CHECK(hud.minimap().markerCount() == 7);
    fireAt(f, 2, [&] { return !f.world.enemies()[2].alive; });
    REQUIRE_FALSE(f.world.enemies()[2].alive);
    f.run(0.2);
    CHECK(hud.plate(2) == nullptr);
    CHECK(hud.anchorCount() == 6);
    CHECK(hud.minimap().markerCount() == 6);
    CHECK(hud.score().value() == 100);
    // The damage numbers spawned at the hits.
    CHECK(hud.liveTransients() > 0);
}

TEST_CASE("the health bar wobbles below 25 percent") {
    GameFixture f;
    f.toHud();
    HudScreen& hud = f.hud();
    auto wobbles = [&] {
        const auto& deform = hud.health().style().effects.deform;
        return deform && deform->kind == wb::DeformKind::Wobble;
    };
    CHECK_FALSE(wobbles());
    f.world.damagePlayer(100 + 70);  // health 30
    f.run(0.2);
    CHECK_FALSE(wobbles());
    f.world.damagePlayer(10);  // 20
    f.run(0.2);
    CHECK(f.world.health() < HudScreen::kHealthLow);
    CHECK(wobbles());
    f.world.reset();  // full health again
    f.run(0.2);
    CHECK_FALSE(wobbles());
}

TEST_CASE("the ammo counter pulses when low") {
    GameFixture f;
    f.toHud();
    HudScreen& hud = f.hud();
    auto pulses = [&] {
        const auto& deform = hud.ammo().style().effects.deform;
        return deform && deform->kind == wb::DeformKind::ScalePulse;
    };
    CHECK_FALSE(pulses());
    f.world.camera().pitch = 0.8f;  // into the sky
    f.mouse(wb::PointerAction::Down, {480, 420});
    for (int n = 0; n < 600 && f.world.ammo() > HudScreen::kAmmoLow; ++n) f.step(1.0 / 60);
    f.mouse(wb::PointerAction::Up, {480, 420});
    f.step(0);
    CHECK(pulses());
}
