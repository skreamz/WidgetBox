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

// What SDL_SendAppEvent does with a lifecycle event (SDL 3.4.18, SDL_events.c): it runs the event
// watches on the calling thread and never queues the event. SDL_PushEvent runs the watches, then
// queues a copy, which SDL_FlushEvent drops again on the same thread. Every lifecycle test uses
// this, never a bare push.
inline void sendAppEvent(SDL_EventType type) {
  SDL_Event e{};
  e.type = type;
  CHECK(SDL_PushEvent(&e));
  SDL_FlushEvent(type);
}

}  // namespace wb::sdl3::test
