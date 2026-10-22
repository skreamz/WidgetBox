#pragma once

#include <doctest/doctest.h>

#include <SDL3/SDL.h>

namespace wb::sdl3::test {

// RAII video + gamepad subsystem for one test case.
struct SdlVideo {
  SdlVideo() { REQUIRE(SDL_InitSubSystem(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)); }
  ~SdlVideo() { SDL_QuitSubSystem(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD); }
  SdlVideo(const SdlVideo&) = delete;
  SdlVideo& operator=(const SdlVideo&) = delete;
};

}  // namespace wb::sdl3::test
