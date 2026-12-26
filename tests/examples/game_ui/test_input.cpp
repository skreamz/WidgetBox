#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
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
#include "widgetbox/touch_controls.hpp"

using namespace game;
using game::test::GameFixture;
using game::test::kTransitions;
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
    for (Key k : keys) f.driver.send(wb::KeyEvent{k, true});
    f.driver.send(wb::TextInputEvent{"w"});  // on the HUD nothing has the focus, so no type()
    f.driver.padAxis(GamepadAxis::LeftY, -1);
    f.driver.padAxis(GamepadAxis::RightX, 1);
    f.driver.padAxis(GamepadAxis::RightTrigger, 1);
    f.driver.press(click);
    f.driver.wait(0.5);
    f.driver.release();
    f.driver.padAxis(GamepadAxis::RightTrigger, 0);
    f.driver.padAxis(GamepadAxis::RightX, 0);
    f.driver.padAxis(GamepadAxis::LeftY, 0);
    for (Key k : keys) f.driver.send(wb::KeyEvent{k, false});
    f.driver.wait(0.2);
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

// An event of a finger, for two at once and for one that is held: touch pointer `id`.
wb::PointerEvent fingerEvent(PointerAction a, wb::Vec2 p, std::uint64_t id) {
    return {.action = a, .type = wb::PointerType::Touch, .pos = p, .pointerId = id};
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
        f.driver.pad(GamepadButton::Start);
        f.driver.wait(kTransitions);
        REQUIRE(f.ui.top() == ScreenId::Pause);
        const GameState before(f.world);
        attemptGameInput(f, {10, 10}, false);
        CHECK(f.ui.top() == ScreenId::Pause);
        checkUnchanged(before, f.world);
    }
    SUBCASE("settings") {
        f.driver.pad(GamepadButton::Start);
        f.driver.wait(kTransitions);
        f.ui.openSettings();
        f.driver.wait(kTransitions);
        REQUIRE(f.ui.top() == ScreenId::Settings);
        const GameState before(f.world);
        attemptGameInput(f, {10, 10}, false);
        CHECK(f.ui.top() == ScreenId::Settings);
        checkUnchanged(before, f.world);
    }
    SUBCASE("chat") {
        f.driver.pad(GamepadButton::Y);
        f.driver.wait(kTransitions);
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
        f.driver.pad(b);
        f.driver.wait(kTransitions);
        CHECK(f.win.focusedWidget() == nullptr);
    }
    for (Key k : {Key::Tab, Key::Down, Key::Right}) {
        f.driver.key(k);
        f.driver.wait(kTransitions);
        CHECK(f.win.focusedWidget() == nullptr);
    }
    // Back from the pause menu, still none.
    f.driver.pad(GamepadButton::Start);
    f.driver.wait(kTransitions);
    REQUIRE(f.ui.top() == ScreenId::Pause);
    CHECK(f.win.focusedWidget() != nullptr);
    f.driver.pad(GamepadButton::B);
    f.driver.wait(kTransitions);
    REQUIRE(f.ui.top() == ScreenId::Hud);
    CHECK(f.win.focusedWidget() == nullptr);
    f.driver.pad(GamepadButton::DPadUp);
    f.driver.wait(kTransitions);
    CHECK(f.win.focusedWidget() == nullptr);
}

TEST_CASE("android back on the hud opens the pause menu") {
    GameFixture f;
    f.toHud();
    f.driver.key(Key::Back);
    f.driver.wait(kTransitions);
    REQUIRE(f.ui.top() == ScreenId::Pause);
    // On the pause menu Back pops, as everywhere else in the menus.
    f.driver.key(Key::Back);
    f.driver.wait(kTransitions);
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
    f.driver.tap(wb::Vec2{480, 200});
    f.driver.wait(0.1);
    CHECK(f.ctx.inputFamily() == wb::InputFamily::Touch);
    CHECK(hud.touchControls().visible());
    CHECK(prompt->shownFamily() == wb::InputFamily::Touch);

    // The stick and the Fire button at once, with two fingers: the player walks and fires.
    const wb::Widget* stick = nullptr;
    const wb::Widget* fire = nullptr;
    for (const auto& c : hud.touchControls().children()) {
        if (c->typeName() == "VirtualStick") stick = c.get();
        if (auto* b = dynamic_cast<const wb::TouchButton*>(c.get()); b && b->text() == "Fire") fire = c.get();
    }
    REQUIRE(stick);
    REQUIRE(fire);
    const GameState before(f.world);
    const wb::Vec2 s = stick->mapRectToWindow(stick->bounds()).center();
    const wb::Vec2 b = fire->mapRectToWindow(fire->bounds()).center();
    f.driver.send(fingerEvent(PointerAction::Down, s, 2));
    f.driver.send(fingerEvent(PointerAction::Down, b, 3));
    f.driver.send(fingerEvent(PointerAction::Move, {s.x, s.y - 60}, 2));
    f.driver.wait(0.5);
    f.driver.send(fingerEvent(PointerAction::Up, b, 3));
    f.driver.send(fingerEvent(PointerAction::Up, {s.x, s.y - 60}, 2));
    f.driver.wait(0.1);
    CHECK(f.world.camera().position.z < before.pos.z);  // forward is north (-z)
    CHECK(f.world.ammo() == before.ammo - 1);
    CHECK(f.win.focusedWidget() == nullptr);

    // A pad press: the controls hide and the prompts show the pad.
    f.driver.pad(GamepadButton::DPadUp);
    CHECK(f.ctx.inputFamily() == wb::InputFamily::Xbox);
    CHECK_FALSE(hud.touchControls().visible());
    CHECK(prompt->shownFamily() == wb::InputFamily::Xbox);
    // The keyboard.
    f.driver.key(Key::Q);
    f.driver.wait(kTransitions);
    CHECK(f.ctx.inputFamily() == wb::InputFamily::KeyboardMouse);
    CHECK_FALSE(hud.touchControls().visible());
    CHECK(prompt->shownFamily() == wb::InputFamily::KeyboardMouse);
}

TEST_CASE("every menu target meets the phone minimum size") {
    GameFixture f;
    f.ctx.setScalePreset(wb::presets::phone());
    const float minSize = f.ctx.scalePreset().minTargetSize;
    REQUIRE(minSize > 0);
    f.driver.wait(kTransitions);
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
    f.driver.wait(0.6);
    checkScreen(f.ui.lobby(), "lobby");
    f.driver.pad(GamepadButton::B);
    f.driver.wait(kTransitions);
    f.ui.openSettings();
    f.driver.wait(0.6);
    REQUIRE(f.ui.settingsScreen());
    for (std::size_t tab = 0; tab < 3; ++tab) {
        f.ui.settingsScreen()->tabs().setCurrent(tab);
        f.driver.wait(0.3);
        checkScreen(f.ui.settingsScreen(), "settings");
    }
    f.driver.pad(GamepadButton::B);
    f.driver.wait(kTransitions);
    f.toHud();
    f.driver.pad(GamepadButton::Start);
    f.driver.wait(kTransitions);
    checkScreen(f.ui.pause(), "pause");
    f.ui.openInventory();
    f.driver.wait(0.6);
    checkScreen(f.ui.inventory(), "inventory");
}

TEST_CASE("the terminal takes focus and back leaves it") {
    GameFixture f;
    f.toHud();
    HudScreen& hud = f.hud();
    // Far away, X does nothing.
    REQUIRE_FALSE(hud.nearTerminal());
    f.driver.pad(GamepadButton::X);
    f.driver.wait(kTransitions);
    CHECK_FALSE(hud.terminal().hasFocus());

    // Within reach, X takes the terminal and the game input stops.
    const wb::Vec3 t = f.world.terminalPos();
    f.world.camera().position = {t.x, 2.f, t.z + 2.f};
    f.world.camera().yaw = 0;
    f.world.camera().pitch = 0;
    f.driver.wait(0);
    REQUIRE(hud.nearTerminal());
    f.driver.pad(GamepadButton::X);
    f.driver.wait(kTransitions);
    CHECK(hud.terminal().hasFocus());
    CHECK_FALSE(f.ui.gameInputActive());
    {
        const GameState before(f.world);
        f.driver.send(wb::KeyEvent{Key::W, true});
        f.driver.wait(0.3);
        f.driver.send(wb::KeyEvent{Key::W, false});
        checkUnchanged(before, f.world);
    }
    f.driver.pad(GamepadButton::B);
    f.driver.wait(kTransitions);
    CHECK_FALSE(hud.terminal().hasFocus());
    CHECK(f.ui.gameInputActive());
    CHECK(f.win.focusedWidget() == nullptr);
    {
        const float z = f.world.camera().position.z;
        f.driver.send(wb::KeyEvent{Key::S, true});
        f.driver.wait(0.3);
        f.driver.send(wb::KeyEvent{Key::S, false});
        CHECK(f.world.camera().position.z > z);  // game input resumed: S walks back (south)
    }

    // A click on the terminal's button through the host's ray: it focuses the terminal and
    // presses the button.
    const wb::Rect r = hud.terminalButton().bounds();
    const wb::Vec2 uv{(r.x + r.w / 2) / HudScreen::kTerminalUnits.w, (r.y + r.h / 2) / HudScreen::kTerminalUnits.h};
    // The hover moves the terminal's pointer, and the main window still sees the motion.
    CHECK_FALSE(f.ui.routeTerminalPointer(uv, false, false));
    f.driver.wait(0);
    CHECK(f.ui.routeTerminalPointer(uv, true, false));
    f.driver.wait(0);
    CHECK(hud.terminal().hasFocus());
    CHECK(f.ui.routeTerminalPointer(uv, false, true));
    f.driver.wait(0.1);
    CHECK(hud.terminalClicks() == 1);
    // A miss is the main window's.
    CHECK_FALSE(f.ui.routeTerminalPointer(std::nullopt, false, false));
    f.driver.key(Key::Escape);
    f.driver.wait(kTransitions);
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
    f.driver.tap(wb::Vec2{480, 200});
    f.driver.wait(0.1);
    REQUIRE(hud.touchControls().visible());
    const wb::Widget* fire = nullptr;
    for (const auto& c : hud.touchControls().children())
        if (auto* b = dynamic_cast<const wb::TouchButton*>(c.get()); b && b->text() == "Fire") fire = c.get();
    REQUIRE(fire);
    const wb::Vec2 p = fire->mapRectToWindow(fire->bounds()).center();

    // Right in front of the terminal, it fills the view: every ray meets it, the Fire button's too.
    const wb::Vec3 t = f.world.terminalPos();
    f.world.camera().position = {t.x, t.y, t.z + 0.5f};
    f.world.camera().yaw = 0;
    f.world.camera().pitch = 0;
    f.driver.wait(0);
    const wb::Size view = f.win.layoutSize();
    const auto uvAt = [&](wb::Vec2 q) { return f.world.hitTerminal(f.world.camera().rayThrough(q, view)); };
    REQUIRE(uvAt(p));
    REQUIRE(uvAt({view.w / 2, view.h / 3}));

    // The press over Fire: the terminal does not take it (the host passes it to the window).
    const int ammo = f.world.ammo();
    CHECK_FALSE(f.ui.routeTerminalPointer(uvAt(p), true, false, p));
    CHECK_FALSE(hud.terminal().hasFocus());
    f.driver.send(fingerEvent(PointerAction::Down, p, 2));
    f.driver.wait(0.2);
    CHECK_FALSE(f.ui.routeTerminalPointer(uvAt(p), false, true, p));
    f.driver.send(fingerEvent(PointerAction::Up, p, 2));
    f.driver.wait(0.1);
    CHECK(f.world.ammo() == ammo - 1);  // Fire fired
    CHECK_FALSE(hud.terminal().hasFocus());
    CHECK(hud.terminalClicks() == 0);

    // Off the controls the same ray input is the terminal's.
    const wb::Vec2 q{view.w / 2, view.h / 3};
    CHECK(f.ui.routeTerminalPointer(uvAt(q), true, false, q));
    f.driver.wait(0);
    CHECK(hud.terminal().hasFocus());
    CHECK(f.ui.routeTerminalPointer(uvAt(q), false, true, q));
}

TEST_CASE("a press just outside Fire, in its hit slop, fires and never reaches the terminal") {
    GameFixture f;
    f.toHud();
    HudScreen& hud = f.hud();
    f.driver.tap(wb::Vec2{480, 200});
    f.driver.wait(0.1);
    REQUIRE(hud.touchControls().visible());
    const wb::TouchButton& fire = hud.fireButton();
    const wb::Rect r = fire.mapRectToWindow(fire.bounds());
    const wb::Vec2 p{r.x + r.w + 8, r.y + r.h / 2};  // 8 units right of Fire
    REQUIRE_FALSE(fire.visibleAt(p));

    const wb::Vec3 t = f.world.terminalPos();
    f.world.camera().position = {t.x, t.y, t.z + 0.5f};
    f.world.camera().yaw = 0;
    f.world.camera().pitch = 0;
    f.driver.wait(0);
    const wb::Size view = f.win.layoutSize();
    const auto uv = f.world.hitTerminal(f.world.camera().rayThrough(p, view));
    REQUIRE(uv);

    const TerminalPointer finger{.finger = true, .id = 2};
    const int ammo = f.world.ammo();
    CHECK(hud.controlAt(p));
    CHECK_FALSE(f.ui.routeTerminalPointer(uv, true, false, p, finger));
    f.driver.send(fingerEvent(PointerAction::Down, p, 2));
    f.driver.wait(0.2);
    CHECK_FALSE(f.ui.routeTerminalPointer(uv, false, true, p, finger));
    f.driver.send(fingerEvent(PointerAction::Up, p, 2));
    f.driver.wait(0.1);
    CHECK(f.world.ammo() == ammo - 1);
    CHECK_FALSE(hud.terminal().hasFocus());
    CHECK(hud.terminalClicks() == 0);
}

namespace {

// The HUD with the touch controls shown and the camera right in front of the terminal, so every
// ray meets it.
struct TerminalInFront {
    GameFixture f;
    wb::Size view;
    const wb::VirtualStick* stick = nullptr;
    wb::Vec2 stickAt{};
    wb::Vec2 off{};  // a point over the terminal and off every control

    TerminalInFront() {
        f.toHud();
        f.driver.tap(wb::Vec2{480, 200});
        f.driver.wait(0.1);
        REQUIRE(f.hud().touchControls().visible());
        for (const auto& c : f.hud().touchControls().children())
            if (auto* s = dynamic_cast<const wb::VirtualStick*>(c.get())) stick = s;
        REQUIRE(stick);
        stickAt = stick->mapRectToWindow(stick->bounds()).center();
        const wb::Vec3 t = f.world.terminalPos();
        f.world.camera().position = {t.x, t.y, t.z + 0.5f};
        f.world.camera().yaw = 0;
        f.world.camera().pitch = 0;
        f.driver.wait(0);
        view = f.win.layoutSize();
        off = {view.w / 2, view.h / 3};
        REQUIRE(uvAt(stickAt));
        REQUIRE(uvAt(off));
        REQUIRE_FALSE(f.hud().controlAt(off));
    }
    std::optional<wb::Vec2> uvAt(wb::Vec2 q) { return f.world.hitTerminal(f.world.camera().rayThrough(q, view)); }
    // The host's step for one event of the finger with this id: the terminal first, else the main window.
    bool routeFinger(PointerAction a, wb::Vec2 q, std::uint64_t finger) {
        const bool took = f.ui.routeTerminalPointer(uvAt(q), a == PointerAction::Down, a == PointerAction::Up, q,
                                                    {.finger = true, .id = finger});
        if (!took)
            f.driver.send(fingerEvent(a, q, finger));
        else
            f.driver.wait(0);
        return took;
    }
};

}  // namespace

TEST_CASE("a mouse press that starts off the terminal and is released over it is the HUD's") {
    GameFixture f;
    f.toHud();
    HudScreen& hud = f.hud();
    const wb::Rect r = hud.terminalButton().bounds();
    const wb::Vec2 uv{(r.x + r.w / 2) / HudScreen::kTerminalUnits.w, (r.y + r.h / 2) / HudScreen::kTerminalUnits.h};
    const wb::Vec2 p{480, 300};
    // The press misses the terminal: the HUD fires.
    CHECK_FALSE(f.ui.routeTerminalPointer(std::nullopt, true, false, p));
    f.driver.press(p);
    CHECK(hud.heldInput().fire);
    // Dragged onto the terminal and released there: the motion and the release are the HUD's.
    CHECK_FALSE(f.ui.routeTerminalPointer(uv, false, false, p));
    f.driver.moveTo(p);
    CHECK_FALSE(f.ui.routeTerminalPointer(uv, false, true, p));
    f.driver.release();
    f.driver.wait(0.1);
    CHECK_FALSE(hud.heldInput().fire);
    CHECK_FALSE(hud.terminal().hasFocus());
    CHECK(hud.terminalClicks() == 0);
    // The next press on the terminal is still the terminal's.
    CHECK(f.ui.routeTerminalPointer(uv, true, false, p));
    CHECK(f.ui.routeTerminalPointer(uv, false, true, p));
    f.driver.wait(0.1);
    CHECK(hud.terminalClicks() == 1);
}

TEST_CASE("the touch stick dragged over the terminal and lifted there is released") {
    TerminalInFront t;
    const std::uint64_t finger = 3;
    CHECK_FALSE(t.routeFinger(PointerAction::Down, t.stickAt, finger));  // over the stick: the UI's
    CHECK_FALSE(t.routeFinger(PointerAction::Move, t.off, finger));
    CHECK(t.stick->value().x * t.stick->value().x + t.stick->value().y * t.stick->value().y > 0.25f);
    CHECK_FALSE(t.routeFinger(PointerAction::Up, t.off, finger));  // over the terminal, but not its press
    t.f.driver.wait(0.1);
    CHECK(t.stick->value().x == 0);
    CHECK(t.stick->value().y == 0);
    CHECK(t.f.hud().heldInput().move.x == 0);
    CHECK(t.f.hud().heldInput().move.y == 0);
    CHECK_FALSE(t.f.hud().terminal().hasFocus());
}

TEST_CASE("while the terminal holds one finger's press another finger's events are the window's") {
    TerminalInFront t;
    const std::uint64_t a = 1, b = 2;
    CHECK_FALSE(t.routeFinger(PointerAction::Down, t.stickAt, a));
    CHECK(t.routeFinger(PointerAction::Down, t.off, b));  // the terminal takes b's press
    CHECK(t.f.hud().terminal().hasFocus());
    // a's drag and lift, over the terminal, are the window's (the stick's), and do not end b's
    // press.
    CHECK_FALSE(t.routeFinger(PointerAction::Move, t.off, a));
    CHECK_FALSE(t.routeFinger(PointerAction::Up, t.off, a));
    t.f.driver.wait(0.1);
    CHECK(t.stick->value().x == 0);
    CHECK(t.stick->value().y == 0);
    // The mouse's motion and a press by the mouse are not the terminal's while b holds it.
    CHECK_FALSE(t.f.ui.routeTerminalPointer(t.uvAt(t.off), false, false, t.off));
    // b's own drag and release still are, the release even off the quad.
    CHECK(t.routeFinger(PointerAction::Move, t.off, b));
    CHECK(t.f.ui.routeTerminalPointer(std::nullopt, false, true, std::nullopt, {.finger = true, .id = b}));
    // Then a new press is the terminal's again.
    CHECK(t.routeFinger(PointerAction::Down, t.off, a));
    CHECK(t.routeFinger(PointerAction::Up, t.off, a));
}

namespace {

const wb::Widget* stickOf(HudScreen& hud) {
    for (const auto& c : hud.touchControls().children())
        if (c->typeName() == "VirtualStick") return c.get();
    return nullptr;
}

}  // namespace

TEST_CASE("a one-finger drag on the hud turns the camera") {
    GameFixture f;
    f.toHud();
    const float yaw = f.world.camera().yaw, pitch = f.world.camera().pitch;
    f.driver.swipe(wb::Vec2{400, 200}, wb::Vec2{500, 200});
    f.driver.wait(0.1);  // the game turns the camera in its next step
    CHECK(f.world.camera().yaw - yaw == doctest::Approx(0.5f).epsilon(1e-4));
    CHECK(f.world.camera().pitch == pitch);
    // A drag down looks down: the pitch falls by the same measure.
    f.driver.swipe(wb::Vec2{300, 300}, wb::Vec2{300, 340});
    f.driver.wait(0.1);
    CHECK(f.world.camera().pitch - pitch == doctest::Approx(-0.2f).epsilon(1e-3));
    CHECK(f.world.camera().yaw - yaw == doctest::Approx(0.5f).epsilon(1e-4));
}

TEST_CASE("the camera surface stays clear at rest, hovered and pressed") {
    GameFixture f;
    f.toHud();
    const wb::Widget* cam = f.hud().children().front().get();
    REQUIRE(cam->tag() == "camera");
    CHECK(cam->style().background.a == 0);
    CHECK((cam->style().border.a == 0 || cam->style().borderWidth == 0));
    f.driver.send(fingerEvent(PointerAction::Down, {300, 300}, 1));
    f.driver.wait(0.1);
    CHECK(cam->style().background.a == 0);
    CHECK((cam->style().border.a == 0 || cam->style().borderWidth == 0));
    f.driver.send(fingerEvent(PointerAction::Up, {300, 300}, 1));
    f.driver.hover(wb::Vec2{300, 300});
    f.driver.wait(0.1);
    CHECK(cam->style().background.a == 0);
    CHECK((cam->style().border.a == 0 || cam->style().borderWidth == 0));
}

TEST_CASE("a drag down clamps the pitch") {
    GameFixture f;
    f.toHud();
    for (int i = 0; i < 4; ++i) f.driver.swipe(wb::Vec2{400, 100}, wb::Vec2{400, 500});
    f.driver.wait(0.1);
    CHECK(f.world.camera().pitch == GameWorld::kMinPitch);
    for (int i = 0; i < 6; ++i) f.driver.swipe(wb::Vec2{400, 500}, wb::Vec2{400, 100});
    f.driver.wait(0.1);
    CHECK(f.world.camera().pitch == GameWorld::kMaxPitch);
}

TEST_CASE("a pinch on the hud zooms within its limits") {
    GameFixture f;
    f.toHud();
    const float fov = f.world.camera().fovY;
    f.driver.pinch(wb::Vec2{480, 200}, 1.5f);
    f.driver.wait(0.1);
    CHECK(f.world.camera().fovY == doctest::Approx(fov / 1.5f).epsilon(1e-3));
    for (int i = 0; i < 6; ++i) f.driver.pinch(wb::Vec2{480, 200}, 1.5f);
    f.driver.wait(0.1);
    CHECK(f.world.camera().fovY == GameWorld::kMinFov);
    // The reverse widens the view back to its limit.
    for (int i = 0; i < 8; ++i) f.driver.pinch(wb::Vec2{480, 200}, 1 / 1.5f);
    f.driver.wait(0.1);
    CHECK(f.world.camera().fovY == GameWorld::kMaxFov);
}

TEST_CASE("the stick and a camera drag work at once with two fingers") {
    GameFixture f;
    f.toHud();
    f.driver.tap(wb::Vec2{480, 200});  // touch: the stick shows
    f.driver.wait(0.1);
    const wb::Widget* stick = stickOf(f.hud());
    REQUIRE(stick);
    const wb::Vec2 s = stick->mapRectToWindow(stick->bounds()).center();
    const wb::Vec3 pos = f.world.camera().position;
    const float yaw = f.world.camera().yaw;
    f.driver.send(fingerEvent(PointerAction::Down, s, 2));
    f.driver.send(fingerEvent(PointerAction::Move, {s.x, s.y - 60}, 2));
    f.driver.send(fingerEvent(PointerAction::Down, {480, 200}, 3));
    for (int i = 1; i <= 10; ++i) {
        f.driver.send(fingerEvent(PointerAction::Move, {480 + 10.f * static_cast<float>(i), 200}, 3));
        f.driver.wait(1.0 / 60);
        if (i == 5) {
            CHECK(f.world.camera().yaw != yaw);
            CHECK(f.world.camera().position.z != pos.z);
        }
    }
    f.driver.send(fingerEvent(PointerAction::Up, {580, 200}, 3));
    f.driver.send(fingerEvent(PointerAction::Up, {s.x, s.y - 60}, 2));
    f.driver.wait(0.1);
    CHECK(f.world.camera().yaw - yaw == doctest::Approx(0.5f).epsilon(1e-4));
    CHECK(f.world.camera().position.z < pos.z);
}

TEST_CASE("a drag that starts on the stick never turns the camera") {
    GameFixture f;
    f.toHud();
    f.driver.tap(wb::Vec2{480, 200});  // touch: the stick shows
    f.driver.wait(0.1);
    const wb::Widget* stick = stickOf(f.hud());
    REQUIRE(stick);
    const wb::Vec2 s = stick->mapRectToWindow(stick->bounds()).center();
    const float yaw = f.world.camera().yaw, pitch = f.world.camera().pitch;
    // Out across the empty space and back: the stick keeps the finger throughout.
    f.driver.swipe(s, s + wb::Vec2{300, -150});
    f.driver.wait(0.1);
    CHECK(f.world.camera().yaw == yaw);
    CHECK(f.world.camera().pitch == pitch);
}

TEST_CASE("menus and chat swallow camera gestures") {
    GameFixture f;
    f.toHud();
    SUBCASE("pause") {
        f.driver.pad(GamepadButton::Start);
        f.driver.wait(kTransitions);
        REQUIRE(f.ui.top() == ScreenId::Pause);
        const float yaw = f.world.camera().yaw;
        f.driver.swipe(wb::Vec2{400, 200}, wb::Vec2{500, 200});
        f.driver.wait(0.1);
        CHECK(f.world.camera().yaw == yaw);
    }
    SUBCASE("chat") {
        f.driver.pad(GamepadButton::Y);
        f.driver.wait(kTransitions);
        REQUIRE(f.ui.chat()->isOpen());
        const float yaw = f.world.camera().yaw, fov = f.world.camera().fovY;
        f.driver.swipe(wb::Vec2{400, 100}, wb::Vec2{500, 100});
        f.driver.pinch(wb::Vec2{480, 100}, 1.5f);
        f.driver.wait(0.1);
        CHECK(f.world.camera().yaw == yaw);
        CHECK(f.world.camera().fovY == fov);
    }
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
        f.driver.wait(0.1);
        f.load();
        REQUIRE(f.ui.top() == ScreenId::Hud);
        CHECK(f.hud().anchorCount() == 7);
        if (cycle == 0) capacity = f.hud().transientCapacity();
        CHECK(f.hud().transientCapacity() == capacity);
        f.driver.wait(0.2);
        f.driver.pad(GamepadButton::Start);
        f.driver.wait(kTransitions);
        REQUIRE(f.ui.top() == ScreenId::Pause);
        f.ui.quitToMenu();
        f.driver.wait(0.6);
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

TEST_CASE("a right-button mouse drag looks around and the left button still fires") {
    GameFixture f;
    f.start();
    f.toHud();
    const GameWorld& w = f.ui.world();
    const float yaw = w.camera().yaw, pitch = w.camera().pitch;
    const int ammo = w.ammo();
    const wb::Vec2 a{400, 300}, b{500, 340};
    f.driver.press(a, {.button = 2});
    f.driver.moveTo(b);
    f.driver.wait(0.1);
    CHECK(w.camera().yaw == doctest::Approx(yaw + 100 * HudScreen::kLookRadiansPerUnit));
    CHECK(w.camera().pitch < pitch);  // dragged down: looks down
    CHECK(w.ammo() == ammo);          // looking does not fire
    f.driver.release();
    const float after = w.camera().yaw;
    f.driver.hover(a);
    f.driver.wait(0.1);
    CHECK(w.camera().yaw == after);  // released: plain motion does not look

    f.driver.press(a);
    f.driver.wait(0.5);
    f.driver.release();
    CHECK(w.ammo() < ammo);
}

TEST_CASE("the left and right arrow keys turn") {
    GameFixture f;
    f.start();
    f.toHud();
    const GameWorld& w = f.ui.world();
    const float yaw = w.camera().yaw;
    f.driver.send(wb::KeyEvent{Key::Right, true});
    f.driver.wait(0.3);
    f.driver.send(wb::KeyEvent{Key::Right, false});
    f.driver.wait(0.1);
    const float right = w.camera().yaw;
    CHECK(right > yaw);
    f.driver.send(wb::KeyEvent{Key::Left, true});
    f.driver.wait(0.3);
    f.driver.send(wb::KeyEvent{Key::Left, false});
    f.driver.wait(0.1);
    CHECK(w.camera().yaw < right);
}
