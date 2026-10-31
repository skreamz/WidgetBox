#include <cstddef>

#include <doctest/doctest.h>

#include "alloc_counter.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/widgets.hpp"

TEST_CASE("painting a static window allocates nothing after warm-up") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& panel = win.root().add<wb::Panel>();
    panel.add<wb::Button>("OK");
    panel.add<wb::Label>("Score");
    panel.add<wb::Checkbox>("Sound");
    panel.add<wb::ProgressBar>().setValue(0.4f);
    for (int i = 0; i < 3; ++i) {
        ctx.update(1.0 / 60);
        ctx.paintWindow(win);
    }
    const std::size_t before = wb::test::allocations();
    std::size_t vertices = 0;
    for (int i = 0; i < 100; ++i) {
        ctx.update(1.0 / 60);
        vertices += ctx.paintWindow(win).vertices.size();
    }
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(vertices > 0);  // the frames painted something
}
