// Touch controls: the virtual stick, touch buttons and auto-hiding TouchControls (Layer 3e
// Task 9).
#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/command.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/touch_controls.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using A = wb::PointerAction;
using wb::GamepadAxis;
using wb::GamepadButton;
using wb::Vec2;
constexpr auto T = wb::PointerType::Touch;

void queue(wb::Context& c, wb::Window& w, A a, Vec2 p, std::uint64_t id, wb::PointerType t = T) {
    c.queueEvent(w.id(), wb::PointerEvent{a, t, p, 0, id});
}
void touch(wb::Context& c, wb::Window& w, A a, Vec2 p, std::uint64_t id, wb::PointerType t = T) {
    queue(c, w, a, p, id, t);
    c.update(0);
}

template <class W>
W& place(W& w, float x0, float y0, float x1, float y1) {
    w.layout().offsets = {x0, y0, x1, y1};
    return w;
}

bool near(float a, float b) { return std::fabs(a - b) < 1e-4f; }
bool near(Vec2 a, Vec2 b) { return near(a.x, b.x) && near(a.y, b.y); }

// The dead-zone rescale of a magnitude.
float rescaled(float m, float d = 0.15f) { return (m - d) / (1 - d); }

// Records what a stick emits.
struct StickLog {
    std::vector<Vec2> moves;
    int releases = 0;
    wb::ScopedConnection a, b;
    explicit StickLog(wb::VirtualStick& s)
        : a(s.moved.connect([this](Vec2 v) { moves.push_back(v); })),
          b(s.released.connect([this] { ++releases; })) {}
};

struct ButtonLog {
    int pressed = 0, released = 0, held = 0, repeated = 0;
    wb::ScopedConnection a, b, c, d;
    explicit ButtonLog(wb::TouchButton& t)
        : a(t.pressed.connect([this] { ++pressed; })), b(t.released.connect([this] { ++released; })),
          c(t.held.connect([this] { ++held; })), d(t.repeated.connect([this] { ++repeated; })) {}
};

// A focusable widget that records the virtual pad's axis events and buttons it is offered.
struct PadRecorder : wb::Widget {
    std::vector<wb::GamepadAxisEvent> axes;
    std::vector<wb::GamepadEvent> buttons;
    bool focusable() const override { return true; }
    bool handleEvent(const wb::Event& e) override {
        if (auto* a = std::get_if<wb::GamepadAxisEvent>(&e)) axes.push_back(*a);
        if (auto* g = std::get_if<wb::GamepadEvent>(&e)) buttons.push_back(*g);
        return false;
    }
    // The last value seen on an axis (nullopt when none).
    std::optional<float> last(GamepadAxis axis) const {
        std::optional<float> v;
        for (const auto& a : axes)
            if (a.axis == axis) {
                CHECK(a.gamepadId == wb::kVirtualGamepadId);
                v = a.value;
            }
        return v;
    }
};

// A stick over {0, 300}-{300, 600} and a button over {500, 500}-{600, 600}, in a root Canvas.
struct Fixture {
    wb::Context ctx;
    wb::Window& win;
    wb::Canvas& canvas;
    wb::VirtualStick& stick;
    wb::TouchButton& button;
    Fixture()
        : win(ctx.createWindow({.size{800, 600}})), canvas(win.root().add<wb::Canvas>()),
          stick(place(canvas.add<wb::VirtualStick>(), 0, 300, 300, 600)),
          button(place(canvas.add<wb::TouchButton>("A"), 500, 500, 600, 600)) {
        ctx.setInputFamily(wb::InputFamily::Touch);
        ctx.update(0);
    }
};

// What a released handler does to its control.
enum class Ends { Disables, Hides, Removes };

}  // namespace

TEST_CASE("a floating stick centres under the finger and reports the offset over its radius") {
    Fixture f;
    CHECK(f.stick.mode() == wb::VirtualStick::Mode::Floating);
    CHECK(f.stick.radius() == 64.f);
    CHECK(f.stick.deadZone() == doctest::Approx(0.15));
    CHECK(f.stick.baseCenter() == Vec2{150, 450});
    touch(f.ctx, f.win, A::Down, {100, 400}, 1);
    CHECK(f.stick.active());
    CHECK(f.stick.baseCenter() == Vec2{100, 400});
    touch(f.ctx, f.win, A::Move, {132, 400}, 1);
    CHECK(near(f.stick.value(), {rescaled(0.5f), 0}));
    // Near an edge the base is clamped so its circle stays inside the bounds.
    touch(f.ctx, f.win, A::Up, {132, 400}, 1);
    touch(f.ctx, f.win, A::Down, {10, 590}, 1);
    CHECK(f.stick.baseCenter() == Vec2{64, 536});
    // The finger is off the clamped base: the stick reads down-left at once.
    CHECK(f.stick.value().x < -0.5f);
    CHECK(f.stick.value().y > 0.5f);
}

TEST_CASE("a fixed stick keeps its base at the centre") {
    Fixture f;
    f.stick.setMode(wb::VirtualStick::Mode::Fixed);
    touch(f.ctx, f.win, A::Down, {150 + 32, 450}, 1);
    CHECK(f.stick.baseCenter() == Vec2{150, 450});
    CHECK(near(f.stick.value(), {rescaled(0.5f), 0}));
    touch(f.ctx, f.win, A::Move, {150, 450 - 64}, 1);
    CHECK(f.stick.baseCenter() == Vec2{150, 450});
    CHECK(near(f.stick.value(), {0, -1}));
}

TEST_CASE("values inside the dead zone are zero and the value is clamped to the unit disc") {
    Fixture f;
    touch(f.ctx, f.win, A::Down, {100, 400}, 1);
    touch(f.ctx, f.win, A::Move, {105, 400}, 1);  // 5 / 64 < 0.15
    CHECK(f.stick.value() == Vec2{0, 0});
    touch(f.ctx, f.win, A::Move, {100, 400 + 9}, 1);  // 0.14
    CHECK(f.stick.value() == Vec2{0, 0});
    touch(f.ctx, f.win, A::Move, {290, 400}, 1);  // far outside: magnitude 1
    CHECK(near(f.stick.value(), {1, 0}));
    touch(f.ctx, f.win, A::Move, {200, 500}, 1);  // the diagonal stays on the disc
    CHECK(near(f.stick.value(), {std::sqrt(0.5f), std::sqrt(0.5f)}));
    // The setters clamp.
    f.stick.setDeadZone(2.f);
    CHECK(f.stick.deadZone() == doctest::Approx(0.9));
    f.stick.setDeadZone(-1.f);
    CHECK(f.stick.deadZone() == 0.f);
    f.stick.setRadius(1.f);
    CHECK(f.stick.radius() == 8.f);
    f.stick.setRadius(1000.f);
    CHECK(f.stick.radius() == 512.f);
    f.stick.setRadius(std::nanf(""));
    CHECK(f.stick.radius() == 512.f);
}

TEST_CASE("a stick locked to the horizontal axis reads x alone and keeps the virtual Y at 0") {
    Fixture f;
    CHECK(f.stick.axes() == wb::StickAxes::Both);
    auto& rec = f.canvas.add<PadRecorder>();
    f.ctx.update(0);
    rec.focus();
    f.stick.setAxes(wb::StickAxes::Horizontal).setGamepadStick(wb::GamepadStick::Left);
    CHECK(f.stick.axes() == wb::StickAxes::Horizontal);
    touch(f.ctx, f.win, A::Down, {100, 400}, 1);
    touch(f.ctx, f.win, A::Move, {100, 336}, 1);  // straight up, a full radius
    CHECK(f.stick.value() == Vec2{0, 0});
    touch(f.ctx, f.win, A::Move, {132, 400}, 1);
    CHECK(near(f.stick.value(), {rescaled(0.5f), 0}));
    // x on its own: the diagonal does not shorten it, and the dead zone is x's alone.
    touch(f.ctx, f.win, A::Move, {132, 336}, 1);
    CHECK(near(f.stick.value(), {rescaled(0.5f), 0}));
    touch(f.ctx, f.win, A::Move, {108, 336}, 1);  // x 0.125, inside the dead zone
    CHECK(f.stick.value() == Vec2{0, 0});
    touch(f.ctx, f.win, A::Move, {0, 300}, 1);  // past the radius: x is kept in [-1, 1]
    CHECK(near(f.stick.value(), {-1, 0}));
    CHECK(rec.last(GamepadAxis::LeftX) == doctest::Approx(-1));
    CHECK(rec.last(GamepadAxis::LeftY) == 0.f);
    for (const auto& a : rec.axes)
        if (a.axis == GamepadAxis::LeftY) CHECK(a.value == 0.f);
    touch(f.ctx, f.win, A::Up, {0, 300}, 1);
    CHECK(rec.last(GamepadAxis::LeftX) == 0.f);
}

TEST_CASE("a stick locked to the vertical axis reads y alone") {
    Fixture f;
    f.stick.setAxes(wb::StickAxes::Vertical);
    touch(f.ctx, f.win, A::Down, {100, 400}, 1);
    touch(f.ctx, f.win, A::Move, {164, 400}, 1);  // straight right
    CHECK(f.stick.value() == Vec2{0, 0});
    touch(f.ctx, f.win, A::Move, {164, 432}, 1);
    CHECK(near(f.stick.value(), {0, rescaled(0.5f)}));
    touch(f.ctx, f.win, A::Move, {100, 300}, 1);
    CHECK(near(f.stick.value(), {0, -1}));
    touch(f.ctx, f.win, A::Up, {100, 300}, 1);
    // Both again reads the disc as before.
    f.stick.setAxes(wb::StickAxes::Both);
    touch(f.ctx, f.win, A::Down, {100, 400}, 1);
    touch(f.ctx, f.win, A::Move, {164, 400}, 1);
    CHECK(near(f.stick.value(), {1, 0}));
    touch(f.ctx, f.win, A::Up, {164, 400}, 1);
}

TEST_CASE("moved fires once per update that changes the value") {
    Fixture f;
    StickLog log(f.stick);
    queue(f.ctx, f.win, A::Down, {100, 400}, 1);
    queue(f.ctx, f.win, A::Move, {120, 400}, 1);
    queue(f.ctx, f.win, A::Move, {140, 400}, 1);
    queue(f.ctx, f.win, A::Move, {132, 400}, 1);
    f.ctx.update(0);
    REQUIRE(log.moves.size() == 1);
    CHECK(near(log.moves[0], {rescaled(0.5f), 0}));
    f.ctx.update(0);
    CHECK(log.moves.size() == 1);  // nothing changed
    touch(f.ctx, f.win, A::Move, {132, 400}, 1);
    CHECK(log.moves.size() == 1);  // the same value
    touch(f.ctx, f.win, A::Move, {100, 432}, 1);
    REQUIRE(log.moves.size() == 2);
    CHECK(near(log.moves[1], {0, rescaled(0.5f)}));
    // A press that stays in the dead zone changes nothing.
    touch(f.ctx, f.win, A::Move, {101, 401}, 1);
    CHECK(log.moves.size() == 3);
    CHECK(log.moves[2] == Vec2{0, 0});
    touch(f.ctx, f.win, A::Move, {102, 401}, 1);
    CHECK(log.moves.size() == 3);
    CHECK(log.releases == 0);
}

TEST_CASE("Cancel, hiding and removal release the stick once and zero its virtual axes") {
    Fixture f;
    auto& rec = f.canvas.add<PadRecorder>();
    f.ctx.update(0);
    rec.focus();
    f.stick.setGamepadStick(wb::GamepadStick::Left);
    auto drag = [&] {
        touch(f.ctx, f.win, A::Down, {100, 400}, 1);
        touch(f.ctx, f.win, A::Move, {132, 432}, 1);
        REQUIRE(f.stick.active());
        REQUIRE(rec.last(GamepadAxis::LeftX).value_or(0) > 0.2f);
        REQUIRE(rec.last(GamepadAxis::LeftY).value_or(0) > 0.2f);
    };
    SUBCASE("Cancel") {
        StickLog log(f.stick);
        drag();
        touch(f.ctx, f.win, A::Cancel, {132, 432}, 1);
        CHECK_FALSE(f.stick.active());
        CHECK(f.stick.value() == Vec2{0, 0});
        CHECK(log.releases == 1);
        REQUIRE(log.moves.size() == 2);
        CHECK(log.moves.back() == Vec2{0, 0});
        CHECK(rec.last(GamepadAxis::LeftX) == 0.f);
        CHECK(rec.last(GamepadAxis::LeftY) == 0.f);
        CHECK(rec.last(GamepadAxis::RightX) == std::nullopt);  // the left stick only
        f.stick.setVisible(false);
        f.ctx.update(0);
        CHECK(log.releases == 1);
    }
    SUBCASE("hiding") {
        StickLog log(f.stick);
        drag();
        f.stick.setVisible(false, wb::Transition::Immediate);
        f.ctx.update(0);
        CHECK_FALSE(f.stick.active());
        CHECK(log.releases == 1);
        CHECK(log.moves.back() == Vec2{0, 0});
        CHECK(rec.last(GamepadAxis::LeftX) == 0.f);
        CHECK(rec.last(GamepadAxis::LeftY) == 0.f);
        // The rest of the gesture is ignored, and nothing is released again.
        touch(f.ctx, f.win, A::Up, {132, 432}, 1);
        f.stick.setVisible(true, wb::Transition::Immediate);
        f.ctx.update(0);
        CHECK(log.releases == 1);
        CHECK(log.moves.size() == 2);
    }
    SUBCASE("removal") {
        int releases = 0;
        std::vector<Vec2> moves;
        f.stick.released.connect([&] { ++releases; });
        f.stick.moved.connect([&](Vec2 v) { moves.push_back(v); });
        drag();
        f.stick.remove(wb::Transition::Immediate);
        CHECK(releases == 1);
        REQUIRE(!moves.empty());
        CHECK(moves.back() == Vec2{0, 0});
        f.ctx.update(0);  // the zeroed axes are routed
        CHECK(rec.last(GamepadAxis::LeftX) == 0.f);
        CHECK(rec.last(GamepadAxis::LeftY) == 0.f);
        touch(f.ctx, f.win, A::Up, {132, 432}, 1);
        CHECK(releases == 1);
    }
    SUBCASE("disabling") {
        StickLog log(f.stick);
        drag();
        f.stick.setEnabled(false);
        f.ctx.update(0);
        CHECK(log.releases == 1);
        CHECK(rec.last(GamepadAxis::LeftX) == 0.f);
    }
}

TEST_CASE("a second finger cannot steal an active stick but presses a button at once") {
    Fixture f;
    StickLog log(f.stick);
    ButtonLog blog(f.button);
    touch(f.ctx, f.win, A::Down, {100, 400}, 1);
    touch(f.ctx, f.win, A::Move, {132, 400}, 1);
    const Vec2 v = f.stick.value();
    touch(f.ctx, f.win, A::Down, {200, 500}, 2);
    CHECK(f.stick.baseCenter() == Vec2{100, 400});
    touch(f.ctx, f.win, A::Move, {250, 550}, 2);
    CHECK(f.stick.value() == v);
    queue(f.ctx, f.win, A::Down, {550, 550}, 3);
    f.ctx.update(0);
    CHECK(f.button.down());
    CHECK(blog.pressed == 1);
    CHECK(f.button.state().has(wb::WidgetState::Pressed));
    touch(f.ctx, f.win, A::Up, {250, 550}, 2);
    CHECK(f.stick.active());
    CHECK(log.releases == 0);
    touch(f.ctx, f.win, A::Move, {100, 464}, 1);  // the first finger still drives it
    CHECK(near(f.stick.value(), {0, 1}));
    touch(f.ctx, f.win, A::Up, {100, 464}, 1);
    CHECK(log.releases == 1);
    CHECK(f.button.down());
    touch(f.ctx, f.win, A::Up, {550, 550}, 3);
    CHECK(blog.released == 1);
}

TEST_CASE("a family switch releases every held touch control") {
    Fixture f;
    f.stick.remove(wb::Transition::Immediate);
    auto& controls = f.canvas.add<wb::TouchControls>();
    auto& stick = place(controls.add<wb::VirtualStick>(), 0, 300, 300, 600);
    auto& button = place(controls.add<wb::TouchButton>("B"), 500, 500, 600, 600);
    f.ctx.update(0);
    REQUIRE(controls.visible());
    StickLog log(stick);
    ButtonLog blog(button);
    touch(f.ctx, f.win, A::Down, {100, 400}, 1);
    touch(f.ctx, f.win, A::Move, {150, 400}, 1);
    touch(f.ctx, f.win, A::Down, {550, 550}, 2);
    REQUIRE(stick.active());
    REQUIRE(button.down());
    // Released before the family signal (and before the controls hide).
    bool seenHeld = true;
    wb::ScopedConnection c = f.ctx.inputFamilyChanged.connect([&](wb::InputFamily) {
        seenHeld = stick.active() || button.down();
    });
    f.ctx.queueEvent(f.win.id(), wb::GamepadEvent{GamepadButton::A, true, 0});
    f.ctx.update(0);
    CHECK(f.ctx.inputFamily() == wb::InputFamily::Gamepad);
    CHECK_FALSE(seenHeld);
    c = {};  // the controls go below
    CHECK_FALSE(stick.active());
    CHECK_FALSE(button.down());
    CHECK(log.releases == 1);
    CHECK(log.moves.back() == Vec2{0, 0});
    CHECK(blog.released == 1);
    CHECK_FALSE(controls.visible());
    // The fingers' ends change nothing more.
    touch(f.ctx, f.win, A::Up, {150, 400}, 1);
    touch(f.ctx, f.win, A::Up, {550, 550}, 2);
    CHECK(log.releases == 1);
    CHECK(blog.released == 1);
    // A standalone button is released too.
    f.ctx.setInputFamily(wb::InputFamily::Touch);
    f.ctx.update(0);
    ButtonLog solo(f.button);
    controls.remove(wb::Transition::Immediate);
    f.ctx.update(0);
    touch(f.ctx, f.win, A::Down, {550, 550}, 3);
    REQUIRE(f.button.down());
    f.ctx.setInputFamily(wb::InputFamily::KeyboardMouse);
    CHECK_FALSE(f.button.down());
    CHECK(solo.released == 1);
}

TEST_CASE("a touch button stays down when the finger slides off and releases on Up") {
    Fixture f;
    ButtonLog log(f.button);
    touch(f.ctx, f.win, A::Down, {550, 550}, 4);
    CHECK(f.button.down());
    CHECK(log.pressed == 1);
    touch(f.ctx, f.win, A::Move, {700, 300}, 4);
    CHECK(f.button.down());
    CHECK(f.button.state().has(wb::WidgetState::Pressed));
    CHECK(log.released == 0);
    touch(f.ctx, f.win, A::Up, {700, 300}, 4);
    CHECK_FALSE(f.button.down());
    CHECK(!f.button.state().has(wb::WidgetState::Pressed));
    CHECK(log.pressed == 1);
    CHECK(log.released == 1);
    // A Cancel releases too.
    touch(f.ctx, f.win, A::Down, {550, 550}, 4);
    touch(f.ctx, f.win, A::Cancel, {550, 550}, 4);
    CHECK(log.released == 2);
    // So does hiding, once.
    touch(f.ctx, f.win, A::Down, {550, 550}, 4);
    f.button.setVisible(false, wb::Transition::Immediate);
    f.ctx.update(0);
    CHECK_FALSE(f.button.down());
    CHECK(log.released == 3);
    touch(f.ctx, f.win, A::Up, {550, 550}, 4);
    CHECK(log.released == 3);
    // A release still owed when the next press comes is paid first.
    f.button.setVisible(true, wb::Transition::Immediate);
    f.ctx.update(0);
    touch(f.ctx, f.win, A::Down, {550, 550}, 4);
    f.button.setVisible(false, wb::Transition::Immediate);
    f.button.setVisible(true, wb::Transition::Immediate);
    f.ctx.update(0);  // lays the button out again (the poll pays the release here)
    CHECK(log.released == 4);
    touch(f.ctx, f.win, A::Down, {550, 550}, 5);
    CHECK(log.pressed == 5);
    f.button.setVisible(false, wb::Transition::Immediate);
    f.button.setVisible(true, wb::Transition::Immediate);
    touch(f.ctx, f.win, A::Down, {550, 550}, 6);  // routed before the poll
    CHECK(log.released == 5);
    CHECK(log.pressed == 6);
    CHECK(f.button.down());
    touch(f.ctx, f.win, A::Up, {550, 550}, 6);
    CHECK(log.released == 6);
}

TEST_CASE("hold fires once after 0.5 s and repeat fires on its interval") {
    Fixture f;
    CHECK(f.button.hold() == 0.5);
    f.button.setRepeat(0.25, 0.125);
    ButtonLog log(f.button);
    touch(f.ctx, f.win, A::Down, {550, 550}, 1);
    std::vector<int> held, repeated;
    for (int i = 0; i < 6; ++i) {
        f.ctx.update(0.125);
        held.push_back(log.held);
        repeated.push_back(log.repeated);
    }
    // t = 0.125 .. 0.75 after the press.
    CHECK(held == std::vector<int>{0, 0, 0, 1, 1, 1});
    CHECK(repeated == std::vector<int>{0, 1, 2, 3, 4, 5});
    touch(f.ctx, f.win, A::Up, {550, 550}, 1);
    f.ctx.update(1);
    CHECK(log.held == 1);
    CHECK(log.repeated == 5);
    // A large step repeats once per update, and 0 turns hold off.
    f.button.setHold(0);
    touch(f.ctx, f.win, A::Down, {550, 550}, 1);
    f.ctx.update(10);
    CHECK(log.repeated == 6);
    f.ctx.update(0.125);
    CHECK(log.repeated == 7);
    CHECK(log.held == 1);
    touch(f.ctx, f.win, A::Up, {550, 550}, 1);
    // The interval is at least 1/240 s; a non-positive delay turns repeat off.
    f.button.setRepeat(0, 0.125);
    touch(f.ctx, f.win, A::Down, {550, 550}, 1);
    f.ctx.update(1);
    CHECK(log.repeated == 7);
    touch(f.ctx, f.win, A::Up, {550, 550}, 1);
}

TEST_CASE("a touch button counts a non-finite repeat interval as the 1/240 s minimum") {
    for (const double bad : {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()}) {
        CAPTURE(bad);
        Fixture f;
        f.button.setHold(0);
        f.button.setRepeat(0.25, bad);
        ButtonLog log(f.button);
        touch(f.ctx, f.win, A::Down, {550, 550}, 1);
        f.ctx.update(0.26);
        CHECK(log.repeated == 1);
        f.ctx.update(0.001);  // under 1/240: not yet
        CHECK(log.repeated == 1);
        f.ctx.update(0.01);
        CHECK(log.repeated == 2);
        f.ctx.update(0.01);
        CHECK(log.repeated == 3);
        touch(f.ctx, f.win, A::Up, {550, 550}, 1);
    }
}

TEST_CASE("a touch button with a gamepad button triggers a binding in the same update") {
    Fixture f;
    auto& cmd = f.ctx.commands().add("jump", "Jump");
    cmd.setGamepadButton(GamepadButton::Start);
    int triggered = 0;
    cmd.triggered.connect([&] { ++triggered; });
    f.button.setGamepadButton(GamepadButton::Start);
    touch(f.ctx, f.win, A::Down, {550, 550}, 1);
    CHECK(triggered == 1);
    touch(f.ctx, f.win, A::Up, {550, 550}, 1);
    CHECK(triggered == 1);
    // The virtual pad never switches the family and is never listed.
    CHECK(f.ctx.inputFamily() == wb::InputFamily::Touch);
    CHECK(f.ctx.gamepads().empty());
    // The focused widget is offered the press and the release first.
    auto& rec = f.canvas.add<PadRecorder>();
    f.ctx.update(0);
    rec.focus();
    touch(f.ctx, f.win, A::Down, {550, 550}, 1);
    touch(f.ctx, f.win, A::Up, {550, 550}, 1);
    REQUIRE(rec.buttons.size() == 2);
    CHECK(rec.buttons[0].down);
    CHECK_FALSE(rec.buttons[1].down);
    CHECK(rec.buttons[0].gamepadId == wb::kVirtualGamepadId);
    CHECK(rec.buttons[1].button == GamepadButton::Start);
    CHECK(triggered == 2);
}

TEST_CASE("a virtual stick navigates menus through the synthesised D-pad") {
    Fixture f;
    auto& col = place(f.canvas.add<wb::Column>(), 400, 0, 600, 200);
    auto& b1 = col.add<wb::Button>("one");
    auto& b2 = col.add<wb::Button>("two");
    f.ctx.update(0);
    b1.focus();
    f.stick.setGamepadStick(wb::GamepadStick::Left);
    queue(f.ctx, f.win, A::Down, {100, 400}, 1);
    queue(f.ctx, f.win, A::Move, {100, 464}, 1);
    f.ctx.update(0);
    CHECK(b2.hasFocus());
    touch(f.ctx, f.win, A::Move, {100, 336}, 1);  // straight up: the down releases, up presses
    CHECK(b1.hasFocus());
    touch(f.ctx, f.win, A::Up, {100, 336}, 1);
    touch(f.ctx, f.win, A::Down, {100, 400}, 1);
    touch(f.ctx, f.win, A::Move, {100, 336}, 1);  // the release centred it: a new press
    CHECK(b1.hasFocus());  // nothing above
    touch(f.ctx, f.win, A::Up, {100, 336}, 1);
    // A right stick never navigates.
    f.stick.setGamepadStick(wb::GamepadStick::Right);
    touch(f.ctx, f.win, A::Down, {100, 400}, 1);
    touch(f.ctx, f.win, A::Move, {100, 464}, 1);
    CHECK(b1.hasFocus());
    touch(f.ctx, f.win, A::Up, {100, 464}, 1);
}

TEST_CASE("TouchControls shows only for Touch and lays out inside the safe rect") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{800, 600}});
    win.setRespectSafeArea(false);
    win.setSafeInsets({10, 20, 30, 40});
    auto& controls = win.root().add<wb::TouchControls>();
    auto& b = controls.add<wb::TouchButton>("A");
    b.layout().anchors = {1, 1, 1, 1};
    b.layout().offsets = {-100, -100, -20, -20};
    ctx.update(0);
    CHECK(ctx.inputFamily() == wb::InputFamily::KeyboardMouse);
    CHECK_FALSE(controls.visible());
    ctx.setInputFamily(wb::InputFamily::Touch);
    CHECK(controls.visible());
    ctx.update(0);
    const wb::Rect safe = win.safeRect();
    CHECK(safe == wb::Rect{10, 20, 760, 540});
    CHECK(b.bounds() == wb::Rect{safe.x + safe.w - 100, safe.y + safe.h - 100, 80, 80});
    // A safe-rect change moves the controls.
    win.setSafeInsets({0, 0, 0, 0});
    ctx.update(0);
    CHECK(b.bounds() == wb::Rect{700, 500, 80, 80});
    ctx.setInputFamily(wb::InputFamily::Xbox);
    CHECK_FALSE(controls.visible());
    controls.setAlwaysVisible(true);
    CHECK(controls.visible());
    ctx.setInputFamily(wb::InputFamily::KeyboardMouse);
    CHECK(controls.visible());
    controls.setAlwaysVisible(false);
    CHECK_FALSE(controls.visible());
}

TEST_CASE("empty space in TouchControls passes the pointer through") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{800, 600}});
    auto& canvas = win.root().add<wb::Canvas>();
    int pressedBelow = 0;
    auto& below = place(canvas.add<wb::Button>("below"), 0, 0, 800, 600);
    below.clicked.connect([&] { ++pressedBelow; });
    auto& controls = place(canvas.add<wb::TouchControls>(), 0, 0, 800, 600);
    auto& tb = place(controls.add<wb::TouchButton>("A"), 500, 500, 600, 600);
    ctx.setInputFamily(wb::InputFamily::Touch);
    ctx.update(0);
    REQUIRE(controls.visible());
    touch(ctx, win, A::Down, {50, 50}, 1);
    touch(ctx, win, A::Up, {50, 50}, 1);
    CHECK(pressedBelow == 1);
    touch(ctx, win, A::Down, {550, 550}, 1);
    CHECK(tb.down());
    touch(ctx, win, A::Up, {550, 550}, 1);
    CHECK(pressedBelow == 1);
}

TEST_CASE("the mouse is ignored unless setAcceptsMouse is on") {
    Fixture f;
    constexpr auto M = wb::PointerType::Mouse;
    ButtonLog blog(f.button);
    touch(f.ctx, f.win, A::Down, {100, 400}, 0, M);
    CHECK_FALSE(f.stick.active());
    touch(f.ctx, f.win, A::Up, {100, 400}, 0, M);
    touch(f.ctx, f.win, A::Down, {550, 550}, 0, M);
    CHECK_FALSE(f.button.down());
    touch(f.ctx, f.win, A::Up, {550, 550}, 0, M);
    CHECK(blog.pressed == 0);
    f.stick.setAcceptsMouse(true);
    f.button.setAcceptsMouse(true);
    CHECK(f.stick.acceptsMouse());
    touch(f.ctx, f.win, A::Down, {100, 400}, 0, M);
    touch(f.ctx, f.win, A::Move, {132, 400}, 0, M);
    CHECK(f.stick.active());
    CHECK(near(f.stick.value(), {rescaled(0.5f), 0}));
    touch(f.ctx, f.win, A::Up, {132, 400}, 0, M);
    CHECK_FALSE(f.stick.active());
    touch(f.ctx, f.win, A::Down, {550, 550}, 0, M);
    CHECK(f.button.down());
    touch(f.ctx, f.win, A::Up, {550, 550}, 0, M);
    CHECK(blog.pressed == 1);
    CHECK(blog.released == 1);
}

TEST_CASE("destroying the window of held touch controls releases nothing and reaches no other window") {
    int moves = 0, releases = 0, buttonReleases = 0, triggered = 0;
    wb::Context ctx;
    auto& win1 = ctx.createWindow({.size{800, 600}});
    auto& win2 = ctx.createWindow({.size{800, 600}});
    auto& canvas = win1.root().add<wb::Canvas>();
    auto& stick = place(canvas.add<wb::VirtualStick>(), 0, 300, 300, 600);
    auto& button = place(canvas.add<wb::TouchButton>("A"), 500, 500, 600, 600);
    stick.setGamepadStick(wb::GamepadStick::Left);
    button.setGamepadButton(GamepadButton::Start);
    auto& col = win2.root().add<wb::Column>();
    auto& b1 = col.add<wb::Button>("one");
    auto& b2 = col.add<wb::Button>("two");
    auto& cmd = ctx.commands().add("pause", "Pause");
    cmd.setGamepadButton(GamepadButton::Start);
    cmd.triggered.connect([&] { ++triggered; });
    ctx.setInputFamily(wb::InputFamily::Touch);
    ctx.update(0);
    b1.focus();
    stick.moved.connect([&](Vec2) { ++moves; });
    stick.released.connect([&] { ++releases; });
    button.released.connect([&] { ++buttonReleases; });
    touch(ctx, win1, A::Down, {100, 400}, 1);
    touch(ctx, win1, A::Move, {100, 464}, 1);  // held straight down
    touch(ctx, win1, A::Down, {550, 550}, 2);
    REQUIRE(stick.active());
    REQUIRE(button.down());
    REQUIRE(triggered == 1);
    const int movesBefore = moves;
    ctx.destroyWindow(win1);
    for (int i = 0; i < 5; ++i) ctx.update(0.25);  // past the D-pad repeat delay
    CHECK(moves == movesBefore);
    CHECK(releases == 0);
    CHECK(buttonReleases == 0);
    CHECK(triggered == 1);
    CHECK(b1.hasFocus());  // no virtual D-pad press or repeat reached win2
    CHECK_FALSE(b2.hasFocus());
}

TEST_CASE("destroying the Context while touch controls are held runs no handler") {
    int moves = 0, releases = 0, buttonReleases = 0;
    {
        wb::Context ctx;
        auto& win = ctx.createWindow({.size{800, 600}});
        auto& canvas = win.root().add<wb::Canvas>();
        auto& stick = place(canvas.add<wb::VirtualStick>(), 0, 300, 300, 600);
        auto& button = place(canvas.add<wb::TouchButton>("A"), 500, 500, 600, 600);
        stick.setGamepadStick(wb::GamepadStick::Left);
        button.setGamepadButton(GamepadButton::Start);
        ctx.setInputFamily(wb::InputFamily::Touch);
        ctx.update(0);
        touch(ctx, win, A::Down, {100, 400}, 1);
        touch(ctx, win, A::Move, {132, 432}, 1);
        touch(ctx, win, A::Down, {550, 550}, 2);
        REQUIRE(stick.active());
        REQUIRE(button.down());
        moves = 0;
        stick.moved.connect([&](Vec2) { ++moves; });
        stick.released.connect([&] { ++releases; });
        button.released.connect([&] { ++buttonReleases; });
    }
    CHECK(moves == 0);
    CHECK(releases == 0);
    CHECK(buttonReleases == 0);
}

TEST_CASE("a touch button pressed again after a lost release stays up when released disables, hides or removes it") {
    for (const Ends how : {Ends::Disables, Ends::Hides, Ends::Removes}) {
        CAPTURE(static_cast<int>(how));
        Fixture f;
        auto& rec = f.canvas.add<PadRecorder>();
        f.ctx.update(0);
        rec.focus();
        f.button.setGamepadButton(GamepadButton::A);
        ButtonLog log(f.button);
        bool gone = false;
        f.button.destroyed.connect([&gone] { gone = true; });
        f.button.released.connect([&f, how] {
            if (how == Ends::Disables) f.button.setEnabled(false);
            else if (how == Ends::Hides) f.button.setVisible(false, wb::Transition::Immediate);
            else f.button.remove(wb::Transition::Immediate);
        });
        touch(f.ctx, f.win, A::Down, {550, 550}, 1);
        REQUIRE(f.button.down());
        touch(f.ctx, f.win, A::Down, {550, 550}, 1);  // its Up never came
        f.ctx.update(0);
        CHECK(log.pressed == 1);
        CHECK(log.released == 1);
        CHECK(gone == (how == Ends::Removes));
        if (!gone) CHECK_FALSE(f.button.down());
        REQUIRE(rec.buttons.size() == 2);
        CHECK(rec.buttons[0].down);
        CHECK_FALSE(rec.buttons[1].down);
        f.ctx.update(1);
        CHECK(log.held == 0);
    }
}

TEST_CASE("a stick pressed again after a lost release lets go when released disables, hides or removes it") {
    for (const Ends how : {Ends::Disables, Ends::Hides, Ends::Removes}) {
        CAPTURE(static_cast<int>(how));
        Fixture f;
        auto& rec = f.canvas.add<PadRecorder>();
        f.ctx.update(0);
        rec.focus();
        f.stick.setGamepadStick(wb::GamepadStick::Left);
        f.stick.setMode(wb::VirtualStick::Mode::Fixed);  // off its centre from the press on
        StickLog log(f.stick);
        bool gone = false;
        f.stick.destroyed.connect([&gone] { gone = true; });
        f.stick.released.connect([&f, how] {
            if (how == Ends::Disables) f.stick.setEnabled(false);
            else if (how == Ends::Hides) f.stick.setVisible(false, wb::Transition::Immediate);
            else f.stick.remove(wb::Transition::Immediate);
        });
        touch(f.ctx, f.win, A::Down, {200, 450}, 1);
        REQUIRE(f.stick.active());
        touch(f.ctx, f.win, A::Down, {200, 450}, 1);  // its Up never came
        f.ctx.update(0);
        CHECK(log.releases == 1);
        CHECK(gone == (how == Ends::Removes));
        if (!gone) {
            CHECK_FALSE(f.stick.active());
            CHECK(f.stick.value() == Vec2{0, 0});
        }
        CHECK(log.moves.back() == Vec2{0, 0});
        CHECK(rec.last(GamepadAxis::LeftX) == 0.f);
    }
}

TEST_CASE("a second Down after a lost release is a press of its own") {
    Fixture f;
    ButtonLog button(f.button);
    StickLog stick(f.stick);
    for (int i = 0; i < 2; ++i) {
        touch(f.ctx, f.win, A::Down, {550, 550}, 1);
        touch(f.ctx, f.win, A::Down, {100, 400}, 2);
    }
    CHECK(button.pressed == 2);
    CHECK(button.released == 1);
    CHECK(stick.releases == 1);
    CHECK(f.button.down());
    CHECK(f.stick.active());
    touch(f.ctx, f.win, A::Up, {550, 550}, 1);
    CHECK(button.released == 2);
}

TEST_CASE("a screen reader's tap presses a touch button whose last release is still owed") {
    struct Tapped : wb::TouchButton {
        using TouchButton::TouchButton;
        bool tap() { return performAccessibilityAction(wb::AccessAction::Activate, {}); }
    };
    Fixture f;
    auto& b = place(f.canvas.add<Tapped>("B"), 300, 0, 400, 100);
    f.ctx.update(0);
    ButtonLog log(b);
    bool disables = false;
    b.released.connect([&] {
        if (disables) b.setEnabled(false);
    });
    touch(f.ctx, f.win, A::Down, {350, 50}, 1);
    b.setEnabled(false);
    b.setEnabled(true);
    REQUIRE(log.released == 0);
    CHECK(b.tap());
    CHECK(log.pressed == 2);
    CHECK(log.released == 2);
    touch(f.ctx, f.win, A::Up, {350, 50}, 1);
    // The owed release disables it: no tap.
    touch(f.ctx, f.win, A::Down, {350, 50}, 1);
    b.setEnabled(false);
    b.setEnabled(true);
    disables = true;
    b.tap();
    CHECK(log.pressed == 3);
    CHECK(log.released == 3);
    CHECK_FALSE(b.down());
}

// Nothing around a direct call makes a removal wait, so this is for the ASan run above all.
TEST_CASE("touch controls may be removed by the handlers of an event that a host sends itself") {
    Fixture f;
    bool gone = false;
    const auto event = [](A a, Vec2 p) { return wb::PointerEvent{a, wb::PointerType::Touch, p, 0, 1}; };
    SUBCASE("a stick's moved") {
        f.stick.destroyed.connect([&gone] { gone = true; });
        f.stick.handleEvent(event(A::Down, {100, 400}));
        f.stick.moved.connect([&f](Vec2) { f.stick.remove(); });
        f.stick.handleEvent(event(A::Up, {100, 400}));
    }
    SUBCASE("a stick's owed release") {
        f.stick.destroyed.connect([&gone] { gone = true; });
        f.stick.released.connect([&f] { f.stick.remove(); });
        touch(f.ctx, f.win, A::Down, {100, 400}, 1);
        f.stick.setEnabled(false);
        f.stick.setEnabled(true);
        f.stick.handleEvent(event(A::Down, {100, 400}));
    }
    SUBCASE("a button's owed release") {
        f.button.destroyed.connect([&gone] { gone = true; });
        f.button.released.connect([&f] { f.button.remove(); });
        touch(f.ctx, f.win, A::Down, {550, 550}, 1);
        f.button.setEnabled(false);
        f.button.setEnabled(true);
        f.button.handleEvent(event(A::Down, {550, 550}));
    }
    CHECK(gone);
}
