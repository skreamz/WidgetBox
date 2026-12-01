#include <doctest/doctest.h>

#include <widgetbox/app.hpp>
#include <widgetbox/sdl3.hpp>
#include <widgetbox/theme.hpp>

#include "app_detail.hpp"
#include "platform_math.hpp"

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

TEST_CASE("sdlTextInputArea keeps x, y and width and zeroes the height when asked") {
  // iOS: SDL's updateKeyboard shifts its view only for a text input rect with a height, so a
  // zero height keeps the IME's position and leaves the keyboard to WidgetBox's avoidance.
  const auto ios = sdl3::detail::sdlTextInputArea(Rect{15, 31, 30, 16}, 9, 1.5f, true);
  CHECK(ios.rect.x == 10);
  CHECK(ios.rect.y == 20);
  CHECK(ios.rect.w == 20);
  CHECK(ios.rect.h == 0);
  CHECK(ios.cursor == 6);
  // Elsewhere the height stays.
  const auto other = sdl3::detail::sdlTextInputArea(Rect{15, 31, 30, 16}, 9, 1.5f, false);
  CHECK(other.rect.x == 10);
  CHECK(other.rect.y == 20);
  CHECK(other.rect.w == 20);
  CHECK(other.rect.h == 11);
  CHECK(other.cursor == 6);
}
