#include <doctest/doctest.h>

#include <cmath>
#include <initializer_list>
#include <vector>

#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"

namespace {

struct Fixed : wb::Widget {
    wb::Size s;
    explicit Fixed(wb::Size size) : s(size) {}
    wb::Size measure(wb::Size) override { return s; }
};

constexpr wb::MainAlign kModes[] = {wb::MainAlign::Start, wb::MainAlign::Center, wb::MainAlign::End,
                                    wb::MainAlign::SpaceBetween};

// Adds `n` 40 x 40 children.
std::vector<Fixed*> three(wb::Widget& box, int n = 3) {
    std::vector<Fixed*> out;
    for (int i = 0; i < n; ++i) out.push_back(&box.add<Fixed>(wb::Size{40, 40}));
    return out;
}

struct Expected {
    wb::MainAlign align;
    float a, b, c;
};
constexpr Expected kThree[] = {{wb::MainAlign::Start, 0, 50, 100},
                               {wb::MainAlign::Center, 80, 130, 180},
                               {wb::MainAlign::End, 160, 210, 260},
                               {wb::MainAlign::SpaceBetween, 0, 130, 260}};

}  // namespace

TEST_CASE("main align places a row's children") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{300, 100}});
    auto& row = w.root().add<wb::Row>();
    row.setSpacing(10);
    const auto kids = three(row);
    CHECK(row.mainAlign() == wb::MainAlign::Start);
    for (const auto& e : kThree) {
        CAPTURE(static_cast<int>(e.align));
        row.setMainAlign(e.align);
        CHECK(row.mainAlign() == e.align);
        ctx.update(0);
        CHECK(kids[0]->bounds().x == e.a);
        CHECK(kids[1]->bounds().x == e.b);
        CHECK(kids[2]->bounds().x == e.c);
        for (auto* k : kids) CHECK(k->bounds().w == 40);
    }
}

TEST_CASE("main align places a column's children") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{100, 300}});
    auto& col = w.root().add<wb::Column>();
    col.setSpacing(10);
    const auto kids = three(col);
    for (const auto& e : kThree) {
        CAPTURE(static_cast<int>(e.align));
        col.setMainAlign(e.align);
        CHECK(col.mainAlign() == e.align);
        ctx.update(0);
        CHECK(kids[0]->bounds().y == e.a);
        CHECK(kids[1]->bounds().y == e.b);
        CHECK(kids[2]->bounds().y == e.c);
    }
}

TEST_CASE("main align places a panel's children inside its padding") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{200, 600}});
    auto& canvas = w.root().add<wb::Canvas>();
    auto& panel = canvas.add<wb::Panel>();
    panel.setSpacing(10);
    const auto kids = three(panel);
    ctx.update(0);
    const wb::Insets pad = panel.style().padding;
    panel.layout().preferred.w = 100.f;
    panel.layout().preferred.h = 300.f + pad.top + pad.bottom;
    for (const auto& e : kThree) {
        CAPTURE(static_cast<int>(e.align));
        panel.setMainAlign(e.align);
        CHECK(panel.mainAlign() == e.align);
        ctx.update(0);
        const float top = panel.bounds().y + pad.top;
        CHECK(kids[0]->bounds().y - top == e.a);
        CHECK(kids[1]->bounds().y - top == e.b);
        CHECK(kids[2]->bounds().y - top == e.c);
    }
}

TEST_CASE("main align with one child") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{300, 100}});
    auto& row = w.root().add<wb::Row>();
    row.setSpacing(10);
    const auto kids = three(row, 1);
    const float x[] = {0, 130, 260, 0};
    for (int i = 0; i < 4; ++i) {
        CAPTURE(i);
        row.setMainAlign(kModes[i]);
        ctx.update(0);
        CHECK(kids[0]->bounds().x == x[i]);
    }
}

TEST_CASE("main align with stretch") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{300, 100}});
    auto& row = w.root().add<wb::Row>();
    row.setSpacing(10);
    const auto kids = three(row);
    kids[1]->layout().stretch = 1;
    for (auto mode : kModes) {
        CAPTURE(static_cast<int>(mode));
        row.setMainAlign(mode);
        ctx.update(0);
        CHECK(kids[0]->bounds().x == 0);
        CHECK(kids[1]->bounds().x == 50);
        CHECK(kids[1]->bounds().w == 200);
        CHECK(kids[2]->bounds().x == 260);
    }
    // Capped at 60: 140 are left over.
    kids[1]->layout().maxSize.w = 60;
    row.setMainAlign(wb::MainAlign::Center);
    ctx.update(0);
    CHECK(kids[1]->bounds().w == 60);
    CHECK(kids[0]->bounds().x == 70);
    CHECK(kids[1]->bounds().x == 120);
    CHECK(kids[2]->bounds().x == 190);
}

TEST_CASE("main align ignores hidden children") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{300, 100}});
    auto& row = w.root().add<wb::Row>();
    row.setSpacing(10).setPadding({});
    const auto kids = three(row);
    kids[1]->setVisible(false);
    row.setMainAlign(wb::MainAlign::SpaceBetween);
    ctx.update(0);
    CHECK(kids[0]->bounds().x == 0);
    CHECK(kids[2]->bounds().x == 260);
}

TEST_CASE("main align counts child margins as used space") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{300, 100}});
    auto& row = w.root().add<wb::Row>();
    const auto kids = three(row, 2);
    kids[0]->layout().margin = {5, 0, 15, 0};
    row.setMainAlign(wb::MainAlign::End);
    ctx.update(0);
    CHECK(kids[0]->bounds().x == 205);
    CHECK(kids[1]->bounds().x == 260);
}

TEST_CASE("main align overflow starts at the leading edge") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{100, 100}});
    auto& row = w.root().add<wb::Row>();
    row.setSpacing(10);
    const auto kids = three(row);
    for (auto* k : kids) k->layout().minSize.w = 40;
    for (auto mode : kModes) {
        CAPTURE(static_cast<int>(mode));
        row.setMainAlign(mode);
        ctx.update(0);
        CHECK(kids[0]->bounds().x == 0);
        CHECK(kids[1]->bounds().x == 50);
        CHECK(kids[2]->bounds().x == 100);
    }
}

TEST_CASE("main align lands on whole units") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{301, 100}});
    auto& row = w.root().add<wb::Row>();
    row.setSpacing(10);
    const auto kids = three(row);
    for (auto mode : {wb::MainAlign::Center, wb::MainAlign::SpaceBetween}) {
        CAPTURE(static_cast<int>(mode));
        row.setMainAlign(mode);
        ctx.update(0);
        for (auto* k : kids) CHECK(k->bounds().x == std::floor(k->bounds().x));
    }
    // SpaceBetween still ends at the far edge: 161 spare, split 80 and 81.
    CHECK(kids[1]->bounds().x == 130);
    CHECK(kids[2]->bounds().x + kids[2]->bounds().w == 301);
}

TEST_CASE("main align in an unbounded axis is Start") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{100, 300}});
    auto& area = w.root().add<wb::ScrollArea>();
    auto& col = area.add<wb::Column>();
    col.setSpacing(10);
    const auto kids = three(col);
    for (auto mode : kModes) {
        CAPTURE(static_cast<int>(mode));
        col.setMainAlign(mode);
        ctx.update(0);
        CHECK(kids[0]->bounds().y == 0);
        CHECK(kids[1]->bounds().y == 50);
        CHECK(kids[2]->bounds().y == 100);
    }
}
