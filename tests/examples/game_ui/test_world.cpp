#include <cmath>

#include <doctest/doctest.h>

#include "core/world.hpp"

using namespace game;

namespace {

// Aims the camera at the centre of enemy `i`, `dist` metres away.
void aimAt(GameWorld& w, std::size_t i, float dist) {
    const wb::Vec3 e = w.enemies()[i].pos;
    const wb::Vec3 c{e.x, e.y + 1.f, e.z};
    Camera& cam = w.camera();
    cam.position = {c.x, c.y, c.z + dist};  // south of it, looking north
    cam.yaw = 0;
    cam.pitch = 0;
}

}  // namespace

TEST_CASE("the world is deterministic") {
    GameWorld a(7), b(7);
    for (int i = 0; i < 600; ++i) {
        a.update(1.f / 60, {});
        b.update(1.f / 60, {});
    }
    REQUIRE(a.enemies().size() == 6);
    for (std::size_t i = 0; i < 6; ++i) {
        CHECK(a.enemies()[i].pos == b.enemies()[i].pos);
        CHECK(a.enemies()[i].name == "Raider " + std::to_string(i + 1));
    }
    GameWorld c(8);
    c.update(1.f / 60, {});
    a.reset();
    a.update(1.f / 60, {});
    bool differs = false;
    for (std::size_t i = 0; i < 6; ++i) differs |= !(a.enemies()[i].pos == c.enemies()[i].pos);
    CHECK(differs);  // the seed matters
}

TEST_CASE("the layout has 10 crates, 4 pillars and the enemies stay on their circles") {
    GameWorld w;
    REQUIRE(w.obstacles().size() == 14);
    int pillars = 0;
    for (const Obstacle& o : w.obstacles()) {
        pillars += o.pillar;
        CHECK(std::fabs(o.centre.x) + o.halfExtents.x <= GameWorld::kGroundHalf);
        CHECK(std::fabs(o.centre.z) + o.halfExtents.z <= GameWorld::kGroundHalf);
    }
    CHECK(pillars == 4);
    for (int i = 0; i < 300; ++i) w.update(1.f / 30, {});
    for (const Enemy& e : w.enemies()) {
        CHECK(std::fabs(e.pos.x) < GameWorld::kGroundHalf);
        CHECK(std::fabs(e.pos.z) < GameWorld::kGroundHalf);
    }
}

TEST_CASE("fire hits the enemy under the crosshair and emits one damage event") {
    GameWorld w;
    aimAt(w, 2, 6.f);
    CHECK(w.drainDamage().empty());
    w.update(1.f / 60, {.fire = true});
    // The enemy moved a hair during that frame; the sphere is wide enough to keep it under the crosshair.
    const auto ev = w.drainDamage();
    REQUIRE(ev.size() == 1);
    CHECK(ev[0].enemyId == 2);
    CHECK(ev[0].amount > 0);
    CHECK(w.enemies()[2].health < 100);
    CHECK(w.drainDamage().empty());  // drained

    // Keep firing, re-aiming each frame (the enemy walks): it dies, and the score rises.
    const int before = w.score();
    for (int i = 0; i < 120 && w.enemies()[2].alive; ++i) {
        aimAt(w, 2, 6.f);
        w.update(0.2f, {.fire = true});
        w.drainDamage();
    }
    CHECK_FALSE(w.enemies()[2].alive);
    CHECK(w.enemies()[2].health == 0);
    CHECK(w.score() > before);
    CHECK(w.ammo() < 30);
}

TEST_CASE("firing at nothing damages nobody and spends ammo") {
    GameWorld w;
    w.camera().pitch = 1.2f;  // at the sky
    w.update(1.f / 60, {.fire = true});
    CHECK(w.drainDamage().empty());
    CHECK(w.ammo() == 29);
}

TEST_CASE("a dt spike after resume is clamped") {
    GameWorld spike, ref;
    spike.update(5.f, {});
    ref.update(0.1f, {});
    for (std::size_t i = 0; i < 6; ++i) CHECK(spike.enemies()[i].pos == ref.enemies()[i].pos);

    GameWorld p, q;
    p.update(5.f, {.move = {0, 1}});
    q.update(0.1f, {.move = {0, 1}});
    CHECK(p.camera().position == q.camera().position);
}

TEST_CASE("the player moves along its heading, jumps, and the shield absorbs damage first") {
    GameWorld w;
    const wb::Vec3 start = w.camera().position;
    w.update(0.1f, {.move = {0, 1}});
    CHECK(w.camera().position.z < start.z);  // north
    CHECK(w.playerHeading() == 0);
    w.update(0.1f, {.turn = 1});
    CHECK(w.playerHeading() > 0);

    const float y0 = w.camera().position.y;
    w.update(0.05f, {.jump = true});
    CHECK(w.camera().position.y > y0);
    CHECK(w.stamina() < 100);
    for (int i = 0; i < 40; ++i) w.update(0.05f, {});
    CHECK(w.camera().position.y == doctest::Approx(y0));

    w.damagePlayer(60);
    CHECK(w.shield() == doctest::Approx(40));
    CHECK(w.health() == 100);
    w.damagePlayer(60);
    CHECK(w.shield() == 0);
    CHECK(w.health() == doctest::Approx(80));
    w.reset();
    CHECK(w.health() == 100);
}

TEST_CASE("hitTerminal returns uv for a ray through the quad and nullopt beside it") {
    GameWorld w;
    const wb::Vec3 t = w.terminalPos();
    const Ray centre{{t.x, t.y, 6}, {0, 0, -1}};
    const auto uv = w.hitTerminal(centre);
    REQUIRE(uv);
    CHECK(uv->x == doctest::Approx(0.5f));
    CHECK(uv->y == doctest::Approx(0.5f));

    // The top-left corner area maps to small uv; y is down.
    const auto tl = w.hitTerminal({{t.x - 0.9f, t.y + 0.5f, 6}, {0, 0, -1}});
    REQUIRE(tl);
    CHECK(tl->x == doctest::Approx(0.05f));
    CHECK(tl->y == doctest::Approx(0.1f));

    CHECK_FALSE(w.hitTerminal({{t.x + 1.5f, t.y, 6}, {0, 0, -1}}));  // beside
    CHECK_FALSE(w.hitTerminal({{t.x, t.y + 1.f, 6}, {0, 0, -1}}));   // above
    CHECK_FALSE(w.hitTerminal({{t.x, t.y, -10}, {0, 0, 1}}));        // from behind
    CHECK_FALSE(w.hitTerminal({{t.x, t.y, 6}, {0, 0, 1}}));          // pointing away
}
