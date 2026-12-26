#pragma once
// The shared fixture of the game UI's behaviour tests: a Context with one 960 x 600 window, a
// GameWorld and the GameUi over it with the game's theme, a connected Xbox pad, and a
// wb::TestDriver that plays it, whose frames are the game's own. GameFixture(PhoneTextScale) starts
// the Context as a phone platform would, before the GameUi exists: following the system text size
// (textScaleDefaults() on Android and iOS) at the given scale.
#include <string>

#include <doctest/doctest.h>

#include "core/game_ui.hpp"
#include "core/screens/chat_panel.hpp"
#include "core/screens/hud_screen.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/test_driver.hpp"
#include "widgetbox/theme_file.hpp"

namespace game::test {

inline const std::string kThemePath = WB_EXAMPLES_DIR "/game_ui/assets/game_ui.wbtheme";

struct PhoneTextScale {
    float scale = 1;
};

struct GameFixture {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{960, 600}});
    bool phoneText = false;  // set before the GameUi, by GameFixture(PhoneTextScale)
    GameWorld world;
    std::string themeText = wb::readFileBytes(kThemePath).value_or("");
    GameUi ui{ctx, win, world, GameUiOptions{.themeText = themeText}};
    // Input that changes the screen is followed by a wait(0.5): the screens' transitions end in it.
    wb::TestDriver driver{win};

    GameFixture() { start(); }
    explicit GameFixture(PhoneTextScale p) : phoneText(followSystemText(ctx, p.scale)) { start(); }

    static bool followSystemText(wb::Context& c, float scale) {
        c.setTextScaleSettings({.followSystem = true});
        c.setSystemTextScale(scale);
        return true;
    }
    void start() {
        // A frame of the game: its own step, then the UI's update.
        driver.setFrame([this](double dt) {
            ui.update(static_cast<float>(dt));
            ctx.update(dt);
        });
        driver.connectPad(wb::GamepadType::Xbox);
        ctx.setInputFamily(wb::InputFamily::Xbox);
        driver.wait(0.5);
    }

    // Plays the loading screen out.
    void load() {
        driver.waitUntil([this] { return ui.top() == ScreenId::Hud; }, 2, "the HUD after the loading screen");
        driver.wait(0.5);
    }
    void toHud() {
        ui.play();
        driver.wait(0.1);
        load();
        REQUIRE(ui.top() == ScreenId::Hud);
        REQUIRE(ui.hud());
    }
    HudScreen& hud() { return *ui.hud(); }
};

}  // namespace game::test
