// wb::App's loop for games (continuous frames, the update handler, the event filter), without a
// GPU. What a renderer adds is in gpu/test_gpu_app_loop.cpp.
#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include <widgetbox/animation.hpp>
#include <widgetbox/app.hpp>
#include <widgetbox/button_prompt.hpp>
#include <widgetbox/hud.hpp>
#include <widgetbox/layout.hpp>
#include <widgetbox/scroll_area.hpp>
#include <widgetbox/theme.hpp>
#include <widgetbox/toast.hpp>
#include <widgetbox/sdl3.hpp>
#include <widgetbox/text_field.hpp>
#include <widgetbox/widgets.hpp>

#include "app_detail.hpp"
#include "sdl_support.hpp"

using namespace wb;
using wb::detail::FramePacer;

namespace {

double seconds() { return static_cast<double>(SDL_GetTicksNS()) / 1e9; }

// A headless App with its start-up frames drawn and nothing queued. SDL_Quit, in ~App, resets the
// video driver hint, but the environment test_main.cpp sets stays.
struct Game {
  App app{[] {
    AppOptions o;
    o.size = {320, 200};
    o.installText = false;
    o.headless = true;
    return o;
  }()};
  Context& ctx = app.context();
  SDL_WindowID window = SDL_GetWindowID(app.platform().sdlWindow(app.window().id()));

  Game() {
    settle();
    REQUIRE_FALSE(ctx.needsRedraw());
  }
  void settle() {
    for (int i = 0; i < 5; ++i) app.iterate(false);
  }
  SDL_Window* sdl() { return app.platform().sdlWindow(app.window().id()); }
  void push(SDL_Event e) { REQUIRE(SDL_PushEvent(&e)); }
  // A frame drawn from inside the event watch, as in Windows' and macOS' modal resize loop.
  void liveResize() {
    SDL_Event e{};
    e.window.type = SDL_EVENT_WINDOW_EXPOSED;
    e.window.windowID = window;
    e.window.data1 = 1;
    push(e);
  }
  // Blocks in iterate(true) for as long as the App waits, at most `most` seconds (a timer).
  double blocked(double most) {
    const TimerId bound = ctx.addTimer(most, [] {});
    const double start = seconds();
    app.iterate(true);
    const double took = seconds() - start;
    ctx.cancelTimer(bound);
    return took;
  }
};

SDL_Event key(SDL_WindowID w, SDL_Keycode code, bool down, bool repeat = false) {
  SDL_Event e{};
  e.key.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
  e.key.windowID = w;
  e.key.key = code;
  e.key.down = down;
  e.key.repeat = repeat;
  return e;
}

SDL_Event button(SDL_WindowID w, float x, float y, bool down) {
  SDL_Event e{};
  e.button.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
  e.button.windowID = w;
  e.button.button = SDL_BUTTON_LEFT;
  e.button.down = down;
  e.button.x = x;
  e.button.y = y;
  return e;
}

SDL_Event motion(SDL_WindowID w, float x, float y) {
  SDL_Event e{};
  e.motion.type = SDL_EVENT_MOUSE_MOTION;
  e.motion.windowID = w;
  e.motion.x = x;
  e.motion.y = y;
  return e;
}

SDL_Event wheel(SDL_WindowID w, float x, float y) {
  SDL_Event e{};
  e.wheel.type = SDL_EVENT_MOUSE_WHEEL;
  e.wheel.windowID = w;
  e.wheel.mouse_x = x;
  e.wheel.mouse_y = y;
  e.wheel.y = 1;
  return e;
}

SDL_Event finger(SDL_WindowID w, SDL_EventType type) {
  SDL_Event e{};
  e.tfinger.type = type;
  e.tfinger.windowID = w;
  e.tfinger.touchID = 7;
  e.tfinger.fingerID = 3;
  e.tfinger.x = 0.1f;
  e.tfinger.y = 0.1f;
  return e;
}

SDL_Event pen(SDL_WindowID w, bool down) {
  SDL_Event e{};
  e.ptouch.type = down ? SDL_EVENT_PEN_DOWN : SDL_EVENT_PEN_UP;
  e.ptouch.windowID = w;
  e.ptouch.which = 4;
  e.ptouch.down = down;
  e.ptouch.x = 20;
  e.ptouch.y = 20;
  return e;
}

SDL_Event penButton(SDL_WindowID w, bool down) {
  SDL_Event e{};
  e.pbutton.type = down ? SDL_EVENT_PEN_BUTTON_DOWN : SDL_EVENT_PEN_BUTTON_UP;
  e.pbutton.windowID = w;
  e.pbutton.which = 4;
  e.pbutton.button = 1;
  e.pbutton.down = down;
  e.pbutton.x = 20;
  e.pbutton.y = 20;
  return e;
}

SDL_Event penLeaves(SDL_WindowID w) {
  SDL_Event e{};
  e.pproximity.type = SDL_EVENT_PEN_PROXIMITY_OUT;
  e.pproximity.windowID = w;
  e.pproximity.which = 4;
  return e;
}

SDL_Event pad(SDL_GamepadButton b, bool down) {
  SDL_Event e{};
  e.gbutton.type = down ? SDL_EVENT_GAMEPAD_BUTTON_DOWN : SDL_EVENT_GAMEPAD_BUTTON_UP;
  e.gbutton.which = 9;
  e.gbutton.button = static_cast<Uint8>(b);
  e.gbutton.down = down;
  return e;
}

SDL_Event axis(SDL_GamepadAxis a, float value) {
  SDL_Event e{};
  e.gaxis.type = SDL_EVENT_GAMEPAD_AXIS_MOTION;
  e.gaxis.which = 9;
  e.gaxis.axis = static_cast<Uint8>(a);
  e.gaxis.value = static_cast<Sint16>(value * 32767.f);
  return e;
}

SDL_Event typed(SDL_WindowID w, const char* text) {
  SDL_Event e{};
  e.text.type = SDL_EVENT_TEXT_INPUT;
  e.text.windowID = w;
  e.text.text = text;
  return e;
}

SDL_Event composing(SDL_WindowID w, const char* text) {
  SDL_Event e{};
  e.edit.type = SDL_EVENT_TEXT_EDITING;
  e.edit.windowID = w;
  e.edit.text = text;
  e.edit.start = -1;
  e.edit.length = -1;
  return e;
}

SDL_Event ofType(Uint32 type) {
  SDL_Event e{};
  e.type = type;
  return e;
}

// Takes the focus and records what the UI hears, in words.
struct Hears : Widget {
  std::vector<std::string> heard;
  bool focusable() const override { return true; }
  bool handleEvent(const Event& e) override {
    if (const auto* k = std::get_if<KeyEvent>(&e)) heard.emplace_back(k->down ? (k->repeat ? "key repeat" : "key down") : "key up");
    if (const auto* g = std::get_if<GamepadEvent>(&e))
      heard.emplace_back(g->down ? (g->repeat ? "pad repeat" : "pad down") : "pad up");
    if (const auto* t = std::get_if<TextInputEvent>(&e)) heard.push_back("text " + t->utf8);
    if (const auto* p = std::get_if<PointerEvent>(&e)) {
      if (p->action == PointerAction::Down) heard.emplace_back("down");
      if (p->action == PointerAction::Up) heard.emplace_back("up");
      if (p->action == PointerAction::Cancel) heard.emplace_back("cancel");
      return p->action == PointerAction::Down;  // takes the press
    }
    return false;  // the axes go on to the stick's directions
  }
};

struct Field : TextField {
  using TextField::composing;
};

// Fills the window's top left 100 x 100.
template <class W, class... Args>
W& corner(Game& g, Args&&... args) {
  auto& canvas = g.app.window().root().add<Canvas>();
  auto& w = canvas.add<W>(std::forward<Args>(args)...);
  w.layout().offsets = {0, 0, 100, 100};
  g.settle();
  return w;
}

std::string joined(const std::vector<std::string>& list) {
  std::string out;
  for (const std::string& s : list) out += (out.empty() ? "" : ", ") + s;
  return out;
}

int count(const std::vector<std::string>& list, const std::string& what) {
  return static_cast<int>(std::count(list.begin(), list.end(), what));
}

}  // namespace

// ---- Continuous frames ----

TEST_CASE("continuous: a frame per iterate, and none once it is off") {
  Game g;
  CHECK_FALSE(g.app.continuous());
  CHECK(&g.app.setContinuous(true) == &g.app);
  CHECK(g.app.continuous());
  for (const bool mayBlock : {false, true}) {
    CAPTURE(mayBlock);
    const std::uint64_t before = g.app.frameCount();
    for (int i = 0; i < 50; ++i) REQUIRE(g.app.iterate(mayBlock));
    CHECK(g.app.frameCount() == before + 50);
  }
  g.app.setContinuous(false);
  CHECK_FALSE(g.app.continuous());
  const std::uint64_t before = g.app.frameCount();
  for (int i = 0; i < 50; ++i) REQUIRE(g.app.iterate(false));
  CHECK(g.app.frameCount() == before);
}

TEST_CASE("continuous: a headless App never waits between frames") {
  Game g;
  g.app.setContinuous(true);
  for (int i = 0; i < 3; ++i) g.app.iterate(true);  // the wake event of turning it on
  double fastest = 1;
  for (int i = 0; i < 30; ++i) {
    const double start = seconds();
    g.app.iterate(true);
    fastest = std::min(fastest, seconds() - start);
  }
  CHECK(fastest < 0.010);
}

TEST_CASE("continuous: no frames and no spinning while no window is visible") {
  Game g;
  g.app.setContinuous(true);
  g.app.iterate(false);
  // The offscreen driver cannot minimise. To the loop it is the same (countsAsVisible).
  REQUIRE_FALSE(detail::countsAsVisible(SDL_WINDOW_MINIMIZED));
  REQUIRE(SDL_HideWindow(g.sdl()));
  SDL_SyncWindow(g.sdl());
  g.settle();
  REQUIRE_FALSE(detail::countsAsVisible(SDL_GetWindowFlags(g.sdl())));
  const std::uint64_t before = g.app.frameCount();
  for (int i = 0; i < 3; ++i) CHECK(g.blocked(0.1) >= 0.08);
  for (int i = 0; i < 10; ++i) g.app.iterate(false);
  CHECK(g.app.frameCount() == before);
  // Back again: the frames go on by themselves.
  REQUIRE(SDL_ShowWindow(g.sdl()));
  SDL_SyncWindow(g.sdl());
  g.settle();
  const std::uint64_t shown = g.app.frameCount();
  for (int i = 0; i < 10; ++i) g.app.iterate(true);
  CHECK(g.app.frameCount() == shown + 10);
}

TEST_CASE("continuous: stopped while suspended, and going on after") {
  Game g;
  g.app.setContinuous(true);
  g.app.iterate(false);
  sdl3::test::sendAppEvent(SDL_EVENT_DID_ENTER_BACKGROUND);
  const std::uint64_t before = g.app.frameCount();
  for (int i = 0; i < 3; ++i) CHECK(g.blocked(0.1) >= 0.08);
  CHECK(g.app.frameCount() == before);
  sdl3::test::sendAppEvent(SDL_EVENT_WILL_ENTER_FOREGROUND);
  for (int i = 0; i < 10; ++i) g.app.iterate(true);
  CHECK(g.app.frameCount() == before + 10);
}

TEST_CASE("continuous: the Context suspended by the app itself draws and spins no more") {
  Game g;
  g.app.setContinuous(true);
  g.app.iterate(false);
  g.ctx.suspend();
  CHECK_FALSE(g.app.suspended());  // the App's own lifecycle only
  const std::uint64_t before = g.app.frameCount();
  g.app.iterate(false);
  for (int i = 0; i < 3; ++i) CHECK(g.blocked(0.1) >= 0.08);
  CHECK(g.app.frameCount() == before);
  g.ctx.resume();
}

TEST_CASE("continuous: the frame limit holds, and the loop sleeps") {
  Game g;
  g.app.setContinuous(true).setFrameLimit(50);
  const double start = seconds();
  const std::uint64_t before = g.app.frameCount();
  int iterates = 0;
  while (seconds() - start < 0.4) {
    g.app.iterate(true);
    ++iterates;
  }
  const double took = seconds() - start;
  const auto frames = static_cast<double>(g.app.frameCount() - before);
  CHECK(frames >= 2);
  CHECK(frames <= took * 50 + 2);
  CHECK(iterates <= frames * 2 + 20);
}

TEST_CASE("continuous: no frame of its own after a quit") {
  Game g;
  g.app.setContinuous(true);
  g.app.quit(3);
  const std::uint64_t before = g.app.frameCount();
  for (int i = 0; i < 5; ++i) CHECK_FALSE(g.app.iterate(true));
  CHECK(g.app.frameCount() == before);
  CHECK(g.app.run() == 3);
}

TEST_CASE("continuous: turned on inside the loop's wait, it wakes the loop") {
  // A main-thread callback runs in the wait's own event pump, with the App idle, as a lifecycle
  // handler does. It queues no event, so only setContinuous can end the wait.
  Game g;
  static App* target;
  target = &g.app;
  g.ctx.addTimer(5, [] {});
  std::thread other([] {
    SDL_RunOnMainThread([](void*) { target->setContinuous(true); }, nullptr, false);
  });
  other.join();
  const std::uint64_t before = g.app.frameCount();
  const double start = seconds();
  g.app.iterate(true);
  g.app.iterate(true);
  CHECK(seconds() - start < 3);
  CHECK(g.app.frameCount() >= before + 1);
}

TEST_CASE("frame pacing: after a frame that reached no window the next waits 16 ms") {
  FramePacer p;
  p.onFrame(10);
  p.onMissed(10);
  // Whole milliseconds, rounded up.
  const auto about = [](int ms, int want) { return ms == want || ms == want + 1; };
  CHECK(about(p.waitMs(true, true, std::nullopt, 10), 16));
  CHECK(p.waitMs(true, true, 0.005, 10) == 5);  // a sooner timer
  CHECK(about(p.waitMs(true, true, 9.0, 10), 16));
  CHECK(p.waitMs(true, true, std::nullopt, 10.017) == 0);
  CHECK(p.waitMs(false, true, std::nullopt, 10) == -1);  // nothing to draw
  CHECK(p.waitMs(true, false, std::nullopt, 10) == -1);  // no window to draw in
  CHECK(p.due(10.001));  // only the wait: an event that ends it draws
  p.reset();             // a window was shown
  CHECK(p.waitMs(true, true, std::nullopt, 10) == 0);
  p.onMissed(10);
  p.onFrame(10.001);  // this one reached it
  CHECK(p.waitMs(true, true, std::nullopt, 10.001) == 0);
  // With a limit the later of the two counts.
  p.setLimit(10);
  p.onFrame(20);
  p.onMissed(20);
  CHECK(about(p.waitMs(true, true, std::nullopt, 20), 100));
  p.setLimit(200);
  CHECK(about(p.waitMs(true, true, std::nullopt, 20), 16));
}

TEST_CASE("frame pacing: tries for a window that goes without a picture come further and further apart") {
  CHECK(FramePacer::retryDelay(0) == 0);
  CHECK(FramePacer::retryDelay(1) == 0);  // the first at once
  CHECK(FramePacer::retryDelay(2) == doctest::Approx(0.016));
  CHECK(FramePacer::retryDelay(3) == doctest::Approx(0.032));
  CHECK(FramePacer::retryDelay(5) == doctest::Approx(0.128));
  CHECK(FramePacer::retryDelay(6) == 0.25);
  CHECK(FramePacer::retryDelay(0xFFFFFFFFu) == 0.25);
}

TEST_CASE("frame pacing: only a second failed step in a row waits") {
  FramePacer p;
  const auto about = [](int ms, int want) { return ms == want || ms == want + 1; };
  CHECK(p.retryMs(10) == 0);
  p.onFailedStep(10);
  CHECK(p.retryMs(10) == 0);
  p.onFailedStep(10.001);
  CHECK(about(p.retryMs(10.001), 16));
  CHECK(about(p.retryMs(10.011), 6));
  CHECK(p.retryMs(10.018) == 0);
  p.onStep();
  CHECK(p.retryMs(10.001) == 0);
  p.onFailedStep(10.002);
  CHECK(p.retryMs(10.002) == 0);
}

// ---- The update handler ----

TEST_CASE("the update handler: before every Context::update, also one that draws nothing") {
  Game g;
  std::vector<std::string> order;
  CHECK(&g.app.setUpdateHandler([&](double) {
    order.emplace_back("game");
    g.ctx.post([&] { order.emplace_back("ui"); });  // in the same step's update
  }) == &g.app);
  const std::uint64_t before = g.app.frameCount();
  g.app.iterate(false);
  g.app.iterate(false);
  CHECK(order == std::vector<std::string>{"game", "ui", "game", "ui"});
  CHECK(g.app.frameCount() == before);
  // A frame that is not due yet under the limit.
  g.app.setFrameLimit(0.001);
  g.ctx.requestRedraw();
  g.app.iterate(false);
  const std::uint64_t limited = g.app.frameCount();
  order.clear();
  g.ctx.requestRedraw();
  g.app.iterate(false);
  CHECK(order == std::vector<std::string>{"game", "ui"});
  CHECK(g.app.frameCount() == limited);
}

TEST_CASE("the update handler: what it changes is drawn in the same frame") {
  Game g;
  struct Paints : Widget {
    int value = 0;
    std::vector<int> painted;
    void paintContent(Painter&) override { painted.push_back(value); }
  };
  auto& w = corner<Paints>(g);
  w.painted.clear();
  g.app.setContinuous(true).setUpdateHandler([&](double) { ++w.value; });
  for (int i = 0; i < 3; ++i) g.app.iterate(false);
  CHECK(w.painted == std::vector<int>{1, 2, 3});
}

TEST_CASE("the update handler: dt starts at 0 and adds up to the real time") {
  Game g;
  std::vector<double> dts;
  SDL_Delay(30);  // set late: the time before it is nobody's
  double first = 0, last = 0;
  g.app.setUpdateHandler([&](double dt) {
    last = seconds();
    if (dts.empty()) first = last;
    dts.push_back(dt);
  });
  SDL_Delay(30);
  for (int i = 0; i < 5; ++i) {
    g.app.iterate(false);
    SDL_Delay(10);
  }
  g.liveResize();  // a frame from the watch counts its time too
  SDL_Delay(10);
  g.app.iterate(false);
  REQUIRE(dts.size() == 7);
  CHECK(dts[0] == 0);
  double sum = 0;
  for (const double dt : dts) sum += dt;
  CHECK(sum >= 0.055);
  // Measured in the handler, a little after the loop read its clock.
  CHECK(sum == doctest::Approx(last - first).epsilon(0.1));
  CHECK(dts[5] >= 0.009);
  CHECK(dts[6] >= 0.009);
}

TEST_CASE("the update handler: not while suspended, and that time is left out") {
  Game g;
  double sum = 0;
  int calls = 0;
  g.app.setUpdateHandler([&](double dt) {
    sum += dt;
    ++calls;
    CHECK_FALSE(g.app.suspended());
  });
  std::vector<bool> inHandler;
  g.app.setLifecycleHandler([&](Lifecycle) { inHandler.push_back(g.app.suspended()); });
  CHECK_FALSE(g.app.suspended());
  g.app.iterate(false);
  const double start = seconds();
  double away = 0;
  SUBCASE("on the UI thread") {
    SDL_Delay(20);
    const double left = seconds();
    sdl3::test::sendAppEvent(SDL_EVENT_WILL_ENTER_BACKGROUND);
    CHECK_FALSE(g.app.suspended());
    sdl3::test::sendAppEvent(SDL_EVENT_DID_ENTER_BACKGROUND);
    CHECK(g.app.suspended());
    const int before = calls;
    g.app.iterate(false);
    g.liveResize();
    SDL_Delay(200);
    g.app.iterate(false);
    CHECK(calls == before);
    sdl3::test::sendAppEvent(SDL_EVENT_WILL_ENTER_FOREGROUND);
    away = seconds() - left;
    CHECK_FALSE(g.app.suspended());
    sdl3::test::sendAppEvent(SDL_EVENT_DID_ENTER_FOREGROUND);
    CHECK(inHandler == std::vector<bool>{false, true, false, false});
  }
  SUBCASE("on another thread, both applied by one iterate") {
    // The time counts from when each was raised, not from when the App came to it.
    std::thread other([&] {
      SDL_Delay(20);
      const double left = seconds();
      sdl3::test::sendAppEvent(SDL_EVENT_DID_ENTER_BACKGROUND);
      SDL_Delay(200);
      sdl3::test::sendAppEvent(SDL_EVENT_WILL_ENTER_FOREGROUND);
      away = seconds() - left;
    });
    other.join();
    CHECK_FALSE(g.app.suspended());  // not applied yet
  }
  SUBCASE("during an iterate") {
    g.ctx.post([&] { sdl3::test::sendAppEvent(SDL_EVENT_DID_ENTER_BACKGROUND); });
    const double left = seconds();
    g.app.iterate(false);
    CHECK(g.app.suspended());
    SDL_Delay(200);
    sdl3::test::sendAppEvent(SDL_EVENT_WILL_ENTER_FOREGROUND);
    away = seconds() - left;
  }
  SDL_Delay(20);
  g.app.iterate(false);
  const double real = seconds() - start;
  CHECK(sum >= 0.018);
  CHECK(sum <= real - away + 0.05);
  CHECK(sum >= real - away - 0.05);
}

TEST_CASE("the update handler: a background that was over before the last step is counted once") {
  // Raised on another thread during a step's wait for the UI, after the step had read its clock:
  // the time up to the step's own reading has been given out already.
  Game g;
  double sum = 0;
  bool send = false;
  double sleptIn = 0;
  g.app.setUpdateHandler([&](double dt) {
    sum += dt;
    if (!std::exchange(send, false)) return;
    const double start = seconds();
    std::thread other([] {
      sdl3::test::sendAppEvent(SDL_EVENT_DID_ENTER_BACKGROUND);
      SDL_Delay(60);
      sdl3::test::sendAppEvent(SDL_EVENT_WILL_ENTER_FOREGROUND);
    });
    other.join();
    sleptIn = seconds() - start;
  });
  g.app.iterate(false);
  const double start = seconds();
  send = true;
  g.app.iterate(false);
  g.app.iterate(false);
  const double real = seconds() - start;
  CHECK(sleptIn >= 0.055);
  CHECK(sum >= 0);
  CHECK(sum <= real - 0.055);
}

TEST_CASE("the update handler: a background both raised and over before a step never turns dt back") {
  // Both raised on another thread during the drain: the step after it runs, and only the next
  // iterate applies them. That step gave the time out already.
  Game g;
  std::vector<double> dts;
  g.app.setUpdateHandler([&](double dt) { dts.push_back(dt); });
  bool send = true;
  g.app.setEventFilter([&](const SDL_Event& e) {
    if (e.type != SDL_EVENT_KEY_DOWN || !std::exchange(send, false)) return false;
    std::thread other([] {
      sdl3::test::sendAppEvent(SDL_EVENT_DID_ENTER_BACKGROUND);
      SDL_Delay(60);
      sdl3::test::sendAppEvent(SDL_EVENT_WILL_ENTER_FOREGROUND);
    });
    other.join();
    return false;
  });
  g.app.iterate(false);
  const double start = seconds();
  g.push(key(g.window, SDLK_A, true));
  g.app.iterate(false);
  SDL_Delay(20);
  g.app.iterate(false);
  const double real = seconds() - start;
  REQUIRE(dts.size() == 3);
  CHECK(dts[1] >= 0.055);
  CHECK(dts[2] >= 0.019);
  CHECK(dts[1] + dts[2] <= real + 0.05);
}

TEST_CASE("the update handler: called in a live-resize frame") {
  Game g;
  int calls = 0;
  g.app.setUpdateHandler([&](double) { ++calls; });
  const std::uint64_t before = g.app.frameCount();
  g.liveResize();
  CHECK(calls == 1);  // before any iterate
  CHECK(g.app.frameCount() == before + 1);
  SUBCASE("an exception there waits for iterate") {
    g.app.setUpdateHandler([](double) { throw std::runtime_error("step"); });
    g.liveResize();  // not through SDL
    g.app.setUpdateHandler(nullptr);
    CHECK_THROWS_WITH_AS(g.app.iterate(false), "step", std::runtime_error);
    CHECK(g.app.iterate(false));
  }
}

TEST_CASE("the update handler: it may replace and remove itself") {
  Game g;
  std::vector<std::string> calls;
  std::vector<double> dts;
  // Captures more than std::function keeps inside itself, so a use after it was destroyed shows.
  const std::string name = "the first handler, long enough for the heap";
  g.app.setUpdateHandler([&, name](double) {
    g.app.setUpdateHandler([&](double dt) {
      calls.emplace_back("second");
      dts.push_back(dt);
      g.app.setUpdateHandler(nullptr);
      calls.emplace_back("removed");
    });
    calls.push_back(name);
  });
  g.app.iterate(false);
  SDL_Delay(20);
  g.app.iterate(false);
  g.app.iterate(false);
  CHECK(calls == std::vector<std::string>{name, "second", "removed"});
  // A replacement goes on with the clock.
  REQUIRE(dts.size() == 1);
  CHECK(dts[0] >= 0.019);
  // Where there was none it starts again.
  SDL_Delay(20);
  g.app.setUpdateHandler([&](double dt) { dts.push_back(dt); });
  g.app.iterate(false);
  REQUIRE(dts.size() == 2);
  CHECK(dts[1] == 0);
}

TEST_CASE("the update handler: it keeps its own state from call to call") {
  Game g;
  int seen = 0;
  g.app.setUpdateHandler([&seen, n = 0](double) mutable { seen = ++n; });
  for (int i = 0; i < 3; ++i) g.app.iterate(false);
  CHECK(seen == 3);
}

TEST_CASE("the update handler: a throw leaves iterate, and loses no event, post or time") {
  Game g;
  auto& hears = corner<Hears>(g);
  hears.focus();
  g.settle();
  double sum = 0;
  bool fail = false, posted = false;
  g.app.setUpdateHandler([&](double dt) {
    sum += dt;
    if (std::exchange(fail, false)) throw std::runtime_error("step");
  });
  g.app.iterate(false);
  const double start = seconds();
  SDL_Delay(20);
  // No visible window: a redraw request would not keep the next iterate from blocking.
  REQUIRE(SDL_HideWindow(g.sdl()));
  SDL_SyncWindow(g.sdl());
  g.settle();
  hears.heard.clear();
  SDL_Delay(30);  // the failing step's own dt, which must not come again
  fail = true;
  g.push(key(g.window, SDLK_A, true));
  g.ctx.post([&] { posted = true; });
  CHECK_THROWS_WITH_AS(g.app.iterate(false), "step", std::runtime_error);
  CHECK_FALSE(posted);
  SDL_Delay(20);
  CHECK(g.blocked(1) < 0.8);  // what the last iterate left undone does not wait for an event
  const double real = seconds() - start;
  CHECK(posted);
  CHECK(count(hears.heard, "key down") == 1);
  CHECK(sum >= 0.069);
  CHECK(sum <= real);
  CHECK(g.blocked(0.1) >= 0.08);  // and it is done now
}

TEST_CASE("the update handler: a throw loses none of the Context's time") {
  Game g;
  bool fail = false;
  g.app.setUpdateHandler([&](double) {
    if (std::exchange(fail, false)) throw std::runtime_error("step");
  });
  SUBCASE("a timer fires on time") {
    // Nothing visible or queued: only the timer wakes the loop, into the step that throws.
    REQUIRE(SDL_HideWindow(g.sdl()));
    SDL_SyncWindow(g.sdl());
    g.settle();
    double fired = 0;
    const double start = seconds();
    g.ctx.addTimer(0.5, [&] { fired = seconds() - start; });
    g.app.iterate(false);
    fail = true;
    const auto step = [&] {
      try {
        g.app.iterate(true);
      } catch (const std::runtime_error&) {
        CHECK_FALSE(fail);
      }
    };
    while (fired == 0 && seconds() - start < 3) step();
    CHECK_FALSE(fail);
    CHECK(fired >= 0.49);
    CHECK(fired < 0.8);
  }
  SUBCASE("in the loop") {
    g.app.iterate(false);
    const double before = g.ctx.time(), start = seconds();
    fail = true;
    SDL_Delay(60);
    CHECK_THROWS_WITH_AS(g.app.iterate(false), "step", std::runtime_error);
    CHECK(g.ctx.time() == before);
    SDL_Delay(20);
    g.app.iterate(false);
    CHECK(g.ctx.time() - before >= 0.079);
    CHECK(g.ctx.time() - before <= seconds() - start + 0.02);  // the first step began before `start`
  }
  SUBCASE("in a live-resize frame") {
    g.app.iterate(false);
    const double before = g.ctx.time(), start = seconds();
    fail = true;
    SDL_Delay(60);
    g.liveResize();
    CHECK_FALSE(fail);
    CHECK(g.ctx.time() == before);
    SDL_Delay(20);
    g.liveResize();
    CHECK(g.ctx.time() - before >= 0.079);
    CHECK(g.ctx.time() - before <= seconds() - start + 0.02);
    CHECK_THROWS_WITH_AS(g.app.iterate(false), "step", std::runtime_error);
  }
}

TEST_CASE("the update handler: an iterate inside it counts no time twice") {
  Game g;
  bool nested = false;
  g.app.setUpdateHandler([&](double) {
    if (!std::exchange(nested, false)) return;
    SDL_Delay(20);
    g.app.iterate(false);  // as a game's own modal loop does
  });
  g.app.iterate(false);
  const double before = g.ctx.time(), start = seconds();
  SDL_Delay(60);
  nested = true;
  g.app.iterate(false);
  CHECK_FALSE(nested);
  CHECK(g.ctx.time() - before >= 0.079);
  CHECK(g.ctx.time() - before <= seconds() - start + 0.02);  // the first step began before `start`
  // Nor does a later one.
  SDL_Delay(20);
  g.app.iterate(false);
  CHECK(g.ctx.time() - before >= 0.099);
  CHECK(g.ctx.time() - before <= seconds() - start + 0.02);
}

TEST_CASE("the update handler: one that throws every time does not spin") {
  Game g;
  bool fail = true;
  int calls = 0;
  g.app.setUpdateHandler([&](double) {
    ++calls;
    if (fail) throw std::runtime_error("step");
  });
  SUBCASE("continuous") { g.app.setContinuous(true); }
  SUBCASE("a still UI") {}
  SUBCASE("no window visible") {
    REQUIRE(SDL_HideWindow(g.sdl()));
    SDL_SyncWindow(g.sdl());
  }
  g.ctx.post([] {});
  const double start = seconds();
  while (seconds() - start < 0.4) CHECK_THROWS_WITH_AS(g.app.iterate(true), "step", std::runtime_error);
  CHECK(calls >= 3);
  CHECK(calls <= 40);  // 25 waits of 16 ms, and what ended a wait early
  // An event ends the wait at once.
  double quickest = 1;
  for (int i = 0; i < 20; ++i) {
    g.push(ofType(SDL_EVENT_USER));
    const double from = seconds();
    CHECK_THROWS_WITH_AS(g.app.iterate(true), "step", std::runtime_error);
    quickest = std::min(quickest, seconds() - from);
  }
  CHECK(quickest < 0.010);
  // Over once a step succeeds: a single throw holds nothing back.
  fail = false;
  g.app.iterate(false);
  quickest = 1;
  for (int i = 0; i < 20; ++i) {
    fail = true;
    CHECK_THROWS_WITH_AS(g.app.iterate(false), "step", std::runtime_error);
    fail = false;
    quickest = std::min(quickest, g.blocked(0.1));
  }
  CHECK(quickest < 0.010);
}

TEST_CASE("the update handler: it may quit, turn continuous on and close windows") {
  Game g;
  SUBCASE("quit") {
    g.app.setUpdateHandler([&](double) { g.app.quit(5); });
    CHECK_FALSE(g.app.iterate(false));
    CHECK(g.app.run() == 5);
  }
  SUBCASE("continuous") {
    g.app.setUpdateHandler([&](double) { g.app.setContinuous(true); });
    g.app.iterate(false);
    const std::uint64_t before = g.app.frameCount();
    for (int i = 0; i < 5; ++i) g.app.iterate(true);
    CHECK(g.app.frameCount() == before + 5);
  }
  SUBCASE("windows") {
    Window& tool = g.ctx.createWindow({.title = "Tool", .size{120, 80}, .detached = true});
    g.app.iterate(false);
    bool closed = false;
    Window* opened = nullptr;
    int backs = 0;
    g.app.setBackHandler([&](Window& w) {
      backs += &w == opened ? 1 : 0;
      return true;
    });
    g.app.setUpdateHandler([&](double) {
      if (std::exchange(closed, true)) return;
      g.ctx.destroyWindow(tool);
      opened = &g.ctx.createWindow({.title = "New", .size{120, 80}, .detached = true});
    });
    g.app.iterate(false);
    CHECK(g.ctx.windows().size() == 2);
    REQUIRE(opened != nullptr);
    // The window opened there is an ordinary one: shown, and its Back reaches the App.
    SDL_Window* s = g.app.platform().sdlWindow(opened->id());
    REQUIRE(s != nullptr);
    CHECK((SDL_GetWindowFlags(s) & SDL_WINDOW_HIDDEN) == 0);
    g.push(key(SDL_GetWindowID(s), SDLK_AC_BACK, true));
    g.app.iterate(false);
    CHECK(backs == 1);
  }
}

TEST_CASE("the update handler: the Context's own dt does not change") {
  Game g;
  struct Ticks : Widget {
    double sum = 0;
  };
  auto& w = corner<Ticks>(g);
  w.onTick([&](float dt) {
    w.sum += static_cast<double>(dt);
    return true;
  });
  g.app.setUpdateHandler([](double) { SDL_Delay(15); });
  g.app.iterate(false);
  w.sum = 0;
  const double start = seconds();
  for (int i = 0; i < 5; ++i) g.app.iterate(false);
  // Each step's 15 ms are in the next step's dt.
  CHECK(w.sum >= 0.055);
  CHECK(w.sum <= seconds() - start + 0.1);
}

// ---- The event filter ----

TEST_CASE("the event filter: keeps a press and lets others through") {
  Game g;
  auto& hears = corner<Hears>(g);
  hears.focus();
  g.settle();
  hears.heard.clear();
  std::vector<Uint32> seen;
  CHECK(&g.app.setEventFilter([&](const SDL_Event& e) {
    if (e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_TEXT_INPUT) seen.push_back(e.type);
    return e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_W;
  }) == &g.app);
  g.push(key(g.window, SDLK_W, true));
  g.push(key(g.window, SDLK_A, true));
  g.push(typed(g.window, "a"));
  g.app.iterate(false);
  CHECK(hears.heard == std::vector<std::string>{"key down", "text a"});
  CHECK(seen == std::vector<Uint32>{SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_DOWN, SDL_EVENT_TEXT_INPUT});
  // Removed: the UI gets everything again.
  g.app.setEventFilter(nullptr);
  g.push(key(g.window, SDLK_W, true));
  g.app.iterate(false);
  CHECK(count(hears.heard, "key down") == 2);
}

TEST_CASE("the event filter: every kind of input can be kept") {
  Game g;
  auto& hears = corner<Hears>(g);
  hears.focus();
  auto& field = g.app.window().root().add<Field>();
  g.settle();
  hears.heard.clear();
  g.app.setEventFilter([](const SDL_Event&) { return true; });
  g.push(key(g.window, SDLK_A, true));
  g.push(key(g.window, SDLK_A, true, true));
  g.push(typed(g.window, "a"));
  g.push(button(g.window, 20, 20, true));
  g.push(wheel(g.window, 20, 20));
  g.push(finger(g.window, SDL_EVENT_FINGER_DOWN));
  g.push(finger(g.window, SDL_EVENT_FINGER_MOTION));
  g.push(pen(g.window, true));
  g.push(penButton(g.window, true));
  g.push(pad(SDL_GAMEPAD_BUTTON_SOUTH, true));
  g.push(axis(SDL_GAMEPAD_AXIS_LEFTY, 1));
  g.push(axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 1));
  g.app.iterate(false);
  g.app.iterate(false);
  CHECK(hears.heard.empty());
  CHECK_FALSE(hears.state().has(WidgetState::Pressed));
  CHECK_FALSE(hears.state().has(WidgetState::Hovered));
  field.focus();
  g.settle();
  g.push(composing(g.window, "ni"));
  g.app.iterate(false);
  CHECK_FALSE(field.composing());
}

TEST_CASE("the event filter: a kept press whose release passes leaves nothing pressed") {
  struct Kind {
    const char* name;
    std::function<SDL_Event(SDL_WindowID)> down, up;
    const char* release;  // what the UI hears of it after a press of its own
    bool holds;           // a press that shows as WidgetState::Pressed
  };
  const auto fingerIs = [](SDL_EventType t) { return [t](SDL_WindowID w) { return finger(w, t); }; };
  const auto axisAt = [](SDL_GamepadAxis a, float v) { return [a, v](SDL_WindowID) { return axis(a, v); }; };
  const auto padIs = [](bool down) { return [down](SDL_WindowID) { return pad(SDL_GAMEPAD_BUTTON_DPAD_UP, down); }; };
  const std::vector<Kind> kinds{
      {"key", [](SDL_WindowID w) { return key(w, SDLK_SPACE, true); },
       [](SDL_WindowID w) { return key(w, SDLK_SPACE, false); }, "key up", false},
      {"mouse button", [](SDL_WindowID w) { return button(w, 20, 20, true); },
       [](SDL_WindowID w) { return button(w, 20, 20, false); }, "up", true},
      {"finger", fingerIs(SDL_EVENT_FINGER_DOWN), fingerIs(SDL_EVENT_FINGER_UP), "up", true},
      {"cancelled finger", fingerIs(SDL_EVENT_FINGER_DOWN), fingerIs(SDL_EVENT_FINGER_CANCELED), "cancel", true},
      {"pen", [](SDL_WindowID w) { return pen(w, true); }, [](SDL_WindowID w) { return pen(w, false); }, "up", true},
      {"pen button", [](SDL_WindowID w) { return penButton(w, true); },
       [](SDL_WindowID w) { return penButton(w, false); }, "up", true},
      {"gamepad button", padIs(true), padIs(false), "pad up", false},
      {"stick", axisAt(SDL_GAMEPAD_AXIS_LEFTY, -1), axisAt(SDL_GAMEPAD_AXIS_LEFTY, 0.1f), "pad up", false},
      {"trigger", axisAt(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 1), axisAt(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 0), "pad up",
       false},
  };
  for (const Kind& kind : kinds) {
    CAPTURE(kind.name);
    Game g;
    auto& hears = corner<Hears>(g);
    hears.focus();
    g.settle();
    hears.heard.clear();
    const auto presses = [&] {
      return count(hears.heard, "key down") + count(hears.heard, "down") + count(hears.heard, "pad down");
    };
    const auto send = [&](const SDL_Event& e) {
      g.push(e);
      g.app.iterate(false);
      g.app.iterate(false);
    };
    const auto waitForRepeats = [&] {  // past the delay of a held direction's first one
      g.ctx.update(0.45);              // the repeats go by the Context's time, so nothing sleeps
      g.app.iterate(false);
    };
    const SDL_Event down = kind.down(g.window), up = kind.up(g.window);

    // The filter keeps the press only, as a game does whose own press it is.
    bool kept = false;
    g.app.setEventFilter([&](const SDL_Event& e) { return e.type == down.type && !std::exchange(kept, true); });
    send(down);
    CHECK(kept);
    CHECK(hears.heard.empty());
    send(up);
    waitForRepeats();
    CHECK(presses() + count(hears.heard, "pad repeat") == 0);
    CHECK_FALSE(hears.state().has(WidgetState::Pressed));

    // The next press is an ordinary one, and its release cannot be kept, whatever the filter says.
    hears.heard.clear();
    g.app.setEventFilter(nullptr);
    send(down);
    CHECK(presses() == 1);
    CHECK(hears.state().has(WidgetState::Pressed) == kind.holds);
    int asked = 0;
    g.app.setEventFilter([&](const SDL_Event&) {
      ++asked;
      return true;
    });
    send(up);
    CHECK(asked >= 1);  // it sees the release all the same
    CHECK(count(hears.heard, kind.release) == 1);
    CHECK_FALSE(hears.state().has(WidgetState::Pressed));
    hears.heard.clear();
    waitForRepeats();
    CHECK(hears.heard.empty());
  }
}

TEST_CASE("the event filter: a stick is at rest where the UI lets go of it") {
  Game g;
  auto& hears = corner<Hears>(g);
  hears.focus();
  g.settle();
  hears.heard.clear();
  g.push(axis(SDL_GAMEPAD_AXIS_LEFTX, -1));
  g.app.iterate(false);
  REQUIRE(count(hears.heard, "pad down") == 1);
  g.app.setEventFilter([](const SDL_Event&) { return true; });
  g.push(axis(SDL_GAMEPAD_AXIS_LEFTX, -0.36f));  // still held: kept
  g.app.iterate(false);
  CHECK(count(hears.heard, "pad up") == 0);
  g.push(axis(SDL_GAMEPAD_AXIS_LEFTX, -0.34f));  // let go, though a real stick never reads 0
  g.app.iterate(false);
  CHECK(count(hears.heard, "pad up") == 1);
}

TEST_CASE("the event filter: kept input still sets the input family") {
  Game g;
  auto& hears = corner<Hears>(g);
  hears.focus();
  auto& prompt = g.app.window().root().add<ButtonPrompt>(GamepadButton::A);
  g.ctx.queueGamepadDevice({9, true, GamepadType::PlayStation, "pad"});
  g.settle();
  hears.heard.clear();
  std::vector<InputFamily> changes;
  const ScopedConnection changed = g.ctx.inputFamilyChanged.connect([&](InputFamily f) { changes.push_back(f); });
  g.app.setEventFilter([](const SDL_Event&) { return true; });
  const auto after = [&](const SDL_Event& e) {
    g.push(e);
    g.app.iterate(false);
    CHECK(prompt.shownFamily() == g.ctx.inputFamily());
    return g.ctx.inputFamily();
  };
  REQUIRE(prompt.shownFamily() == InputFamily::KeyboardMouse);
  CHECK(after(pad(SDL_GAMEPAD_BUTTON_SOUTH, true)) == InputFamily::PlayStation);
  CHECK(g.ctx.activeGamepad() == 9);
  CHECK(after(key(g.window, SDLK_W, true)) == InputFamily::KeyboardMouse);
  CHECK(after(finger(g.window, SDL_EVENT_FINGER_DOWN)) == InputFamily::Touch);
  CHECK(after(axis(SDL_GAMEPAD_AXIS_LEFTX, 0.45f)) == InputFamily::Touch);  // the UI's own threshold
  CHECK(after(axis(SDL_GAMEPAD_AXIS_LEFTX, 0.9f)) == InputFamily::PlayStation);
  CHECK(after(button(g.window, 200, 150, true)) == InputFamily::KeyboardMouse);
  CHECK(changes == std::vector<InputFamily>{InputFamily::PlayStation, InputFamily::KeyboardMouse, InputFamily::Touch,
                                            InputFamily::PlayStation, InputFamily::KeyboardMouse});
  CHECK(joined(hears.heard) == "");  // and the UI hears nothing of it
  // What the app sets holds until the next input, as without a filter; a pinned prompt stays.
  g.ctx.setInputFamily(InputFamily::Xbox);
  g.app.iterate(false);
  CHECK(prompt.shownFamily() == InputFamily::Xbox);
  prompt.setFamily(InputFamily::Nintendo);
  g.push(key(g.window, SDLK_W, true));
  g.app.iterate(false);
  CHECK(prompt.shownFamily() == InputFamily::Nintendo);
  CHECK(g.ctx.inputFamily() == InputFamily::KeyboardMouse);
}

TEST_CASE("the event filter: the end of a composition and a pen that leaves cannot be kept") {
  Game g;
  auto& field = corner<Field>(g);
  field.focus();
  g.settle();
  g.push(composing(g.window, "ni"));
  g.app.iterate(false);
  REQUIRE(field.composing());
  SDL_Event over{};
  over.pmotion.type = SDL_EVENT_PEN_MOTION;
  over.pmotion.windowID = g.window;
  over.pmotion.which = 4;
  over.pmotion.x = over.pmotion.y = 20;
  g.push(over);
  g.app.iterate(false);
  REQUIRE(field.state().has(WidgetState::Hovered));
  g.app.setEventFilter([](const SDL_Event&) { return true; });
  g.push(composing(g.window, ""));
  g.push(penLeaves(g.window));
  g.app.iterate(false);
  CHECK_FALSE(field.composing());
  CHECK_FALSE(field.state().has(WidgetState::Hovered));
}

TEST_CASE("the event filter: hover follows the motion that the UI gets") {
  Game g;
  auto& b = corner<Button>(g, "button");
  g.push(motion(g.window, 20, 20));
  g.app.iterate(false);
  REQUIRE(b.state().has(WidgetState::Hovered));
  g.app.setEventFilter([](const SDL_Event& e) { return e.type == SDL_EVENT_MOUSE_MOTION; });
  g.push(motion(g.window, 200, 150));  // on the game's own area, kept: the button stays lit
  g.app.iterate(false);
  CHECK(b.state().has(WidgetState::Hovered));
  SUBCASE("let through over the game's area, it ends the hover") {
    g.app.setEventFilter([](const SDL_Event& e) { return e.type == SDL_EVENT_MOUSE_BUTTON_DOWN; });
    g.push(motion(g.window, 200, 150));
    g.app.iterate(false);
  }
  SUBCASE("a pointer that leaves the window cannot be kept") {
    g.app.setEventFilter([](const SDL_Event&) { return true; });
    SDL_Event leave = ofType(SDL_EVENT_WINDOW_MOUSE_LEAVE);
    leave.window.windowID = g.window;
    g.push(leave);
    g.app.iterate(false);
  }
  CHECK_FALSE(b.state().has(WidgetState::Hovered));
}

TEST_CASE("the event filter: other events are processed whatever it says") {
  Game g;
  g.app.setEventFilter([](const SDL_Event&) { return true; });
  SUBCASE("a resize") {
    // The App reads the size before it drains: resized while its event is being filtered, only
    // the event's processing tells it before the update.
    g.app.setEventFilter([&](const SDL_Event& e) {
      if (e.type == SDL_EVENT_WINDOW_RESIZED) SDL_SetWindowSize(g.sdl(), 500, 320);
      return true;
    });
    Size updated{};
    g.app.setUpdateHandler([&](double) { updated = g.app.window().size(); });
    SDL_Event e = ofType(SDL_EVENT_WINDOW_RESIZED);
    e.window.windowID = g.window;
    g.push(e);
    g.app.iterate(false);
    CHECK(updated.w == doctest::Approx(500));  // before the update's own look at the windows
  }
  SUBCASE("an expose") {
    SDL_Event e = ofType(SDL_EVENT_WINDOW_EXPOSED);
    e.window.windowID = g.window;
    const std::uint64_t before = g.app.frameCount();
    g.push(e);
    g.app.iterate(false);
    CHECK(g.app.frameCount() == before + 1);
  }
  SUBCASE("a close") {
    SDL_Event e = ofType(SDL_EVENT_WINDOW_CLOSE_REQUESTED);
    e.window.windowID = g.window;
    g.push(e);
    CHECK_FALSE(g.app.iterate(false));
  }
}

TEST_CASE("the event filter: never sees lifecycle, quit and wake events") {
  Game g;
  std::vector<Uint32> seen;
  g.app.setEventFilter([&](const SDL_Event& e) {
    seen.push_back(e.type);
    return true;
  });
  const Uint32 own = SDL_RegisterEvents(1);
  REQUIRE(own != 0);
  int posted = 0;
  for (int round = 0; round < 2; ++round) {  // a kept wake event would stop the second
    g.ctx.post([&] { ++posted; });
    REQUIRE(SDL_HasEvent(g.app.platform().wakeEventType()));
    g.app.iterate(false);
  }
  CHECK(posted == 2);
  const std::vector<Uint32> hidden{SDL_EVENT_WILL_ENTER_BACKGROUND, SDL_EVENT_DID_ENTER_BACKGROUND,
                                   SDL_EVENT_WILL_ENTER_FOREGROUND, SDL_EVENT_DID_ENTER_FOREGROUND,
                                   SDL_EVENT_LOW_MEMORY,            SDL_EVENT_TERMINATING,
                                   SDL_EVENT_QUIT};
  for (const Uint32 type : hidden) g.push(ofType(type));  // a queued copy, as well as the watch's
  g.push(ofType(own));
  CHECK_FALSE(g.app.iterate(false));
  CHECK(std::count(seen.begin(), seen.end(), own) == 1);  // the app's own events it does see
  CHECK(std::count(seen.begin(), seen.end(), g.app.platform().wakeEventType()) == 0);
  for (const Uint32 type : hidden) CHECK(std::count(seen.begin(), seen.end(), type) == 0);
}

TEST_CASE("the event filter: a throw waits for the end of the drain, and loses no event") {
  Game g;
  auto& hears = corner<Hears>(g);
  hears.focus();
  // No visible window: only what the App itself knows keeps the next iterate from blocking.
  REQUIRE(SDL_HideWindow(g.sdl()));
  SDL_SyncWindow(g.sdl());
  g.settle();
  hears.heard.clear();
  int throws = 1;
  g.app.setEventFilter([&](const SDL_Event& e) {
    if (e.type == SDL_EVENT_KEY_DOWN && throws > 0) {
      --throws;
      throw std::runtime_error("filter " + std::to_string(throws));
    }
    return e.type == SDL_EVENT_KEY_DOWN;
  });
  bool posted = false;
  SUBCASE("the wake event behind it") {
    g.push(key(g.window, SDLK_A, true));
    g.push(key(g.window, SDLK_B, true));  // the filter still decides about the next one
    g.ctx.post([&] { posted = true; });
    CHECK_THROWS_WITH_AS(g.app.iterate(false), "filter 0", std::runtime_error);
    CHECK_FALSE(SDL_HasEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST));
    CHECK(g.blocked(1) < 0.8);
    CHECK(posted);
    CHECK(count(hears.heard, "key down") == 1);  // the one it threw on is the UI's
  }
  SUBCASE("a quit behind it") {
    g.push(key(g.window, SDLK_A, true));
    g.push(ofType(SDL_EVENT_QUIT));
    CHECK_THROWS_WITH_AS(g.app.iterate(false), "filter 0", std::runtime_error);
    CHECK_FALSE(g.app.iterate(true));
  }
  SUBCASE("a close and its quit ask the close handler once") {
    int asked = 0;
    g.app.window().setCloseHandler([&] { ++asked; });
    SDL_Event close = ofType(SDL_EVENT_WINDOW_CLOSE_REQUESTED);
    close.window.windowID = g.window;
    g.push(close);
    g.push(key(g.window, SDLK_A, true));
    g.push(ofType(SDL_EVENT_QUIT));
    CHECK_THROWS_WITH_AS(g.app.iterate(false), "filter 0", std::runtime_error);
    g.app.iterate(false);
    CHECK(asked == 1);
  }
  SUBCASE("a second throw in one drain: the first is passed on") {
    throws = 2;
    g.push(key(g.window, SDLK_A, true));
    g.push(key(g.window, SDLK_B, true));
    CHECK_THROWS_WITH_AS(g.app.iterate(false), "filter 1", std::runtime_error);
    CHECK(g.app.iterate(false));
    CHECK(count(hears.heard, "key down") == 2);
  }
}

TEST_CASE("the event filter: it may replace itself, quit, turn continuous on and close windows") {
  Game g;
  auto& hears = corner<Hears>(g);
  hears.focus();
  g.settle();
  hears.heard.clear();
  SUBCASE("replace") {
    const std::string name = "the first filter, long enough for the heap";
    std::vector<std::string> calls;
    g.app.setEventFilter([&, name](const SDL_Event& first) {
      if (first.type != SDL_EVENT_KEY_DOWN) return false;
      g.app.setEventFilter([&](const SDL_Event& e) {
        if (e.type != SDL_EVENT_KEY_DOWN) return false;
        g.app.setEventFilter(nullptr);
        calls.emplace_back("second");
        return true;
      });
      calls.push_back(name);
      return true;
    });
    for (int i = 0; i < 3; ++i) g.push(key(g.window, SDLK_A, true));
    g.app.iterate(false);
    CHECK(calls == std::vector<std::string>{name, "second"});  // each from the next event on
    CHECK(count(hears.heard, "key down") == 1);
  }
  SUBCASE("quit") {
    g.app.setEventFilter([&](const SDL_Event&) {
      g.app.quit(6);
      return true;
    });
    g.push(key(g.window, SDLK_A, true));
    CHECK_FALSE(g.app.iterate(false));
    CHECK(g.app.run() == 6);
  }
  SUBCASE("continuous") {
    g.app.setEventFilter([&](const SDL_Event&) {
      g.app.setContinuous(true);
      return false;
    });
    g.push(key(g.window, SDLK_A, true));
    g.app.iterate(true);
    g.app.setEventFilter(nullptr);
    const std::uint64_t before = g.app.frameCount();
    for (int i = 0; i < 5; ++i) g.app.iterate(true);
    CHECK(g.app.frameCount() >= before + 5);
  }
  SUBCASE("the event's own window") {
    Window& tool = g.ctx.createWindow({.title = "Tool", .size{120, 80}, .detached = true});
    const SDL_WindowID id = SDL_GetWindowID(g.app.platform().sdlWindow(tool.id()));
    g.settle();
    g.app.setEventFilter([&](const SDL_Event& e) {
      if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN) g.ctx.destroyWindow(tool);
      return false;
    });
    g.push(button(id, 5, 5, true));
    CHECK(g.app.iterate(false));
    CHECK(g.ctx.windows().size() == 1);
  }
}

TEST_CASE("the event filter: events it pushes and those of a nested pump keep their order") {
  Game g;
  auto& hears = corner<Hears>(g);
  hears.focus();
  g.settle();
  hears.heard.clear();
  // SDL lends an event its text until the next pump, which frees it. The nested pump's doing is
  // played here: the text is overwritten.
  std::string lent = "first";
  bool pushed = false;
  g.app.setEventFilter([&](const SDL_Event& e) {
    if (e.type != SDL_EVENT_TEXT_INPUT || std::exchange(pushed, true)) return false;
    CHECK(std::string(e.text.text) == "first");
    g.push(typed(g.window, "last"));
    SDL_PumpEvents();
    lent = "gone!";
    return false;
  });
  g.push(typed(g.window, lent.c_str()));
  g.push(typed(g.window, "second"));
  g.app.iterate(false);
  g.app.iterate(false);  // SDL ends a drain at the events that were there when it began
  CHECK(joined(hears.heard) == "text first, text second, text last");
}

TEST_CASE("the event filter: not asked about what the live-resize watch handles") {
  Game g;
  int seen = 0;
  g.app.setEventFilter([&](const SDL_Event& e) {
    seen += e.type == SDL_EVENT_WINDOW_EXPOSED ? 1 : 0;
    return true;
  });
  const std::uint64_t before = g.app.frameCount();
  g.liveResize();
  CHECK(seen == 0);  // the watch drew at once
  CHECK(g.app.frameCount() == before + 1);
  g.app.iterate(false);
  CHECK(seen == 1);  // and the drain has the event
}

// ---- Animations started after a rest ----

namespace {

// Things that animate for half a second, in an App that is at rest.
struct Animated : Game {
  static constexpr float kSeconds = 0.5f;
  Column& page = app.window().root().add<Column>();
  Button& press = page.add<Button>("Go");
  Counter& counter = page.add<Counter>();
  Counter& unseen = page.add<Counter>();  // counts to 100,000 in 100 s, hidden
  ScrollArea& area = page.add<ScrollArea>();
  Panel& panel = page.add<Panel>();
  Panel& blend = page.add<Panel>();
  float handled = 0;
  AnimationHandle fade;
  double begun = 0;

  Animated() {
    ctx.setReducedMotionOverride(false);
    auto t = std::make_shared<Theme>(*themes::dark());
    t->rule({"Panel", "blend"}, {.background = Color{0, 0, 0, 255}, .transitionSeconds = kSeconds, .transitionEase = Easing{Ease::Linear}});
    t->rule({"Panel", "blend", WidgetState::Disabled}, {.background = Color{250, 250, 250, 255}});
    ctx.setTheme(t);
    counter.setSeconds(kSeconds).setEasing(Ease::Linear);
    unseen.setSeconds(100).setEasing(Ease::Linear);
    unseen.setVisible(false);
    area.layout().preferred.h = 50;
    area.add<Panel>().layout().preferred.h = 1000;
    blend.setTag("blend");
    settle();
    unseen.setValue(100000);
    settle();
    REQUIRE_FALSE(ctx.needsRedraw());
    REQUIRE_FALSE(ctx.timeUntilNextTimer().has_value());
    begun = ctx.time();
  }
  void start() {
    counter.setValue(30000);
    area.scrollTo({0, 600}, {.seconds = kSeconds, .ease = Ease::Linear});
    panel.onTick([this](float dt) { return (handled += dt) < kSeconds; });
    fade = animate(panel).duration(kSeconds).fade(0, 1).start();
    blend.setEnabled(false);
    unseen.setValue(0);
    // Where it is after the rest, not before it.
    lived = unseen.displayedValue();
  }
  std::int64_t lived = 0;
  // At most `s` seconds in, and at least a little.
  void checkAt(double s) {
    CHECK(static_cast<double>(counter.displayedValue()) <= 30000 * s / kSeconds + 1);
    CHECK(counter.displayedValue() > 0);
    CHECK(static_cast<double>(area.scrollOffset().y) <= 600 * s / kSeconds + 1);
    CHECK(area.scrollOffset().y > 0);
    CHECK(static_cast<double>(handled) <= s + 1e-6);
    CHECK(static_cast<double>(fade.elapsed()) <= s + 1e-6);
    CHECK(fade.elapsed() > 0);
    CHECK(static_cast<double>(blend.style().background.r) <= 250 * s / kSeconds + 1);
  }
};

}  // namespace

TEST_CASE("after a rest: what an event, a handler or the filter starts plays from its beginning") {
  enum class From { Event, Job, Handler, HandlerInResize, Filter };
  for (const From from : {From::Event, From::Job, From::Handler, From::HandlerInResize, From::Filter})
    for (const double rest : {0.2, 2.0}) {
      CAPTURE(static_cast<int>(from));
      CAPTURE(rest);
      Animated g;
      bool go = false;
      const auto once = [&] {
        if (std::exchange(go, false)) g.start();
      };
      const ScopedConnection clicked = g.press.clicked.connect(once);
      if (from == From::Handler || from == From::HandlerInResize) g.app.setUpdateHandler([&](double) { once(); });
      if (from == From::Filter)
        g.app.setEventFilter([&](const SDL_Event& e) {
          if (e.type == SDL_EVENT_MOUSE_MOTION) once();
          return false;
        });
      g.settle();
      SDL_Delay(static_cast<Uint32>(rest * 1000));
      go = true;
      if (from == From::Filter) g.push(motion(g.window, 20, 5));
      if (from == From::Event) {
        const Vec2 at = g.press.bounds().center();
        g.push(button(g.window, at.x, at.y, true));
        g.push(button(g.window, at.x, at.y, false));
      }
      if (from == From::Job) g.ctx.post(once);
      if (from == From::HandlerInResize) g.liveResize();
      else g.app.iterate(false);
      REQUIRE_FALSE(go);
      g.checkAt(1.0 / 60);
      CHECK(static_cast<double>(g.lived) >= 1000 * (rest - 1.0 / 60) - 2);
      CHECK(static_cast<double>(g.lived) <= 1000 * (g.ctx.time() - g.begun) + 1);
      // And they run their whole length.
      const double t0 = g.ctx.time();
      while (g.fade.running() && g.ctx.time() - t0 < 5) {
        SDL_Delay(5);
        g.app.iterate(false);
        if (g.fade.running()) g.checkAt(g.ctx.time() - t0 + 1.0 / 60);
      }
      CHECK(g.ctx.time() - t0 >= Animated::kSeconds - 1.0 / 60 - 1e-6);
      CHECK(g.counter.displayedValue() == 30000);
      CHECK(g.area.scrollOffset().y == 600);
      CHECK(g.blend.style().background.r == 250);
    }
}

TEST_CASE("after a rest: a handler that starts something and throws, or runs an iterate") {
  for (const bool throws : {true, false}) {
    CAPTURE(throws);
    Animated g;
    int calls = 0;
    g.app.setUpdateHandler([&](double) {
      if (++calls != 1) return;
      g.start();
      if (throws) throw std::runtime_error("the game");
      g.app.iterate(false);
      g.checkAt(1.0 / 60);
    });
    SDL_Delay(300);
    if (throws) {
      CHECK_THROWS_AS(g.app.iterate(false), std::runtime_error);
      CHECK(g.counter.displayedValue() == 0);
    }
    g.app.iterate(false);
    g.checkAt(1.0 / 60);
    CHECK(g.lived >= 280);
    // Afterwards time counts as ever, also for what starts between two iterates.
    SDL_Delay(100);
    g.app.iterate(false);
    CHECK(g.fade.elapsed() >= 0.1f);
    g.app.setUpdateHandler(nullptr);
    float between = 0;
    g.blend.onTick([&](float dt) { return (between += dt) < 0; });
    SDL_Delay(100);
    g.app.iterate(false);
    CHECK(between >= 0.1f);
  }
}

TEST_CASE("after a rest: the event filter is told the time before each event") {
  for (const bool drawn : {false, true}) {
    CAPTURE(drawn);
    Animated g;
    int moves = 0;
    g.app.setEventFilter([&](const SDL_Event& e) {
      if (e.type != SDL_EVENT_MOUSE_MOTION) return false;
      if (++moves == 1) {
        if (drawn) g.app.iterate(false);  // a frame inside the drain, which takes the time up to here
        SDL_Delay(300);
        if (drawn) g.push(motion(g.window, 21, 5));  // the iterate would have taken it
      } else if (moves == 2) {
        g.start();
      }
      return false;
    });
    SDL_Delay(100);
    g.push(motion(g.window, 20, 5));
    if (!drawn) g.push(motion(g.window, 21, 5));
    g.app.iterate(false);
    REQUIRE(moves == 2);
    g.checkAt(1.0 / 60);
    CHECK(static_cast<double>(g.lived) >= 1000 * 0.38);
  }
}

TEST_CASE("after a rest: updates that a handler or the filter runs itself take nothing from what runs") {
  for (const bool filter : {false, true})
    for (const int nested : {1, 3}) {
      CAPTURE(filter);
      CAPTURE(nested);
      Animated g;
      auto t = std::make_shared<Theme>(*themes::dark());
      t->rule({"Panel", "blend"}, {.background = Color{0, 0, 0, 255}, .transitionSeconds = 25, .transitionEase = Easing{Ease::Linear}});
      t->rule({"Panel", "blend", WidgetState::Disabled}, {.background = Color{250, 250, 250, 255}});
      g.ctx.setTheme(t);
      g.settle();
      Panel& late = g.page.add<Panel>();
      double ticked = 0, lateTicked = 0;
      AnimationHandle ran;
      g.ctx.post([&] {
        g.panel.onTick([&](float dt) { return (ticked += static_cast<double>(dt)) >= 0; });
        ran = animate(g.panel).duration(100).fade(0, 1).start();
        g.blend.setEnabled(false);
      });
      g.app.iterate(false);
      const double t0 = g.ctx.time(), ticked0 = ticked, ran0 = static_cast<double>(ran.elapsed());
      const auto counted0 = static_cast<double>(g.unseen.displayedValue());
      const double blend0 = static_cast<double>(g.blend.style().background.r);
      bool go = true;
      const auto run = [&] {
        if (!std::exchange(go, false)) return;
        for (int i = 0; i < nested; ++i) g.ctx.update(1);
        late.onTick([&](float dt) { return (lateTicked += static_cast<double>(dt)) >= 0; });
      };
      if (filter) {
        g.app.setEventFilter([&](const SDL_Event& e) {
          if (e.type == SDL_EVENT_MOUSE_MOTION) run();
          return false;
        });
        g.push(motion(g.window, 20, 5));
      } else {
        g.app.setUpdateHandler([&](double) { run(); });
      }
      SDL_Delay(300);
      g.app.iterate(false);
      REQUIRE_FALSE(go);
      const double all = g.ctx.time() - t0;
      REQUIRE(all >= nested + 0.3);
      CHECK(ticked - ticked0 == doctest::Approx(all));
      CHECK(static_cast<double>(ran.elapsed()) - ran0 == doctest::Approx(all));
      CHECK(std::abs(static_cast<double>(g.unseen.displayedValue()) - counted0 - 1000 * all) <= 2);
      CHECK(std::abs(static_cast<double>(g.blend.style().background.r) - blend0 - 10 * all) <= 1.1);
      CHECK(lateTicked == doctest::Approx(1.0 / 60));
    }
}

TEST_CASE("after a rest: a click that ends a pause does not let the rest through") {
  Animated g;
  g.start();
  g.app.iterate(false);
  g.ctx.animator().setTimeScale(0);
  g.settle();
  const float at = g.fade.elapsed(), ticked = g.handled;
  const auto count = g.counter.displayedValue();
  const ScopedConnection clicked = g.press.clicked.connect([&] { g.ctx.animator().setTimeScale(1); });
  SDL_Delay(300);
  const Vec2 to = g.press.bounds().center();
  g.push(button(g.window, to.x, to.y, true));
  g.push(button(g.window, to.x, to.y, false));
  g.app.iterate(false);
  REQUIRE(g.ctx.animator().timeScale() == 1);
  CHECK(g.fade.elapsed() > at);
  CHECK(static_cast<double>(g.fade.elapsed() - at) <= 1.0 / 60 + 1e-6);
  CHECK(static_cast<double>(g.handled - ticked) <= 1.0 / 60 + 1e-6);
  CHECK(g.counter.displayedValue() - count <= 1001);
}

namespace {

// The strings an event brings, in one line.
std::string stringsOf(const SDL_Event& e) {
  const auto s = [](const char* p) { return std::string(p ? p : "-"); };
  std::string out;
  switch (e.type) {
    case SDL_EVENT_TEXT_INPUT: return s(e.text.text);
    case SDL_EVENT_TEXT_EDITING: return s(e.edit.text);
    case SDL_EVENT_TEXT_EDITING_CANDIDATES:
      for (int i = 0; i < e.edit_candidates.num_candidates; ++i) out += s(e.edit_candidates.candidates[i]) + ";";
      return out;
    case SDL_EVENT_DROP_FILE: return s(e.drop.data) + " from " + s(e.drop.source);
    case SDL_EVENT_CLIPBOARD_UPDATE:
      for (int i = 0; i < e.clipboard.num_mime_types; ++i) out += s(e.clipboard.mime_types[i]) + ";";
      return out;
    default: return {};
  }
}

// Strings that go when it does, or at once: as SDL's own at the next pump.
struct Mortal {
  std::vector<std::string> strings;
  std::vector<const char*> list;
  explicit Mortal(std::vector<std::string> s) : strings(std::move(s)) {
    for (const std::string& each : strings) list.push_back(each.c_str());
  }
  void die() {
    for (std::string& each : strings) std::fill(each.begin(), each.end(), '#');
  }
};

}  // namespace

TEST_CASE("the event filter: an iterate inside it leaves the event its own strings") {
  // Short ones, which one buffer would hold at the same place, and long ones.
  for (const std::string& tail : {std::string(), std::string(200, 'x')})
    for (const int depth : {1, 3})
      for (const bool throws : {false, true}) {
        CAPTURE(tail.size());
        CAPTURE(depth);
        CAPTURE(throws);
        Game g;
        auto& hears = corner<Hears>(g);
        hears.focus();
        g.settle();
        hears.heard.clear();
        std::deque<Mortal> given;  // each stays where it is
        const auto next = [&](int i) {
          const std::string n = std::to_string(i) + tail;
          SDL_Event e{};
          given.push_back(Mortal({"a" + n, "b" + n}));
          const Mortal& m = given.back();
          switch (i % 5) {
            case 0: e = typed(g.window, m.list[0]); break;
            case 1:
              e.drop.type = SDL_EVENT_DROP_FILE;
              e.drop.windowID = g.window;
              e.drop.data = m.list[0];
              e.drop.source = m.list[1];
              break;
            case 2:
              e.clipboard.type = SDL_EVENT_CLIPBOARD_UPDATE;
              e.clipboard.num_mime_types = 2;
              e.clipboard.mime_types = given.back().list.data();
              break;
            case 3:
              e.edit_candidates.type = SDL_EVENT_TEXT_EDITING_CANDIDATES;
              e.edit_candidates.windowID = g.window;
              e.edit_candidates.num_candidates = 2;
              e.edit_candidates.candidates = given.back().list.data();
              break;
            default: e = composing(g.window, m.list[0]); break;
          }
          return e;
        };
        std::size_t drained = 0;
        int level = 0;
        g.app.setEventFilter([&](const SDL_Event& e) {
          const std::string before = stringsOf(e);
          if (before.empty()) return false;
          CHECK(before.find('#') == std::string::npos);
          Mortal& own = given[drained++];
          if (level >= depth) return false;
          ++level;
          own.die();  // the pump frees them
          g.app.iterate(false);  // takes the next event
          --level;
          CHECK(stringsOf(e) == before);
          if (throws && level == 0) throw std::runtime_error("filter");
          return false;
        });
        std::vector<std::string> texts;
        for (int first = 0; first < 5; ++first) {
          for (int i = first; i <= first + depth; ++i) g.push(next(i));
          if (throws) CHECK_THROWS_WITH_AS(g.app.iterate(false), "filter", std::runtime_error);
          else g.app.iterate(false);
          g.app.iterate(false);
          CHECK(drained == given.size());
          // From the innermost out, each with its own text.
          for (int i = first + depth; i >= first; --i)
            if (i % 5 == 0) texts.push_back("text a" + std::to_string(i) + tail);
        }
        CHECK(joined(hears.heard) == joined(texts));
      }
}

TEST_CASE("after a rest: a timer and a toast that a handler starts have their whole time") {
  enum class From { Handler, HandlerInResize, Filter, Close, Resized, ResizedAtOnce, ResizedLive, Lifecycle, InTheWait };
  for (const From from : {From::Handler, From::HandlerInResize, From::Filter, From::Close, From::Resized,
                          From::ResizedAtOnce, From::ResizedLive, From::Lifecycle, From::InTheWait}) {
    CAPTURE(static_cast<int>(from));
    Animated g;
    constexpr double kSeconds = 0.3;
    double begun = 0, fired = 0, closed = 0;
    int repeats = 0;
    bool go = false;
    ScopedConnection onClosed;
    const auto once = [&] {
      if (!std::exchange(go, false)) return;
      begun = seconds();
      g.start();
      g.ctx.addTimer(kSeconds, [&] { fired = seconds(); });
      g.ctx.addRepeatingTimer(kSeconds, [&] { ++repeats; });
      onClosed = notify(g.app.window(), "Saved", {.seconds = kSeconds}).closed.connect([&] { closed = seconds(); });
    };
    if (from == From::Handler || from == From::HandlerInResize) g.app.setUpdateHandler([&](double) { once(); });
    if (from == From::Filter)
      g.app.setEventFilter([&](const SDL_Event&) {
        once();
        return false;
      });
    if (from == From::Close) g.app.window().setCloseHandler(once);
    const ScopedConnection resized = g.app.window().resized.connect([&](Size) { once(); });
    g.app.setLifecycleHandler([&](Lifecycle) { once(); });
    g.settle();
    SDL_Delay(600);
    go = true;
    const auto resize = [&] {
      REQUIRE(SDL_SetWindowSize(g.sdl(), 400, 260));
      SDL_SyncWindow(g.sdl());
    };
    switch (from) {
      case From::HandlerInResize: g.liveResize(); break;
      case From::Filter: g.push(motion(g.window, 20, 5)); break;
      case From::Close: {
        SDL_Event close = ofType(SDL_EVENT_WINDOW_CLOSE_REQUESTED);
        close.window.windowID = g.window;
        g.push(close);
        break;
      }
      case From::Resized: resize(); break;  // SDL's events are in the queue
      case From::ResizedAtOnce:
        resize();
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
        break;
      case From::ResizedLive:
        resize();
        g.liveResize();
        break;
      case From::Lifecycle: sdl3::test::sendAppEvent(SDL_EVENT_LOW_MEMORY); break;
      case From::InTheWait: {
        std::thread other([] {
          SDL_RunOnMainThread([](void*) { sdl3::test::sendAppEvent(SDL_EVENT_LOW_MEMORY); }, nullptr, false);
        });
        other.join();
        break;
      }
      default: break;
    }
    // The loop as it runs: it must also not sleep past what was started.
    if (from != From::HandlerInResize && from != From::ResizedLive) g.app.iterate(from == From::InTheWait || from == From::Lifecycle);
    while (g.app.context().time() == g.begun) g.app.iterate(true);
    REQUIRE_FALSE(go);
    g.checkAt(1.0 / 60 + 0.05);
    CHECK(fired == 0);
    CHECK(closed == 0);
    CHECK(repeats == 0);
    while (seconds() - begun < 5 && (fired == 0 || closed == 0)) g.app.iterate(true);
    CHECK(fired - begun >= kSeconds - 0.001);
    CHECK(closed - begun >= kSeconds - 0.001);
    CHECK(fired - begun < kSeconds + 0.25);
    CHECK(closed - begun < kSeconds + 0.4);
  }
}

TEST_CASE("after a rest: what the lifecycle handler starts around a background") {
  for (const SDL_EventType at : {SDL_EVENT_WILL_ENTER_BACKGROUND, SDL_EVENT_DID_ENTER_BACKGROUND,
                                 SDL_EVENT_WILL_ENTER_FOREGROUND, SDL_EVENT_DID_ENTER_FOREGROUND}) {
    CAPTURE(static_cast<int>(at));
    Animated g;
    const bool before = at == SDL_EVENT_WILL_ENTER_BACKGROUND || at == SDL_EVENT_DID_ENTER_BACKGROUND;
    int fired = 0;
    bool go = false;
    g.app.setLifecycleHandler([&](Lifecycle) {
      if (!std::exchange(go, false)) return;
      g.counter.setValue(30000);
      g.ctx.addTimer(0.5, [&] { ++fired; });
    });
    const auto send = [&](SDL_EventType type) {
      go = type == at;
      sdl3::test::sendAppEvent(type);
    };
    SDL_Delay(300);
    send(SDL_EVENT_WILL_ENTER_BACKGROUND);
    send(SDL_EVENT_DID_ENTER_BACKGROUND);
    CHECK(fired == 0);
    SDL_Delay(300);  // no iterate, as on a phone
    send(SDL_EVENT_WILL_ENTER_FOREGROUND);
    send(SDL_EVENT_DID_ENTER_FOREGROUND);
    g.app.iterate(false);
    REQUIRE_FALSE(go);
    CHECK(fired == 0);  // half a second has not passed: less than 0.3 since the earliest
    if (!before) CHECK(g.counter.displayedValue() <= 30000 / 30 + 1);
    // What the background saw begin has had its time.
    if (at == SDL_EVENT_DID_ENTER_BACKGROUND) CHECK(g.counter.displayedValue() >= 30000 * 3 / 5);
    SDL_Delay(before ? 250 : 550);
    g.app.iterate(false);
    CHECK(fired == 1);
    CHECK(g.counter.displayedValue() > 30000 / 30);
  }
}

TEST_CASE("after a rest: a filter that ran an iterate, for the UI's handlers after it") {
  Animated g;
  double fired = 0, begun = 0;
  g.app.window().setCloseHandler([&] {
    begun = seconds();
    g.ctx.addTimer(0.2, [&] { fired = seconds(); });
  });
  g.app.setEventFilter([&](const SDL_Event& e) {
    if (e.type != SDL_EVENT_WINDOW_CLOSE_REQUESTED) return false;
    g.app.iterate(false);
    SDL_Delay(300);
    return false;
  });
  SDL_Event close = ofType(SDL_EVENT_WINDOW_CLOSE_REQUESTED);
  close.window.windowID = g.window;
  g.push(close);
  g.app.iterate(false);
  REQUIRE(begun > 0);
  CHECK(fired == 0);
  while (fired == 0 && seconds() - begun < 5) g.app.iterate(true);
  CHECK(fired - begun >= 0.199);
}

TEST_CASE("after a rest: a lifecycle handler wakes the loop only for what it started") {
  enum class Starts { Later, Sooner, Redraw };
  for (const Starts starts : {Starts::Later, Starts::Sooner, Starts::Redraw}) {
    CAPTURE(static_cast<int>(starts));
    Game g;
    g.app.setLifecycleHandler([&](Lifecycle) {
      if (starts == Starts::Redraw) g.ctx.requestRedraw();
      else g.ctx.addTimer(starts == Starts::Sooner ? 0.05 : 5, [] {});
    });
    const TimerId first = g.ctx.addTimer(0.3, [] {});
    std::thread other([] {
      SDL_RunOnMainThread([](void*) { sdl3::test::sendAppEvent(SDL_EVENT_WILL_ENTER_BACKGROUND); }, nullptr, false);
    });
    other.join();
    const double start = seconds();
    g.app.iterate(true);
    if (starts != Starts::Redraw) g.app.iterate(true);
    CHECK((seconds() - start < 0.25) == (starts != Starts::Later));
    g.ctx.cancelTimer(first);
  }
}

TEST_CASE("after a rest: a lifecycle handler that started nothing leaves no time announced") {
  Animated g;
  int called = 0;
  g.app.setLifecycleHandler([&](Lifecycle) { ++called; });
  g.ctx.addTimer(5, [] {});
  SDL_Delay(100);
  sdl3::test::sendAppEvent(SDL_EVENT_WILL_ENTER_BACKGROUND);
  REQUIRE(called == 1);
  CHECK(g.ctx.timeUntilNextTimer().value() == doctest::Approx(5));
  // Started outside a handler, it has the whole next step, as ever.
  float between = 0;
  g.blend.onTick([&](float dt) { return (between += dt) < 0; });
  SDL_Delay(100);
  g.app.iterate(false);
  CHECK(between >= 0.1f);
}

TEST_CASE("after a rest: a still App with handlers waits as before") {
  Game g;
  g.app.setLifecycleHandler([](Lifecycle) {});
  const ScopedConnection resized = g.app.window().resized.connect([](Size) {});
  for (int i = 0; i < 3; ++i) CHECK(g.blocked(0.1) >= 0.08);
  sdl3::test::sendAppEvent(SDL_EVENT_DID_ENTER_BACKGROUND);
  for (int i = 0; i < 3; ++i) CHECK(g.blocked(0.1) >= 0.08);
}

TEST_CASE("the event filter: one that ran an iterate and then threw leaves an update to come") {
  Game g;
  auto& hears = corner<Hears>(g);
  hears.focus();
  REQUIRE(SDL_HideWindow(g.sdl()));
  SDL_SyncWindow(g.sdl());
  g.settle();
  hears.heard.clear();
  g.app.setEventFilter([&](const SDL_Event& e) {
    if (e.type != SDL_EVENT_KEY_DOWN) return false;
    g.app.iterate(false);
    throw std::runtime_error("filter");
  });
  g.push(key(g.window, SDLK_A, true));
  CHECK_THROWS_WITH_AS(g.app.iterate(false), "filter", std::runtime_error);
  CHECK(count(hears.heard, "key down") == 0);
  CHECK(g.blocked(1) < 0.8);
  CHECK(count(hears.heard, "key down") == 1);
}
