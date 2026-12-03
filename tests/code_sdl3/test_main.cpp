#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest/doctest.h>

#include <SDL3/SDL.h>

#include <cstdlib>

int main(int argc, char** argv) {
#if !defined(_WIN32)
  // Every App on Linux has an AT-SPI bridge (widgetbox::native): keep it off the developer's real
  // session and accessibility D-Bus, also when this binary runs outside ctest (which unsets them
  // too, cmake/WidgetBoxTestEnv.cmake).
  ::unsetenv("DBUS_SESSION_BUS_ADDRESS");
  ::unsetenv("AT_SPI_BUS_ADDRESS");
#endif
  // No test opens a visible window. SDL_Quit (each ~App) resets hints but not the environment, so
  // later Apps in this binary still get the offscreen driver.
  SDL_setenv_unsafe("SDL_VIDEO_DRIVER", "offscreen", 1);
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
  return doctest::Context(argc, argv).run();
}
