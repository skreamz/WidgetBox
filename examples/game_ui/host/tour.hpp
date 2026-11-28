#pragma once
// --tour: a scripted, frame-driven walkthrough of the game (decisions, "The tour"). It injects
// input through the queues the platform uses (Context::queueEvent and queueGamepadDevice), calls
// GameUi's public API where a step is not about input, checks what each step did and logs one
// line per step:
//   game-ui-ready renderer=<name>, game-tour menu, ... game-tour quit-to-menu
// A failed check logs "game-ui-check-failed <step> <why>" and ends the tour (failed()).
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "core/game_ui.hpp"
#include "core/world.hpp"
#include "widgetbox/context.hpp"

namespace game::host {

// What the tour needs from its host.
struct TourHost {
    wb::Context& ctx;
    wb::Window& main;
    GameUi& ui;
    GameWorld& world;
    const char* renderer;
    // A click at a point of the main window (layout units) through the host's ray input: the same
    // path a real mouse press takes (routeTerminalRay, then the window if the terminal did not
    // take it).
    std::function<void(wb::Vec2 point, bool down, bool up)> rayPointer{};
    // Hosts with a window: resize it (SDL_SetWindowSize), and report the window's size in pixels,
    // the scene image's size and how often the scene's size-dependent images were re-created.
    // Unset on the headless host: the tour then skips the resize step. On Android
    // (kDeviceLifecycle) the tour never calls resizeWindow: it waits for the rotation's size change.
    std::function<void(int w, int h)> resizeWindow{};
    std::function<wb::Size()> windowPixels{};
    std::function<wb::Size()> sceneImage{};
    std::function<std::uint64_t()> sceneRecreations{};
    // Hosts with a lifecycle. lifecycleBegin records the screen, the focus and the counts that
    // lifecycleCheck compares against; with `inject` it also sends a background then a foreground
    // event through the host's own lifecycle path, as a phone's HOME and return do in one event
    // pump (the desktop). Without it (Android, kDeviceLifecycle) the device's own HOME and return
    // come later; `resumes` counts the loop's resumes so the tour can wait for one.
    // lifecycleCheck then checks that the loop suspended and resumed once each, logged
    // "game-ui resumed screen=<s> focus=<w>" with the screen and focus of before, and left nothing
    // paused (returns why not, or ""). Unset: the tour skips the lifecycle step.
    std::function<void(bool inject)> lifecycleBegin{};
    std::function<std::string()> lifecycleCheck{};
    std::function<std::uint64_t()> resumes{};
    // Called after each step's line: the host's own checks for that step (the SDL3 host checks
    // that the pause menu's backdrop was captured, and logs its GPU counters). Returns why a check
    // failed, or "".
    std::function<std::string(const char* step)> onStep{};
};

class Tour {
public:
    explicit Tour(TourHost host);
    ~Tour();
    Tour(const Tour&) = delete;
    Tour& operator=(const Tour&) = delete;

    // Once per frame, before GameUi::update and Context::update.
    void frame();
    bool done() const;
    bool failed() const;

private:
    struct State;
    std::unique_ptr<State> s_;
};

}  // namespace game::host
