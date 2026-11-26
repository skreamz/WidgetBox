#include <cmath>
#include <cstddef>

#include <doctest/doctest.h>

#include "alloc_counter.hpp"
#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/touch_controls.hpp"
#include "widgetbox/widgets.hpp"

TEST_CASE("a dragged stick and a held repeating touch button allocate nothing per frame") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{800, 600}});
    auto& canvas = win.root().add<wb::Canvas>();
    // Nothing focusable: the synthesised D-pad presses and releases but moves no focus (a focus
    // move is not this path's cost).
    auto& controls = canvas.add<wb::TouchControls>();
    auto& stick = controls.add<wb::VirtualStick>();
    stick.layout().offsets = {0, 300, 300, 600};
    stick.setGamepadStick(wb::GamepadStick::Left);
    auto& button = controls.add<wb::TouchButton>("A");
    button.layout().offsets = {500, 500, 600, 600};
    button.setGamepadButton(wb::GamepadButton::X).setHold(0.25).setRepeat(0.1, 1.0 / 60);
    int moves = 0, repeats = 0;
    stick.moved.connect([&](wb::Vec2) { ++moves; });
    button.repeated.connect([&] { ++repeats; });
    ctx.setInputFamily(wb::InputFamily::Touch);
    ctx.update(0);
    using A = wb::PointerAction;
    constexpr auto T = wb::PointerType::Touch;
    ctx.queueEvent(win.id(), wb::PointerEvent{A::Down, T, {150, 450}, 0, 1});
    ctx.queueEvent(win.id(), wb::PointerEvent{A::Down, T, {550, 550}, 0, 2});
    int frame = 0;
    auto step = [&] {
        // The finger circles the base: the virtual axes change every frame.
        const float a = static_cast<float>(frame) * 0.2f;
        ctx.queueEvent(win.id(), wb::PointerEvent{A::Move, T, {150 + 60 * std::cos(a), 450 + 60 * std::sin(a)}, 0, 1});
        ++frame;
        ctx.update(1.0 / 60);
        return ctx.paintWindow(win).vertices.size();
    };
    for (int i = 0; i < 120; ++i) step();
    REQUIRE(stick.active());
    REQUIRE(button.down());
    const int movesBefore = moves, repeatsBefore = repeats;
    const std::size_t before = wb::test::allocations();
    for (int i = 0; i < 120; ++i) step();
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(moves - movesBefore >= 100);
    CHECK(repeats - repeatsBefore >= 100);
}
