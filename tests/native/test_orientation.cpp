// Platform::setOrientation: the request reaches the platform's sources, and Android's values.
#include <memory>
#include <vector>

#include <doctest/doctest.h>

#include <widgetbox/context.hpp>
#include <widgetbox/native.hpp>

#include "native_detail.hpp"

using wb::ScreenOrientation;

TEST_CASE("orientation: Android's requested orientation of each") {
    CHECK(wb::native::androidOrientation(ScreenOrientation::Any) == -1);
    CHECK(wb::native::androidOrientation(ScreenOrientation::Portrait) == 7);
    CHECK(wb::native::androidOrientation(ScreenOrientation::Landscape) == 6);
}

TEST_CASE("orientation: the request reaches a source that has one, and only then counts as passed on") {
    struct Turning final : wb::native::detail::Source {
        std::vector<ScreenOrientation>& asked;
        explicit Turning(std::vector<ScreenOrientation>& a) : asked(a) {}
        bool setOrientation(ScreenOrientation o) override {
            asked.push_back(o);
            return true;
        }
    };
    wb::Context ctx;
    wb::native::Platform p(ctx);
    CHECK_FALSE(p.setOrientation(ScreenOrientation::Portrait));  // the desktop
    std::vector<ScreenOrientation> asked;
    wb::native::detail::PlatformAccess::addSource(p, std::make_unique<Turning>(asked));
    CHECK(p.setOrientation(ScreenOrientation::Landscape));
    CHECK(asked == std::vector<ScreenOrientation>{ScreenOrientation::Landscape});
}
