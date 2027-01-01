// Input capture for remapping (Context::captureNextInput), the button names, and BindingButton.
#include <doctest/doctest.h>

#include <cctype>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/binding_button.hpp"
#include "widgetbox/button_prompt.hpp"
#include "widgetbox/command.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/detail/native_dialog.hpp"
#include "widgetbox/dialog.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/input_capture.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using B = wb::GamepadButton;

// A focusable widget that records the pad buttons and keys it sees.
struct Probe : wb::Widget {
    std::vector<wb::GamepadEvent> buttons;
    std::vector<wb::KeyEvent> keys;
    int axes = 0;
    bool focusable() const override { return true; }
    bool handleEvent(const wb::Event& e) override {
        if (auto* g = std::get_if<wb::GamepadEvent>(&e)) buttons.push_back(*g);
        if (auto* k = std::get_if<wb::KeyEvent>(&e)) keys.push_back(*k);
        if (std::holds_alternative<wb::GamepadAxisEvent>(e)) ++axes;
        return false;
    }
};

struct Fixture {
    wb::Context ctx;
    wb::Window& w = ctx.createWindow({.size{300, 300}});
    Probe& probe = w.root().add<Probe>();
    std::vector<wb::CapturedInput> results;
    Fixture() {
        ctx.queueGamepadDevice({1, true, wb::GamepadType::Xbox, "Pad"});
        ctx.update(0);
        probe.focus();
    }
    void capture(wb::InputCaptureOptions o = {}) {
        ctx.captureNextInput(o, [this](const wb::CapturedInput& r) { results.push_back(r); });
    }
    void pad(B b, bool down, int id = 1) {
        ctx.queueEvent(w.id(), wb::GamepadEvent{b, down, id});
        ctx.update(0);
    }
    void key(wb::Key k, bool down) {
        ctx.queueEvent(w.id(), wb::KeyEvent{k, down});
        ctx.update(0);
    }
    void axis(wb::GamepadAxis a, float v, int id = 1) {
        ctx.queueEvent(w.id(), wb::GamepadAxisEvent{a, v, id});
        ctx.update(0);
    }
};

}  // namespace

TEST_CASE("the next pad button is captured before routing, and its up is swallowed") {
    Fixture f;
    int bound = 0;
    auto binding = f.ctx.commands().bindButton(B::X, wb::ShortcutScope::application(), [&] {
        ++bound;
        return true;
    });
    f.capture();
    CHECK(f.ctx.capturingInput());
    f.pad(B::X, true);
    REQUIRE(f.results.size() == 1);
    CHECK(!f.results[0].cancelled());
    REQUIRE(std::holds_alternative<B>(f.results[0].input));
    CHECK(std::get<B>(f.results[0].input) == B::X);
    CHECK(f.results[0].gamepadId == 1);
    CHECK(!f.ctx.capturingInput());
    CHECK(f.probe.buttons.empty());
    CHECK(bound == 0);
    f.pad(B::X, false);
    CHECK(f.probe.buttons.empty());  // the matching up is swallowed too
    // Afterwards the pad routes as before.
    f.pad(B::X, true);
    CHECK(f.probe.buttons.size() == 1);
    CHECK(bound == 1);
    CHECK(f.results.size() == 1);
}

TEST_CASE("a captured D-pad press neither navigates nor reaches the focused widget") {
    Fixture f;
    auto& other = f.w.root().add<Probe>();
    f.ctx.update(0);
    f.capture();
    f.pad(B::DPadDown, true);
    f.pad(B::DPadDown, false);
    CHECK(f.w.focusedWidget() == &f.probe);
    CHECK(other.buttons.empty());
    REQUIRE(f.results.size() == 1);
    CHECK(std::get<B>(f.results[0].input) == B::DPadDown);
}

TEST_CASE("a capture works while a dialog is open") {
    Fixture f;
    auto& dlg = f.w.overlay().add<wb::Dialog>();
    dlg.open();
    f.ctx.update(0);
    f.capture();
    f.pad(B::B, true);  // would reject the dialog
    REQUIRE(f.results.size() == 1);
    CHECK(std::get<B>(f.results[0].input) == B::B);
    CHECK(dlg.isOpen());
}

TEST_CASE("Back cancels when backCancels is set, otherwise it is captured") {
    Fixture f;
    f.capture();
    f.pad(B::Back, true);
    REQUIRE(f.results.size() == 1);
    CHECK(f.results[0].cancelled());
    f.pad(B::Back, false);
    CHECK(f.probe.buttons.empty());
    f.capture({.backCancels = false});
    f.pad(B::Back, true);
    REQUIRE(f.results.size() == 2);
    CHECK(std::get<B>(f.results[1].input) == B::Back);
}

TEST_CASE("Escape cancels while keys are off and is captured while they are on") {
    Fixture f;
    f.capture();
    f.key(wb::Key::Q, true);  // other keys route as usual
    f.key(wb::Key::Q, false);
    CHECK(f.probe.keys.size() == 2);
    CHECK(f.results.empty());
    f.key(wb::Key::Escape, true);
    REQUIRE(f.results.size() == 1);
    CHECK(f.results[0].cancelled());
    f.key(wb::Key::Escape, false);
    CHECK(f.probe.keys.size() == 2);  // the Escape and its up were swallowed

    f.capture({.keys = true});
    f.key(wb::Key::Q, true);
    REQUIRE(f.results.size() == 2);
    REQUIRE(std::holds_alternative<wb::Key>(f.results[1].input));
    CHECK(std::get<wb::Key>(f.results[1].input) == wb::Key::Q);
    f.key(wb::Key::Q, false);
    f.capture({.keys = true});
    f.key(wb::Key::Escape, true);
    REQUIRE(f.results.size() == 3);
    CHECK(std::get<wb::Key>(f.results[2].input) == wb::Key::Escape);
    CHECK(f.probe.keys.size() == 2);
}

TEST_CASE("the timeout gives a cancelled result") {
    Fixture f;
    f.capture({.timeoutSeconds = 2});
    f.ctx.update(1.5);
    CHECK(f.results.empty());
    CHECK(f.ctx.capturingInput());
    f.ctx.update(0.6);
    REQUIRE(f.results.size() == 1);
    CHECK(f.results[0].cancelled());
    CHECK(!f.ctx.capturingInput());
    // No timeout (0) waits for ever.
    f.capture();
    f.ctx.update(1000);
    CHECK(f.ctx.capturingInput());
}

TEST_CASE("sticks and triggers are taken only when enabled, past 0.5") {
    Fixture f;
    f.capture({.triggers = false});
    f.axis(wb::GamepadAxis::RightTrigger, 0.9f);
    f.axis(wb::GamepadAxis::RightX, 0.9f);
    CHECK(f.results.empty());
    CHECK(f.probe.axes == 2);
    f.axis(wb::GamepadAxis::RightTrigger, 0.f);
    f.axis(wb::GamepadAxis::RightX, 0.f);
    f.ctx.cancelInputCapture();
    REQUIRE(f.results.size() == 1);
    CHECK(f.results[0].cancelled());

    f.probe.buttons.clear();  // the uncaptured trigger above pressed and released LeftTrigger
    f.capture();  // triggers on by default, sticks off
    f.axis(wb::GamepadAxis::LeftTrigger, 0.4f);
    CHECK(f.results.size() == 1);
    f.axis(wb::GamepadAxis::LeftTrigger, 0.6f);
    REQUIRE(f.results.size() == 2);
    REQUIRE(std::holds_alternative<wb::GamepadAxis>(f.results[1].input));
    CHECK(std::get<wb::GamepadAxis>(f.results[1].input) == wb::GamepadAxis::LeftTrigger);
    // The rest of that push is swallowed until the trigger lets go.
    const int seen = f.probe.axes;
    f.axis(wb::GamepadAxis::LeftTrigger, 0.8f);
    CHECK(f.probe.axes == seen);
    CHECK(f.probe.buttons.empty());  // no LeftTrigger button was synthesised
    f.axis(wb::GamepadAxis::LeftTrigger, 0.f);
    CHECK(f.probe.buttons.empty());

    f.capture({.sticks = true});
    f.axis(wb::GamepadAxis::RightY, -0.3f);
    CHECK(f.results.size() == 2);
    f.axis(wb::GamepadAxis::RightY, -0.7f);
    REQUIRE(f.results.size() == 3);
    REQUIRE(std::holds_alternative<wb::StickDirection>(f.results[2].input));
    const auto sd = std::get<wb::StickDirection>(f.results[2].input);
    CHECK(sd.stick == wb::GamepadStick::Right);
    CHECK(sd.dir == wb::NavDirection::Up);
    f.capture({.sticks = true});
    f.axis(wb::GamepadAxis::RightY, 0.f);  // the swallowed push ends: not a capture
    f.axis(wb::GamepadAxis::LeftX, 0.55f);
    REQUIRE(f.results.size() == 4);
    const auto sd2 = std::get<wb::StickDirection>(f.results[3].input);
    CHECK(sd2.stick == wb::GamepadStick::Left);
    CHECK(sd2.dir == wb::NavDirection::Right);
    CHECK(f.w.focusedWidget() == &f.probe);  // the captured stick did not navigate
}

TEST_CASE("a modifier alone is not captured, and routes on") {
    Fixture f;
    wb::InputCaptureOptions o;
    o.keys = true;
    f.capture(o);
    for (const wb::Key k : {wb::Key::LeftShift, wb::Key::RightCtrl, wb::Key::CapsLock, wb::Key::NumLock}) {
        f.key(k, true);
        f.key(k, false);
    }
    CHECK(f.results.empty());
    CHECK(f.ctx.capturingInput());
    CHECK(f.probe.keys.size() == 8);
    f.key(wb::Key::Keypad5, true);
    REQUIRE(f.results.size() == 1);
    CHECK(std::get<wb::Key>(f.results[0].input) == wb::Key::Keypad5);
}

TEST_CASE("the virtual pad is never captured") {
    Fixture f;
    f.capture();
    f.pad(B::A, true, wb::kVirtualGamepadId);
    CHECK(f.results.empty());
    CHECK(f.probe.buttons.size() == 1);
}

TEST_CASE("a second capture replaces the first, which gets a cancelled result") {
    Fixture f;
    std::vector<int> order;
    f.ctx.captureNextInput({}, [&](const wb::CapturedInput& r) { order.push_back(r.cancelled() ? -1 : 1); });
    f.ctx.captureNextInput({}, [&](const wb::CapturedInput& r) { order.push_back(r.cancelled() ? -2 : 2); });
    CHECK(order == std::vector<int>{-1});
    f.pad(B::Y, true);
    CHECK(order == std::vector<int>{-1, 2});
}

TEST_CASE("a callback that starts another capture gets one callback per capture") {
    Fixture f;
    int calls = 0;
    std::vector<B> got;
    std::function<void(const wb::CapturedInput&)> again = [&](const wb::CapturedInput& r) {
        ++calls;
        if (!r.cancelled()) got.push_back(std::get<B>(r.input));
        if (calls == 1) f.ctx.captureNextInput({}, again);
    };
    f.ctx.captureNextInput({}, again);
    f.pad(B::X, true);
    CHECK(calls == 1);
    CHECK(f.ctx.capturingInput());
    f.pad(B::X, false);  // swallowed, not captured
    CHECK(calls == 1);
    f.pad(B::Y, true);
    CHECK(calls == 2);
    CHECK(got == std::vector<B>{B::X, B::Y});
    CHECK(!f.ctx.capturingInput());
}

TEST_CASE("destroying the Context drops the capture with no callback") {
    int calls = 0;
    auto token = std::make_shared<int>(0);
    std::weak_ptr<int> watch = token;
    {
        wb::Context ctx;
        ctx.createWindow({.size{100, 100}});
        ctx.captureNextInput({}, [&calls, t = std::move(token)](const wb::CapturedInput&) { ++calls; });
    }
    CHECK(calls == 0);
    CHECK(watch.expired());  // the callback itself was destroyed
}

TEST_CASE("cancelInputCapture calls back once with a cancelled result") {
    Fixture f;
    f.ctx.cancelInputCapture();  // nothing to cancel
    f.capture({.timeoutSeconds = 1});
    f.ctx.cancelInputCapture();
    REQUIRE(f.results.size() == 1);
    CHECK(f.results[0].cancelled());
    f.ctx.cancelInputCapture();
    f.ctx.update(2);
    CHECK(f.results.size() == 1);
}

TEST_CASE("every GamepadButton round-trips through gamepadButtonName and parseGamepadButton") {
    for (int i = 0; i <= static_cast<int>(B::RightTrigger); ++i) {
        const auto b = static_cast<B>(i);
        const std::string_view name = wb::gamepadButtonName(b);
        CHECK(!name.empty());
        CHECK(wb::parseGamepadButton(name) == b);
        std::string lower(name);
        for (char& ch : lower) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        CHECK(wb::parseGamepadButton(lower) == b);
    }
    CHECK(wb::gamepadButtonName(B::DPadUp) == "DPadUp");
    CHECK(wb::gamepadButtonName(B::LeftShoulder) == "LeftShoulder");
    // The theme file's names parse too.
    CHECK(wb::parseGamepadButton("dpad-up") == B::DPadUp);
    CHECK(wb::parseGamepadButton("left-trigger") == B::LeftTrigger);
    CHECK(!wb::parseGamepadButton(""));
    CHECK(!wb::parseGamepadButton("Q"));
    CHECK(!wb::parseGamepadButton("DPadUpp"));
}

TEST_CASE("BindingButton captures on activation and emits captured without applying it") {
    Fixture f;
    auto& bb = f.w.root().add<wb::BindingButton>(B::A);
    f.ctx.update(0);
    CHECK(bb.binding() == B::A);
    CHECK(bb.typeName() == "BindingButton");
    std::vector<wb::CapturedInput> got;
    auto conn = bb.captured.connect([&](const wb::CapturedInput& r) { got.push_back(r); });
    bb.focus();
    f.pad(B::A, true);  // activates it
    CHECK(bb.capturing());
    CHECK(f.ctx.capturingInput());
    CHECK(bb.text() == "Press a button\u2026");
    f.pad(B::A, false);  // the activating press's up is not a capture
    CHECK(got.empty());
    f.pad(B::RightShoulder, true);
    REQUIRE(got.size() == 1);
    CHECK(std::get<B>(got[0].input) == B::RightShoulder);
    CHECK(!bb.capturing());
    CHECK(bb.binding() == B::A);  // the app applies it
    CHECK(bb.text().empty());
    bb.setBinding(B::RightShoulder);
    CHECK(bb.binding() == B::RightShoulder);
    // Enter activates it too; a cancel is emitted as well.
    f.pad(B::RightShoulder, false);
    f.key(wb::Key::Enter, true);
    f.key(wb::Key::Enter, false);
    CHECK(bb.capturing());
    f.pad(B::Back, true);
    REQUIRE(got.size() == 2);
    CHECK(got[1].cancelled());
}

TEST_CASE("a BindingButton click starts a capture") {
    Fixture f;
    auto& bb = f.w.root().add<wb::BindingButton>(std::nullopt);
    f.ctx.update(0);
    CHECK(!bb.binding());
    const wb::Rect r = bb.mapRectToWindow(bb.bounds());
    f.ctx.queueEvent(f.w.id(), wb::PointerEvent{wb::PointerAction::Down, wb::PointerType::Mouse, r.center()});
    f.ctx.queueEvent(f.w.id(), wb::PointerEvent{wb::PointerAction::Up, wb::PointerType::Mouse, r.center()});
    f.ctx.update(0);
    CHECK(bb.capturing());
}

TEST_CASE("BindingButton's glyph follows the family, a pad family when the family is not one") {
    Fixture f;
    auto& bb = f.w.root().add<wb::BindingButton>(B::X);
    f.ctx.update(0);
    REQUIRE(bb.prompt().button() == B::X);
    f.ctx.setInputFamily(wb::InputFamily::PlayStation);
    f.ctx.update(0);
    CHECK(bb.prompt().shownFamily() == wb::InputFamily::PlayStation);
    f.ctx.setInputFamily(wb::InputFamily::Nintendo);
    f.ctx.update(0);
    CHECK(bb.prompt().shownFamily() == wb::InputFamily::Nintendo);
    // Keyboard and touch show the active pad's family, else a generic pad.
    f.ctx.setInputFamily(wb::InputFamily::KeyboardMouse);
    f.ctx.update(0);
    CHECK(bb.prompt().shownFamily() == wb::InputFamily::Gamepad);
    f.pad(B::Y, true);  // pad 1 (Xbox) becomes active and the family Xbox
    f.ctx.setInputFamily(wb::InputFamily::Touch);
    f.ctx.update(0);
    CHECK(bb.prompt().shownFamily() == wb::InputFamily::Xbox);
    bb.setBinding(B::B);
    CHECK(bb.prompt().button() == B::B);
}

TEST_CASE("destroying a capturing BindingButton or its window drops the capture silently") {
    Fixture f;
    auto& bb = f.w.root().add<wb::BindingButton>(B::A);
    f.ctx.update(0);
    int emitted = 0;
    auto conn = bb.captured.connect([&](const wb::CapturedInput&) { ++emitted; });
    bb.focus();
    f.key(wb::Key::Enter, true);
    REQUIRE(bb.capturing());
    bb.remove(wb::Transition::Immediate);
    f.ctx.update(0);
    CHECK(!f.ctx.capturingInput());
    CHECK(emitted == 0);
    f.key(wb::Key::Enter, false);

    auto& other = f.ctx.createWindow({.size{100, 100}});
    auto& bb2 = other.root().add<wb::BindingButton>(B::A);
    f.ctx.update(0);
    bb2.focus();
    f.ctx.queueEvent(other.id(), wb::KeyEvent{wb::Key::Enter, true});
    f.ctx.update(0);
    REQUIRE(f.ctx.capturingInput());
    f.ctx.destroyWindow(other);
    CHECK(!f.ctx.capturingInput());
    f.probe.focus();
    f.pad(B::X, true);
    CHECK(f.probe.buttons.size() == 1);  // routed as usual
}

TEST_CASE("destroying the Context while a BindingButton captures is clean") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{100, 100}});
    auto& bb = w.root().add<wb::BindingButton>(B::A);
    ctx.update(0);
    bb.focus();
    ctx.queueEvent(w.id(), wb::KeyEvent{wb::Key::Enter, true});
    ctx.update(0);
    CHECK(ctx.capturingInput());
}

TEST_CASE("a capture with an owner ends silently when the owner is destroyed") {
    Fixture f;
    auto& owner = f.w.root().add<Probe>();
    f.ctx.update(0);
    int calls = 0;
    f.ctx.captureNextInput(owner, {}, [&](const wb::CapturedInput&) { ++calls; });
    CHECK(f.ctx.capturingInput());
    owner.remove(wb::Transition::Immediate);
    f.ctx.update(0);
    CHECK(!f.ctx.capturingInput());
    CHECK(calls == 0);
    f.pad(B::X, true);
    CHECK(f.probe.buttons.size() == 1);  // routed as usual
    // Its other endings call back as the owner-less form does.
    auto& owner2 = f.w.root().add<Probe>();
    f.ctx.captureNextInput(owner2, {}, [&](const wb::CapturedInput& r) { calls += r.cancelled() ? 10 : 1; });
    f.pad(B::Y, true);
    CHECK(calls == 1);
    f.ctx.captureNextInput(owner2, {}, [&](const wb::CapturedInput& r) { calls += r.cancelled() ? 10 : 1; });
    f.ctx.cancelInputCapture();
    CHECK(calls == 11);
}

TEST_CASE("a capture with an owner ends silently when the owner's window goes") {
    Fixture f;
    auto& other = f.ctx.createWindow({.size{100, 100}});
    auto& owner = other.root().add<Probe>();
    f.ctx.update(0);
    int calls = 0;
    f.ctx.captureNextInput(owner, {}, [&](const wb::CapturedInput&) { ++calls; });
    f.ctx.destroyWindow(other);
    CHECK(!f.ctx.capturingInput());
    CHECK(calls == 0);
}

TEST_CASE("an owner-less capture outlives a window") {
    Fixture f;
    auto& other = f.ctx.createWindow({.size{100, 100}});
    f.ctx.update(0);
    f.capture();
    f.ctx.destroyWindow(other);
    CHECK(f.ctx.capturingInput());
    f.pad(B::X, true);
    REQUIRE(f.results.size() == 1);
    CHECK(std::get<B>(f.results[0].input) == B::X);
}

TEST_CASE("CapturedInput::button gives a button or a trigger as the button to bind") {
    using Ax = wb::GamepadAxis;
    CHECK(wb::CapturedInput{B::Y, 1}.button() == B::Y);
    CHECK(wb::CapturedInput{B::RightTrigger, 1}.button() == B::RightTrigger);
    CHECK(wb::CapturedInput{Ax::LeftTrigger, 1}.button() == B::LeftTrigger);
    CHECK(wb::CapturedInput{Ax::RightTrigger, 1}.button() == B::RightTrigger);
    CHECK(!wb::CapturedInput{Ax::LeftX, 1}.button());
    CHECK(!wb::CapturedInput{wb::StickDirection{wb::GamepadStick::Left, wb::NavDirection::Up}, 1}.button());
    CHECK(!wb::CapturedInput{wb::Key::E, 0}.button());
    CHECK(!wb::CapturedInput{}.button());
    // From a real capture of a trigger.
    Fixture f;
    f.capture();
    f.axis(Ax::LeftTrigger, 1);
    REQUIRE(f.results.size() == 1);
    CHECK(f.results[0].button() == B::LeftTrigger);
}

TEST_CASE("a BindingButton passes its capture options and shows its capturing text") {
    Fixture f;
    auto& bb = f.w.root().add<wb::BindingButton>(B::A);
    CHECK(bb.capturingText() == "Press a button\u2026");
    CHECK(&bb.setCapturingText("Press a button (wait to cancel)") == &bb);
    bb.setCaptureOptions({.backCancels = false, .timeoutSeconds = 2});
    CHECK(!bb.captureOptions().backCancels);
    f.ctx.update(0);
    std::vector<wb::CapturedInput> got;
    auto conn = bb.captured.connect([&](const wb::CapturedInput& r) { got.push_back(r); });
    bb.focus();
    f.pad(B::A, true);
    f.pad(B::A, false);
    REQUIRE(bb.capturing());
    CHECK(bb.text() == "Press a button (wait to cancel)");
    bb.setCapturingText("Waiting");
    CHECK(bb.text() == "Waiting");
    // Back is taken, not a cancel.
    f.pad(B::Back, true);
    REQUIRE(got.size() == 1);
    CHECK(got[0].button() == B::Back);
    f.pad(B::Back, false);
    // The timeout cancels.
    f.key(wb::Key::Enter, true);
    f.key(wb::Key::Enter, false);
    REQUIRE(bb.capturing());
    f.ctx.update(1.0);
    CHECK(bb.capturing());
    f.ctx.update(1.5);
    REQUIRE(got.size() == 2);
    CHECK(got[1].cancelled());
    CHECK(!bb.capturing());
}

TEST_CASE("a taken press whose up goes to a destroyed window leaves no swallow behind") {
    Fixture f;
    wb::Window* second = &f.ctx.createWindow({.size{100, 100}});
    const wb::WindowId sid = second->id();
    f.ctx.update(0);
    // done closes the remapping window; a quick tap puts the down and the up in one update.
    f.ctx.captureNextInput({}, [&](const wb::CapturedInput&) { f.ctx.destroyWindow(*second); });
    f.ctx.queueEvent(sid, wb::GamepadEvent{B::X, true, 1});
    f.ctx.queueEvent(sid, wb::GamepadEvent{B::X, false, 1});
    f.ctx.update(0);
    f.pad(B::X, true);
    CHECK(f.probe.buttons.size() == 1);  // routed, not swallowed
    f.pad(B::X, false);
    // The same for a key that cancels.
    wb::Window* third = &f.ctx.createWindow({.size{100, 100}});
    const wb::WindowId tid = third->id();
    f.ctx.update(0);
    f.ctx.captureNextInput({}, [&](const wb::CapturedInput&) { f.ctx.destroyWindow(*third); });
    f.ctx.queueEvent(tid, wb::KeyEvent{wb::Key::Escape, true});
    f.ctx.queueEvent(tid, wb::KeyEvent{wb::Key::Escape, false});
    f.ctx.update(0);
    f.key(wb::Key::Escape, true);
    CHECK(f.probe.keys.size() == 1);
}

TEST_CASE("a taken key also swallows its text, and only its text") {
    wb::Context ctx;
    wb::Window& w = ctx.createWindow({.size{300, 300}});
    auto& field = w.root().add<wb::TextField>();
    ctx.update(0);
    field.focus();
    int done = 0;
    ctx.captureNextInput({.keys = true}, [&](const wb::CapturedInput&) { ++done; });
    ctx.queueEvent(w.id(), wb::KeyEvent{wb::Key::E, true});
    ctx.queueEvent(w.id(), wb::TextInputEvent{"e"});
    ctx.queueEvent(w.id(), wb::KeyEvent{wb::Key::E, false});
    ctx.update(0);
    CHECK(done == 1);
    CHECK(field.text().empty());
    // Later typing reaches the field.
    ctx.queueEvent(w.id(), wb::KeyEvent{wb::Key::F, true});
    ctx.queueEvent(w.id(), wb::TextInputEvent{"f"});
    ctx.queueEvent(w.id(), wb::KeyEvent{wb::Key::F, false});
    ctx.update(0);
    CHECK(field.text() == "f");
}

namespace {
// A column of eight buttons, the first focused, and pad 1.
struct Column8 {
    wb::Context ctx;
    wb::Window& w = ctx.createWindow({.size{300, 600}});
    std::vector<wb::Button*> bs;
    Column8() {
        auto& col = w.root().add<wb::Column>();
        for (int i = 0; i < 8; ++i) bs.push_back(&col.add<wb::Button>("b"));
        ctx.queueGamepadDevice({1, true, wb::GamepadType::Xbox, "Pad"});
        ctx.update(0);
        bs[0]->focus();
    }
    int at() const {
        for (int i = 0; i < 8; ++i)
            if (bs[static_cast<std::size_t>(i)] == w.focusedWidget()) return i;
        return -1;
    }
    void stick(float y) {
        ctx.queueEvent(w.id(), wb::GamepadAxisEvent{wb::GamepadAxis::LeftY, y, 1});
        ctx.update(0);
    }
};
}  // namespace

TEST_CASE("a stick held into a sticks capture stops navigating and is not taken until pushed again") {
    Column8 c;
    c.stick(0.8f);
    const int pushed = c.at();
    REQUIRE(pushed == 1);
    std::vector<wb::CapturedInput> got;
    c.ctx.captureNextInput({.sticks = true}, [&](const wb::CapturedInput& r) { got.push_back(r); });
    for (int i = 0; i < 10; ++i) c.ctx.update(0.2);  // held still: no repeats
    CHECK(c.at() == pushed);
    c.stick(0.85f);  // jitter of the same hold: not a capture
    for (int i = 0; i < 10; ++i) c.ctx.update(0.2);
    CHECK(got.empty());
    CHECK(c.at() == pushed);
    c.stick(0.1f);  // let go
    CHECK(c.at() == pushed);
    c.stick(0.9f);  // pushed again: taken
    REQUIRE(got.size() == 1);
    CHECK(std::get<wb::StickDirection>(got[0].input).dir == wb::NavDirection::Down);
    CHECK(c.at() == pushed);
}

TEST_CASE("a stick still held when its capture ends does not repeat until pushed again") {
    Column8 c;
    int results = 0;
    c.ctx.captureNextInput({.sticks = true}, [&](const wb::CapturedInput&) { ++results; });
    c.stick(0.9f);
    REQUIRE(results == 1);
    c.stick(0.95f);
    for (int i = 0; i < 10; ++i) c.ctx.update(0.2);
    CHECK(c.at() == 0);
    c.stick(0.1f);
    c.stick(0.9f);  // a new push navigates once
    CHECK(c.at() == 1);
}

TEST_CASE("a held trigger at a triggers capture's start is not taken on jitter and stops its button") {
    Column8 c;
    struct Rec : wb::Widget {
        int downs = 0, ups = 0;
        bool focusable() const override { return true; }
        bool handleEvent(const wb::Event& e) override {
            if (auto* g = std::get_if<wb::GamepadEvent>(&e); g && g->button == wb::GamepadButton::RightTrigger)
                ++(g->down ? downs : ups);
            return false;
        }
    };
    auto& rec = c.w.root().add<Rec>();
    c.ctx.update(0);
    rec.focus();
    c.ctx.queueEvent(c.w.id(), wb::GamepadAxisEvent{wb::GamepadAxis::RightTrigger, 0.9f, 1});
    c.ctx.update(0);
    REQUIRE(rec.downs == 1);
    int results = 0;
    c.ctx.captureNextInput({}, [&](const wb::CapturedInput&) { ++results; });
    c.ctx.update(0);
    CHECK(rec.ups == 1);  // the held trigger let go
    c.ctx.queueEvent(c.w.id(), wb::GamepadAxisEvent{wb::GamepadAxis::RightTrigger, 0.95f, 1});
    c.ctx.update(0);
    CHECK(results == 0);
    CHECK(rec.downs == 1);
}

TEST_CASE("a capture asked for ahead of an announced update has its whole timeout") {
    Fixture f;
    wb::detail::UpdateHook::announce(f.ctx, 10);
    f.capture({.timeoutSeconds = 2});
    f.ctx.update(10);
    wb::detail::UpdateHook::done(f.ctx);
    CHECK(f.results.empty());
    f.ctx.update(1.9);
    CHECK(f.results.empty());
    f.ctx.update(0.2);
    REQUIRE(f.results.size() == 1);
    CHECK(f.results[0].cancelled());
}

namespace {

using A = wb::PointerAction;
using MB = wb::MouseButton;
using WD = wb::WheelDirection;

constexpr wb::InputCaptureOptions kMouse{.mouse = true};
constexpr wb::InputCaptureOptions kWheel{.wheel = true};
constexpr wb::InputCaptureOptions kModifiers{.keys = true, .modifierKeys = true};
// What a button for keys and the mouse asks for.
constexpr wb::InputCaptureOptions kAll{
    .keys = true, .mouse = true, .wheel = true, .modifierKeys = true, .escapeCancels = true};

// Records what the pointer does to it.
struct Pad2 : wb::Widget {
    std::vector<wb::PointerEvent> got;
    int scrolls = 0;
    int cancels = 0;
    bool focusable() const override { return true; }
    bool handleEvent(const wb::Event& e) override {
        if (auto* p = std::get_if<wb::PointerEvent>(&e)) {
            got.push_back(*p);
            cancels += p->action == A::Cancel ? 1 : 0;
        }
        if (std::holds_alternative<wb::ScrollEvent>(e)) ++scrolls;
        return false;
    }
    int count(A a) const {
        int n = 0;
        for (const wb::PointerEvent& p : got) n += p.action == a ? 1 : 0;
        return n;
    }
};

// Two buttons and a recording widget, side by side, and a second window with a button.
struct MouseFixture {
    wb::Context ctx;
    wb::Window& w = ctx.createWindow({.size{300, 300}});
    wb::Window& w2 = ctx.createWindow({.size{300, 300}});
    wb::Canvas& canvas = w.root().add<wb::Canvas>();
    wb::Button& a = canvas.add<wb::Button>("a");
    wb::Button& b = canvas.add<wb::Button>("b");
    Pad2& pad = canvas.add<Pad2>();
    wb::Button& c = w2.root().add<wb::Canvas>().add<wb::Button>("c");
    int clicksA = 0, clicksB = 0, clicksC = 0, doubles = 0, seconds = 0;
    std::vector<wb::ScopedConnection> conns;
    std::vector<wb::CapturedInput> results;
    static constexpr wb::Vec2 inA{20, 20}, inB{120, 20}, inPad{20, 120};
    MouseFixture() {
        a.layout().offsets = {10, 10, 100, 50};
        b.layout().offsets = {110, 10, 200, 50};
        pad.layout().offsets = {10, 100, 200, 200};
        c.layout().offsets = {10, 10, 100, 50};
        a.onClick([this] { ++clicksA; });
        b.onClick([this] { ++clicksB; });
        c.onClick([this] { ++clicksC; });
        conns.emplace_back(a.doubleClicked.connect([this](const auto&) { ++doubles; }));
        conns.emplace_back(a.secondaryClicked.connect([this](const auto&) { ++seconds; }));
        ctx.update(0);
    }
    void capture(wb::InputCaptureOptions o = kMouse) {
        ctx.captureNextInput(o, [this](const wb::CapturedInput& r) { results.push_back(r); });
    }
    void mouse(A act, wb::Vec2 p, int button = 0, wb::Modifiers mods = {}, int clicks = 0) {
        mouseIn(w, act, p, button, mods, clicks);
    }
    void mouseIn(wb::Window& win, A act, wb::Vec2 p, int button = 0, wb::Modifiers mods = {}, int clicks = 0) {
        ctx.queueEvent(win.id(), wb::PointerEvent{act, wb::PointerType::Mouse, p, button, 0, clicks, mods});
        ctx.update(0);
    }
    void click(wb::Vec2 p, int button = 0, int clicks = 0) {
        mouse(A::Down, p, button, {}, clicks);
        mouse(A::Up, p, button);
    }
    void wheel(wb::Vec2 delta, wb::Vec2 p = inPad) {
        ctx.queueEvent(w.id(), wb::ScrollEvent{p, delta});
        ctx.update(0);
    }
    void key(wb::Key k, bool down, wb::Modifiers mods = {}, bool repeat = false, wb::Key position = wb::Key::Unknown) {
        ctx.queueEvent(w.id(), wb::KeyEvent{k, down, repeat, mods, position});
        ctx.update(0);
    }
};

}  // namespace

TEST_CASE("each mouse button is captured, and a button with no name routes on") {
    MouseFixture f;
    constexpr MB all[] = {MB::Primary, MB::Middle, MB::Secondary, MB::Back, MB::Forward};
    for (int i = 0; i < 5; ++i) {
        f.results.clear();
        f.capture();
        f.mouse(A::Down, f.inPad, i);
        REQUIRE(f.results.size() == 1);
        REQUIRE(std::holds_alternative<MB>(f.results[0].input));
        CHECK(std::get<MB>(f.results[0].input) == all[i]);
        CHECK(static_cast<int>(all[i]) == i);
        CHECK(f.results[0].gamepadId == 0);
        CHECK(!f.results[0].button());
        f.mouse(A::Up, f.inPad, i);
    }
    CHECK(f.pad.got.empty());
    f.results.clear();
    f.capture();
    f.click(f.inPad, 5);
    CHECK(f.results.empty());
    CHECK(f.ctx.capturingInput());
    CHECK(f.pad.count(A::Down) == 1);
    CHECK(f.pad.count(A::Up) == 1);
}

TEST_CASE("the mouse and the wheel are taken only when asked for") {
    MouseFixture f;
    f.capture({.keys = true});
    f.click(f.inA);
    f.wheel({0, 1});
    CHECK(f.results.empty());
    CHECK(f.clicksA == 1);
    CHECK(f.pad.scrolls == 1);
}

TEST_CASE("a taken press clicks nothing on release") {
    MouseFixture f;
    SUBCASE("where it was pressed") {
        f.capture();
        f.click(f.inA);
    }
    SUBCASE("with the pointer moved to another button") {
        f.capture();
        f.mouse(A::Down, f.inA);
        f.mouse(A::Move, f.inB);
        CHECK(f.b.state().has(wb::WidgetState::Hovered));  // moves still hover
        f.mouse(A::Up, f.inB);
        CHECK(f.b.state().has(wb::WidgetState::Hovered));
    }
    SUBCASE("in another window") {
        f.capture();
        f.mouse(A::Down, f.inA);
        f.mouseIn(f.w2, A::Move, {20, 20});
        f.mouseIn(f.w2, A::Up, {20, 20});
    }
    SUBCASE("the right button") {
        f.capture();
        f.click(f.inA, 2);
    }
    CHECK(f.results.size() == 1);
    CHECK(f.clicksA == 0);
    CHECK(f.clicksB == 0);
    CHECK(f.clicksC == 0);
    CHECK(f.seconds == 0);
    CHECK(!f.a.state().has(wb::WidgetState::Pressed));
    CHECK(!f.b.state().has(wb::WidgetState::Pressed));
    CHECK(f.w.focusedWidget() == nullptr);
    // The next click is an ordinary one.
    f.click(f.inB);
    CHECK(f.clicksB == 1);
}

TEST_CASE("a capture started by a click does not take that click") {
    MouseFixture f;
    f.a.onClick([&] { f.capture(kAll); });
    f.click(f.inA);
    CHECK(f.ctx.capturingInput());
    CHECK(f.results.empty());
    CHECK(!f.a.state().has(wb::WidgetState::Pressed));
    f.ctx.update(1);
    f.click(f.inA);
    REQUIRE(f.results.size() == 1);
    CHECK(std::get<MB>(f.results[0].input) == MB::Primary);
    CHECK(!f.ctx.capturingInput());  // the taken press did not click the button again
}

TEST_CASE("a press held when the capture starts is not taken, and its release routes") {
    MouseFixture f;
    f.mouse(A::Down, f.inA);
    f.capture();
    f.mouse(A::Move, {25, 25});
    f.mouse(A::Up, {25, 25});
    CHECK(f.results.empty());
    CHECK(f.clicksA == 1);
    CHECK(!f.a.state().has(wb::WidgetState::Pressed));
    // Another button pressed during it is taken, and the held one goes on.
    f.ctx.cancelInputCapture();
    f.results.clear();
    f.mouse(A::Down, f.inA);
    f.capture();
    f.mouse(A::Down, f.inA, 2);
    f.mouse(A::Up, f.inA, 2);
    REQUIRE(f.results.size() == 1);
    CHECK(std::get<MB>(f.results[0].input) == MB::Secondary);
    CHECK(f.seconds == 0);
    f.mouse(A::Up, f.inA);
    CHECK(f.clicksA == 2);
}

TEST_CASE("only a mouse is taken, never touch or a pen") {
    MouseFixture f;
    f.capture();
    for (const wb::PointerType t : {wb::PointerType::Touch, wb::PointerType::Pen}) {
        for (const A act : {A::Down, A::Up}) {
            f.ctx.queueEvent(f.w.id(), wb::PointerEvent{act, t, f.inA, 0, 7});
            f.ctx.update(1);
        }
    }
    CHECK(f.results.empty());
    CHECK(f.ctx.capturingInput());
    CHECK(f.clicksA == 2);
}

TEST_CASE("a taken press closes no popup, moves no focus and switches the input family") {
    MouseFixture f;
    auto& pop = f.w.overlay().add<wb::Popup>();
    pop.open(f.a);
    f.pad.focus();
    f.ctx.update(0);
    REQUIRE(pop.isOpen());
    f.ctx.setInputFamily(wb::InputFamily::Xbox);
    f.capture();
    f.click(f.inB);
    CHECK(f.results.size() == 1);
    CHECK(pop.isOpen());
    CHECK(f.w.focusedWidget() == &f.pad);
    CHECK(f.ctx.inputFamily() == wb::InputFamily::KeyboardMouse);
}

TEST_CASE("a taken press starts no drag") {
    MouseFixture f;
    int prepared = 0;
    f.pad.setDragSource([&](wb::DragData&, wb::DragOptions&) {
        ++prepared;
        return true;
    });
    f.capture();
    f.mouse(A::Down, f.inPad);
    f.mouse(A::Move, {80, 150});
    f.mouse(A::Move, {120, 180});
    CHECK(prepared == 0);
    CHECK(!f.ctx.dragActive());
    f.mouse(A::Up, {120, 180});
}

TEST_CASE("a drag whose release was lost ends when that button is taken") {
    MouseFixture f;
    f.pad.setDragSource([](wb::DragData&, wb::DragOptions&) { return true; });
    f.mouse(A::Down, f.inPad);
    f.mouse(A::Move, {80, 150});
    f.mouse(A::Move, {120, 180});
    REQUIRE(f.ctx.dragActive());
    f.capture();
    f.click({120, 180}, 1);  // another button: the drag goes on
    CHECK(f.results.size() == 1);
    CHECK(f.ctx.dragActive());
    f.capture();
    f.mouse(A::Down, {120, 180});
    CHECK(f.results.size() == 2);
    CHECK(!f.ctx.dragActive());
    f.mouse(A::Up, {120, 180});
    f.click(f.inA);
    CHECK(f.clicksA == 1);
}

TEST_CASE("a taken press does not count towards a later double click") {
    MouseFixture f;
    SUBCASE("counted here") {
        f.capture();
        f.click(f.inA);
        REQUIRE(f.results.size() == 1);
        f.click(f.inA);
        CHECK(f.clicksA == 1);
        CHECK(f.doubles == 0);
        f.click(f.inA);
        CHECK(f.doubles == 1);
    }
    SUBCASE("counted by the platform") {
        f.capture();
        f.click(f.inA, 0, 1);
        REQUIRE(f.results.size() == 1);
        f.capture();  // nor towards the next capture's press
        f.click(f.inA, 0, 2);
        REQUIRE(f.results.size() == 2);
        f.click(f.inA, 0, 3);
        CHECK(f.doubles == 0);
        f.click(f.inA, 0, 4);
        CHECK(f.doubles == 1);
        // A new count of the platform's is its own again.
        f.ctx.update(5);
        f.click(f.inA, 0, 1);
        CHECK(f.doubles == 1);
        f.click(f.inA, 0, 2);
        CHECK(f.doubles == 2);
    }
}

TEST_CASE("a lost release of a taken press does not eat the next press's") {
    MouseFixture f;
    f.capture();
    f.mouse(A::Down, f.inA);
    f.click(f.inA);  // the up never came
    CHECK(f.clicksA == 1);
    f.capture();
    f.mouse(A::Down, f.inA);
    f.mouse(A::Cancel, f.inA);  // the platform gave the mouse up
    f.mouse(A::Up, f.inPad);
    CHECK(f.pad.count(A::Up) == 1);
    // A key too.
    Fixture k;
    k.capture({.keys = true});
    k.key(wb::Key::E, true);
    k.ctx.queueEvent(k.w.id(), wb::KeyEvent{wb::Key::E, true, true});  // its repeat
    k.ctx.update(0);
    CHECK(k.probe.keys.empty());
    k.key(wb::Key::E, true);
    k.key(wb::Key::E, false);
    CHECK(k.probe.keys.size() == 2);
}

TEST_CASE("taking a button whose last release was lost ends the press a widget still holds") {
    MouseFixture f;
    f.mouse(A::Down, f.inPad);
    REQUIRE(f.pad.state().has(wb::WidgetState::Pressed));
    f.ctx.update(1);  // no double click
    f.capture();
    f.mouse(A::Down, f.inPad);
    CHECK(f.results.size() == 1);
    CHECK(!f.pad.state().has(wb::WidgetState::Pressed));
    CHECK(f.pad.cancels == 1);
    f.mouse(A::Up, f.inPad);
    CHECK(f.pad.count(A::Up) == 0);
    // A handler of that Cancel may end the capture: then the press is an ordinary one.
    struct Ender : Pad2 {
        bool handleEvent(const wb::Event& e) override {
            if (auto* p = std::get_if<wb::PointerEvent>(&e); p && p->action == A::Cancel)
                context()->cancelInputCapture();
            return Pad2::handleEvent(e);
        }
    };
    auto& ender = f.canvas.add<Ender>();
    ender.layout().offsets = {10, 210, 200, 290};
    f.ctx.update(0);
    f.mouse(A::Down, {20, 220});
    f.ctx.update(1);
    f.capture();
    f.mouse(A::Down, {20, 220});
    REQUIRE(f.results.size() == 2);
    CHECK(f.results[1].cancelled());
    CHECK(ender.count(A::Down) == 2);
    f.mouse(A::Up, {20, 220});
    CHECK(!ender.state().has(wb::WidgetState::Pressed));
}

TEST_CASE("a taken press whose window or owner goes leaves nothing swallowed") {
    MouseFixture f;
    const wb::WindowId id2 = f.w2.id();
    f.ctx.captureNextInput(f.c, kMouse, [&](const wb::CapturedInput& r) {
        f.results.push_back(r);
        f.ctx.destroyWindow(f.w2);
    });
    f.ctx.queueEvent(id2, wb::PointerEvent{A::Down, wb::PointerType::Mouse, {20, 20}});
    f.ctx.queueEvent(id2, wb::PointerEvent{A::Up, wb::PointerType::Mouse, {20, 20}});
    f.ctx.update(0);
    CHECK(f.results.size() == 1);
    f.mouse(A::Up, f.inPad);  // no press of its own, and not swallowed
    CHECK(f.pad.count(A::Up) == 1);
    f.click(f.inA);
    CHECK(f.clicksA == 1);
    // The owner goes while a modifier is held: its release stays swallowed, the next press is free.
    Fixture k;
    auto& owner = k.w.root().add<Probe>();
    k.ctx.update(0);
    k.ctx.captureNextInput(owner, kModifiers, [&](const wb::CapturedInput& r) { k.results.push_back(r); });
    k.key(wb::Key::LeftShift, true);
    owner.remove(wb::Transition::Immediate);
    k.ctx.update(0);
    k.key(wb::Key::LeftShift, false);
    CHECK(k.results.empty());
    CHECK(k.probe.keys.empty());
    k.key(wb::Key::LeftShift, true);
    k.key(wb::Key::LeftShift, false);
    CHECK(k.probe.keys.size() == 2);
}

TEST_CASE("a pad that disconnects does not free a taken mouse press") {
    MouseFixture f;
    f.ctx.queueGamepadDevice({0, true, wb::GamepadType::Xbox, "Pad"});
    f.capture();
    f.mouse(A::Down, f.inPad);
    f.ctx.queueGamepadDevice({0, false, wb::GamepadType::Xbox, "Pad"});
    f.mouse(A::Up, f.inPad);
    CHECK(f.pad.got.empty());
}

TEST_CASE("behind a system dialog nothing is taken, and a taken press's release stays swallowed") {
    MouseFixture f;
    f.capture();
    f.mouse(A::Down, f.inPad);
    auto owner = std::make_shared<int>(0);
    wb::detail::InputBlockHook::block(f.w, owner);
    f.mouse(A::Up, f.inPad);
    f.capture(kAll);
    f.click(f.inPad);
    f.wheel({0, 1});
    f.key(wb::Key::LeftCtrl, true);
    f.key(wb::Key::LeftCtrl, false);
    CHECK(f.results.size() == 1);
    wb::detail::InputBlockHook::release(f.w, owner.get());
    CHECK(f.pad.got.empty());
    f.mouse(A::Down, f.inPad, 1);
    CHECK(f.results.size() == 2);
}

TEST_CASE("the wheel is taken once by its larger axis, and the rest of the turn is swallowed") {
    MouseFixture f;
    const std::pair<wb::Vec2, WD> turns[] = {
        {{0, 1}, WD::Up}, {{0, -2}, WD::Down}, {{-1, 0.5f}, WD::Left}, {{1, -0.5f}, WD::Right}};
    int n = 0;
    for (const auto& [delta, want] : turns) {
        f.results.clear();
        f.capture(kWheel);
        f.wheel({0, 0});  // no turn at all
        CHECK(f.results.empty());
        const int before = f.pad.scrolls;
        f.wheel(delta);
        REQUIRE(f.results.size() == 1);
        REQUIRE(std::holds_alternative<WD>(f.results[0].input));
        CHECK(std::get<WD>(f.results[0].input) == want);
        // A capture started at once does not take the same turn.
        f.capture(kWheel);
        f.wheel(delta);
        f.ctx.update(0.2);
        f.wheel(delta);
        CHECK(f.results.size() == 1);
        f.ctx.cancelInputCapture();
        CHECK(f.pad.scrolls == before);
        f.ctx.update(0.1);
        f.wheel(delta);
        CHECK(f.pad.scrolls == before + 1);
        ++n;
    }
    CHECK(n == 4);
}

TEST_CASE("Escape cancels with keys on") {
    Fixture f;
    f.capture({.keys = true, .escapeCancels = true});
    f.key(wb::Key::Escape, true);
    f.key(wb::Key::Escape, false);
    REQUIRE(f.results.size() == 1);
    CHECK(f.results[0].cancelled());
    CHECK(f.probe.keys.empty());
    // Off, it is a key like any other.
    f.capture({.keys = true});
    f.key(wb::Key::Escape, true);
    f.key(wb::Key::Escape, false);
    REQUIRE(f.results.size() == 2);
    CHECK(std::get<wb::Key>(f.results[1].input) == wb::Key::Escape);
}

TEST_CASE("Ctrl then S gives S with ctrl") {
    MouseFixture f;
    Probe& probe = f.w.root().add<Probe>();
    f.ctx.update(0);
    probe.focus();
    f.capture(kModifiers);
    f.key(wb::Key::LeftCtrl, true, {.ctrl = true});
    CHECK(f.results.empty());
    f.key(wb::Key::LeftCtrl, true, {.ctrl = true}, true);
    f.key(wb::Key::S, true, {.ctrl = true}, false, wb::Key::O);
    REQUIRE(f.results.size() == 1);
    CHECK(std::get<wb::Key>(f.results[0].input) == wb::Key::S);
    CHECK(f.results[0].mods.ctrl);
    CHECK(!f.results[0].mods.shift);
    CHECK(f.results[0].mods.primary == !f.ctx.appleModifiers());
    CHECK(f.results[0].position == wb::Key::O);
    f.key(wb::Key::LeftCtrl, false);
    f.key(wb::Key::S, false);
    CHECK(f.results.size() == 1);
    CHECK(probe.keys.empty());  // neither key reached a widget
    f.key(wb::Key::LeftCtrl, true, {.ctrl = true});
    CHECK(probe.keys.size() == 1);
}

TEST_CASE("Ctrl alone gives LeftCtrl on release") {
    Fixture f;
    f.capture(kModifiers);
    f.ctx.queueEvent(f.w.id(), wb::KeyEvent{wb::Key::LeftCtrl, true, false, {.ctrl = true}, wb::Key::LeftCtrl});
    f.ctx.update(0);
    CHECK(f.results.empty());
    CHECK(f.ctx.capturingInput());
    // Some platforms still report it held on its release.
    f.ctx.queueEvent(f.w.id(), wb::KeyEvent{wb::Key::LeftCtrl, false, false, {.ctrl = true}, wb::Key::LeftCtrl});
    f.ctx.update(0);
    REQUIRE(f.results.size() == 1);
    CHECK(std::get<wb::Key>(f.results[0].input) == wb::Key::LeftCtrl);
    CHECK(f.results[0].position == wb::Key::LeftCtrl);
    CHECK(!f.results[0].mods.ctrl);
    CHECK(!f.results[0].mods.primary);
    CHECK(f.probe.keys.empty());
}

TEST_CASE("a modifier pressed while another is held is taken with it") {
    MouseFixture f;
    f.capture(kModifiers);
    f.key(wb::Key::LeftCtrl, true, {.ctrl = true});
    f.key(wb::Key::LeftShift, true, {.shift = true, .ctrl = true});
    SUBCASE("the later one released first") {
        f.key(wb::Key::LeftShift, false, {.ctrl = true});
        REQUIRE(f.results.size() == 1);
        CHECK(std::get<wb::Key>(f.results[0].input) == wb::Key::LeftShift);
        CHECK(f.results[0].mods.ctrl);
        CHECK(!f.results[0].mods.shift);
    }
    SUBCASE("the earlier one released first is not taken") {
        f.key(wb::Key::LeftCtrl, false, {.shift = true});
        CHECK(f.results.empty());
        f.key(wb::Key::LeftShift, false);
        REQUIRE(f.results.size() == 1);
        CHECK(std::get<wb::Key>(f.results[0].input) == wb::Key::LeftShift);
        CHECK(!f.results[0].mods.ctrl);
    }
}

TEST_CASE("a modifier is not taken when a press of another kind came in between") {
    MouseFixture f;
    f.capture(kModifiers);
    SUBCASE("a click") {
        f.key(wb::Key::LeftCtrl, true, {.ctrl = true});
        f.click(f.inA);
        CHECK(f.clicksA == 1);
    }
    SUBCASE("the wheel") {
        f.key(wb::Key::LeftCtrl, true, {.ctrl = true});
        f.wheel({0, 1});
        CHECK(f.pad.scrolls == 1);
    }
    f.key(wb::Key::LeftCtrl, false);
    CHECK(f.results.empty());
    CHECK(f.ctx.capturingInput());
    f.key(wb::Key::LeftCtrl, true, {.ctrl = true});  // alone this time
    f.key(wb::Key::LeftCtrl, false);
    CHECK(f.results.size() == 1);
}

TEST_CASE("without combinations a modifier is taken on its press, and mods stays empty") {
    MouseFixture f;
    f.capture({.keys = true, .modifierKeys = true, .combinations = false});
    f.key(wb::Key::RightShift, true, {.shift = true});
    REQUIRE(f.results.size() == 1);
    CHECK(std::get<wb::Key>(f.results[0].input) == wb::Key::RightShift);
    CHECK(!f.results[0].mods.shift);
    f.key(wb::Key::RightShift, false);
    f.capture({.keys = true, .mouse = true, .wheel = true, .combinations = false});
    f.key(wb::Key::S, true, {.ctrl = true});
    REQUIRE(f.results.size() == 2);
    CHECK(!f.results[1].mods.ctrl);
    CHECK(!f.results[1].mods.primary);
    f.key(wb::Key::S, false);
    f.capture({.mouse = true, .combinations = false});
    f.mouse(A::Down, f.inA, 0, {.alt = true});
    REQUIRE(f.results.size() == 3);
    CHECK(!f.results[2].mods.alt);
}

TEST_CASE("Caps Lock and Num Lock are taken on their press and are never in mods") {
    for (const bool combinations : {false, true}) {
        Fixture f;
        for (const wb::Key k : {wb::Key::CapsLock, wb::Key::NumLock}) {
            f.results.clear();
            f.capture({.keys = true, .modifierKeys = true, .combinations = combinations});
            f.key(k, true);
            REQUIRE(f.results.size() == 1);
            CHECK(std::get<wb::Key>(f.results[0].input) == k);
            const wb::Modifiers& m = f.results[0].mods;
            CHECK(!(m.shift || m.ctrl || m.alt || m.super || m.primary));
            f.key(k, false);
        }
        CHECK(f.probe.keys.empty());
    }
}

TEST_CASE("a modifier held before the capture began") {
    MouseFixture f;
    Probe& probe = f.w.root().add<Probe>();
    f.ctx.update(0);
    probe.focus();
    f.key(wb::Key::LeftShift, true, {.shift = true});
    f.capture(kAll);
    SUBCASE("its release routes and is not taken") {
        f.key(wb::Key::LeftShift, true, {.shift = true}, true);
        f.key(wb::Key::LeftShift, false);
        CHECK(f.results.empty());
        CHECK(f.ctx.capturingInput());
        CHECK(probe.keys.size() == 3);
    }
    SUBCASE("it is in the mods of a key") {
        f.key(wb::Key::W, true, {.shift = true});
        REQUIRE(f.results.size() == 1);
        CHECK(f.results[0].mods.shift);
        f.key(wb::Key::LeftShift, false);
        CHECK(probe.keys.size() == 2);
    }
    SUBCASE("it is in the mods of the wheel") {
        f.wheel({0, -1});
        REQUIRE(f.results.size() == 1);
        CHECK(f.results[0].mods.shift);
    }
    SUBCASE("released, the wheel has none") {
        f.key(wb::Key::LeftShift, false, {.shift = true});
        f.wheel({0, -1});
        REQUIRE(f.results.size() == 1);
        CHECK(!f.results[0].mods.shift);
    }
}

TEST_CASE("a mouse button and the wheel are taken with the modifiers held") {
    MouseFixture f;
    f.capture(kAll);
    f.key(wb::Key::LeftAlt, true, {.alt = true});
    f.mouse(A::Down, f.inA, 1, {.alt = true});
    REQUIRE(f.results.size() == 1);
    CHECK(std::get<MB>(f.results[0].input) == MB::Middle);
    CHECK(f.results[0].mods.alt);
    f.mouse(A::Up, f.inA, 1, {.alt = true});
    f.key(wb::Key::LeftAlt, false);
    CHECK(f.results.size() == 1);
    f.capture(kAll);
    f.key(wb::Key::LeftCtrl, true);  // a host that leaves the flag out
    f.wheel({0, 1});
    REQUIRE(f.results.size() == 2);
    CHECK(f.results[1].mods.ctrl);
    CHECK(f.results[1].mods.primary == !f.ctx.appleModifiers());
    CHECK(!f.results[1].mods.alt);
    f.key(wb::Key::LeftCtrl, false);
    CHECK(f.results.size() == 2);
}

TEST_CASE("a capture that ends while a modifier is held swallows its release, and no text") {
    wb::Context ctx;
    wb::Window& w = ctx.createWindow({.size{300, 300}});
    auto& field = w.root().add<wb::TextField>();
    ctx.update(0);
    field.focus();
    std::vector<wb::CapturedInput> got;
    wb::InputCaptureOptions o = kModifiers;
    o.timeoutSeconds = 1;
    const auto done = [&](const wb::CapturedInput& r) { got.push_back(r); };
    ctx.captureNextInput(o, done);
    ctx.queueEvent(w.id(), wb::KeyEvent{wb::Key::LeftShift, true});
    ctx.update(0);
    ctx.update(2);
    REQUIRE(got.size() == 1);
    CHECK(got[0].cancelled());
    // A new capture does not take the release either.
    ctx.captureNextInput(kModifiers, done);
    ctx.queueEvent(w.id(), wb::KeyEvent{wb::Key::LeftShift, true, true});
    ctx.queueEvent(w.id(), wb::TextInputEvent{"x"});  // an input method's: not the modifier's
    ctx.queueEvent(w.id(), wb::KeyEvent{wb::Key::LeftShift, false});
    ctx.update(0);
    CHECK(got.size() == 1);
    CHECK(ctx.capturingInput());
    CHECK(field.text() == "x");
}

TEST_CASE("a double click whose first click started the capture is not taken") {
    for (const bool counted : {false, true}) {  // by the window, and by the platform
        MouseFixture f;
        const auto n = [&](int clicks) { return counted ? clicks : 0; };
        int starts = 0;
        f.a.onClick([&] {
            ++starts;
            f.capture(kAll);
        });
        f.click(f.inA, 0, n(1));
        REQUIRE(f.ctx.capturingInput());
        f.click(f.inA, 0, n(2));
        f.click(f.inA, 0, n(3));  // and a third
        CHECK(f.results.empty());
        CHECK(f.ctx.capturingInput());
        CHECK(starts == 1);  // the button saw neither
        CHECK(f.doubles == 0);
        CHECK(!f.a.state().has(wb::WidgetState::Pressed));
        // A press elsewhere, or a slower one, is taken.
        SUBCASE("elsewhere") { f.click(f.inB, 0, n(1)); }
        SUBCASE("slower") {
            f.ctx.update(0.6);
            f.click(f.inA, 0, n(1));
        }
        SUBCASE("another button") { f.click(f.inA, 2, n(1)); }
        CHECK(f.results.size() == 1);
        CHECK(f.clicksB == 0);
        CHECK(starts == 1);
    }
}

TEST_CASE("the second press's place is compared in layout units") {
    MouseFixture f;
    f.ctx.setUserScale(4);
    f.ctx.update(0);
    f.click({80, 80});
    f.capture();
    f.click({88, 80});  // 2 layout units away
    CHECK(f.results.empty());
    CHECK(f.ctx.capturingInput());
}

TEST_CASE("a modifier released because the window lost the focus is not taken") {
    MouseFixture f;
    Probe& probe = f.w.root().add<Probe>();
    f.ctx.update(0);
    probe.focus();
    const auto queue = [&](wb::Key k, bool down) { f.ctx.queueEvent(f.w.id(), wb::KeyEvent{k, down}); };
    f.capture(kModifiers);
    SUBCASE("pressed earlier") {
        queue(wb::Key::LeftAlt, true);
        f.ctx.update(0);
        queue(wb::Key::LeftAlt, false);
        f.ctx.keyboardFocusLost();
    }
    SUBCASE("all in one update") {
        queue(wb::Key::LeftAlt, true);
        queue(wb::Key::LeftAlt, false);
        f.ctx.keyboardFocusLost();
    }
    SUBCASE("with other keys let go") {
        queue(wb::Key::LeftShift, true);
        queue(wb::Key::LeftAlt, true);
        queue(wb::Key::LeftShift, false);
        queue(wb::Key::LeftAlt, false);
        f.ctx.keyboardFocusLost();
    }
    SUBCASE("a platform that sends the release late, or never") {
        queue(wb::Key::LeftAlt, true);
        f.ctx.keyboardFocusLost();
        queue(wb::Key::LeftAlt, false);
    }
    f.ctx.update(0);
    CHECK(f.results.empty());
    CHECK(f.ctx.capturingInput());
    CHECK(probe.keys.empty());
    // Back in the window, the same key alone is taken.
    f.key(wb::Key::LeftAlt, true);
    f.key(wb::Key::LeftAlt, false);
    REQUIRE(f.results.size() == 1);
    CHECK(std::get<wb::Key>(f.results[0].input) == wb::Key::LeftAlt);
}

TEST_CASE("losing the focus changes nothing but a waiting modifier") {
    MouseFixture f;
    Probe& probe = f.w.root().add<Probe>();
    f.ctx.update(0);
    probe.focus();
    // A release by the user that something else followed is still a binding.
    f.capture(kModifiers);
    f.ctx.queueEvent(f.w.id(), wb::KeyEvent{wb::Key::LeftAlt, true});
    f.ctx.queueEvent(f.w.id(), wb::KeyEvent{wb::Key::LeftAlt, false});
    f.ctx.queueEvent(f.w.id(), wb::PointerEvent{A::Move, wb::PointerType::Mouse, f.inB});
    f.ctx.keyboardFocusLost();
    f.ctx.update(0);
    CHECK(f.results.size() == 1);
    // Without a capture the releases route, and the focus stays.
    f.key(wb::Key::W, true);
    f.ctx.queueEvent(f.w.id(), wb::KeyEvent{wb::Key::W, false});
    f.ctx.keyboardFocusLost();
    f.ctx.update(0);
    REQUIRE(probe.keys.size() == 2);
    CHECK(!probe.keys[1].down);
    CHECK(f.w.focusedWidget() == &probe);
}

TEST_CASE("a key without a Key is taken by its place") {
    constexpr wb::Key none = wb::Key::Unknown;
    wb::Context ctx;
    wb::Window& w = ctx.createWindow({.size{300, 300}});
    auto& field = w.root().add<wb::TextField>();
    ctx.update(0);
    field.focus();
    std::vector<wb::CapturedInput> got;
    const auto capture = [&] {
        ctx.captureNextInput(kModifiers, [&](const wb::CapturedInput& r) { got.push_back(r); });
    };
    const auto key = [&](wb::Key place, bool down, bool repeat = false, wb::Modifiers mods = {}) {
        ctx.queueEvent(w.id(), wb::KeyEvent{none, down, repeat, mods, place});
    };
    const auto text = [&](const char* t) { ctx.queueEvent(w.id(), wb::TextInputEvent{t}); };
    capture();
    key(none, true);  // a media key: no name and no place
    key(none, false);
    key(wb::Key::LeftCtrl, true);  // a place that does nothing alone
    key(wb::Key::LeftCtrl, false);
    ctx.update(0);
    CHECK(got.empty());
    CHECK(ctx.capturingInput());

    key(wb::Key::Num2, true, false, {.shift = true});
    text("\u00e9");
    ctx.update(0);
    REQUIRE(got.size() == 1);
    REQUIRE(std::holds_alternative<wb::Key>(got[0].input));
    CHECK(!got[0].cancelled());
    CHECK(std::get<wb::Key>(got[0].input) == none);
    CHECK(got[0].position == wb::Key::Num2);
    CHECK(got[0].mods.shift);
    CHECK(field.text().empty());
    // Another such key while it is held is its own: pressed, typed and released as usual.
    key(wb::Key::Num7, true);
    text("\u00e8");
    key(wb::Key::Num7, false);
    key(wb::Key::Num2, true, true);  // the taken one still repeats
    text("\u00e9");
    key(wb::Key::Num2, false);
    ctx.update(0);
    CHECK(field.text() == "\u00e8");
    // And the taken one types again once it was released.
    key(wb::Key::Num2, true);
    text("\u00e9");
    key(wb::Key::Num2, false);
    ctx.update(0);
    CHECK(field.text() == "\u00e8\u00e9");
}

TEST_CASE("the releases of two keys without a Key are told apart") {
    MouseFixture f;
    Probe& probe = f.w.root().add<Probe>();
    f.ctx.update(0);
    probe.focus();
    constexpr wb::Key none = wb::Key::Unknown;
    f.key(none, true, {}, false, wb::Key::Num7);
    f.capture({.keys = true});
    f.key(none, true, {}, false, wb::Key::Num2);
    REQUIRE(f.results.size() == 1);
    f.key(none, false, {}, false, wb::Key::Num7);
    REQUIRE(probe.keys.size() == 2);
    CHECK(probe.keys[1].position == wb::Key::Num7);
    f.key(none, false, {}, false, wb::Key::Num2);
    CHECK(probe.keys.size() == 2);
}

TEST_CASE("a modifier held when the focus returns is held, not pressed") {
    for (const bool combinations : {true, false}) {
        CAPTURE(combinations);
        MouseFixture f;
        Probe& probe = f.w.root().add<Probe>();
        f.ctx.update(0);
        probe.focus();
        wb::InputCaptureOptions o = kAll;
        o.combinations = combinations;
        const auto queue = [&](wb::Key k, bool down, wb::Modifiers mods = {}) {
            f.ctx.queueEvent(f.w.id(), wb::KeyEvent{k, down, false, mods});
        };
        f.capture(o);
        f.ctx.keyboardFocusLost();
        f.ctx.update(0);
        f.ctx.keyboardFocusGained();
        queue(wb::Key::LeftShift, false);  // a release the platform made up too
        queue(wb::Key::LeftAlt, true, {.alt = true});
        queue(wb::Key::LeftSuper, true, {.alt = true, .super = true});
        SUBCASE("let go in a later update") {
            f.ctx.update(0);
            CHECK(f.results.empty());
            CHECK(probe.keys.size() == 3);  // they route
            f.key(wb::Key::LeftAlt, true, {.alt = true, .super = true}, true);
            f.key(wb::Key::LeftAlt, false, {.super = true});
            f.key(wb::Key::LeftSuper, false);
            CHECK(probe.keys.size() == 6);
        }
        SUBCASE("let go in the same update") {
            queue(wb::Key::LeftAlt, false, {.super = true});
            queue(wb::Key::LeftSuper, false);
            f.ctx.update(0);
            CHECK(probe.keys.size() == 5);
        }
        SUBCASE("in the mods of what is taken") {
            f.ctx.update(0);
            f.wheel({0, 1});
            REQUIRE(f.results.size() == 1);
            CHECK(f.results[0].mods.alt == combinations);
            CHECK(f.results[0].mods.super == combinations);
            f.results.clear();
            f.ctx.update(1);
            f.capture(o);  // started with them still held
            f.key(wb::Key::LeftAlt, false, {.super = true});
            f.key(wb::Key::LeftSuper, false);
        }
        CHECK(f.results.empty());
        REQUIRE(f.ctx.capturingInput());
        // The next press of the same key is a new one.
        f.key(wb::Key::LeftAlt, true, {.alt = true});
        f.key(wb::Key::LeftAlt, false);
        REQUIRE(f.results.size() == 1);
        CHECK(std::get<wb::Key>(f.results[0].input) == wb::Key::LeftAlt);
    }
}

TEST_CASE("after the focus returns, a real press of a modifier is taken") {
    for (const bool combinations : {true, false}) {
        CAPTURE(combinations);
        MouseFixture f;
        wb::InputCaptureOptions o = kModifiers;
        o.combinations = combinations;
        const auto queue = [&](wb::Key k, bool down) { f.ctx.queueEvent(f.w.id(), wb::KeyEvent{k, down}); };
        wb::Key want = wb::Key::LeftCtrl;
        f.ctx.keyboardFocusGained();
        SUBCASE("in a later update") {
            f.capture(o);
            f.ctx.update(0);
        }
        SUBCASE("in the same update, after another press") {
            f.a.onClick([&] { f.capture(o); });
            f.ctx.queueEvent(f.w.id(), wb::PointerEvent{A::Down, wb::PointerType::Mouse, f.inA});
            f.ctx.queueEvent(f.w.id(), wb::PointerEvent{A::Up, wb::PointerType::Mouse, f.inA});
        }
        SUBCASE("in the same update, the second press of a held one") {
            f.capture(o);
            queue(wb::Key::LeftCtrl, true);
            queue(wb::Key::LeftCtrl, false);
        }
        SUBCASE("in the same update, another one after a held one was let go") {
            f.capture(o);
            queue(wb::Key::LeftAlt, true);
            queue(wb::Key::LeftAlt, false);
            want = wb::Key::RightShift;
        }
        SUBCASE("a held one whose release was lost") {
            f.capture(o);
            queue(wb::Key::LeftCtrl, true);
            f.ctx.update(0);
        }
        queue(want, true);
        queue(want, false);
        f.ctx.update(0);
        REQUIRE(f.results.size() == 1);
        CHECK(std::get<wb::Key>(f.results[0].input) == want);
    }
}

TEST_CASE("a capture started while the focus returns with a modifier held does not take it") {
    MouseFixture f;
    f.ctx.keyboardFocusGained();
    f.ctx.queueEvent(f.w.id(), wb::KeyEvent{wb::Key::LeftCtrl, true});
    f.a.onClick([&] { f.capture(kModifiers); });
    f.ctx.queueEvent(f.w.id(), wb::PointerEvent{A::Down, wb::PointerType::Mouse, f.inA});
    f.ctx.queueEvent(f.w.id(), wb::PointerEvent{A::Up, wb::PointerType::Mouse, f.inA});
    f.ctx.queueEvent(f.w.id(), wb::KeyEvent{wb::Key::LeftCtrl, false});
    f.ctx.update(0);
    CHECK(f.ctx.capturingInput());
    CHECK(f.results.empty());
}

TEST_CASE("the wheel has a modifier while either side of it is down") {
    MouseFixture f;
    f.key(wb::Key::RightShift, true, {.shift = true});
    f.key(wb::Key::LeftShift, true, {.shift = true});
    f.key(wb::Key::LeftShift, false, {.shift = true});
    f.capture(kWheel);
    f.wheel({0, 1});
    REQUIRE(f.results.size() == 1);
    CHECK(f.results[0].mods.shift);
    f.ctx.update(1);
    f.key(wb::Key::RightShift, false, {.shift = true});
    f.capture(kWheel);
    f.wheel({0, 1});
    REQUIRE(f.results.size() == 2);
    CHECK(!f.results[1].mods.shift);
    // A side whose release was lost does not hold the flag once the platform says otherwise.
    f.ctx.update(1);
    f.key(wb::Key::RightShift, true, {.shift = true});
    f.mouse(A::Move, f.inB);
    f.key(wb::Key::LeftShift, true, {.shift = true});
    f.key(wb::Key::LeftShift, false);
    f.capture(kWheel);
    f.wheel({0, 1});
    REQUIRE(f.results.size() == 3);
    CHECK(!f.results[2].mods.shift);
}

TEST_CASE("a modifier is not taken when the host kept a press in between") {
    MouseFixture f;
    f.capture(kModifiers);
    const auto hold = [&](const wb::Event& kept) {
        f.key(wb::Key::LeftCtrl, true, {.ctrl = true});
        f.ctx.queueKeptInput(f.w.id(), kept);
        f.ctx.update(0);
        f.key(wb::Key::LeftCtrl, false);
    };
    hold(wb::PointerEvent{A::Down, wb::PointerType::Mouse, f.inA});
    hold(wb::KeyEvent{wb::Key::W, true});
    hold(wb::ScrollEvent{f.inA, {0, 1}});
    CHECK(f.results.empty());
    CHECK(f.ctx.capturingInput());
    hold(wb::PointerEvent{A::Move, wb::PointerType::Mouse, f.inB});  // motion is no use of it
    CHECK(f.results.size() == 1);
}
