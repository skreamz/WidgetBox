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

/// A mouse button, by PointerEvent::button's numbers. A later 1.x release may add values at the end: a
/// switch over them needs a default.
enum class MouseButton {
    Primary,    ///< 0, the left one unless the user swapped them
    Middle,     ///< 1, the wheel's
    Secondary,  ///< 2, the right one unless the user swapped them
    Back,       ///< 3, a side button
    Forward     ///< 4, a side button
};

/// A way the mouse wheel turns, or tilts (Left and Right), by ScrollEvent::delta's signs.
enum class WheelDirection {
    Up,    ///< +y, away from the user
    Down,  ///< -y, towards the user
    Left,  ///< -x
    Right  ///< +x
};

/// What Context::captureNextInput took: a pad button, a stick direction, a trigger (LeftTrigger
/// or RightTrigger, pushed past 0.5), a key, a mouse button or a way of the wheel, with the pad it
/// came from (0 when from none). monostate means the capture was cancelled (Back, Escape,
/// cancelInputCapture, a newer capture, an owner that can't be reached any more) or timed out;
/// gamepadId then names the pad whose Back cancelled it, else 0.
struct CapturedInput {
    /// What was taken; monostate when cancelled. A key whose character has no Key (the sharp s
    /// or the O with two dots of a German keyboard) is Key::Unknown, and position says which key it is.
    /// A later 1.x release may add kinds at the end: a std::visit over it needs a branch for the rest.
    std::variant<std::monostate, GamepadButton, StickDirection, GamepadAxis, Key, MouseButton, WheelDirection> input;
    int gamepadId = 0;  ///< the pad it came from; 0 for a key or the mouse (and most cancels)
    /// The modifiers held, for a key, a mouse button or the wheel; empty without
    /// InputCaptureOptions::combinations, and for the pad. For a modifier taken as the key, the
    /// others held, never its own. Caps Lock and Num Lock are never in it.
    Modifiers mods{};
    /// A key's place (KeyEvent::position); Unknown for everything else and when the platform does
    /// not say.
    Key position = Key::Unknown;
    /// Whether nothing was captured (input holds monostate).
    bool cancelled() const { return std::holds_alternative<std::monostate>(input); }
    /// The pad button to bind: a captured button itself, a captured trigger as the button of the
    /// same name (GamepadAxis::LeftTrigger gives GamepadButton::LeftTrigger, as
    /// Command::setGamepadButton takes it); nullopt for a stick direction, a key, the mouse or a
    /// cancel.
    std::optional<GamepadButton> button() const;
};

/// What a capture takes besides pad buttons (Context::captureNextInput).
struct InputCaptureOptions {
    bool sticks = false;      ///< a stick pushed past 0.5 is taken as a StickDirection
    bool triggers = true;     ///< a trigger past 0.5 (or a host's digital trigger button) is taken
    /// A key down is taken (Escape too, see escapeCancels), one without a Key by its place; off,
    /// Escape cancels.
    bool keys = false;
    bool backCancels = true;  ///< the pad's Back (and Key::Back) cancels instead of being taken
    double timeoutSeconds = 0;  ///< after this much Context::time() it cancels; <= 0: never
    /// A press of one of a mouse's five buttons (MouseButton) is taken: never touch, a pen or
    /// another button, nor a press from before the capture, such as the click that started it, nor
    /// the second press of a double click that began with that click.
    bool mouse = false;
    bool wheel = false;  ///< a turn of the wheel is taken as a WheelDirection, by its larger axis
    /// With keys on, a modifier counts as the key, and so do Caps Lock and Num Lock. With
    /// combinations a modifier (isModifierKey) is taken when it is released with no other key,
    /// button or wheel used since its press; without, on its press. Not when the window losing the
    /// keyboard focus released it, nor when it was already held as the focus came
    /// (Context::keyboardFocusLost, keyboardFocusGained). Caps Lock and Num Lock are always taken on
    /// their press. Off, all of them route as usual and the capture goes on.
    bool modifierKeys = false;
    /// The modifiers held go into CapturedInput::mods (Ctrl, then S: S with ctrl); off, mods stays
    /// empty.
    bool combinations = true;
    bool escapeCancels = false;  ///< with keys on, Escape cancels instead of being taken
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
