#include <doctest/doctest.h>

#include <atomic>
#include <cmath>
#include <cstddef>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <widgetbox/drag_drop.hpp>
#include <widgetbox/layout.hpp>
#include <widgetbox/popup.hpp>
#include <widgetbox/sdl3.hpp>
#include <widgetbox/text_field.hpp>
#include <widgetbox/widgets.hpp>

#include "platform_math.hpp"
#include "sdl_support.hpp"

using namespace wb;

namespace {
int windowCount() {
  int n = 0;
  SDL_Window** w = SDL_GetWindows(&n);
  SDL_free(w);
  return n;
}
}  // namespace

TEST_CASE("openWindow maps a context window to a hidden SDL window with its title and size") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  Window& w = ctx.createWindow({.title = "Main", .size{320, 200}});
  SDL_Window* s = p.openWindow(w);
  REQUIRE(s != nullptr);
  CHECK(std::string(SDL_GetWindowTitle(s)) == "Main");
  int sw = 0, sh = 0;
  SDL_GetWindowSize(s, &sw, &sh);
  CHECK(sw == 320);
  CHECK(sh == 200);
  CHECK((SDL_GetWindowFlags(s) & SDL_WINDOW_HIDDEN) != 0);
  CHECK(p.sdlWindow(w.id()) == s);
  auto id = p.windowId(SDL_GetWindowID(s));
  REQUIRE(id.has_value());
  CHECK(*id == w.id());
  CHECK(!p.windowId(SDL_GetWindowID(s) + 1000).has_value());
}

TEST_CASE("a detached context window gets an SDL window and destroyWindow destroys it") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  std::vector<WindowId> created, destroying;
  p.setWindowCreatedHandler([&](WindowId id, SDL_Window* s) {
    CHECK(s != nullptr);
    created.push_back(id);
  });
  p.setWindowDestroyingHandler([&](WindowId id, SDL_Window* s) {
    // The SDL window must still be alive when the callback runs.
    CHECK(SDL_GetWindowID(s) != 0);
    destroying.push_back(id);
  });
  ctx.setPlatform(&p);
  CHECK(p.supportsMultipleWindows());
  const int before = windowCount();
  Window& w = ctx.createWindow({.title = "Tool", .size{200, 100}, .detached = true});
  CHECK(windowCount() == before + 1);
  REQUIRE(created.size() == 1);
  CHECK(created[0] == w.id());
  CHECK(p.sdlWindow(w.id()) != nullptr);
  CHECK((SDL_GetWindowFlags(p.sdlWindow(w.id())) & SDL_WINDOW_HIDDEN) == 0);
  const WindowId id = w.id();
  ctx.destroyWindow(w);
  CHECK(windowCount() == before);
  REQUIRE(destroying.size() == 1);
  CHECK(destroying[0] == id);
  CHECK(p.sdlWindow(id) == nullptr);
  ctx.setPlatform(nullptr);
}

TEST_CASE("Window::setTitle and setScreenRect reach the SDL window") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  ctx.setPlatform(&p);
  // The offscreen driver ignores SDL_SetWindowPosition on a window that is shown, so the
  // position is checked on a hidden (openWindow) window; the platform path is the same.
  Window& w = ctx.createWindow({.title = "A", .size{200, 100}});
  SDL_Window* s = p.openWindow(w);
  REQUIRE(s != nullptr);
  w.setTitle("Renamed");
  w.setScreenRect({10, 20, 400, 300});
  SDL_SyncWindow(s);
  CHECK(std::string(SDL_GetWindowTitle(s)) == "Renamed");
  int x = 0, y = 0, sw = 0, sh = 0;
  SDL_GetWindowSize(s, &sw, &sh);
  SDL_GetWindowPosition(s, &x, &y);
  CHECK(sw == 400);
  CHECK(sh == 300);
  CHECK(x == 10);
  CHECK(y == 20);
  // Unknown ids are ignored.
  p.setWindowTitle(WindowId{9999}, "x");
  p.setWindowRect(WindowId{9999}, {0, 0, 1, 1});
  p.setTextInput(WindowId{9999}, TextInputOptions{});
  p.destroyWindow(WindowId{9999});
  // A shown detached window takes the size too.
  Window& d = ctx.createWindow({.title = "D", .size{200, 100}, .detached = true});
  d.setScreenRect({0, 0, 250, 150});
  SDL_SyncWindow(p.sdlWindow(d.id()));
  SDL_GetWindowSize(p.sdlWindow(d.id()), &sw, &sh);
  CHECK(sw == 250);
  CHECK(sh == 150);
  ctx.setPlatform(nullptr);
}

TEST_CASE("attachWindow never destroys a host window") {
  sdl3::test::SdlVideo v;
  Context ctx;
  SDL_Window* host = SDL_CreateWindow("host", 100, 100, SDL_WINDOW_HIDDEN);
  REQUIRE(host != nullptr);
  const SDL_WindowID hostId = SDL_GetWindowID(host);
  int destroying = 0;
  {
    sdl3::Platform p;
    p.setWindowDestroyingHandler([&](WindowId, SDL_Window*) { ++destroying; });
    Window& w = ctx.createWindow({.title = "H", .size{100, 100}});
    p.attachWindow(w, host);
    CHECK(p.sdlWindow(w.id()) == host);
    CHECK(*p.windowId(hostId) == w.id());
    p.detachWindow(w.id());
    CHECK(SDL_GetWindowID(host) == hostId);
    p.attachWindow(w, host);
  }
  CHECK(destroying == 2);
  CHECK(SDL_GetWindowID(host) == hostId);
  SDL_DestroyWindow(host);
}

TEST_CASE("syncWindows applies scale and size and drops windows the context destroyed") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  std::vector<WindowId> destroying;
  p.setWindowDestroyingHandler([&](WindowId id, SDL_Window*) { destroying.push_back(id); });
  Window& w = ctx.createWindow({.title = "M", .size{320, 200}, .dpiScale = 3.0f});
  SDL_Window* s = p.openWindow(w);
  REQUIRE(s != nullptr);
  SDL_SetWindowSize(s, 640, 480);
  SDL_SyncWindow(s);
  p.syncWindows(ctx);
  const float scale = SDL_GetWindowDisplayScale(s);
  CHECK(w.dpiScale() == doctest::Approx(scale));
  int pw = 0, ph = 0;
  SDL_GetWindowSizeInPixels(s, &pw, &ph);
  CHECK(w.size().w == doctest::Approx(static_cast<float>(pw) / scale));
  CHECK(w.size().h == doctest::Approx(static_cast<float>(ph) / scale));

  // Unchanged values do not request a redraw.
  ctx.render();
  CHECK(!ctx.needsRedraw());
  p.syncWindows(ctx);
  CHECK(!ctx.needsRedraw());

  const WindowId id = w.id();
  const int before = windowCount();
  ctx.destroyWindow(w);
  p.syncWindows(ctx);
  CHECK(windowCount() == before - 1);
  REQUIRE(destroying.size() == 1);
  CHECK(destroying[0] == id);
  CHECK(p.sdlWindow(id) == nullptr);
}

namespace {
// Records where the last pointer press landed, in window layout units.
struct PressRecorder : Widget {
  std::optional<Vec2> pressed;
  bool handleEvent(const Event& e) override {
    const auto* p = std::get_if<PointerEvent>(&e);
    if (!p || p->action != PointerAction::Down) return false;
    pressed = Vec2{p->pos.x, p->pos.y};
    return true;
  }
};
}  // namespace

TEST_CASE("setDisplayScaleOverride replaces SDL's display scale: dpi, size and pointer mapping follow") {
  // Android: SDL 3.4.22 reads the display's density only at startup; the App passes the density
  // native::Platform reports here, so a density change re-scales the window.
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  Window& w = ctx.createWindow({.title = "D", .size{320, 200}});
  SDL_Window* s = p.openWindow(w);
  REQUIRE(s != nullptr);
  ctx.setPlatform(&p);
  auto& rec = w.root().add<PressRecorder>();
  rec.layout().stretch = 1;
  p.syncWindows(ctx);
  const float sdlScale = SDL_GetWindowDisplayScale(s);
  const float density = SDL_GetWindowPixelDensity(s);
  int pw = 0, ph = 0;
  REQUIRE(SDL_GetWindowSizeInPixels(s, &pw, &ph));
  REQUIRE(w.dpiScale() == doctest::Approx(sdlScale));
  const float scaled = sdlScale * 2.0f;

  ctx.update(0);
  ctx.render();
  CHECK(p.setDisplayScaleOverride(ctx, scaled));
  CHECK(w.dpiScale() == doctest::Approx(scaled));
  CHECK(w.size().w == doctest::Approx(static_cast<float>(pw) / scaled));
  CHECK(w.size().h == doctest::Approx(static_cast<float>(ph) / scaled));
  CHECK(ctx.needsRedraw());
  // Window events re-sync with the override, not SDL's scale.
  SDL_Event resized{};
  resized.type = SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED;
  resized.window.windowID = SDL_GetWindowID(s);
  p.processEvent(ctx, resized);
  CHECK(w.dpiScale() == doctest::Approx(scaled));

  // A press at SDL coordinates (40, 30) lands at (40, 30) x density / scaled logical units.
  ctx.update(0);
  SDL_Event down{};
  down.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
  down.button.windowID = SDL_GetWindowID(s);
  down.button.which = 1;
  down.button.button = SDL_BUTTON_LEFT;
  down.button.down = true;
  down.button.x = 40.0f;
  down.button.y = 30.0f;
  p.processEvent(ctx, down);
  ctx.update(0);
  REQUIRE(rec.pressed);
  CHECK(rec.pressed->x == doctest::Approx(40.0f * density / scaled));
  CHECK(rec.pressed->y == doctest::Approx(30.0f * density / scaled));
  CHECK(p.windowScale(w.id()) == doctest::Approx(scaled / density));

  // The same value again changes nothing and asks for no frame.
  ctx.render();
  CHECK_FALSE(p.setDisplayScaleOverride(ctx, scaled));
  CHECK_FALSE(ctx.needsRedraw());
  // Not a scale: SDL's again, as nullopt.
  CHECK(p.setDisplayScaleOverride(ctx, std::numeric_limits<float>::quiet_NaN()));
  CHECK(w.dpiScale() == doctest::Approx(sdlScale));
  CHECK(p.setDisplayScaleOverride(ctx, scaled));
  CHECK(p.setDisplayScaleOverride(ctx, std::nullopt));
  CHECK(w.dpiScale() == doctest::Approx(sdlScale));
  CHECK(w.size().w == doctest::Approx(static_cast<float>(pw) / sdlScale));
  ctx.setPlatform(nullptr);
}

namespace {
// A fixed-size press recorder for the popup below.
struct SizedPressRecorder : PressRecorder {
  Size measure(Size) override { return {60, 40}; }
};
}  // namespace

TEST_CASE("an open popup re-lays out at a new display scale, and a press lands where it is drawn") {
  // mobile.md: after a display-size change on Android the layout, text and touch sizes follow at
  // once, open dialogs and popups included (they live in the window's overlay layer).
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  Window& w = ctx.createWindow({.title = "P", .size{320, 200}});
  SDL_Window* s = p.openWindow(w);
  REQUIRE(s != nullptr);
  ctx.setPlatform(&p);
  p.syncWindows(ctx);
  // The anchor at the top-left of a canvas (offsets: left, top, right, bottom edges).
  auto& anchor = w.root().add<Canvas>().add<SizedPressRecorder>();
  anchor.layout().offsets = {10, 10, 70, 30};
  auto& popup = w.overlay().add<Popup>();
  auto& inside = popup.add<SizedPressRecorder>();
  popup.open(anchor);
  ctx.update(0);
  REQUIRE(popup.isOpen());
  const float sdlScale = SDL_GetWindowDisplayScale(s);
  const float density = SDL_GetWindowPixelDensity(s);
  const float scaled = sdlScale * 2.0f;
  REQUIRE(p.setDisplayScaleOverride(ctx, scaled));
  ctx.update(0);
  CHECK(popup.isOpen());
  // Laid out in the smaller logical window: inside it, below its anchor.
  const Rect r = popup.mapRectToWindow(popup.bounds());
  CHECK(r.x >= 0.0f);
  CHECK(r.y >= 0.0f);
  CHECK(r.x + r.w <= w.size().w + 0.01f);
  CHECK(r.y + r.h <= w.size().h + 0.01f);
  CHECK(r.y >= anchor.mapRectToWindow(anchor.bounds()).y + anchor.bounds().h - 0.01f);
  // A press at the SDL coordinates of the popup content's centre reaches it.
  const Rect c = inside.mapRectToWindow(inside.bounds());
  const Vec2 centre{c.x + c.w / 2, c.y + c.h / 2};
  SDL_Event down{};
  down.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
  down.button.windowID = SDL_GetWindowID(s);
  down.button.which = 1;
  down.button.button = SDL_BUTTON_LEFT;
  down.button.down = true;
  down.button.x = centre.x * scaled / density;
  down.button.y = centre.y * scaled / density;
  p.processEvent(ctx, down);
  ctx.update(0);
  REQUIRE(inside.pressed);
  CHECK(inside.pressed->x == doctest::Approx(centre.x).epsilon(0.02));  // window coordinates
  CHECK(inside.pressed->y == doctest::Approx(centre.y).epsilon(0.02));
  CHECK_FALSE(anchor.pressed);
  ctx.setPlatform(nullptr);
}

TEST_CASE("a window opened under a display scale override starts with it") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  CHECK_FALSE(p.setDisplayScaleOverride(ctx, 3.0f));  // nothing mapped yet: nothing changed
  Window& w = ctx.createWindow({.title = "O", .size{300, 150}});
  SDL_Window* s = p.openWindow(w);
  REQUIRE(s != nullptr);
  p.syncWindows(ctx);
  CHECK(w.dpiScale() == doctest::Approx(3.0f));
  CHECK(w.size().w == doctest::Approx(300.0f).epsilon(0.02));
  CHECK(w.size().h == doctest::Approx(150.0f).epsilon(0.02));
}

TEST_CASE("hasClipboardText follows the clipboard") {
  sdl3::test::SdlVideo v;
  sdl3::Platform p;
  p.setClipboardText("some text");
  CHECK(p.hasClipboardText());
  p.setClipboardText("");
  CHECK_FALSE(p.hasClipboardText());
}

TEST_CASE("clipboard round-trips and an unsupported cursor is a no-op") {
  sdl3::test::SdlVideo v;
  sdl3::Platform p;
  p.setClipboardText("hello \xC3\xA9 clip");
  CHECK(p.clipboardText() == "hello \xC3\xA9 clip");
  p.setClipboardText("");
  CHECK(p.clipboardText().empty());
  for (auto c : {PlatformBackend::Cursor::Arrow, PlatformBackend::Cursor::IBeam, PlatformBackend::Cursor::Hand,
                 PlatformBackend::Cursor::ResizeH, PlatformBackend::Cursor::ResizeV, PlatformBackend::Cursor::Move,
                 PlatformBackend::Cursor::NotAllowed, PlatformBackend::Cursor::ResizeNWSE,
                 PlatformBackend::Cursor::ResizeNESW, PlatformBackend::Cursor::Wait,
                 PlatformBackend::Cursor::Progress, PlatformBackend::Cursor::Crosshair,
                 PlatformBackend::Cursor::Grab, PlatformBackend::Cursor::Grabbing}) {
    // System cursors may be unavailable (offscreen): this must be a quiet no-op.
    CHECK_NOTHROW(p.setCursor(c));
    CHECK_NOTHROW(p.setCursor(c));
  }
}

TEST_CASE("setTextInput starts and stops text input") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  Window& w = ctx.createWindow({.title = "T", .size{100, 100}});
  SDL_Window* s = p.openWindow(w);
  REQUIRE(s != nullptr);
  CHECK(!SDL_TextInputActive(s));
  p.setTextInput(w.id(), TextInputOptions{});
  CHECK(SDL_TextInputActive(s));
  p.setTextInput(w.id(), std::nullopt);
  CHECK(!SDL_TextInputActive(s));
  // Hints start it too (the offscreen driver has no keyboard to show them on).
  p.setTextInput(w.id(), TextInputOptions{.kind = TextInputKind::Password});
  CHECK(SDL_TextInputActive(s));
  p.setTextInput(w.id(), std::nullopt);
  CHECK(!SDL_TextInputActive(s));
}

TEST_CASE("changed text input options restart text input, the same options do not") {
  using sdl3::detail::sdlTextInputNeedsRestart;
  const TextInputOptions text{}, password{.kind = TextInputKind::Password};
  CHECK_FALSE(sdlTextInputNeedsRestart(false, std::nullopt, text));  // not running: just start
  CHECK_FALSE(sdlTextInputNeedsRestart(false, text, password));      // stopped by SDL (Back): start
  CHECK_FALSE(sdlTextInputNeedsRestart(true, text, text));           // a tap again: start shows it
  CHECK(sdlTextInputNeedsRestart(true, text, password));              // new kind: stop, then start
  CHECK(sdlTextInputNeedsRestart(true, std::nullopt, text));          // started by someone else
  // Through the platform: a change of kind leaves text input running with the new options.
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  Window& w = ctx.createWindow({.title = "T", .size{100, 100}});
  SDL_Window* s = p.openWindow(w);
  REQUIRE(s != nullptr);
  p.setTextInput(w.id(), text);
  REQUIRE(SDL_TextInputActive(s));
  p.setTextInput(w.id(), password);
  CHECK(SDL_TextInputActive(s));
  p.setTextInput(w.id(), std::nullopt);
  CHECK_FALSE(SDL_TextInputActive(s));
}

TEST_CASE("text input options map to SDL's text input properties") {
  using sdl3::detail::sdlTextInputProps;
  const auto text = sdlTextInputProps({});
  CHECK(text.type == SDL_TEXTINPUT_TYPE_TEXT);
  CHECK(text.autocorrect);
  CHECK(text.androidInputType == 0);
  CHECK_FALSE(sdlTextInputProps({.autocorrect = false}).autocorrect);
  const auto number = sdlTextInputProps({.kind = TextInputKind::Number});
  CHECK(number.type == SDL_TEXTINPUT_TYPE_NUMBER);
  CHECK(number.androidInputType == (0x2 | 0x2000));  // TYPE_CLASS_NUMBER | TYPE_NUMBER_FLAG_DECIMAL
  const auto password = sdlTextInputProps({.kind = TextInputKind::Password});
  CHECK(password.type == SDL_TEXTINPUT_TYPE_TEXT_PASSWORD_HIDDEN);
  CHECK_FALSE(password.autocorrect);
}

TEST_CASE("every text input kind and capitalisation maps to SDL's properties and Android's input type") {
  using sdl3::detail::sdlTextInputProps;
  constexpr int kClassText = 0x1, kClassPhone = 0x3, kUri = 0x10, kCapChars = 0x1000, kCapWords = 0x2000,
                kCapSentences = 0x4000, kAutocorrect = 0x8000 | 0x10000;
  // Email and Name: SDL's own types (SDL maps them to TYPE_TEXT_VARIATION_EMAIL_ADDRESS and
  // PERSON_NAME on Android itself, with the capitalisation property applied).
  const auto email = sdlTextInputProps({.kind = TextInputKind::Email});
  CHECK(email.type == SDL_TEXTINPUT_TYPE_TEXT_EMAIL);
  CHECK(email.androidInputType == 0);
  CHECK(email.capitalization == -1);  // SDL's default for the type (none)
  const auto name = sdlTextInputProps({.kind = TextInputKind::Name});
  CHECK(name.type == SDL_TEXTINPUT_TYPE_TEXT_NAME);
  CHECK(name.androidInputType == 0);
  // Url, Phone and Search: text elsewhere, Android's input type set (which then ignores SDL's
  // capitalisation and autocorrect properties, so their flags go in it too).
  const auto url = sdlTextInputProps({.kind = TextInputKind::Url});
  CHECK(url.type == SDL_TEXTINPUT_TYPE_TEXT);
  CHECK(url.androidInputType == (kClassText | kUri | kAutocorrect));  // no capitals by default
  CHECK(url.capitalization == SDL_CAPITALIZE_NONE);
  CHECK(sdlTextInputProps({.kind = TextInputKind::Url, .autocorrect = false}).androidInputType ==
        (kClassText | kUri));
  const auto phone = sdlTextInputProps({.kind = TextInputKind::Phone});
  CHECK(phone.type == SDL_TEXTINPUT_TYPE_TEXT);
  CHECK(phone.androidInputType == kClassPhone);
  const auto search = sdlTextInputProps({.kind = TextInputKind::Search, .autocorrect = false});
  CHECK(search.type == SDL_TEXTINPUT_TYPE_TEXT);
  CHECK(search.androidInputType == (kClassText | kCapSentences));  // SDL's text default
  // Capitalisation: SDL's property, and Android's flags where the input type is set.
  using C = Capitalization;
  CHECK(sdlTextInputProps({}).capitalization == -1);
  CHECK(sdlTextInputProps({.capitalization = C::Off}).capitalization == SDL_CAPITALIZE_NONE);
  CHECK(sdlTextInputProps({.capitalization = C::Sentences}).capitalization == SDL_CAPITALIZE_SENTENCES);
  CHECK(sdlTextInputProps({.capitalization = C::Words}).capitalization == SDL_CAPITALIZE_WORDS);
  CHECK(sdlTextInputProps({.capitalization = C::Characters}).capitalization == SDL_CAPITALIZE_LETTERS);
  CHECK(sdlTextInputProps({.capitalization = C::Words}).androidInputType == 0);  // SDL applies it
  CHECK(sdlTextInputProps({.kind = TextInputKind::Name, .capitalization = C::Characters}).capitalization ==
        SDL_CAPITALIZE_LETTERS);
  const auto searchWords =
      sdlTextInputProps({.kind = TextInputKind::Search, .autocorrect = false, .capitalization = C::Words});
  CHECK(searchWords.androidInputType == (kClassText | kCapWords));
  CHECK(searchWords.capitalization == SDL_CAPITALIZE_WORDS);
  CHECK(sdlTextInputProps({.kind = TextInputKind::Url, .autocorrect = false, .capitalization = C::Characters})
            .androidInputType == (kClassText | kUri | kCapChars));
  CHECK(sdlTextInputProps({.kind = TextInputKind::Phone, .capitalization = C::Words}).androidInputType ==
        kClassPhone);  // no text flags on a phone keypad
  // Password and Number ignore capitalisation; every kind ignores the return key (SDL has no
  // way to set its label).
  CHECK(sdlTextInputProps({.kind = TextInputKind::Password, .capitalization = C::Words}).capitalization == -1);
  CHECK(sdlTextInputProps({.kind = TextInputKind::Number, .capitalization = C::Words}).capitalization == -1);
  const auto sent = sdlTextInputProps({.kind = TextInputKind::Search, .returnKey = ReturnKey::Send});
  const auto plain = sdlTextInputProps({.kind = TextInputKind::Search});
  CHECK(sent.type == plain.type);
  CHECK(sent.androidInputType == plain.androidInputType);
  CHECK(sent.capitalization == plain.capitalization);
}

TEST_CASE("a change of capitalisation or return key restarts text input") {
  using sdl3::detail::sdlTextInputNeedsRestart;
  const TextInputOptions text{};
  CHECK(sdlTextInputNeedsRestart(true, text, {.capitalization = Capitalization::Words}));
  CHECK(sdlTextInputNeedsRestart(true, text, {.returnKey = ReturnKey::Next}));
  CHECK(sdlTextInputNeedsRestart(true, text, {.kind = TextInputKind::Email}));
}

namespace {
struct TapField : Widget {
  bool focusable() const override { return true; }
  bool acceptsTextInput() const override { return true; }
  Size measure(Size) override { return {50, 50}; }
};
}  // namespace

TEST_CASE("tapping another text field restarts text input the IME had stopped") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  Window& w = ctx.createWindow({.title = "T", .size{200, 100}});
  SDL_Window* s = p.openWindow(w);
  REQUIRE(s != nullptr);
  ctx.setPlatform(&p);
  auto& row = w.root().add<Row>();
  auto& a = row.add<TapField>();
  auto& b = row.add<TapField>();
  a.layout().stretch = 1;
  b.layout().stretch = 1;
  ctx.update(0);
  a.focus();
  CHECK(SDL_TextInputActive(s));
  SDL_StopTextInput(s);  // Android Back hides the IME
  CHECK(!SDL_TextInputActive(s));
  decltype(PointerEvent{}.pos) pb{b.bounds().x + 5, b.bounds().y + 5};
  ctx.queueEvent(w.id(), PointerEvent{PointerAction::Down, PointerType::Touch, pb});
  ctx.queueEvent(w.id(), PointerEvent{PointerAction::Up, PointerType::Touch, pb});
  ctx.update(0);
  CHECK(b.hasFocus());
  CHECK(SDL_TextInputActive(s));
  ctx.setPlatform(nullptr);
}

TEST_CASE("the wake hook pushes one event however many posts arrive") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  ctx.setWakeHook(p.wakeHook());
  const Uint32 t = p.wakeEventType();
  REQUIRE(t != 0);
  SDL_PumpEvents();
  SDL_FlushEvents(t, t);

  std::atomic<int> ran{0};
  std::vector<std::thread> threads;
  for (int i = 0; i < 4; ++i)
    threads.emplace_back([&] {
      for (int k = 0; k < 250; ++k) ctx.post([&] { ++ran; });
    });
  for (auto& th : threads) th.join();
  CHECK(SDL_PeepEvents(nullptr, 0, SDL_PEEKEVENT, t, t) == 1);

  SDL_Event e;
  int drained = 0;
  while (SDL_PollEvent(&e)) {
    if (e.type == t) {
      CHECK(p.processEvent(ctx, e));
      ++drained;
    }
  }
  CHECK(drained == 1);
  CHECK(SDL_PeepEvents(nullptr, 0, SDL_PEEKEVENT, t, t) == 0);

  ctx.post([&] { ++ran; });
  ctx.post([&] { ++ran; });
  CHECK(SDL_PeepEvents(nullptr, 0, SDL_PEEKEVENT, t, t) == 1);
  ctx.update(0.0);
  CHECK(ran == 1002);
  ctx.setWakeHook(nullptr);
}

TEST_CASE("Platform records a lifecycle event from its watch and pushes a wake event") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  const Uint32 t = p.wakeEventType();
  REQUIRE(t != 0);
  SDL_PumpEvents();
  SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

  SUBCASE("manageLifecycle() true") {
    // SDL_PollEvent returns false once at the end of each pump (its poll sentinel), so a second
    // poll may be needed to reach an event queued after that.
    const auto poll = [](SDL_Event& e) { return SDL_PollEvent(&e) || SDL_PollEvent(&e); };
    sdl3::test::sendAppEvent(SDL_EVENT_DID_ENTER_BACKGROUND);
    CHECK(!ctx.suspended());  // the watch never touches the Context
    CHECK(SDL_PeepEvents(nullptr, 0, SDL_PEEKEVENT, t, t) == 1);
    SDL_Event e;
    REQUIRE(poll(e));
    REQUIRE(e.type == t);
    CHECK(p.processEvent(ctx, e));
    CHECK(ctx.suspended());
    sdl3::test::sendAppEvent(SDL_EVENT_WILL_ENTER_FOREGROUND);
    CHECK(SDL_PeepEvents(nullptr, 0, SDL_PEEKEVENT, t, t) == 1);
    REQUIRE(poll(e));
    REQUIRE(e.type == t);
    CHECK(p.processEvent(ctx, e));
    CHECK(!ctx.suspended());
  }
  SUBCASE("manageLifecycle() false") {
    p.setManageLifecycle(false);
    sdl3::test::sendAppEvent(SDL_EVENT_DID_ENTER_BACKGROUND);
    CHECK(SDL_PeepEvents(nullptr, 0, SDL_PEEKEVENT, t, t) == 0);
    SDL_Event e{};
    e.type = SDL_EVENT_DID_ENTER_BACKGROUND;
    CHECK_FALSE(p.processEvent(ctx, e));
    CHECK(!ctx.suspended());
  }
  SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
}

TEST_CASE("setManageLifecycle may be called while another thread raises lifecycle events") {
  // The watch reads manageLifecycle() on the pushing thread (a data race under TSan unless atomic).
  sdl3::test::SdlVideo v;
  sdl3::Platform p;
  std::atomic<bool> stop{false};
  std::atomic<int> pushes{0};
  std::thread raiser([&] {
    while (!stop.load()) {
      SDL_Event e{};
      e.type = SDL_EVENT_LOW_MEMORY;  // the watch reads the flag, then ignores the type
      SDL_PushEvent(&e);
      SDL_FlushEvent(SDL_EVENT_LOW_MEMORY);
      ++pushes;
    }
  });
  for (int i = 0; i < 2000 || pushes.load() < 200; ++i) p.setManageLifecycle((i % 2) == 0);
  stop = true;
  raiser.join();
  p.setManageLifecycle(false);
  CHECK_FALSE(p.manageLifecycle());
  SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
}

TEST_CASE("createWindow throws when SDL cannot create the window and the context rolls back") {
  std::optional<sdl3::test::SdlVideo> v;
  v.emplace();
  Context ctx;
  sdl3::Platform p;
  ctx.setPlatform(&p);
  v.reset();
  // SDL_CreateWindow re-initialises video on demand, so make that fail with an unknown driver.
  // OVERRIDE priority: an SDL_VIDEODRIVER environment variable beats a normal-priority hint.
  // The guard drops the override, then restores the normal-priority hint test_main.cpp sets,
  // even when a REQUIRE or CHECK below throws.
  struct HintGuard {
    ~HintGuard() {
      SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
      SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
    }
  } hintGuard;
  REQUIRE(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "no-such-driver", SDL_HINT_OVERRIDE));
  REQUIRE((SDL_WasInit(SDL_INIT_VIDEO) & SDL_INIT_VIDEO) == 0);
  const auto before = ctx.windows().size();
  CHECK_THROWS_AS(ctx.createWindow({.title = "X", .size{100, 100}, .detached = true}), std::runtime_error);
  CHECK(ctx.windows().size() == before);
  ctx.setPlatform(nullptr);
}

TEST_CASE("setPlatform re-homes a detached window onto a second real Platform") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform a, b;
  std::vector<WindowId> aDestroying;
  std::vector<std::pair<WindowId, SDL_Window*>> bCreated;
  a.setWindowDestroyingHandler([&](WindowId id, SDL_Window*) { aDestroying.push_back(id); });
  b.setWindowCreatedHandler([&](WindowId id, SDL_Window* s) { bCreated.emplace_back(id, s); });
  ctx.setPlatform(&a);
  Window& w = ctx.createWindow({.title = "Orig", .size{320, 200}, .detached = true});
  w.setTitle("Kept");
  const WindowId id = w.id();
  const int before = windowCount();
  ctx.setPlatform(&b);
  CHECK(a.sdlWindow(id) == nullptr);
  REQUIRE(aDestroying.size() == 1);
  CHECK(aDestroying[0] == id);
  REQUIRE(bCreated.size() == 1);
  CHECK(bCreated[0].first == id);
  CHECK(windowCount() == before);  // one destroyed, one created
  SDL_Window* s = b.sdlWindow(id);
  REQUIRE(s != nullptr);
  CHECK(std::string(SDL_GetWindowTitle(s)) == "Kept");
  int sw = 0, sh = 0;
  SDL_GetWindowSize(s, &sw, &sh);
  CHECK(sw == 320);
  CHECK(sh == 200);
  ctx.setPlatform(nullptr);
}

TEST_CASE("a throwing window-destroying handler still destroys the SDL window") {
  sdl3::test::SdlVideo v;
  Context ctx;
  const int before = windowCount();
  {
    sdl3::Platform p;
    p.setWindowDestroyingHandler([](WindowId, SDL_Window*) { throw std::runtime_error("boom"); });
    Window& w = ctx.createWindow({.title = "T", .size{100, 100}});
    REQUIRE(p.openWindow(w) != nullptr);
    CHECK(windowCount() == before + 1);
    CHECK_THROWS_AS(p.detachWindow(w.id()), std::runtime_error);
    CHECK(windowCount() == before);
    Window& w2 = ctx.createWindow({.title = "T2", .size{100, 100}});
    REQUIRE(p.openWindow(w2) != nullptr);
    CHECK(windowCount() == before + 1);
  }  // the destructor swallows the exception
  CHECK(windowCount() == before);
}

TEST_CASE("a throwing window-created handler destroys the new SDL window and the context rolls back") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  SDL_Window* created = nullptr;
  p.setWindowCreatedHandler([&](WindowId, SDL_Window* s) {
    created = s;
    throw std::runtime_error("claim failed");
  });
  ctx.setPlatform(&p);
  const int before = windowCount();
  const auto contextBefore = ctx.windows().size();
  CHECK_THROWS_AS(ctx.createWindow({.title = "X", .size{100, 100}, .detached = true}), std::runtime_error);
  REQUIRE(created != nullptr);
  CHECK(windowCount() == before);
  CHECK(ctx.windows().size() == contextBefore);
  CHECK(!p.windowId(SDL_GetWindowID(created)).has_value());
  ctx.setPlatform(nullptr);
}

TEST_CASE("a host window destroyed without detachWindow is forgotten on its DESTROYED event") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  int destroying = 0;
  p.setWindowDestroyingHandler([&](WindowId, SDL_Window*) { ++destroying; });
  SDL_Window* host = SDL_CreateWindow("host", 100, 100, SDL_WINDOW_HIDDEN);
  REQUIRE(host != nullptr);
  const SDL_WindowID hostId = SDL_GetWindowID(host);
  Window& w = ctx.createWindow({.title = "H", .size{100, 100}});
  p.attachWindow(w, host);
  SDL_PumpEvents();
  SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
  SDL_DestroyWindow(host);
  SDL_Event e;
  int seen = 0;
  while (SDL_PollEvent(&e)) {
    if (e.type == SDL_EVENT_WINDOW_DESTROYED && e.window.windowID == hostId) ++seen;
    p.processEvent(ctx, e);
  }
  REQUIRE(seen == 1);
  CHECK(p.sdlWindow(w.id()) == nullptr);
  CHECK(!p.windowId(hostId).has_value());
  // The handle is already gone, so no callback receives it.
  CHECK(destroying == 0);
  p.syncWindows(ctx);  // nothing stale left to touch
}

TEST_CASE("a failed wake push clears the pending flag so the next post pushes again") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  ctx.setWakeHook(p.wakeHook());
  const Uint32 t = p.wakeEventType();
  REQUIRE(t != 0);
  SDL_PumpEvents();
  SDL_FlushEvents(t, t);
  // A filter that rejects the wake event makes SDL_PushEvent return false.
  auto reject = [](void* type, SDL_Event* e) -> bool { return e->type != *static_cast<Uint32*>(type); };
  Uint32 type = t;
  SDL_SetEventFilter(reject, &type);
  ctx.post([] {});
  SDL_SetEventFilter(nullptr, nullptr);
  CHECK(SDL_PeepEvents(nullptr, 0, SDL_PEEKEVENT, t, t) == 0);
  ctx.post([] {});
  CHECK(SDL_PeepEvents(nullptr, 0, SDL_PEEKEVENT, t, t) == 1);
  SDL_FlushEvents(t, t);
  ctx.setWakeHook(nullptr);
}

TEST_CASE("an unavailable system cursor is cached as null and leaves the cursor unchanged") {
  sdl3::test::SdlVideo v;
  sdl3::Platform p;
  SDL_Cursor* probe = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_TEXT);
  if (probe) {
    SDL_DestroyCursor(probe);
    MESSAGE("this video driver has system cursors: the null path is not reachable here");
    return;
  }
  SDL_Cursor* before = SDL_GetCursor();
  SDL_ClearError();
  p.setCursor(PlatformBackend::Cursor::IBeam);
  CHECK(std::string(SDL_GetError()) != "");  // the creation was attempted and failed
  CHECK(SDL_GetCursor() == before);
  SDL_ClearError();
  p.setCursor(PlatformBackend::Cursor::IBeam);
  CHECK(std::string(SDL_GetError()).empty());  // cached: not attempted again
  CHECK(SDL_GetCursor() == before);
}

TEST_CASE("windows created with setCreateHidden(true) stay hidden until showPendingWindows") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  p.setCreateHidden(true);
  ctx.setPlatform(&p);
  Window& w = ctx.createWindow({.title = "Tool", .size{200, 100}, .detached = true});
  SDL_Window* s = p.sdlWindow(w.id());
  REQUIRE(s != nullptr);
  CHECK((SDL_GetWindowFlags(s) & SDL_WINDOW_HIDDEN) != 0);
  CHECK(p.isPendingShow(w.id()));
  CHECK(p.showPendingWindows());
  CHECK((SDL_GetWindowFlags(s) & SDL_WINDOW_HIDDEN) == 0);
  CHECK_FALSE(p.isPendingShow(w.id()));
  CHECK_FALSE(p.showPendingWindows());  // nothing left to show
  // openWindow windows are the host's to show.
  Window& m = ctx.createWindow({.title = "Main", .size{200, 100}});
  REQUIRE(p.openWindow(m) != nullptr);
  CHECK_FALSE(p.isPendingShow(m.id()));
  CHECK_FALSE(p.showPendingWindows());
  CHECK((SDL_GetWindowFlags(p.sdlWindow(m.id())) & SDL_WINDOW_HIDDEN) != 0);
  ctx.setPlatform(nullptr);
}

TEST_CASE("resizeToPixels sizes the window with the scale it accepted") {
  Context ctx;
  Window& w = ctx.createWindow({.title = "S", .size{100, 100}, .dpiScale = 2.0f});
  // A display scale setDpiScale rejects (out of range) leaves the window at 2.
  w.setDpiScale(100.0f);
  REQUIRE(w.dpiScale() == 2.0f);
  sdl3::detail::resizeToPixels(w, 400, 300);
  CHECK(w.size().w == 200.0f);
  CHECK(w.size().h == 150.0f);
  ctx.update(0);
  ctx.render();
  CHECK(!ctx.needsRedraw());
  sdl3::detail::resizeToPixels(w, 400, 300);  // unchanged: no relayout
  ctx.update(0);
  CHECK(!ctx.needsRedraw());
}

TEST_CASE("logical and SDL coordinates convert with a non-1 factor") {
  // pixelDensity 1.5 at displayScale 1 => factor 1.5: 300 logical = 200 SDL coords.
  CHECK(sdl3::toLogicalFactor(1.5f, 1.0f) == doctest::Approx(1.5f));
  CHECK(sdl3::detail::sdlCoord(300.0f, 1.5f) == 200);
  CHECK(sdl3::detail::sdlCoord(0.0f, 1.5f) == 1);
  // 600x450 pixels at dpiScale 1.5 are 400x300 logical units.
  const Size s = sdl3::detail::logicalFromPixels(600, 450, 1.5f);
  CHECK(s.w == doctest::Approx(400.0f));
  CHECK(s.h == doctest::Approx(300.0f));
}

TEST_CASE("setTextInputArea converts to SDL window coordinates") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  Window& w = ctx.createWindow({.title = "T", .size{200, 100}});
  SDL_Window* s = p.openWindow(w);
  REQUIRE(s != nullptr);
  // offscreen: the cached factor is 1, so only the rounding shows.
  p.setTextInputArea(w.id(), TextInputArea{Rect{10.6f, 20.4f, 30.2f, 16.1f}, 5.5f});
  SDL_Rect r{};
  int cursor = -1;
  REQUIRE(SDL_GetTextInputArea(s, &r, &cursor));
  CHECK(r.x == 10);
  CHECK(r.y == 20);
  CHECK(r.w == 31);
  CHECK(r.h == 17);
  CHECK(cursor == 6);
  CHECK_NOTHROW(p.setTextInputArea(WindowId{9999}, TextInputArea{Rect{0, 0, 10, 10}, 0}));
}

TEST_CASE("clearComposition is safe on a mapped window and ignores unknown ids") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  Window& w = ctx.createWindow({.title = "T", .size{200, 100}});
  SDL_Window* s = p.openWindow(w);
  REQUIRE(s != nullptr);
  p.setTextInput(w.id(), TextInputOptions{});
  CHECK_NOTHROW(p.clearComposition(w.id()));
  CHECK(SDL_TextInputActive(s));  // only the composition goes, text input stays on
  CHECK_NOTHROW(p.clearComposition(WindowId{9999}));
}

TEST_CASE("the text input area converts with a non-1 factor") {
  // factor 1.5: logical / 1.5 = SDL window coordinates.
  const auto a = sdl3::detail::sdlTextInputArea(Rect{15, 31, 30, 16}, 9, 1.5f);
  CHECK(a.rect.x == 10);  // 10
  CHECK(a.rect.y == 20);  // 20.67 floored
  CHECK(a.rect.w == 20);  // 20
  CHECK(a.rect.h == 11);  // 10.67 ceiled
  CHECK(a.cursor == 6);   // 6
  const auto b = sdl3::detail::sdlTextInputArea(Rect{0, 0, 10, 10}, 1.0f, 1.5f);
  CHECK(b.cursor == 1);  // 0.67 rounded
}

TEST_CASE("a focused TextField sends its caret rect to SDL") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  Window& w = ctx.createWindow({.title = "T", .size{300, 100}});
  SDL_Window* s = p.openWindow(w);
  REQUIRE(s != nullptr);
  ctx.setPlatform(&p);
  auto& col = w.root().add<Column>();
  auto& tf = col.add<TextField>("ab");
  tf.layout().crossAlign = Align::Start;
  ctx.update(0);
  tf.focus();
  ctx.update(0);
  CHECK(SDL_TextInputActive(s));
  const TextInputArea a = *tf.textInputArea();
  SDL_Rect r{};
  int cursor = -1;
  REQUIRE(SDL_GetTextInputArea(s, &r, &cursor));
  CHECK(r.x == static_cast<int>(std::floor(a.rect.x)));
  CHECK(r.y == static_cast<int>(std::floor(a.rect.y)));
  CHECK(r.w == static_cast<int>(std::ceil(a.rect.w)));
  CHECK(r.h == static_cast<int>(std::ceil(a.rect.h)));
  CHECK(cursor == static_cast<int>(std::lround(a.cursorX)));
  ctx.setPlatform(nullptr);
}

TEST_CASE("safeInsetsFromRect") {
  // Android-like: 1080x2400 window coordinates at density 1, display scale 2.625.
  const Insets a = sdl3::safeInsetsFromRect(1080, 2400, SDL_Rect{0, 63, 1080, 2271}, 1.0f / 2.625f);
  CHECK(a.left == doctest::Approx(0));
  CHECK(a.top == doctest::Approx(24));
  CHECK(a.right == doctest::Approx(0));
  CHECK(a.bottom == doctest::Approx(25.14).epsilon(0.001));
  // iOS-like: a 390x844 point window at pixel density 3 and display scale 3 (factor 1). The
  // window size is in points, the same space as the safe rect; the 1170x2532 pixel size would
  // turn the right and bottom insets into 780 and 1722.
  const float iosFactor = sdl3::toLogicalFactor(3.0f, 3.0f);
  const Insets i = sdl3::safeInsetsFromRect(390, 844, SDL_Rect{0, 47, 390, 763}, iosFactor);
  CHECK(i.left == doctest::Approx(0));
  CHECK(i.top == doctest::Approx(47));
  CHECK(i.right == doctest::Approx(0));
  CHECK(i.bottom == doctest::Approx(34));
  // A non-1 factor scales every side.
  const Insets h = sdl3::safeInsetsFromRect(200, 100, SDL_Rect{10, 4, 170, 90}, 1.5f);
  CHECK(h.left == doctest::Approx(15));
  CHECK(h.top == doctest::Approx(6));
  CHECK(h.right == doctest::Approx(30));
  CHECK(h.bottom == doctest::Approx(9));

  auto zero = [](Insets z) { return z.left == 0 && z.top == 0 && z.right == 0 && z.bottom == 0; };
  CHECK(zero(sdl3::safeInsetsFromRect(390, 844, SDL_Rect{0, 47, 0, 763}, 1.0f)));
  CHECK(zero(sdl3::safeInsetsFromRect(390, 844, SDL_Rect{0, 47, 390, 0}, 1.0f)));
  CHECK(zero(sdl3::safeInsetsFromRect(390, 844, SDL_Rect{0, 47, 390, 763}, std::nanf(""))));
  CHECK(zero(sdl3::safeInsetsFromRect(390, 844, SDL_Rect{0, 47, 390, 763}, INFINITY)));
  // A safe rect larger than the window gives zero, never negative, insets.
  CHECK(zero(sdl3::safeInsetsFromRect(390, 844, SDL_Rect{-10, -10, 410, 870}, 1.0f)));
}

TEST_CASE("syncWindows applies the window's safe area") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  Window& w = ctx.createWindow({.title = "S", .size{320, 200}});
  SDL_Window* s = p.openWindow(w);
  REQUIRE(s != nullptr);
  p.syncWindows(ctx);
  // offscreen has no unsafe area: the safe rect is the whole window.
  SDL_Rect safe{};
  REQUIRE(SDL_GetWindowSafeArea(s, &safe));
  w.setSafeInsets({1, 2, 3, 4});
  CHECK(p.syncWindows(ctx));  // a change in insets counts as changed
  CHECK(w.safeInsets().left == 0);
  CHECK(w.safeInsets().top == 0);
  CHECK(w.safeInsets().right == 0);
  CHECK(w.safeInsets().bottom == 0);
  CHECK_FALSE(p.syncWindows(ctx));
}

namespace {
struct TextProbe : Widget {
  bool focusable() const override { return true; }
  bool acceptsTextInput() const override { return true; }
};
struct PlainProbe : Widget {
  bool focusable() const override { return true; }
};
}  // namespace

TEST_CASE("focusing a text-input widget starts SDL text input on its window") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  Window& w = ctx.createWindow({.title = "T", .size{200, 200}});
  SDL_Window* s = p.openWindow(w);
  REQUIRE(s != nullptr);
  ctx.setPlatform(&p);
  auto& text = w.root().add<TextProbe>();
  auto& plain = w.root().add<PlainProbe>();
  ctx.update(0);
  REQUIRE(!SDL_TextInputActive(s));
  text.focus();
  ctx.update(0);
  CHECK(SDL_TextInputActive(s));
  plain.focus();
  ctx.update(0);
  CHECK(!SDL_TextInputActive(s));
  text.focus();
  REQUIRE(SDL_TextInputActive(s));
  text.remove();  // losing focus by removal stops it too
  CHECK(!SDL_TextInputActive(s));
  // An id the platform does not know is ignored.
  CHECK_NOTHROW(p.setTextInput(WindowId{9999}, TextInputOptions{}));
  ctx.setPlatform(nullptr);
}

TEST_CASE("a tap on the focused text-input widget restarts SDL text input stopped behind its back") {
  // Android stops SDL text input when the user hides the keyboard with Back (the field keeps
  // focus): SDL_StopTextInput stands in for that here.
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  Window& w = ctx.createWindow({.title = "T", .size{200, 200}});
  SDL_Window* s = p.openWindow(w);
  REQUIRE(s != nullptr);
  ctx.setPlatform(&p);
  auto& text = w.root().add<TextProbe>();
  ctx.update(0);
  text.focus();
  REQUIRE(SDL_TextInputActive(s));
  SDL_StopTextInput(s);
  REQUIRE(!SDL_TextInputActive(s));
  ctx.queueEvent(w.id(), PointerEvent{PointerAction::Down, PointerType::Touch, {5, 5}});
  ctx.queueEvent(w.id(), PointerEvent{PointerAction::Up, PointerType::Touch, {5, 5}});
  ctx.update(0);
  CHECK(text.hasFocus());
  CHECK(SDL_TextInputActive(s));
  ctx.setPlatform(nullptr);
}

TEST_CASE("windowOrigin follows SDL_GetWindowPosition and windowAt finds that window") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  ctx.setPlatform(&p);
  // The offscreen driver has no SetWindowPosition of its own, and showing a window it placed
  // while hidden re-centres it. So A and B are shown host windows created at their positions
  // (attachWindow); C is an openWindow window, placed and left hidden: never a drag destination.
  auto hostAt = [](const char* title, int x, int y) {
    const SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetStringProperty(props, SDL_PROP_WINDOW_CREATE_TITLE_STRING, title);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_X_NUMBER, x);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_Y_NUMBER, y);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, 200);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, 100);
    SDL_Window* w = SDL_CreateWindowWithProperties(props);
    SDL_DestroyProperties(props);
    return w;
  };
  Window& a = ctx.createWindow({.title = "A", .size{200, 100}});
  Window& b = ctx.createWindow({.title = "B", .size{200, 100}});
  Window& c = ctx.createWindow({.title = "C", .size{200, 100}});
  SDL_Window* sa = hostAt("A", 30, 40);
  SDL_Window* sb = hostAt("B", 400, 40);
  REQUIRE(sa != nullptr);
  REQUIRE(sb != nullptr);
  p.attachWindow(a, sa);
  p.attachWindow(b, sb);
  SDL_Window* sc = p.openWindow(c);
  REQUIRE(sc != nullptr);
  SDL_SetWindowPosition(sc, 30, 600);
  SDL_SyncWindow(sa);
  SDL_SyncWindow(sb);
  SDL_SyncWindow(sc);
  REQUIRE((SDL_GetWindowFlags(sa) & SDL_WINDOW_HIDDEN) == 0);
  REQUIRE((SDL_GetWindowFlags(sb) & SDL_WINDOW_HIDDEN) == 0);
  REQUIRE((SDL_GetWindowFlags(sc) & SDL_WINDOW_HIDDEN) != 0);
  int ax = 0, ay = 0, bx = 0, by = 0, cx = 0, cy = 0;
  SDL_GetWindowPosition(sa, &ax, &ay);
  SDL_GetWindowPosition(sb, &bx, &by);
  SDL_GetWindowPosition(sc, &cx, &cy);
  const bool wayland = std::string(SDL_GetCurrentVideoDriver()) == "wayland";
  const auto oa = p.windowOrigin(a.id());
  const auto ob = p.windowOrigin(b.id());
  if (wayland) {
    CHECK_FALSE(oa.has_value());
    CHECK_FALSE(p.windowAt({float(ax) + 5, float(ay) + 5}).has_value());
  } else {
    // The desktop space is SDL's global window coordinates as they are; windowScale is SDL
    // coordinates per platform logical unit (1 / the window's factor; 1 here: the offscreen
    // driver has no display scale; detail::desktopScale is tested below).
    const float fa = sdl3::toLogicalFactor(SDL_GetWindowPixelDensity(sa), SDL_GetWindowDisplayScale(sa));
    const float fb = sdl3::toLogicalFactor(SDL_GetWindowPixelDensity(sb), SDL_GetWindowDisplayScale(sb));
    REQUIRE(oa.has_value());
    REQUIRE(ob.has_value());
    CHECK(ax == 30);  // the windows sit where they were created, apart
    CHECK(bx == 400);
    CHECK(oa->x == float(ax));
    CHECK(oa->y == float(ay));
    CHECK(ob->x == float(bx));
    CHECK(ob->y == float(by));
    CHECK(p.windowScale(a.id()) == doctest::Approx(1.0f / fa));
    CHECK(p.windowScale(b.id()) == doctest::Approx(1.0f / fb));
    CHECK(p.windowAt({oa->x + 5, oa->y + 5}) == std::optional<WindowId>{a.id()});
    CHECK(p.windowAt({ob->x + 199, ob->y + 99}) == std::optional<WindowId>{b.id()});
    CHECK_FALSE(p.windowAt({ob->x + 200, ob->y + 5}).has_value());  // just past B
    CHECK_FALSE(p.windowAt({-10000, -10000}).has_value());
    // The hidden window: no origin, never found, even where its rect is.
    CHECK_FALSE(p.windowOrigin(c.id()).has_value());
    CHECK_FALSE(p.windowAt({float(cx) + 5, float(cy) + 5}).has_value());
    // Hiding a window takes it out; minimized windows are skipped the same way.
    SDL_HideWindow(sa);
    SDL_SyncWindow(sa);
    CHECK_FALSE(p.windowAt({oa->x + 5, oa->y + 5}).has_value());
    CHECK_FALSE(p.windowOrigin(a.id()).has_value());
  }
  ctx.setPlatform(nullptr);
  p.detachWindow(a.id());
  p.detachWindow(b.id());
  SDL_DestroyWindow(sa);
  SDL_DestroyWindow(sb);
}

TEST_CASE("the desktop scale is SDL coordinates per platform logical unit") {
  CHECK(sdl3::detail::desktopScale(1.5f) == doctest::Approx(1.0f / 1.5f));  // Windows at 150%: pixels
  CHECK(sdl3::detail::desktopScale(1.0f) == 1.0f);
  CHECK(sdl3::detail::desktopScale(0.0f) == 1.0f);
  CHECK(sdl3::detail::desktopScale(std::numeric_limits<float>::quiet_NaN()) == 1.0f);
}

TEST_CASE("an unknown window has no origin") {
  sdl3::test::SdlVideo v;
  sdl3::Platform p;
  CHECK_FALSE(p.windowOrigin(WindowId{9999}).has_value());
  CHECK(p.windowScale(WindowId{9999}) == 1.0f);
  CHECK_FALSE(p.windowAt({0, 0}).has_value());  // no windows mapped
}

namespace {
bool waylandDriver() {
  const char* d = SDL_GetCurrentVideoDriver();
  return d && std::string(d) == "wayland";
}
}  // namespace

TEST_CASE("capabilities under the offscreen driver") {
  sdl3::test::SdlVideo v;
  sdl3::Platform p;
  const PlatformCapabilities c = p.capabilities();
  REQUIRE(p.supportsMultipleWindows());  // a desktop platform
  CHECK(c.raiseWindows);
  // Every non-Wayland desktop driver, offscreen included, reports the rest (offscreen's shown
  // windows ignore moves, a driver quirk: Global Constraints).
  const bool full = !waylandDriver();
  CHECK(c.windowPositions == full);
  CHECK(c.moveWindows == full);
  CHECK(c.previewWindows == full);
  CHECK(c.globalPointer == full);
  CHECK(c.pointerCapture == full);
  CHECK(c.displays == full);
}

TEST_CASE("createWindow honours desktopPos") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  ctx.setPlatform(&p);
  REQUIRE_FALSE(p.createHidden());  // offscreen keeps the position only of a window created shown
  Window& w = ctx.createWindow({.title = "At", .size{200, 100}, .detached = true, .desktopPos = Vec2{70.4f, 90.6f}});
  SDL_Window* s = p.sdlWindow(w.id());
  REQUIRE(s != nullptr);
  SDL_SyncWindow(s);
  int x = 0, y = 0;
  SDL_GetWindowPosition(s, &x, &y);
  if (!waylandDriver()) {
    CHECK(x == 70);
    CHECK(y == 91);
    CHECK(p.windowOrigin(w.id()) == std::optional<Vec2>{Vec2{70, 91}});
  }
  ctx.setPlatform(nullptr);
}

TEST_CASE("moveWindow places the window at a desktop point") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  ctx.setPlatform(&p);
  // The offscreen driver ignores moves of a shown window, so the move is checked on a hidden one,
  // as the setScreenRect test does; the platform path is the same.
  p.setCreateHidden(true);
  Window& w = ctx.createWindow({.title = "M", .size{200, 100}, .detached = true});
  SDL_Window* s = p.sdlWindow(w.id());
  REQUIRE(s != nullptr);
  REQUIRE((SDL_GetWindowFlags(s) & SDL_WINDOW_HIDDEN) != 0);
  if (!waylandDriver()) {
    const bool moved = p.moveWindow(w.id(), {120.4f, 33.6f});
    SDL_SyncWindow(s);
    int x = 0, y = 0;
    SDL_GetWindowPosition(s, &x, &y);
    CHECK(x == 120);
    CHECK(y == 34);
    // SDL's answer is passed on: the offscreen driver has no SetWindowPosition of its own, so
    // SDL records the position (a hidden window takes it) and answers unsupported.
    CHECK(moved == (std::string(SDL_GetCurrentVideoDriver()) != "offscreen"));
  } else {
    CHECK_FALSE(p.moveWindow(w.id(), {120, 34}));
  }
  ctx.setPlatform(nullptr);
}

TEST_CASE("a preview window is shown at once under setCreateHidden(true)") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  ctx.setPlatform(&p);
  p.setCreateHidden(true);
  Window& normal = ctx.createWindow({.title = "N", .size{200, 100}, .detached = true});
  Window& ghost = ctx.createWindow({.title = "G", .size{120, 80}, .detached = true, .kind = WindowKind::Preview});
  CHECK(p.isPendingShow(normal.id()));
  CHECK_FALSE(p.isPendingShow(ghost.id()));
  SDL_Window* s = p.sdlWindow(ghost.id());
  REQUIRE(s != nullptr);
  CHECK((SDL_GetWindowFlags(s) & SDL_WINDOW_HIDDEN) == 0);
  ctx.setPlatform(nullptr);
}

TEST_CASE("a preview window is borderless, always on top, a utility and not focusable") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  ctx.setPlatform(&p);
  Window& normal = ctx.createWindow({.title = "N", .size{200, 100}, .detached = true});
  Window& ghost = ctx.createWindow({.title = "G", .size{120, 80}, .detached = true, .kind = WindowKind::Preview});
  const SDL_WindowFlags f = SDL_GetWindowFlags(p.sdlWindow(ghost.id()));
  CHECK((f & SDL_WINDOW_BORDERLESS) != 0);
  CHECK((f & SDL_WINDOW_ALWAYS_ON_TOP) != 0);
  CHECK((f & SDL_WINDOW_UTILITY) != 0);
  CHECK((f & SDL_WINDOW_NOT_FOCUSABLE) != 0);
  // A Normal window keeps the ordinary flags.
  const SDL_WindowFlags n = SDL_GetWindowFlags(p.sdlWindow(normal.id()));
  CHECK((n & (SDL_WINDOW_BORDERLESS | SDL_WINDOW_ALWAYS_ON_TOP | SDL_WINDOW_UTILITY | SDL_WINDOW_NOT_FOCUSABLE)) == 0);
  CHECK((n & SDL_WINDOW_RESIZABLE) != 0);
  ctx.setPlatform(nullptr);
}

TEST_CASE("windowAt prefers the most recently raised of overlapping windows and skips preview windows") {
  sdl3::test::SdlVideo v;
  if (waylandDriver()) return;  // no positions on Wayland
  Context ctx;
  sdl3::Platform p;
  ctx.setPlatform(&p);
  // Created shown at their positions (offscreen keeps those): A, then B over it.
  Window& a = ctx.createWindow({.title = "A", .size{200, 100}, .detached = true, .desktopPos = Vec2{100, 100}});
  Window& b = ctx.createWindow({.title = "B", .size{200, 100}, .detached = true, .desktopPos = Vec2{150, 120}});
  SDL_SyncWindow(p.sdlWindow(a.id()));
  SDL_SyncWindow(p.sdlWindow(b.id()));
  REQUIRE(p.windowOrigin(a.id()) == std::optional<Vec2>{Vec2{100, 100}});
  REQUIRE(p.windowOrigin(b.id()) == std::optional<Vec2>{Vec2{150, 120}});
  const Vec2 overlap{200, 150}, onlyA{110, 110}, onlyB{320, 210};
  CHECK(p.windowAt(overlap) == std::optional<WindowId>{b.id()});  // created last
  p.raiseWindow(a.id());
  CHECK(p.windowAt(overlap) == std::optional<WindowId>{a.id()});
  CHECK(p.windowAt(onlyB) == std::optional<WindowId>{b.id()});
  p.raiseWindow(b.id());
  CHECK(p.windowAt(overlap) == std::optional<WindowId>{b.id()});
  CHECK(p.windowAt(onlyA) == std::optional<WindowId>{a.id()});
  // SDL_EVENT_WINDOW_FOCUS_GAINED and _SHOWN raise it too (the user clicked or showed it).
  SDL_Event e;
  SDL_zero(e);
  e.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
  e.window.windowID = SDL_GetWindowID(p.sdlWindow(a.id()));
  p.processEvent(ctx, e);
  CHECK(p.windowAt(overlap) == std::optional<WindowId>{a.id()});
  e.type = SDL_EVENT_WINDOW_SHOWN;
  e.window.windowID = SDL_GetWindowID(p.sdlWindow(b.id()));
  p.processEvent(ctx, e);
  CHECK(p.windowAt(overlap) == std::optional<WindowId>{b.id()});
  // A Preview window on top of both is skipped, also where it alone covers the point.
  Window& ghost = ctx.createWindow({.title = "G", .size{300, 200}, .detached = true, .kind = WindowKind::Preview,
                                    .desktopPos = Vec2{90, 90}});
  SDL_SyncWindow(p.sdlWindow(ghost.id()));
  REQUIRE(p.windowOrigin(ghost.id()).has_value());
  p.raiseWindow(ghost.id());
  CHECK(p.windowAt(overlap) == std::optional<WindowId>{b.id()});
  CHECK(p.windowAt(onlyA) == std::optional<WindowId>{a.id()});
  CHECK_FALSE(p.windowAt({95, 95}).has_value());  // only the ghost is there
  ctx.setPlatform(nullptr);
}

TEST_CASE("displays answers the usable bounds of every display") {
  sdl3::test::SdlVideo v;
  sdl3::Platform p;
  if (waylandDriver()) {
    CHECK(p.displays().empty());
    return;
  }
  int n = 0;
  SDL_DisplayID* ids = SDL_GetDisplays(&n);
  SDL_free(ids);
  const std::vector<Rect> ds = p.displays();
  REQUIRE_FALSE(ds.empty());
  CHECK(ds.size() == static_cast<std::size_t>(n));
  for (const Rect& r : ds) {
    CHECK(r.w > 0);
    CHECK(r.h > 0);
  }
}

TEST_CASE("an unknown window id is ignored by every new call") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  ctx.setPlatform(&p);
  Window& w = ctx.createWindow({.title = "W", .size{200, 100}, .detached = true, .desktopPos = Vec2{40, 50}});
  const WindowId unknown{9999};
  CHECK_FALSE(p.moveWindow(unknown, {10, 10}));
  p.raiseWindow(unknown);
  CHECK_FALSE(p.setPointerCapture(unknown, true));
  CHECK_FALSE(p.setPointerCapture(unknown, false));
  // A known window without mouse focus is not captured either (offscreen gives none).
  if (SDL_GetMouseFocus() != p.sdlWindow(w.id())) CHECK_FALSE(p.setPointerCapture(w.id(), true));
  // Nothing changed for the known window.
  if (!waylandDriver()) CHECK(p.windowAt({45, 55}) == std::optional<WindowId>{w.id()});
  ctx.setPlatform(nullptr);
}

TEST_CASE("huge coordinates are clamped to the int range before rounding") {
  constexpr int lo = std::numeric_limits<int>::min(), hi = std::numeric_limits<int>::max();
  CHECK(sdl3::detail::roundToInt(70.4) == 70);
  CHECK(sdl3::detail::roundToInt(-70.6) == -71);
  CHECK(sdl3::detail::roundToInt(1e30) == hi);
  CHECK(sdl3::detail::roundToInt(-1e30) == lo);
  CHECK(sdl3::detail::roundToInt(std::numeric_limits<double>::infinity()) == hi);
  CHECK(sdl3::detail::roundToInt(-std::numeric_limits<double>::infinity()) == lo);
  CHECK(sdl3::detail::roundToInt(std::numeric_limits<double>::quiet_NaN()) == 0);
  CHECK(sdl3::detail::sdlCoord(1e30f, 1.0f) == hi);
  CHECK(sdl3::detail::sdlCoord(-1e30f, 1.0f) == 1);
  // Through the platform: nothing overflows (UBSan/ASan builds would report it).
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  ctx.setPlatform(&p);
  p.setCreateHidden(true);
  Window& w = ctx.createWindow({.title = "H", .size{200, 100}, .detached = true, .desktopPos = Vec2{1e30f, -1e30f}});
  REQUIRE(p.sdlWindow(w.id()) != nullptr);
  p.moveWindow(w.id(), {1e30f, -1e30f});
  p.setWindowRect(w.id(), {1e30f, -1e30f, 200, 100});
  ctx.setPlatform(nullptr);
}

TEST_CASE("globalPointerPos answers the pointer in the desktop space") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  ctx.setPlatform(&p);
  if (waylandDriver()) {
    CHECK_FALSE(p.globalPointerPos().has_value());
    ctx.setPlatform(nullptr);
    return;
  }
  Window& w = ctx.createWindow({.title = "P", .size{200, 100}, .detached = true, .desktopPos = Vec2{70, 90}});
  SDL_Window* s = p.sdlWindow(w.id());
  REQUIRE(s != nullptr);
  SDL_SyncWindow(s);
  SDL_WarpMouseInWindow(s, 10, 20);
  SDL_PumpEvents();
  const std::optional<Vec2> g = p.globalPointerPos();
  REQUIRE(g.has_value());
  CHECK(std::isfinite(g->x));
  CHECK(std::isfinite(g->y));
  float sx = 0, sy = 0;
  SDL_GetGlobalMouseState(&sx, &sy);
  CHECK(g->x == sx);
  CHECK(g->y == sy);
  ctx.setPlatform(nullptr);
}

TEST_CASE("setPointerCapture asks SDL for a window with mouse focus and releases it") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  ctx.setPlatform(&p);
  if (waylandDriver()) {
    ctx.setPlatform(nullptr);
    return;
  }
  Window& other = ctx.createWindow({.title = "O", .size{200, 100}, .detached = true});
  Window& w = ctx.createWindow({.title = "C", .size{200, 100}, .detached = true});
  SDL_Window* s = p.sdlWindow(w.id());
  REQUIRE(s != nullptr);
  SDL_WarpMouseInWindow(s, 10, 10);
  SDL_PumpEvents();
  if (SDL_GetMouseFocus() != s) {  // the driver gave it no mouse focus: only the refusal
    CHECK_FALSE(p.setPointerCapture(w.id(), true));
    ctx.setPlatform(nullptr);
    return;
  }
  CHECK_FALSE(p.setPointerCapture(other.id(), true));  // not the window with mouse focus
  // The window with focus reaches SDL, and the answer is SDL's: true exactly when the window is
  // now capturing (the offscreen driver cannot capture and answers false).
  const bool on = p.setPointerCapture(w.id(), true);
  CHECK(on == ((SDL_GetWindowFlags(s) & SDL_WINDOW_MOUSE_CAPTURE) != 0));
  p.setPointerCapture(w.id(), false);
  CHECK((SDL_GetWindowFlags(s) & SDL_WINDOW_MOUSE_CAPTURE) == 0);
  ctx.setPlatform(nullptr);
}

TEST_CASE("windowAt skips hidden and minimised windows") {
  sdl3::test::SdlVideo v;
  if (waylandDriver()) return;
  Context ctx;
  sdl3::Platform p;
  ctx.setPlatform(&p);
  Window& a = ctx.createWindow({.title = "A", .size{200, 100}, .detached = true, .desktopPos = Vec2{100, 100}});
  Window& b = ctx.createWindow({.title = "B", .size{200, 100}, .detached = true, .desktopPos = Vec2{150, 120}});
  SDL_SyncWindow(p.sdlWindow(a.id()));
  SDL_SyncWindow(p.sdlWindow(b.id()));
  const Vec2 overlap{200, 150}, onlyB{320, 210};
  REQUIRE(p.windowAt(overlap) == std::optional<WindowId>{b.id()});
  SUBCASE("hidden") {
    SDL_HideWindow(p.sdlWindow(b.id()));
    SDL_SyncWindow(p.sdlWindow(b.id()));
    REQUIRE((SDL_GetWindowFlags(p.sdlWindow(b.id())) & SDL_WINDOW_HIDDEN) != 0);
    CHECK(p.windowAt(overlap) == std::optional<WindowId>{a.id()});
    CHECK_FALSE(p.windowAt(onlyB).has_value());
  }
  SUBCASE("minimised") {
    SDL_MinimizeWindow(p.sdlWindow(b.id()));
    SDL_SyncWindow(p.sdlWindow(b.id()));
    // The offscreen driver cannot minimise: checked where the driver can.
    if ((SDL_GetWindowFlags(p.sdlWindow(b.id())) & SDL_WINDOW_MINIMIZED) != 0) {
      CHECK(p.windowAt(overlap) == std::optional<WindowId>{a.id()});
      CHECK_FALSE(p.windowAt(onlyB).has_value());
    }  // else: the driver cannot minimise (offscreen); the hidden case covers the same check
  }
  // A created-hidden window (wb::App's pending windows) is skipped too.
  p.setCreateHidden(true);
  Window& c = ctx.createWindow({.title = "C", .size{400, 400}, .detached = true, .desktopPos = Vec2{0, 0}});
  REQUIRE(p.isPendingShow(c.id()));
  CHECK(p.windowAt({10, 10}) != std::optional<WindowId>{c.id()});
  ctx.setPlatform(nullptr);
}

namespace {
// A sticky drag in a shown detached window of `ctx` on `p`: a source panel and a target panel
// that accepts Move, both filling halves of the window.
struct StickySdl {
  Context& ctx;
  Window& win;
  Canvas& canvas;
  Panel& source;
  Panel& target;
  std::vector<DragResult> results;
  int drops = 0;
  explicit StickySdl(Context& c)
      : ctx(c), win(c.createWindow({.title = "S", .size{200, 100}, .detached = true})),
        canvas(win.root().add<Canvas>()), source(canvas.add<Panel>()), target(canvas.add<Panel>()) {
    source.layout().offsets = {0, 0, 100, 100};
    target.layout().offsets = {100, 0, 200, 100};
    target.setDropHandler({.over = [](const DragEvent& e) { return e.proposed; },
                           .drop = [this](const DragEvent&, DropAction) {
                             ++drops;
                             return true;
                           }});
    ctx.update(0);
  }
  bool start() {
    DragOptions o;
    o.label = "pick";
    o.finished = [this](const DragResult& r) { results.push_back(r); };
    return ctx.startStickyDrag(source, DragData{}, std::move(o));
  }
  void focusLost(sdl3::Platform& p) {
    SDL_Event e;
    SDL_zero(e);
    e.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    e.window.windowID = SDL_GetWindowID(p.sdlWindow(win.id()));
    p.processEvent(ctx, e);
  }
};
}  // namespace

namespace {
// A window with a running capture, and events for it as SDL sends them.
struct CaptureSdl {
  Context ctx;
  sdl3::Platform p;
  SDL_WindowID id = 0;
  std::vector<CapturedInput> got;
  explicit CaptureSdl(bool combinations) {
    ctx.setPlatform(&p);
    Window& win = ctx.createWindow({.title = "C", .size{200, 100}, .detached = true});
    ctx.update(0);
    id = SDL_GetWindowID(p.sdlWindow(win.id()));
    ctx.captureNextInput({.keys = true, .modifierKeys = true, .combinations = combinations},
                         [this](const CapturedInput& r) { got.push_back(r); });
  }
  void alt(bool down) {
    SDL_Event e;
    SDL_zero(e);
    e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    e.key.windowID = id;
    e.key.scancode = SDL_SCANCODE_LALT;
    e.key.key = SDLK_LALT;
    e.key.mod = down ? SDL_KMOD_LALT : SDL_KMOD_NONE;
    e.key.down = down;
    p.processEvent(ctx, e);
  }
  void focus(bool gained) {
    SDL_Event e;
    SDL_zero(e);
    e.type = gained ? SDL_EVENT_WINDOW_FOCUS_GAINED : SDL_EVENT_WINDOW_FOCUS_LOST;
    e.window.windowID = id;
    p.processEvent(ctx, e);
  }
};
}  // namespace

TEST_CASE("Alt let go by a lost focus is not captured") {
  sdl3::test::SdlVideo v;
  CaptureSdl f(true);
  f.alt(true);
  f.ctx.update(0);
  // SDL's order: the releases it makes up (SDL_ResetKeyboard), then the event.
  f.alt(false);
  f.focus(false);
  f.ctx.update(0);
  CHECK(f.got.empty());
  CHECK(f.ctx.capturingInput());
  f.alt(true);
  f.alt(false);
  f.ctx.update(0);
  REQUIRE(f.got.size() == 1);
  CHECK(std::get<Key>(f.got[0].input) == Key::LeftAlt);
}

TEST_CASE("Alt held when the focus returns is not captured") {
  sdl3::test::SdlVideo v;
  for (const bool combinations : {true, false}) {
    CAPTURE(combinations);
    CaptureSdl f(combinations);
    f.focus(false);
    f.ctx.update(0);
    // SDL's order on X11 and Wayland: the event, then a press for each modifier that is held.
    f.focus(true);
    f.alt(true);
    f.ctx.update(0);
    CHECK(f.got.empty());
    f.alt(false);
    f.ctx.update(0);
    CHECK(f.got.empty());
    CHECK(f.ctx.capturingInput());
    f.alt(true);
    f.alt(false);
    f.ctx.update(0);
    REQUIRE(f.got.size() == 1);
    CHECK(std::get<Key>(f.got[0].input) == Key::LeftAlt);
  }
}

TEST_CASE("losing focus to another app cancels a sticky drag") {
  sdl3::test::SdlVideo v;
  Context ctx;
  sdl3::Platform p;
  ctx.setPlatform(&p);
  StickySdl f(ctx);
  REQUIRE(f.start());
  SUBCASE("focus moves to another window of this platform: the drag goes on") {
    Window& other = ctx.createWindow({.title = "O", .size{200, 100}, .detached = true});
    SDL_RaiseWindow(p.sdlWindow(other.id()));
    SDL_PumpEvents();
    REQUIRE(SDL_GetKeyboardFocus() == p.sdlWindow(other.id()));
    f.focusLost(p);
    ctx.update(0);
    CHECK(ctx.dragSticky());
    CHECK(f.results.empty());
    ctx.cancelDrag();
  }
  SUBCASE("focus moves to a window that is not this platform's (another app)") {
    SDL_Window* foreign = SDL_CreateWindow("foreign", 100, 100, 0);
    REQUIRE(foreign != nullptr);
    SDL_RaiseWindow(foreign);
    SDL_PumpEvents();
    f.focusLost(p);
    CHECK(ctx.dragSticky());  // not from inside processEvent: posted
    ctx.update(0);
    CHECK_FALSE(ctx.dragActive());
    REQUIRE(f.results.size() == 1);
    CHECK(f.results[0].cancelled);
    SDL_DestroyWindow(foreign);
  }
  SUBCASE("focus goes to no window") {
    SDL_HideWindow(p.sdlWindow(f.win.id()));
    SDL_PumpEvents();
    REQUIRE(SDL_GetKeyboardFocus() == nullptr);
    f.focusLost(p);
    ctx.update(0);
    CHECK_FALSE(ctx.dragActive());
    REQUIRE(f.results.size() == 1);
    CHECK(f.results[0].cancelled);
  }
  SUBCASE("a dropping click already queued is handled first") {
    SDL_Window* foreign = SDL_CreateWindow("foreign", 100, 100, 0);
    REQUIRE(foreign != nullptr);
    ctx.queueEvent(f.win.id(), PointerEvent{PointerAction::Move, PointerType::Mouse, {150, 50}, 0, 0, 0, {}});
    ctx.queueEvent(f.win.id(), PointerEvent{PointerAction::Down, PointerType::Mouse, {150, 50}, 0, 0, 0, {}});
    f.focusLost(p);
    ctx.update(0);
    CHECK_FALSE(ctx.dragActive());
    CHECK(f.drops == 1);
    REQUIRE(f.results.size() == 1);
    CHECK_FALSE(f.results[0].cancelled);
    CHECK(f.results[0].action == DropAction::Move);
    SDL_DestroyWindow(foreign);
  }
  SUBCASE("without a sticky drag nothing is posted") {
    ctx.cancelDrag();
    f.results.clear();
    f.focusLost(p);
    ctx.update(0);
    CHECK(f.results.empty());
  }
  ctx.setPlatform(nullptr);
}

TEST_CASE("gamepadTypeFromSdl maps the families") {
  CHECK(sdl3::gamepadTypeFromSdl(SDL_GAMEPAD_TYPE_XBOX360) == GamepadType::Xbox);
  CHECK(sdl3::gamepadTypeFromSdl(SDL_GAMEPAD_TYPE_XBOXONE) == GamepadType::Xbox);
  CHECK(sdl3::gamepadTypeFromSdl(SDL_GAMEPAD_TYPE_PS3) == GamepadType::PlayStation);
  CHECK(sdl3::gamepadTypeFromSdl(SDL_GAMEPAD_TYPE_PS4) == GamepadType::PlayStation);
  CHECK(sdl3::gamepadTypeFromSdl(SDL_GAMEPAD_TYPE_PS5) == GamepadType::PlayStation);
  CHECK(sdl3::gamepadTypeFromSdl(SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO) == GamepadType::Nintendo);
  CHECK(sdl3::gamepadTypeFromSdl(SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT) == GamepadType::Nintendo);
  CHECK(sdl3::gamepadTypeFromSdl(SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT) == GamepadType::Nintendo);
  CHECK(sdl3::gamepadTypeFromSdl(SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR) == GamepadType::Nintendo);
  CHECK(sdl3::gamepadTypeFromSdl(SDL_GAMEPAD_TYPE_STANDARD) == GamepadType::Generic);
  CHECK(sdl3::gamepadTypeFromSdl(SDL_GAMEPAD_TYPE_GAMECUBE) == GamepadType::Generic);
  CHECK(sdl3::gamepadTypeFromSdl(SDL_GAMEPAD_TYPE_UNKNOWN) == GamepadType::Generic);
}
