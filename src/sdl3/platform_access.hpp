#pragma once

#include <string>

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
// Platform::keyLabel likewise.
std::string keyLabel(Key position, SDL_Keycode (*layout)(SDL_Scancode));
// The capital of a letter that keyboards have (Latin, Greek, Cyrillic, Armenian), by Unicode; any other
// character as it is. So are the sharp s and the dotless i, which the capital of another letter would
// stand for. By no locale, unlike std::towupper.
char32_t upperLetter(char32_t c);

}  // namespace wb::sdl3::detail
