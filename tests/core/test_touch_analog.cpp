// Analog TouchButton (gap batch 2): value(), valueChanged and the virtual pad axis.
#include <doctest/doctest.h>

#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/touch_controls.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using A = wb::PointerAction;
using wb::GamepadAxis;
using wb::Vec2;
using Analog = wb::TouchButton::Analog;
constexpr auto T = wb::PointerType::Touch;

void queue(wb::Context& c, wb::Window& w, A a, Vec2 p, std::uint64_t id) {
    c.queueEvent(w.id(), wb::PointerEvent{a, T, p, 0, id});
}
void touch(wb::Context& c, wb::Window& w, A a, Vec2 p, std::uint64_t id) {
    queue(c, w, a, p, id);
    c.update(0);
}

template <class W>
W& place(W& w, float x0, float y0, float x1, float y1) {
    w.layout().offsets = {x0, y0, x1, y1};
    return w;
}

// Records the virtual pad's axis events it is offered.
struct AxisRecorder : wb::Widget {
    std::vector<wb::GamepadAxisEvent> axes;
    bool focusable() const override { return true; }
    bool handleEvent(const wb::Event& e) override {
        if (auto* a = std::get_if<wb::GamepadAxisEvent>(&e)) axes.push_back(*a);
        return false;
    }
};

// A pedal over {100, 200}-{200, 600} (400 tall) in a TouchControls, analog with no dead zone,
// and a focused axis recorder. `log` records each valueChanged and "released".
struct Pedal {
    wb::Context ctx;
    wb::Window& win;
    wb::Canvas& canvas;
    wb::TouchControls& controls;
    wb::TouchButton& pedal;
    AxisRecorder& rec;
    std::vector<std::string> log;
    Pedal()
        : win(ctx.createWindow({.size{800, 600}})), canvas(win.root().add<wb::Canvas>()),
          controls(place(canvas.add<wb::TouchControls>(), 0, 0, 800, 600)),
          pedal(place(controls.add<wb::TouchButton>("GAS"), 100, 200, 200, 600)),
          rec(place(canvas.add<AxisRecorder>(), 0, 0, 10, 10)) {
        pedal.setAnalog(Analog{.deadZone = 0});
        watch(pedal);
        ctx.setInputFamily(wb::InputFamily::Touch);
        ctx.update(0);
        rec.focus();
    }
    void watch(wb::TouchButton& b) {
        b.valueChanged.connect([this](float v) { log.push_back(std::to_string(v)); });
        b.released.connect([this] { log.push_back("released"); });
    }
};

std::string str(float v) { return std::to_string(v); }

}  // namespace

TEST_CASE("an analog TouchButton reads the finger's position along its axis, clamped to the bounds") {
    Pedal f;
    REQUIRE(f.pedal.analog().has_value());
    CHECK(f.pedal.analog()->axis == wb::Orientation::Vertical);
    CHECK(f.pedal.value() == 0.f);
    touch(f.ctx, f.win, A::Down, {150, 300}, 1);  // a quarter of the way down
    CHECK(f.pedal.value() == doctest::Approx(0.25));
    touch(f.ctx, f.win, A::Move, {150, 600}, 1);
    CHECK(f.pedal.value() == doctest::Approx(1));
    touch(f.ctx, f.win, A::Move, {400, 700}, 1);  // past the end: clamped
    CHECK(f.pedal.value() == doctest::Approx(1));
    touch(f.ctx, f.win, A::Move, {150, 50}, 1);  // past the start
    CHECK(f.pedal.value() == 0.f);
    touch(f.ctx, f.win, A::Move, {150, 400}, 1);
    CHECK(f.pedal.value() == doctest::Approx(0.5));
    touch(f.ctx, f.win, A::Up, {150, 400}, 1);
    CHECK(f.pedal.value() == 0.f);
    CHECK(f.log == std::vector<std::string>{str(0.25f), str(1), str(0), str(0.5f), str(0), "released"});
}

TEST_CASE("an analog TouchButton reads left to right on the horizontal axis, and invert flips it") {
    Pedal f;
    f.pedal.setAnalog(Analog{.axis = wb::Orientation::Horizontal, .deadZone = 0});
    touch(f.ctx, f.win, A::Down, {125, 590}, 1);
    CHECK(f.pedal.value() == doctest::Approx(0.25));
    touch(f.ctx, f.win, A::Up, {125, 590}, 1);
    f.pedal.setAnalog(Analog{.invert = true, .deadZone = 0});
    CHECK(f.pedal.analog()->invert);
    touch(f.ctx, f.win, A::Down, {150, 300}, 1);
    CHECK(f.pedal.value() == doctest::Approx(0.75));
    touch(f.ctx, f.win, A::Move, {150, 200}, 1);
    CHECK(f.pedal.value() == doctest::Approx(1));
    touch(f.ctx, f.win, A::Up, {150, 200}, 1);
}

TEST_CASE("an analog TouchButton's dead zone reads 0 and rescales the rest") {
    Pedal f;
    f.pedal.setAnalog(Analog{});
    CHECK(f.pedal.analog()->deadZone == doctest::Approx(0.05));
    f.pedal.setAnalog(Analog{.deadZone = 0.2f});
    touch(f.ctx, f.win, A::Down, {150, 240}, 1);  // 0.1
    CHECK(f.pedal.value() == 0.f);
    touch(f.ctx, f.win, A::Move, {150, 440}, 1);  // 0.6
    CHECK(f.pedal.value() == doctest::Approx((0.6 - 0.2) / 0.8));
    touch(f.ctx, f.win, A::Up, {150, 440}, 1);
    // The dead zone is clamped to [0, 0.9], and NaN counts as 0.
    f.pedal.setAnalog(Analog{.deadZone = 2});
    CHECK(f.pedal.analog()->deadZone == doctest::Approx(0.9));
    f.pedal.setAnalog(Analog{.deadZone = -1});
    CHECK(f.pedal.analog()->deadZone == 0.f);
    f.pedal.setAnalog(Analog{.deadZone = std::numeric_limits<float>::quiet_NaN()});
    CHECK(f.pedal.analog()->deadZone == 0.f);
}

TEST_CASE("valueChanged fires once per update that changes the value, not per Move") {
    Pedal f;
    queue(f.ctx, f.win, A::Down, {150, 300}, 1);
    queue(f.ctx, f.win, A::Move, {150, 350}, 1);
    queue(f.ctx, f.win, A::Move, {150, 400}, 1);
    f.ctx.update(0);
    CHECK(f.log == std::vector<std::string>{str(0.5f)});
    f.ctx.update(0);  // nothing changed
    touch(f.ctx, f.win, A::Move, {160, 400}, 1);  // across the axis only
    CHECK(f.log.size() == 1);
    // A move away and back within one update reports nothing.
    queue(f.ctx, f.win, A::Move, {150, 500}, 1);
    queue(f.ctx, f.win, A::Move, {150, 400}, 1);
    f.ctx.update(0);
    CHECK(f.log.size() == 1);
    touch(f.ctx, f.win, A::Up, {150, 400}, 1);
    CHECK(f.log == std::vector<std::string>{str(0.5f), str(0), "released"});
}

TEST_CASE("a non-finite position keeps the last analog value") {
    Pedal f;
    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    constexpr float inf = std::numeric_limits<float>::infinity();
    touch(f.ctx, f.win, A::Down, {150, 400}, 1);
    touch(f.ctx, f.win, A::Move, {150, nan}, 1);
    CHECK(f.pedal.value() == doctest::Approx(0.5));
    touch(f.ctx, f.win, A::Move, {nan, inf}, 1);
    CHECK(f.pedal.value() == doctest::Approx(0.5));
    touch(f.ctx, f.win, A::Move, {150, 300}, 1);
    CHECK(f.pedal.value() == doctest::Approx(0.25));
    touch(f.ctx, f.win, A::Up, {150, 300}, 1);
    CHECK(f.log == std::vector<std::string>{str(0.5f), str(0.25f), str(0), "released"});
}

TEST_CASE("an analog TouchButton with a gamepad axis drives the virtual pad's trigger in the same update") {
    Pedal f;
    f.pedal.setGamepadAxis(GamepadAxis::RightTrigger);
    CHECK(f.pedal.gamepadAxis() == GamepadAxis::RightTrigger);
    touch(f.ctx, f.win, A::Down, {150, 500}, 1);
    REQUIRE(f.rec.axes.size() == 1);
    CHECK(f.rec.axes[0].axis == GamepadAxis::RightTrigger);
    CHECK(f.rec.axes[0].value == doctest::Approx(0.75));
    CHECK(f.rec.axes[0].gamepadId == wb::kVirtualGamepadId);
    touch(f.ctx, f.win, A::Move, {150, 600}, 1);
    REQUIRE(f.rec.axes.size() == 2);
    CHECK(f.rec.axes[1].value == doctest::Approx(1));
    touch(f.ctx, f.win, A::Up, {150, 600}, 1);
    REQUIRE(f.rec.axes.size() == 3);
    CHECK(f.rec.axes[2].axis == GamepadAxis::RightTrigger);
    CHECK(f.rec.axes[2].value == 0.f);
    // A release by hiding queues the 0 too.
    touch(f.ctx, f.win, A::Down, {150, 500}, 2);
    f.pedal.setVisible(false, wb::Transition::Immediate);
    f.ctx.update(0);
    f.ctx.update(0);
    REQUIRE(f.rec.axes.size() == 5);
    CHECK(f.rec.axes[4].value == 0.f);
    CHECK(f.pedal.value() == 0.f);
}

TEST_CASE("a TouchButton that is not analog reads 1 while down and 0 otherwise") {
    Pedal f;
    f.pedal.setAnalog(std::nullopt);
    f.pedal.setGamepadAxis(GamepadAxis::LeftTrigger);
    CHECK_FALSE(f.pedal.analog().has_value());
    touch(f.ctx, f.win, A::Down, {150, 300}, 1);
    CHECK(f.pedal.value() == 1.f);
    touch(f.ctx, f.win, A::Move, {150, 500}, 1);
    CHECK(f.pedal.value() == 1.f);
    touch(f.ctx, f.win, A::Up, {150, 500}, 1);
    CHECK(f.pedal.value() == 0.f);
    CHECK(f.log == std::vector<std::string>{str(1), str(0), "released"});
    REQUIRE(f.rec.axes.size() == 2);
    CHECK(f.rec.axes[0].axis == GamepadAxis::LeftTrigger);
    CHECK(f.rec.axes[0].value == 1.f);
    CHECK(f.rec.axes[1].value == 0.f);
}

TEST_CASE("a transferred analog press starts from the finger's position on the new button") {
    Pedal f;
    auto& brake = place(f.controls.add<wb::TouchButton>("BRAKE"), 300, 200, 400, 600);
    brake.setAnalog(Analog{.deadZone = 0}).setGamepadAxis(GamepadAxis::LeftTrigger);
    f.pedal.setGamepadAxis(GamepadAxis::RightTrigger);
    f.pedal.setSlide(wb::TouchButton::Slide::Transfer);
    brake.setSlide(wb::TouchButton::Slide::Transfer);
    std::vector<float> brakeValues;
    brake.valueChanged.connect([&](float v) { brakeValues.push_back(v); });
    f.ctx.update(0);
    touch(f.ctx, f.win, A::Down, {150, 400}, 1);
    touch(f.ctx, f.win, A::Move, {350, 500}, 1);
    CHECK(f.pedal.value() == 0.f);
    CHECK(brake.down());
    CHECK(brake.value() == doctest::Approx(0.75));
    CHECK(brakeValues == std::vector<float>{0.75f});
    CHECK(f.log == std::vector<std::string>{str(0.5f), str(0), "released"});
    // The gas trigger went back to 0 and the brake's took the finger's value.
    REQUIRE(f.rec.axes.size() == 3);
    CHECK((f.rec.axes[1].axis == GamepadAxis::RightTrigger && f.rec.axes[1].value == 0.f));
    CHECK(f.rec.axes[2].axis == GamepadAxis::LeftTrigger);
    CHECK(f.rec.axes[2].value == doctest::Approx(0.75));
    touch(f.ctx, f.win, A::Up, {350, 500}, 1);
    CHECK(brake.value() == 0.f);
}
