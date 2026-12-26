// Measured rows whose heights are known allocate nothing, neither where they are only placed nor in
// whole updates that scroll over them and bind them.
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

TEST_CASE("placing measured rows that are already known allocates nothing") {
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
}

TEST_CASE("updates that scroll over known measured rows allocate nothing") {
    Rig rig;
    rig.visit();
    const auto count = [&](auto offset) {
        const std::size_t before = wb::test::allocations();
        for (int i = 0; i < 200; ++i) {
            rig.list.setScrollOffset({0, offset(i)});
            rig.ctx.update(0);
        }
        return wb::test::allocations() - before;
    };
    // Within the rows that are bound, and far, where others are bound. The first rounds warm up what
    // the updates reuse.
    const auto within = [&] { return count([](int i) { return 1000 + static_cast<float>(i % 8); }); };
    const auto far = [&] { return count([&](int i) { return rig.offset(i); }); };
    for (int i = 0; i < 4; ++i) within();
    const std::size_t measuredWithin = within();
    CHECK(measuredWithin == 0);
    CHECK(rig.list.scrollOffset().y == 1007);
    for (int i = 0; i < 4; ++i) far();
    const std::size_t measuredFar = far();
    CHECK(measuredFar == 0);
    std::vector<float> heights;
    for (std::size_t i = 0; i < 200; ++i) heights.push_back(rig.list.itemRect(i).h);
    rig.list.setRowHeights([&](wb::ItemKey k) { return heights[static_cast<std::size_t>(k)]; });
    rig.ctx.update(0);
    within();
    CHECK(measuredWithin <= within());
    far();
    CHECK(measuredFar <= far());
}
