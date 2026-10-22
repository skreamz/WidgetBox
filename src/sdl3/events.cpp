#include <widgetbox/sdl3.hpp>

#include <cmath>

namespace wb::sdl3 {

float toLogicalFactor(float pixelDensity, float displayScale) {
  if (!std::isfinite(pixelDensity) || !std::isfinite(displayScale) || !(pixelDensity > 0.0f) ||
      !(displayScale > 0.0f)) {
    return 1.0f;
  }
  return pixelDensity / displayScale;
}

}  // namespace wb::sdl3
