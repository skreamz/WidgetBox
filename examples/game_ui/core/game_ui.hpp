#pragma once

#include <memory>
#include <optional>
#include <string_view>

#include "core/lobby.hpp"
#include "core/screens/settings_screen.hpp"
#include "core/textures.hpp"
#include "core/world.hpp"
#include "widgetbox/command.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/screen_stack.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/theme_file.hpp"

namespace game {

class MainMenu;
class LobbyScreen;
class LoadingScreen;
class HudScreen;
class PauseMenu;

enum class ScreenId { MainMenu, Lobby, Settings, Loading, Hud, Pause, Inventory };

struct GameUiOptions {
    // The .wbtheme's source; empty keeps the default theme (the tests that do not look at styling).
    std::string_view themeText;
    bool tour = false;
};

// The game's whole UI: it creates the textures once, applies the theme, owns the ScreenStack and
// moves between the menus, the loading screen and the HUD.
//
//   Main -> Play -> Loading (1 s of game time) -> HUD
//   Main -> Lobby -> Join -> Loading -> HUD
//   HUD -> Start or Escape -> Pause -> Resume (pops), Settings (pushes), Quit to menu
//   (popTo(main) and world.reset()).   Main -> Quit sets finished().
//
// The world is ticked only while gameInputActive().
class GameUi {
public:
    GameUi(wb::Context& ctx, wb::Window& main, GameWorld& world, const GameUiOptions& opts);
    ~GameUi();
    GameUi(const GameUi&) = delete;
    GameUi& operator=(const GameUi&) = delete;

    // dt is clamped to GameWorld::kMaxDt (a resume after the app was in the background cannot
    // jump the clock). Ticks the loading bar, and the world while gameInputActive().
    void update(float dt);
    ScreenId top() const;
    // The game reads input only while the HUD is the top screen.
    bool gameInputActive() const;
    wb::Window* terminalWindow() { return nullptr; }  // Task 8
    bool routeTerminalPointer(std::optional<wb::Vec2> uv, bool down, bool up);

    void play();
    void quitToMenu();
    void openPause();
    void openSettings();
    void openLobby();

    int exitCode() const { return exitCode_; }
    bool finished() const { return finished_; }
    bool tour() const { return tour_; }
    wb::Signal<ScreenId> screenChanged;

    // The screens that exist now (null otherwise).
    wb::ScreenStack& stack() { return *stack_; }
    MainMenu* mainMenu() { return main_; }
    LobbyScreen* lobby() { return lobby_; }
    SettingsScreen* settingsScreen() { return settings_; }
    LoadingScreen* loading() { return loading_; }
    HudScreen* hud() { return hud_; }
    PauseMenu* pause() { return pause_; }
    const UiSettings& settings() const { return uiSettings_; }
    GameWorld& world() { return world_; }
    const GameTextures& textures() const { return textures_; }

    static constexpr float kLoadingSeconds = 1.f;

private:
    void onPushed(wb::Widget& screen);
    void onPopped(wb::Widget& screen);
    void noteTop();
    void syncStack();
    void startLoading(std::string_view subject);
    void resume();

    wb::Context& ctx_;
    wb::Window& window_;
    GameWorld& world_;
    bool tour_;
    GameTextures textures_;
    std::unique_ptr<wb::ThemeFile> theme_;
    LobbyModel lobbyModel_;
    UiSettings uiSettings_;
    PlayerInput input_{};

    wb::Widget* page_ = nullptr;
    wb::ScreenStack* stack_ = nullptr;
    MainMenu* main_ = nullptr;
    LobbyScreen* lobby_ = nullptr;
    SettingsScreen* settings_ = nullptr;
    LoadingScreen* loading_ = nullptr;
    HudScreen* hud_ = nullptr;
    PauseMenu* pause_ = nullptr;

    ScreenId lastTop_ = ScreenId::MainMenu;
    float loadSeconds_ = 0;
    bool finished_ = false;
    int exitCode_ = 0;
    wb::ScopedConnection pushedConn_, poppedConn_, pageGone_;
    wb::KeyBinding escapeBinding_, startBinding_;
};

}  // namespace game
