#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest/doctest.h>

#include <SDL3/SDL.h>

int main(int argc, char** argv) {
  // No test opens a visible window. SDL_Quit (each ~App) resets hints but not the environment, so
  // later Apps in this binary still get the offscreen driver.
  SDL_setenv_unsafe("SDL_VIDEO_DRIVER", "offscreen", 1);
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
  return doctest::Context(argc, argv).run();
}
