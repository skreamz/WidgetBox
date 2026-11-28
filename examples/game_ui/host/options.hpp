#pragma once
// The game UI program's options and its hosts. Only host/ touches SDL, SDL_GPU or Vulkan.
//
// Flags:
//   --headless     no GPU: the Context paints, nothing is drawn (host_headless.cpp)
//   --vulkan       the Vulkan host (Task 10); 77 without a device
//   --tour         the scripted walkthrough (tour.cpp), logging one "game-tour <step>" per step
//   --frames <n>   stop after n frames
//   --exit         stop when the tour ends (without --tour: after --frames, default 120)
// The default is the SDL3 host. On iOS the flags come from the environment variable
// WB_GAME_UI_ARGS (split on spaces); on Android, from the intent extra wb_args (Task 11).
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/game_ui.hpp"
#include "core/world.hpp"
#include "widgetbox/geometry.hpp"

namespace game::host {

struct Options {
    bool vulkan = false;
    bool headless = false;
    bool tour = false;
    bool exitAfter = false;
    // 0: no frame limit.
    std::uint64_t frames = 0;
};

// Throws std::runtime_error naming the bad argument.
Options parseOptions(const std::vector<std::string_view>& args);

// Each returns the process exit code. runSdl3 falls back to runHeadless when no SDL_GPU device
// can be created (or returns 77 under --exit); runVulkan returns 77 without a device.
int runSdl3(const Options& o);
int runHeadless(const Options& o);
int runVulkan(const Options& o);

// The window size every host starts with, and the one the tour resizes to (Review Focus 2).
inline constexpr int kWindowW = 1280, kWindowH = 720;
inline constexpr int kResizeW = 1100, kResizeH = 700;
// A fixed step for --exit runs, so a smoke run is the same on every machine.
inline constexpr float kFixedDt = 1.f / 60;

// The host's ray input (decisions, "Ray input to the terminal"): `point` on the main window's
// viewport (same units as `viewport`, origin top-left) becomes a camera ray, the terminal's uv
// where it meets the quad, and GameUi::routeTerminalPointer. True when the terminal took the
// event: the host does not pass it on to the main window. `layout` is the main window's
// layoutSize(): a point over a HUD control (the touch controls, the open chat) is the UI's, so
// the terminal behind it does not take it.
bool routeTerminalRay(GameUi& ui, const GameWorld& world, wb::Vec2 point, wb::Size viewport, wb::Size layout, bool down,
                      bool up);

// The theme's source, read through sdl3::readFile ("game_ui.wbtheme" beside the executable on the
// desktop, an APK asset or a bundle resource on phones); empty (logged) when it cannot be read.
std::string readTheme();
// Logs GameUi's theme diagnostics as "<file>:<line>:<col>: error|warning: <message>".
void logThemeDiagnostics(const GameUi& ui);

const char* screenName(ScreenId id);

}  // namespace game::host
