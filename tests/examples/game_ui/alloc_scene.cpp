#include <doctest/doctest.h>

#include "alloc_counter.hpp"
#include "core/scene.hpp"

using namespace game;

TEST_CASE("SceneFrame holds every visible object within capacity and allocates nothing after the first build") {
    GameWorld w;
    const SceneMesh mesh = buildSceneMesh(w);
    SceneFrame frame;
    frame.build(w, mesh, {800, 600});
    CHECK(frame.draws().size() <= SceneFrame::kCapacity);
    CHECK(frame.draws().size() == 4 + 6 + 1);  // nothing visible was dropped

    const std::size_t before = wb::test::allocations();
    for (int i = 0; i < 300; ++i) {
        w.update(1.f / 60, {.move = {0, 0.5f}, .turn = 0.2f});
        frame.build(w, mesh, {800.f + static_cast<float>(i % 7), 600});
    }
    const std::size_t after = wb::test::allocations();
    CHECK(after == before);
    CHECK(frame.draws().size() == 4 + 6 + 1);
}
