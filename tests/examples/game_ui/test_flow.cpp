#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

#include "core/game_ui.hpp"
#include "core/screens/hud_screen.hpp"
#include "core/screens/loading_screen.hpp"
#include "core/screens/lobby_screen.hpp"
#include "core/screens/main_menu.hpp"
#include "core/screens/pause_menu.hpp"
#include "widgetbox/backend.hpp"
#include "widgetbox/theme_file.hpp"

namespace wb::detail {
// How many Widget::measureCached misses have run (src/core/widget.cpp; tests/core/test_support.hpp
// forwards the same function).
std::uint64_t measureCalls();
}  // namespace wb::detail

using namespace game;
using wb::GamepadButton;

namespace {

const std::string kThemePath = WB_EXAMPLES_DIR "/game_ui/assets/game_ui.wbtheme";

bool within(const wb::Widget* w, const wb::Widget& ancestor) {
    for (; w; w = w->parent())
        if (w == &ancestor) return true;
    return false;
}

std::size_t subtreeSize(const wb::Widget& w) {
    std::size_t n = 1;
    for (const auto& c : w.children()) n += subtreeSize(*c);
    return n;
}

struct Fixture {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{960, 600}});
    GameWorld world;
    std::string themeText = wb::readFileBytes(kThemePath).value_or("");
    GameUi ui{ctx, win, world, GameUiOptions{.themeText = themeText}};
    std::vector<ScreenId> seen;
    wb::ScopedConnection seenConn = ui.screenChanged.connect([this](ScreenId id) { seen.push_back(id); });

    Fixture() {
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
    void press(GamepadButton b) {
        ctx.queueEvent(win.id(), wb::GamepadEvent{b, true, 0});
        step(0);
        ctx.queueEvent(win.id(), wb::GamepadEvent{b, false, 0});
        run(0.5);
    }
    void key(wb::Key k) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true});
        step(0);
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false});
        run(0.5);
    }
    void click(wb::Vec2 p) {
        using A = wb::PointerAction;
        ctx.queueEvent(win.id(), wb::PointerEvent{A::Move, wb::PointerType::Mouse, p, 0, 0});
        step(0);
        ctx.queueEvent(win.id(), wb::PointerEvent{A::Down, wb::PointerType::Mouse, p, 0, 0, 0});
        step(0);
        ctx.queueEvent(win.id(), wb::PointerEvent{A::Up, wb::PointerType::Mouse, p, 0, 0, 0});
        run(0.1);
    }
    // Presses `b` until `w` has focus (at most `limit` times).
    bool pressUntil(GamepadButton b, const wb::Widget& w, int limit = 8) {
        for (int i = 0; i < limit && !w.hasFocus(); ++i) press(b);
        return w.hasFocus();
    }
    // Plays the loading screen out.
    void load() {
        for (int i = 0; i < 120 && ui.top() != ScreenId::Hud; ++i) step(1.0 / 60);
        run(0.5);
    }
    void toHud() {
        ui.play();
        run(0.1);
        load();
    }
};

}  // namespace

TEST_CASE("the pad walks main to lobby to hud") {
    Fixture f;
    REQUIRE(f.ui.top() == ScreenId::MainMenu);
    REQUIRE(f.ui.mainMenu());
    CHECK(f.ui.mainMenu()->play().hasFocus());
    f.press(GamepadButton::DPadDown);
    CHECK(f.ui.mainMenu()->lobby().hasFocus());
    f.press(GamepadButton::A);
    REQUIRE(f.ui.top() == ScreenId::Lobby);
    LobbyScreen& lobby = *f.ui.lobby();
    CHECK(within(f.win.focusedWidget(), lobby));
    // Filter, then the table, then Right into the buttons column (a D-pad cannot leave a long
    // table downwards).
    CHECK(lobby.filter().hasFocus());
    CHECK(lobby.filter().textInputOptions().kind == wb::TextInputKind::Search);  // a search keyboard
    f.press(GamepadButton::DPadDown);
    CHECK(within(f.win.focusedWidget(), lobby.table()));
    f.press(GamepadButton::DPadRight);
    CHECK(within(f.win.focusedWidget(), *lobby.join().parent()));
    CHECK(f.pressUntil(GamepadButton::DPadUp, lobby.join(), 3));
    f.press(GamepadButton::A);
    CHECK(f.ui.top() == ScreenId::Loading);
    f.load();
    CHECK(f.ui.top() == ScreenId::Hud);
    CHECK(f.seen == std::vector<ScreenId>{ScreenId::Lobby, ScreenId::Loading, ScreenId::Hud});
}

TEST_CASE("back from settings restores the focused button") {
    Fixture f;
    MainMenu& menu = *f.ui.mainMenu();
    f.press(GamepadButton::DPadDown);
    f.press(GamepadButton::DPadDown);
    REQUIRE(menu.settings().hasFocus());
    f.press(GamepadButton::A);
    REQUIRE(f.ui.top() == ScreenId::Settings);
    f.press(GamepadButton::B);
    CHECK(f.ui.top() == ScreenId::MainMenu);
    CHECK(menu.settings().hasFocus());
}

TEST_CASE("pause opens over the hud and resume restores it") {
    Fixture f;
    f.toHud();
    REQUIRE(f.ui.top() == ScreenId::Hud);
    CHECK(f.ui.gameInputActive());
    f.press(GamepadButton::Start);
    REQUIRE(f.ui.top() == ScreenId::Pause);
    CHECK_FALSE(f.ui.gameInputActive());
    const wb::Vec3 before = f.world.enemies()[0].pos;
    f.run(1.0);  // 60 updates
    CHECK(f.world.enemies()[0].pos.x == before.x);
    CHECK(f.world.enemies()[0].pos.z == before.z);
    CHECK(f.ui.pause()->resume().hasFocus());
    f.press(GamepadButton::A);
    CHECK(f.ui.top() == ScreenId::Hud);
    // Ticking again.
    f.run(0.5);
    CHECK((f.world.enemies()[0].pos.x != before.x || f.world.enemies()[0].pos.z != before.z));
    // Escape does the same, and B resumes from the pause menu.
    f.key(wb::Key::Escape);
    CHECK(f.ui.top() == ScreenId::Pause);
    f.press(GamepadButton::B);
    CHECK(f.ui.top() == ScreenId::Hud);
}

TEST_CASE("a pause push relayouts only the pause screen") {
    Fixture f;
    f.toHud();
    f.run(1.0);
    REQUIRE(f.ui.hud());
    const std::uint64_t hudBase = f.ui.hud()->layoutPasses();
    CHECK(hudBase > 0);  // the counter counts
    const std::uint64_t base = wb::detail::measureCalls();
    f.ui.openPause();
    f.step(0);
    // The HUD below (now full of widgets) is neither measured nor arranged by the push.
    CHECK(f.ui.hud()->layoutPasses() - hudBase == 0);
    const std::size_t pauseWidgets = subtreeSize(*f.ui.pause());
    std::size_t ancestors = 0;
    for (const wb::Widget* w = f.ui.pause()->parent(); w; w = w->parent()) ++ancestors;
    const std::uint64_t afterPush = wb::detail::measureCalls() - base;
    // The layout the push causes measures the pause subtree (a stretch pass measures some children
    // twice, and the card nested in the scrim again) and the chain that holds it, and nothing
    // else: not the HUD or the menus below it, and not the lobby or the settings.
    CHECK(afterPush >= pauseWidgets);
    CHECK(afterPush <= 3 * pauseWidgets + ancestors);
    CHECK(afterPush < subtreeSize(*f.ui.hud()));
    // The fade is render-transform and opacity only: it measures nothing, except once when the
    // screen below is hidden at its end.
    f.run(0.5);
    CHECK(wb::detail::measureCalls() - base <= afterPush + 1);
}

TEST_CASE("the lobby sorts by ping and filters by name") {
    Fixture f;
    f.ui.openLobby();
    f.run(0.5);
    REQUIRE(f.ui.top() == ScreenId::Lobby);
    LobbyScreen& lobby = *f.ui.lobby();
    REQUIRE(lobby.shownCount() == 40);

    const std::optional<std::size_t> pingColumn = lobby.table().columnIndex("ping");
    REQUIRE(pingColumn);
    const wb::Rect ping = lobby.table().header().sectionRect(*pingColumn);
    REQUIRE(ping.w > 0);
    f.click(ping.center());
    REQUIRE(lobby.table().sortColumn() == pingColumn);
    REQUIRE(lobby.table().sortOrder() == wb::SortOrder::Ascending);
    for (std::size_t i = 1; i < lobby.shownCount(); ++i)
        CHECK(lobby.shownRow(i - 1).ping <= lobby.shownRow(i).ping);

    lobby.filter().focus();
    f.step(0);
    f.ctx.queueEvent(f.win.id(), wb::TextInputEvent{"eu"});
    f.run(0.2);
    CHECK(lobby.filter().text() == "eu");
    REQUIRE(lobby.shownCount() > 0);
    REQUIRE(lobby.shownCount() < 40);
    const auto lower = [](std::string s) {
        for (char& c : s)
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        return s;
    };
    for (std::size_t i = 0; i < lobby.shownCount(); ++i) {
        const ServerRow& r = lobby.shownRow(i);
        INFO(r.name << " / " << r.region);
        CHECK((lower(r.name).find("eu") != std::string::npos || lower(r.region).find("eu") != std::string::npos));
        if (i) CHECK(lobby.shownRow(i - 1).ping <= r.ping);  // still sorted
    }
}

namespace {
void collectTags(const wb::Widget& w, std::vector<std::string>& out) {
    out.push_back(w.tag());
    for (const auto& c : w.children()) collectTags(*c, out);
}
}  // namespace

TEST_CASE("ping cells are tagged by value") {
    Fixture f;
    f.ui.openLobby();
    f.run(0.5);
    std::vector<std::string> tags;
    collectTags(f.ui.lobby()->table().body(), tags);
    const auto count = [&](const char* t) { return std::count(tags.begin(), tags.end(), std::string(t)); };
    CHECK(count("ping-good") + count("ping-mid") + count("ping-bad") > 5);
    // Every shown ping lands in the band its tag names.
    LobbyScreen& lobby = *f.ui.lobby();
    for (std::size_t i = 0; i < lobby.shownCount(); ++i) {
        const wb::ViewItem* item = lobby.table().body().itemAt(i);
        if (!item) continue;
        const int ms = lobby.shownRow(i).ping;
        const char* want = ms < 60 ? "ping-good" : ms < 120 ? "ping-mid" : "ping-bad";
        std::vector<std::string> own;
        collectTags(*item, own);
        CHECK(std::count(own.begin(), own.end(), std::string(want)) == 1);
    }
}

TEST_CASE("refreshing the lobby plays the rows-in animation") {
    Fixture f;
    f.ui.openLobby();
    f.run(0.5);
    LobbyScreen& lobby = *f.ui.lobby();
    CHECK(lobby.table().body().opacity() == doctest::Approx(1.f));
    lobby.refreshRows();
    f.step(0);
    f.step(0.05);
    CHECK(lobby.table().body().opacity() < 1.f);
    f.run(0.5);
    CHECK(lobby.table().body().opacity() == doctest::Approx(1.f));
}

TEST_CASE("quit to menu resets the world") {
    Fixture f;
    f.toHud();
    f.run(2.0);
    const wb::Vec3 moved = f.world.enemies()[0].pos;
    GameWorld fresh;
    CHECK((moved.x != fresh.enemies()[0].pos.x || moved.z != fresh.enemies()[0].pos.z));
    f.press(GamepadButton::Start);
    REQUIRE(f.ui.top() == ScreenId::Pause);
    f.pressUntil(GamepadButton::DPadDown, f.ui.pause()->quitToMenu(), 4);
    f.press(GamepadButton::A);
    CHECK(f.ui.top() == ScreenId::MainMenu);
    CHECK(f.ui.hud() == nullptr);
    CHECK(f.ui.pause() == nullptr);
    CHECK(f.world.enemies()[0].pos.x == fresh.enemies()[0].pos.x);
    CHECK(f.world.enemies()[0].pos.z == fresh.enemies()[0].pos.z);
    CHECK(f.world.ammo() == fresh.ammo());
    CHECK(f.ui.stack().depth() == 1);
    CHECK(f.seen.back() == ScreenId::MainMenu);
}

TEST_CASE("main quit sets finished") {
    Fixture f;
    CHECK_FALSE(f.ui.finished());
    f.ui.mainMenu()->quit().focus();
    f.press(GamepadButton::A);
    CHECK(f.ui.finished());
    CHECK(f.ui.exitCode() == 0);
}

TEST_CASE("the world does not tick off the hud") {
    Fixture f;
    const wb::Vec3 before = f.world.enemies()[0].pos;
    f.run(1.0);  // main menu
    CHECK(f.world.enemies()[0].pos.x == before.x);
    f.ui.play();
    f.run(0.5);
    REQUIRE(f.ui.top() == ScreenId::Loading);
    CHECK(f.world.enemies()[0].pos.x == before.x);
}

TEST_CASE("a dt spike after resume is clamped") {
    Fixture f;
    f.ui.play();
    f.run(0.1);
    REQUIRE(f.ui.top() == ScreenId::Loading);
    const float at = f.ui.loading()->progress();
    f.ui.update(5.f);
    // One clamped step: at most GameWorld::kMaxDt of the 1 s load.
    CHECK(f.ui.loading()->progress() - at <= GameWorld::kMaxDt / GameUi::kLoadingSeconds + 1e-4f);
    CHECK(f.ui.top() == ScreenId::Loading);
}

TEST_CASE("settings apply the preset live and keep the ui scale") {
    Fixture f;
    f.ui.openSettings();
    f.run(0.5);
    REQUIRE(f.ui.top() == ScreenId::Settings);
    SettingsScreen& s = *f.ui.settingsScreen();
    s.uiScale().setValue(1.25f);
    s.uiScale().changed.emit(1.25f);
    CHECK(f.ctx.userScale() == doctest::Approx(1.25f));
    s.preset().setSelected(1);
    s.preset().changed.emit(1);
    CHECK(f.ctx.scalePreset().name == wb::presets::tv().name);
    CHECK(s.uiScale().value() == doctest::Approx(1.25f));
    CHECK(f.ctx.userScale() == doctest::Approx(1.25f * wb::presets::tv().scale));
    // Reopening shows the stored values.
    f.press(GamepadButton::B);
    f.ui.openSettings();
    f.run(0.5);
    CHECK(f.ui.settingsScreen()->preset().selected() == 1u);
    CHECK(f.ui.settingsScreen()->uiScale().value() == doctest::Approx(1.25f));
    // LB and RB switch the tabs.
    wb::TabView& tabs = f.ui.settingsScreen()->tabs();
    f.press(GamepadButton::RightShoulder);
    CHECK(tabs.current() == std::optional<std::size_t>{1});
    f.press(GamepadButton::LeftShoulder);
    CHECK(tabs.current() == std::optional<std::size_t>{0});
    CHECK_FALSE(f.ui.settingsScreen()->fullscreenAvailable());
}

namespace {

// A platform with window states only: it records the fullscreen requests and applies none (the
// test reports the window's state itself, as the system would).
struct StatesPlatform final : wb::PlatformBackend {
    std::vector<bool> fullscreenRequests;
    bool supportsMultipleWindows() const override { return false; }
    void createWindow(wb::WindowId, const wb::WindowDesc&) override {}
    void destroyWindow(wb::WindowId) override {}
    void setWindowRect(wb::WindowId, wb::Rect) override {}
    void setWindowTitle(wb::WindowId, std::string_view) override {}
    void setClipboardText(std::string_view) override {}
    std::string clipboardText() override { return {}; }
    void setCursor(Cursor) override {}
    wb::PlatformCapabilities capabilities() const override {
        wb::PlatformCapabilities c;
        c.windowStates = true;
        return c;
    }
    bool refuse = false;
    bool setWindowFullscreen(wb::WindowId, bool on) override {
        fullscreenRequests.push_back(on);
        return !refuse;
    }
};

}  // namespace

TEST_CASE("the Fullscreen setting switches the window and follows its real state") {
    StatesPlatform platform;  // outlives the Context
    Fixture f;
    f.ctx.setPlatform(&platform);
    f.ui.openSettings();
    f.run(0.5);
    REQUIRE(f.ui.top() == ScreenId::Settings);
    SettingsScreen& s = *f.ui.settingsScreen();
    CHECK(s.fullscreenAvailable());
    CHECK_FALSE(s.fullscreen().checked());
    s.fullscreen().setChecked(true);
    s.fullscreen().toggled.emit(true);  // as a click does
    CHECK(platform.fullscreenRequests == std::vector<bool>{true});
    // The system applies it: the box stays, and nothing is asked again.
    f.win.applyState(wb::WindowState::Fullscreen);
    CHECK(s.fullscreen().checked());
    // The user leaves fullscreen with the system's own controls: the box follows.
    f.win.applyState(wb::WindowState::Normal);
    CHECK_FALSE(s.fullscreen().checked());
    CHECK(platform.fullscreenRequests == std::vector<bool>{true});
    // Reopened, the screen shows the window's state.
    f.win.applyState(wb::WindowState::Fullscreen);
    f.press(GamepadButton::B);
    f.ui.openSettings();
    f.run(0.5);
    CHECK(f.ui.settingsScreen()->fullscreen().checked());
}

TEST_CASE("the Fullscreen setting shows the window again when the system refuses") {
    StatesPlatform platform;  // outlives the Context
    platform.refuse = true;
    Fixture f;
    f.ctx.setPlatform(&platform);
    f.ui.openSettings();
    f.run(0.5);
    REQUIRE(f.ui.top() == ScreenId::Settings);
    SettingsScreen& s = *f.ui.settingsScreen();
    s.fullscreen().setChecked(true);
    s.fullscreen().toggled.emit(true);  // as a click does
    CHECK(platform.fullscreenRequests == std::vector<bool>{true});
    CHECK_FALSE(s.fullscreen().checked());
}

TEST_CASE("the pause menu blurs the scene around a translucent card") {
    Fixture f;
    f.toHud();
    f.press(GamepadButton::Start);
    REQUIRE(f.ui.pause());
    PauseMenu& pause = *f.ui.pause();
    f.run(0.5);  // the card's pop-in has finished
    // The card is a smaller panel centred over the scrim, and lets the scene through.
    const wb::Rect card = pause.card().windowTransform().mapBounds(pause.card().bounds());
    const wb::Size win = f.win.layoutSize();
    CHECK(card.w < win.w * 0.6f);
    CHECK(card.h < win.h * 0.8f);
    CHECK(std::fabs(card.x + card.w * 0.5f - win.w * 0.5f) < 1.f);
    CHECK(pause.card().style().skinTint.a < 255);

    // The paint output: the scrim's backdrop covers the window, and nothing opaque is drawn over
    // it outside the card (a point left of the card, at its vertical centre).
    const wb::DrawList& dl = f.ctx.paintWindow(f.win);
    const float dpi = f.win.dpiScale();
    const wb::Vec2 probe{(card.x * 0.5f) * dpi, (card.y + card.h * 0.5f) * dpi};
    REQUIRE(probe.x > 4.f);
    std::size_t backdropAt = dl.commands.size();
    for (std::size_t i = 0; i < dl.commands.size(); ++i) {
        if (dl.commands[i].effect != wb::Effect::Backdrop) continue;
        const wb::Rect r = dl.layers[dl.commands[i].ref - 1].fx.backdropRect;
        if (r.w >= win.w * dpi - 1.f && r.h >= win.h * dpi - 1.f) {
            backdropAt = i;
            break;
        }
    }
    REQUIRE(backdropAt < dl.commands.size());
    const auto covers = [&](const wb::Vertex& a, const wb::Vertex& b, const wb::Vertex& c) {
        const auto side = [&](const wb::Vertex& p, const wb::Vertex& q) {
            return (q.pos.x - p.pos.x) * (probe.y - p.pos.y) - (q.pos.y - p.pos.y) * (probe.x - p.pos.x);
        };
        const float d0 = side(a, b), d1 = side(b, c), d2 = side(c, a);
        return (d0 >= 0 && d1 >= 0 && d2 >= 0) || (d0 <= 0 && d1 <= 0 && d2 <= 0);
    };
    int opaqueOver = 0;
    for (std::size_t i = backdropAt + 1; i < dl.commands.size(); ++i) {
        const wb::DrawCmd& cmd = dl.commands[i];
        if (cmd.layer != 0 || cmd.effect == wb::Effect::Backdrop) continue;
        if (probe.x < cmd.clip.x || probe.y < cmd.clip.y || probe.x > cmd.clip.x + cmd.clip.w ||
            probe.y > cmd.clip.y + cmd.clip.h)
            continue;
        for (std::uint32_t k = cmd.indexOffset; k + 2 < cmd.indexOffset + cmd.indexCount; k += 3) {
            const wb::Vertex& a = dl.vertices[dl.indices[k]];
            const wb::Vertex& b = dl.vertices[dl.indices[k + 1]];
            const wb::Vertex& c = dl.vertices[dl.indices[k + 2]];
            const std::uint32_t alpha = a.color >> 24;
            if (alpha >= 128 && covers(a, b, c)) ++opaqueOver;
        }
    }
    CHECK(opaqueOver == 0);
}

TEST_CASE("the menu screens get their theme panels") {
    Fixture f;
    // The pause menu: Panel.pause's BackdropBlur.
    f.toHud();
    f.press(GamepadButton::Start);
    REQUIRE(f.ui.pause());
    CHECK(f.ui.pause()->typeName() == "Panel");
    CHECK(f.ui.pause()->style().effects.backdrop.has_value());
    // Settings (from the pause menu) and, back on the main menu, the lobby: Panel.panel's skin.
    f.ui.openSettings();
    f.run(0.5);
    REQUIRE(f.ui.settingsScreen());
    CHECK(f.ui.settingsScreen()->style().skin.has_value());
    f.press(GamepadButton::B);
    f.ui.quitToMenu();
    f.run(0.6);
    f.ui.openLobby();
    f.run(0.5);
    REQUIRE(f.ui.lobby());
    CHECK(f.ui.lobby()->style().skin.has_value());
    // The loading screen too.
    f.press(GamepadButton::B);
    f.ui.play();
    f.step(1.0 / 60);
    REQUIRE(f.ui.loading());
    CHECK(f.ui.loading()->style().skin.has_value());
}

// Batch 9: the pause menu is a translucent, pausing screen over the HUD.
TEST_CASE("under pause the hud stays painted and frozen while the menu fades in") {
    Fixture f;
    f.toHud();
    REQUIRE(f.ui.top() == ScreenId::Hud);
    HudScreen& hud = *f.ui.hud();
    CHECK(hud.effectiveTimeScale() == 1.f);
    f.ui.openPause();
    f.step(1.0 / 60);
    REQUIRE(f.ui.top() == ScreenId::Pause);
    PauseMenu& pause = *f.ui.pause();
    // The menu's fade runs, over a HUD that is shown and laid out but frozen.
    CHECK(pause.opacity() > 0.f);
    CHECK(pause.opacity() < 1.f);
    CHECK(hud.visible());
    CHECK(hud.bounds().w > 0);
    CHECK(hud.effectiveTimeScale() == 0.f);
    // The focus is the menu's, not the HUD's, and the HUD is no longer the modal.
    CHECK(within(f.win.focusedWidget(), pause));
    CHECK(f.win.modal() != static_cast<wb::Widget*>(&hud));
    f.run(0.5);
    CHECK(pause.opacity() == doctest::Approx(1.f));
    CHECK(hud.visible());
    CHECK(hud.effectiveTimeScale() == 0.f);
    // Resume: the HUD runs again and is the modal again.
    f.press(GamepadButton::A);
    REQUIRE(f.ui.top() == ScreenId::Hud);
    CHECK(hud.effectiveTimeScale() == 1.f);
    CHECK(f.win.modal() == static_cast<wb::Widget*>(&hud));
    CHECK(f.ui.gameInputActive());
}

TEST_CASE("the hud replaces the loading screen on the stack") {
    Fixture f;
    CHECK(f.ui.stack().depth() == 1);
    f.ui.play();
    f.run(0.1);
    REQUIRE(f.ui.top() == ScreenId::Loading);
    CHECK(f.ui.stack().depth() == 2);
    f.load();
    REQUIRE(f.ui.top() == ScreenId::Hud);
    CHECK(f.ui.loading() == nullptr);
    CHECK(f.ui.stack().depth() == 2);  // main and the HUD
    // Pause and quit: straight back to the menu.
    f.ui.openPause();
    f.run(0.5);
    CHECK(f.ui.stack().depth() == 3);
    f.ui.quitToMenu();
    f.run(0.5);
    CHECK(f.ui.top() == ScreenId::MainMenu);
    CHECK(f.ui.stack().depth() == 1);
}

TEST_CASE("a pull down on the lobby list refreshes it once") {
    Fixture f;
    f.ui.openLobby();
    f.run(0.5);
    REQUIRE(f.ui.top() == ScreenId::Lobby);
    LobbyScreen& lobby = *f.ui.lobby();
    wb::ItemView& list = lobby.table().body();
    CHECK(list.pullToRefresh());
    CHECK(list.scrollOffset().y == 0.f);
    int refreshes = 0;
    wb::ScopedConnection counted = list.refreshRequested.connect([&] { ++refreshes; });
    const int pingBefore = lobby.shownRow(0).ping;
    const wb::Rect r = list.mapRectToWindow(list.bounds());
    const wb::Vec2 start{r.x + r.w * 0.5f, r.y + 20};
    const auto touch = [&](wb::PointerAction a, wb::Vec2 p) {
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{a, wb::PointerType::Touch, p, 0, 7});
        f.step(1.0 / 60);
    };
    touch(wb::PointerAction::Down, start);
    for (float dy = 20; dy <= 120; dy += 20) touch(wb::PointerAction::Move, {start.x, start.y + dy});
    f.run(0.2);  // the finger rests: no fling
    touch(wb::PointerAction::Up, {start.x, start.y + 120});
    f.run(0.5);
    CHECK(refreshes == 1);
    CHECK_FALSE(list.refreshing());  // the rebuilt list ended it
    CHECK(lobby.shownRow(0).ping != pingBefore);
    CHECK(lobby.shownCount() == 40);
}

TEST_CASE("a keyboard walk of the main menu gives focus moves, an activation and the screen's open") {
    Fixture f;
    MainMenu& menu = *f.ui.mainMenu();
    REQUIRE(menu.play().hasFocus());
    std::vector<std::pair<wb::UiFeedback, const wb::Widget*>> heard;
    wb::ScopedConnection listen =
        f.ctx.feedback.connect([&](wb::UiFeedback fb, wb::Widget* w) { heard.emplace_back(fb, w); });
    f.key(wb::Key::Down);
    f.key(wb::Key::Down);
    REQUIRE(menu.settings().hasFocus());
    f.key(wb::Key::Enter);
    REQUIRE(f.ui.top() == ScreenId::Settings);
    using wb::UiFeedback;
    const std::vector<std::pair<UiFeedback, const wb::Widget*>> want{
        {UiFeedback::FocusMove, &menu.lobby()},
        {UiFeedback::FocusMove, &menu.settings()},
        {UiFeedback::Activate, &menu.settings()},
        {UiFeedback::Open, f.ui.settingsScreen()},
    };
    REQUIRE(heard.size() == want.size());
    for (std::size_t i = 0; i < want.size(); ++i) {
        INFO("feedback ", i);
        CHECK(heard[i].first == want[i].first);
        CHECK(heard[i].second == want[i].second);
    }
}
