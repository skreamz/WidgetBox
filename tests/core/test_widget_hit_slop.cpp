// Widget::setHitSlop (gap batch 2): presses and hover find a widget a little outside its bounds.
#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <limits>

#include "animation_detail.hpp"
#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/touch_controls.hpp"
#include "widgetbox/widgets.hpp"

std::size_t wb::TestAccess::slopChildren(const Widget& w) { return w.visual_ ? w.visual_->slopChildren : 0; }

namespace {

using A = wb::PointerAction;
using wb::Insets;
using wb::Vec2;
constexpr auto T = wb::PointerType::Touch;
constexpr auto M = wb::PointerType::Mouse;

template <class W>
W& place(W& w, float x0, float y0, float x1, float y1) {
    w.layout().offsets = {x0, y0, x1, y1};
    return w;
}

// Counts the pointer Downs it is offered.
struct Pad : wb::Widget {
    int downs = 0;
    bool handleEvent(const wb::Event& e) override {
        const auto* p = std::get_if<wb::PointerEvent>(&e);
        if (!p || p->action != A::Down) return false;
        ++downs;
        return true;
    }
};

// A Pad that sets its slop before it has a parent.
struct SlopPad : Pad {
    SlopPad() { setHitSlop(Insets::all(3)); }
};

// A not hit-test visible Canvas over the root, and pad A over {100, 100}-{200, 150}.
struct Slop {
    wb::Context ctx;
    wb::Window& win;
    wb::Canvas& canvas;
    Pad& a;
    Slop() : win(ctx.createWindow({.size{800, 600}})), canvas(win.root().add<wb::Canvas>()), a(add(100, 100, 200, 150)) {
        ctx.update(0);
    }
    Pad& add(float x0, float y0, float x1, float y1) { return place(canvas.add<Pad>(), x0, y0, x1, y1); }
    wb::Widget* at(Vec2 p, wb::PointerType t = T) {
        ctx.update(0);
        return wb::TestAccess::hitTest(win, p, t);
    }
    void tap(Vec2 p) {
        ctx.queueEvent(win.id(), wb::PointerEvent{A::Down, T, p, 0, 1});
        ctx.queueEvent(win.id(), wb::PointerEvent{A::Up, T, p, 0, 1});
        ctx.update(0);
    }
};

}  // namespace

TEST_CASE("a press inside a widget's hit slop finds it, and one past the slop does not") {
    Slop f;
    CHECK(f.a.hitSlop() == Insets{});
    CHECK(&f.a.setHitSlop(Insets::all(10)) == &f.a);
    CHECK(f.a.hitSlop() == Insets::all(10));
    f.tap({206, 125});
    CHECK(f.a.downs == 1);
    f.tap({212, 125});
    CHECK(f.a.downs == 1);
    f.tap({150, 92});  // above
    f.tap({94, 157});  // the corner, inside both edges' slop
    CHECK(f.a.downs == 3);
    CHECK(f.at({150, 88}) == nullptr);
}

TEST_CASE("a sibling's real bounds win over a hit slop") {
    Slop f;
    f.a.setHitSlop(Insets::all(20));
    Pad& b = f.add(215, 100, 300, 150);
    CHECK(f.at({210, 125}) == &f.a);  // in A's slop, outside B
    CHECK(f.at({216, 125}) == &b);    // in A's slop and in B's bounds
    // Also when the sibling is below the slop owner in paint order.
    Pad& plain = f.add(400, 100, 500, 150);
    Pad& above = f.add(505, 100, 600, 150);
    above.setHitSlop(Insets::all(20));
    CHECK(f.at({495, 125}) == &plain);
    CHECK(f.at({502, 125}) == &above);
}

TEST_CASE("of two overlapping slops the nearest bounds win, and a tie goes to the topmost") {
    Slop f;
    f.a.setHitSlop(Insets::all(30));
    Pad& c = f.add(240, 100, 300, 150);
    c.setHitSlop(Insets::all(30));
    CHECK(f.at({215, 125}) == &f.a);  // 15 from A, 25 from C
    CHECK(f.at({225, 125}) == &c);    // 25 from A, 15 from C
    CHECK(f.at({220, 125}) == &c);    // a tie: C is above A
    // Nested: a slop owner inside another container in the same canvas.
    auto& box = place(f.canvas.add<wb::Canvas>(), 0, 300, 800, 600);
    Pad& d = place(box.add<Pad>(), 100, 100, 200, 150);  // {100, 400}-{200, 450}
    d.setHitSlop(Insets::all(10));
    CHECK(f.at({205, 445}) == &d);
}

TEST_CASE("a hidden, disabled, input-excluded or hit-test invisible slop owner is never hit") {
    Slop f;
    f.a.setHitSlop(Insets::all(10));
    SUBCASE("hidden") { f.a.setVisible(false, wb::Transition::Immediate); }
    SUBCASE("hidden ancestor") { f.canvas.setVisible(false, wb::Transition::Immediate); }
    SUBCASE("disabled") { f.a.setEnabled(false); }
    SUBCASE("disabled ancestor") { f.canvas.setEnabled(false); }
    SUBCASE("input-excluded") { wb::TestAccess::setInputExcluded(f.a, true); }
    SUBCASE("not hit-test visible") { f.a.setHitTestVisible(false); }
    CHECK(f.at({206, 125}) == nullptr);
    f.tap({206, 125});
    CHECK(f.a.downs == 0);
}

TEST_CASE("hover follows the hit slop") {
    Slop f;
    f.a.setHitSlop(Insets::all(10));
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{A::Move, M, {206, 125}, 0, 0});
    f.ctx.update(0);
    CHECK(f.a.state().has(wb::WidgetState::Hovered));
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{A::Move, M, {250, 300}, 0, 0});
    f.ctx.update(0);
    CHECK_FALSE(f.a.state().has(wb::WidgetState::Hovered));
    // A slop set under a resting pointer re-hovers after the next layout.
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{A::Move, M, {150, 165}, 0, 0});
    f.ctx.update(0);
    CHECK_FALSE(f.a.state().has(wb::WidgetState::Hovered));
    f.a.setHitSlop(Insets::all(20));
    f.ctx.update(0);
    CHECK(f.a.state().has(wb::WidgetState::Hovered));
}

TEST_CASE("negative and NaN hit slop insets count as 0") {
    Slop f;
    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    f.a.setHitSlop(Insets{-5, nan, 10, -1});
    CHECK(f.a.hitSlop() == Insets{0, 0, 10, 0});
    CHECK(f.at({95, 125}) == nullptr);
    CHECK(f.at({150, 95}) == nullptr);
    CHECK(f.at({150, 152}) == nullptr);
    CHECK(f.at({206, 125}) == &f.a);
    f.a.setHitSlop(Insets::all(nan));
    CHECK(f.a.hitSlop() == Insets{});
    CHECK(wb::TestAccess::slopChildren(f.canvas) == 0);
}

TEST_CASE("the hit test's skip argument leaves out a slop owner's subtree") {
    Slop f;
    f.a.setHitSlop(Insets::all(10));
    f.ctx.update(0);
    CHECK(wb::TestAccess::hitTest(f.win, {206, 125}, T) == &f.a);
    CHECK(wb::TestAccess::hitTest(f.win, {206, 125}, T, &f.a) == nullptr);
    CHECK(wb::TestAccess::hitTest(f.win, {206, 125}, T, &f.canvas) == nullptr);
}

TEST_CASE("a parent counts its children with a hit slop through slop changes, moves and removal") {
    Slop f;
    using wb::TestAccess;
    CHECK(TestAccess::slopChildren(f.canvas) == 0);
    CHECK_FALSE(TestAccess::hasVisual(f.a));  // no slop allocates nothing
    f.a.setHitSlop(Insets{});
    CHECK_FALSE(TestAccess::hasVisual(f.a));
    f.a.setHitSlop(Insets::all(4));
    CHECK(TestAccess::slopChildren(f.canvas) == 1);
    f.a.setHitSlop(Insets{0, 0, 8, 0});
    CHECK(TestAccess::slopChildren(f.canvas) == 1);
    Pad& b = f.add(300, 300, 350, 350);
    b.setHitSlop(Insets::all(4));
    CHECK(TestAccess::slopChildren(f.canvas) == 2);
    auto& other = f.ctx.createWindow({.size{400, 400}});
    b.moveTo(other.root());
    CHECK(TestAccess::slopChildren(f.canvas) == 1);
    CHECK(TestAccess::slopChildren(other.root()) == 1);
    b.remove(wb::Transition::Immediate);
    f.ctx.update(0);
    CHECK(TestAccess::slopChildren(other.root()) == 0);
    f.a.setHitSlop(Insets{});
    CHECK(TestAccess::slopChildren(f.canvas) == 0);
    // A child added with a slop already set counts at once.
    auto& c = place(f.canvas.add<SlopPad>(), 600, 0, 700, 50);
    CHECK(TestAccess::slopChildren(f.canvas) == 1);
    c.moveTo(f.canvas, 0);  // a reorder under the same parent
    CHECK(TestAccess::slopChildren(f.canvas) == 1);
    CHECK(f.at({702, 25}) == &c);
    c.remove(wb::Transition::Immediate);
    f.ctx.update(0);
    CHECK(TestAccess::slopChildren(f.canvas) == 0);
}

TEST_CASE("a TouchButton's slop inside a TouchControls beats a full-screen game view below it") {
    Slop f;
    Pad& game = f.add(0, 0, 800, 600);  // hit-test visible, under the controls
    auto& controls = place(f.canvas.add<wb::TouchControls>(), 0, 0, 800, 600);
    controls.setAlwaysVisible(true);
    auto& gas = place(controls.add<wb::TouchButton>("GAS"), 400, 400, 500, 500);
    gas.setHitSlop(Insets::all(12));
    f.ctx.update(0);
    CHECK(f.at({508, 450}) == &gas);
    CHECK(f.at({516, 450}) == &game);
    CHECK(f.at({300, 300}) == &game);
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{A::Down, T, {508, 450}, 0, 1});
    f.ctx.update(0);
    CHECK(gas.down());
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{A::Up, T, {508, 450}, 0, 1});
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{A::Down, T, {516, 450}, 0, 2});
    f.ctx.update(0);
    CHECK_FALSE(gas.down());
    CHECK(game.downs == 1);
    // A widget painted above the controls still wins with its real bounds.
    Pad& above = f.add(505, 440, 520, 460);
    f.ctx.update(0);
    CHECK(f.at({508, 450}) == &above);
}

TEST_CASE("a Slide::Release TouchButton counts its hit slop as inside") {
    Slop f;
    auto& tb = place(f.canvas.add<wb::TouchButton>("A"), 400, 400, 500, 500);
    tb.setSlide(wb::TouchButton::Slide::Release).setHitSlop(Insets::all(20));
    f.ctx.setInputFamily(wb::InputFamily::Touch);
    f.ctx.update(0);
    auto touch = [&](A a, Vec2 p) {
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{a, T, p, 0, 3});
        f.ctx.update(0);
    };
    touch(A::Down, {510, 450});  // a press in the slop
    CHECK(tb.down());
    touch(A::Move, {515, 450});
    CHECK(tb.down());
    touch(A::Move, {525, 450});
    CHECK_FALSE(tb.down());
    touch(A::Up, {525, 450});
}

TEST_CASE("Window::widgetAt is the routing hit test: slop, modal region and empty space") {
    Slop f;
    f.a.setHitSlop(Insets::all(10));
    f.ctx.update(0);
    CHECK(f.win.widgetAt({150, 125}) == &f.a);
    CHECK(f.win.widgetAt({206, 125}, T) == &f.a);  // in the slop
    CHECK(f.win.widgetAt({206, 125}) == wb::TestAccess::hitTest(f.win, {206, 125}, M));
    CHECK(f.win.widgetAt({400, 400}) == nullptr);  // the Canvas is not hit-test visible
    // A capture does not change the answer: it says what is there.
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{A::Down, T, {150, 125}, 0, 1});
    f.ctx.update(0);
    Pad& b = f.add(300, 100, 400, 150);
    f.ctx.update(0);
    CHECK(f.win.widgetAt({350, 125}, T) == &b);
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{A::Up, T, {150, 125}, 0, 1});
    f.ctx.update(0);
    // Outside a modal's region nothing is hit.
    f.win.pushModal(b);
    CHECK(f.win.widgetAt({150, 125}) == nullptr);
    CHECK(f.win.widgetAt({350, 125}) == &b);
    f.win.popModal(b);
    CHECK(f.win.widgetAt({150, 125}) == &f.a);
}
