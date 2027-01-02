// Includes only the umbrella header: it must be self-sufficient.
#include <doctest/doctest.h>

#include "widgetbox/widgetbox.hpp"

TEST_CASE("umbrella header exposes the whole public API") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{100, 100}});
    w.root().add<wb::Panel>();
    w.root().add<wb::WrapRow>();
    ctx.update(0);
    CHECK(ctx.paintWindow(w).vertices.size() > 0);
    struct S {
        float x = 0;
    } s;
    wb::PropertyClass<S> cls;
    cls.field("x", &S::x);
    CHECK(cls.bind({&s}).properties.size() == 1);
}
