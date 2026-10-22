// Standalone run mode: wb::App opens an SDL3 window and runs the loop. Includes no SDL header.
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include "widgetbox/context.hpp"
#include "widgetbox/geometry.hpp"

namespace wb {

namespace sdl3 {
class Platform;
class Renderer;
}  // namespace sdl3

// `headless` means no GPU renderer: the window and the loop run, frames are painted but not
// presented. `installText` installs wb::text (when it is built) as the font provider.
struct AppOptions {
    std::string title = "WidgetBox";
    Size size{960, 640};
    bool installText = true;
    bool headless = false;
    bool gpuDebug = false;
};

// The timeout for one blocking wait of the loop, in ms: 0 if a redraw is pending and a window is
// visible, otherwise ceil(max(0, nextTimerSeconds) * 1000) clamped to INT_MAX when a timer is
// pending, otherwise -1 (wait forever). A NaN timer counts as 0.
int waitTimeoutMs(bool needsRedraw, bool anyWindowVisible, std::optional<double> nextTimerSeconds);

// A Context with an SDL3 platform, a main window and (unless headless) an owning GPU renderer.
//
// Loop step, iterate(mayBlock):
//   1. Platform::syncWindows.
//   2. If mayBlock, wait for an event, up to waitTimeoutMs(needsRedraw, any window visible,
//      timeUntilNextTimer). A window not yet shown counts as visible; a minimized or hidden one
//      does not. The wait never consumes the event.
//   3. Drain every pending SDL event through Platform::processEvent. SDL_EVENT_QUIT calls quit(0).
//   4. Context::update with the real elapsed time.
//   5. Context::render if a redraw is needed. The main window is created hidden and shown after
//      the first rendered frame.
// Returns false once quit() has been called.
//
// Closing the main window calls quit(0); closing a detached window destroys it.
//
// Environment (smoke tests): WIDGETBOX_APP_HEADLESS=1 forces headless;
// WIDGETBOX_APP_SMOKE_ITERATIONS=N makes run() call iterate(false) N times and return 0.
//
// Initializes SDL (video and gamepad) and calls SDL_Quit on destruction, so it is meant to be the
// only SDL user in the process. UI thread only, except context().post().
class App {
public:
    // Throw std::runtime_error with SDL_GetError() if SDL, the window or (unless headless) the GPU
    // device or its claim of the window fails.
    explicit App(std::string title, Size size = {960, 640});
    explicit App(AppOptions options);
    // Teardown order: the Context, then the renderer, then the platform, then SDL_Quit.
    ~App();
    App(const App&) = delete;
    App& operator=(const App&) = delete;

    Context& context();
    Window& window();

    // while (iterate(true)) {}; returns the exit code given to quit().
    int run();
    bool iterate(bool mayBlock);
    // UI thread only; from other threads use context().post([&] { app.quit(); }).
    void quit(int exitCode = 0);

    sdl3::Platform& platform();
    // Null when headless.
    sdl3::Renderer* renderer();
    // Number of frames rendered (Context::render calls).
    std::uint64_t frameCount() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace wb
