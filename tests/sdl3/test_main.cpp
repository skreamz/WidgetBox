#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest/doctest.h>

#include <SDL3/SDL.h>

int main(int argc, char** argv) {
  // No test opens a visible window.
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
  return doctest::Context(argc, argv).run();
}
