// SDL3 backend for WidgetBox. Includes <SDL3/SDL.h>.
#pragma once

#include <SDL3/SDL.h>

namespace wb::sdl3 {

// Factor that converts SDL window coordinates to platform logical units
// (physical pixels / dpiScale): pixelDensity / displayScale. Returns 1 if either value is
// not finite and > 0.
float toLogicalFactor(float pixelDensity, float displayScale);

}  // namespace wb::sdl3
