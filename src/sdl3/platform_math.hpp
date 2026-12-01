#pragma once

#include <algorithm>
#include <cmath>
#include <limits>

#include "widgetbox/context.hpp"
#include "widgetbox/geometry.hpp"

namespace wb::sdl3::detail {

// v rounded to the nearest int, clamped to int's range first so a huge (or infinite) value
// never overflows lround or the cast; NaN is 0.
inline int roundToInt(double v) {
  if (std::isnan(v)) return 0;
  constexpr double lo = std::numeric_limits<int>::min(), hi = std::numeric_limits<int>::max();
  return static_cast<int>(std::llround(std::clamp(v, lo, hi)));
}

// SDL window coordinate for a platform-logical length: logical / factor, rounded, at least 1.
// `factor` is toLogicalFactor(pixelDensity, displayScale).
inline int sdlCoord(float logical, float factor) {
  return std::max(1, roundToInt(static_cast<double>(logical) / static_cast<double>(factor)));
}

// A text input area in SDL window coordinates (SDL_SetTextInputArea's rect and cursor).
struct SdlTextInputArea {
    struct {
        int x, y, w, h;
    } rect;
    int cursor;
};

// Converts a platform-logical text input area with the window's cached factor (the inverse of
// toLogical): x and y floored, w and h ceiled, the cursor offset rounded. `zeroHeight` (iOS) sends
// a height of 0: SDL's UIKit view controller shifts its whole view up to uncover the text input
// rect only when that rect has a height (SDL_uikitviewcontroller.m updateKeyboard), and WidgetBox's
// keyboard avoidance does that job instead; x, y and the width still place the IME.
inline SdlTextInputArea sdlTextInputArea(Rect logical, float cursorOffset, float factor, bool zeroHeight = false) {
    auto conv = [factor](float v) { return v / factor; };
    return {{static_cast<int>(std::floor(conv(logical.x))), static_cast<int>(std::floor(conv(logical.y))),
             static_cast<int>(std::ceil(conv(logical.w))),
             zeroHeight ? 0 : static_cast<int>(std::ceil(conv(logical.h)))},
            static_cast<int>(std::lround(conv(cursorOffset)))};
}

// PlatformBackend::windowScale for a window whose logical factor (platform logical units per
// SDL coordinate) is `factor`: SDL coordinates per platform logical unit, 1 for a factor that
// is not finite and positive.
inline float desktopScale(float factor) { return std::isfinite(factor) && factor > 0 ? 1.0f / factor : 1.0f; }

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
