#include <doctest/doctest.h>

#include <cmath>

#include "widgetbox/easing.hpp"

using wb::Ease;
using wb::Easing;
using wb::Tween;

TEST_CASE("every easing maps 0 to 0 and 1 to 1, clamps and treats NaN as 0") {
    const Ease all[] = {Ease::Linear,     Ease::Smoothstep, Ease::InQuad,  Ease::OutQuad,    Ease::InOutQuad,
                        Ease::InCubic,    Ease::OutCubic,   Ease::InOutCubic, Ease::InBack,  Ease::OutBack,
                        Ease::InOutBack,  Ease::OutElastic, Ease::OutBounce, Ease::CubicBezier};
    for (Ease e : all) {
        const Easing f{e};
        CAPTURE(static_cast<int>(e));
        CHECK(f(0) == 0);
        CHECK(f(1) == 1);
        CHECK(f(-3) == 0);
        CHECK(f(7) == 1);
        CHECK(f(NAN) == 0);
        CHECK(f(-INFINITY) == 0);
        CHECK(f(INFINITY) == 1);
        CHECK(std::isfinite(f(0.37f)));
    }
    const Easing b = Easing::cubicBezier(0.42f, 0, 0.58f, 1);
    CHECK(b(0) == 0);
    CHECK(b(1) == 1);
    CHECK(b(NAN) == 0);
}

TEST_CASE("known values") {
    CHECK(Easing{Ease::OutCubic}(0.5f) == doctest::Approx(0.875));
    CHECK(Easing{Ease::InQuad}(0.5f) == 0.25f);
    CHECK(Easing{Ease::Smoothstep}(0.25f) == doctest::Approx(0.15625));
    CHECK(Easing{Ease::InOutCubic}(0.25f) == doctest::Approx(0.0625));
    CHECK(Easing{Ease::OutBack}(0.5f) == doctest::Approx(1.0876975));
    CHECK(Easing{Ease::OutBounce}(0.5f) == doctest::Approx(0.765625));
    CHECK(Easing{Ease::Linear}(0.3f) == 0.3f);
}

TEST_CASE("cubic-bezier matches CSS") {
    CHECK(Easing::cubicBezier(0.25f, 0.1f, 0.25f, 1)(0.5f) == doctest::Approx(0.8024).epsilon(1e-3));
    CHECK(Easing::cubicBezier(0, 0, 1, 1)(0.3f) == doctest::Approx(0.3f).epsilon(1e-5));
    CHECK(Easing::cubicBezier(-1, 0, 2, 1)(0.3f) == Easing::cubicBezier(0, 0, 1, 1)(0.3f));
    const Easing e = Easing::cubicBezier(-1, 0, 2, 1);
    CHECK(e.x1 == 0);
    CHECK(e.x2 == 1);
    CHECK(e.ease == Ease::CubicBezier);
}

TEST_CASE("a tween waits for its delay, then eases to its target") {
    Tween t{.from = 0, .to = 10, .duration = 1, .delay = 0.5, .easing = Ease::Linear};
    CHECK(t.value() == 0);
    CHECK(t.advance(0.25f));
    CHECK(t.value() == 0);
    CHECK_FALSE(t.done());
    CHECK(t.advance(0.5f));
    CHECK(t.value() == doctest::Approx(2.5));
    CHECK_FALSE(t.advance(1));
    CHECK(t.value() == 10);
    CHECK(t.done());
    CHECK_FALSE(t.advance(1));
    CHECK(t.value() == 10);
}

TEST_CASE("retarget starts from the current value") {
    Tween t{.from = 0, .to = 10, .duration = 1, .easing = Ease::Linear};
    t.advance(0.5f);
    REQUIRE(t.value() == doctest::Approx(5));
    t.retarget(0, 1);
    CHECK(t.value() == doctest::Approx(5));
    CHECK_FALSE(t.done());
    t.advance(0.5f);
    CHECK(t.value() == doctest::Approx(2.5));
    t.snap(7);
    CHECK(t.done());
    CHECK(t.value() == 7);
}

TEST_CASE("degenerate timings are cleaned") {
    Tween t{.from = 1, .to = 3, .duration = NAN, .easing = Ease::Linear};
    CHECK_FALSE(t.advance(0.1f));
    CHECK(t.done());
    CHECK(t.value() == 3);

    Tween u{.from = 0, .to = 10, .duration = 1, .easing = Ease::Linear};
    u.advance(0.5f);
    CHECK(u.advance(NAN));
    CHECK(u.value() == doctest::Approx(5));
    CHECK(u.advance(-1));
    CHECK(u.value() == doctest::Approx(5));
    CHECK(u.advance(INFINITY));  // not finite: cleaned to 0, as update() cleans dt
    CHECK(u.value() == doctest::Approx(5));

    Tween v{.from = 0, .to = 10, .duration = 1, .delay = NAN, .easing = Ease::Linear};
    v.advance(0.5f);
    CHECK(v.value() == doctest::Approx(5));
    Tween w{.from = 0, .to = 10, .duration = -2, .easing = Ease::Linear};
    CHECK(w.done());
    CHECK(w.value() == 10);
}
