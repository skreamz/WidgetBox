// Scaling presets: sanitising and the built-in set (Layer 3e).
#include "widgetbox/scale_preset.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace wb {

namespace {
float fix(float v, float def, float lo, float hi) { return std::isfinite(v) ? std::clamp(v, lo, hi) : def; }
float fixMargin(float v) { return std::isfinite(v) && v > 0.f ? v : 0.f; }
}  // namespace

ScalePreset sanitizedPreset(ScalePreset p) {
    p.scale = fix(p.scale, 1.f, 0.25f, 8.f);
    p.fontScale = fix(p.fontScale, 1.f, 0.5f, 4.f);
    p.minTargetSize = fix(p.minTargetSize, 0.f, 0.f, 256.f);
    p.overscan = fix(p.overscan, 0.f, 0.f, 0.2f);
    p.safeMargin = {fixMargin(p.safeMargin.left), fixMargin(p.safeMargin.top), fixMargin(p.safeMargin.right),
                    fixMargin(p.safeMargin.bottom)};
    return p;
}

float fitScale(Size available, Size design, ScaleFit fit) {
    auto usable = [](float v) { return std::isfinite(v) && v > 0.f; };
    const bool w = usable(available.w) && usable(design.w), h = usable(available.h) && usable(design.h);
    const float rw = w ? available.w / design.w : 0.f, rh = h ? available.h / design.h : 0.f;
    float s = 0.f;
    switch (fit) {
        case ScaleFit::Contain: s = w && h ? std::min(rw, rh) : 0.f; break;
        case ScaleFit::Cover: s = w && h ? std::max(rw, rh) : 0.f; break;
        case ScaleFit::Width: s = rw; break;
        case ScaleFit::Height: s = rh; break;
    }
    // A ratio of two finite positive floats may still overflow or underflow.
    if (!(s > 0.f) || !std::isfinite(s)) return 1.f;
    return std::clamp(s, 1.f / 64.f, 64.f);
}

namespace presets {
ScalePreset desktop() { return {"desktop", 1.f, 1.f, 0.f, 0.f, {}}; }
ScalePreset tv() { return {"tv", 1.5f, 1.25f, 48.f, 0.05f, {}}; }
ScalePreset handheld() { return {"handheld", 1.25f, 1.1f, 40.f, 0.f, Insets::all(8.f)}; }
ScalePreset phone() { return {"phone", 1.f, 1.f, 48.f, 0.f, Insets::all(8.f)}; }
}  // namespace presets

}  // namespace wb
