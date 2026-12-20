// Design-resolution scaling: wb::fitScale.
#include <doctest/doctest.h>

#include <limits>

#include "widgetbox/scale_preset.hpp"

using wb::ScaleFit;
using wb::fitScale;

TEST_CASE("fitScale Contain takes the smaller axis ratio") {
    CHECK(fitScale({1920, 1080}, {1280, 720}, ScaleFit::Contain) == doctest::Approx(1.5f));
    CHECK(fitScale({1000, 1000}, {1280, 720}, ScaleFit::Contain) == doctest::Approx(1000.f / 1280.f));
    CHECK(fitScale({1280, 720}, {1280, 720}, ScaleFit::Contain) == doctest::Approx(1.f));
}

TEST_CASE("fitScale Cover takes the larger axis ratio") {
    CHECK(fitScale({1000, 1000}, {1280, 720}, ScaleFit::Cover) == doctest::Approx(1000.f / 720.f));
    CHECK(fitScale({1920, 1080}, {1280, 720}, ScaleFit::Cover) == doctest::Approx(1.5f));
}

TEST_CASE("fitScale Width and Height use one axis only") {
    CHECK(fitScale({1000, 1000}, {1280, 720}, ScaleFit::Width) == doctest::Approx(1000.f / 1280.f));
    CHECK(fitScale({1000, 1000}, {1280, 720}, ScaleFit::Height) == doctest::Approx(1000.f / 720.f));
    // The other axis may be anything, even 0.
    CHECK(fitScale({640, 0}, {1280, 0}, ScaleFit::Width) == doctest::Approx(0.5f));
    CHECK(fitScale({0, 360}, {0, 720}, ScaleFit::Height) == doctest::Approx(0.5f));
}

TEST_CASE("fitScale gives 1 for a zero, negative or non-finite size") {
    const float inf = std::numeric_limits<float>::infinity();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    for (ScaleFit fit : {ScaleFit::Contain, ScaleFit::Cover, ScaleFit::Width, ScaleFit::Height}) {
        CAPTURE(static_cast<int>(fit));
        CHECK(fitScale({1920, 1080}, {0, 0}, fit) == 1.f);
        CHECK(fitScale({0, 0}, {1280, 720}, fit) == 1.f);
        CHECK(fitScale({1920, 1080}, {-1280, -720}, fit) == 1.f);
        CHECK(fitScale({-1920, -1080}, {1280, 720}, fit) == 1.f);
        CHECK(fitScale({1920, 1080}, {inf, inf}, fit) == 1.f);
        CHECK(fitScale({nan, nan}, {1280, 720}, fit) == 1.f);
        CHECK(fitScale({inf, inf}, {1280, 720}, fit) == 1.f);
    }
    // Contain and Cover need both axes.
    CHECK(fitScale({1920, 1080}, {1280, 0}, ScaleFit::Contain) == 1.f);
    CHECK(fitScale({1920, 0}, {1280, 720}, ScaleFit::Cover) == 1.f);
    CHECK(fitScale({1920, nan}, {1280, 720}, ScaleFit::Contain) == 1.f);
}

TEST_CASE("fitScale stays within the user scale range") {
    CHECK(fitScale({1, 1}, {100000, 100000}, ScaleFit::Contain) == doctest::Approx(1.f / 64.f));
    CHECK(fitScale({100000, 100000}, {1, 1}, ScaleFit::Contain) == doctest::Approx(64.f));
}
