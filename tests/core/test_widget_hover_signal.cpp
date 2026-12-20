#include <doctest/doctest.h>

#include <string>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"

namespace {

void move(wb::Context& c, wb::Window& w, wb::Vec2 p) {
    c.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Move, wb::PointerType::Mouse, p});
    c.update(0);
}

template <class T>
T& place(T& w, float x0, float y0, float x1, float y1) {
    w.layout().offsets = {x0, y0, x1, y1};
    return w;
}

// "name:1" for enter, "name:0" for leave, in emission order.
struct Log {
    std::vector<std::string> got;
    void watch(wb::Widget& w, std::string name) {
        w.hoverChanged.connect([this, name](bool in) { got.push_back(name + (in ? ":1" : ":0")); });
    }
};

// A 400 x 200 window. Card a (hit-test visible) at (10,10)-(190,110) with child a1 at (20,20)-(80,80) inside it;
// card b at (210,10)-(390,110) with child b1 at the same place inside it.
struct HoverFixture {
    wb::Context ctx;
    wb::Window& win;
    wb::Canvas& canvas;
    wb::Canvas& a;
    wb::Widget& a1;
    wb::Canvas& b;
    wb::Widget& b1;
    HoverFixture()
        : win(ctx.createWindow({.size{400, 200}})), canvas(win.root().add<wb::Canvas>()),
          a(place(canvas.add<wb::Canvas>(), 10, 10, 190, 110)), a1(place(a.add<wb::Widget>(), 20, 20, 80, 80)),
          b(place(canvas.add<wb::Canvas>(), 210, 10, 390, 110)), b1(place(b.add<wb::Widget>(), 20, 20, 80, 80)) {
        a.setHitTestVisible(true);  // a Canvas is not hit by default; the cards are
        b.setHitTestVisible(true);
        ctx.update(0);
    }
};

}  // namespace

TEST_CASE("hoverChanged fires true on enter and false on leave") {
    HoverFixture f;
    Log log;
    log.watch(f.a, "a");
    move(f.ctx, f.win, {150, 100});  // the card, not the child
    CHECK(log.got == std::vector<std::string>{"a:1"});
    CHECK(f.a.hoverChanged.size() == 1);
    move(f.ctx, f.win, {50, 50});  // into the child: still within the card
    move(f.ctx, f.win, {150, 100});
    CHECK(log.got == std::vector<std::string>{"a:1"});
    move(f.ctx, f.win, {200, 150});  // out
    CHECK(log.got == std::vector<std::string>{"a:1", "a:0"});
}

TEST_CASE("order is innermost first, leaves before enters") {
    HoverFixture f;
    Log log;
    log.watch(f.canvas, "canvas");
    log.watch(f.a, "a");
    log.watch(f.a1, "a1");
    log.watch(f.b, "b");
    log.watch(f.b1, "b1");
    move(f.ctx, f.win, {50, 50});
    CHECK(log.got == std::vector<std::string>{"a1:1", "a:1", "canvas:1"});
    log.got.clear();
    move(f.ctx, f.win, {250, 50});
    CHECK(log.got == std::vector<std::string>{"a1:0", "a:0", "b1:1", "b:1"});
}

TEST_CASE("no signal for a widget being destroyed") {
    HoverFixture f;
    Log log;
    log.watch(f.a, "a");
    log.watch(f.a1, "a1");
    move(f.ctx, f.win, {50, 50});
    log.got.clear();
    f.a1.remove();  // outside an update: destroyed at once
    f.ctx.update(0);
    for (const auto& s : log.got) CHECK(s.rfind("a1", 0) != 0);
    CHECK(f.a.children().empty());

    // A handler that removes another widget whose signal is queued after its own: that one is
    // pending removal and is skipped.
    Log log2;
    log2.watch(f.b, "b");
    auto& b1 = f.b1;
    b1.hoverChanged.connect([&](bool in) {
        if (!in) f.b.remove();
    });
    log2.watch(b1, "b1");
    move(f.ctx, f.win, {250, 50});
    log2.got.clear();
    move(f.ctx, f.win, {395, 190});  // leaves b1 and b: b1's handler removes b
    CHECK(log2.got == std::vector<std::string>{"b1:0"});
    CHECK(f.canvas.children().size() == 1);
}

TEST_CASE("hoverChanged handler removing the widget") {
    HoverFixture f;
    Log log;
    log.watch(f.a, "a");
    int calls = 0;
    f.a1.hoverChanged.connect([&](bool) {
        ++calls;
        f.a1.remove();
    });
    move(f.ctx, f.win, {50, 50});
    CHECK(calls == 1);
    CHECK(f.a.children().empty());
    move(f.ctx, f.win, {150, 100});
    move(f.ctx, f.win, {200, 150});
    CHECK(calls == 1);
    CHECK(log.got.front() == "a:1");
    CHECK(log.got.back() == "a:0");
}

TEST_CASE("setVisible(false) on the hovered widget's parent fires false") {
    HoverFixture f;
    Log log;
    log.watch(f.a, "a");
    log.watch(f.a1, "a1");
    move(f.ctx, f.win, {50, 50});
    log.got.clear();
    f.a.setVisible(false);
    f.ctx.update(0);
    CHECK(log.got == std::vector<std::string>{"a1:0", "a:0"});
}
