#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "core/math.hpp"
#include "widgetbox/geometry.hpp"

namespace game {

struct PlayerInput {
    // x strafes right, y moves forward (both -1..1).
    wb::Vec2 move{};
    // Yaw rate, -1..1 (positive turns clockwise seen from above).
    float turn = 0;
    bool fire = false, jump = false;
    bool sprint = false;  // walks GameWorld::kSprintFactor times as fast
    // Radians this frame: x is yaw (positive looks east), y is pitch (positive looks up).
    wb::Vec2 look{};
    // The field-of-view divisor this frame: above 1 zooms in.
    float zoom = 1;
};

struct Enemy {
    int id = 0;
    std::string name;
    wb::Vec3 pos;
    float health = 100;
    bool alive = true;
};

struct DamageEvent {
    int enemyId;
    int amount;
    wb::Vec3 pos;  // the enemy's centre of mass
};

// A crate or a pillar: an axis-aligned box.
struct Obstacle {
    wb::Vec3 centre, halfExtents;
    bool pillar;
};

// A deterministic, seeded simulation: a 40 x 40 m ground (x, z in [-20, 20]) with 10 crates and
// 4 pillars, a player (the camera), 6 enemies that walk circles, a quest marker and a terminal.
class GameWorld {
public:
    static constexpr float kMaxDt = 0.1f;
    static constexpr float kGroundHalf = 20.f;
    static constexpr float kMinPitch = -1.2f, kMaxPitch = 0.2f;
    static constexpr float kSprintFactor = 1.6f;
    static constexpr float kMinFov = 0.6f, kMaxFov = 1.4f;
    static constexpr std::size_t kCrates = 10, kPillars = 4;
    static constexpr std::size_t kDamageRing = 64;

    explicit GameWorld(std::uint32_t seed = 7);

    // dt is clamped to [0, kMaxDt], so a resume after a pause cannot teleport anything.
    void update(float dt, const PlayerInput& in);

    const Camera& camera() const { return camera_; }
    Camera& camera() { return camera_; }
    std::span<const Enemy> enemies() const { return enemies_; }
    // 10 crates, then 4 pillars; fixed.
    std::span<const Obstacle> obstacles() const { return obstacles_; }
    wb::Vec3 questPos() const { return {12, 0, -14}; }
    // The centre of the 2 x 1.25 m terminal quad; it faces +z.
    wb::Vec3 terminalPos() const { return {-6, 1.5f, -4}; }
    static constexpr wb::Size kTerminalSize{2.f, 1.25f};

    float health() const { return health_; }
    float shield() const { return shield_; }
    float stamina() const { return stamina_; }
    int ammo() const { return ammo_; }
    int score() const { return score_; }
    // Radians, 0 = north (-z), clockwise.
    float playerHeading() const { return camera_.yaw; }

    // The events since the last drain (at most 64; the oldest drop first). The span is valid
    // until the next update().
    std::span<const DamageEvent> drainDamage();

    // The terminal's uv ([0, 1]^2, (0, 0) top-left) where the ray meets its front face.
    std::optional<wb::Vec2> hitTerminal(const Ray& r) const;

    void damagePlayer(float amount);
    void reset();

private:
    void fire();
    void spawnObstacles();

    std::uint32_t seed_;
    Camera camera_;
    std::vector<Enemy> enemies_;
    std::vector<Obstacle> obstacles_;
    // Per enemy: circle centre, radius, signed angular speed and current angle.
    struct Walk { wb::Vec3 centre; float radius, speed, angle; };
    std::array<Walk, 6> walks_{};
    std::array<DamageEvent, kDamageRing> damage_{};
    std::size_t damageCount_ = 0;
    float health_ = 100, shield_ = 100, stamina_ = 100;
    int ammo_ = 30, score_ = 0;
    float fireCooldown_ = 0, reloadTimer_ = 0, sinceHit_ = 0;
    float jumpY_ = 0, jumpV_ = 0;
};

}  // namespace game
