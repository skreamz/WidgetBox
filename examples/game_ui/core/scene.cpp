#include "core/scene.hpp"

namespace game {

namespace {

constexpr int kTiles = 20;           // 20 x 20 tiles of 2 m cover the 40 m ground
constexpr float kTileSize = 2.f;

void quad(SceneMesh& m, const float p[4][3], const float n[3], const float col[4], const float uv[4][2]) {
    const auto base = static_cast<std::uint32_t>(m.vertices.size());
    for (int i = 0; i < 4; ++i)
        m.vertices.push_back({{p[i][0], p[i][1], p[i][2]}, {n[0], n[1], n[2]},
                              {col[0], col[1], col[2], col[3]}, {uv[i][0], uv[i][1]}});
    for (std::uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u}) m.indices.push_back(base + i);
}

// A box with the given centre and half extents, six faces (counter-clockwise seen from outside).
void box(SceneMesh& m, wb::Vec3 c, wb::Vec3 h, const float col[4]) {
    static constexpr float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    struct Face { float n[3]; float u[3], v[3]; };  // outward normal and the two in-face axes
    static constexpr Face faces[6] = {
        {{1, 0, 0}, {0, 0, -1}, {0, 1, 0}},  {{-1, 0, 0}, {0, 0, 1}, {0, 1, 0}},
        {{0, 1, 0}, {1, 0, 0}, {0, 0, -1}},  {{0, -1, 0}, {1, 0, 0}, {0, 0, 1}},
        {{0, 0, 1}, {1, 0, 0}, {0, 1, 0}},   {{0, 0, -1}, {-1, 0, 0}, {0, 1, 0}}};
    const float he[3] = {h.x, h.y, h.z}, ce[3] = {c.x, c.y, c.z};
    for (const Face& f : faces) {
        float p[4][3];
        const float su[4] = {-1, 1, 1, -1}, sv[4] = {-1, -1, 1, 1};
        for (int i = 0; i < 4; ++i)
            for (int a = 0; a < 3; ++a)
                p[i][a] = ce[a] + f.n[a] * he[a] + f.u[a] * he[a] * su[i] + f.v[a] * he[a] * sv[i];
        quad(m, p, f.n, col, uv);
    }
}

}  // namespace

SceneMesh buildSceneMesh(const GameWorld& world) {
    SceneMesh m;
    m.vertices.reserve(20 * 20 * 4 + 14 * 24 + 24 + 4);
    m.indices.reserve(20 * 20 * 6 + 14 * 36 + 36 + 6);

    // Ground: a checkerboard of two greens, so it reads as a grid.
    m.ground.firstIndex = 0;
    for (int z = 0; z < kTiles; ++z)
        for (int x = 0; x < kTiles; ++x) {
            const float x0 = -GameWorld::kGroundHalf + static_cast<float>(x) * kTileSize;
            const float z0 = -GameWorld::kGroundHalf + static_cast<float>(z) * kTileSize;
            const float shade = (x + z) % 2 == 0 ? 0.30f : 0.26f;
            const float col[4] = {shade * 0.8f, shade * 1.3f, shade * 0.8f, 1};
            const float p[4][3] = {{x0, 0, z0 + kTileSize}, {x0 + kTileSize, 0, z0 + kTileSize},
                                   {x0 + kTileSize, 0, z0}, {x0, 0, z0}};
            const float n[3] = {0, 1, 0};
            const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
            quad(m, p, n, col, uv);
        }
    m.ground.indexCount = static_cast<std::uint32_t>(m.indices.size());

    auto addBoxes = [&](MeshRange& r, bool pillars, const float col[4]) {
        r.firstIndex = static_cast<std::uint32_t>(m.indices.size());
        for (const Obstacle& o : world.obstacles())
            if (o.pillar == pillars) box(m, o.centre, o.halfExtents, col);
        r.indexCount = static_cast<std::uint32_t>(m.indices.size()) - r.firstIndex;
    };
    const float crateCol[4] = {0.62f, 0.45f, 0.26f, 1}, pillarCol[4] = {0.55f, 0.57f, 0.62f, 1};
    addBoxes(m.crates, false, crateCol);
    addBoxes(m.pillars, true, pillarCol);

    const float white[4] = {1, 1, 1, 1};
    m.cube.firstIndex = static_cast<std::uint32_t>(m.indices.size());
    box(m, {0, 0, 0}, {0.5f, 0.5f, 0.5f}, white);
    m.cube.indexCount = static_cast<std::uint32_t>(m.indices.size()) - m.cube.firstIndex;

    // The terminal: a 2 x 1.25 m quad facing +z, uv (0, 0) at the top left.
    m.terminalQuad.firstIndex = static_cast<std::uint32_t>(m.indices.size());
    {
        const wb::Vec3 t = world.terminalPos();
        const float hw = GameWorld::kTerminalSize.w / 2, hh = GameWorld::kTerminalSize.h / 2;
        const float p[4][3] = {{t.x - hw, t.y - hh, t.z}, {t.x + hw, t.y - hh, t.z},
                               {t.x + hw, t.y + hh, t.z}, {t.x - hw, t.y + hh, t.z}};
        const float n[3] = {0, 0, 1};
        const float uv[4][2] = {{0, 1}, {1, 1}, {1, 0}, {0, 0}};
        quad(m, p, n, white, uv);
    }
    m.terminalQuad.indexCount = static_cast<std::uint32_t>(m.indices.size()) - m.terminalQuad.firstIndex;
    return m;
}

void SceneFrame::push(const MeshRange& r, const Mat4& model, float cr, float cg, float cb, bool textured) {
    if (count_ == kCapacity) return;
    draws_[count_++] = {r, model, {cr, cg, cb, 1}, textured};
}

void SceneFrame::build(const GameWorld& world, const SceneMesh& mesh, wb::Size viewport) {
    count_ = 0;
    viewProj = world.camera().viewProj(viewport);
    const Mat4 id = Mat4::identity();
    push(mesh.ground, id, 1, 1, 1, false);
    push(mesh.crates, id, 1, 1, 1, false);
    push(mesh.pillars, id, 1, 1, 1, false);
    push(mesh.terminalQuad, id, 1, 1, 1, true);
    for (const Enemy& e : world.enemies()) {
        const Mat4 model = translate({e.pos.x, e.pos.y + 0.9f, e.pos.z}) * scale({0.8f, 1.8f, 0.8f});
        if (e.alive) push(mesh.cube, model, 0.85f, 0.2f + e.health * 0.002f, 0.2f, false);
        else push(mesh.cube, translate({e.pos.x, 0.15f, e.pos.z}) * scale({1.4f, 0.3f, 0.8f}), 0.3f, 0.12f, 0.12f, false);
    }
    const wb::Vec3 q = world.questPos();
    push(mesh.cube, translate({q.x, q.y + 1.f, q.z}) * scale({1.f, 2.f, 1.f}), 0.95f, 0.8f, 0.2f, false);
}

}  // namespace game
