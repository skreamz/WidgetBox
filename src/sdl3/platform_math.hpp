#pragma once

#include <algorithm>
#include <cmath>

#include "widgetbox/context.hpp"
#include "widgetbox/geometry.hpp"

namespace wb::sdl3::detail {

// SDL window coordinate for a platform-logical length: logical / factor, rounded, at least 1.
// `factor` is toLogicalFactor(pixelDensity, displayScale).
inline int sdlCoord(float logical, float factor) {
  return std::max(1, static_cast<int>(std::lround(logical / factor)));
}

// A text input area in SDL window coordinates (SDL_SetTextInputArea's rect and cursor).
struct SdlTextInputArea {
    struct {
        int x, y, w, h;
    } rect;
    int cursor;
};

// Converts a platform-logical text input area with the window's cached factor (the inverse of
// toLogical): x and y floored, w and h ceiled, the cursor offset rounded.
inline SdlTextInputArea sdlTextInputArea(Rect logical, float cursorOffset, float factor) {
    auto conv = [factor](float v) { return v / factor; };
    return {{static_cast<int>(std::floor(conv(logical.x))), static_cast<int>(std::floor(conv(logical.y))),
             static_cast<int>(std::ceil(conv(logical.w))), static_cast<int>(std::ceil(conv(logical.h)))},
            static_cast<int>(std::lround(conv(cursorOffset)))};
}

// A window's rect in screen logical units (PlatformBackend::windowOrigin/windowAt): its SDL
// position and size times the window's factor, the units setWindowRect takes.
inline Rect screenLogicalRect(int x, int y, int w, int h, float factor) {
  return Rect{static_cast<float>(x) * factor, static_cast<float>(y) * factor, static_cast<float>(w) * factor,
              static_cast<float>(h) * factor};
}

// Platform-logical size of a window that is pw x ph physical pixels at `dpiScale`.
inline Size logicalFromPixels(int pw, int ph, float dpiScale) {
  return Size{static_cast<float>(pw) / dpiScale, static_cast<float>(ph) / dpiScale};
}

// Resizes `w` to pw x ph physical pixels at the dpi scale it has (which may differ from the
// display's, if setDpiScale rejected that); a no-op when the logical size is unchanged.
inline void resizeToPixels(Window& w, int pw, int ph) {
  const Size logical = logicalFromPixels(pw, ph, w.dpiScale());
  if (w.size().w != logical.w || w.size().h != logical.h) w.resize(logical);
}

}  // namespace wb::sdl3::detail
