#pragma once

#include <cstdint>
#include <string>
#include <variant>

#include "widgetbox/geometry.hpp"

namespace wb {

enum class PointerType { Mouse, Touch, Pen };
enum class PointerAction { Down, Up, Move, Cancel, Leave };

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
                 Backspace, Delete, A, C, V, X, Z /* extend in 1e */ };

struct Modifiers { bool shift = false, ctrl = false, alt = false, super = false; };

struct KeyEvent {
    Key key;
    bool down;
    bool repeat = false;
    Modifiers mods{};
};

struct TextInputEvent { std::string utf8; };

enum class GamepadButton { A, B, X, Y, DPadUp, DPadDown, DPadLeft, DPadRight, Start, Back,
                           LeftShoulder, RightShoulder };

struct GamepadEvent {
    GamepadButton button;
    bool down;
    int gamepadId = 0;
};

struct ScrollEvent { Vec2 pos; Vec2 delta; };

using Event = std::variant<PointerEvent, KeyEvent, TextInputEvent, GamepadEvent, ScrollEvent>;

}  // namespace wb
