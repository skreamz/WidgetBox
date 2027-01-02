// A WrapRow's own measure and arrange allocate nothing once it has seen its children.
#include <cstddef>

#include <doctest/doctest.h>

#include "alloc_counter.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/wrap_row.hpp"

namespace {

struct Chip : wb::Widget {
    float width;
    explicit Chip(float w) : width(w) {}
    wb::Size measure(wb::Size) override { return {width, 20}; }
};

}  // namespace

TEST_CASE("wrap row: a steady frame allocates nothing") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 400}});
    auto& row = win.root().add<wb::WrapRow>();
    for (int i = 0; i < 20; ++i) row.add<Chip>(static_cast<float>(30 + i * 7 % 40)).layout().stretch = static_cast<float>(i % 2);
    for (int i = 0; i < 4; ++i) ctx.update(0);
    std::size_t before = wb::test::allocations();
    for (int i = 0; i < 20; ++i) ctx.update(0);
    const std::size_t idle = wb::test::allocations() - before;
    CHECK(idle == 0);

    // Laid out anew each time, at another width: on other lines. Called here, as its parent's own
    // layout allocates.
    before = wb::test::allocations();
    float height = 0;
    int lines = 0;
    for (int i = 0; i < 50; ++i) {
        const float width = static_cast<float>(150 + i % 5 * 40);
        height += row.measure({width, 400}).h;
        row.arrange({0, 0, width, 400});
        lines += row.lineCount();
    }
    const std::size_t laidOut = wb::test::allocations() - before;
    CHECK(laidOut == 0);
    CHECK(height > 0);
    CHECK(lines > 100);
}
