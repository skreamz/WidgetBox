#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/controls.hpp"
#include "core/lobby.hpp"
#include "core/screens/inventory_screen.hpp"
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
class ChatPanel;

enum class ScreenId { MainMenu, Lobby, Settings, Loading, Hud, Pause, Inventory };

struct GameUiOptions {
    // The theme, for a Context without wb::App: the tests' here, and a game with its own engine. The
    // program has an App and calls App::loadTheme instead, so it leaves all three empty, which keeps
    // the Context's theme.
    // themeText is the .wbtheme's source, parsed once, reporting through themeFile.onDiagnostics.
    std::string_view themeText{};
    // Instead of themeText: the .wbtheme file a ThemeFile loads with themeFile's options. With
    // themeFile.watch saving that file reloads the theme.
    std::string themePath{};
    wb::ThemeFileOptions themeFile{};
    bool tour = false;
};

// Which pointer a ray event comes from: the mouse, or a finger by the platform's id for it.
struct TerminalPointer {
    bool finger = false;
    std::uint64_t id = 0;
    friend bool operator==(const TerminalPointer&, const TerminalPointer&) = default;
};

// The game's whole UI: it creates the textures once, applies the theme, owns the ScreenStack and
// moves between the menus, the loading screen and the HUD. The menus follow the system text size
// (Android font scale, iOS Dynamic Type) where the platform does; the HUD, laid out for fixed
// glyphs as games often are, keeps its own (HudScreen sets Widget::setFixedTextSize).
//
//   Main -> Play -> Loading (1 s of game time) -> HUD (it replaces the loading screen)
//   Main -> Lobby -> Join -> Loading -> HUD
//   HUD -> Start or Escape -> Pause -> Resume (pops), Settings (pushes), Quit to menu
//   (popTo(main) and world.reset()).   Main -> Quit sets finished().
//   The pause menu is translucent and pauses below it (ScreenOptions): the HUD stays painted
//   under it, frozen, and it fades in and out; every other screen slides.
//   HUD or Pause -> Back (View) or I -> Inventory (B pops).
//
// Input ownership: the game reads input only while gameInputActive(): the HUD is the top screen,
// the chat is closed and the terminal does not have the focus. Then the HUD is the main window's
// modal (so nothing is focused and the D-pad moves no invisible focus); it tests the keys and the
// mouse with the player's bindings (controls()) and holds them and the sticks. Five actions are
// also commands (command(Action)), for the pad's buttons, scoped to the HUD while one exists; the
// defaults of the two:
//   Pause      Start, Escape       Inventory  Back, I       (the pad's with the chat open too)
//   Chat       Y, T                Use        X, E          (Use within HudScreen::kTerminalReach)
//   Fire       RT (and the touch Fire button), the left mouse button
//   W, A, S and D walk, the left and right arrows turn, the right mouse button looks around,
//   Space jumps, the left Ctrl key sprints
// Escape (and Key::Back, Android's back button) pauses whatever Pause is bound to, so there is
// always a way out of the game; the HUD does not pop.
// A command's updater disables it when it does not apply, so its key or button passes on. The
// settings screen rebinds all of them (KeyBindingButton, BindingButton). A shot fired
// while a pad is the input family rumbles the active pad (Context::rumble on activeGamepad()).
// Otherwise the UI navigates as usual. The world is ticked while the HUD is the top screen (with
// no input while the chat is open or the terminal is focused); the chat's bots post every
// kBotSeconds of that time.
class GameUi {
public:
    GameUi(wb::Context& ctx, wb::Window& main, GameWorld& world, const GameUiOptions& opts);
    ~GameUi();
    GameUi(const GameUi&) = delete;
    GameUi& operator=(const GameUi&) = delete;

    // dt is clamped to GameWorld::kMaxDt (a resume after the app was in the background cannot
    // jump the clock). Ticks the loading bar; while the HUD is the top screen, builds the input
    // (empty unless gameInputActive()), ticks the world, syncs the HUD and runs the chat's fade
    // and bots.
    void update(float dt);
    ScreenId top() const;
    // The game reads input only while the HUD is the top screen, the chat is closed and the
    // terminal is not focused.
    bool gameInputActive() const;
    // The terminal's window while the HUD exists (the program draws it on the terminal quad).
    wb::Window* terminalWindow();
    // The program's ray input on the terminal: `uv` where the ray meets it (nullopt: a miss),
    // whether the primary button (or `pointer`'s finger) went down or up with this event, or
    // neither (a motion). A press on the terminal focuses it. The terminal holds one press at a
    // time, by the pointer that made it. True when the terminal took the event (the program does
    // not pass it on to the main window): a press whose ray hits, and that press's motion and release
    // (wherever they are). Everything else is the main window's: a press that misses, the
    // release and motion of a press the terminal did not take (a held fire button, the touch
    // stick), and any other pointer's event while the terminal holds a press. The mouse's motion
    // with no press held still moves the terminal's hover. Only while the HUD is the top screen.
    // `windowPoint` (layout units), when given, is where the event is on the main window: over a
    // HUD control (HudScreen::controlAt: the touch controls, the open chat) the event is a miss
    // for the terminal, so the control gets it.
    bool routeTerminalPointer(std::optional<wb::Vec2> uv, bool down, bool up,
                              std::optional<wb::Vec2> windowPoint = std::nullopt, TerminalPointer pointer = {});

    void play();
    void quitToMenu();
    void openPause();
    void openSettings();
    void openLobby();
    void openInventory();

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
    InventoryScreen* inventory() { return inventory_; }
    ChatPanel* chat();
    // The action's command (its id is "game.<action>"; it lives as long as the GameUi).
    wb::Command& command(Action a) { return *commands_[static_cast<std::size_t>(a)]; }
    // The actions' keys and mouse buttons (they live as long as the GameUi).
    Controls& controls() { return controls_; }
    Inventory& items() { return items_; }
    // The input the last update() gave the world.
    const PlayerInput& input() const { return input_; }
    const UiSettings& settings() const { return uiSettings_; }
    GameWorld& world() { return world_; }
    const GameTextures& textures() const { return textures_; }
    // The theme's last parse diagnostics (empty without a theme), for the program to log.
    std::span<const wb::ThemeDiagnostic> themeDiagnostics() const;

    static constexpr float kLoadingSeconds = 1.f;
    static constexpr float kBotSeconds = 4.f;
    // A pad's fire command holds the trigger this long (one shot: the weapon's interval is 0.15 s).
    static constexpr float kFirePulseSeconds = 0.1f;
    // A shot's rumble on the active pad: the low and high motors' strengths, and its length.
    static constexpr float kShotRumbleLow = 0.15f, kShotRumbleHigh = 0.45f;
    static constexpr double kShotRumbleSeconds = 0.08;

private:
    void onPushed(wb::Widget& screen);
    void onPopped(wb::Widget& screen);
    void noteTop();
    // Back pops, except from the HUD and the loading screen.
    bool backPops() const;
    void startLoading(std::string_view subject);
    void resume();
    void bindHud(HudScreen& screen);
    void addCommands();
    // Whether the action may run now (the commands' updater).
    bool actionApplies(Action a) const;
    // Updates and triggers the action's command (its key, the touch Fire button).
    bool runAction(Action a);
    // The HUD is the window's modal exactly while it is the top screen.
    void syncModal();
    // Before a screen goes over the HUD: the chat closes, the terminal leaves, the held input is
    // dropped and the modal goes, so the new screen can take the focus (the HUD stays shown,
    // and so modal, under the translucent pause menu unless it is popped).
    void leaveHud();
    void postBots(float dt);

    wb::Context& ctx_;
    wb::Window& window_;
    GameWorld& world_;
    bool tour_;
    GameTextures textures_;
    std::unique_ptr<wb::ThemeFile> theme_;
    LobbyModel lobbyModel_;
    UiSettings uiSettings_;
    Controls controls_;
    PlayerInput input_{};
    Inventory items_;

    wb::Widget* page_ = nullptr;
    wb::ScreenStack* stack_ = nullptr;
    MainMenu* main_ = nullptr;
    LobbyScreen* lobby_ = nullptr;
    SettingsScreen* settings_ = nullptr;
    LoadingScreen* loading_ = nullptr;
    HudScreen* hud_ = nullptr;
    PauseMenu* pause_ = nullptr;
    InventoryScreen* inventory_ = nullptr;

    ScreenId lastTop_ = ScreenId::MainMenu;
    float loadSeconds_ = 0;
    bool finished_ = false;
    int exitCode_ = 0;
    float firePulse_ = 0;
    float botClock_ = 0;
    std::size_t botLine_ = 0;
    std::optional<TerminalPointer> terminalPress_;  // the pointer whose press the terminal took
    wb::ScopedConnection pushedConn_, poppedConn_, pageGone_;
    std::array<wb::Command*, kActions.size()> commands_{};
    wb::KeyBinding backKey_;  // Key::Back pauses too (a command has one shortcut)
    std::vector<wb::ScopedConnection> hudConns_;  // the HUD and its prompts follow the bindings
};

}  // namespace game
