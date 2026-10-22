#pragma once

#include <algorithm>
#include <cmath>

#include "widgetbox/geometry.hpp"

namespace wb::sdl3::detail {

// SDL window coordinate for a platform-logical length: logical / factor, rounded, at least 1.
// `factor` is toLogicalFactor(pixelDensity, displayScale).
inline int sdlCoord(float logical, float factor) {
  return std::max(1, static_cast<int>(std::lround(logical / factor)));
}

// Platform-logical size of a window that is pw x ph physical pixels at `dpiScale`.
inline Size logicalFromPixels(int pw, int ph, float dpiScale) {
  return Size{static_cast<float>(pw) / dpiScale, static_cast<float>(ph) / dpiScale};
}

}  // namespace wb::sdl3::detail
