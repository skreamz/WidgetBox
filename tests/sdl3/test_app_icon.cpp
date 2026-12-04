#include <doctest/doctest.h>

#include <cstddef>

#include <widgetbox/app.hpp>
#include <widgetbox/sdl3.hpp>

#include "app_detail.hpp"
#include "sdl_support.hpp"

using namespace wb;

namespace {

// A 4x4 opaque red RGBA PNG.
constexpr unsigned char kIcon[] = {
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00,
    0x04, 0x00, 0x00, 0x00, 0x04, 0x08, 0x06, 0x00, 0x00, 0x00, 0xa9, 0xf1, 0x9e, 0x7e, 0x00, 0x00, 0x00, 0x12, 0x49,
    0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0xf8, 0xcf, 0xc0, 0xf0, 0x1f, 0x19, 0x33, 0x90, 0x2e, 0x00, 0x00, 0x3c, 0x40,
    0x1f, 0xe1, 0xe0, 0x81, 0x77, 0xb4, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};

constexpr unsigned char kCorrupt[] = {'n', 'o', 't', ' ', 'a', ' ', 'P', 'N', 'G'};

// SDL_Quit (run by ~App) resets every hint, including the offscreen driver test_main.cpp sets.
struct OffscreenDriver {
  OffscreenDriver() { set(); }
  ~OffscreenDriver() { set(); }
  OffscreenDriver(const OffscreenDriver&) = delete;
  OffscreenDriver& operator=(const OffscreenDriver&) = delete;
  static void set() { SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen"); }
};

// Clears the icon whatever the test does.
struct IconGuard {
  ~IconGuard() { sdl3::setAppIcon(nullptr, 0); }
};

}  // namespace

TEST_CASE("App: a registered icon is applied to each window") {
  IconGuard guard;
  sdl3::setAppIcon(kIcon, sizeof kIcon);
  {
    OffscreenDriver offscreen;
    App app(AppOptions{.headless = true});
    app.context().createWindow({.title = "Second", .size{200, 100}, .detached = true});
    CHECK(sdl3::detail::appIconAppliedForTesting() == 2);
    CHECK(sdl3::detail::appIconDecodedForTesting());
  }
  sdl3::setAppIcon(nullptr, 0);
  CHECK(sdl3::detail::appIconAppliedForTesting() == 0);
  CHECK_FALSE(sdl3::detail::appIconDecodedForTesting());
}

TEST_CASE("App: a corrupt icon is ignored") {
  IconGuard guard;
  sdl3::setAppIcon(kCorrupt, sizeof kCorrupt);
  OffscreenDriver offscreen;
  App app(AppOptions{.headless = true});
  CHECK_FALSE(sdl3::detail::appIconDecodedForTesting());
  CHECK(sdl3::detail::appIconAppliedForTesting() == 0);
  app.iterate(false);
  CHECK(app.frameCount() == 1);
}
