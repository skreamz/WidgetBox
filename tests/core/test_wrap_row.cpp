// WrapRow: children of different widths on as many lines as they need.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"
#include "widgetbox/wrap_row.hpp"

namespace {

using wb::Align;
using wb::MainAlign;
using wb::Rect;
using wb::Size;
using wb::test::CountingLeaf;
constexpr float kInf = std::numeric_limits<float>::infinity();
constexpr float kNan = std::numeric_limits<float>::quiet_NaN();

// Never inlined, so gcc -O3 does not devirtualize speculatively (see tests/core/test_hud.cpp).
#if defined(__GNUC__)
#define WB_TEST_NOINLINE __attribute__((noinline))
#else
#define WB_TEST_NOINLINE
#endif

// Wraps as a text does: narrower than `size`, it is higher; never narrower than `word`.
struct Wrapping : wb::Widget {
    Size size{40, 10};
    float word = 10;
    Wrapping(Size s, float w) : size(s), word(w) {}
    WB_TEST_NOINLINE Size measure(Size available) override {
        if (!(available.w < size.w)) return size;
        const float w = std::max(available.w, word);
        return {w, size.h * std::ceil(size.w / w)};
    }
};

// Measures its child without a width or a height, and then arranges it 100 wide.
struct Unbounded : wb::Widget {
    Size first;
    WB_TEST_NOINLINE void arrange(Rect r) override {
        Widget::arrange(r);
        wb::Widget& child = *children().front();
        first = child.measureCached({kInf, kInf});
        child.arrangeCached({r.x, r.y, 100, r.h});
    }
};

// A WrapRow alone in a window, without a parent that lays it out: place() does.
struct Rig {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{1000, 600}});
    wb::WrapRow& row = win.overlay().add<wb::WrapRow>();
    CountingLeaf& leaf(float w, float h = 20) { return row.add<CountingLeaf>(Size{w, h}); }
    void place(float w, float h = 200) { row.arrange({0, 0, w, h}); }
};

}  // namespace

TEST_CASE("wrap row: its settings") {
    Rig r;
    CHECK(r.row.typeName() == "WrapRow");
    CHECK_FALSE(r.row.hitTestVisible());
    CHECK(r.row.role() == wb::Role::Generic);
    CHECK(r.row.spacing() == 8);
    CHECK(r.row.lineSpacing() == 8);
    CHECK(r.row.padding() == wb::Insets{});
    CHECK(r.row.mainAlign() == MainAlign::Start);
    CHECK(r.row.lineCount() == 0);
    r.row.setSpacing(5);
    CHECK(r.row.lineSpacing() == 5);  // as the spacing, until it is set
    r.row.setLineSpacing(5).setSpacing(3).setPadding({1, 2, 3, 4}).setMainAlign(MainAlign::End);
    CHECK(r.row.spacing() == 3);
    CHECK(r.row.lineSpacing() == 5);
    CHECK(r.row.padding() == wb::Insets{1, 2, 3, 4});
    CHECK(r.row.mainAlign() == MainAlign::End);
}

TEST_CASE("wrap row: a full line is followed by another") {
    Rig r;
    auto& a = r.leaf(40);
    auto& b = r.leaf(50);
    auto& c = r.leaf(60);
    r.place(110);
    CHECK(r.row.lineCount() == 2);
    CHECK(a.bounds() == Rect{0, 0, 40, 20});
    CHECK(b.bounds() == Rect{48, 0, 50, 20});
    CHECK(c.bounds() == Rect{0, 28, 60, 20});
    r.row.setSpacing(12).setLineSpacing(3);
    r.place(110);
    CHECK(b.bounds().x == 52);
    CHECK(c.bounds().y == 23);
    r.row.setSpacing(21);  // 40 + 21 + 50 = 111
    r.place(110);
    CHECK(r.row.lineCount() == 3);
}

TEST_CASE("wrap row: margins count for what fits") {
    Rig r;
    r.row.setSpacing(10);
    auto& a = r.leaf(40);
    auto& b = r.leaf(40);
    a.layout().margin = {5, 3, 5, 4};
    r.place(100);
    CHECK(r.row.lineCount() == 1);
    CHECK(a.bounds() == Rect{5, 3, 40, 20});
    CHECK(b.bounds() == Rect{60, 0, 40, 27});
    b.layout().margin.right = 1;
    r.place(100);
    CHECK(r.row.lineCount() == 2);
    CHECK(b.bounds() == Rect{0, 37, 40, 20});
}

TEST_CASE("wrap row: padding") {
    Rig r;
    r.row.setSpacing(10).setPadding({7, 5, 3, 2});
    auto& a = r.leaf(40);
    auto& b = r.leaf(40);
    r.place(100);
    CHECK(a.bounds() == Rect{7, 5, 40, 20});
    CHECK(b.bounds() == Rect{57, 5, 40, 20});
    CHECK(r.row.measure({100, kInf}) == Size{100, 27});
    CHECK(r.row.measure({99, kInf}) == Size{50, 57});
    r.place(99);
    CHECK(b.bounds() == Rect{7, 35, 40, 20});
}

TEST_CASE("wrap row: a child wider than the row gets the row's width") {
    Rig r;
    r.row.setSpacing(0);
    auto& a = r.leaf(30);
    auto& text = r.row.add<Wrapping>(Size{250, 10}, 20.f);
    auto& fixed = r.leaf(150);
    auto& last = r.leaf(30);
    fixed.layout().margin.left = 10;
    r.place(100);
    CHECK(r.row.lineCount() == 4);
    CHECK(a.bounds() == Rect{0, 0, 30, 20});
    CHECK(text.bounds() == Rect{0, 20, 100, 30});
    CHECK(fixed.bounds() == Rect{10, 50, 90, 20});
    CHECK(last.bounds() == Rect{0, 70, 30, 20});
    CHECK(r.row.measure({100, kInf}) == Size{100, 90});
    // A minimum wins over the row's width, and what follows still starts a line.
    fixed.layout().minSize.w = 120;
    r.place(100);
    CHECK(fixed.bounds() == Rect{10, 50, 120, 20});
    CHECK(last.bounds().y == 70);
}

TEST_CASE("wrap row: a stretch shares what is left in its own line") {
    Rig r;
    r.row.setSpacing(10);
    auto& a = r.leaf(40);
    auto& b = r.leaf(20);
    auto& c = r.leaf(80);
    auto& d = r.leaf(50);
    b.layout().stretch = 1;
    r.place(100);
    REQUIRE(r.row.lineCount() == 3);
    CHECK(a.bounds().w == 40);
    CHECK(b.bounds() == Rect{50, 0, 50, 20});
    CHECK(c.bounds().w == 80);
    CHECK(d.bounds().w == 50);
    a.layout().stretch = 2;
    r.place(100);
    CHECK(a.bounds().w == 60);  // 30 left: 20 and 10
    CHECK(b.bounds() == Rect{70, 0, 30, 20});
    b.layout().maxSize.w = 25;
    r.place(100);
    CHECK(a.bounds().w == 65);
    CHECK(b.bounds().w == 25);
}

TEST_CASE("wrap row: a line's height is that at its children's final widths") {
    Rig r;
    r.row.setSpacing(0);
    auto& a = r.leaf(40, 8);
    auto& text = r.row.add<Wrapping>(Size{120, 10}, 20.f);
    text.layout().preferred.w = 0.f;
    text.layout().stretch = 1;
    auto& next = r.leaf(100);
    r.place(100);
    CHECK(text.bounds() == Rect{40, 0, 60, 20});
    CHECK(a.bounds().h == 20);
    CHECK(next.bounds().y == 20);
    CHECK(r.row.measure({100, kInf}).h == 40);
}

TEST_CASE("wrap row: hidden children take no room") {
    Rig r;
    auto& a = r.leaf(40);
    auto& b = r.leaf(100);
    auto& c = r.leaf(40);
    b.setVisible(false, wb::Transition::Immediate);
    r.place(90);
    CHECK(r.row.lineCount() == 1);
    CHECK(c.bounds().x == 48);
    a.setVisible(false, wb::Transition::Immediate);
    c.setVisible(false, wb::Transition::Immediate);
    r.place(90);
    CHECK(r.row.lineCount() == 0);
    CHECK(r.row.measure({90, kInf}) == Size{0, 0});
}

TEST_CASE("wrap row: measure") {
    Rig r;
    r.row.setSpacing(10);
    r.leaf(40);
    r.leaf(50, 30);
    r.row.add<Wrapping>(Size{90, 10}, 25.f);
    CHECK(r.row.measure({120, kInf}) == Size{100, 50});
    CHECK(r.row.measure({95, 5}) == Size{90, 80});
    for (const float w : {kInf, -kInf, kNan}) CHECK(r.row.measure({w, 100}) == Size{200, 30});
    CHECK(r.row.measure({0, 100}).w == 50);  // min-content: the widest child, the text at its word
    // So a Row that keeps it at its min-content gives it that.
    auto& box = r.win.overlay().add<wb::Row>();
    auto& inner = box.add<wb::WrapRow>();
    inner.add<CountingLeaf>(Size{40, 10});
    inner.add<CountingLeaf>(Size{50, 10});
    inner.layout().minContent = true;
    box.add<CountingLeaf>(Size{300, 10});
    box.arrange({0, 0, 60, 100});
    CHECK(inner.bounds().w == 50);
    CHECK(inner.lineCount() == 2);
}

TEST_CASE("wrap row: preferred, minimum and maximum sizes") {
    Rig r;
    r.row.setSpacing(0);
    auto& a = r.leaf(40);
    auto& b = r.leaf(40);
    auto& c = r.leaf(40);
    a.layout().preferred = Size{60, 30};
    b.layout().minSize = {50, 10};
    c.layout().maxSize = {30, 15};
    r.place(140);
    CHECK(r.row.lineCount() == 1);
    CHECK(a.bounds() == Rect{0, 0, 60, 30});
    CHECK(b.bounds() == Rect{60, 0, 50, 30});
    CHECK(c.bounds() == Rect{110, 0, 30, 15});
    r.place(139);
    CHECK(r.row.lineCount() == 2);
}

TEST_CASE("wrap row: a minContent child keeps its widest word's width") {
    Rig r;
    r.row.setSpacing(0);
    auto& a = r.leaf(30);
    auto& text = r.row.add<Wrapping>(Size{200, 10}, 130.f);
    auto& last = r.leaf(30);
    r.place(100);
    CHECK(text.bounds() == Rect{0, 20, 100, 20});
    text.layout().minContent = true;
    r.place(100);
    CHECK(r.row.lineCount() == 3);
    CHECK(a.bounds() == Rect{0, 0, 30, 20});
    CHECK(text.bounds() == Rect{0, 20, 130, 20});
    CHECK(last.bounds() == Rect{0, 40, 30, 20});
    CHECK(r.row.measure({100, kInf}) == Size{130, 60});
}

TEST_CASE("wrap row: an aspect ratio") {
    Rig r;
    r.row.setSpacing(0);
    auto& a = r.leaf(40);
    auto& b = r.leaf(40, 40);
    a.layout().aspectRatio = 2;
    r.place(80);
    CHECK(a.bounds() == Rect{0, 10, 40, 20});  // in a line of 40: in the middle, as in a Row
    CHECK(b.bounds() == Rect{40, 0, 40, 40});
    a.layout().stretch = 1;
    r.place(240);
    CHECK(a.bounds() == Rect{0, 0, 200, 100});  // the width it gets gives the height
    a.layout().stretch = 0;
    a.layout().preferred.w = 400.f;
    r.place(100);
    CHECK(a.bounds() == Rect{0, 0, 100, 50});
    CHECK(b.bounds().y == 50);
}

TEST_CASE("wrap row: crossAlign places a child in its line") {
    Rig r;
    r.row.setSpacing(0);
    r.leaf(100, 30);
    r.leaf(20, 40);
    const std::vector<std::pair<Align, Rect>> at{{Align::Start, {20, 30, 10, 10}},
                                                 {Align::Center, {20, 45, 10, 10}},
                                                 {Align::End, {20, 60, 10, 10}},
                                                 {Align::Fill, {20, 30, 10, 40}}};
    auto& c = r.leaf(10, 10);
    for (const auto& [align, want] : at) {
        c.layout().crossAlign = align;
        r.place(100);
        CHECK(c.bounds() == want);
    }
}

TEST_CASE("wrap row: main align, for each line") {
    Rig r;
    r.row.setSpacing(10);
    auto& a = r.leaf(40);
    auto& b = r.leaf(25);
    auto& c = r.leaf(50);
    struct Want {
        MainAlign align;
        float a, b, c;
    };
    // 75 and 50 of 100. A centred group starts on a whole unit.
    for (const Want& w : {Want{MainAlign::Start, 0, 50, 0}, Want{MainAlign::Center, 12, 62, 25},
                          Want{MainAlign::End, 25, 75, 50}, Want{MainAlign::SpaceBetween, 0, 75, 0}}) {
        r.row.setMainAlign(w.align);
        r.place(100);
        CHECK(a.bounds().x == w.a);
        CHECK(b.bounds().x == w.b);
        CHECK(c.bounds().x == w.c);
    }
}

TEST_CASE("wrap row: right to left") {
    Rig r;
    r.ctx.setLayoutDirection(wb::LayoutDirection::RightToLeft);
    r.row.setSpacing(10).setPadding({6, 0, 4, 0});
    auto& a = r.leaf(40);
    auto& b = r.leaf(25);
    auto& c = r.leaf(50);
    a.layout().margin.left = 2;
    r.row.arrange({20, 0, 110, 100});
    CHECK(a.bounds() == Rect{82, 0, 40, 20});  // 130 - 6 - 2 - 40
    CHECK(b.bounds() == Rect{47, 0, 25, 20});
    CHECK(c.bounds() == Rect{74, 30, 50, 20});
    r.row.setMainAlign(MainAlign::End);
    r.row.arrange({20, 0, 110, 100});
    CHECK(b.bounds().x == 24);
    CHECK(c.bounds() == Rect{24, 30, 50, 20});
}

TEST_CASE("wrap row: its height is right in the first frame") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{100, 400}});
    wb::WrapRow* row = nullptr;
    wb::Widget* after = nullptr;
    Unbounded* unbounded = nullptr;
    const auto fill = [&](wb::Widget& parent) {
        row = &parent.add<wb::WrapRow>();
        for (int i = 0; i < 5; ++i) row->add<CountingLeaf>(Size{40, 20});
    };
    float height = 76;  // three lines of two, and two gaps
    SUBCASE("in a ScrollArea") {
        auto& area = win.root().add<wb::ScrollArea>();
        area.layout().stretch = 1;
        fill(area);
        after = &area.add<CountingLeaf>();
    }
    SUBCASE("in a Column") {
        auto& col = win.root().add<wb::Column>();
        fill(col);
        after = &col.add<CountingLeaf>();
    }
    SUBCASE("in a Column that is measured without a width") {
        unbounded = &win.root().add<Unbounded>();
        auto& col = unbounded->add<wb::Column>();
        fill(col);
        after = &col.add<CountingLeaf>();
    }
    SUBCASE("in a Row with a stretch") {
        auto& col = win.root().add<wb::Column>();
        auto& line = col.add<wb::Row>();
        fill(line);
        row->layout().stretch = 1;
        row->layout().preferred.w = 0.f;
        line.add<CountingLeaf>(Size{30, 10});
        after = &col.add<CountingLeaf>();
        height = 132;  // 70 wide: five lines of one, and four gaps
    }
    SUBCASE("in a Panel") {
        auto& col = win.root().add<wb::Column>();
        auto& panel = col.add<wb::Panel>();
        panel.setStylePatch(wb::StylePatch{.padding = wb::Insets{5, 0, 5, 0}});
        fill(panel);
        after = &col.add<CountingLeaf>();
    }
    ctx.update(0);
    REQUIRE(row);
    if (unbounded) CHECK(unbounded->first == Size{232, 30});  // one line, and `after` below it
    CHECK(row->bounds().h == height);
    CHECK(after->bounds().y == row->bounds().y + height);
    CHECK(row->children().back()->bounds().y + 20 == row->bounds().y + height);
}

TEST_CASE("wrap row: a width that fits exactly stays on one line") {
    for (const float scale : {1.f, 1.25f, 1.5f}) {
        CAPTURE(scale);
        for (const char* text : {"a", "tag", "a longer tag"}) {
            CAPTURE(std::string(text));
            wb::Context ctx;
            ctx.setUserScale(scale);
            auto& win = ctx.createWindow({.size{1800, 600}});
            // As wide as it measures itself, and then at a fraction of a unit across.
            auto& col = win.root().add<wb::Column>();
            col.setPadding({0.3f, 0, 0, 0});
            auto& row = col.add<wb::WrapRow>();
            row.setSpacing(3.3f).setPadding({1.1f, 0, 2.7f, 0});
            row.layout().crossAlign = Align::Center;
            for (int i = 0; i < 7; ++i) {
                auto& label = row.add<wb::Label>(text);
                label.setWrap(true);
                label.layout().margin = {0.1f, 0, 0.7f, 0};
            }
            ctx.update(0);
            CHECK(row.lineCount() == 1);
            const float line = row.children()[0]->bounds().h;
            for (const auto& c : row.children()) CHECK(c->bounds().h == line);
            // Its window exactly as wide.
            const float natural = row.measure({kInf, kInf}).w;
            col.setPadding({});
            win.resize({natural * scale, 600});
            ctx.update(0);
            CHECK(row.lineCount() == 1);
            CHECK(row.bounds().h == doctest::Approx(line));
            win.resize({(natural - 0.5f) * scale, 600});
            ctx.update(0);
            CHECK(row.lineCount() == 2);
        }
    }
}

TEST_CASE("wrap row: resizing keeps the order") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 600}});
    auto& row = win.root().add<wb::WrapRow>();
    for (int i = 0; i < 12; ++i) row.add<CountingLeaf>(Size{static_cast<float>(20 + i * 7 % 31), 10});
    const auto check = [&](float width) {
        CAPTURE(width);
        win.resize({width, 600});
        ctx.update(0);
        int lines = 1;
        for (std::size_t i = 1; i < row.children().size(); ++i) {
            const Rect was = row.children()[i - 1]->bounds(), now = row.children()[i]->bounds();
            if (now.y == was.y) {
                CHECK(now.x == was.x + was.w + 8);
            } else {
                ++lines;
                CHECK(now.x == 0);
                CHECK(now.y == was.y + 18);
                CHECK(was.x + was.w + 8 + now.w > width);
            }
        }
        CHECK(row.lineCount() == lines);
        CHECK(row.measure({width, kInf}).h == static_cast<float>(lines * 18 - 8));
    };
    for (float w = 400; w > 55; w -= 13) check(w);
    for (float w = 60; w < 420; w += 17) check(w);
}
