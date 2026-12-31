// The dashboard's charts ease toward new data only for show: hidden they let the window idle.
#include <doctest/doctest.h>

#include <array>

#include <widgetbox/context.hpp>
#include <widgetbox/layout.hpp>

#include "charts.hpp"

TEST_CASE("a hidden chart asks for no frame while it eases, and a visible one does") {
    wb::Context ctx;
    ctx.setReducedMotionOverride(false);
    auto& page = ctx.createWindow({.size{400, 300}}).root().add<wb::Column>();
    auto& line = page.add<dashboard::Sparkline>(0);
    line.setData(std::array{1.f, 2.f, 3.f});
    const auto drawn = [&](double dt) {
        ctx.update(dt);
        const bool asked = ctx.needsRedraw();
        ctx.render();
        return asked;
    };
    for (int i = 0; i < 5; ++i) drawn(1);
    REQUIRE_FALSE(ctx.timeUntilNextTimer().has_value());
    line.setData(std::array{3.f, 1.f, 2.f});
    CHECK(drawn(0.01));
    CHECK(drawn(0.01));
    CHECK(ctx.timeUntilNextTimer() == 0.0);
    page.setVisible(false);
    drawn(0.001);
    CHECK_FALSE(drawn(0.001));
    CHECK_FALSE(ctx.timeUntilNextTimer().has_value());
    // Shown again before it is done: it goes on.
    page.setVisible(true);
    CHECK(drawn(0.001));
    CHECK(ctx.timeUntilNextTimer() == 0.0);
}
