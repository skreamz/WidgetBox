#include <doctest/doctest.h>

#include <widgetbox/app.hpp>
#include <widgetbox/sdl3.hpp>
#include <widgetbox/theme.hpp>

#include "app_detail.hpp"

using namespace wb;

TEST_CASE("appearanceFromSdl maps the three themes") {
  CHECK(sdl3::appearanceFromSdl(SDL_SYSTEM_THEME_LIGHT) == Appearance::Light);
  CHECK(sdl3::appearanceFromSdl(SDL_SYSTEM_THEME_DARK) == Appearance::Dark);
  CHECK(sdl3::appearanceFromSdl(SDL_SYSTEM_THEME_UNKNOWN) == Appearance::Unknown);
}

TEST_CASE("the App applies the system appearance at startup") {
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
  App app(AppOptions{.headless = true});
  const Theme* before = &app.context().theme();
  // The offscreen driver reports no theme.
  CHECK(SDL_GetSystemTheme() == SDL_SYSTEM_THEME_UNKNOWN);
  CHECK(app.context().systemAppearance() == Appearance::Unknown);
  CHECK(&app.context().theme() == before);
  // A theme change event re-reads it.
  SDL_Event e{};
  e.type = SDL_EVENT_SYSTEM_THEME_CHANGED;
  CHECK(app.platform().processEvent(app.context(), e));
  CHECK(app.context().systemAppearance() == Appearance::Unknown);
  app.iterate(false);
  CHECK(&app.context().theme() == before);
}

TEST_CASE("the App re-reads the native settings on the events that may change them") {
  CHECK(detail::refreshesSettings(SDL_EVENT_SYSTEM_THEME_CHANGED));
  CHECK(detail::refreshesSettings(SDL_EVENT_WINDOW_FOCUS_GAINED));
  CHECK(detail::refreshesSettings(SDL_EVENT_DISPLAY_CONTENT_SCALE_CHANGED));
  CHECK_FALSE(detail::refreshesSettings(SDL_EVENT_WINDOW_RESIZED));
  CHECK_FALSE(detail::refreshesSettings(SDL_EVENT_MOUSE_MOTION));
  // DID_ENTER_FOREGROUND is a lifecycle event: the App's watch applies it (applyLifecycle), so
  // it never reaches the loop's event check.
  CHECK(detail::lifecycleOf(SDL_EVENT_DID_ENTER_FOREGROUND));
}
