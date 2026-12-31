// The video driver of a headless App. Not in test_app.cpp, which tests/app_vulkan builds again with a
// renderer: these cases take the suite's driver away, so an App with one would open a real window.
#include <doctest/doctest.h>

#include <SDL3/SDL.h>

#include <array>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

#include <widgetbox/app.hpp>

#include "scratch.hpp"

using namespace wb;

namespace {

// No video driver chosen, as in an ordinary run (test_main.cpp chooses offscreen for the suite, so that
// no test opens a visible window), and no X11 or Wayland display to reach: there an App that asks for
// the real driver fails to start instead of opening a window on the desktop. Everything is put back at the end.
struct NoDriverChosen {
  NoDriverChosen() {
    SDL_Quit();  // a hint of any priority goes
    for (auto& [name, value] : saved) {
      if (const char* v = SDL_getenv_unsafe(name)) value = v;
      SDL_unsetenv_unsafe(name);
    }
    // Without WAYLAND_DISPLAY a client tries "wayland-0" in the runtime folder: one without sockets.
    SDL_setenv_unsafe("XDG_RUNTIME_DIR", wb::test::scratchDir().c_str(), 1);
    REQUIRE(SDL_GetHint(SDL_HINT_VIDEO_DRIVER) == nullptr);
  }
  ~NoDriverChosen() {
    SDL_Quit();
    for (const auto& [name, value] : saved) {
      if (value) SDL_setenv_unsafe(name, value->c_str(), 1);
      else SDL_unsetenv_unsafe(name);
    }
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
  }
  NoDriverChosen(const NoDriverChosen&) = delete;
  NoDriverChosen& operator=(const NoDriverChosen&) = delete;

  std::array<std::pair<const char*, std::optional<std::string>>, 5> saved{{{"SDL_VIDEO_DRIVER", {}},
                                                                           {"SDL_VIDEODRIVER", {}},
                                                                           {"DISPLAY", {}},
                                                                           {"WAYLAND_DISPLAY", {}},
                                                                           {"XDG_RUNTIME_DIR", {}}}};
};

std::string videoDriver() {
  const char* d = SDL_GetCurrentVideoDriver();
  return d ? d : "(none)";
}

std::string driverHint() {
  const char* h = SDL_GetHint(SDL_HINT_VIDEO_DRIVER);
  return h ? h : "(unset)";
}

// Watches the driver's hint, and makes every driver the App asks for unavailable: the environment is
// what SDL reads first. `then` is the environment's driver once the hint is back.
struct DriversGone {
  const char* then;
  std::string asked;  // the hint's first value
  int changes = 0;
  explicit DriversGone(const char* after) : then(after) {
    changes = 2;
    REQUIRE(SDL_AddHintCallback(SDL_HINT_VIDEO_DRIVER, &DriversGone::changed, this));
    changes = 0;  // without the call made at once
  }
  ~DriversGone() { SDL_RemoveHintCallback(SDL_HINT_VIDEO_DRIVER, &DriversGone::changed, this); }
  DriversGone(const DriversGone&) = delete;
  DriversGone& operator=(const DriversGone&) = delete;
  static void SDLCALL changed(void* self, const char*, const char*, const char* value) {
    auto& d = *static_cast<DriversGone*>(self);
    if (++d.changes == 1) {
      d.asked = value ? value : "(unset)";
      SDL_setenv_unsafe("SDL_VIDEO_DRIVER", "none such", 1);
    } else if (d.changes == 2) {
      SDL_setenv_unsafe("SDL_VIDEO_DRIVER", d.then, 1);
    }
  }
};

}  // namespace

TEST_CASE("a headless App takes a video driver without a display") {
  const NoDriverChosen none;
  // The host keeps SDL up, so the hints outlive the App.
  REQUIRE(SDL_InitSubSystem(SDL_INIT_EVENTS));
  AppOptions o{.headless = true};
  SUBCASE("the option") {}
  SUBCASE("the environment") {
    o.headless = false;
    SDL_setenv_unsafe("WIDGETBOX_APP_HEADLESS", "1", 1);
  }
  {
    App app(o);
    SDL_unsetenv_unsafe("WIDGETBOX_APP_HEADLESS");
    CHECK(videoDriver() == "offscreen");
    CHECK(driverHint() == "(unset)");  // a later App that is not headless gets the real driver
    app.iterate(false);
    CHECK(app.frameCount() == 1);
  }
  CHECK(driverHint() == "(unset)");
  SDL_QuitSubSystem(SDL_INIT_EVENTS);
}

TEST_CASE("a headless App keeps the video driver that was chosen") {
  const NoDriverChosen none;
  std::string hint = "dummy";
  bool up = false;
  SUBCASE("SDL_VIDEO_DRIVER") { SDL_setenv_unsafe("SDL_VIDEO_DRIVER", "dummy", 1); }
  SUBCASE("SDL_VIDEODRIVER, its older name") { SDL_setenv_unsafe("SDL_VIDEODRIVER", "dummy", 1); }
  SUBCASE("a hint") { SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy"); }
  SUBCASE("a weak hint") { SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_DEFAULT); }
  SUBCASE("video that is up already") {
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
    REQUIRE(SDL_InitSubSystem(SDL_INIT_VIDEO));
    SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
    hint = "(unset)";
    up = true;
  }
  {
    App app(AppOptions{.headless = true});
    CHECK(videoDriver() == "dummy");
    CHECK(driverHint() == hint);
    app.iterate(false);
    CHECK(app.frameCount() == 1);
  }
  if (up) {
    CHECK(videoDriver() == "dummy");
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
  }
}

// An SDL built without them.
TEST_CASE("a headless App without such a driver starts on SDL's own choice") {
  const NoDriverChosen none;
  DriversGone gone("offscreen");
  {
    App app(AppOptions{.headless = true});
    CHECK(videoDriver() == "offscreen");
    CHECK(gone.asked == "offscreen,dummy");
    CHECK(gone.changes == 2);
    app.iterate(false);
    CHECK(app.frameCount() == 1);
  }
}

TEST_CASE("a headless App that cannot start leaves the video driver's hint as it was") {
  const NoDriverChosen none;
  REQUIRE(SDL_InitSubSystem(SDL_INIT_EVENTS));
  DriversGone gone("none such");
  CHECK_THROWS_AS(App(AppOptions{.headless = true}), std::runtime_error);
  CHECK(gone.asked == "offscreen,dummy");
  CHECK(gone.changes == 2);
  SDL_unsetenv_unsafe("SDL_VIDEO_DRIVER");
  CHECK(driverHint() == "(unset)");
  SDL_QuitSubSystem(SDL_INIT_EVENTS);
}
