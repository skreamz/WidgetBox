// The settings screen's Controls page: BindingButtons rebind the GameUi commands' pad buttons.
#include <cstddef>
#include <optional>

#include <doctest/doctest.h>

#include "game_fixture.hpp"
#include "widgetbox/button_prompt.hpp"

using namespace game;
using namespace game::test;
using wb::GamepadAxis;
using wb::GamepadButton;

namespace {

constexpr std::size_t kControlsPage = 2;

// Opens the settings from the main menu on the Controls page.
SettingsScreen& openControls(GameFixture& f) {
    f.ui.openSettings();
    f.driver.wait(kTransitions);
    REQUIRE(f.ui.top() == ScreenId::Settings);
    SettingsScreen& s = *f.ui.settingsScreen();
    s.tabs().setCurrent(kControlsPage);
    f.driver.wait(kTransitions);
    REQUIRE(s.bindingButtons().size() == kActions.size());
    return s;
}

wb::BindingButton& bindingOf(SettingsScreen& s, Action a) { return *s.bindingButtons()[static_cast<std::size_t>(a)]; }

std::optional<GamepadButton> buttonOf(GameFixture& f, Action a) { return f.ui.command(a).gamepadButton(); }

}  // namespace

TEST_CASE("a binding button rebinds its command's pad button") {
    GameFixture f;
    SettingsScreen& s = openControls(f);
    wb::BindingButton& fire = bindingOf(s, Action::Fire);
    CHECK(fire.binding() == std::optional{GamepadButton::RightTrigger});

    // A click starts the capture; the next button is taken (LB does not switch the tab).
    f.driver.click(fire);
    REQUIRE(fire.capturing());
    f.driver.pad(GamepadButton::LeftShoulder);
    f.driver.wait(kTransitions);
    CHECK_FALSE(fire.capturing());
    CHECK(buttonOf(f, Action::Fire) == std::optional{GamepadButton::LeftShoulder});
    CHECK(fire.binding() == std::optional{GamepadButton::LeftShoulder});
    CHECK(s.tabs().current() == std::optional{kControlsPage});

    // A trigger pulled past half way binds as the trigger button.
    f.driver.click(fire);
    REQUIRE(fire.capturing());
    f.driver.padAxis(GamepadAxis::LeftTrigger, 1);
    f.driver.padAxis(GamepadAxis::LeftTrigger, 0);
    f.driver.wait(0.1);
    CHECK(buttonOf(f, Action::Fire) == std::optional{GamepadButton::LeftTrigger});

    // Back can be bound: the inventory, which had it, takes the left trigger.
    f.driver.click(fire);
    REQUIRE(fire.capturing());
    CHECK(fire.text() == "Press a button (wait to cancel)");
    f.driver.pad(GamepadButton::Back);
    f.driver.wait(kTransitions);
    CHECK_FALSE(fire.capturing());
    CHECK(buttonOf(f, Action::Fire) == std::optional{GamepadButton::Back});
    CHECK(buttonOf(f, Action::Inventory) == std::optional{GamepadButton::LeftTrigger});
    CHECK(f.ui.top() == ScreenId::Settings);
    f.driver.click(fire);
    f.driver.padAxis(GamepadAxis::LeftTrigger, 1);
    f.driver.padAxis(GamepadAxis::LeftTrigger, 0);
    f.driver.wait(0.1);
    CHECK(buttonOf(f, Action::Fire) == std::optional{GamepadButton::LeftTrigger});
    CHECK(buttonOf(f, Action::Inventory) == std::optional{GamepadButton::Back});

    // Waiting cancels and changes nothing.
    f.driver.click(fire);
    REQUIRE(fire.capturing());
    f.driver.wait(3.5);
    CHECK_FALSE(fire.capturing());
    CHECK(buttonOf(f, Action::Fire) == std::optional{GamepadButton::LeftTrigger});

    // A reopened screen shows the command's button.
    f.driver.pad(GamepadButton::B);
    f.driver.wait(kTransitions);
    REQUIRE(f.ui.top() == ScreenId::MainMenu);
    SettingsScreen& again = openControls(f);
    CHECK(bindingOf(again, Action::Fire).binding() == std::optional{GamepadButton::LeftTrigger});
    f.driver.pad(GamepadButton::B);
    f.driver.wait(kTransitions);

    // In the game the left trigger fires and the right one no longer does.
    f.toHud();
    const int ammo = f.world.ammo();
    f.driver.padAxis(GamepadAxis::RightTrigger, 1);
    f.driver.wait(0.5);
    f.driver.padAxis(GamepadAxis::RightTrigger, 0);
    f.driver.wait(0.2);
    CHECK(f.world.ammo() == ammo);
    f.driver.padAxis(GamepadAxis::LeftTrigger, 1);
    f.driver.wait(0.5);
    f.driver.padAxis(GamepadAxis::LeftTrigger, 0);
    f.driver.wait(0.2);
    CHECK(f.world.ammo() == ammo - 1);
}

TEST_CASE("binding a button another action has swaps the two") {
    GameFixture f;
    SettingsScreen& s = openControls(f);
    wb::BindingButton& chat = bindingOf(s, Action::Chat);
    wb::BindingButton& pause = bindingOf(s, Action::Pause);
    REQUIRE(chat.binding() == std::optional{GamepadButton::Y});
    REQUIRE(pause.binding() == std::optional{GamepadButton::Start});

    f.driver.click(chat);
    REQUIRE(chat.capturing());
    f.driver.pad(GamepadButton::Start);
    f.driver.wait(kTransitions);
    CHECK(buttonOf(f, Action::Chat) == std::optional{GamepadButton::Start});
    CHECK(buttonOf(f, Action::Pause) == std::optional{GamepadButton::Y});
    CHECK(chat.binding() == std::optional{GamepadButton::Start});
    CHECK(pause.binding() == std::optional{GamepadButton::Y});
    // The capture swallowed Start: the screen is still open.
    CHECK(f.ui.top() == ScreenId::Settings);

    // Binding the button it already has changes nothing.
    s.rebind(f.ui.command(Action::Chat), GamepadButton::Start);
    CHECK(buttonOf(f, Action::Pause) == std::optional{GamepadButton::Y});

    // The HUD's prompts follow, and the buttons do the swapped actions.
    f.driver.pad(GamepadButton::B);
    f.driver.wait(kTransitions);
    f.toHud();
    bool chatPrompt = false;
    for (const auto& c : f.hud().prompts().children())
        if (auto* p = dynamic_cast<const wb::ButtonPrompt*>(c.get()); p && p->label() == "Chat")
            chatPrompt = p->button() == std::optional{GamepadButton::Start};
    CHECK(chatPrompt);
    f.driver.pad(GamepadButton::Start);
    f.driver.wait(kTransitions);
    CHECK(f.hud().chat().isOpen());
    f.hud().chat().close();
    f.driver.wait(0.2);
    f.driver.pad(GamepadButton::Y);
    f.driver.wait(kTransitions);
    CHECK(f.ui.top() == ScreenId::Pause);
}

TEST_CASE("each setting is named by the label beside it") {
    GameFixture f;
    SettingsScreen& s = openControls(f);
    const auto named = [&](wb::Widget& control, wb::AccessRole role, const std::string& name) {
        INFO(name);
        auto* label = dynamic_cast<wb::Label*>(control.labeledBy());
        REQUIRE(label);
        CHECK(label->tag() == "setting-label");
        CHECK(label->parent()->isAncestorOf(control));
        CHECK(label->text() == name);
        CHECK(f.driver.find(name, role).widget() == &control);
    };
    for (std::size_t i = 0; i < kActions.size(); ++i)
        named(*s.bindingButtons()[i], wb::AccessRole::Button, f.ui.command(static_cast<Action>(i)).plainLabel());
    named(s.invertY(), wb::AccessRole::Switch, "Invert Y");
    s.tabs().setCurrent(0);
    f.driver.wait(kTransitions);
    named(s.preset(), wb::AccessRole::ComboBox, "Scale preset");
    named(s.uiScale(), wb::AccessRole::Slider, "UI scale");
    named(s.fullscreen(), wb::AccessRole::Switch, "Fullscreen");
    s.tabs().setCurrent(1);
    f.driver.wait(kTransitions);
    named(s.master(), wb::AccessRole::Slider, "Master volume");
}
