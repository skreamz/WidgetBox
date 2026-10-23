#pragma once

#include <cstdint>
#include <string>
#include <variant>

#include "widgetbox/geometry.hpp"

namespace wb {

enum class PointerType { Mouse, Touch, Pen };
enum class PointerAction { Down, Up, Move, Cancel, Leave };

// Conventions for platform backends that produce pointer and scroll events:
// - button follows DOM numbering: 0 primary, 1 middle, 2 secondary, 3 back, 4 forward.
// - pointerId 0 is the mouse. Touch is kTouchPointerBit | fingerId and pen is
//   kPenPointerBit | penId (two reserved high bits, defined by the backend that uses them). Touch and pen contact is button 0; a pen's barrel button is
//   button 2.
// - ScrollEvent::delta is in wheel notches: +y scrolls content away from the user (up) and +x
//   scrolls to the right, regardless of the platform's "natural scrolling" flag.

// pos is window-relative: platform logical units when queued, layout units (divided by
// userScale) when a widget's handleEvent sees it.
struct PointerEvent {
    PointerAction action;
    PointerType type = PointerType::Mouse;
    Vec2 pos;
    int button = 0;
    std::uint64_t pointerId = 0;
};

enum class Key { Unknown, Tab, Enter, Space, Escape, Left, Right, Up, Down, Home, End,
                 Backspace, Delete, A, C, V, X, Z, PageUp, PageDown,
                 Back /* Android back button */ };

struct Modifiers { bool shift = false, ctrl = false, alt = false, super = false; };

struct KeyEvent {
    Key key;
    bool down;
    bool repeat = false;
    Modifiers mods{};
};

struct TextInputEvent { std::string utf8; };

// An input method's composition in progress (the preedit), routed like TextInputEvent to the
// focused widget. It replaces any earlier composition; an empty utf8 ends it. The composed text
// arrives as a TextInputEvent when the user commits it. cursor and length are in code points
// within utf8, as the platform reports them (cursor: the caret, length: the selected run from
// it); -1 means unset.
struct TextEditingEvent {
    std::string utf8;
    int cursor = -1;
    int length = -1;
};

enum class GamepadButton { A, B, X, Y, DPadUp, DPadDown, DPadLeft, DPadRight, Start, Back,
                           LeftShoulder, RightShoulder };

struct GamepadEvent {
    GamepadButton button;
    bool down;
    int gamepadId = 0;
};

struct ScrollEvent { Vec2 pos; Vec2 delta; };

using Event = std::variant<PointerEvent, KeyEvent, TextInputEvent, GamepadEvent, ScrollEvent, TextEditingEvent>;

}  // namespace wb
