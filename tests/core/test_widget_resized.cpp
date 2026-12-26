#include <doctest/doctest.h>

#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"

namespace {

// Records every size a signal emits.
struct Sizes {
    std::vector<wb::Size> got;
    void watch(wb::Signal<wb::Size>& s) {
        s.connect([this](wb::Size sz) { got.push_back(sz); });
    }
};

// Arranges its children at a trial width first (as a scroll area tries with and without a
// scroll bar) when `trial` is set, then over its whole box.
struct TwoPass : wb::Widget {
    bool trial = false;
    void arrange(wb::Rect r) override {
        Widget::arrange(r);
        for (const auto& c : children()) {
            if (trial) c->arrange({r.x, r.y, r.w / 2.f, r.h});
            c->arrange(r);
        }
    }
};

// Arranges its children before its own bounds (Widget::arrange last).
struct ChildFirst : wb::Widget {
    void arrange(wb::Rect r) override {
        for (const auto& c : children()) c->arrange({r.x, r.y, r.w / 2.f, r.h});
        Widget::arrange(r);
    }
};

bool same(wb::Size a, wb::Size b) { return a.w == b.w && a.h == b.h; }

}  // namespace

TEST_CASE("resized fires on the first layout and on a size change, not on a move") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size = {400, 300}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& leaf = canvas.add<wb::test::CountingLeaf>();
    leaf.layout().offsets = {10, 10, 110, 60};
    Sizes s;
    s.watch(leaf.resized);
    ctx.update(0);
    REQUIRE(s.got.size() == 1);
    CHECK(same(s.got[0], {100, 50}));

    // A move keeps the size: nothing.
    leaf.layout().offsets = {30, 40, 130, 90};
    ctx.update(0);
    CHECK(leaf.bounds().x == 30);
    CHECK(s.got.size() == 1);

    leaf.layout().offsets = {30, 40, 230, 90};
    ctx.update(0);
    REQUIRE(s.got.size() == 2);
    CHECK(same(s.got[1], {200, 50}));
}

TEST_CASE("no resized when the size is unchanged") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size = {400, 300}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& leaf = canvas.add<wb::test::CountingLeaf>();
    leaf.layout().offsets = {0, 0, 100, 50};
    ctx.update(0);
    // Connected after its first layout: the next change, not a replay.
    Sizes s;
    s.watch(leaf.resized);
    leaf.invalidateLayout();
    canvas.invalidateLayout();
    ctx.update(0);
    win.root().invalidateLayout();
    ctx.update(0);
    CHECK(leaf.arranges > 0);
    CHECK(s.got.empty());
}

TEST_CASE("a size that changes and changes back within one pass emits nothing") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size = {400, 300}});
    auto& twice = win.root().add<TwoPass>();
    auto& leaf = twice.add<wb::test::CountingLeaf>();
    ctx.update(0);
    Sizes s;
    s.watch(leaf.resized);
    // The trial arrange gives another size; the final one gives the old size back.
    twice.trial = true;
    twice.invalidateLayout();
    ctx.update(0);
    CHECK(leaf.arranges >= 2);
    CHECK(s.got.empty());
}

TEST_CASE("the root's resized follows the window") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size = {400, 300}});
    ctx.setUserScale(2);
    ctx.update(0);
    Sizes root, window;
    root.watch(win.root().resized);
    window.watch(win.resized);
    win.resize({800, 600});
    CHECK(root.got.empty());  // emitted by the update, outside the resize
    ctx.update(0);
    REQUIRE(root.got.size() == 1);
    CHECK(same(root.got[0], {400, 300}));  // layout units
    CHECK(same(root.got[0], win.layoutSize()));
    REQUIRE(window.got.size() == 1);
    CHECK(same(window.got[0], {800, 600}));  // logical
    ctx.update(0);
    CHECK(root.got.size() == 1);
}

TEST_CASE("resized handler that relayouts settles in one update") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size = {800, 300}});
    auto& row = win.root().add<wb::Row>();
    auto& a = row.add<wb::test::CountingLeaf>(wb::Size{100, 10});
    auto& b = row.add<wb::test::CountingLeaf>(wb::Size{100, 10});
    int emits = 0;
    win.root().resized.connect([&](wb::Size sz) {
        ++emits;
        a.setVisible(sz.w >= 500, wb::Transition::Immediate);
    });
    ctx.update(0);
    const float firstX = a.bounds().x;
    REQUIRE(b.bounds().x > firstX);
    const int before = emits;

    win.resize({400, 300});
    ctx.update(0);
    CHECK(emits == before + 1);
    CHECK_FALSE(a.visible());
    CHECK(b.bounds().x == firstX);  // the second round laid the row out again
    ctx.update(0);
    CHECK(emits == before + 1);

    // Back: the child shows and the sibling moves back in the same update.
    win.resize({800, 300});
    ctx.update(0);
    CHECK(emits == before + 2);
    CHECK(a.visible());
    CHECK(b.bounds().x > firstX);
}

TEST_CASE("resized handler that resizes a child emits the child's in the same update, after the second layout round") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size = {400, 300}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& outer = canvas.add<wb::Canvas>();
    outer.layout().offsets = {0, 0, 200, 100};
    auto& inner = outer.add<wb::test::CountingLeaf>();
    inner.layout().offsets = {0, 0, 50, 50};
    std::vector<const char*> order;
    outer.resized.connect([&](wb::Size sz) {
        order.push_back("outer");
        inner.layout().offsets = {0, 0, sz.w / 2.f, 50};
    });
    inner.resized.connect([&](wb::Size) { order.push_back("inner"); });
    ctx.update(0);
    // Parents first; the handler's change is laid out in round 2 and emitted there.
    REQUIRE(order.size() >= 2);
    CHECK(order[0] == std::string_view("outer"));
    CHECK(order[1] == std::string_view("inner"));
    CHECK(inner.bounds().w == 100);
    const auto n = order.size();
    ctx.update(0);
    CHECK(order.size() == n);
}

TEST_CASE("resized is emitted parents first whatever the arrange order") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size = {400, 300}});
    auto& outer = win.root().add<ChildFirst>();
    auto& a = outer.add<ChildFirst>();
    auto& a1 = a.add<wb::test::CountingLeaf>();
    auto& b = outer.add<wb::test::CountingLeaf>();
    std::vector<const wb::Widget*> order;
    for (wb::Widget* w : {static_cast<wb::Widget*>(&b), static_cast<wb::Widget*>(&a1),
                          static_cast<wb::Widget*>(&a), static_cast<wb::Widget*>(&outer)})
        w->resized.connect([&order, w](wb::Size) { order.push_back(w); });
    ctx.update(0);
    // Pre-order: outer, a, a1, b.
    REQUIRE(order.size() == 4);
    CHECK(order[0] == &outer);
    CHECK(order[1] == &a);
    CHECK(order[2] == &a1);
    CHECK(order[3] == &b);
}

TEST_CASE("resized handler removing its widget") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size = {400, 300}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& a = canvas.add<wb::test::CountingLeaf>();
    auto& b = canvas.add<wb::test::CountingLeaf>();
    a.layout().offsets = {0, 0, 50, 50};
    b.layout().offsets = {0, 60, 50, 110};
    int bEmits = 0;
    a.resized.connect([&](wb::Size) {
        a.remove(wb::Transition::Immediate);
        b.remove(wb::Transition::Immediate);
    });
    b.resized.connect([&](wb::Size) { ++bEmits; });
    ctx.update(0);
    CHECK(canvas.children().empty());
    CHECK(bEmits == 0);  // removal pending: not signalled
    ctx.update(0);
}

TEST_CASE("Window::resized fires with the logical size") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size = {400, 300}});
    Sizes s;
    s.watch(win.resized);
    win.resize({400, 300});
    CHECK(s.got.empty());
    win.resize({640, 480});
    REQUIRE(s.got.size() == 1);
    CHECK(same(s.got[0], {640, 480}));
    CHECK(same(s.got[0], win.size()));
    win.resize({640, 480});
    CHECK(s.got.size() == 1);
}

TEST_CASE("the resized signals after a handler that throws come on the next update") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size = {200, 100}});
    auto& col = win.root().add<wb::Column>();
    std::vector<int> got;
    wb::Label* l[3];
    bool boom = false;
    for (int i = 0; i < 3; ++i) {
        l[i] = &col.add<wb::Label>("x");
        l[i]->resized.connect([&, i](wb::Size) {
            got.push_back(i);
            if (i == 0 && std::exchange(boom, false)) throw std::runtime_error("app");
        });
    }
    ctx.update(0);
    got.clear();
    boom = true;
    win.resize({300, 100});
    SUBCASE("each once") {
        CHECK_THROWS_AS(ctx.update(0), std::runtime_error);
        CHECK(got == std::vector<int>{0});
        ctx.update(0);
        CHECK(got == std::vector<int>{0, 1, 2});
        ctx.update(0);
        CHECK(got.size() == 3);
        // And they are queued again as before.
        win.resize({250, 100});
        ctx.update(0);
        CHECK(got == std::vector<int>{0, 1, 2, 0, 1, 2});
    }
    SUBCASE("one destroyed meanwhile") {
        CHECK_THROWS_AS(ctx.update(0), std::runtime_error);
        l[1]->remove(wb::Transition::Immediate);
        ctx.update(0);
        CHECK(got == std::vector<int>{0, 2});
    }
}
