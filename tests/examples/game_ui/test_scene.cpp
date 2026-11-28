#include <doctest/doctest.h>

#include "core/scene.hpp"

using namespace game;

TEST_CASE("the mesh has the documented ranges") {
    const GameWorld w;
    const SceneMesh m = buildSceneMesh(w);

    CHECK(m.ground.firstIndex == 0);
    CHECK(m.ground.indexCount == 20 * 20 * 6);
    CHECK(m.crates.firstIndex == m.ground.indexCount);
    CHECK(m.crates.indexCount == 10 * 36);
    CHECK(m.pillars.firstIndex == m.crates.firstIndex + m.crates.indexCount);
    CHECK(m.pillars.indexCount == 4 * 36);
    CHECK(m.cube.firstIndex == m.pillars.firstIndex + m.pillars.indexCount);
    CHECK(m.cube.indexCount == 36);
    CHECK(m.terminalQuad.firstIndex == m.cube.firstIndex + m.cube.indexCount);
    CHECK(m.terminalQuad.indexCount == 6);
    CHECK(m.indices.size() == m.terminalQuad.firstIndex + m.terminalQuad.indexCount);
    for (std::uint32_t i : m.indices) CHECK(i < m.vertices.size());

    // The terminal quad sits at the terminal pose, facing +z.
    for (std::uint32_t k = 0; k < 6; ++k) {
        const SceneVertex& v = m.vertices[m.indices[m.terminalQuad.firstIndex + k]];
        CHECK(v.pos[2] == doctest::Approx(w.terminalPos().z));
        CHECK(v.normal[2] == 1);
        CHECK(v.uv[0] >= 0);
        CHECK(v.uv[0] <= 1);
    }
    // The unit cube is centred on the origin.
    for (std::uint32_t k = 0; k < 36; ++k) {
        const SceneVertex& v = m.vertices[m.indices[m.cube.firstIndex + k]];
        for (float c : v.pos) CHECK(std::abs(c) == doctest::Approx(0.5f));
    }
}

TEST_CASE("the scene frame lists the ground, obstacles, terminal, enemies and the quest") {
    GameWorld w;
    const SceneMesh m = buildSceneMesh(w);
    SceneFrame f;
    f.build(w, m, {800, 600});
    CHECK(f.draws().size() == 4 + 6 + 1);
    int textured = 0;
    for (const SceneDraw& d : f.draws()) textured += d.textured;
    CHECK(textured == 1);
    CHECK(f.draws().size() <= SceneFrame::kCapacity);
    CHECK(f.viewProj.m[0] == doctest::Approx(w.camera().viewProj({800, 600}).m[0]));
}
