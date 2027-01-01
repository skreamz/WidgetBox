// A mouse resting on a disabled widget: a steady frame allocates nothing, also when something has
// the hover looked up again.
#include <cstddef>

#include <doctest/doctest.h>

#include "alloc_counter.hpp"
#include "widgetbox/widgetbox.hpp"

TEST_CASE("a mouse resting on a disabled widget allocates nothing in a steady frame") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& col = win.root().add<wb::Column>();
    auto& button = col.add<wb::Button>("Send");
    auto& other = col.add<wb::Button>("Close");
    bool has = false;
    SUBCASE("without a tooltip") {}
    SUBCASE("with a tooltip, shown") {
        button.setTooltip("Write a message first, then it can be sent to everybody here");
        has = true;
    }
    button.setEnabled(false);
    ctx.update(0);
    ctx.queueEvent(win.id(), wb::PointerEvent{.action = wb::PointerAction::Move, .pos = button.bounds().center()});
    ctx.update(0);
    ctx.update(1);
    REQUIRE((win.tooltipAnchor() == &button) == has);
    const auto frames = [&](int n) {
        for (int i = 0; i < n; ++i) {
            other.setHitTestVisible(i % 2 != 0);  // what is under the pointer is asked again
            ctx.update(1.0 / 60);
            ctx.paintWindow(win);
        }
    };
    frames(120);  // the buffers reach their size
    const std::size_t before = wb::test::allocations();
    frames(60);
    const std::size_t made = wb::test::allocations() - before;
    CHECK(made == 0);
    CHECK((win.tooltipAnchor() == &button) == has);
}
