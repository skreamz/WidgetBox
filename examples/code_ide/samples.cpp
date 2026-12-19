// The code IDE's bundled project files (see samples.hpp). Raw string literals with a delimiter of
// their own, so the sources may hold any quote or bracket.
#include "samples.hpp"

#include <array>
#include <cstddef>

namespace code_ide {
namespace {

constexpr std::string_view kGameCpp = R"SRC(// Starfall: the game loop. Owns the World, reads input and runs the waves.
#include "starfall/game.hpp"

#include <algorithm>
#include <cmath>
#include <string_view>

#include "starfall/audio.hpp"
#include "starfall/world.hpp"

namespace starfall {

namespace {
constexpr float kWaveInterval = 12.5f;  // seconds between enemy waves
constexpr int kMaxEnemies = 64;
constexpr std::string_view kPlayerTag = "player";
}  // namespace

Game::Game(const Config& config) : config_(config), world_(config.worldSize) {
    world_.setGravity({0.0f, -9.81f});
    world_.spawn("player", config.spawnPoint);
}

void Game::update(float dt) {
    elapsed_ += dt;
    world_.tick(dt);

    if (elapsed_ - lastWave_ >= kWaveInterval && world_.entityCount() < kMaxEnemies) {
        spawnWave(++wave_);
        lastWave_ = elapsed_;
    }

    auto* player = world_.findEntity(kPlayerTag);
    if (player == nullptr || player->health <= 0) {
        state_ = State::GameOver;
        return;
    }
    for (Entity& enemy : world_.query(Tag::Enemy)) {
        const Vec2 toPlayer = player->position - enemy.position;
        enemy.velocity = normalize(toPlayer) * enemy.speed;
    }
}

void Game::spawnWave(int wave) {
    const int count = std::min(4 + wave * 2, kMaxEnemies);
    for (int i = 0; i < count; ++i) {
        const float angle = 6.2831853f * static_cast<float>(i) / static_cast<float>(count);
        const Vec2 at{std::cos(angle) * 18.0f, std::sin(angle) * 18.0f};
        world_.spawn("drone", at);
    }
    audio::play("sfx/wave_start.ogg", 0.8f);
}

}  // namespace starfall
)SRC";

constexpr std::string_view kWorldHpp = R"SRC(#pragma once
// The simulation: entities, tags and a fixed-step physics tick.
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "starfall/math.hpp"

namespace starfall {

enum class Tag : std::uint8_t { Player, Enemy, Bullet, Pickup };

struct Entity {
    std::uint32_t id = 0;
    Tag tag = Tag::Enemy;
    Vec2 position{}, velocity{};
    float speed = 4.0f;
    int health = 100;
};

class World {
public:
    explicit World(Vec2 size);

    Entity& spawn(std::string_view archetype, Vec2 at);
    void despawn(std::uint32_t id);
    Entity* find(std::string_view tag);
    std::span<Entity> query(Tag tag);
    std::optional<Entity*> raycast(Vec2 from, Vec2 to);

    void tick(float dt);
    void setGravity(Vec2 g) { gravity_ = g; }
    std::size_t entityCount() const { return entities_.size(); }

private:
    Vec2 size_, gravity_{};
    std::vector<Entity> entities_;
    std::uint32_t nextId_ = 1;
};

}  // namespace starfall
)SRC";

constexpr std::string_view kEnemyLua = R"SRC(-- Enemy behaviour for Starfall's drones: patrol, chase, retreat when hurt.
local Drone = {}
Drone.__index = Drone

local CHASE_RADIUS <const> = 14.0
local RETREAT_HEALTH <const> = 25

function Drone.new(entity)
    return setmetatable({ entity = entity, state = "patrol", timer = 0 }, Drone)
end

function Drone:update(world, dt)
    local player = world:find("player")
    if not player then return end

    local dx, dy = player.x - self.entity.x, player.y - self.entity.y
    local distance = math.sqrt(dx * dx + dy * dy)

    if self.entity.health < RETREAT_HEALTH then
        self.state = "retreat"
    elseif distance < CHASE_RADIUS then
        self.state = "chase"
    end

    if self.state == "chase" then
        self.entity.vx, self.entity.vy = dx / distance * 6, dy / distance * 6
        world:playSound("sfx/drone_alert.ogg")
    elseif self.state == "retreat" then
        self.entity.vx, self.entity.vy = -dx / distance * 3, -dy / distance * 3
    else
        self.timer = self.timer + dt
        self.entity.vx = math.cos(self.timer) * 2
    end
end

--[[ Drones are pooled by the world: Drone.new runs once per
     entity, update every frame while it lives. ]]
return Drone
)SRC";

constexpr std::string_view kPackPy = R"SRC("""Packs Starfall's sprites and sounds into one archive the game loads at startup."""
from __future__ import annotations

import hashlib
import json
from dataclasses import dataclass, field
from pathlib import Path

ASSET_TYPES = {".png": "texture", ".ogg": "sound", ".lua": "script"}


@dataclass
class Asset:
    path: Path
    kind: str
    digest: str = field(default="")

    def load(self) -> bytes:
        data = self.path.read_bytes()
        self.digest = hashlib.sha256(data).hexdigest()[:16]
        return data


def collect(root: Path) -> list[Asset]:
    return [Asset(p, ASSET_TYPES[p.suffix]) for p in sorted(root.rglob("*")) if p.suffix in ASSET_TYPES]


def pack(root: Path, out: Path) -> int:
    assets = collect(root)
    manifest = {"version": 3, "assets": []}
    with out.open("wb") as archive:
        for asset in assets:
            offset = archive.tell()
            archive.write(asset.load())
            manifest["assets"].append({"path": str(asset.path.relative_to(root)),
                                       "kind": asset.kind, "offset": offset, "sha": asset.digest})
    out.with_suffix(".json").write_text(json.dumps(manifest, indent=2))
    print(f"packed {len(assets)} assets into {out.name}")
    return len(assets)


if __name__ == "__main__":
    pack(Path("assets"), Path("build/starfall.pak"))
)SRC";

constexpr std::string_view kInspectorCs = R"SRC(// Level editor panel: lists the waves of a level and previews their spawn rings.
using System;
using System.Collections.Generic;
using System.Linq;

namespace Starfall.Editor
{
    public sealed record Wave(int Index, int Drones, float Delay);

    public class LevelInspector
    {
        private readonly List<Wave> _waves = new();
        private readonly World _world;

        public LevelInspector(World world) => _world = world;

        public int TotalDrones => _waves.Sum(w => w.Drones);

        public void AddWave(int drones, float delay = 12.5f)
        {
            if (drones <= 0)
                throw new ArgumentOutOfRangeException(nameof(drones), $"a wave needs drones, got {drones}");
            _waves.Add(new Wave(_waves.Count + 1, drones, delay));
        }

        public IEnumerable<string> Describe()
        {
            foreach (var wave in _waves.OrderBy(w => w.Index))
            {
                yield return $"Wave {wave.Index}: {wave.Drones} drones after {wave.Delay:0.0} s";
            }
        }

        public void Preview()
        {
            _world.Clear();
            foreach (var wave in _waves)
                _world.Spawn("drone", wave.Index * 2.0f, 0.0f);
        }
    }
}
)SRC";

constexpr std::string_view kCMakeLists = R"SRC(cmake_minimum_required(VERSION 3.28)
project(starfall VERSION 0.4.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(starfall
  src/main.cpp
  src/game.cpp
  src/world.cpp)
target_include_directories(starfall PRIVATE include)

# Scripts and packed assets go next to the binary.
add_custom_command(TARGET starfall POST_BUILD
  COMMAND python3 ${CMAKE_SOURCE_DIR}/tools/pack_assets.py
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
)SRC";

constexpr std::string_view kReadme = R"SRC(# Starfall

A tiny arena shooter: survive the drone waves for as long as you can.

## Building

    cmake -S . -B build
    cmake --build build

## Layout

- src/ and include/: the game (C++)
- scripts/: enemy behaviour (Lua)
- tools/: the asset packer (Python)
- editor/: the level editor's panels (C#)
)SRC";

constexpr std::string_view kMainCpp = R"SRC(// Starfall's entry point: window, config and the fixed-step loop.
#include <chrono>

#include "starfall/game.hpp"

int main(int argc, char** argv) {
    starfall::Game game(starfall::Config::fromArgs(argc, argv));
    using clock = std::chrono::steady_clock;
    auto last = clock::now();
    while (game.running()) {
        const auto now = clock::now();
        game.update(std::chrono::duration<float>(now - last).count());
        last = now;
    }
    return 0;
}
)SRC";

constexpr std::array<Sample, 13> kSamples{{
    {"assets/sfx/drone_alert.ogg", {}},
    {"assets/sfx/wave_start.ogg", {}},
    {"assets/sprites/drone.png", {}},
    {"assets/sprites/ship.png", {}},
    {"editor/LevelInspector.cs", kInspectorCs},
    {"include/starfall/world.hpp", kWorldHpp},
    {"scripts/enemy_ai.lua", kEnemyLua},
    {"src/game.cpp", kGameCpp},
    {"src/main.cpp", kMainCpp},
    {"tools/pack_assets.py", kPackPy},
    {"tools/requirements.txt", "pillow>=10.0\n"},
    {"CMakeLists.txt", kCMakeLists},
    {"README.md", kReadme},
}};

}  // namespace

std::span<const Sample> samples() { return kSamples; }

std::string_view fileName(std::string_view path) {
    const std::size_t slash = path.rfind('/');
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

const Sample* findSample(std::string_view name) {
    for (const Sample& s : kSamples)
        if (s.path == name || fileName(s.path) == name) return &s;
    return nullptr;
}

}  // namespace code_ide
