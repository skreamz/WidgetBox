#include "gamepad_state.hpp"

#include <algorithm>
#include <bit>
#include <cmath>

namespace wb::detail {

namespace {

constexpr float kPress = 0.5f;
constexpr float kRelease = 0.35f;
constexpr double kMinInterval = 1.0 / 240.0;

// Direction indices follow the GamepadButton order: Up, Down, Left, Right.
GamepadButton dirButton(int d) { return static_cast<GamepadButton>(static_cast<int>(GamepadButton::DPadUp) + d); }
int buttonDir(GamepadButton b) {
    const int d = static_cast<int>(b) - static_cast<int>(GamepadButton::DPadUp);
    return d >= 0 && d < 4 ? d : -1;
}

// The stick's component along direction d (positive when pushed that way).
float along(int d, float x, float y) {
    switch (d) {
        case 0: return -y;
        case 1: return y;
        case 2: return -x;
        default: return x;
    }
}

// Pressed state with hysteresis.
bool hysteresis(bool down, float v) { return down ? v >= kRelease : v >= kPress; }

}  // namespace

GamepadState::Pad& GamepadState::pad(int id, WindowId window) {
    auto it = std::find_if(pads_.begin(), pads_.end(), [&](const Pad& p) { return p.id == id; });
    if (it == pads_.end()) {
        pads_.emplace_back();
        it = pads_.end() - 1;
        it->id = id;
    }
    it->window = window;
    return *it;
}

void GamepadState::press(Pad& p, int dir, double now) {
    p.hold |= 1u << dir;
    p.due[dir] = now + delay_;
}

bool GamepadState::noteButton(const GamepadEvent& e, WindowId window, double now) {
    const int d = buttonDir(e.button);
    if (d < 0 || e.repeat) return true;
    Pad& p = pad(e.gamepadId, window);
    const unsigned bit = 1u << d;
    const bool held = (p.hold & bit) != 0;
    if (e.down) {
        p.real |= bit;
        if (!held) press(p, d, now);
        return !held;
    }
    p.real &= ~bit;
    p.hold = p.real | p.synth;
    return (p.hold & bit) == 0;
}

void GamepadState::noteAxis(const GamepadAxisEvent& e, WindowId window) {
    Pad& p = pad(e.gamepadId, window);
    switch (e.axis) {
        case GamepadAxis::LeftX: p.x = e.value; break;
        case GamepadAxis::LeftY: p.y = e.value; break;
        case GamepadAxis::LeftTrigger: p.leftTrigger = e.value; break;
        case GamepadAxis::RightTrigger: p.rightTrigger = e.value; break;
        case GamepadAxis::RightX: p.rx = e.value; break;  // the right stick never navigates
        case GamepadAxis::RightY: p.ry = e.value; break;
    }
}

std::vector<std::pair<int, GamepadAxis>> GamepadState::heldAxes(float level) const {
    std::vector<std::pair<int, GamepadAxis>> out;
    for (const Pad& p : pads_) {
        const std::pair<GamepadAxis, float> axes[] = {{GamepadAxis::LeftX, p.x},          {GamepadAxis::LeftY, p.y},
                                                      {GamepadAxis::RightX, p.rx},        {GamepadAxis::RightY, p.ry},
                                                      {GamepadAxis::LeftTrigger, p.leftTrigger},
                                                      {GamepadAxis::RightTrigger, p.rightTrigger}};
        for (const auto& [a, v] : axes)
            if (std::fabs(v) >= level) out.emplace_back(p.id, a);
    }
    return out;
}

void GamepadState::neutralize(int gamepadId, GamepadAxis axis) {
    for (Pad& p : pads_) {
        if (p.id != gamepadId) continue;
        switch (axis) {
            case GamepadAxis::LeftX: p.x = 0; break;
            case GamepadAxis::LeftY: p.y = 0; break;
            case GamepadAxis::RightX: p.rx = 0; break;
            case GamepadAxis::RightY: p.ry = 0; break;
            case GamepadAxis::LeftTrigger: p.leftTrigger = 0; break;
            case GamepadAxis::RightTrigger: p.rightTrigger = 0; break;
        }
    }
}

void GamepadState::setRepeat(double delaySeconds, double intervalSeconds) {
    delay_ = std::isfinite(delaySeconds) && delaySeconds > 0 ? delaySeconds : 0;
    // A non-finite interval (NaN or infinite) counts as the minimum, as TouchButton::setRepeat.
    interval_ = std::isfinite(intervalSeconds) ? std::max(intervalSeconds, kMinInterval) : kMinInterval;
}

void GamepadState::poll(double now, Router& r) {
    // By index: a pad entry is never added or removed while events are routed, but a handler
    // may do anything else.
    for (std::size_t i = 0; i < pads_.size(); ++i) {
        const int id = pads_[i].id;
        // The stick: the dominant axis wins; the held direction needs the release level and to
        // stay dominant.
        int target = -1;
        {
            const Pad& p = pads_[i];
            const int cur = p.synth ? std::countr_zero(p.synth) : -1;
            if (cur >= 0 && hysteresis(true, along(cur, p.x, p.y)) &&
                std::fabs(along(cur, p.x, p.y)) >= std::fabs(cur < 2 ? p.x : p.y)) {
                target = cur;
            } else {
                const bool vertical = std::fabs(p.y) > std::fabs(p.x);
                const float v = vertical ? p.y : p.x;
                if (std::fabs(v) >= kPress) target = vertical ? (v < 0 ? 0 : 1) : (v < 0 ? 2 : 3);
            }
            if (cur == target) target = -2;  // unchanged
        }
        if (target != -2) {
            const unsigned old = pads_[i].synth;
            if (old) {
                const int d = std::countr_zero(old);
                pads_[i].synth = 0;
                pads_[i].hold = pads_[i].real;
                if (!(pads_[i].real & old)) r.route(pads_[i].window, GamepadEvent{dirButton(d), false, id});
            }
            if (target >= 0) {
                Pad& p = pads_[i];
                p.synth = 1u << target;
                if (!(p.hold & p.synth)) {
                    press(p, target, now);
                    r.route(p.window, GamepadEvent{dirButton(target), true, id});
                }
            }
        }
        for (int t = 0; t < 2; ++t) {
            Pad& p = pads_[i];
            bool& down = t == 0 ? p.leftDown : p.rightDown;
            const bool nowDown = hysteresis(down, t == 0 ? p.leftTrigger : p.rightTrigger);
            if (nowDown == down) continue;
            down = nowDown;
            r.route(p.window, GamepadEvent{t == 0 ? GamepadButton::LeftTrigger : GamepadButton::RightTrigger, nowDown, id});
        }
        // Repeat: one event per held direction per update.
        if (delay_ <= 0) continue;
        for (int d = 0; d < 4; ++d) {
            Pad& p = pads_[i];
            if (!(p.hold & (1u << d)) || p.due[d] > now) continue;
            p.due[d] += interval_;
            if (p.due[d] <= now) p.due[d] = now + interval_;  // a spike never bursts
            r.route(p.window, GamepadEvent{dirButton(d), true, id, true});
        }
    }
}

void GamepadState::release(int gamepadId, Router& r) {
    auto it = std::find_if(pads_.begin(), pads_.end(), [&](const Pad& p) { return p.id == gamepadId; });
    if (it == pads_.end()) return;
    const Pad p = *it;
    pads_.erase(it);
    for (int d = 0; d < 4; ++d)
        if (p.hold & (1u << d)) r.route(p.window, GamepadEvent{dirButton(d), false, gamepadId});
    if (p.leftDown) r.route(p.window, GamepadEvent{GamepadButton::LeftTrigger, false, gamepadId});
    if (p.rightDown) r.route(p.window, GamepadEvent{GamepadButton::RightTrigger, false, gamepadId});
}

}  // namespace wb::detail

namespace wb::detail {

InputFamily padTypeFamily(GamepadType t) {
    switch (t) {
        case GamepadType::Xbox: return InputFamily::Xbox;
        case GamepadType::PlayStation: return InputFamily::PlayStation;
        case GamepadType::Nintendo: return InputFamily::Nintendo;
        case GamepadType::Generic: break;
    }
    return InputFamily::Gamepad;
}

void GamepadState::forgetWindow(WindowId window) {
    for (Pad& p : pads_) {
        if (p.window != window) continue;
        const int id = p.id;
        p = Pad{};
        p.id = id;
        p.window = window;
    }
}

}  // namespace wb::detail
