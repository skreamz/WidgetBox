#pragma once
// The game UI program's options and its run on wb::App. Only host/ touches SDL, SDL_GPU or Vulkan.
//
// Flags:
//   --headless     no GPU and no window: the UI is painted, nothing is drawn
//   --vulkan       on wb::vulkan; 77 without a device, or in a build without it
//   --tour         the scripted walkthrough (tour.cpp), logging one "game-tour <step>" per step
//   --frames <n>   stop after n frames
//   --exit         stop when the tour ends (without --tour: after --frames, default 120)
// The default is SDL's renderer. On iOS the flags come from the environment variable
// WB_GAME_UI_ARGS (split on spaces); on Android, from the intent extra wb_args.
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_video.h>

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

// The whole program on one wb::App; returns the process exit code. Without a GPU for SDL's renderer
// it goes on headless (or returns 77 under --exit); with --vulkan it returns 77 without a device.
// Either is 1 when the environment variable WB_REQUIRE_GPU is set.
int run(const Options& o);

// The window's first size, and the one the tour resizes it to.
inline constexpr int kWindowW = 1280, kWindowH = 720;
inline constexpr int kResizeW = 1100, kResizeH = 700;
// Android: HOME and the return, and the rotation, come from the device (tools/mobile/
// android_smoke.sh, mode game), never from the tour. The tour then holds at the HUD right after
// "game-tour hud" until one real background and foreground (its lifecycle step, which the script
// starts with HOME), and then until the window's next size change (its resized step: it logs
// "game-ui waiting-for-rotation pixels=<w>x<h>", and the script rotates away from that size), and
// goes on from there.
// While the app is in the background the App draws no frames, so the tour's script waits.
#if defined(__ANDROID__)
inline constexpr bool kDeviceLifecycle = true;
#else
inline constexpr bool kDeviceLifecycle = false;
#endif
// The most frames the tour waits at the HUD for the device's HOME and return, or for its rotation
// (about a minute at 60 frames a second; the smoke script's own marker timeout ends a run first).
inline constexpr int kDevicePatience = 3600;
// The game's fixed step for --exit runs, so a smoke run is the same on every machine.
inline constexpr float kFixedDt = 1.f / 60;
// The frames the CPU may be ahead of the GPU with --vulkan.
inline constexpr std::uint32_t kFramesInFlight = 2;

// The host's ray input: `point` on the main window's
// viewport (same units as `viewport`, origin top-left) becomes a camera ray, the terminal's uv
// where it meets the quad, and GameUi::routeTerminalPointer for `pointer`. True when the terminal
// took the event: the main window does not get it. `layout` is the main window's
// layoutSize(): a point over a HUD control (the touch controls, the open chat) is the UI's, so
// the terminal behind it does not take it.
bool routeTerminalRay(GameUi& ui, const GameWorld& world, wb::Vec2 point, wb::Size viewport, wb::Size layout, bool down,
                      bool up, TerminalPointer pointer = {});
// The App's event filter: the mouse's motion and left
// button, and each finger's down, motion, up and cancel (by its SDL finger id), go through
// routeTerminalRay with `window`'s size as the viewport. True when the terminal took the event.
bool routeTerminalEvent(GameUi& ui, const GameWorld& world, const SDL_Event& e, SDL_Window* window, wb::Size layout);

const char* screenName(ScreenId id);

}  // namespace game::host
