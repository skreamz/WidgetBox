// Input capture for remapping (Context::captureNextInput), the button names, and BindingButton.
#include <doctest/doctest.h>

#include <cctype>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/binding_button.hpp"
#include "widgetbox/button_prompt.hpp"
#include "widgetbox/command.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/dialog.hpp"
#include "widgetbox/input_capture.hpp"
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
