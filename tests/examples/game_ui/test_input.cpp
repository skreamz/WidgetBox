#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "core/screens/inventory_screen.hpp"
#include "core/screens/lobby_screen.hpp"
#include "core/screens/main_menu.hpp"
#include "core/screens/pause_menu.hpp"
#include "game_fixture.hpp"
#include "widgetbox/backend.hpp"
#include "widgetbox/button_prompt.hpp"
#include "widgetbox/scale_preset.hpp"

using namespace game;
using game::test::GameFixture;
using wb::GamepadAxis;
using wb::GamepadButton;
using wb::Key;
using wb::PointerAction;

namespace {

// What the game input would change.
struct GameState {
    wb::Vec3 pos;
    float yaw;
    int ammo;
    std::array<float, 6> health{};
    explicit GameState(const GameWorld& w) : pos(w.camera().position), yaw(w.camera().yaw), ammo(w.ammo()) {
        for (std::size_t i = 0; i < health.size(); ++i) health[i] = w.enemies()[i].health;
    }
};

void checkUnchanged(const GameState& a, const GameWorld& w) {
    CHECK(w.camera().position.x == a.pos.x);
    CHECK(w.camera().position.y == a.pos.y);
    CHECK(w.camera().position.z == a.pos.z);
    CHECK(w.camera().yaw == a.yaw);
    CHECK(w.ammo() == a.ammo);
    for (std::size_t i = 0; i < a.health.size(); ++i) CHECK(w.enemies()[i].health == a.health[i]);
}

// Holds every game input at once for half a second: WASD (and with `jump` Space), the left stick
// and the right stick of the pad, the right trigger (fire), the mouse button over `click` (fire),
// and types "w". In a menu Space is the UI's select key (it would press the focused button), so
// the menu cases leave it out.
void attemptGameInput(GameFixture& f, wb::Vec2 click, bool jump = true) {
    const std::vector<Key> keys = jump ? std::vector<Key>{Key::W, Key::A, Key::D, Key::Space}
                                       : std::vector<Key>{Key::W, Key::A, Key::D};
    for (Key k : keys) f.keyDown(k);
    f.typeText("w");
    f.axis(GamepadAxis::LeftY, -1);
    f.axis(GamepadAxis::RightX, 1);
    f.axis(GamepadAxis::RightTrigger, 1);
    f.mouse(PointerAction::Move, click);
    f.mouse(PointerAction::Down, click);
    f.run(0.5);
    f.mouse(PointerAction::Up, click);
    f.axis(GamepadAxis::RightTrigger, 0);
    f.axis(GamepadAxis::RightX, 0);
    f.axis(GamepadAxis::LeftY, 0);
    for (Key k : keys) f.keyUp(k);
    f.run(0.2);
}

std::size_t countWidgets(const wb::Widget& w) {
    std::size_t n = 1;
    for (const auto& c : w.children()) n += countWidgets(*c);
    return n;
}

std::size_t countWidgets(wb::Context& ctx) {
    std::size_t n = 0;
    for (wb::Window* w : ctx.windows()) n += countWidgets(w->root()) + countWidgets(w->overlay());
    return n;
}

bool shownChain(const wb::Widget& w) {
    for (const wb::Widget* p = &w; p; p = p->parent())
        if (!p->visible()) return false;
    return true;
}

void collectFocusable(const wb::Widget& w, std::vector<const wb::Widget*>& out) {
    if (!w.visible()) return;
    if (w.focusable()) out.push_back(&w);
    for (const auto& c : w.children()) collectFocusable(*c, out);
}

// Counts the textures the Context keeps on its renderer.
struct CountingRenderer final : wb::RendererBackend {
    std::size_t live = 0;
    void createTexture(wb::TextureId, const wb::TextureDesc&, std::span<const std::byte>) override { ++live; }
    void updateTexture(wb::TextureId, int, int, int, int, std::span<const std::byte>) override {}
    void destroyTexture(wb::TextureId) override { --live; }
    void render(std::span<const wb::FrameOutput>) override {}
};

}  // namespace

TEST_CASE("menus and chat swallow game input") {
    GameFixture f;
    f.toHud();
    const wb::Vec2 empty{480, 420};

    // On the HUD the same input moves, turns and fires (so the cases below are not vacuous).
    {
        const GameState before(f.world);
        attemptGameInput(f, empty);
        CHECK(f.world.camera().position.z != before.pos.z);
        CHECK(f.world.camera().yaw != before.yaw);
        CHECK(f.world.ammo() < before.ammo);
    }

    SUBCASE("pause") {
        f.press(GamepadButton::Start);
        REQUIRE(f.ui.top() == ScreenId::Pause);
        const GameState before(f.world);
        attemptGameInput(f, {10, 10}, false);
        CHECK(f.ui.top() == ScreenId::Pause);
        checkUnchanged(before, f.world);
    }
    SUBCASE("settings") {
        f.press(GamepadButton::Start);
        f.ui.openSettings();
        f.run(0.5);
        REQUIRE(f.ui.top() == ScreenId::Settings);
        const GameState before(f.world);
        attemptGameInput(f, {10, 10}, false);
        CHECK(f.ui.top() == ScreenId::Settings);
        checkUnchanged(before, f.world);
    }
    SUBCASE("chat") {
        f.press(GamepadButton::Y);
        REQUIRE(f.ui.chat());
        REQUIRE(f.ui.chat()->isOpen());
        CHECK_FALSE(f.ui.gameInputActive());
        const GameState before(f.world);
        attemptGameInput(f, empty);
        // The world ran (the enemies walk) but took none of it; the "w" went into the chat.
        CHECK(f.ui.top() == ScreenId::Hud);
        checkUnchanged(before, f.world);
        CHECK(f.ui.chat()->field().text() == "w");
        CHECK(f.ui.chat()->isOpen());
    }
}

TEST_CASE("the hud takes no ui focus") {
    GameFixture f;
    f.toHud();
    CHECK(f.win.focusedWidget() == nullptr);
    for (GamepadButton b : {GamepadButton::DPadUp, GamepadButton::DPadDown, GamepadButton::DPadLeft,
                            GamepadButton::DPadRight, GamepadButton::DPadDown}) {
        f.press(b);
        CHECK(f.win.focusedWidget() == nullptr);
    }
    for (Key k : {Key::Tab, Key::Down, Key::Right}) {
        f.key(k);
        CHECK(f.win.focusedWidget() == nullptr);
    }
    // Back from the pause menu, still none.
    f.press(GamepadButton::Start);
    REQUIRE(f.ui.top() == ScreenId::Pause);
    CHECK(f.win.focusedWidget() != nullptr);
    f.press(GamepadButton::B);
    REQUIRE(f.ui.top() == ScreenId::Hud);
    CHECK(f.win.focusedWidget() == nullptr);
    f.press(GamepadButton::DPadUp);
    CHECK(f.win.focusedWidget() == nullptr);
}

TEST_CASE("android back on the hud opens the pause menu") {
    GameFixture f;
    f.toHud();
    f.key(Key::Back);
    REQUIRE(f.ui.top() == ScreenId::Pause);
    // On the pause menu Back pops, as everywhere else in the menus.
    f.key(Key::Back);
    CHECK(f.ui.top() == ScreenId::Hud);
}

TEST_CASE("touch controls follow the input family") {
    GameFixture f;
    f.toHud();
    HudScreen& hud = f.hud();
    const wb::ButtonPrompt* prompt = dynamic_cast<const wb::ButtonPrompt*>(hud.prompts().children().front().get());
    REQUIRE(prompt);
    CHECK_FALSE(hud.touchControls().visible());
    CHECK(prompt->shownFamily() == wb::InputFamily::Xbox);

    // A tap on empty HUD space: touch.
    f.mouse(PointerAction::Down, {480, 200}, wb::PointerType::Touch, 1);
    f.mouse(PointerAction::Up, {480, 200}, wb::PointerType::Touch, 1);
    f.run(0.1);
    CHECK(f.ctx.inputFamily() == wb::InputFamily::Touch);
    CHECK(hud.touchControls().visible());
    CHECK(prompt->shownFamily() == wb::InputFamily::Touch);

    // The stick and the Fire button at once, with two fingers: the player walks and fires.
    const wb::Widget* stick = nullptr;
    const wb::Widget* fire = nullptr;
    for (const auto& c : hud.touchControls().children()) {
        if (c->typeName() == "VirtualStick") stick = c.get();
        if (auto* b = dynamic_cast<const wb::TouchButton*>(c.get()); b && b->label() == "Fire") fire = c.get();
    }
    REQUIRE(stick);
    REQUIRE(fire);
    const GameState before(f.world);
    const wb::Vec2 s = stick->mapRectToWindow(stick->bounds()).center();
    const wb::Vec2 b = fire->mapRectToWindow(fire->bounds()).center();
    f.mouse(PointerAction::Down, s, wb::PointerType::Touch, 2);
    f.mouse(PointerAction::Down, b, wb::PointerType::Touch, 3);
    f.mouse(PointerAction::Move, {s.x, s.y - 60}, wb::PointerType::Touch, 2);
    f.run(0.5);
    f.mouse(PointerAction::Up, b, wb::PointerType::Touch, 3);
    f.mouse(PointerAction::Up, {s.x, s.y - 60}, wb::PointerType::Touch, 2);
    f.run(0.1);
    CHECK(f.world.camera().position.z < before.pos.z);  // forward is north (-z)
    CHECK(f.world.ammo() == before.ammo - 1);
    CHECK(f.win.focusedWidget() == nullptr);

    // A pad press: the controls hide and the prompts show the pad.
    f.press(GamepadButton::DPadUp);
    CHECK(f.ctx.inputFamily() == wb::InputFamily::Xbox);
    CHECK_FALSE(hud.touchControls().visible());
    CHECK(prompt->shownFamily() == wb::InputFamily::Xbox);
    // The keyboard.
    f.key(Key::Q);
    CHECK(f.ctx.inputFamily() == wb::InputFamily::KeyboardMouse);
    CHECK_FALSE(hud.touchControls().visible());
    CHECK(prompt->shownFamily() == wb::InputFamily::KeyboardMouse);
}

TEST_CASE("every menu target meets the phone minimum size") {
    GameFixture f;
    f.ctx.setScalePreset(wb::presets::phone());
    const float minSize = f.ctx.scalePreset().minTargetSize;
    REQUIRE(minSize > 0);
    f.run(0.5);
    auto checkScreen = [&](const wb::Widget* screen, const char* name) {
        INFO(name);
        REQUIRE(screen);
        std::vector<const wb::Widget*> targets;
        collectFocusable(*screen, targets);
        CHECK(!targets.empty());
        for (const wb::Widget* w : targets) {
            INFO(w->typeName());
            if (!shownChain(*w)) continue;
            CHECK(w->bounds().w >= minSize - 0.01f);
            CHECK(w->bounds().h >= minSize - 0.01f);
        }
    };
    checkScreen(f.ui.mainMenu(), "main menu");
    f.ui.openLobby();
    f.run(0.6);
    checkScreen(f.ui.lobby(), "lobby");
    f.press(GamepadButton::B);
    f.ui.openSettings();
    f.run(0.6);
    REQUIRE(f.ui.settingsScreen());
    for (std::size_t tab = 0; tab < 3; ++tab) {
        f.ui.settingsScreen()->tabs().setCurrent(tab);
        f.run(0.3);
        checkScreen(f.ui.settingsScreen(), "settings");
    }
    f.press(GamepadButton::B);
    f.toHud();
    f.press(GamepadButton::Start);
    checkScreen(f.ui.pause(), "pause");
    f.ui.openInventory();
    f.run(0.6);
    checkScreen(f.ui.inventory(), "inventory");
}

TEST_CASE("the terminal takes focus and back leaves it") {
    GameFixture f;
    f.toHud();
    HudScreen& hud = f.hud();
    // Far away, X does nothing.
    REQUIRE_FALSE(hud.nearTerminal());
    f.press(GamepadButton::X);
    CHECK_FALSE(hud.terminal().hasFocus());

    // Within reach, X takes the terminal and the game input stops.
    const wb::Vec3 t = f.world.terminalPos();
    f.world.camera().position = {t.x, 2.f, t.z + 2.f};
    f.world.camera().yaw = 0;
    f.world.camera().pitch = 0;
    f.step(0);
    REQUIRE(hud.nearTerminal());
    f.press(GamepadButton::X);
    CHECK(hud.terminal().hasFocus());
    CHECK_FALSE(f.ui.gameInputActive());
    {
        const GameState before(f.world);
        f.keyDown(Key::W);
        f.run(0.3);
        f.keyUp(Key::W);
        checkUnchanged(before, f.world);
    }
    f.press(GamepadButton::B);
    CHECK_FALSE(hud.terminal().hasFocus());
    CHECK(f.ui.gameInputActive());
    CHECK(f.win.focusedWidget() == nullptr);
    {
        const float z = f.world.camera().position.z;
        f.keyDown(Key::S);
        f.run(0.3);
        f.keyUp(Key::S);
        CHECK(f.world.camera().position.z > z);  // game input resumed: S walks back (south)
    }

    // A click on the terminal's button through the host's ray: it focuses the terminal and
    // presses the button.
    const wb::Rect r = hud.terminalButton().bounds();
    const wb::Vec2 uv{(r.x + r.w / 2) / HudScreen::kTerminalUnits.w, (r.y + r.h / 2) / HudScreen::kTerminalUnits.h};
    CHECK(f.ui.routeTerminalPointer(uv, false, false));
    f.step(0);
    CHECK(f.ui.routeTerminalPointer(uv, true, false));
    f.step(0);
    CHECK(hud.terminal().hasFocus());
    CHECK(f.ui.routeTerminalPointer(uv, false, true));
    f.run(0.1);
    CHECK(hud.terminalClicks() == 1);
    // A miss is the main window's.
    CHECK_FALSE(f.ui.routeTerminalPointer(std::nullopt, false, false));
    f.key(Key::Escape);
    CHECK_FALSE(hud.terminal().hasFocus());
    CHECK(f.ui.top() == ScreenId::Hud);  // back left the terminal; it did not pause
    CHECK(f.ui.gameInputActive());
    REQUIRE(f.ui.terminalWindow() == &hud.terminal().window());
}

TEST_CASE("a touch control over the terminal takes the press, not the terminal") {
    GameFixture f;
    f.toHud();
    HudScreen& hud = f.hud();
    // Touch, so the controls show.
    f.mouse(PointerAction::Down, {480, 200}, wb::PointerType::Touch, 1);
    f.mouse(PointerAction::Up, {480, 200}, wb::PointerType::Touch, 1);
    f.run(0.1);
    REQUIRE(hud.touchControls().visible());
    const wb::Widget* fire = nullptr;
    for (const auto& c : hud.touchControls().children())
        if (auto* b = dynamic_cast<const wb::TouchButton*>(c.get()); b && b->label() == "Fire") fire = c.get();
    REQUIRE(fire);
    const wb::Vec2 p = fire->mapRectToWindow(fire->bounds()).center();

    // Right in front of the terminal, it fills the view: every ray meets it, the Fire button's too.
    const wb::Vec3 t = f.world.terminalPos();
    f.world.camera().position = {t.x, t.y, t.z + 0.5f};
    f.world.camera().yaw = 0;
    f.world.camera().pitch = 0;
    f.step(0);
    const wb::Size view = f.win.layoutSize();
    const auto uvAt = [&](wb::Vec2 q) { return f.world.hitTerminal(f.world.camera().rayThrough(q, view)); };
    REQUIRE(uvAt(p));
    REQUIRE(uvAt({view.w / 2, view.h / 3}));

    // The press over Fire: the terminal does not take it (the host passes it to the window).
    const int ammo = f.world.ammo();
    CHECK_FALSE(f.ui.routeTerminalPointer(uvAt(p), true, false, p));
    CHECK_FALSE(hud.terminal().hasFocus());
    f.mouse(PointerAction::Down, p, wb::PointerType::Touch, 2);
    f.run(0.2);
    CHECK_FALSE(f.ui.routeTerminalPointer(uvAt(p), false, true, p));
    f.mouse(PointerAction::Up, p, wb::PointerType::Touch, 2);
    f.run(0.1);
    CHECK(f.world.ammo() == ammo - 1);  // Fire fired
    CHECK_FALSE(hud.terminal().hasFocus());
    CHECK(hud.terminalClicks() == 0);

    // Off the controls the same ray input is the terminal's.
    const wb::Vec2 q{view.w / 2, view.h / 3};
    CHECK(f.ui.routeTerminalPointer(uvAt(q), true, false, q));
    f.step(0);
    CHECK(hud.terminal().hasFocus());
    CHECK(f.ui.routeTerminalPointer(uvAt(q), false, true, q));
}

TEST_CASE("fifty play sessions leave no growth") {
    GameFixture f;
    CountingRenderer renderer;
    f.ctx.setRenderer(&renderer);
    const std::size_t texturesAtStart = renderer.live;
    std::size_t widgets = 0, capacity = 0;
    for (int cycle = 0; cycle < 50; ++cycle) {
        CAPTURE(cycle);
        f.ui.play();
        f.run(0.1);
        f.load();
        REQUIRE(f.ui.top() == ScreenId::Hud);
        CHECK(f.hud().anchorCount() == 7);
        if (cycle == 0) capacity = f.hud().transientCapacity();
        CHECK(f.hud().transientCapacity() == capacity);
        f.run(0.2);
        f.press(GamepadButton::Start);
        REQUIRE(f.ui.top() == ScreenId::Pause);
        f.ui.quitToMenu();
        f.run(0.6);
        REQUIRE(f.ui.top() == ScreenId::MainMenu);
        CHECK(f.ui.stack().depth() == 1);
        CHECK(f.ui.hud() == nullptr);
        CHECK(f.ui.terminalWindow() == nullptr);
        CHECK(f.ctx.windows().size() == 1);  // the terminal's window went with its HUD
        const std::size_t now = countWidgets(f.ctx);
        if (cycle == 0) widgets = now;
        CHECK(now == widgets);
        CHECK(renderer.live == texturesAtStart);
    }
    f.ctx.setRenderer(nullptr);
}
