#include <widgetbox/sdl3.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <optional>

namespace wb::sdl3 {

float toLogicalFactor(float pixelDensity, float displayScale) {
  if (!std::isfinite(pixelDensity) || !std::isfinite(displayScale) || !(pixelDensity > 0.0f) ||
      !(displayScale > 0.0f)) {
    return 1.0f;
  }
  return pixelDensity / displayScale;
}

}  // namespace wb::sdl3

namespace wb::sdl3 {

// Maps SDL keycodes, so matching is layout-dependent: Ctrl+Z follows the printed Z (on AZERTY it
// is the key SDL reports as Z). The keypad's Enter is Enter; its other keys are their own.
Key keyFromSdl(SDL_Keycode k) {
  switch (k) {
    case SDLK_TAB: return Key::Tab;
    case SDLK_RETURN:
    case SDLK_RETURN2:
    case SDLK_KP_ENTER: return Key::Enter;
    case SDLK_SPACE: return Key::Space;
    case SDLK_ESCAPE: return Key::Escape;
    case SDLK_LEFT: return Key::Left;
    case SDLK_RIGHT: return Key::Right;
    case SDLK_UP: return Key::Up;
    case SDLK_DOWN: return Key::Down;
    case SDLK_HOME: return Key::Home;
    case SDLK_END: return Key::End;
    case SDLK_PAGEUP: return Key::PageUp;
    case SDLK_PAGEDOWN: return Key::PageDown;
    case SDLK_BACKSPACE: return Key::Backspace;
    case SDLK_DELETE: return Key::Delete;
    case SDLK_A: return Key::A;
    case SDLK_C: return Key::C;
    case SDLK_V: return Key::V;
    case SDLK_X: return Key::X;
    case SDLK_Z: return Key::Z;
    case SDLK_AC_BACK: return Key::Back;
    case SDLK_B: return Key::B;
    case SDLK_D: return Key::D;
    case SDLK_E: return Key::E;
    case SDLK_F: return Key::F;
    case SDLK_G: return Key::G;
    case SDLK_H: return Key::H;
    case SDLK_I: return Key::I;
    case SDLK_J: return Key::J;
    case SDLK_K: return Key::K;
    case SDLK_L: return Key::L;
    case SDLK_M: return Key::M;
    case SDLK_N: return Key::N;
    case SDLK_O: return Key::O;
    case SDLK_P: return Key::P;
    case SDLK_Q: return Key::Q;
    case SDLK_R: return Key::R;
    case SDLK_S: return Key::S;
    case SDLK_T: return Key::T;
    case SDLK_U: return Key::U;
    case SDLK_W: return Key::W;
    case SDLK_Y: return Key::Y;
    case SDLK_0: return Key::Num0;
    case SDLK_1: return Key::Num1;
    case SDLK_2: return Key::Num2;
    case SDLK_3: return Key::Num3;
    case SDLK_4: return Key::Num4;
    case SDLK_5: return Key::Num5;
    case SDLK_6: return Key::Num6;
    case SDLK_7: return Key::Num7;
    case SDLK_8: return Key::Num8;
    case SDLK_9: return Key::Num9;
    case SDLK_F1: return Key::F1;
    case SDLK_F2: return Key::F2;
    case SDLK_F3: return Key::F3;
    case SDLK_F4: return Key::F4;
    case SDLK_F5: return Key::F5;
    case SDLK_F6: return Key::F6;
    case SDLK_F7: return Key::F7;
    case SDLK_F8: return Key::F8;
    case SDLK_F9: return Key::F9;
    case SDLK_F10: return Key::F10;
    case SDLK_F11: return Key::F11;
    case SDLK_F12: return Key::F12;
    case SDLK_INSERT: return Key::Insert;
    case SDLK_MINUS: return Key::Minus;
    case SDLK_EQUALS: return Key::Equals;
    case SDLK_LEFTBRACKET: return Key::LeftBracket;
    case SDLK_RIGHTBRACKET: return Key::RightBracket;
    case SDLK_BACKSLASH: return Key::Backslash;
    case SDLK_SEMICOLON: return Key::Semicolon;
    case SDLK_APOSTROPHE: return Key::Apostrophe;
    case SDLK_COMMA: return Key::Comma;
    case SDLK_PERIOD: return Key::Period;
    case SDLK_SLASH: return Key::Slash;
    case SDLK_GRAVE: return Key::Grave;
    case SDLK_APPLICATION: return Key::Menu;
    case SDLK_LSHIFT: return Key::LeftShift;
    case SDLK_RSHIFT: return Key::RightShift;
    case SDLK_LCTRL: return Key::LeftCtrl;
    case SDLK_RCTRL: return Key::RightCtrl;
    case SDLK_LALT: return Key::LeftAlt;
    case SDLK_RALT: return Key::RightAlt;
    case SDLK_LGUI: return Key::LeftSuper;
    case SDLK_RGUI: return Key::RightSuper;
    case SDLK_CAPSLOCK: return Key::CapsLock;
    case SDLK_KP_0: return Key::Keypad0;
    case SDLK_KP_1: return Key::Keypad1;
    case SDLK_KP_2: return Key::Keypad2;
    case SDLK_KP_3: return Key::Keypad3;
    case SDLK_KP_4: return Key::Keypad4;
    case SDLK_KP_5: return Key::Keypad5;
    case SDLK_KP_6: return Key::Keypad6;
    case SDLK_KP_7: return Key::Keypad7;
    case SDLK_KP_8: return Key::Keypad8;
    case SDLK_KP_9: return Key::Keypad9;
    case SDLK_KP_PERIOD: return Key::KeypadDecimal;
    case SDLK_KP_DIVIDE: return Key::KeypadDivide;
    case SDLK_KP_MULTIPLY: return Key::KeypadMultiply;
    case SDLK_KP_MINUS: return Key::KeypadSubtract;
    case SDLK_KP_PLUS: return Key::KeypadAdd;
    case SDLK_NUMLOCKCLEAR: return Key::NumLock;
    case SDLK_PRINTSCREEN: return Key::PrintScreen;
    case SDLK_SCROLLLOCK: return Key::ScrollLock;
    case SDLK_PAUSE: return Key::Pause;
    case SDLK_F13: return Key::F13;
    case SDLK_F14: return Key::F14;
    case SDLK_F15: return Key::F15;
    case SDLK_F16: return Key::F16;
    case SDLK_F17: return Key::F17;
    case SDLK_F18: return Key::F18;
    case SDLK_F19: return Key::F19;
    case SDLK_F20: return Key::F20;
    case SDLK_F21: return Key::F21;
    case SDLK_F22: return Key::F22;
    case SDLK_F23: return Key::F23;
    case SDLK_F24: return Key::F24;
    case SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_NONUSBACKSLASH): return Key::NonUsBackslash;
    default: return Key::Unknown;
  }
}

// The US layout by scancode: translateEvent makes no SDL calls, and the current keymap would not do.
Key positionFromSdl(SDL_Scancode s) {
  switch (s) {
    case SDL_SCANCODE_A: return Key::A;
    case SDL_SCANCODE_B: return Key::B;
    case SDL_SCANCODE_C: return Key::C;
    case SDL_SCANCODE_D: return Key::D;
    case SDL_SCANCODE_E: return Key::E;
    case SDL_SCANCODE_F: return Key::F;
    case SDL_SCANCODE_G: return Key::G;
    case SDL_SCANCODE_H: return Key::H;
    case SDL_SCANCODE_I: return Key::I;
    case SDL_SCANCODE_J: return Key::J;
    case SDL_SCANCODE_K: return Key::K;
    case SDL_SCANCODE_L: return Key::L;
    case SDL_SCANCODE_M: return Key::M;
    case SDL_SCANCODE_N: return Key::N;
    case SDL_SCANCODE_O: return Key::O;
    case SDL_SCANCODE_P: return Key::P;
    case SDL_SCANCODE_Q: return Key::Q;
    case SDL_SCANCODE_R: return Key::R;
    case SDL_SCANCODE_S: return Key::S;
    case SDL_SCANCODE_T: return Key::T;
    case SDL_SCANCODE_U: return Key::U;
    case SDL_SCANCODE_V: return Key::V;
    case SDL_SCANCODE_W: return Key::W;
    case SDL_SCANCODE_X: return Key::X;
    case SDL_SCANCODE_Y: return Key::Y;
    case SDL_SCANCODE_Z: return Key::Z;
    case SDL_SCANCODE_0: return Key::Num0;
    case SDL_SCANCODE_1: return Key::Num1;
    case SDL_SCANCODE_2: return Key::Num2;
    case SDL_SCANCODE_3: return Key::Num3;
    case SDL_SCANCODE_4: return Key::Num4;
    case SDL_SCANCODE_5: return Key::Num5;
    case SDL_SCANCODE_6: return Key::Num6;
    case SDL_SCANCODE_7: return Key::Num7;
    case SDL_SCANCODE_8: return Key::Num8;
    case SDL_SCANCODE_9: return Key::Num9;
    case SDL_SCANCODE_F1: return Key::F1;
    case SDL_SCANCODE_F2: return Key::F2;
    case SDL_SCANCODE_F3: return Key::F3;
    case SDL_SCANCODE_F4: return Key::F4;
    case SDL_SCANCODE_F5: return Key::F5;
    case SDL_SCANCODE_F6: return Key::F6;
    case SDL_SCANCODE_F7: return Key::F7;
    case SDL_SCANCODE_F8: return Key::F8;
    case SDL_SCANCODE_F9: return Key::F9;
    case SDL_SCANCODE_F10: return Key::F10;
    case SDL_SCANCODE_F11: return Key::F11;
    case SDL_SCANCODE_F12: return Key::F12;
    case SDL_SCANCODE_F13: return Key::F13;
    case SDL_SCANCODE_F14: return Key::F14;
    case SDL_SCANCODE_F15: return Key::F15;
    case SDL_SCANCODE_F16: return Key::F16;
    case SDL_SCANCODE_F17: return Key::F17;
    case SDL_SCANCODE_F18: return Key::F18;
    case SDL_SCANCODE_F19: return Key::F19;
    case SDL_SCANCODE_F20: return Key::F20;
    case SDL_SCANCODE_F21: return Key::F21;
    case SDL_SCANCODE_F22: return Key::F22;
    case SDL_SCANCODE_F23: return Key::F23;
    case SDL_SCANCODE_F24: return Key::F24;
    case SDL_SCANCODE_RETURN: return Key::Enter;
    case SDL_SCANCODE_RETURN2: return Key::Enter;
    case SDL_SCANCODE_KP_ENTER: return Key::Enter;
    case SDL_SCANCODE_ESCAPE: return Key::Escape;
    case SDL_SCANCODE_BACKSPACE: return Key::Backspace;
    case SDL_SCANCODE_TAB: return Key::Tab;
    case SDL_SCANCODE_SPACE: return Key::Space;
    case SDL_SCANCODE_MINUS: return Key::Minus;
    case SDL_SCANCODE_EQUALS: return Key::Equals;
    case SDL_SCANCODE_LEFTBRACKET: return Key::LeftBracket;
    case SDL_SCANCODE_RIGHTBRACKET: return Key::RightBracket;
    case SDL_SCANCODE_BACKSLASH: return Key::Backslash;
    case SDL_SCANCODE_NONUSHASH: return Key::Backslash;
    case SDL_SCANCODE_SEMICOLON: return Key::Semicolon;
    case SDL_SCANCODE_APOSTROPHE: return Key::Apostrophe;
    case SDL_SCANCODE_GRAVE: return Key::Grave;
    case SDL_SCANCODE_COMMA: return Key::Comma;
    case SDL_SCANCODE_PERIOD: return Key::Period;
    case SDL_SCANCODE_SLASH: return Key::Slash;
    case SDL_SCANCODE_INSERT: return Key::Insert;
    case SDL_SCANCODE_HOME: return Key::Home;
    case SDL_SCANCODE_PAGEUP: return Key::PageUp;
    case SDL_SCANCODE_DELETE: return Key::Delete;
    case SDL_SCANCODE_END: return Key::End;
    case SDL_SCANCODE_PAGEDOWN: return Key::PageDown;
    case SDL_SCANCODE_RIGHT: return Key::Right;
    case SDL_SCANCODE_LEFT: return Key::Left;
    case SDL_SCANCODE_DOWN: return Key::Down;
    case SDL_SCANCODE_UP: return Key::Up;
    case SDL_SCANCODE_APPLICATION: return Key::Menu;
    case SDL_SCANCODE_AC_BACK: return Key::Back;
    case SDL_SCANCODE_LSHIFT: return Key::LeftShift;
    case SDL_SCANCODE_RSHIFT: return Key::RightShift;
    case SDL_SCANCODE_LCTRL: return Key::LeftCtrl;
    case SDL_SCANCODE_RCTRL: return Key::RightCtrl;
    case SDL_SCANCODE_LALT: return Key::LeftAlt;
    case SDL_SCANCODE_RALT: return Key::RightAlt;
    case SDL_SCANCODE_LGUI: return Key::LeftSuper;
    case SDL_SCANCODE_RGUI: return Key::RightSuper;
    case SDL_SCANCODE_CAPSLOCK: return Key::CapsLock;
    case SDL_SCANCODE_KP_0: return Key::Keypad0;
    case SDL_SCANCODE_KP_1: return Key::Keypad1;
    case SDL_SCANCODE_KP_2: return Key::Keypad2;
    case SDL_SCANCODE_KP_3: return Key::Keypad3;
    case SDL_SCANCODE_KP_4: return Key::Keypad4;
    case SDL_SCANCODE_KP_5: return Key::Keypad5;
    case SDL_SCANCODE_KP_6: return Key::Keypad6;
    case SDL_SCANCODE_KP_7: return Key::Keypad7;
    case SDL_SCANCODE_KP_8: return Key::Keypad8;
    case SDL_SCANCODE_KP_9: return Key::Keypad9;
    case SDL_SCANCODE_KP_PERIOD: return Key::KeypadDecimal;
    case SDL_SCANCODE_KP_DIVIDE: return Key::KeypadDivide;
    case SDL_SCANCODE_KP_MULTIPLY: return Key::KeypadMultiply;
    case SDL_SCANCODE_KP_MINUS: return Key::KeypadSubtract;
    case SDL_SCANCODE_KP_PLUS: return Key::KeypadAdd;
    case SDL_SCANCODE_NUMLOCKCLEAR: return Key::NumLock;
    case SDL_SCANCODE_PRINTSCREEN: return Key::PrintScreen;
    case SDL_SCANCODE_SCROLLLOCK: return Key::ScrollLock;
    case SDL_SCANCODE_PAUSE: return Key::Pause;
    case SDL_SCANCODE_NONUSBACKSLASH: return Key::NonUsBackslash;
    default: return Key::Unknown;
  }
}

Modifiers modsFromSdl(SDL_Keymod m) {
  Modifiers r;
  r.shift = (m & SDL_KMOD_SHIFT) != 0;
  r.ctrl = (m & SDL_KMOD_CTRL) != 0;
  r.alt = (m & SDL_KMOD_ALT) != 0;
  r.super = (m & SDL_KMOD_GUI) != 0;
  return r;
}

std::optional<GamepadButton> gamepadButtonFromSdl(Uint8 b) {
  switch (b) {
    case SDL_GAMEPAD_BUTTON_SOUTH: return GamepadButton::A;
    case SDL_GAMEPAD_BUTTON_EAST: return GamepadButton::B;
    case SDL_GAMEPAD_BUTTON_WEST: return GamepadButton::X;
    case SDL_GAMEPAD_BUTTON_NORTH: return GamepadButton::Y;
    case SDL_GAMEPAD_BUTTON_DPAD_UP: return GamepadButton::DPadUp;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return GamepadButton::DPadDown;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return GamepadButton::DPadLeft;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return GamepadButton::DPadRight;
    case SDL_GAMEPAD_BUTTON_START: return GamepadButton::Start;
    case SDL_GAMEPAD_BUTTON_BACK: return GamepadButton::Back;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return GamepadButton::LeftShoulder;
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return GamepadButton::RightShoulder;
    case SDL_GAMEPAD_BUTTON_LEFT_STICK: return GamepadButton::LeftStick;
    case SDL_GAMEPAD_BUTTON_RIGHT_STICK: return GamepadButton::RightStick;
    case SDL_GAMEPAD_BUTTON_GUIDE: return GamepadButton::Guide;
    case SDL_GAMEPAD_BUTTON_MISC1: return GamepadButton::Misc;
    case SDL_GAMEPAD_BUTTON_TOUCHPAD: return GamepadButton::Touchpad;
    default: return std::nullopt;
  }
}

GamepadType gamepadTypeFromSdl(SDL_GamepadType t) {
  switch (t) {
    case SDL_GAMEPAD_TYPE_XBOX360:
    case SDL_GAMEPAD_TYPE_XBOXONE: return GamepadType::Xbox;
    case SDL_GAMEPAD_TYPE_PS3:
    case SDL_GAMEPAD_TYPE_PS4:
    case SDL_GAMEPAD_TYPE_PS5: return GamepadType::PlayStation;
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: return GamepadType::Nintendo;
    default: return GamepadType::Generic;
  }
}

namespace {

bool syntheticMouse(SDL_MouseID which) { return which == SDL_TOUCH_MOUSEID || which == SDL_PEN_MOUSEID; }

Vec2 scaled(float x, float y, float f) { return Vec2{x * f, y * f}; }

}  // namespace

std::optional<Translated> translateEvent(const SDL_Event& e,
                                         const std::function<std::optional<WindowInfo>(SDL_WindowID)>& lookup) {
  auto make = [&](SDL_WindowID sdlWindow, auto&& build) -> std::optional<Translated> {
    const auto info = lookup(sdlWindow);
    if (!info) return std::nullopt;
    return Translated{info->id, build(*info)};
  };
  auto pointer = [](PointerAction a, PointerType t, Vec2 pos, int button, std::uint64_t id, int clicks = 0) {
    return Event{PointerEvent{a, t, pos, button, id, clicks, modsFromSdl(SDL_GetModState())}};
  };

  switch (e.type) {
    case SDL_EVENT_MOUSE_MOTION:
      if (syntheticMouse(e.motion.which)) return std::nullopt;
      return make(e.motion.windowID, [&](const WindowInfo& w) {
        return pointer(PointerAction::Move, PointerType::Mouse, scaled(e.motion.x, e.motion.y, w.toLogical), 0, 0);
      });
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
      if (syntheticMouse(e.button.which)) return std::nullopt;
      return make(e.button.windowID, [&](const WindowInfo& w) {
        return pointer(e.type == SDL_EVENT_MOUSE_BUTTON_DOWN ? PointerAction::Down : PointerAction::Up,
                       PointerType::Mouse, scaled(e.button.x, e.button.y, w.toLogical), static_cast<int>(e.button.button) - 1, 0,
                       e.button.clicks);
      });
    case SDL_EVENT_WINDOW_MOUSE_LEAVE:
      return make(e.window.windowID, [&](const WindowInfo&) {
        return pointer(PointerAction::Leave, PointerType::Mouse, Vec2{}, 0, 0);
      });
    case SDL_EVENT_MOUSE_WHEEL: {
      if (syntheticMouse(e.wheel.which)) return std::nullopt;
      const float sign = e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1.0f : 1.0f;
      return make(e.wheel.windowID, [&](const WindowInfo& w) {
        return Event{ScrollEvent{scaled(e.wheel.mouse_x, e.wheel.mouse_y, w.toLogical), Vec2{e.wheel.x * sign, e.wheel.y * sign}}};
      });
    }
    case SDL_EVENT_FINGER_DOWN:
    case SDL_EVENT_FINGER_UP:
    case SDL_EVENT_FINGER_MOTION:
    case SDL_EVENT_FINGER_CANCELED: {
      const SDL_TouchFingerEvent& f = e.tfinger;
      if (f.touchID == SDL_MOUSE_TOUCHID || f.touchID == SDL_PEN_TOUCHID) return std::nullopt;
      const PointerAction a = e.type == SDL_EVENT_FINGER_DOWN     ? PointerAction::Down
                              : e.type == SDL_EVENT_FINGER_UP     ? PointerAction::Up
                              : e.type == SDL_EVENT_FINGER_MOTION ? PointerAction::Move
                                                                  : PointerAction::Cancel;
      return make(f.windowID, [&](const WindowInfo& w) {
        return pointer(a, PointerType::Touch, Vec2{f.x * w.logicalSize.w, f.y * w.logicalSize.h}, 0,
                       kTouchPointerBit | f.fingerID);
      });
    }
    case SDL_EVENT_PEN_DOWN:
    case SDL_EVENT_PEN_UP:
      return make(e.ptouch.windowID, [&](const WindowInfo& w) {
        return pointer(e.type == SDL_EVENT_PEN_DOWN ? PointerAction::Down : PointerAction::Up, PointerType::Pen,
                       scaled(e.ptouch.x, e.ptouch.y, w.toLogical), 0, kPenPointerBit | e.ptouch.which);
      });
    case SDL_EVENT_PEN_MOTION:
      return make(e.pmotion.windowID, [&](const WindowInfo& w) {
        return pointer(PointerAction::Move, PointerType::Pen, scaled(e.pmotion.x, e.pmotion.y, w.toLogical), 0,
                       kPenPointerBit | e.pmotion.which);
      });
    case SDL_EVENT_PEN_BUTTON_DOWN:
    case SDL_EVENT_PEN_BUTTON_UP: {
      const int b = e.pbutton.button;
      return make(e.pbutton.windowID, [&](const WindowInfo& w) {
        return pointer(e.type == SDL_EVENT_PEN_BUTTON_DOWN ? PointerAction::Down : PointerAction::Up, PointerType::Pen,
                       scaled(e.pbutton.x, e.pbutton.y, w.toLogical), b == 1 ? 2 : b + 2,
                       kPenPointerBit | e.pbutton.which);
      });
    }
    case SDL_EVENT_PEN_PROXIMITY_OUT:
      return make(e.pproximity.windowID, [&](const WindowInfo&) {
        return pointer(PointerAction::Leave, PointerType::Pen, Vec2{}, 0, kPenPointerBit | e.pproximity.which);
      });
    case SDL_EVENT_TEXT_INPUT:
      return make(e.text.windowID, [&](const WindowInfo&) {
        return Event{TextInputEvent{e.text.text ? e.text.text : ""}};
      });
    case SDL_EVENT_TEXT_EDITING:
      return make(e.edit.windowID, [&](const WindowInfo&) {
        return Event{TextEditingEvent{e.edit.text ? e.edit.text : "", e.edit.start, e.edit.length}};
      });
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
      return make(e.key.windowID, [&](const WindowInfo&) {
        const Key position = positionFromSdl(e.key.scancode);
        Key key = keyFromSdl(e.key.key);
        // Named by its place without a keycode of its own: the extra ISO key when the layout prints
        // a character without a Key, and a modifier (AltGr's right Alt is SDLK_MODE, and a Super key
        // may be SDLK_LMETA or SDLK_RMETA).
        if (key == Key::Unknown && (position == Key::NonUsBackslash || isModifierKey(position))) key = position;
        return Event{KeyEvent{key, e.key.down, e.key.repeat, modsFromSdl(e.key.mod), position}};
      });
    case SDL_EVENT_DROP_BEGIN:
    case SDL_EVENT_DROP_POSITION:
    case SDL_EVENT_DROP_FILE:
    case SDL_EVENT_DROP_TEXT:
    case SDL_EVENT_DROP_COMPLETE: {
      // windowID 0 is an app-level open request (a file opened from the macOS Dock or Finder),
      // not a drop on a window: not translated.
      if (e.drop.windowID == 0) return std::nullopt;
      const OsDropAction a = e.type == SDL_EVENT_DROP_BEGIN      ? OsDropAction::Begin
                             : e.type == SDL_EVENT_DROP_POSITION ? OsDropAction::Move
                             : e.type == SDL_EVENT_DROP_FILE     ? OsDropAction::File
                             : e.type == SDL_EVENT_DROP_TEXT     ? OsDropAction::Text
                                                                 : OsDropAction::Complete;
      return make(e.drop.windowID, [&](const WindowInfo& w) {
        return Event{OsDropEvent{a, scaled(e.drop.x, e.drop.y, w.toLogical), e.drop.data ? e.drop.data : ""}};
      });
    }
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP: {
      const auto b = gamepadButtonFromSdl(e.gbutton.button);
      if (!b) return std::nullopt;
      return make(0, [&](const WindowInfo&) {
        return Event{GamepadEvent{*b, e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN, static_cast<int>(e.gbutton.which)}};
      });
    }
    case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
      GamepadAxis axis;
      bool trigger = false;
      switch (e.gaxis.axis) {
        case SDL_GAMEPAD_AXIS_LEFTX: axis = GamepadAxis::LeftX; break;
        case SDL_GAMEPAD_AXIS_LEFTY: axis = GamepadAxis::LeftY; break;
        case SDL_GAMEPAD_AXIS_RIGHTX: axis = GamepadAxis::RightX; break;
        case SDL_GAMEPAD_AXIS_RIGHTY: axis = GamepadAxis::RightY; break;
        case SDL_GAMEPAD_AXIS_LEFT_TRIGGER: axis = GamepadAxis::LeftTrigger; trigger = true; break;
        case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER: axis = GamepadAxis::RightTrigger; trigger = true; break;
        default: return std::nullopt;
      }
      const float v = std::clamp(static_cast<float>(e.gaxis.value) / 32767.f, trigger ? 0.f : -1.f, 1.f);
      return make(0, [&](const WindowInfo&) {
        return Event{GamepadAxisEvent{axis, v, static_cast<int>(e.gaxis.which)}};
      });
    }
    default: return std::nullopt;
  }
}

}  // namespace wb::sdl3
