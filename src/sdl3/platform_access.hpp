#pragma once

#include "widgetbox/sdl3.hpp"

namespace wb::sdl3::detail {

// What wb::App and the tests ask of an sdl3::Platform beyond its public API (it befriends this). Not
// public API.
struct PlatformAccess {
  // Added to every window that the Platform creates from now on (AppRenderer::windowFlags).
  static void setWindowFlags(Platform& platform, SDL_WindowFlags flags) { platform.windowFlags_ = flags; }
  // For the tests. Replaces the window's cached logical factor, as a display of another scale would
  // give it. The next syncWindows reads the real one again.
  static void setFactor(Platform& platform, WindowId id, float factor) { platform.windows_.at(id).factor = factor; }
};

// Platform::keyAt with the layout given: what a scancode is printed with, as a key event would
// report it.
Key keyAt(Key position, SDL_Keycode (*layout)(SDL_Scancode));

}  // namespace wb::sdl3::detail
