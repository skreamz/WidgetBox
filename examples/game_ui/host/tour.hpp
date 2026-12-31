#pragma once
// --tour: a scripted, frame-driven walkthrough of the game. It injects
// input through the queues the platform uses (Context::queueEvent and queueGamepadDevice), calls
// GameUi's public API where a step is not about input, checks what each step did and logs one
// line per step:
//   game-ui-ready renderer=<name>, game-tour menu, ... game-tour quit-to-menu
// A failed check logs "game-ui-check-failed <step> <why>" and ends the tour (failed()).
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "core/game_ui.hpp"
#include "core/world.hpp"
#include "widgetbox/context.hpp"

namespace game::host {

struct TerminalSample {
    std::uint64_t scenes = 0;
    bool sampled = false;
    std::optional<wb::Size> pixels{};  // the sampled texture's size, where the renderer tells it
};

struct SceneSizes {
    std::uint64_t sizes = 0;      // that the scene was prepared for
    std::uint64_t recreated = 0;  // its depth buffer
};

// What the tour needs from the program (run.cpp).
struct TourHost {
    wb::Context& ctx;
    wb::Window& main;
    GameUi& ui;
    GameWorld& world;
    const char* renderer;
    // A click at a point of the main window (layout units) through the program's ray input: the same
    // path a real mouse press takes (routeTerminalRay, then the window if the terminal did not
    // take it).
    std::function<void(wb::Vec2 point, bool down, bool up)> rayPointer{};
    // Runs that draw: the window's size in pixels, the last drawn scene's size, and the sizes the
    // scene had with the depth buffers made for them; the tour resizes the window (Window::setWindowSize).
    // Unset when headless: the tour then skips the resize step. On Android (kDeviceLifecycle) the
    // tour never resizes: it waits for the rotation's size change.
    std::function<wb::Size()> windowPixels{};
    std::function<wb::Size()> sceneImage{};
    std::function<SceneSizes()> sceneSizes{};
    // Runs that draw: the scenes drawn so far, and whether the last one sampled the terminal's
    // texture. Unset: the terminal step does not check it.
    std::function<TerminalSample()> terminalSample{};
    // Runs that draw. lifecycleBegin records the screen, the focus and the counts that
    // lifecycleCheck compares against; with `inject` it also sends a background then a foreground
    // event through SDL's queue, as a phone's HOME and return do in one event pump (the desktop).
    // Without it (Android, kDeviceLifecycle) the device's own HOME and return come later; `resumes`
    // counts the App's resumes so the tour can wait for one.
    // lifecycleCheck then checks that the App suspended and resumed once each, logged
    // "game-ui resumed screen=<s> focus=<w>" with the screen and focus of before, and left nothing
    // paused (returns why not, or ""). Unset: the tour skips the lifecycle step.
    std::function<void(bool inject)> lifecycleBegin{};
    std::function<std::string()> lifecycleCheck{};
    std::function<std::uint64_t()> resumes{};
    // Called after each step's line: the run's own checks for that step (that the pause menu's
    // backdrop was captured; it also logs the GPU counters). Returns why a check failed, or "".
    std::function<std::string(const char* step)> onStep{};
};

// The per-step frame counts (on a phone a rotation must settle). Each step logs
// "game-ui frames step=<s> drawn=<d> undrawn=<u> <what>=<n>": frames that reached the window, frames
// that did not (no swapchain image), and how many swapchain creations (or a proxy for them) the step
// saw. From the step after "resized" on, a step that drew fewer than half of its frames fails. So does
// one that made a swapchain just like the one before, when `remade` counts those (" remade=<n>" in the
// line): a turn of the phone, which may come at any time, makes one of another size or transform.
class DrawnFrames {
public:
    void frame(bool drew) { ++(drew ? drawn_ : undrawn_); }
    // Called from TourHost::onStep: logs the step's line and returns why it failed, or "".
    // `creations` and `remade` are running totals.
    std::string endStep(const char* step, std::uint64_t creations, const char* what,
                        std::optional<std::uint64_t> remade = std::nullopt);

private:
    std::uint64_t drawn_ = 0, undrawn_ = 0;
    std::uint64_t drawnBefore_ = 0, undrawnBefore_ = 0, creationsBefore_ = 0, remadeBefore_ = 0;
    bool settled_ = false;  // past the resized step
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
