#pragma once
// The shared fixture of the game UI's behaviour tests: a Context with one 960 x 600 window, a
// GameWorld and the GameUi over it with the game's theme, a connected Xbox pad, and helpers that
// inject input through the same queues the platform uses.
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>

#include <doctest/doctest.h>

#include "core/game_ui.hpp"
#include "core/screens/chat_panel.hpp"
#include "core/screens/hud_screen.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/theme_file.hpp"

namespace game::test {

inline const std::string kThemePath = WB_EXAMPLES_DIR "/game_ui/assets/game_ui.wbtheme";

struct GameFixture {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{960, 600}});
    GameWorld world;
    std::string themeText = wb::readFileBytes(kThemePath).value_or("");
    GameUi ui{ctx, win, world, GameUiOptions{.themeText = themeText}};

    GameFixture() {
        ctx.queueGamepadDevice({.gamepadId = 0, .connected = true, .type = wb::GamepadType::Xbox, .name = "Test pad"});
        ctx.setInputFamily(wb::InputFamily::Xbox);
        run(0.5);
    }

    void step(double dt) {
        ui.update(static_cast<float>(dt));
        ctx.update(dt);
    }
    // Frames at 60 Hz for `seconds`.
    void run(double seconds) {
        const int frames = static_cast<int>(std::lround(seconds * 60));
        for (int i = 0; i < frames; ++i) step(1.0 / 60);
    }
    void send(const wb::Event& e) {
        ctx.queueEvent(win.id(), e);
        step(0);
    }
    void pad(wb::GamepadButton b, bool down) { send(wb::GamepadEvent{b, down, 0}); }
    void press(wb::GamepadButton b) {
        pad(b, true);
        pad(b, false);
        run(0.5);
    }
    void keyDown(wb::Key k) { send(wb::KeyEvent{k, true}); }
    void keyUp(wb::Key k) { send(wb::KeyEvent{k, false}); }
    void key(wb::Key k) {
        keyDown(k);
        keyUp(k);
        run(0.5);
    }
    void axis(wb::GamepadAxis a, float v, int id = 0) { send(wb::GamepadAxisEvent{a, v, id}); }
    void mouse(wb::PointerAction a, wb::Vec2 p, wb::PointerType t = wb::PointerType::Mouse, std::uint64_t id = 0) {
        send(wb::PointerEvent{a, t, p, 0, id});
    }
    void typeText(const char* text) { send(wb::TextInputEvent{text}); }

    void load() {
        for (int i = 0; i < 120 && ui.top() != ScreenId::Hud; ++i) step(1.0 / 60);
        run(0.5);
    }
    void toHud() {
        ui.play();
        run(0.1);
        load();
        REQUIRE(ui.top() == ScreenId::Hud);
        REQUIRE(ui.hud());
    }
    HudScreen& hud() { return *ui.hud(); }
};

}  // namespace game::test
