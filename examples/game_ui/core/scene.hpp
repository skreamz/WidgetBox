#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/math.hpp"
#include "core/world.hpp"

namespace game {

struct SceneVertex {
    float pos[3], normal[3], color[4], uv[2];
};

struct MeshRange {
    std::uint32_t firstIndex = 0, indexCount = 0;
};

// The static geometry in one vertex and one index buffer. Ground, crates, pillars and the
// terminal quad are baked in world space (draw them with an identity model; faces wind counter-clockwise seen from outside in world space); `cube` is a unit
// cube centred on the origin for the enemies and the quest marker.
struct SceneMesh {
    std::vector<SceneVertex> vertices;
    std::vector<std::uint32_t> indices;
    MeshRange ground, crates, pillars, cube, terminalQuad;
};

SceneMesh buildSceneMesh(const GameWorld& world);

struct SceneDraw {
    MeshRange range;
    Mat4 model;
    float tint[4];
    bool textured;  // samples the terminal texture
};

// A fixed-capacity draw list rebuilt each frame.
class SceneFrame {
public:
    static constexpr std::size_t kCapacity = 64;

    // Allocates nothing. Extra draws beyond kCapacity are dropped.
    void build(const GameWorld& world, const SceneMesh& mesh, wb::Size viewport);
    std::span<const SceneDraw> draws() const { return {draws_.data(), count_}; }

    Mat4 viewProj = Mat4::identity();
    wb::Vec3 lightDir{-0.358f, -0.894f, -0.268f};  // the direction the light travels, unit length (the shaders do not renormalise it)

private:
    void push(const MeshRange& r, const Mat4& model, float cr, float cg, float cb, bool textured);

    std::array<SceneDraw, kCapacity> draws_{};
    std::size_t count_ = 0;
};

}  // namespace game
