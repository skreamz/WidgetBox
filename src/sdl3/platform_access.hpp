#pragma once

#include "widgetbox/sdl3.hpp"

namespace wb::sdl3::detail {

// Test access to an sdl3::Platform (which befriends it). Not public API.
struct PlatformAccess {
  // Replaces the window's cached logical factor, as a display of another scale would give it. The
  // next syncWindows reads the real one again.
  static void setFactor(Platform& platform, WindowId id, float factor) { platform.windows_.at(id).factor = factor; }
};

}  // namespace wb::sdl3::detail
