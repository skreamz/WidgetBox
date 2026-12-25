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

namespace {

struct Box {
    bool vertical;
    float pos(const wb::Widget& w) const { return vertical ? w.bounds().y : w.bounds().x; }
    float len(const wb::Widget& w) const { return vertical ? w.bounds().h : w.bounds().w; }
};

// A Row or Column `length` long inside `pad` on every side, holding three children `size` long:
// their positions under each mode.
void checkPositions(bool vertical, float pad, float length, float size, float spacing,
                    const float (&want)[4][3]) {
    const Box axis{vertical};
    wb::Context ctx;
    const float outer = length + 2 * pad, across = 100 + 2 * pad;
    auto& w = ctx.createWindow({.size = vertical ? wb::Size{across, outer} : wb::Size{outer, across}});
    wb::Widget* box = nullptr;
    std::vector<Fixed*> kids;
    const auto fill = [&](auto& b) {
        b.setSpacing(spacing).setPadding(wb::Insets::all(pad));
        for (int i = 0; i < 3; ++i) kids.push_back(&b.template add<Fixed>(wb::Size{size, size}));
        box = &b;
    };
    if (vertical) fill(w.root().add<wb::Column>());
    else fill(w.root().add<wb::Row>());
    for (int m = 0; m < 4; ++m) {
        CAPTURE(vertical);
        CAPTURE(m);
        if (vertical) static_cast<wb::Column*>(box)->setMainAlign(kModes[m]);
        else static_cast<wb::Row*>(box)->setMainAlign(kModes[m]);
        ctx.update(0);
        for (std::size_t i = 0; i < 3; ++i) {
            CAPTURE(i);
            CHECK(std::abs(axis.pos(*kids[i]) - want[m][i]) < 0.001f);
        }
    }
}

}  // namespace

TEST_CASE("main align floors positions from a fractional origin") {
    const float want[4][3] = {{10.5f, 60.5f, 110.5f}, {90, 140, 190}, {170, 220, 270}, {10.5f, 140, 270}};
    for (bool vertical : {false, true}) checkPositions(vertical, 10.5f, 300, 40, 10, want);
}

TEST_CASE("main align floors positions with fractional child sizes") {
    const float want[4][3] = {{0, 50.3f, 100.6f}, {79, 129.3f, 179.6f}, {159, 209.3f, 259.6f}, {0, 129, 259}};
    for (bool vertical : {false, true}) checkPositions(vertical, 0, 300, 40.3f, 10, want);
}

TEST_CASE("main align never floors before the leading edge") {
    // 0.4 spare: flooring would go left of the padding.
    const float want[4][3] = {{10.5f, 50.5f, 90.5f}, {10.5f, 50.5f, 90.5f}, {10.5f, 50.5f, 90.5f}, {10.5f, 50.5f, 90.5f}};
    for (bool vertical : {false, true}) checkPositions(vertical, 10.5f, 120.4f, 40, 0, want);
}

TEST_CASE("main align space between never floors a child into the one before it") {
    // 0.8 spare: the second child's floored position would overlap the first.
    const float want[4][3] = {{0, 40.3f, 80.6f}, {0, 40.3f, 80.6f}, {0, 40.3f, 80.6f}, {0, 40.3f, 81}};
    for (bool vertical : {false, true}) checkPositions(vertical, 0, 121.7f, 40.3f, 0, want);
}

TEST_CASE("main align tolerates rounding error in the spare space") {
    // 40 units spare, computed as 39.99999.
    const float want[4][3] = {{0, 40.3f, 80.6f}, {20, 60.3f, 100.6f}, {40, 80.3f, 120.6f}, {0, 60, 120}};
    for (bool vertical : {false, true}) checkPositions(vertical, 0, 160.9f, 40.3f, 0, want);
}

TEST_CASE("main align ignores the residue a stretch leaves") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{103, 100}});
    auto& row = w.root().add<wb::Row>();
    std::vector<Fixed*> kids;
    for (int i = 0; i < 3; ++i) {
        kids.push_back(&row.add<Fixed>(wb::Size{33.7f, 40}));
        kids.back()->layout().stretch = 1;
    }
    ctx.update(0);
    const float start[3] = {kids[0]->bounds().x, kids[1]->bounds().x, kids[2]->bounds().x};
    for (auto mode : kModes) {
        CAPTURE(static_cast<int>(mode));
        row.setMainAlign(mode);
        ctx.update(0);
        for (std::size_t i = 0; i < 3; ++i) CHECK(kids[i]->bounds().x == start[i]);
    }
}
