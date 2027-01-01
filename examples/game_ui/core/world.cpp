#include "core/world.hpp"

#include <algorithm>
#include <cmath>
#include <random>

namespace game {

namespace {

constexpr float kMoveSpeed = 5.f, kTurnSpeed = 1.8f;
constexpr float kFireInterval = 0.15f, kReloadTime = 1.5f, kShotDamage = 25.f;
constexpr int kMagazine = 30;
constexpr float kJumpSpeed = 6.f, kGravity = 18.f, kJumpCost = 20.f, kStaminaRegen = 15.f;
constexpr float kShieldDelay = 3.f, kShieldRegen = 20.f;
constexpr float kEnemyRadius = 0.7f, kEnemyCentreY = 1.f;

struct Centre { float x, z; };
// Radius 3..8 m: the bigger circles sit nearer the middle of the ground so all stay on it.
constexpr Centre kCentres[6] = {{-8, -8}, {8, -8}, {0, -11}, {-10, 6}, {10, 6}, {0, 8}};

}  // namespace

GameWorld::GameWorld(std::uint32_t seed) : seed_(seed) { reset(); }

void GameWorld::reset() {
    camera_ = Camera{};
    health_ = 100; shield_ = 100; stamina_ = 100;
    ammo_ = kMagazine; score_ = 0;
    fireCooldown_ = reloadTimer_ = 0;
    sinceHit_ = kShieldDelay;
    jumpY_ = jumpV_ = 0;
    damageCount_ = 0;

    std::mt19937 rng(seed_);  // seeded once per reset, never per frame
    enemies_.clear();
    for (std::size_t i = 0; i < walks_.size(); ++i) {
        const float u = static_cast<float>(rng() % 10000) / 10000.f;
        // 1 to 2 rad/s, alternating direction.
        const float speed = (1.f + static_cast<float>(rng() % 1000) / 1000.f) * (i % 2 == 0 ? 1.f : -1.f);
        walks_[i] = {{kCentres[i].x, 0, kCentres[i].z}, 3.f + static_cast<float>(i), speed,
                     u * 6.2831853f};
        Enemy e;
        e.id = static_cast<int>(i);
        e.name = "Raider " + std::to_string(i + 1);
        e.pos = {walks_[i].centre.x + walks_[i].radius * std::cos(walks_[i].angle), 0,
                 walks_[i].centre.z + walks_[i].radius * std::sin(walks_[i].angle)};
        enemies_.push_back(std::move(e));
    }
    spawnObstacles();
}

void GameWorld::spawnObstacles() {
    obstacles_.clear();
    struct C { float x, z, h; };  // a crate: centre on the ground, half size h
    constexpr C crates[kCrates] = {{4, -2, 0.75f},  {5.5f, -2.5f, 0.5f}, {-3, 3, 0.75f},  {-12, -3, 1.f},
                                   {9, 4, 0.75f},   {14, -6, 1.f},       {-5, 11, 0.75f}, {2, -14, 1.f},
                                   {-15, 12, 0.75f}, {16, 13, 0.5f}};
    for (const C& c : crates) obstacles_.push_back({{c.x, c.h, c.z}, {c.h, c.h, c.h}, false});
    constexpr float pillars[kPillars][2] = {{-16, -16}, {16, -16}, {-16, 16}, {16, 16}};
    for (const auto& p : pillars) obstacles_.push_back({{p[0], 3.f, p[1]}, {0.5f, 3.f, 0.5f}, true});
}

void GameWorld::update(float dt, const PlayerInput& in) {
    if (!(dt > 0)) return;
    dt = std::min(dt, kMaxDt);

    // The player.
    camera_.yaw += in.turn * kTurnSpeed * dt + in.look.x;
    camera_.pitch = std::clamp(camera_.pitch + in.look.y, kMinPitch, kMaxPitch);
    if (in.zoom > 0) camera_.fovY = std::clamp(camera_.fovY / in.zoom, kMinFov, kMaxFov);
    if (in.move.x != 0 || in.move.y != 0) {
        const float s = std::sin(camera_.yaw), c = std::cos(camera_.yaw);
        const wb::Vec3 fwd{s, 0, -c}, right{c, 0, s};
        const float step = kMoveSpeed * (in.sprint ? kSprintFactor : 1.f) * dt;
        camera_.position.x += (fwd.x * in.move.y + right.x * in.move.x) * step;
        camera_.position.z += (fwd.z * in.move.y + right.z * in.move.x) * step;
        camera_.position.x = std::clamp(camera_.position.x, -kGroundHalf + 1, kGroundHalf - 1);
        camera_.position.z = std::clamp(camera_.position.z, -kGroundHalf + 1, kGroundHalf - 1);
    }
    if (in.jump && jumpY_ <= 0 && jumpV_ <= 0 && stamina_ >= kJumpCost) {
        jumpV_ = kJumpSpeed;
        stamina_ -= kJumpCost;
    }
    if (jumpV_ != 0 || jumpY_ > 0) {
        const float before = jumpY_;
        jumpV_ -= kGravity * dt;
        jumpY_ = std::max(0.f, jumpY_ + jumpV_ * dt);
        if (jumpY_ == 0) jumpV_ = 0;
        camera_.position.y += jumpY_ - before;
    }
    stamina_ = std::min(100.f, stamina_ + kStaminaRegen * dt);

    sinceHit_ += dt;
    if (sinceHit_ >= kShieldDelay) shield_ = std::min(100.f, shield_ + kShieldRegen * dt);

    // The enemies walk their circles; the dead stay where they fell.
    for (std::size_t i = 0; i < enemies_.size(); ++i) {
        if (!enemies_[i].alive) continue;
        Walk& w = walks_[i];
        w.angle += w.speed * dt;
        enemies_[i].pos = {w.centre.x + w.radius * std::cos(w.angle), 0,
                           w.centre.z + w.radius * std::sin(w.angle)};
    }

    // The weapon.
    fireCooldown_ = std::max(0.f, fireCooldown_ - dt);
    if (reloadTimer_ > 0) {
        reloadTimer_ -= dt;
        if (reloadTimer_ <= 0) { reloadTimer_ = 0; ammo_ = kMagazine; }
    } else if (ammo_ == 0) {
        reloadTimer_ = kReloadTime;
    }
    if (in.fire && fireCooldown_ <= 0 && ammo_ > 0 && reloadTimer_ <= 0) {
        fireCooldown_ = kFireInterval;
        --ammo_;
        fire();
    }
}

void GameWorld::fire() {
    const Ray ray{camera_.position, camera_.forward()};
    int best = -1;
    float bestT = 1e30f;
    for (std::size_t i = 0; i < enemies_.size(); ++i) {
        if (!enemies_[i].alive) continue;
        const wb::Vec3 c{enemies_[i].pos.x, enemies_[i].pos.y + kEnemyCentreY, enemies_[i].pos.z};
        const wb::Vec3 oc{c.x - ray.origin.x, c.y - ray.origin.y, c.z - ray.origin.z};
        const float t = oc.x * ray.dir.x + oc.y * ray.dir.y + oc.z * ray.dir.z;
        if (t <= 0) continue;
        const float d2 = oc.x * oc.x + oc.y * oc.y + oc.z * oc.z - t * t;
        if (d2 <= kEnemyRadius * kEnemyRadius && t < bestT) { best = static_cast<int>(i); bestT = t; }
    }
    if (best < 0) return;
    Enemy& e = enemies_[static_cast<std::size_t>(best)];
    e.health = std::max(0.f, e.health - kShotDamage);
    if (damageCount_ == kDamageRing) {  // full: the oldest drops
        std::move(damage_.begin() + 1, damage_.end(), damage_.begin());
        --damageCount_;
    }
    damage_[damageCount_++] = {e.id, static_cast<int>(kShotDamage), {e.pos.x, e.pos.y + kEnemyCentreY, e.pos.z}};
    if (e.health <= 0) {
        e.alive = false;
        score_ += 100;
    }
}

std::span<const DamageEvent> GameWorld::drainDamage() {
    const std::size_t n = damageCount_;
    damageCount_ = 0;
    return {damage_.data(), n};
}

std::optional<wb::Vec2> GameWorld::hitTerminal(const Ray& r) const {
    if (!(r.dir.z < 0)) return std::nullopt;  // the quad's front faces +z
    const float t = (terminalPos().z - r.origin.z) / r.dir.z;
    if (t <= 0) return std::nullopt;
    const wb::Vec3 t0 = terminalPos();
    const float x = r.origin.x + r.dir.x * t, y = r.origin.y + r.dir.y * t;
    const float u = (x - (t0.x - kTerminalSize.w / 2)) / kTerminalSize.w;
    const float v = ((t0.y + kTerminalSize.h / 2) - y) / kTerminalSize.h;
    if (u < 0 || u > 1 || v < 0 || v > 1) return std::nullopt;
    return wb::Vec2{u, v};
}

void GameWorld::damagePlayer(float amount) {
    if (!(amount > 0)) return;
    sinceHit_ = 0;
    const float absorbed = std::min(shield_, amount);
    shield_ -= absorbed;
    health_ = std::max(0.f, health_ - (amount - absorbed));
}

}  // namespace game
