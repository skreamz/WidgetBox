// Scrolling a list allocates nothing, neither where its rows are only placed nor in whole updates,
// which bind them: uniform rows keep no storage per row, and rows with the app's heights only read
// theirs. test_alloc_item_views.cpp has the other views.
#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "alloc_counter.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/list_view.hpp"

namespace {

struct Rig {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    wb::ListView& list = win.root().add<wb::ListView>();
    Rig() {
        list.setRowHeight(20);
        list.setModel(std::make_shared<wb::StringListModel>(std::vector<std::string>(1000, "row")));
        ctx.update(0);
    }
    // Places the rows at many offsets, and reads their places back.
    std::size_t place() {
        std::size_t rows = 0;
        for (int i = 0; i < 200; ++i) {
            list.setScrollOffset({0, static_cast<float>((i * 137) % 15000)});
            rows += list.indexAt({10, 100}).value_or(0) + (list.itemRect(500).h > 0 ? 1u : 0u);
        }
        return rows;
    }
    // Allocations of a whole scroll, the rows bound in each update.
    std::size_t scroll() {
        const std::size_t before = wb::test::allocations();
        for (int i = 0; i < 100; ++i) {
            list.setScrollOffset({0, static_cast<float>((i * 137) % 15000)});
            ctx.update(0);
        }
        return wb::test::allocations() - before;
    }
};

}  // namespace

TEST_CASE("uniform rows allocate nothing while scrolling") {
    Rig rig;
    rig.scroll();
    rig.place();
    const std::size_t before = wb::test::allocations();
    const std::size_t rows = rig.place();
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(rows > 0);
    for (int i = 0; i < 6; ++i) rig.scroll();
    const std::size_t updates = rig.scroll();
    CHECK(updates == 0);
}

TEST_CASE("rows of different heights allocate nothing while scrolling") {
    Rig rig;
    rig.list.setRowHeights([](wb::ItemKey k) { return k % 2 == 0 ? 20.f : 30.f; });
    rig.ctx.update(0);
    rig.scroll();
    rig.place();
    const std::size_t before = wb::test::allocations();
    const std::size_t rows = rig.place();
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(rows > 0);
    // Whole updates, the binding included.
    for (int i = 0; i < 6; ++i) rig.scroll();
    const std::size_t updates = rig.scroll();
    CHECK(updates == 0);
}
