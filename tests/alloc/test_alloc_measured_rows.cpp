// Scrolling over measured rows whose heights are known allocates nothing.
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

// A content that is as high as its row's number says.
struct Bar : wb::Widget {
    float height = 20;
    wb::Size measure(wb::Size) override { return {10, height}; }
};

struct Rig {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    wb::ListView& list = win.root().add<wb::ListView>();
    Rig() {
        list.setRowHeight(20);
        list.setModel(std::make_shared<wb::StringListModel>(std::vector<std::string>(200, "row")));
        list.setDelegate({[](wb::ViewItem& it) -> wb::Widget& { return it.add<Bar>(); },
                          [](wb::ViewItem& it, wb::Widget& w) {
                              static_cast<Bar&>(w).height = static_cast<float>(12 + it.index() % 7 * 9);
                              w.invalidateLayout();
                          }});
        list.setRowSizing(wb::RowSizing::Measured);
        ctx.update(0);
    }
    float offset(int i) const { return static_cast<float>((i * 37) % 6000); }
    // Every row bound, and so measured, at least once.
    void visit() {
        for (std::size_t i = 0; i < 200; i += 2) {
            list.scrollToIndex(i, wb::RevealAlign::Start);
            ctx.update(0);
        }
    }
};

}  // namespace

TEST_CASE("scrolling measured rows that are already known allocates nothing") {
    Rig rig;
    rig.visit();
    std::size_t rows = 0;
    const auto place = [&] {
        for (int i = 0; i < 200; ++i) {
            rig.list.setScrollOffset({0, rig.offset(i)});
            rows += rig.list.indexAt({10, 100}).value_or(0) + (rig.list.itemRect(100).h > 0 ? 1u : 0u);
        }
    };
    place();
    rig.ctx.update(0);
    std::size_t before = wb::test::allocations();
    place();
    CHECK(wb::test::allocations() - before == 0);
    CHECK(rows > 0);
    // Updates that arrange the view and measure its bound rows, with no row to bind.
    rig.list.setScrollOffset({0, 1000});
    for (int i = 0; i < 4; ++i) {
        rig.list.invalidateLayout();
        rig.ctx.update(0);
    }
    before = wb::test::allocations();
    for (int i = 0; i < 20; ++i) {
        rig.list.invalidateLayout();
        rig.ctx.update(0);
    }
    CHECK(wb::test::allocations() - before == 0);
}
