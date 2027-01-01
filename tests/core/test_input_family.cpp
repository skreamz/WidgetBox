#include <doctest/doctest.h>

#include <memory>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/detail/native_dialog.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::InputFamily;

struct Fixture {
    wb::Context ctx;
    wb::Window* win;
    std::vector<InputFamily> changes;
    wb::Connection conn;
    Fixture() {
        win = &ctx.createWindow({.size{300, 300}});
        conn = ctx.inputFamilyChanged.connect([this](InputFamily f) { changes.push_back(f); });
        ctx.update(0);
    }
    void send(wb::Event e) {
        ctx.queueEvent(win->id(), std::move(e));
        ctx.update(0);
    }
    void move(float x, float y) { send(wb::PointerEvent{wb::PointerAction::Move, wb::PointerType::Mouse, {x, y}}); }
    void pad(wb::GamepadButton b, int id) { send(wb::GamepadEvent{b, true, id}); }
};

}  // namespace

TEST_CASE("the family starts as KeyboardMouse and setInputFamily changes it once") {
    Fixture f;
    CHECK(f.ctx.inputFamily() == InputFamily::KeyboardMouse);
    f.ctx.setInputFamily(InputFamily::Xbox);
    CHECK(f.ctx.inputFamily() == InputFamily::Xbox);
    f.ctx.setInputFamily(InputFamily::Xbox);
    CHECK(f.changes == std::vector<InputFamily>{InputFamily::Xbox});
}

TEST_CASE("a pad's button switches to its type's family and an unknown pad to Gamepad") {
    Fixture f;
    f.ctx.queueGamepadDevice({1, true, wb::GamepadType::PlayStation, "ps"});
    f.ctx.queueGamepadDevice({2, true, wb::GamepadType::Nintendo, "ns"});
    f.ctx.update(0);
    f.pad(wb::GamepadButton::A, 1);
    CHECK(f.ctx.inputFamily() == InputFamily::PlayStation);
    f.pad(wb::GamepadButton::A, 2);
    CHECK(f.ctx.inputFamily() == InputFamily::Nintendo);
    f.pad(wb::GamepadButton::A, 77);
    CHECK(f.ctx.inputFamily() == InputFamily::Gamepad);
    f.ctx.queueGamepadDevice({3, true, wb::GamepadType::Generic, "g"});
    f.ctx.queueGamepadDevice({4, true, wb::GamepadType::Xbox, "x"});
    f.ctx.update(0);
    f.pad(wb::GamepadButton::B, 4);
    CHECK(f.ctx.inputFamily() == InputFamily::Xbox);
    // A repeat does not switch.
    f.send(wb::KeyEvent{wb::Key::A, true});
    CHECK(f.ctx.inputFamily() == InputFamily::KeyboardMouse);
    f.send(wb::GamepadEvent{wb::GamepadButton::A, true, 1, true});
    CHECK(f.ctx.inputFamily() == InputFamily::KeyboardMouse);
    // A button up does not switch.
    f.send(wb::GamepadEvent{wb::GamepadButton::A, false, 1});
    CHECK(f.ctx.inputFamily() == InputFamily::KeyboardMouse);
}

TEST_CASE("stick drift below the dead zone never switches") {
    Fixture f;
    for (int i = 0; i < 100; ++i) f.send(wb::GamepadAxisEvent{wb::GamepadAxis::LeftX, 0.3f, 5});
    CHECK(f.ctx.inputFamily() == InputFamily::KeyboardMouse);
    CHECK(f.changes.empty());
    f.send(wb::GamepadAxisEvent{wb::GamepadAxis::LeftX, 0.5f, 5});
    CHECK(f.ctx.inputFamily() == InputFamily::Gamepad);
    f.ctx.setInputFamily(InputFamily::Touch);
    f.send(wb::GamepadAxisEvent{wb::GamepadAxis::RightTrigger, 0.6f, 5});
    CHECK(f.ctx.inputFamily() == InputFamily::Gamepad);
}

TEST_CASE("a touch Down switches to Touch and touch moves without Down do not") {
    Fixture f;
    f.send(wb::PointerEvent{wb::PointerAction::Move, wb::PointerType::Touch, {10, 10}, 0, 5});
    f.send(wb::PointerEvent{wb::PointerAction::Up, wb::PointerType::Touch, {10, 10}, 0, 5});
    CHECK(f.ctx.inputFamily() == InputFamily::KeyboardMouse);
    f.send(wb::PointerEvent{wb::PointerAction::Down, wb::PointerType::Touch, {10, 10}, 0, 5});
    CHECK(f.ctx.inputFamily() == InputFamily::Touch);
    f.ctx.setInputFamily(InputFamily::Xbox);
    f.send(wb::PointerEvent{wb::PointerAction::Move, wb::PointerType::Touch, {40, 40}, 0, 5});
    CHECK(f.ctx.inputFamily() == InputFamily::Xbox);
    f.send(wb::PointerEvent{wb::PointerAction::Down, wb::PointerType::Pen, {10, 10}, 0, 6});
    CHECK(f.ctx.inputFamily() == InputFamily::Touch);
}

TEST_CASE("mouse jitter under 8 units keeps a pad family and 8 units of travel switches") {
    Fixture f;
    f.ctx.setInputFamily(InputFamily::Xbox);
    f.move(100, 100);
    f.move(103, 100);
    f.move(106, 100);
    CHECK(f.ctx.inputFamily() == InputFamily::Xbox);
    f.move(109, 100);
    CHECK(f.ctx.inputFamily() == InputFamily::KeyboardMouse);
    // The accumulator restarts when the family leaves KeyboardMouse.
    f.ctx.setInputFamily(InputFamily::Xbox);
    f.move(112, 100);
    f.move(115, 100);
    CHECK(f.ctx.inputFamily() == InputFamily::Xbox);
    f.move(118, 100);
    CHECK(f.ctx.inputFamily() == InputFamily::KeyboardMouse);
    // A button Down and a wheel switch at once.
    f.ctx.setInputFamily(InputFamily::Gamepad);
    f.send(wb::PointerEvent{wb::PointerAction::Down, wb::PointerType::Mouse, {5, 5}});
    CHECK(f.ctx.inputFamily() == InputFamily::KeyboardMouse);
    f.send(wb::PointerEvent{wb::PointerAction::Up, wb::PointerType::Mouse, {5, 5}});
    f.ctx.setInputFamily(InputFamily::Gamepad);
    f.send(wb::ScrollEvent{{5, 5}, {0, 1}});
    CHECK(f.ctx.inputFamily() == InputFamily::KeyboardMouse);
}

TEST_CASE("keys from a soft keyboard while a text field is focused keep the Touch family") {
    Fixture f;
    auto& tf = f.win->root().add<wb::TextField>("ab");
    f.ctx.update(0);
    tf.focus();
    f.ctx.setInputFamily(InputFamily::Touch);
    f.send(wb::KeyEvent{wb::Key::Backspace, true});
    CHECK(f.ctx.inputFamily() == InputFamily::Touch);
    f.ctx.setInputFamily(InputFamily::Xbox);  // not Touch: a real key switches
    f.send(wb::KeyEvent{wb::Key::Backspace, true});
    CHECK(f.ctx.inputFamily() == InputFamily::KeyboardMouse);
}

TEST_CASE("Back and text input never switch the family") {
    Fixture f;
    f.ctx.setInputFamily(InputFamily::Touch);
    f.send(wb::KeyEvent{wb::Key::Back, true});
    f.send(wb::KeyEvent{wb::Key::Back, false});
    f.send(wb::TextInputEvent{"x"});
    f.send(wb::TextEditingEvent{"x"});
    CHECK(f.ctx.inputFamily() == InputFamily::Touch);
    f.ctx.setInputFamily(InputFamily::Xbox);
    f.send(wb::KeyEvent{wb::Key::Back, true});
    CHECK(f.ctx.inputFamily() == InputFamily::Xbox);
    f.send(wb::KeyEvent{wb::Key::A, false});  // a key up never switches
    CHECK(f.ctx.inputFamily() == InputFamily::Xbox);
}

TEST_CASE("an unmapped key down never switches the family") {
    // Headset and media buttons and OEM keys arrive as Key::Unknown: a phone stays in Touch.
    Fixture f;
    f.ctx.setInputFamily(InputFamily::Touch);
    f.send(wb::KeyEvent{wb::Key::Unknown, true});
    f.send(wb::KeyEvent{wb::Key::Unknown, false});
    CHECK(f.ctx.inputFamily() == InputFamily::Touch);
    f.ctx.setInputFamily(InputFamily::PlayStation);
    f.send(wb::KeyEvent{wb::Key::Unknown, true});
    CHECK(f.ctx.inputFamily() == InputFamily::PlayStation);
    f.send(wb::KeyEvent{wb::Key::A, true});  // a mapped key still switches
    CHECK(f.ctx.inputFamily() == InputFamily::KeyboardMouse);
}

TEST_CASE("input family: a modifier alone changes nothing") {
    Fixture f;
    for (const InputFamily family : {InputFamily::Touch, InputFamily::Xbox}) {
        f.ctx.setInputFamily(family);
        for (int i = static_cast<int>(wb::Key::Unknown); i <= static_cast<int>(wb::Key::F24); ++i) {
            const auto k = static_cast<wb::Key>(i);
            if (!wb::isModifierKey(k) && k != wb::Key::CapsLock && k != wb::Key::NumLock) continue;
            CAPTURE(i);
            f.send(wb::KeyEvent{k, true, false, {.shift = true}});
            f.send(wb::KeyEvent{k, false});
            CHECK(f.ctx.inputFamily() == family);
        }
    }
    CHECK_FALSE(f.win->focusVisible());
    f.send(wb::KeyEvent{wb::Key::Keypad5, true});
    CHECK(f.ctx.inputFamily() == InputFamily::KeyboardMouse);
}

TEST_CASE("virtual pad events never switch the family") {
    Fixture f;
    f.ctx.setInputFamily(InputFamily::Touch);
    f.pad(wb::GamepadButton::A, wb::kVirtualGamepadId);
    f.send(wb::GamepadAxisEvent{wb::GamepadAxis::LeftX, 1.0f, wb::kVirtualGamepadId});
    CHECK(f.ctx.inputFamily() == InputFamily::Touch);
    f.pad(wb::GamepadButton::A, 9);
    CHECK(f.ctx.inputFamily() == InputFamily::Gamepad);
}

TEST_CASE("a family change redraws every window") {
    Fixture f;
    f.ctx.createWindow({.size{100, 100}});
    f.ctx.update(0);
    wb::test::clearRedraw(f.ctx);
    f.ctx.setInputFamily(InputFamily::Xbox);
    CHECK(f.ctx.needsRedraw());
    wb::test::clearRedraw(f.ctx);
    f.ctx.setInputFamily(InputFamily::Xbox);
    CHECK_FALSE(f.ctx.needsRedraw());
}

TEST_CASE("kept input sets the family and the active pad, and reaches nothing") {
    Fixture f;
    const auto keep = [&](wb::Event e) {
        f.ctx.queueKeptInput(f.win->id(), std::move(e));
        f.ctx.update(0);
        return f.ctx.inputFamily();
    };
    f.ctx.queueGamepadDevice({5, true, wb::GamepadType::Xbox, "pad"});
    int captured = 0;
    f.ctx.captureNextInput({}, [&](const wb::CapturedInput&) { ++captured; });
    // In queue order: a pad that connected just before is known by its type.
    CHECK(keep(wb::GamepadEvent{wb::GamepadButton::A, true, 5}) == InputFamily::Xbox);
    CHECK(f.ctx.activeGamepad() == 5);
    CHECK(keep(wb::KeyEvent{wb::Key::A, true}) == InputFamily::KeyboardMouse);
    CHECK(keep(wb::PointerEvent{wb::PointerAction::Down, wb::PointerType::Touch, {10, 10}, 0, 5}) == InputFamily::Touch);
    CHECK(captured == 0);  // the game's input is no binding for the UI
    // A window that is gone, and one behind a system dialog, as for any event.
    f.ctx.queueKeptInput(wb::WindowId{}, wb::KeyEvent{wb::Key::A, true});
    f.ctx.update(0);
    CHECK(f.ctx.inputFamily() == InputFamily::Touch);
    const auto owner = std::make_shared<int>(0);
    wb::detail::InputBlockHook::block(*f.win, owner, {});
    CHECK(keep(wb::KeyEvent{wb::Key::A, true}) == InputFamily::Touch);
    wb::detail::InputBlockHook::release(*f.win, owner.get());
    CHECK(keep(wb::KeyEvent{wb::Key::A, true}) == InputFamily::KeyboardMouse);
}
