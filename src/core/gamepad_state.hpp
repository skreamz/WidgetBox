// Held gamepad state: the left stick and the triggers synthesised into D-pad and trigger buttons,
// and the repeat of held D-pad directions. Owned by the Context, polled in Context::update.
#pragma once

#include <utility>
#include <vector>

#include "widgetbox/backend.hpp"
#include "widgetbox/event.hpp"

namespace wb::detail {

// The input family a pad type stands for (Generic: Gamepad).
InputFamily padTypeFamily(GamepadType t);

class GamepadState {
public:
    // Where synthesised events go. The Context routes them to the pad's window.
    struct Router {
        virtual void route(WindowId window, const GamepadEvent& e) = 0;

    protected:
        ~Router() = default;
    };

    // A real D-pad button about to be routed (a host repeat is ignored). Returns whether to route
    // it: only a new edge of the direction's hold (the first source to press, the last to
    // release), so a real and a stick press of one direction are one down and one up.
    bool noteButton(const GamepadEvent& e, WindowId window, double now);
    // An axis no widget consumed.
    void noteAxis(const GamepadAxisEvent& e, WindowId window);
    // Presses and releases of the stick and triggers, then at most one repeat per held direction.
    void poll(double now, Router& r);
    // One up for each held direction and trigger, then the pad is forgotten.
    void release(int gamepadId, Router& r);
    void setRepeat(double delaySeconds, double intervalSeconds);
    // Each pad axis (the sticks and triggers, as last noted) at `level` or more.
    std::vector<std::pair<int, GamepadAxis>> heldAxes(float level) const;
    // The axis reads centred from now on (an input capture swallows it): the next poll releases
    // a direction or trigger it held, with its up, and nothing repeats.
    void neutralize(int gamepadId, GamepadAxis axis);
    // A window is going: every pad whose events went to it (the virtual pad, kVirtualGamepadId,
    // and real pads) forgets its stick, triggers and directions silently, so no synthesised
    // press, release or repeat reaches another window. A real pad's next event starts afresh in
    // the window it is queued to.
    void forgetWindow(WindowId window);

private:
    struct Pad {
        int id = 0;
        WindowId window{};
        float x = 0, y = 0, leftTrigger = 0, rightTrigger = 0;
        float rx = 0, ry = 0;  // the right stick: never navigates, kept for heldAxes
        unsigned real = 0;   // D-pad directions held by real events
        unsigned synth = 0;  // ... by the stick
        unsigned hold = 0;   // real | synth: one hold per direction
        bool leftDown = false, rightDown = false;
        double due[4] = {0, 0, 0, 0};
    };
    Pad& pad(int id, WindowId window);
    void press(Pad& p, int dir, double now);

    std::vector<Pad> pads_;
    double delay_ = 0.4;
    double interval_ = 0.1;
};

}  // namespace wb::detail
