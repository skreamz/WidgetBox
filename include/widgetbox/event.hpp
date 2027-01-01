#pragma once

#include <cstdint>
#include <string>
#include <variant>

#include "widgetbox/geometry.hpp"

namespace wb {

/// @addtogroup input
/// @{

enum class PointerType { Mouse, Touch, Pen };
enum class PointerAction { Down, Up, Move, Cancel, Leave };

/// @file
/// Conventions for platform backends that produce pointer and scroll events:
/// - button follows DOM numbering: 0 primary, 1 middle, 2 secondary, 3 back, 4 forward.
/// - pointerId 0 is the mouse. Touch is kTouchPointerBit | fingerId and pen is
///   kPenPointerBit | penId (two reserved high bits, defined by the backend that uses them). Touch and pen contact is button 0; a pen's barrel button is
///   button 2.
/// - ScrollEvent::delta is in wheel notches: +y scrolls content away from the user (up) and +x
///   scrolls to the right, regardless of the platform's "natural scrolling" flag.

/// The keyboard modifiers held. On Apple keyboards super is Cmd.
struct Modifiers {
    bool shift = false, ctrl = false, alt = false, super = false;
    /// The platform's command modifier is held: ctrl, or super (Cmd) with
    /// Context::appleModifiers() (primaryModifier). The Context sets it on every KeyEvent and
    /// PointerEvent it delivers, whatever was queued, so hosts and tests may leave it unset.
    bool primary = false;
};

/// Whether the primary command modifier is Cmd (super) rather than Ctrl: true exactly when apple
/// is (Context::appleModifiers()). Modifiers::primary and Shortcut's Primary both follow this rule.
constexpr bool primaryIsCmd(bool apple) noexcept { return apple; }

/// The primary command modifier in m: super (Cmd) when primaryIsCmd(apple), else ctrl.
constexpr bool primaryModifier(const Modifiers& m, bool apple) noexcept {
    return primaryIsCmd(apple) ? m.super : m.ctrl;
}

/// A mouse, touch or pen event. pos is window-relative: platform logical units when queued,
/// layout units (divided by userScale) when a widget's handleEvent sees it, in that widget's own
/// frame: mapped through the render transforms of the widget and its ancestors
/// (Widget::mapFromWindow), so the window position itself when none is transformed.
struct PointerEvent {
    PointerAction action;
    PointerType type = PointerType::Mouse;
    Vec2 pos;
    int button = 0;
    std::uint64_t pointerId = 0;
    /// On a Down: 1 single, 2 double, ... Queued as 0 it means "not counted": the window counts
    /// (Context::doubleClickInterval) before dispatch; touch counts per finger. A platform count (> 0)
    /// is kept, less the presses that an input capture took (Context::captureNextInput).
    int clicks = 0;
    /// The keyboard modifiers at the event. Those the library makes itself (WorldScreen's, a Cancel)
    /// have the modifiers held when they are delivered.
    Modifiers mods{};
};

/// A key of the keyboard, by what it types or does, or by its place on a US keyboard
/// (KeyEvent::position). A later 1.x release may add values at the end: a switch over them needs a
/// default.
enum class Key { Unknown, Tab, Enter, Space, Escape, Left, Right, Up, Down, Home, End,
                 Backspace, Delete, A, C, V, X, Z, PageUp, PageDown,
                 Back /* Android back button */,
                 B, D, E, F, G, H, I, J, K, L, M, N, O, P, Q, R, S, T, U, W, Y,
                 Num0, Num1, Num2, Num3, Num4, Num5, Num6, Num7, Num8, Num9,
                 F1, F2, F3, F4, F5, F6, F7, F8, F9, F10, F11, F12, Insert,
                 Minus, Equals, LeftBracket, RightBracket, Backslash, Semicolon, Apostrophe,
                 Comma, Period, Slash, Grave,
                 Menu /* the context-menu key */,
                 LeftShift, RightShift, LeftCtrl, RightCtrl, LeftAlt, RightAlt,
                 LeftSuper /* Cmd on Apple keyboards */, RightSuper, CapsLock,
                 Keypad0, Keypad1, Keypad2, Keypad3, Keypad4, Keypad5, Keypad6, Keypad7, Keypad8, Keypad9,
                 KeypadDecimal, KeypadDivide, KeypadMultiply, KeypadSubtract, KeypadAdd,
                 NumLock /* Clear on Apple keyboards */,
                 NonUsBackslash /* the extra key of ISO keyboards, beside the left Shift */,
                 PrintScreen, ScrollLock, Pause,
                 F13, F14, F15, F16, F17, F18, F19, F20, F21, F22, F23, F24 };

/// The eight Shift, Ctrl, Alt and Super keys, left and right. Caps Lock and Num Lock are not among
/// them.
constexpr bool isModifierKey(Key k) noexcept { return k >= Key::LeftShift && k <= Key::RightSuper; }

namespace detail {
// A key-down that does nothing on its own in any widget: a key without a name, a modifier, or
// Caps Lock and Num Lock.
constexpr bool doesNothingAlone(Key k) noexcept {
    return k == Key::Unknown || isModifierKey(k) || k == Key::CapsLock || k == Key::NumLock;
}
}  // namespace detail

/// A key going down or up. It routes to the focused widget, bubbling; with nothing focused, to
/// the modal. repeat marks the key-downs the OS repeats while the key is held. A modifier key, Caps
/// Lock and Num Lock arrive like any other key and do nothing alone: no widget acts on them and they
/// do not switch the input family. A modifier's own flag in mods is as the platform reports it
/// (set on its key-down).
struct KeyEvent {
    Key key;  ///< what the key types or does under the user's layout
    bool down;
    bool repeat = false;
    Modifiers mods{};
    /// Where the key is: the key at that place on a US keyboard, whatever the layout prints there
    /// (PlatformBackend::keyAt names it). Unknown when the platform does not say.
    Key position = Key::Unknown;
};

/// Text typed or committed by an input method, UTF-8, routed to the focused widget.
struct TextInputEvent { std::string utf8; };

/// An input method's composition in progress (the preedit), routed like TextInputEvent to the
/// focused widget. It replaces any earlier composition; an empty utf8 ends it. The composed text
/// arrives as a TextInputEvent when the user commits it. cursor and length are in code points
/// within utf8, as the platform reports them (cursor: the caret, length: the selected run from
/// it); -1 means unset.
struct TextEditingEvent {
    std::string utf8;
    int cursor = -1;
    int length = -1;
};

/// A gamepad's buttons, by their place on an Xbox pad. A later 1.x release may add values at the end: a
/// switch over them needs a default.
enum class GamepadButton { A, B, X, Y, DPadUp, DPadDown, DPadLeft, DPadRight, Start, Back,
                           LeftShoulder, RightShoulder,
                           // Appended so earlier values do not change. LeftTrigger and RightTrigger
                           // are synthesised from the trigger axes, or queued directly by a host
                           // with digital triggers (never both for one pad).
                           LeftStick, RightStick, Guide, Misc, Touchpad, LeftTrigger, RightTrigger };

/// A pad's stick (VirtualStick::setGamepadStick, StickDirection).
enum class GamepadStick : std::uint8_t { Left, Right };

/// Sticks run from -1 to 1 with +Y down (SDL's convention); triggers run from 0 to 1.
enum class GamepadAxis : std::uint8_t { LeftX, LeftY, RightX, RightY, LeftTrigger, RightTrigger };

/// The virtual pad of on-screen touch controls: it navigates, activates and triggers bindings like
/// any pad, never switches the input family and is never listed in Context::gamepads().
inline constexpr int kVirtualGamepadId = -1;

/// A gamepad button going down or up. It routes to the focused widget, bubbling; with nothing
/// focused, to the modal. repeat marks a held D-pad direction's repeats (Context::setNavRepeat).
struct GamepadEvent {
    GamepadButton button;
    bool down;
    int gamepadId = 0;
    bool repeat = false;
};

/// An analog axis. Context::queueEvent clamps the value on routing (a stick to [-1, 1], a trigger
/// to [0, 1]); NaN becomes 0. It routes like a GamepadEvent: the focused widget, bubbling; with
/// nothing focused, the modal.
struct GamepadAxisEvent {
    GamepadAxis axis;
    float value = 0;
    int gamepadId = 0;
};

enum class GamepadType : std::uint8_t { Generic, Xbox, PlayStation, Nintendo };

/// The kind of input the user used last; button prompts and touch controls follow it. Gamepad is
/// a generic pad.
enum class InputFamily : std::uint8_t { KeyboardMouse, Touch, Xbox, PlayStation, Nintendo, Gamepad };

/// A connected pad, as Context::gamepads() lists it.
struct GamepadInfo {
    int id;
    GamepadType type;
    std::string name;
    int player = -1;  ///< the player the game gave it (Context::setGamepadPlayer); -1 for none
};

/// A pad connecting (connected) or leaving. Queued with Context::queueGamepadDevice, which routes
/// it in order with the events around it; it is Context-wide, never a widget's.
struct GamepadDeviceEvent {
    int gamepadId = 0;
    bool connected = true;
    GamepadType type = GamepadType::Generic;
    std::string name;
};

/// A mouse wheel scroll at pos (as a PointerEvent's). delta is in wheel notches: +y scrolls
/// content up, away from the user, and +x to the right.
struct ScrollEvent {
    Vec2 pos;
    Vec2 delta;
    /// The keyboard modifiers held. The Context sets them on every ScrollEvent it delivers, whatever
    /// was queued, from the host's last key or pointer event, as platforms don't report them with the
    /// wheel.
    Modifiers mods{};
};

/// What an OsDropEvent reports: the drag entering, moving, a dropped file or text, or its end.
enum class OsDropAction { Begin, Move, File, Text, Complete };

/// Files or text dragged in from another application (SDL's drop events). Begin starts the OS
/// drag, Move reports the pointer over the window, File and Text name what is dropped (one file
/// per File event; SDL names them only at the drop), Complete ends it: with a File or Text
/// before it, a drop; without, the drag left the window. pos is window-relative like a
/// PointerEvent's (platform logical units when queued); data is the path or the text (empty for
/// Begin, Move and Complete). Window::routeEvent hands it to the drag session (drag_drop.hpp);
/// it never reaches a widget's handleEvent.
struct OsDropEvent {
    OsDropAction action;
    Vec2 pos;
    std::string data;
};

/// Code that std::visits an Event exhaustively must handle every alternative.
using Event = std::variant<PointerEvent, KeyEvent, TextInputEvent, GamepadEvent, ScrollEvent, TextEditingEvent,
                           OsDropEvent, GamepadAxisEvent>;

/// @}

}  // namespace wb
