#include <doctest/doctest.h>

#include <optional>
#include <string>

#include <widgetbox/sdl3.hpp>
#include <widgetbox/widgets.hpp>

#include "platform_access.hpp"
#include "sdl_support.hpp"

using namespace wb;

namespace {

// SDL id 3 and 0 are the window {7}, factor 0.5, logical size 200x100.
std::optional<sdl3::WindowInfo> lookup(SDL_WindowID id) {
  if (id == 3 || id == 0) return sdl3::WindowInfo{WindowId{7}, 0.5f, {200, 100}};
  return std::nullopt;
}

SDL_Event ev(SDL_EventType t) {
  SDL_Event e;
  SDL_zero(e);
  e.type = t;
  return e;
}

SDL_Event mouseButton(SDL_EventType t, Uint8 button, float x, float y, SDL_MouseID which = 1) {
  SDL_Event e = ev(t);
  e.button.windowID = 3;
  e.button.which = which;
  e.button.button = button;
  e.button.down = t == SDL_EVENT_MOUSE_BUTTON_DOWN;
  e.button.x = x;
  e.button.y = y;
  return e;
}

PointerEvent pointer(const std::optional<sdl3::Translated>& t) {
  REQUIRE(t.has_value());
  const auto* p = std::get_if<PointerEvent>(&t->event);
  REQUIRE(p != nullptr);
  return *p;
}

SDL_Event keyEvent(SDL_Keycode k, SDL_Keymod mod, bool down = true, bool repeat = false) {
  SDL_Event e = ev(down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP);
  e.key.windowID = 3;
  e.key.key = k;
  e.key.mod = mod;
  e.key.down = down;
  e.key.repeat = repeat;
  return e;
}

struct CountingRenderer : RendererBackend {
  int renders = 0;
  void createTexture(TextureId, const TextureDesc&, std::span<const std::byte>) override {}
  void updateTexture(TextureId, int, int, int, int, std::span<const std::byte>) override {}
  void destroyTexture(TextureId) override {}
  void render(std::span<const FrameOutput>) override { ++renders; }
};

}  // namespace

TEST_CASE("mouse buttons follow DOM numbering and positions scale to logical units") {
  for (int b = 1; b <= 3; ++b) {
    auto t = sdl3::translateEvent(mouseButton(SDL_EVENT_MOUSE_BUTTON_DOWN, static_cast<Uint8>(b), 10, 20), lookup);
    PointerEvent p = pointer(t);
    CHECK(t->window == WindowId{7});
    CHECK(p.action == PointerAction::Down);
    CHECK(p.type == PointerType::Mouse);
    CHECK(p.pos.x == 5.0f);
    CHECK(p.pos.y == 10.0f);
    CHECK(p.button == b - 1);
    CHECK(p.pointerId == 0);
  }
  CHECK(pointer(sdl3::translateEvent(mouseButton(SDL_EVENT_MOUSE_BUTTON_UP, 1, 10, 20), lookup)).action ==
        PointerAction::Up);
  SDL_Event m = ev(SDL_EVENT_MOUSE_MOTION);
  m.motion.windowID = 3;
  m.motion.x = 40;
  m.motion.y = 8;
  PointerEvent mp = pointer(sdl3::translateEvent(m, lookup));
  CHECK(mp.action == PointerAction::Move);
  CHECK(mp.pos.x == 20.0f);
  CHECK(mp.pos.y == 4.0f);
  SDL_Event l = ev(SDL_EVENT_WINDOW_MOUSE_LEAVE);
  l.window.windowID = 3;
  CHECK(pointer(sdl3::translateEvent(l, lookup)).action == PointerAction::Leave);
}

TEST_CASE("synthetic mouse and touch events are dropped") {
  CHECK(!sdl3::translateEvent(mouseButton(SDL_EVENT_MOUSE_BUTTON_DOWN, 1, 1, 1, SDL_TOUCH_MOUSEID), lookup));
  CHECK(!sdl3::translateEvent(mouseButton(SDL_EVENT_MOUSE_BUTTON_UP, 1, 1, 1, SDL_PEN_MOUSEID), lookup));
  SDL_Event m = ev(SDL_EVENT_MOUSE_MOTION);
  m.motion.windowID = 3;
  m.motion.which = SDL_TOUCH_MOUSEID;
  CHECK(!sdl3::translateEvent(m, lookup));
  m.motion.which = SDL_PEN_MOUSEID;
  CHECK(!sdl3::translateEvent(m, lookup));
  SDL_Event f = ev(SDL_EVENT_FINGER_DOWN);
  f.tfinger.windowID = 3;
  f.tfinger.touchID = SDL_MOUSE_TOUCHID;
  CHECK(!sdl3::translateEvent(f, lookup));
  f.tfinger.touchID = SDL_PEN_TOUCHID;
  CHECK(!sdl3::translateEvent(f, lookup));
}

TEST_CASE("touch uses normalized coordinates and its own pointer ids") {
  SDL_Event f = ev(SDL_EVENT_FINGER_DOWN);
  f.tfinger.windowID = 3;
  f.tfinger.touchID = 5;
  f.tfinger.fingerID = 0;
  f.tfinger.x = 0.5f;
  f.tfinger.y = 0.25f;
  PointerEvent p = pointer(sdl3::translateEvent(f, lookup));
  CHECK(p.action == PointerAction::Down);
  CHECK(p.type == PointerType::Touch);
  CHECK(p.pos.x == 100.0f);
  CHECK(p.pos.y == 25.0f);
  CHECK(p.button == 0);
  CHECK(p.pointerId == sdl3::kTouchPointerBit);
  f.type = SDL_EVENT_FINGER_CANCELED;
  CHECK(pointer(sdl3::translateEvent(f, lookup)).action == PointerAction::Cancel);
  f.type = SDL_EVENT_FINGER_UP;
  CHECK(pointer(sdl3::translateEvent(f, lookup)).action == PointerAction::Up);
  f.type = SDL_EVENT_FINGER_MOTION;
  f.tfinger.fingerID = 2;
  PointerEvent mv = pointer(sdl3::translateEvent(f, lookup));
  CHECK(mv.action == PointerAction::Move);
  CHECK(mv.pointerId == (sdl3::kTouchPointerBit | 2));
}

TEST_CASE("pen tip, barrel button and proximity") {
  SDL_Event t = ev(SDL_EVENT_PEN_DOWN);
  t.ptouch.windowID = 3;
  t.ptouch.which = 9;
  t.ptouch.x = 10;
  t.ptouch.y = 20;
  t.ptouch.down = true;
  PointerEvent d = pointer(sdl3::translateEvent(t, lookup));
  CHECK(d.action == PointerAction::Down);
  CHECK(d.type == PointerType::Pen);
  CHECK(d.button == 0);
  CHECK(d.pointerId == (sdl3::kPenPointerBit | 9));
  CHECK(d.pos.x == 5.0f);
  CHECK(d.pos.y == 10.0f);
  t.type = SDL_EVENT_PEN_UP;
  CHECK(pointer(sdl3::translateEvent(t, lookup)).action == PointerAction::Up);

  SDL_Event b = ev(SDL_EVENT_PEN_BUTTON_DOWN);
  b.pbutton.windowID = 3;
  b.pbutton.which = 9;
  b.pbutton.button = 1;
  CHECK(pointer(sdl3::translateEvent(b, lookup)).button == 2);
  b.pbutton.button = 2;
  CHECK(pointer(sdl3::translateEvent(b, lookup)).button == 4);
  b.type = SDL_EVENT_PEN_BUTTON_UP;
  CHECK(pointer(sdl3::translateEvent(b, lookup)).action == PointerAction::Up);

  SDL_Event m = ev(SDL_EVENT_PEN_MOTION);
  m.pmotion.windowID = 3;
  m.pmotion.which = 9;
  CHECK(pointer(sdl3::translateEvent(m, lookup)).action == PointerAction::Move);
  SDL_Event o = ev(SDL_EVENT_PEN_PROXIMITY_OUT);
  o.pproximity.windowID = 3;
  o.pproximity.which = 9;
  PointerEvent l = pointer(sdl3::translateEvent(o, lookup));
  CHECK(l.action == PointerAction::Leave);
  CHECK(l.type == PointerType::Pen);
}

TEST_CASE("keys map by keycode with modifiers, unknown keys are kept") {
  auto t = sdl3::translateEvent(keyEvent(SDLK_C, SDL_KMOD_LCTRL), lookup);
  REQUIRE(t.has_value());
  const auto* k = std::get_if<KeyEvent>(&t->event);
  REQUIRE(k != nullptr);
  CHECK(k->key == Key::C);
  CHECK(k->down);
  CHECK(!k->repeat);
  CHECK(k->mods.ctrl);
  CHECK(!k->mods.shift);

  auto kp = sdl3::translateEvent(keyEvent(SDLK_KP_ENTER, SDL_KMOD_NONE, false), lookup);
  const auto* kk = std::get_if<KeyEvent>(&kp->event);
  REQUIRE(kk != nullptr);
  CHECK(kk->key == Key::Enter);
  CHECK(!kk->down);

  auto f5 = sdl3::translateEvent(keyEvent(SDLK_MEDIA_PLAY, SDL_KMOD_NONE, true, true), lookup);
  const auto* kf = std::get_if<KeyEvent>(&f5->event);
  REQUIRE(kf != nullptr);
  CHECK(kf->key == Key::Unknown);
  CHECK(kf->repeat);

  CHECK(sdl3::keyFromSdl(SDLK_TAB) == Key::Tab);
  CHECK(sdl3::keyFromSdl(SDLK_RETURN) == Key::Enter);
  CHECK(sdl3::keyFromSdl(SDLK_RETURN2) == Key::Enter);
  CHECK(sdl3::keyFromSdl(SDLK_Z) == Key::Z);
  CHECK(sdl3::keyFromSdl(SDLK_BACKSPACE) == Key::Backspace);
  const Modifiers m = sdl3::modsFromSdl(SDL_KMOD_RSHIFT | SDL_KMOD_LALT | SDL_KMOD_RGUI);
  CHECK(m.shift);
  CHECK(!m.ctrl);
  CHECK(m.alt);
  CHECK(m.super);
}

TEST_CASE("AC_BACK maps to Key::Back") {
  CHECK(sdl3::keyFromSdl(SDLK_AC_BACK) == Key::Back);
  auto t = sdl3::translateEvent(keyEvent(SDLK_AC_BACK, SDL_KMOD_NONE), lookup);
  REQUIRE(t.has_value());
  const auto* k = std::get_if<KeyEvent>(&t->event);
  REQUIRE(k != nullptr);
  CHECK(k->key == Key::Back);
  CHECK(k->down);
}

TEST_CASE("page keys map to PageUp and PageDown") {
  CHECK(sdl3::keyFromSdl(SDLK_PAGEUP) == Key::PageUp);
  CHECK(sdl3::keyFromSdl(SDLK_PAGEDOWN) == Key::PageDown);
  auto t = sdl3::translateEvent(keyEvent(SDLK_PAGEDOWN, SDL_KMOD_SHIFT), lookup);
  REQUIRE(t.has_value());
  const auto* k = std::get_if<KeyEvent>(&t->event);
  REQUIRE(k != nullptr);
  CHECK(k->key == Key::PageDown);
  CHECK(k->mods.shift);
}

TEST_CASE("text input carries UTF-8") {
  SDL_Event e = ev(SDL_EVENT_TEXT_INPUT);
  e.text.windowID = 3;
  e.text.text = "\xC3\xA9";
  auto t = sdl3::translateEvent(e, lookup);
  REQUIRE(t.has_value());
  const auto* x = std::get_if<TextInputEvent>(&t->event);
  REQUIRE(x != nullptr);
  CHECK(x->utf8 == "\xC3\xA9");
}

TEST_CASE("text editing events carry the composition and its cursor") {
  SDL_Event e = ev(SDL_EVENT_TEXT_EDITING);
  e.edit.windowID = 3;
  e.edit.text = "\xE3\x81\x8B";
  e.edit.start = 1;
  e.edit.length = 0;
  auto t = sdl3::translateEvent(e, lookup);
  REQUIRE(t.has_value());
  const auto* x = std::get_if<TextEditingEvent>(&t->event);
  REQUIRE(x != nullptr);
  CHECK(x->utf8 == "\xE3\x81\x8B");
  CHECK(x->cursor == 1);
  CHECK(x->length == 0);
  // An ended composition: no text, cursor and length unset.
  e.edit.text = nullptr;
  e.edit.start = -1;
  e.edit.length = -1;
  t = sdl3::translateEvent(e, lookup);
  REQUIRE(t.has_value());
  x = std::get_if<TextEditingEvent>(&t->event);
  REQUIRE(x != nullptr);
  CHECK(x->utf8.empty());
  CHECK(x->cursor == -1);
  CHECK(x->length == -1);
}

TEST_CASE("gamepad buttons go to lookup(0) and unmapped buttons are dropped") {
  SDL_Event e = ev(SDL_EVENT_GAMEPAD_BUTTON_DOWN);
  e.gbutton.which = 4;
  e.gbutton.button = SDL_GAMEPAD_BUTTON_SOUTH;
  e.gbutton.down = true;
  auto t = sdl3::translateEvent(e, lookup);
  REQUIRE(t.has_value());
  CHECK(t->window == WindowId{7});
  const auto* g = std::get_if<GamepadEvent>(&t->event);
  REQUIRE(g != nullptr);
  CHECK(g->button == GamepadButton::A);
  CHECK(g->down);
  CHECK(g->gamepadId == 4);
  e.type = SDL_EVENT_GAMEPAD_BUTTON_UP;
  e.gbutton.down = false;
  e.gbutton.button = SDL_GAMEPAD_BUTTON_DPAD_LEFT;
  auto t2 = sdl3::translateEvent(e, lookup);
  REQUIRE(t2.has_value());
  g = std::get_if<GamepadEvent>(&t2->event);
  REQUIRE(g != nullptr);
  CHECK(g->button == GamepadButton::DPadLeft);
  CHECK(!g->down);
  e.gbutton.button = SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1;
  CHECK(!sdl3::translateEvent(e, lookup));
  CHECK(sdl3::gamepadButtonFromSdl(SDL_GAMEPAD_BUTTON_WEST) == GamepadButton::X);
  CHECK(sdl3::gamepadButtonFromSdl(SDL_GAMEPAD_BUTTON_NORTH) == GamepadButton::Y);
  CHECK(!sdl3::gamepadButtonFromSdl(SDL_GAMEPAD_BUTTON_LEFT_PADDLE1));
  // No window at all: dropped.
  auto none = [](SDL_WindowID) -> std::optional<sdl3::WindowInfo> { return std::nullopt; };
  e.gbutton.button = SDL_GAMEPAD_BUTTON_SOUTH;
  CHECK(!sdl3::translateEvent(e, none));
}

TEST_CASE("stick and trigger axes are normalised for lookup(0)") {
  SDL_Event e = ev(SDL_EVENT_GAMEPAD_AXIS_MOTION);
  e.gaxis.which = 6;
  e.gaxis.axis = SDL_GAMEPAD_AXIS_LEFTX;
  e.gaxis.value = 32767;
  auto t = sdl3::translateEvent(e, lookup);
  REQUIRE(t.has_value());
  CHECK(t->window == WindowId{7});
  const auto* a = std::get_if<GamepadAxisEvent>(&t->event);
  REQUIRE(a != nullptr);
  CHECK(a->axis == GamepadAxis::LeftX);
  CHECK(a->value == doctest::Approx(1.0f));
  CHECK(a->gamepadId == 6);
  e.gaxis.axis = SDL_GAMEPAD_AXIS_RIGHTY;
  e.gaxis.value = -32768;
  t = sdl3::translateEvent(e, lookup);
  REQUIRE(t.has_value());
  a = std::get_if<GamepadAxisEvent>(&t->event);
  REQUIRE(a != nullptr);
  CHECK(a->axis == GamepadAxis::RightY);
  CHECK(a->value == -1.0f);
  e.gaxis.axis = SDL_GAMEPAD_AXIS_LEFT_TRIGGER;
  e.gaxis.value = 16384;
  t = sdl3::translateEvent(e, lookup);
  REQUIRE(t.has_value());
  a = std::get_if<GamepadAxisEvent>(&t->event);
  REQUIRE(a != nullptr);
  CHECK(a->axis == GamepadAxis::LeftTrigger);
  CHECK(a->value == doctest::Approx(0.5f).epsilon(0.001));
  e.gaxis.axis = SDL_GAMEPAD_AXIS_RIGHT_TRIGGER;
  e.gaxis.value = -100;
  t = sdl3::translateEvent(e, lookup);
  REQUIRE(t.has_value());
  a = std::get_if<GamepadAxisEvent>(&t->event);
  REQUIRE(a != nullptr);
  CHECK(a->axis == GamepadAxis::RightTrigger);
  CHECK(a->value == 0.0f);
  e.gaxis.axis = 99;
  CHECK(!sdl3::translateEvent(e, lookup));
}

TEST_CASE("stick clicks, guide, misc and touchpad buttons are mapped") {
  CHECK(sdl3::gamepadButtonFromSdl(SDL_GAMEPAD_BUTTON_LEFT_STICK) == GamepadButton::LeftStick);
  CHECK(sdl3::gamepadButtonFromSdl(SDL_GAMEPAD_BUTTON_RIGHT_STICK) == GamepadButton::RightStick);
  CHECK(sdl3::gamepadButtonFromSdl(SDL_GAMEPAD_BUTTON_GUIDE) == GamepadButton::Guide);
  CHECK(sdl3::gamepadButtonFromSdl(SDL_GAMEPAD_BUTTON_MISC1) == GamepadButton::Misc);
  CHECK(sdl3::gamepadButtonFromSdl(SDL_GAMEPAD_BUTTON_TOUCHPAD) == GamepadButton::Touchpad);
  CHECK(!sdl3::gamepadButtonFromSdl(SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1));
  CHECK(!sdl3::gamepadButtonFromSdl(SDL_GAMEPAD_BUTTON_LEFT_PADDLE2));
}

TEST_CASE("wheel delta undoes the flipped direction") {
  SDL_Event e = ev(SDL_EVENT_MOUSE_WHEEL);
  e.wheel.windowID = 3;
  e.wheel.x = 0;
  e.wheel.y = 1;
  e.wheel.mouse_x = 10;
  e.wheel.mouse_y = 20;
  e.wheel.direction = SDL_MOUSEWHEEL_FLIPPED;
  auto t = sdl3::translateEvent(e, lookup);
  REQUIRE(t.has_value());
  const auto* s = std::get_if<ScrollEvent>(&t->event);
  REQUIRE(s != nullptr);
  CHECK(s->delta.x == 0.0f);
  CHECK(s->delta.y == -1.0f);
  CHECK(s->pos.x == 5.0f);
  CHECK(s->pos.y == 10.0f);
  e.wheel.direction = SDL_MOUSEWHEEL_NORMAL;
  CHECK(std::get<ScrollEvent>(sdl3::translateEvent(e, lookup)->event).delta.y == 1.0f);
}

TEST_CASE("wheel events SDL synthesizes from touch or pen are dropped") {
  SDL_Event e = ev(SDL_EVENT_MOUSE_WHEEL);
  e.wheel.windowID = 3;
  e.wheel.y = 1;
  e.wheel.which = 1;
  CHECK(sdl3::translateEvent(e, lookup).has_value());
  for (SDL_MouseID synthetic : {SDL_TOUCH_MOUSEID, SDL_PEN_MOUSEID}) {
    e.wheel.which = synthetic;
    CHECK(!sdl3::translateEvent(e, lookup));
  }
}

TEST_CASE("events for unknown windows are dropped") {
  SDL_Event e = mouseButton(SDL_EVENT_MOUSE_BUTTON_DOWN, 1, 1, 1);
  e.button.windowID = 99;
  CHECK(!sdl3::translateEvent(e, lookup));
  SDL_Event k = keyEvent(SDLK_A, SDL_KMOD_NONE);
  k.key.windowID = 99;
  CHECK(!sdl3::translateEvent(k, lookup));
  CHECK(!sdl3::translateEvent(ev(SDL_EVENT_QUIT), lookup));
}

TEST_CASE("lifecycle events suspend and resume the context") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  CountingRenderer r;
  ctx.setRenderer(&r);
  ctx.createWindow({.title = "A", .size{100, 100}});
  ctx.render();
  const int base = r.renders;
  CHECK(p.processEvent(ctx, ev(SDL_EVENT_DID_ENTER_BACKGROUND)));
  ctx.requestRedraw();
  ctx.render();
  CHECK(r.renders == base);
  CHECK(p.processEvent(ctx, ev(SDL_EVENT_WILL_ENTER_FOREGROUND)));
  CHECK(ctx.needsRedraw());
  ctx.render();
  CHECK(r.renders == base + 1);
}

TEST_CASE("the lifecycle event watch records state that the next processEvent applies") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  CountingRenderer r;
  ctx.setRenderer(&r);
  ctx.createWindow({.title = "A", .size{100, 100}});
  ctx.render();
  const int base = r.renders;
  SDL_Event bg = ev(SDL_EVENT_DID_ENTER_BACKGROUND);
  REQUIRE(SDL_PushEvent(&bg));
  // The watch runs inside SDL_PushEvent but must not touch the context.
  ctx.requestRedraw();
  ctx.render();
  CHECK(r.renders == base + 1);
  // An unrelated event applies the recorded state.
  CHECK(!p.processEvent(ctx, ev(SDL_EVENT_KEYMAP_CHANGED)));
  ctx.requestRedraw();
  ctx.render();
  CHECK(r.renders == base + 1);
  SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
}

TEST_CASE("background then foreground pushed back to back leaves the context running") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  CountingRenderer r;
  ctx.setRenderer(&r);
  ctx.createWindow({.title = "A", .size{100, 100}});
  ctx.render();
  const int base = r.renders;
  SDL_PumpEvents();
  SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
  SDL_Event bg = ev(SDL_EVENT_DID_ENTER_BACKGROUND), fg = ev(SDL_EVENT_WILL_ENTER_FOREGROUND);
  REQUIRE(SDL_PushEvent(&bg));
  REQUIRE(SDL_PushEvent(&fg));
  // The watch pushed the wake event while SDL ran it, before SDL queued the background copy, so
  // the wake event comes first (the foreground push found it pending). The watch keeps only the
  // latest state, foreground: processing the wake event applies it and leaves the context running.
  SDL_Event e;
  REQUIRE(SDL_PollEvent(&e));
  CHECK(e.type == p.wakeEventType());
  CHECK(p.processEvent(ctx, e));
  ctx.requestRedraw();
  ctx.render();
  CHECK(r.renders == base + 1);
  // The queued events then suspend and resume in order.
  REQUIRE(SDL_PollEvent(&e));
  CHECK(e.type == SDL_EVENT_DID_ENTER_BACKGROUND);
  CHECK(p.processEvent(ctx, e));
  ctx.requestRedraw();
  ctx.render();
  CHECK(r.renders == base + 1);
  REQUIRE(SDL_PollEvent(&e));
  CHECK(e.type == SDL_EVENT_WILL_ENTER_FOREGROUND);
  CHECK(p.processEvent(ctx, e));
  CHECK(ctx.needsRedraw());
  ctx.render();
  CHECK(r.renders == base + 2);
  SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
}

TEST_CASE("pixel size and display scale changes resize the context window") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  Window& w = ctx.createWindow({.title = "W", .size{320, 200}});
  SDL_Window* s = p.openWindow(w);
  REQUIRE(s != nullptr);
  SDL_SetWindowSize(s, 500, 400);
  SDL_SyncWindow(s);
  SDL_Event e = ev(SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED);
  e.window.windowID = SDL_GetWindowID(s);
  CHECK(p.processEvent(ctx, e));
  CHECK(w.size().w == 500.0f);
  CHECK(w.size().h == 400.0f);
  SDL_SetWindowSize(s, 300, 250);
  SDL_SyncWindow(s);
  e.type = SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED;
  CHECK(p.processEvent(ctx, e));
  CHECK(w.size().w == 300.0f);
}

TEST_CASE("swapping the window's width and height re-lays out the root") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  Window& w = ctx.createWindow({.title = "W", .size{400, 800}});
  SDL_Window* s = p.openWindow(w);
  REQUIRE(s != nullptr);
  p.syncWindows(ctx);
  ctx.update(0);
  REQUIRE(w.root().bounds().w == doctest::Approx(400));
  SDL_SetWindowSize(s, 800, 400);
  SDL_SyncWindow(s);
  // Drop the window events the resize queued: only the orientation event may re-sync.
  SDL_PumpEvents();
  SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
  REQUIRE(w.size().w == doctest::Approx(400));
  SDL_Event e = ev(SDL_EVENT_DISPLAY_ORIENTATION);
  e.display.displayID = SDL_GetDisplayForWindow(s);
  e.display.data1 = SDL_ORIENTATION_LANDSCAPE;
  CHECK(p.processEvent(ctx, e));
  CHECK(w.size().w == doctest::Approx(800));
  CHECK(w.size().h == doctest::Approx(400));
  ctx.update(0);
  CHECK(w.root().bounds().w == doctest::Approx(800));
  CHECK(w.root().bounds().h == doctest::Approx(400));
}

TEST_CASE("safe-area, resize and content-scale events re-sync the windows") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  Window& w = ctx.createWindow({.title = "W", .size{320, 200}});
  SDL_Window* s = p.openWindow(w);
  REQUIRE(s != nullptr);
  int size = 330;
  for (SDL_EventType t : {SDL_EVENT_WINDOW_SAFE_AREA_CHANGED, SDL_EVENT_WINDOW_RESIZED,
                          SDL_EVENT_DISPLAY_CONTENT_SCALE_CHANGED}) {
    CAPTURE(t);
    SDL_SetWindowSize(s, size, 200);
    SDL_SyncWindow(s);
    SDL_Event e = ev(t);
    if (t == SDL_EVENT_DISPLAY_CONTENT_SCALE_CHANGED)
      e.display.displayID = SDL_GetDisplayForWindow(s);
    else
      e.window.windowID = SDL_GetWindowID(s);
    CHECK(p.processEvent(ctx, e));
    CHECK(w.size().w == doctest::Approx(static_cast<float>(size)));
    size += 10;
  }
}

TEST_CASE("close requests and expose events") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  Window& w = ctx.createWindow({.title = "W", .size{320, 200}});
  SDL_Window* s = p.openWindow(w);
  REQUIRE(s != nullptr);
  std::optional<WindowId> closed;
  p.setCloseRequestHandler([&](WindowId id) { closed = id; });
  SDL_Event c = ev(SDL_EVENT_WINDOW_CLOSE_REQUESTED);
  c.window.windowID = SDL_GetWindowID(s);
  CHECK(p.processEvent(ctx, c));
  REQUIRE(closed.has_value());
  CHECK(*closed == w.id());
  ctx.render();
  CHECK(!ctx.needsRedraw());
  SDL_Event x = ev(SDL_EVENT_WINDOW_EXPOSED);
  x.window.windowID = SDL_GetWindowID(s);
  CHECK(p.processEvent(ctx, x));
  CHECK(ctx.needsRedraw());
}

TEST_CASE("a click delivered through processEvent clicks a Button") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  Window& w = ctx.createWindow({.title = "W", .size{200, 100}});
  SDL_Window* s = p.openWindow(w);
  REQUIRE(s != nullptr);
  int clicks = 0;
  w.root().add<Button>("Go").onClick([&] { ++clicks; });
  ctx.update(0);
  const SDL_WindowID id = SDL_GetWindowID(s);
  SDL_Event unknown = mouseButton(SDL_EVENT_MOUSE_BUTTON_DOWN, 1, 5, 5);
  unknown.button.windowID = id + 1000;
  CHECK(p.processEvent(ctx, unknown) == false);
  SDL_Event d = mouseButton(SDL_EVENT_MOUSE_BUTTON_DOWN, 1, 5, 5);
  d.button.windowID = id;
  SDL_Event u = mouseButton(SDL_EVENT_MOUSE_BUTTON_UP, 1, 5, 5);
  u.button.windowID = id;
  CHECK(p.processEvent(ctx, d));
  CHECK(p.processEvent(ctx, u));
  ctx.update(0);
  CHECK(clicks == 1);
}

TEST_CASE("GAMEPAD_ADDED for a missing joystick is ignored") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  SDL_Event e = ev(SDL_EVENT_GAMEPAD_ADDED);
  e.gdevice.which = 12345;
  CHECK(p.processEvent(ctx, e));
  e.type = SDL_EVENT_GAMEPAD_REMOVED;
  CHECK(p.processEvent(ctx, e));
}

TEST_CASE("sdl3: keyFromSdl maps letters, digits, function keys and punctuation") {
  CHECK(sdl3::keyFromSdl(SDLK_B) == Key::B);
  CHECK(sdl3::keyFromSdl(SDLK_Y) == Key::Y);
  CHECK(sdl3::keyFromSdl(SDLK_0) == Key::Num0);
  CHECK(sdl3::keyFromSdl(SDLK_9) == Key::Num9);
  CHECK(sdl3::keyFromSdl(SDLK_F1) == Key::F1);
  CHECK(sdl3::keyFromSdl(SDLK_F12) == Key::F12);
  CHECK(sdl3::keyFromSdl(SDLK_F13) == Key::F13);
  CHECK(sdl3::keyFromSdl(SDLK_MINUS) == Key::Minus);
  CHECK(sdl3::keyFromSdl(SDLK_GRAVE) == Key::Grave);
  CHECK(sdl3::keyFromSdl(SDLK_INSERT) == Key::Insert);
  CHECK(sdl3::keyFromSdl(SDLK_APPLICATION) == Key::Menu);
  CHECK(sdl3::keyFromSdl(SDLK_A) == Key::A);
  CHECK(sdl3::keyFromSdl(SDLK_AC_BACK) == Key::Back);
}

TEST_CASE("sdl3: modifier, keypad and extra keys map") {
  const std::pair<SDL_Keycode, Key> keys[] = {
      {SDLK_LSHIFT, Key::LeftShift},   {SDLK_RSHIFT, Key::RightShift},
      {SDLK_LCTRL, Key::LeftCtrl},     {SDLK_RCTRL, Key::RightCtrl},
      {SDLK_LALT, Key::LeftAlt},       {SDLK_RALT, Key::RightAlt},
      {SDLK_LGUI, Key::LeftSuper},     {SDLK_RGUI, Key::RightSuper},
      {SDLK_CAPSLOCK, Key::CapsLock},  {SDLK_KP_0, Key::Keypad0},
      {SDLK_KP_1, Key::Keypad1},       {SDLK_KP_2, Key::Keypad2},
      {SDLK_KP_3, Key::Keypad3},       {SDLK_KP_4, Key::Keypad4},
      {SDLK_KP_5, Key::Keypad5},       {SDLK_KP_6, Key::Keypad6},
      {SDLK_KP_7, Key::Keypad7},       {SDLK_KP_8, Key::Keypad8},
      {SDLK_KP_9, Key::Keypad9},       {SDLK_KP_PERIOD, Key::KeypadDecimal},
      {SDLK_KP_DIVIDE, Key::KeypadDivide},
      {SDLK_KP_MULTIPLY, Key::KeypadMultiply},
      {SDLK_KP_MINUS, Key::KeypadSubtract},
      {SDLK_KP_PLUS, Key::KeypadAdd},  {SDLK_NUMLOCKCLEAR, Key::NumLock},
      {SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_NONUSBACKSLASH), Key::NonUsBackslash},
      {SDLK_PRINTSCREEN, Key::PrintScreen},
      {SDLK_SCROLLLOCK, Key::ScrollLock},
      {SDLK_PAUSE, Key::Pause},        {SDLK_F13, Key::F13},
      {SDLK_F14, Key::F14},            {SDLK_F15, Key::F15},
      {SDLK_F16, Key::F16},            {SDLK_F17, Key::F17},
      {SDLK_F18, Key::F18},            {SDLK_F19, Key::F19},
      {SDLK_F20, Key::F20},            {SDLK_F21, Key::F21},
      {SDLK_F22, Key::F22},            {SDLK_F23, Key::F23},
      {SDLK_F24, Key::F24},
  };
  for (const auto& [code, key] : keys) {
    CAPTURE(code);
    CHECK(sdl3::keyFromSdl(code) == key);
  }
  for (int k = static_cast<int>(Key::LeftShift); k <= static_cast<int>(Key::F24); ++k) {
    const Key key = static_cast<Key>(k);
    CAPTURE(k);
    CHECK(isModifierKey(key) == (key >= Key::LeftShift && key <= Key::RightSuper));
  }
  CHECK_FALSE(isModifierKey(Key::Unknown));
  CHECK_FALSE(isModifierKey(Key::CapsLock));
}

TEST_CASE("sdl3: a key event tells its place") {
  SDL_Event e = keyEvent(SDLK_Z, SDL_KMOD_NONE);
  e.key.scancode = SDL_SCANCODE_W;
  auto t = sdl3::translateEvent(e, lookup);
  REQUIRE(t.has_value());
  const auto* k = std::get_if<KeyEvent>(&t->event);
  REQUIRE(k != nullptr);
  CHECK(k->key == Key::Z);
  CHECK(k->position == Key::W);

  // An ISO keyboard's extra key under a layout that prints a character without a Key there.
  e = keyEvent(SDLK_LESS, SDL_KMOD_NONE);
  e.key.scancode = SDL_SCANCODE_NONUSBACKSLASH;
  t = sdl3::translateEvent(e, lookup);
  REQUIRE(t.has_value());
  k = std::get_if<KeyEvent>(&t->event);
  REQUIRE(k != nullptr);
  CHECK(k->key == Key::NonUsBackslash);
  CHECK(k->position == Key::NonUsBackslash);

  const std::pair<SDL_Scancode, Key> places[] = {
      {SDL_SCANCODE_A, Key::A},           {SDL_SCANCODE_Q, Key::Q},
      {SDL_SCANCODE_1, Key::Num1},        {SDL_SCANCODE_0, Key::Num0},
      {SDL_SCANCODE_RETURN, Key::Enter},  {SDL_SCANCODE_KP_ENTER, Key::Enter},
      {SDL_SCANCODE_LSHIFT, Key::LeftShift},
      {SDL_SCANCODE_RGUI, Key::RightSuper},
      {SDL_SCANCODE_KP_0, Key::Keypad0},  {SDL_SCANCODE_KP_9, Key::Keypad9},
      {SDL_SCANCODE_NONUSHASH, Key::Backslash},
      {SDL_SCANCODE_F1, Key::F1},         {SDL_SCANCODE_F24, Key::F24},
      {SDL_SCANCODE_APPLICATION, Key::Menu},
      {SDL_SCANCODE_AC_BACK, Key::Back},  {SDL_SCANCODE_MEDIA_PLAY, Key::Unknown},
      {SDL_SCANCODE_UNKNOWN, Key::Unknown},
  };
  for (const auto& [code, key] : places) {
    CAPTURE(static_cast<int>(code));
    CHECK(sdl3::positionFromSdl(code) == key);
  }
}

TEST_CASE("sdl3: a modifier key without a modifier's keycode is named by its place") {
  // AltGr layouts report the right Alt key as SDLK_MODE, some layouts the Super keys as Meta.
  const std::pair<std::pair<SDL_Keycode, SDL_Scancode>, Key> keys[] = {
      {{SDLK_MODE, SDL_SCANCODE_RALT}, Key::RightAlt},
      {{SDLK_LMETA, SDL_SCANCODE_LGUI}, Key::LeftSuper},
      {{SDLK_RMETA, SDL_SCANCODE_RGUI}, Key::RightSuper},
  };
  for (const auto& [in, key] : keys) {
    CAPTURE(in.first);
    SDL_Event e = keyEvent(in.first, SDL_KMOD_MODE);
    e.key.scancode = in.second;
    const auto t = sdl3::translateEvent(e, lookup);
    REQUIRE(t.has_value());
    const auto* k = std::get_if<KeyEvent>(&t->event);
    REQUIRE(k != nullptr);
    CHECK(k->key == key);
    CHECK(k->position == key);
    CHECK_FALSE(k->mods.alt);  // AltGr types text
  }
  // A key that is no modifier stays without a name.
  SDL_Event e = keyEvent(SDLK_MODE, SDL_KMOD_NONE);
  e.key.scancode = SDL_SCANCODE_CAPSLOCK;
  const auto t = sdl3::translateEvent(e, lookup);
  REQUIRE(t.has_value());
  CHECK(std::get<KeyEvent>(t->event).key == Key::Unknown);
}

TEST_CASE("sdl3: keyAt asks the layout what is printed at a place") {
  // A French keyboard: Z where US has W, and an e with an acute accent where US has 2.
  const auto french = [](SDL_Scancode s) -> SDL_Keycode {
    if (s == SDL_SCANCODE_W) return SDLK_Z;
    if (s == SDL_SCANCODE_2) return 0xE9;
    return SDLK_UNKNOWN;
  };
  CHECK(sdl3::detail::keyAt(Key::W, french) == Key::Z);
  CHECK(sdl3::detail::keyAt(Key::Num2, french) == Key::Num2);  // no Key: the place itself
  CHECK(sdl3::detail::keyAt(Key::Unknown, french) == Key::Unknown);
}

TEST_CASE("sdl3: keyLabel gives the text printed at a place") {
  const auto french = [](SDL_Scancode s) -> SDL_Keycode {
    switch (s) {
      case SDL_SCANCODE_W: return SDLK_Z;
      case SDL_SCANCODE_2: return 0xE9;            // e with an acute accent
      case SDL_SCANCODE_0: return 0xE0;            // a with a grave accent
      case SDL_SCANCODE_9: return 0xE7;            // c with a cedilla
      case SDL_SCANCODE_APOSTROPHE: return 0xF9;   // u with a grave accent
      case SDL_SCANCODE_BACKSLASH: return SDLK_ASTERISK;
      case SDL_SCANCODE_SPACE: return SDLK_SPACE;
      case SDL_SCANCODE_KP_5: return SDLK_KP_5;
      default: return SDL_SCANCODE_TO_KEYCODE(s);
    }
  };
  using sdl3::detail::keyLabel;
  CHECK(keyLabel(Key::W, french) == "Z");
  CHECK(keyLabel(Key::Num2, french) == "\u00C9");
  CHECK(keyLabel(Key::Num0, french) == "\u00C0");
  CHECK(keyLabel(Key::Num9, french) == "\u00C7");
  CHECK(keyLabel(Key::Apostrophe, french) == "\u00D9");
  CHECK(keyLabel(Key::Backslash, french) == "*");
  for (const Key named : {Key::Unknown, Key::Space, Key::Keypad5, Key::F1, Key::LeftShift, Key::Enter})
    CHECK(keyLabel(named, french).empty());

  const auto german = [](SDL_Scancode s) -> SDL_Keycode {
    switch (s) {
      case SDL_SCANCODE_Y: return SDLK_Z;
      case SDL_SCANCODE_SEMICOLON: return 0xF6;    // o with two dots
      case SDL_SCANCODE_APOSTROPHE: return 0xE4;   // a with two dots
      case SDL_SCANCODE_LEFTBRACKET: return 0xFC;  // u with two dots
      case SDL_SCANCODE_MINUS: return 0xDF;        // sharp s, shown as it is
      case SDL_SCANCODE_RETURN: return SDLK_RETURN;
      case SDL_SCANCODE_DELETE: return SDLK_DELETE;
      default: return SDLK_UNKNOWN;
    }
  };
  CHECK(keyLabel(Key::Y, german) == "Z");
  CHECK(keyLabel(Key::Semicolon, german) == "\u00D6");
  CHECK(keyLabel(Key::Apostrophe, german) == "\u00C4");
  CHECK(keyLabel(Key::LeftBracket, german) == "\u00DC");
  CHECK(keyLabel(Key::Minus, german) == "\u00DF");
  for (const Key none : {Key::Enter, Key::Delete, Key::Q}) CHECK(keyLabel(none, german).empty());
}

TEST_CASE("sdl3: the letters of a keyboard in upper case") {
  const std::pair<char32_t, char32_t> letters[] = {
      {U'a', U'A'}, {U'z', U'Z'}, {U'1', U'1'}, {0xB5, 0xB5}, {0xF7, 0xF7}, {0xFE, 0xDE}, {0xFF, 0x178},
      {0x105, 0x104}, {0x131, 0x131}, {0x142, 0x141}, {0x148, 0x147}, {0x149, 0x149}, {0x159, 0x158}, {0x17C, 0x17B},
      {0x1A1, 0x1A0}, {0x1B0, 0x1AF}, {0x219, 0x218}, {0x259, 0x18F}, {0x3AC, 0x386}, {0x3B1, 0x391}, {0x3C2, 0x3C2},
      {0x3C9, 0x3A9}, {0x3CC, 0x38C}, {0x3CE, 0x38F}, {0x430, 0x410}, {0x44F, 0x42F}, {0x451, 0x401}, {0x491, 0x490},
      {0x4CF, 0x4C0}, {0x4D9, 0x4D8}, {0x561, 0x531}, {0x5D0, 0x5D0}, {0x627, 0x627}, {0x1EA1, 0x1EA0}};
  for (const auto& [lower, upper] : letters) {
    CAPTURE(static_cast<unsigned>(lower));
    CHECK(sdl3::detail::upperLetter(lower) == upper);
    CHECK(sdl3::detail::upperLetter(upper) == upper);
  }
}

TEST_CASE("sdl3: keyAt names the key at a place") {
  // The default layout (no SDL window or keyboard here) is US: every place with a Key answers it.
  sdl3::Platform p;
  for (int k = static_cast<int>(Key::Unknown); k <= static_cast<int>(Key::F24); ++k) {
    CAPTURE(k);
    CHECK(p.keyAt(static_cast<Key>(k)) == static_cast<Key>(k));
  }
  CHECK(p.keyLabel(Key::W) == "W");
  CHECK(p.keyLabel(Key::Slash) == "/");
  CHECK(p.keyLabel(Key::Enter).empty());
}

TEST_CASE("mouse button clicks and modifiers are translated") {
  SDL_SetModState(SDL_KMOD_LSHIFT);
  SDL_Event e = mouseButton(SDL_EVENT_MOUSE_BUTTON_DOWN, 1, 10, 20);
  e.button.clicks = 2;
  PointerEvent p = pointer(sdl3::translateEvent(e, lookup));
  SDL_SetModState(SDL_KMOD_NONE);
  CHECK(p.clicks == 2);
  CHECK(p.mods.shift);
  CHECK_FALSE(p.mods.ctrl);
  PointerEvent q = pointer(sdl3::translateEvent(e, lookup));
  CHECK_FALSE(q.mods.shift);
}

TEST_CASE("drop events become OsDropEvents") {
  struct Case {
    SDL_EventType type;
    OsDropAction action;
    const char* data;
    std::string expected;
  };
  const Case cases[] = {
      {SDL_EVENT_DROP_BEGIN, OsDropAction::Begin, nullptr, ""},
      {SDL_EVENT_DROP_POSITION, OsDropAction::Move, nullptr, ""},
      {SDL_EVENT_DROP_FILE, OsDropAction::File, "/tmp/a.png", "/tmp/a.png"},
      {SDL_EVENT_DROP_TEXT, OsDropAction::Text, "hello", "hello"},
      {SDL_EVENT_DROP_COMPLETE, OsDropAction::Complete, nullptr, ""},
  };
  for (const Case& c : cases) {
    CAPTURE(static_cast<int>(c.type));
    SDL_Event e = ev(c.type);
    e.drop.windowID = 3;
    e.drop.x = 10;
    e.drop.y = 20;
    e.drop.data = c.data;
    auto t = sdl3::translateEvent(e, lookup);
    REQUIRE(t.has_value());
    CHECK(t->window == WindowId{7});
    const auto* d = std::get_if<OsDropEvent>(&t->event);
    REQUIRE(d != nullptr);
    CHECK(d->action == c.action);
    CHECK(d->pos.x == 5.0f);  // scaled like a mouse position (factor 0.5)
    CHECK(d->pos.y == 10.0f);
    CHECK(d->data == c.expected);
  }
  // A drop on an unknown window is dropped.
  SDL_Event e = ev(SDL_EVENT_DROP_FILE);
  e.drop.windowID = 99;
  e.drop.data = "x";
  CHECK_FALSE(sdl3::translateEvent(e, lookup).has_value());
  // windowID 0 is an app-level open request, not a drop on a window.
  e.drop.windowID = 0;
  CHECK_FALSE(sdl3::translateEvent(e, lookup).has_value());
}
