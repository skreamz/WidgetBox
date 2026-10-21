// Includes only the umbrella header: it must be self-sufficient.
#include <doctest/doctest.h>

#include "widgetbox/widgetbox.hpp"

TEST_CASE("umbrella header exposes the whole public API") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{100, 100}});
    w.root().add<wb::Panel>();
    ctx.update(0);
    CHECK(ctx.paintWindow(w).vertices.size() > 0);
}
