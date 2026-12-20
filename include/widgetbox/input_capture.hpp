#pragma once

#include <optional>
#include <string_view>
#include <variant>

#include "widgetbox/event.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

/// @addtogroup input
/// @{

/// A stick pushed one way (a captured stick binding, CapturedInput).
struct StickDirection {
    GamepadStick stick;  ///< which stick
    NavDirection dir;    ///< the way it was pushed
    /// Equal when both members are.
    friend bool operator==(const StickDirection&, const StickDirection&) = default;
};

/// What Context::captureNextInput took: a pad button, a stick direction, a trigger (LeftTrigger
/// or RightTrigger, pushed past 0.5) or a key, with the pad it came from (0 for a key).
/// monostate means the capture was cancelled (Back, Escape, cancelInputCapture, a newer
/// capture) or timed out; gamepadId then names the pad whose Back cancelled it, else 0.
struct CapturedInput {
    /// What was taken; monostate when cancelled.
    std::variant<std::monostate, GamepadButton, StickDirection, GamepadAxis, Key> input;
    int gamepadId = 0;  ///< the pad it came from; 0 for a key (and most cancels)
    /// Whether nothing was captured (input holds monostate).
    bool cancelled() const { return std::holds_alternative<std::monostate>(input); }
    /// The pad button to bind: a captured button itself, a captured trigger as the button of the
    /// same name (GamepadAxis::LeftTrigger gives GamepadButton::LeftTrigger, as
    /// Command::setGamepadButton takes it); nullopt for a stick direction, a key or a cancel.
    std::optional<GamepadButton> button() const;
};

/// What a capture takes besides pad buttons (Context::captureNextInput).
struct InputCaptureOptions {
    bool sticks = false;      ///< a stick pushed past 0.5 is taken as a StickDirection
    bool triggers = true;     ///< a trigger past 0.5 (or a host's digital trigger button) is taken
    bool keys = false;        ///< a key down is taken (Escape too); off, Escape cancels
    bool backCancels = true;  ///< the pad's Back (and Key::Back) cancels instead of being taken
    double timeoutSeconds = 0;  ///< after this much Context::time() it cancels; <= 0: never
};

/// A pad button's name for saving: its enumerator's name ("A", "DPadUp", "LeftShoulder"). (Not
/// called toString: test frameworks such as doctest find a toString by argument-dependent
/// lookup and expect their own string type from it.)
std::string_view gamepadButtonName(GamepadButton b);
/// The button a name stands for, ignoring case and hyphens, so gamepadButtonName's names and
/// the theme file's prompt names ("dpad-up", "left-shoulder") both parse; nullopt otherwise.
std::optional<GamepadButton> parseGamepadButton(std::string_view name);

/// @}

}  // namespace wb
