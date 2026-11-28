#include <cmath>
#include <random>

#include <doctest/doctest.h>

#include "core/math.hpp"

using namespace game;

TEST_CASE("projectPoint matches the matrix and marks behind") {
    Camera cam;
    cam.position = {0, 0, 0};
    cam.yaw = 0;
    cam.pitch = 0;
    const wb::Size vp{800, 600};
    const Mat4 m = cam.viewProj(vp);

    const auto centre = projectPoint(m, {0, 0, -5}, vp);
    REQUIRE(centre);
    CHECK(centre->viewport.x * vp.w == doctest::Approx(400).epsilon(1e-4));
    CHECK(centre->viewport.y * vp.h == doctest::Approx(300).epsilon(1e-4));
    CHECK_FALSE(centre->behind);
    CHECK(centre->distance == doctest::Approx(5).epsilon(1e-4));

    // One unit right and up at depth 5: ndc = (1 / (5 tan(fov/2) aspect), 1 / (5 tan(fov/2))).
    const float th = std::tan(cam.fovY / 2);
    const auto side = projectPoint(m, {1, 1, -5}, vp);
    REQUIRE(side);
    CHECK(side->viewport.x == doctest::Approx(0.5f + 0.5f / (5 * th * (800.f / 600.f))).epsilon(1e-4));
    CHECK(side->viewport.y == doctest::Approx(0.5f - 0.5f / (5 * th)).epsilon(1e-4));  // up is smaller y

    const auto behind = projectPoint(m, {0, 0, 5}, vp);
    REQUIRE(behind);
    CHECK(behind->behind);
    CHECK_FALSE(projectPoint(m, {0, 0, -5}, {0, 600}));
}

TEST_CASE("the projector follows a viewport change") {
    Camera cam;
    cam.position = {0, 0, 0};
    cam.pitch = 0;
    wb::Size vp{800, 600};
    const wb::WorldProjector proj = makeProjector(cam, [&] { return vp; });
    const wb::Vec3 p{2, 1, -6};

    const auto a = proj(p);
    REQUIRE(a);
    vp = {1100, 700};
    const auto b = proj(p);
    REQUIRE(b);

    const float th = std::tan(cam.fovY / 2);
    auto px = [&](wb::Size s) {
        return wb::Vec2{(0.5f + 0.5f * (2 / (6 * th)) / (s.w / s.h)) * s.w, (0.5f - 0.5f * (1 / (6 * th))) * s.h};
    };
    CHECK(a->viewport.x * 800 == doctest::Approx(px({800, 600}).x).epsilon(1e-4));
    CHECK(a->viewport.y * 600 == doctest::Approx(px({800, 600}).y).epsilon(1e-4));
    CHECK(b->viewport.x * 1100 == doctest::Approx(px({1100, 700}).x).epsilon(1e-4));
    CHECK(b->viewport.y * 700 == doctest::Approx(px({1100, 700}).y).epsilon(1e-4));
    CHECK(a->viewport.x != doctest::Approx(b->viewport.x));  // the aspect changed
    // A moved camera is followed too, with no rebuild.
    cam.position.x = 2;
    CHECK(proj(p)->viewport.x == doctest::Approx(0.5f).epsilon(1e-4));
}

TEST_CASE("rayThrough inverts projectPoint") {
    Camera cam;
    cam.position = {1, 5, 8};
    cam.yaw = 0.3f;
    cam.pitch = -0.4f;
    const wb::Size vp{800, 600};
    const Mat4 m = cam.viewProj(vp);
    std::mt19937 rng(5);
    std::uniform_real_distribution<float> ux(0, 800), uy(0, 600), ut(2, 30);
    for (int i = 0; i < 20; ++i) {
        const wb::Vec2 s{ux(rng), uy(rng)};
        const Ray r = cam.rayThrough(s, vp);
        const float t = ut(rng);
        const auto back = projectPoint(m, {r.origin.x + r.dir.x * t, r.origin.y + r.dir.y * t, r.origin.z + r.dir.z * t}, vp);
        REQUIRE(back);
        CHECK(std::fabs(back->viewport.x * vp.w - s.x) < 1e-3f);
        CHECK(std::fabs(back->viewport.y * vp.h - s.y) < 1e-3f);
    }
}
