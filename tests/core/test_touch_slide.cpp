// TouchButton slide modes (gap batch 2): Keep, Release and Transfer.
#include <doctest/doctest.h>

#include <cstdint>
#include <string>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/touch_controls.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using A = wb::PointerAction;
using wb::GamepadButton;
using wb::Vec2;
using Slide = wb::TouchButton::Slide;
constexpr auto T = wb::PointerType::Touch;

void touch(wb::Context& c, wb::Window& w, A a, Vec2 p, std::uint64_t id) {
    c.queueEvent(w.id(), wb::PointerEvent{a, T, p, 0, id});
    c.update(0);
}

template <class W>
W& place(W& w, float x0, float y0, float x1, float y1) {
    w.layout().offsets = {x0, y0, x1, y1};
    return w;
}

// Records the virtual pad's buttons it is offered.
struct PadRecorder : wb::Widget {
    std::vector<wb::GamepadEvent> buttons;
    bool focusable() const override { return true; }
    bool handleEvent(const wb::Event& e) override {
        if (auto* g = std::get_if<wb::GamepadEvent>(&e)) buttons.push_back(*g);
        return false;
    }
};

// GAS over {100, 500}-{200, 600} and BRAKE over {250, 500}-{350, 600}, both Transfer, in a
// TouchControls; a focused recorder sees their virtual pad buttons. `log` records "gas+",
// "gas-", "brake+", "brake-" in order.
struct Pedals {
    wb::Context ctx;
    wb::Window& win;
    wb::Canvas& canvas;
    wb::TouchControls& controls;
    wb::TouchButton& gas;
    wb::TouchButton& brake;
    PadRecorder& rec;
    std::vector<std::string> log;
    Pedals()
        : win(ctx.createWindow({.size{800, 600}})), canvas(win.root().add<wb::Canvas>()),
          controls(place(canvas.add<wb::TouchControls>(), 0, 0, 800, 600)),
          gas(place(controls.add<wb::TouchButton>("GAS"), 100, 500, 200, 600)),
          brake(place(controls.add<wb::TouchButton>("BRAKE"), 250, 500, 350, 600)),
          rec(place(canvas.add<PadRecorder>(), 0, 0, 10, 10)) {
        gas.setSlide(Slide::Transfer).setGamepadButton(GamepadButton::RightShoulder);
        brake.setSlide(Slide::Transfer).setGamepadButton(GamepadButton::LeftShoulder);
        watch(gas, "gas");
        watch(brake, "brake");
        ctx.setInputFamily(wb::InputFamily::Touch);
        ctx.update(0);
        rec.focus();
    }
    void watch(wb::TouchButton& b, const std::string& name) {
        b.pressed.connect([this, name] { log.push_back(name + "+"); });
        b.released.connect([this, name] { log.push_back(name + "-"); });
    }
};

}  // namespace

TEST_CASE("Keep is the default: a slide off and back keeps the button down") {
    Pedals f;
    f.brake.setSlide(Slide::Keep);
    CHECK(wb::TouchButton().slide() == Slide::Keep);
    touch(f.ctx, f.win, A::Down, {300, 550}, 1);
    touch(f.ctx, f.win, A::Move, {600, 300}, 1);
    touch(f.ctx, f.win, A::Move, {150, 550}, 1);  // onto GAS: a Keep button hands nothing over
    touch(f.ctx, f.win, A::Move, {300, 550}, 1);
    CHECK(f.brake.down());
    CHECK_FALSE(f.gas.down());
    CHECK(f.log == std::vector<std::string>{"brake+"});
    touch(f.ctx, f.win, A::Up, {300, 550}, 1);
    CHECK(f.log == std::vector<std::string>{"brake+", "brake-"});
}

TEST_CASE("Release lets go at the first Move outside the bounds and a slide back does not press again") {
    Pedals f;
    f.gas.setSlide(Slide::Release);
    CHECK(f.gas.slide() == Slide::Release);
    touch(f.ctx, f.win, A::Down, {150, 550}, 1);
    touch(f.ctx, f.win, A::Move, {190, 510}, 1);  // still inside
    CHECK(f.gas.down());
    touch(f.ctx, f.win, A::Move, {210, 550}, 1);
    CHECK_FALSE(f.gas.down());
    CHECK(f.log == std::vector<std::string>{"gas+", "gas-"});
    touch(f.ctx, f.win, A::Move, {150, 550}, 1);
    touch(f.ctx, f.win, A::Move, {300, 550}, 1);  // onto BRAKE: a released press hands nothing over
    touch(f.ctx, f.win, A::Up, {300, 550}, 1);
    CHECK(f.log == std::vector<std::string>{"gas+", "gas-"});
    REQUIRE(f.rec.buttons.size() == 2);
    CHECK(f.rec.buttons[0].down);
    CHECK_FALSE(f.rec.buttons[1].down);
    // A new press works as usual.
    touch(f.ctx, f.win, A::Down, {150, 550}, 2);
    CHECK(f.gas.down());
    touch(f.ctx, f.win, A::Up, {150, 550}, 2);
    CHECK(f.log.size() == 4);
}

TEST_CASE("Transfer hands the press from GAS to BRAKE: GAS releases, then BRAKE presses") {
    Pedals f;
    f.brake.setHold(0.5);
    int brakeHeld = 0;
    f.brake.held.connect([&] { ++brakeHeld; });
    touch(f.ctx, f.win, A::Down, {150, 550}, 1);
    f.ctx.update(0.4);
    touch(f.ctx, f.win, A::Move, {300, 550}, 1);
    CHECK(f.log == std::vector<std::string>{"gas+", "gas-", "brake+"});
    CHECK_FALSE(f.gas.down());
    CHECK(f.brake.down());
    // The capture is BRAKE's now (Pressed follows the capture).
    CHECK(f.brake.state().has(wb::WidgetState::Pressed));
    CHECK_FALSE(f.gas.state().has(wb::WidgetState::Pressed));
    // The virtual pad: GAS down, GAS up, BRAKE down, in that order.
    REQUIRE(f.rec.buttons.size() == 3);
    CHECK((f.rec.buttons[0].button == GamepadButton::RightShoulder && f.rec.buttons[0].down));
    CHECK((f.rec.buttons[1].button == GamepadButton::RightShoulder && !f.rec.buttons[1].down));
    CHECK((f.rec.buttons[2].button == GamepadButton::LeftShoulder && f.rec.buttons[2].down));
    // BRAKE's hold timing starts at the hand-over.
    f.ctx.update(0.4);
    CHECK(brakeHeld == 0);
    f.ctx.update(0.2);
    CHECK(brakeHeld == 1);
    touch(f.ctx, f.win, A::Up, {300, 550}, 1);
    CHECK(f.log == std::vector<std::string>{"gas+", "gas-", "brake+", "brake-"});
    REQUIRE(f.rec.buttons.size() == 4);
    CHECK((f.rec.buttons[3].button == GamepadButton::LeftShoulder && !f.rec.buttons[3].down));
    // And back again in one gesture.
    f.log.clear();
    touch(f.ctx, f.win, A::Down, {300, 550}, 2);
    touch(f.ctx, f.win, A::Move, {150, 550}, 2);
    touch(f.ctx, f.win, A::Move, {300, 550}, 2);
    touch(f.ctx, f.win, A::Up, {300, 550}, 2);
    CHECK(f.log == std::vector<std::string>{"brake+", "brake-", "gas+", "gas-", "brake+", "brake-"});
}

TEST_CASE("Transfer over empty space keeps GAS down, and a later slide onto BRAKE still hands over") {
    Pedals f;
    touch(f.ctx, f.win, A::Down, {150, 550}, 1);
    touch(f.ctx, f.win, A::Move, {225, 550}, 1);  // the gap between the pedals
    touch(f.ctx, f.win, A::Move, {400, 300}, 1);
    CHECK(f.gas.down());
    CHECK(f.log == std::vector<std::string>{"gas+"});
    touch(f.ctx, f.win, A::Move, {300, 550}, 1);
    CHECK(f.log == std::vector<std::string>{"gas+", "gas-", "brake+"});
    touch(f.ctx, f.win, A::Up, {300, 550}, 1);
    CHECK(f.log.size() == 4);
}

TEST_CASE("Transfer hands nothing to a button that cannot take the press") {
    Pedals f;
    auto slideOnto = [&] {
        f.log.clear();
        touch(f.ctx, f.win, A::Down, {150, 550}, 1);
        touch(f.ctx, f.win, A::Move, {300, 550}, 1);
        const bool kept = f.gas.down() && !f.brake.down() && f.log == std::vector<std::string>{"gas+"};
        touch(f.ctx, f.win, A::Up, {300, 550}, 1);
        return kept && f.log == std::vector<std::string>{"gas+", "gas-"};
    };
    SUBCASE("a Keep button") {
        f.brake.setSlide(Slide::Keep);
        CHECK(slideOnto());
    }
    SUBCASE("a Release button") {
        f.brake.setSlide(Slide::Release);
        CHECK(slideOnto());
    }
    SUBCASE("a disabled button") {
        f.brake.setEnabled(false);
        CHECK(slideOnto());
    }
    SUBCASE("a hidden button") {
        f.brake.setVisible(false, wb::Transition::Immediate);
        f.ctx.update(0);
        CHECK(slideOnto());
    }
    SUBCASE("a button in another TouchControls") {
        auto& other = place(f.canvas.add<wb::TouchControls>(), 0, 0, 800, 600);
        auto& third = place(other.add<wb::TouchButton>("THIRD"), 250, 500, 350, 600);
        third.setSlide(Slide::Transfer);
        f.watch(third, "third");
        f.ctx.update(0);
        f.log.clear();
        touch(f.ctx, f.win, A::Down, {150, 550}, 1);
        touch(f.ctx, f.win, A::Move, {300, 550}, 1);  // THIRD is topmost there
        CHECK(f.gas.down());
        CHECK_FALSE(third.down());
        touch(f.ctx, f.win, A::Up, {300, 550}, 1);
        CHECK(f.log == std::vector<std::string>{"gas+", "gas-"});
    }
    SUBCASE("buttons outside any TouchControls") {
        auto& a = place(f.canvas.add<wb::TouchButton>("A"), 400, 0, 500, 100);
        auto& b = place(f.canvas.add<wb::TouchButton>("B"), 500, 0, 600, 100);
        a.setSlide(Slide::Transfer);
        b.setSlide(Slide::Transfer);
        f.ctx.update(0);
        touch(f.ctx, f.win, A::Down, {450, 50}, 1);
        touch(f.ctx, f.win, A::Move, {550, 50}, 1);
        CHECK(a.down());
        CHECK_FALSE(b.down());
        touch(f.ctx, f.win, A::Up, {550, 50}, 1);
    }
    SUBCASE("a button already down under another finger") {
        touch(f.ctx, f.win, A::Down, {300, 550}, 2);
        REQUIRE(f.brake.down());
        f.log.clear();
        touch(f.ctx, f.win, A::Down, {150, 550}, 1);
        touch(f.ctx, f.win, A::Move, {300, 550}, 1);
        CHECK(f.gas.down());
        CHECK(f.log == std::vector<std::string>{"gas+"});
        touch(f.ctx, f.win, A::Up, {300, 550}, 1);
        CHECK(f.brake.down());  // still the other finger's
        touch(f.ctx, f.win, A::Up, {300, 550}, 2);
        CHECK(f.log == std::vector<std::string>{"gas+", "gas-", "brake-"});
    }
}

TEST_CASE("a target hidden or disabled by the source's released handler gets no press") {
    Pedals f;
    int brakePressed = 0;
    f.brake.pressed.connect([&] { ++brakePressed; });
    SUBCASE("hidden") {
        f.gas.released.connect([&] { f.brake.setVisible(false, wb::Transition::Immediate); });
    }
    SUBCASE("disabled") {
        f.gas.released.connect([&] { f.brake.setEnabled(false); });
    }
    touch(f.ctx, f.win, A::Down, {150, 550}, 1);
    touch(f.ctx, f.win, A::Move, {300, 550}, 1);
    REQUIRE(f.log.size() == 2);
    CHECK(f.log == std::vector<std::string>{"gas+", "gas-"});
    CHECK_FALSE(f.gas.down());
    CHECK_FALSE(f.brake.state().has(wb::WidgetState::Pressed));  // the capture is dropped
    // The rest of the gesture is ignored: nothing presses or releases again.
    touch(f.ctx, f.win, A::Move, {150, 550}, 1);
    touch(f.ctx, f.win, A::Up, {150, 550}, 1);
    int gasReleases = 0;
    for (const auto& s : f.log) gasReleases += s == "gas-";
    CHECK(gasReleases == 1);
    CHECK(brakePressed == 0);
    CHECK_FALSE(f.gas.down());
}

TEST_CASE("a target removed by the source's released handler gets no press") {
    Pedals f;
    int brakePressed = 0;
    f.brake.pressed.connect([&] { ++brakePressed; });
    wb::TouchButton* brake = &f.brake;
    f.gas.released.connect([&] {
        if (brake) brake->remove(wb::Transition::Immediate);
        brake = nullptr;
    });
    touch(f.ctx, f.win, A::Down, {150, 550}, 1);
    touch(f.ctx, f.win, A::Move, {300, 550}, 1);
    CHECK(brakePressed == 0);
    CHECK(f.log == std::vector<std::string>{"gas+", "gas-"});
    touch(f.ctx, f.win, A::Up, {300, 550}, 1);
    CHECK(f.log == std::vector<std::string>{"gas+", "gas-"});
}

TEST_CASE("after a transfer every release path releases the new holder exactly once") {
    Pedals f;
    touch(f.ctx, f.win, A::Down, {150, 550}, 1);
    touch(f.ctx, f.win, A::Move, {300, 550}, 1);
    REQUIRE(f.log == std::vector<std::string>{"gas+", "gas-", "brake+"});
    const std::vector<std::string> done{"gas+", "gas-", "brake+", "brake-"};
    SUBCASE("Up") {
        touch(f.ctx, f.win, A::Up, {300, 550}, 1);
        CHECK(f.log == done);
    }
    SUBCASE("Cancel") {
        touch(f.ctx, f.win, A::Cancel, {300, 550}, 1);
        CHECK(f.log == done);
        touch(f.ctx, f.win, A::Up, {300, 550}, 1);
        CHECK(f.log == done);
    }
    SUBCASE("hiding") {
        f.brake.setVisible(false, wb::Transition::Immediate);
        f.ctx.update(0);
        CHECK(f.log == done);
        touch(f.ctx, f.win, A::Up, {300, 550}, 1);
        CHECK(f.log == done);
    }
    SUBCASE("removal") {
        f.brake.remove(wb::Transition::Immediate);
        CHECK(f.log == done);
        f.ctx.update(0);
        touch(f.ctx, f.win, A::Up, {300, 550}, 1);
        CHECK(f.log == done);
    }
    SUBCASE("a family switch") {
        f.ctx.setInputFamily(wb::InputFamily::KeyboardMouse);
        CHECK(f.log == done);
        f.ctx.update(0);
        touch(f.ctx, f.win, A::Up, {300, 550}, 1);
        CHECK(f.log == done);
    }
    // The virtual pad saw BRAKE's up exactly once (no GAS button left down).
    f.ctx.update(0);
    int ups = 0;
    for (const auto& g : f.rec.buttons) ups += g.down ? 0 : 1;
    CHECK(ups == 2);
}

TEST_CASE("Slide::Release stops showing Pressed when it releases, and the finger's Up clicks nothing") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{800, 600}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& under = place(canvas.add<wb::Button>("under"), 300, 200, 500, 400);
    int clicks = 0;
    under.onClick([&] { ++clicks; });
    auto& tc = place(canvas.add<wb::TouchControls>(), 0, 450, 800, 600);
    auto& b = place(tc.add<wb::TouchButton>("X"), 100, 50, 200, 150);
    b.setSlide(Slide::Release);
    int released = 0;
    auto conn = b.released.connect([&] { ++released; });
    ctx.setInputFamily(wb::InputFamily::Touch);
    ctx.update(0);
    touch(ctx, win, A::Down, {150, 550}, 1);
    REQUIRE(b.down());
    CHECK(b.state().has(wb::WidgetState::Pressed));
    touch(ctx, win, A::Move, {400, 300}, 1);  // off the button, over the Button
    CHECK(!b.down());
    CHECK(released == 1);
    CHECK(!b.state().has(wb::WidgetState::Pressed));
    touch(ctx, win, A::Move, {150, 550}, 1);  // back over it: no new press
    CHECK(!b.down());
    CHECK(!b.state().has(wb::WidgetState::Pressed));
    touch(ctx, win, A::Move, {400, 300}, 1);
    touch(ctx, win, A::Up, {400, 300}, 1);
    CHECK(clicks == 0);
    CHECK(released == 1);
    CHECK(!under.state().has(wb::WidgetState::Pressed));
    // The next finger presses it as usual.
    touch(ctx, win, A::Down, {150, 550}, 2);
    CHECK(b.down());
    CHECK(b.state().has(wb::WidgetState::Pressed));
    touch(ctx, win, A::Up, {150, 550}, 2);
    CHECK(released == 2);
}
