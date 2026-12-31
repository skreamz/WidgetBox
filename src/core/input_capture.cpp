// Input capture for remapping (Context::captureNextInput) and the pad button names.
#include "widgetbox/input_capture.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <utility>

#include "gamepad_state.hpp"
#include "widgetbox/context.hpp"

namespace wb {

namespace {

// In GamepadButton order.
constexpr std::array<std::string_view, 19> kButtonNames = {
    "A", "B", "X", "Y", "DPadUp", "DPadDown", "DPadLeft", "DPadRight", "Start", "Back",
    "LeftShoulder", "RightShoulder", "LeftStick", "RightStick", "Guide", "Misc", "Touchpad",
    "LeftTrigger", "RightTrigger"};
static_assert(kButtonNames.size() == static_cast<std::size_t>(GamepadButton::RightTrigger) + 1);

constexpr float kTake = 0.5f;      // a stick or trigger is taken past this
constexpr float kRelease = 0.35f;  // and swallowed until it falls below this

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

// Whether name, without hyphens and ignoring case, spells want.
bool spells(std::string_view name, std::string_view want) {
    std::size_t j = 0;
    for (char c : name) {
        if (c == '-') continue;
        if (j == want.size() || lower(c) != lower(want[j])) return false;
        ++j;
    }
    return j == want.size();
}

bool isTrigger(GamepadAxis a) { return a == GamepadAxis::LeftTrigger || a == GamepadAxis::RightTrigger; }

}  // namespace

std::optional<GamepadButton> CapturedInput::button() const {
    if (const auto* b = std::get_if<GamepadButton>(&input)) return *b;
    if (const auto* a = std::get_if<GamepadAxis>(&input)) {
        if (*a == GamepadAxis::LeftTrigger) return GamepadButton::LeftTrigger;
        if (*a == GamepadAxis::RightTrigger) return GamepadButton::RightTrigger;
    }
    return std::nullopt;
}

std::string_view gamepadButtonName(GamepadButton b) {
    const auto i = static_cast<std::size_t>(b);
    return i < kButtonNames.size() ? kButtonNames[i] : std::string_view{};
}

std::optional<GamepadButton> parseGamepadButton(std::string_view name) {
    for (std::size_t i = 0; i < kButtonNames.size(); ++i)
        if (spells(name, kButtonNames[i])) return static_cast<GamepadButton>(i);
    return std::nullopt;
}

void Context::captureNextInput(InputCaptureOptions options, std::function<void(const CapturedInput&)> done) {
    startCapture(nullptr, options, std::move(done));
}

void Context::captureNextInput(Widget& owner, InputCaptureOptions options,
                               std::function<void(const CapturedInput&)> done) {
    if (owner.context() != this || tearingDown_) {
        if (done) {
            DispatchGuard guard(*this);
            done(CapturedInput{});
        }
        return;
    }
    startCapture(&owner, options, std::move(done));
}

void Context::startCapture(const Widget* owner, const InputCaptureOptions& options,
                           std::function<void(const CapturedInput&)> done) {
    const double t = options.timeoutSeconds;
    const double deadline = std::isfinite(t) && t > 0 ? comingTime() + t : 0;
    std::optional<InputCapture> old = std::exchange(capture_, InputCapture{options, std::move(done), deadline, owner});
    // A stick or trigger of a kind it takes that is already held is not taken on its jitter:
    // it is swallowed until it lets go, and the gamepad state lets go of it now (no held
    // direction keeps repeating, no trigger stays down).
    if (options.sticks || options.triggers) {
        for (const auto& [pad, axis] : gamepadState_->heldAxes(kRelease)) {
            if (isTrigger(axis) ? !options.triggers : !options.sticks) continue;
            const CaptureSwallow s{CaptureSwallow::Kind::Axis, pad, static_cast<int>(axis)};
            if (std::find(captureSwallow_.begin(), captureSwallow_.end(), s) == captureSwallow_.end())
                captureSwallow_.push_back(s);
            gamepadState_->neutralize(pad, axis);
        }
    }
    // The replaced capture is told after the new one is in place, so its done may start another.
    if (old && old->done) {
        DispatchGuard guard(*this);
        old->done(CapturedInput{});
    }
}

void Context::cancelInputCapture() {
    if (!capture_) return;
    if (tearingDown_) {  // a widget going with the Context: no callback
        capture_.reset();
        return;
    }
    finishCapture(CapturedInput{});
}

void Context::finishCapture(const CapturedInput& r) {
    std::optional<InputCapture> c = std::exchange(capture_, std::nullopt);
    if (!c || !c->done) return;
    DispatchGuard guard(*this);
    c->done(r);
}

void Context::checkCaptureTimeout() {
    if (capture_ && capture_->deadline > 0 && time_ >= capture_->deadline) finishCapture(CapturedInput{});
}

void Context::swallowRepeats(Key key) {
    const CaptureSwallow s{CaptureSwallow::Kind::KeyRepeat, 0, static_cast<int>(key)};
    if (std::find(captureSwallow_.begin(), captureSwallow_.end(), s) == captureSwallow_.end())
        captureSwallow_.push_back(s);
}

bool Context::captureEvent(const Event& e, bool take) {
    using Kind = CaptureSwallow::Kind;
    auto swallowed = [this](Kind k, int pad, int code) {
        return std::find(captureSwallow_.begin(), captureSwallow_.end(), CaptureSwallow{k, pad, code}) !=
               captureSwallow_.end();
    };
    auto forget = [this](Kind k, int pad, int code) { std::erase(captureSwallow_, CaptureSwallow{k, pad, code}); };
    auto swallow = [this](Kind k, int pad, int code) { captureSwallow_.push_back({k, pad, code}); };

    if (auto* g = std::get_if<GamepadEvent>(&e)) {
        const int code = static_cast<int>(g->button);
        if (swallowed(Kind::Button, g->gamepadId, code)) {
            if (!g->down) forget(Kind::Button, g->gamepadId, code);
            return true;
        }
        if (!take || !capture_ || !g->down || g->repeat || g->gamepadId == kVirtualGamepadId) return false;
        const bool trigger = g->button == GamepadButton::LeftTrigger || g->button == GamepadButton::RightTrigger;
        if (trigger && !capture_->options.triggers) return false;
        swallow(Kind::Button, g->gamepadId, code);
        CapturedInput r;
        r.gamepadId = g->gamepadId;
        if (g->button != GamepadButton::Back || !capture_->options.backCancels) r.input = g->button;
        finishCapture(r);
        return true;
    }
    if (auto* k = std::get_if<KeyEvent>(&e)) {
        const int code = static_cast<int>(k->key);
        if (swallowed(Kind::KeyRepeat, 0, code)) {
            if (k->down && k->repeat) return true;
            forget(Kind::KeyRepeat, 0, code);  // its up, or a new press whose up was lost
        }
        if (swallowed(Kind::Key, 0, code)) {
            if (!k->down) forget(Kind::Key, 0, code);
            swallowText_ = k->down;  // a swallowed repeat types too
            return true;
        }
        if (k->down) swallowText_ = false;  // another key: its text is its own
        if (!take || !capture_ || !k->down || k->repeat || detail::doesNothingAlone(k->key)) return false;
        const InputCaptureOptions& o = capture_->options;
        const bool cancels = (k->key == Key::Back && o.backCancels) || (!o.keys && k->key == Key::Escape);
        if (!cancels && !o.keys) return false;
        swallow(Kind::Key, 0, code);
        swallowText_ = true;
        CapturedInput r;
        if (!cancels) r.input = k->key;
        finishCapture(r);
        return true;
    }
    if (std::holds_alternative<TextInputEvent>(e)) return std::exchange(swallowText_, false);
    if (auto* a = std::get_if<GamepadAxisEvent>(&e)) {
        if (a->gamepadId == kVirtualGamepadId) return false;
        const int code = static_cast<int>(a->axis);
        if (swallowed(Kind::Axis, a->gamepadId, code)) {
            if (std::fabs(a->value) >= kRelease) return true;
            forget(Kind::Axis, a->gamepadId, code);
            return false;  // the release routes, so the axis reads centred again
        }
        if (!take || !capture_ || std::fabs(a->value) < kTake) return false;
        const InputCaptureOptions& o = capture_->options;
        CapturedInput r;
        r.gamepadId = a->gamepadId;
        if (isTrigger(a->axis)) {
            if (!o.triggers) return false;
            r.input = a->axis;
        } else {
            if (!o.sticks) return false;
            const bool left = a->axis == GamepadAxis::LeftX || a->axis == GamepadAxis::LeftY;
            const bool x = a->axis == GamepadAxis::LeftX || a->axis == GamepadAxis::RightX;
            const NavDirection d = x ? (a->value < 0 ? NavDirection::Left : NavDirection::Right)
                                     : (a->value < 0 ? NavDirection::Up : NavDirection::Down);
            r.input = StickDirection{left ? GamepadStick::Left : GamepadStick::Right, d};
        }
        swallow(Kind::Axis, a->gamepadId, code);
        gamepadState_->neutralize(a->gamepadId, a->axis);  // no held direction or trigger stays
        finishCapture(r);
        return true;
    }
    return false;
}

}  // namespace wb
