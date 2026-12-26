#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <initializer_list>
#include <limits>
#include <memory>
#include <vector>

#include "layout_detail.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/theme.hpp"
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
    const float want[4][3] = {{10.5f, 60.5f, 110.5f}, {90, 140, 190}, {170.5f, 220.5f, 270.5f}, {10.5f, 140, 270.5f}};
    for (bool vertical : {false, true}) checkPositions(vertical, 10.5f, 300, 40, 10, want);
}

TEST_CASE("main align floors positions with fractional child sizes") {
    const float want[4][3] = {{0, 50.3f, 100.6f}, {79, 129.3f, 179.6f}, {159.1f, 209.4f, 259.7f}, {0, 129, 259.7f}};
    for (bool vertical : {false, true}) checkPositions(vertical, 0, 300, 40.3f, 10, want);
}

TEST_CASE("main align never floors before the leading edge") {
    // 0.4 spare: flooring would go left of the padding.
    const float want[4][3] = {{10.5f, 50.5f, 90.5f}, {10.5f, 50.5f, 90.5f}, {10.9f, 50.9f, 90.9f}, {10.5f, 50.5f, 90.9f}};
    for (bool vertical : {false, true}) checkPositions(vertical, 10.5f, 120.4f, 40, 0, want);
}

TEST_CASE("main align space between never floors a child into the one before it") {
    // 0.8 spare: the second child's floored position would overlap the first.
    const float want[4][3] = {{0, 40.3f, 80.6f}, {0, 40.3f, 80.6f}, {0.8f, 41.1f, 81.4f}, {0, 40.3f, 81.4f}};
    for (bool vertical : {false, true}) checkPositions(vertical, 0, 121.7f, 40.3f, 0, want);
}

TEST_CASE("main align tolerates rounding error in the spare space") {
    // 40 units spare, computed as 39.99999.
    const float want[4][3] = {{0, 40.3f, 80.6f}, {20, 60.3f, 100.6f}, {40, 80.3f, 120.6f}, {0, 60, 120.6f}};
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

namespace {

// A Row, Column or Panel (kind 0, 1, 2) at the origin inside its padding, along its own axis.
struct Strip {
    wb::Context ctx;
    wb::Widget* box = nullptr;
    bool vertical = false;
    std::vector<Fixed*> kids;

    // The children are `sizes` long; the box is `outer` long, its padding included.
    Strip(int kind, float outer, float pad, float spacing, std::initializer_list<float> sizes) : vertical(kind != 0) {
        auto& w = ctx.createWindow({.size = {2000, 2000}});
        auto& canvas = w.root().add<wb::Canvas>();
        const auto fill = [&](auto& b) {
            b.setSpacing(spacing);
            for (float s : sizes) kids.push_back(&b.template add<Fixed>(wb::Size{s, s}));
            box = &b;
        };
        if (kind == 0) fill(canvas.add<wb::Row>().setPadding(wb::Insets::all(pad)));
        else if (kind == 1) fill(canvas.add<wb::Column>().setPadding(wb::Insets::all(pad)));
        else {
            auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());  // a Panel's padding is its style's
            theme->rule({"Panel"}, {.padding = wb::Insets::all(pad)});
            ctx.setTheme(theme);
            fill(canvas.add<wb::Panel>());
        }
        if (vertical) box->layout().preferred = wb::Size{200, outer};
        else box->layout().preferred = wb::Size{outer, 200};
    }
    void align(wb::MainAlign a) {
        if (auto* r = dynamic_cast<wb::Row*>(box)) r->setMainAlign(a);
        else if (auto* c = dynamic_cast<wb::Column*>(box)) c->setMainAlign(a);
        else static_cast<wb::Panel*>(box)->setMainAlign(a);
        ctx.update(0);
    }
    float at(std::size_t i) const { return vertical ? kids[i]->bounds().y : kids[i]->bounds().x; }
    float end(std::size_t i) const { return at(i) + (vertical ? kids[i]->bounds().h : kids[i]->bounds().w); }
};

}  // namespace

TEST_CASE("main align space between ends the last child exactly at the trailing edge") {
    for (int kind : {0, 1, 2}) {
        CAPTURE(kind);
        {
            // A fractional length: 300.75 less 120 and 20 leaves 160.75, half of it 80.375.
            Strip s(kind, 300.75f, 0, 10, {40, 40, 40});
            s.align(wb::MainAlign::SpaceBetween);
            CHECK(s.at(0) == 0);
            CHECK(s.at(1) == 130);
            CHECK(s.end(2) == 300.75f);
        }
        {
            // Fractional children and a fractional origin.
            Strip s(kind, 321, 10.5f, 10, {40.25f, 40.25f, 29.75f});
            s.align(wb::MainAlign::SpaceBetween);
            CHECK(s.at(0) == 10.5f);
            CHECK(s.at(1) == std::floor(s.at(1)));
            CHECK(s.end(2) == 310.5f);
        }
        {
            // The trailing margin of the last child is kept clear.
            Strip s(kind, 300.5f, 0, 10, {40, 40.25f});
            s.kids[1]->layout().margin = wb::Insets::all(5.5f);
            s.align(wb::MainAlign::SpaceBetween);
            CHECK(s.at(0) == 0);
            CHECK(s.end(1) == 295);
        }
        {
            // The last one shown counts, not a hidden one after it.
            Strip s(kind, 300.5f, 0, 10, {40, 40, 40});
            s.kids[2]->setVisible(false);
            s.align(wb::MainAlign::SpaceBetween);
            CHECK(s.at(0) == 0);
            CHECK(s.end(1) == 300.5f);
        }
    }
}

TEST_CASE("main align end puts the group exactly at the trailing edge") {
    for (int kind : {0, 1, 2}) {
        CAPTURE(kind);
        {
            Strip s(kind, 300.75f, 0, 10, {40, 40.25f});
            s.align(wb::MainAlign::End);
            CHECK(s.at(0) == 210.5f);
            CHECK(s.at(1) == 260.5f);
            CHECK(s.end(1) == 300.75f);
        }
        {
            Strip s(kind, 321, 10.5f, 10, {40.25f});
            s.kids[0]->layout().margin = wb::Insets::all(5.5f);
            s.align(wb::MainAlign::End);
            CHECK(s.end(0) == 305);
        }
    }
}

TEST_CASE("main align space between leaves a single child at a fractional leading edge") {
    for (int kind : {0, 1, 2}) {
        CAPTURE(kind);
        Strip s(kind, 300.75f, 10.5f, 10, {40.25f});
        s.align(wb::MainAlign::SpaceBetween);
        CHECK(s.at(0) == 10.5f);
    }
}

TEST_CASE("main align in an infinite rect is Start") {
    constexpr float inf = std::numeric_limits<float>::infinity();
    for (int kind : {0, 1, 2}) {
        Strip s(kind, 300, 0, 10, {40, 40, 40});
        for (auto mode : kModes) {
            CAPTURE(kind);
            CAPTURE(static_cast<int>(mode));
            const wb::Rect r = s.vertical ? wb::Rect{0, 0, 200, inf} : wb::Rect{0, 0, inf, 200};
            s.align(mode);
            // The widget's own arrange takes an infinite length as none: the children shrink away.
            s.box->arrange(r);
            for (std::size_t i = 0; i < 3; ++i) CHECK(s.at(i) == 10.f * static_cast<float>(i));
            // The shared arrange has no end to align to.
            wb::detail::arrangeBoxChildren(*s.box, s.vertical, r, 10, mode);
            for (std::size_t i = 0; i < 3; ++i) CHECK(s.at(i) == 50.f * static_cast<float>(i));
        }
    }
}

TEST_CASE("main align space between never passes the trailing edge nor overlaps") {
    std::srand(1);
    for (int kind : {0, 1, 2}) {
        CAPTURE(kind);
        float past = -1, overlap = -1;
        for (int run = 0; run < 1500; ++run) {
            Strip s(kind, 100, 0, 0, {20, 20, 20, 20});
            float sum = 0;
            for (Fixed* k : s.kids) {
                const float size = 10 + static_cast<float>(std::rand() % 2000) * 0.01f;
                k->s = {size, size};
                sum += size;
            }
            const float from = static_cast<float>(std::rand() % 30) * 0.33f;
            const float outer = sum + static_cast<float>(std::rand() % 60) * 0.001f;
            wb::detail::arrangeBoxChildren(*s.box, s.vertical, s.vertical ? wb::Rect{0, from, 200, outer}
                                                                          : wb::Rect{from, 0, outer, 200},
                                           0, wb::MainAlign::SpaceBetween);
            past = std::max(past, s.end(3) - (from + outer));
            for (std::size_t i = 1; i < 4; ++i) overlap = std::max(overlap, s.end(i - 1) - s.at(i));
        }
        CHECK(past < 0.0001f);
        CHECK(overlap < 0.0001f);
    }
}

TEST_CASE("main align places a child with an aspect ratio in its slot") {
    for (int kind : {0, 1, 2}) {
        CAPTURE(kind);
        Strip s(kind, 300, 0, 10, {40, 40, 40});
        // A Row 200 across gives the ratio box its height, a Column its width: 40 x 20 or 20 x 40.
        wb::LayoutParams& lp = s.kids[1]->layout();
        lp.aspectRatio = s.vertical ? 0.5f : 2.f;
        lp.crossAlign = wb::Align::Start;
        (s.vertical ? lp.preferred.h : lp.preferred.w) = 40.f;
        const Expected want[] = {{wb::MainAlign::Start, 0, 50, 100},
                                 {wb::MainAlign::Center, 80, 130, 180},
                                 {wb::MainAlign::End, 160, 210, 260},
                                 {wb::MainAlign::SpaceBetween, 0, 130, 260}};
        for (const Expected& e : want) {
            CAPTURE(static_cast<int>(e.align));
            s.align(e.align);
            CHECK(s.at(0) == e.a);
            CHECK(s.at(1) == e.b);
            CHECK(s.end(1) == e.b + 40);
            CHECK(s.at(2) == e.c);
            const wb::Rect b = s.kids[1]->bounds();
            CHECK((s.vertical ? b.w : b.h) == 20);
        }
    }
}

TEST_CASE("main align with an aspect child that overflows is Start") {
    for (int kind : {0, 1, 2}) {
        CAPTURE(kind);
        Strip s(kind, 60, 0, 10, {40, 40, 40});
        s.kids[1]->layout().aspectRatio = 1.f;
        for (Fixed* k : s.kids) (s.vertical ? k->layout().minSize.h : k->layout().minSize.w) = 40.f;
        s.align(wb::MainAlign::Start);
        const float at[] = {s.at(0), s.at(1), s.at(2)};
        CHECK(at[0] == 0);
        CHECK(s.end(2) > 60);
        for (auto mode : kModes) {
            CAPTURE(static_cast<int>(mode));
            s.align(mode);
            for (std::size_t i = 0; i < 3; ++i) CHECK(s.at(i) == at[i]);
        }
    }
}
