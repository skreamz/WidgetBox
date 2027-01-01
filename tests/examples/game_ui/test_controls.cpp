// The player's keys and mouse buttons: changed on the settings' Controls page with
// KeyBindingButtons, and tested by the HUD with InputBinding::matches.
#include <algorithm>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "core/screens/pause_menu.hpp"
#include "core/screens/settings_screen.hpp"
#include "game_fixture.hpp"
#include "glyph_bounds.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/button_prompt.hpp"

using namespace game;
using namespace game::test;
using wb::GamepadButton;
using wb::InputBinding;
using wb::Key;
using wb::MouseButton;

namespace {

constexpr wb::Vec2 kView{480, 200};  // a point of the HUD over nothing but the camera's surface

InputBinding place(Key k) { return {.input = k, .physical = true}; }
InputBinding mouse(MouseButton b) { return {.input = b}; }

struct ControlsFixture : GameFixture {
    SettingsScreen& openControls() {
        ui.openSettings();
        driver.wait(kTransitions);
        REQUIRE(ui.top() == ScreenId::Settings);
        SettingsScreen& s = *ui.settingsScreen();
        s.tabs().setCurrent(2);
        driver.wait(kTransitions);
        return s;
    }
    wb::KeyBindingButton& startCapture(SettingsScreen& s, Action a) {
        wb::KeyBindingButton& b = s.keyButton(a);
        b.focus();  // scrolls its row into view
        driver.wait(0.4);
        driver.pad(GamepadButton::A);
        REQUIRE(b.capturing());
        return b;
    }
    // How far north (-z) a key held for `seconds` took the player.
    float walked(double seconds, Key k) {
        const float z = world.camera().position.z;
        key(k, true);
        driver.wait(seconds);
        key(k, false);
        driver.wait(0.05);
        return z - world.camera().position.z;
    }
    const wb::ButtonPrompt& prompt(const std::string& label) {
        for (const auto& c : hud().prompts().children())
            if (auto* p = dynamic_cast<const wb::ButtonPrompt*>(c.get()); p && p->label() == label) return *p;
        FAIL("no prompt called ", label);
        throw 0;
    }
};

wb::AccessInfo described(const wb::Widget& w) {
    wb::AccessInfo info;
    w.describeAccessibilityInto(info);
    return info;
}

void inside(const wb::Rect& page, const wb::Widget& w) {
    const wb::Rect r = w.mapRectToWindow(w.bounds());
    CHECK(r.x >= page.x);
    CHECK(r.x + r.w <= page.x + page.w);
}

struct Spoken : wb::AccessibilityBridge {
    std::vector<std::string> said;
    void accessibilityEvents(wb::AccessTree&, std::span<const wb::AccessEvent> events) override {
        for (const wb::AccessEvent& e : events)
            if (e.kind == wb::AccessEvent::Kind::Announcement) said.emplace_back(e.text);
    }
};

}  // namespace

TEST_CASE("the controls page shows every action's key and tells it after its name") {
    ControlsFixture f;
    SettingsScreen& s = f.openControls();
    CHECK(s.keyButton(Action::Fire).binding() == std::optional{mouse(MouseButton::Primary)});
    CHECK(s.keyButton(Action::Forward).binding() == std::optional{place(Key::W)});
    for (std::size_t i = 0; i < kActionCount; ++i) {
        const auto a = static_cast<Action>(i);
        INFO(actionName(a));
        wb::KeyBindingButton& b = s.keyButton(a);
        REQUIRE(f.ui.controls().binding(a));
        CHECK(b.binding() == f.ui.controls().binding(a));
        CHECK(described(b).name == std::string(actionName(a)) + " key");
        CHECK(described(b).description ==
              f.ui.controls().binding(a)->text(f.ctx.appleModifiers(), f.ctx.strings(), f.ctx.platform()));
        // No two actions start with one key.
        for (std::size_t j = i + 1; j < kActionCount; ++j)
            CHECK_FALSE(f.ui.controls().binding(a) == f.ui.controls().binding(static_cast<Action>(j)));
        if (i >= kActions.size()) continue;
        wb::BindingButton& pad = *s.bindingButtons()[i];
        CHECK(described(pad).name == actionName(a));
        CHECK(described(pad).description == pad.prompt().accessibleName());
    }
    // While it waits, that is what it says, and how to get out of it.
    wb::KeyBindingButton& b = f.startCapture(s, Action::Jump);
    CHECK(b.text() == "Press a key (wait to cancel)");
    CHECK(described(b).name == "Jump key");
    CHECK(described(b).description == b.text());
}

TEST_CASE("sprint on the left Shift and fire on the right mouse button work in the hud") {
    ControlsFixture f;
    SettingsScreen& s = f.openControls();
    f.startCapture(s, Action::Sprint);
    f.key(Key::LeftShift);
    f.driver.wait(kTransitions);
    CHECK(s.keyButton(Action::Sprint).binding() == std::optional{place(Key::LeftShift)});
    f.startCapture(s, Action::Fire);
    f.driver.click(s.keyButton(Action::Fire), {.button = 2});
    f.driver.wait(kTransitions);
    CHECK(s.keyButton(Action::Fire).binding() == std::optional{mouse(MouseButton::Secondary)});
    CHECK(f.ui.top() == ScreenId::Settings);

    // The right button was Look's: that has none now, and the page says both.
    CHECK_FALSE(f.ui.controls().binding(Action::Look));
    CHECK_FALSE(s.keyButton(Action::Look).binding());
    CHECK(s.keyButton(Action::Look).text() == "Not set");
    CHECK(described(s.keyButton(Action::Look)).description == "Not set");
    CHECK(s.controlsNote().text().find("Look around has no key now.") != std::string::npos);

    f.driver.pad(GamepadButton::B);
    f.driver.wait(kTransitions);
    f.toHud();
    const float walk = f.walked(0.5, Key::W);
    CHECK(walk > 0);
    f.key(Key::LeftCtrl, true);  // the old key
    CHECK(f.walked(0.5, Key::W) == doctest::Approx(walk).epsilon(0.01));
    f.key(Key::LeftCtrl, false);
    f.key(Key::LeftShift, true);
    CHECK(f.walked(0.5, Key::W) == doctest::Approx(walk * GameWorld::kSprintFactor).epsilon(0.05));
    f.key(Key::LeftShift, false);
    CHECK(f.walked(0.5, Key::W) == doctest::Approx(walk).epsilon(0.01));

    const int ammo = f.world.ammo();
    const float yaw = f.world.camera().yaw;
    f.driver.press(kView);
    f.driver.wait(0.5);
    f.driver.release();
    CHECK(f.world.ammo() == ammo);  // the left button fires no more
    f.driver.press(kView, {.button = 2});
    f.driver.moveTo(wb::Vec2{kView.x + 60, kView.y});
    f.driver.wait(0.5);
    f.driver.release();
    f.driver.wait(0.1);
    const int left = f.world.ammo();
    CHECK(left < ammo);
    CHECK(f.world.camera().yaw == yaw);  // and the right one does not look around
    f.driver.wait(0.5);
    CHECK(f.world.ammo() == left);  // released
}

TEST_CASE("a bind is said aloud, and who lost the key with it") {
    Spoken bridge;
    ControlsFixture f;
    f.ctx.setAccessibilityBridge(&bridge);
    f.ctx.setScreenReaderActive(true);
    SettingsScreen& s = f.openControls();
    const auto saidNote = [&] {
        return std::count(bridge.said.begin(), bridge.said.end(), s.controlsNote().text());
    };
    f.startCapture(s, Action::Jump);
    bridge.said.clear();
    f.key(Key::J);
    f.driver.wait(0.2);
    CHECK(s.controlsNote().text() == "Jump: J.");
    CHECK(saidNote() == 1);
    // The key that Forward has.
    f.startCapture(s, Action::Jump);
    bridge.said.clear();
    f.key(Key::W);
    f.driver.wait(0.2);
    CHECK(s.controlsNote().text() == "Jump: W. Move forward has no key now.");
    CHECK(saidNote() == 1);
    CHECK_FALSE(f.ui.controls().binding(Action::Forward));
    // Its own key again: nobody loses anything.
    f.startCapture(s, Action::Jump);
    f.key(Key::W);
    f.driver.wait(0.2);
    CHECK(s.controlsNote().text() == "Jump: W.");
    CHECK(f.ui.controls().binding(Action::Jump) == std::optional{place(Key::W)});
    // An action without one gets one.
    f.startCapture(s, Action::Forward);
    f.key(Key::Up);
    f.driver.wait(0.2);
    CHECK(s.keyButton(Action::Forward).binding() == std::optional{place(Key::Up)});
    CHECK(s.keyButton(Action::Forward).text().empty());
    f.ctx.setAccessibilityBridge(nullptr);
}

TEST_CASE("a cancelled capture changes nothing, and an unbound button still says so") {
    ControlsFixture f;
    f.ui.controls().bind(Action::Fire, mouse(MouseButton::Secondary));  // takes it from Look
    SettingsScreen& s = f.openControls();
    for (const Action a : {Action::Look, Action::Jump}) {
        const std::optional<InputBinding> before = f.ui.controls().binding(a);
        const std::string text = s.keyButton(a).text();
        CHECK(text == (before ? "" : "Not set"));
        for (int how = 0; how < 3; ++how) {
            INFO(actionName(a), " cancelled by ", how);
            wb::KeyBindingButton& b = f.startCapture(s, a);
            if (how == 0) f.key(Key::Escape);
            if (how == 1) f.driver.pad(GamepadButton::Back);
            if (how == 2) f.driver.wait(3.5);
            f.driver.wait(0.2);
            CHECK_FALSE(b.capturing());
            CHECK(f.ui.controls().binding(a) == before);
            CHECK(b.binding() == before);
            CHECK(b.text() == text);
            CHECK(f.ui.top() == ScreenId::Settings);
        }
    }
}

TEST_CASE("the wheel binds what happens at once, and one turn does it once") {
    ControlsFixture f;
    SettingsScreen& s = f.openControls();
    f.startCapture(s, Action::Jump);
    f.driver.wheel(s.keyButton(Action::Jump), {0, 1});
    f.driver.wait(0.2);
    REQUIRE(f.ui.controls().binding(Action::Jump) == std::optional{InputBinding{.input = wb::WheelDirection::Up}});
    // Nothing tells when a wheel is let go, so it can't hold Sprint.
    f.startCapture(s, Action::Sprint);
    f.driver.wheel(s.keyButton(Action::Sprint), {0, -1});
    CHECK(f.ui.controls().binding(Action::Sprint) == std::optional{place(Key::LeftCtrl)});
    f.key(Key::Escape);
    f.driver.wait(0.2);
    f.driver.pad(GamepadButton::B);
    f.driver.wait(kTransitions);

    f.toHud();
    const float ground = f.world.camera().position.y;
    f.driver.wheel(kView, {0, -1});
    f.driver.wait(0.1);
    CHECK(f.world.camera().position.y == ground);
    f.driver.wheel(kView, {0, 1});
    f.driver.wait(0.1);
    CHECK(f.world.camera().position.y > ground);
    f.driver.wait(2);
    CHECK(f.world.camera().position.y == doctest::Approx(ground));  // down again, and no second jump
}

TEST_CASE("a turn of the wheel fires, also just before the weapon is ready again") {
    ControlsFixture f;
    f.ui.controls().bind(Action::Fire, InputBinding{.input = wb::WheelDirection::Down});
    f.toHud();
    const int ammo = f.world.ammo();
    f.driver.wheel(kView, {0, -1});
    f.driver.wait(0.08);
    CHECK(f.world.ammo() == ammo - 1);
    f.driver.wheel(kView, {0, -1});
    f.driver.wait(0.5);
    CHECK(f.world.ammo() == ammo - 2);
}

TEST_CASE("the actions that happen at once follow their keys, and so do the prompts") {
    ControlsFixture f;
    f.toHud();
    f.driver.key(Key::Q);  // the prompts show the keyboard
    CHECK(f.prompt("Chat").binding() == std::optional{place(Key::T)});
    f.ui.controls().bind(Action::Chat, place(Key::Tab));  // a key that moves the focus in the menus
    f.ui.controls().bind(Action::Inventory, place(Key::Enter));
    f.ui.controls().bind(Action::Pause, mouse(MouseButton::Middle));
    CHECK(f.prompt("Chat").binding() == std::optional{place(Key::Tab)});
    CHECK(f.prompt("Chat").button() == std::optional{GamepadButton::Y});

    f.key(Key::T);
    f.driver.wait(0.2);
    CHECK_FALSE(f.hud().chat().isOpen());
    f.key(Key::Tab);
    f.driver.wait(kTransitions);
    REQUIRE(f.hud().chat().isOpen());
    f.driver.key(Key::Escape);
    f.driver.wait(kTransitions);
    REQUIRE_FALSE(f.hud().chat().isOpen());
    REQUIRE(f.ui.top() == ScreenId::Hud);

    f.key(Key::Enter);
    f.driver.wait(kTransitions);
    REQUIRE(f.ui.top() == ScreenId::Inventory);
    f.driver.key(Key::Escape);
    f.driver.wait(kTransitions);
    REQUIRE(f.ui.top() == ScreenId::Hud);

    f.driver.click(kView, {.button = 1});
    f.driver.wait(kTransitions);
    REQUIRE(f.ui.top() == ScreenId::Pause);
    // In the menu the keys are the menu's again: Tab moves the focus, Enter presses.
    f.ui.pause()->resume().focus();
    f.key(Key::Tab);
    CHECK_FALSE(f.ui.pause()->resume().hasFocus());
    f.ui.pause()->resume().focus();
    f.key(Key::Enter);
    f.driver.wait(kTransitions);
    REQUIRE(f.ui.top() == ScreenId::Hud);
    // Escape pauses whatever Pause is bound to.
    f.key(Key::Escape);
    f.driver.wait(kTransitions);
    CHECK(f.ui.top() == ScreenId::Pause);
    f.driver.pad(GamepadButton::B);
    f.driver.wait(kTransitions);
    REQUIRE(f.ui.top() == ScreenId::Hud);
    // Also while the player sprints.
    f.key(Key::LeftCtrl, true);
    f.driver.send(wb::KeyEvent{.key = Key::Escape, .down = true, .mods = {.ctrl = true}, .position = Key::Escape});
    f.driver.wait(kTransitions);
    CHECK(f.ui.top() == ScreenId::Pause);
}

TEST_CASE("an action that loses its key while it is held is let go") {
    ControlsFixture f;
    f.toHud();
    f.key(Key::W, true);
    f.driver.wait(0.2);
    f.ui.controls().bind(Action::Inventory, place(Key::W));
    f.driver.wait(0.05);
    const float z = f.world.camera().position.z;
    f.driver.wait(0.3);
    CHECK(f.world.camera().position.z == z);
}

TEST_CASE("the walking keys work on a host that tells no key's place") {
    ControlsFixture f;
    f.toHud();
    const float z = f.world.camera().position.z;
    f.driver.send(wb::KeyEvent{.key = Key::W, .down = true});
    f.driver.wait(0.3);
    f.driver.send(wb::KeyEvent{.key = Key::W, .down = false});
    f.driver.wait(0.05);
    const float walked = f.world.camera().position.z;
    CHECK(walked < z);
    f.driver.wait(0.3);
    CHECK(f.world.camera().position.z == walked);
}

TEST_CASE("a held key is let go when the hud loses the input") {
    ControlsFixture f;
    f.toHud();
    f.key(Key::LeftCtrl, true);
    f.key(Key::W, true);
    f.driver.wait(0.2);
    f.key(Key::Escape);
    f.driver.wait(kTransitions);
    REQUIRE(f.ui.top() == ScreenId::Pause);
    f.key(Key::W, false);  // let go in the menu
    f.key(Key::LeftCtrl, false);
    f.driver.pad(GamepadButton::B);
    f.driver.wait(kTransitions);
    REQUIRE(f.ui.top() == ScreenId::Hud);
    const float z = f.world.camera().position.z;
    f.driver.wait(0.3);
    CHECK(f.world.camera().position.z == z);
}

TEST_CASE("the walking keys are bound by place, so another layout's names don't matter") {
    ControlsFixture f;
    f.toHud();
    const float z = f.world.camera().position.z;
    // A French keyboard: the key where a US one has W types Z.
    f.driver.send(wb::KeyEvent{.key = Key::Z, .down = true, .position = Key::W});
    f.driver.wait(0.3);
    f.driver.send(wb::KeyEvent{.key = Key::Z, .down = false, .position = Key::W});
    f.driver.wait(0.05);
    CHECK(f.world.camera().position.z < z);
}

TEST_CASE("the controls page works with a pad alone") {
    ControlsFixture f;
    SettingsScreen& s = f.openControls();
    s.invertY().focus();
    f.driver.wait(0.4);
    // Down goes through every row, and each focused button is in view.
    for (std::size_t i = 0; i < kActionCount; ++i) {
        INFO(actionName(static_cast<Action>(i)));
        f.driver.pad(GamepadButton::DPadDown);
        f.driver.wait(0.4);
        wb::KeyBindingButton& b = s.keyButton(static_cast<Action>(i));
        CHECK(b.hasFocus());
        const wb::Rect r = b.mapRectToWindow(b.bounds());
        CHECK(f.win.widgetAt(r.center()) == &b);
    }
    s.keyButton(Action::Fire).focus();
    f.driver.pad(GamepadButton::DPadRight);
    CHECK(s.bindingButtons()[0]->hasFocus());
}

TEST_CASE("the controls page fits a phone at text scale 1, 1.3 and 2") {
    ControlsFixture f;
    f.win.resize({411, 842});
    f.driver.wait(0.5);
    f.ui.controls().bind(Action::Fire, mouse(MouseButton::Secondary));
    f.ctx.setTextScaleSettings({.followSystem = true});
    SettingsScreen& s = f.openControls();
    for (const float scale : {1.f, 1.3f, 2.f}) {
        INFO("text scale ", scale);
        f.ctx.setSystemTextScale(scale);
        f.driver.wait(0.5);
        std::size_t quads = 0;
        CHECK(wb::test::treeGlyphEscapes(f.ctx, f.win, s.tabs(), &quads) == 0);
        CHECK(quads > 0);
        // The line above the rows has the height its lines need.
        const wb::Rect note = s.controlsNote().bounds();
        CHECK(note.h >= s.controlsNote().measure({note.w, 1000}).h - 0.01f);
        for (std::size_t i = 0; i < kActionCount; ++i) {
            wb::KeyBindingButton& b = s.keyButton(static_cast<Action>(i));
            INFO(actionName(static_cast<Action>(i)));
            b.focus();
            f.driver.wait(0.3);
            std::vector<wb::BindingButton*> pads;
            if (i < kActions.size()) pads.push_back(s.bindingButtons()[i]);
            const auto fits = [&] {
                CHECK(wb::test::treeGlyphEscapes(f.ctx, f.win, s.tabs(), &quads) == 0);
                const wb::Rect page = s.tabs().mapRectToWindow(s.tabs().bounds());
                for (wb::Widget* w : pads) inside(page, *w);
                inside(page, b);
            };
            fits();
            f.driver.pad(GamepadButton::A);  // a capture's text is longer
            REQUIRE(b.capturing());
            f.driver.wait(0.3);
            fits();
            f.driver.pad(GamepadButton::Back);
            f.driver.wait(0.2);
            for (wb::BindingButton* p : pads) {
                p->focus();
                f.driver.pad(GamepadButton::A);
                REQUIRE(p->capturing());
                f.driver.wait(0.3);
                fits();
                f.key(Key::Escape);
                f.driver.wait(0.2);
            }
        }
    }
}
