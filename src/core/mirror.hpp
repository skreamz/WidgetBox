#pragma once
// Reflecting places and sides for a right-to-left layout (not installed). A widget works its places
// out left to right and reflects each once, in the function that both paint() and hit-testing call.
#include "widgetbox/event.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/widget.hpp"

namespace wb::detail {

/// Whether w is laid out from right to left.
inline bool rtl(const Widget& w) { return w.layoutDirection() == LayoutDirection::RightToLeft; }

/// r reflected left to right inside box. Done twice it is r again.
inline Rect mirrorIn(Rect box, Rect r) { return {2 * box.x + box.w - r.x - r.w, r.y, r.w, r.h}; }
inline Rect mirrorIf(bool on, Rect box, Rect r) { return on ? mirrorIn(box, r) : r; }

/// What a pointer holds stays under it while a window is resized: left to right it stands on the left
/// edge, which stays, and right to left it moves along with the right one. How far a box that went from
/// `before` to `now` took it; 0 left to right.
inline float startMoved(bool right, Rect before, Rect now) {
    return right ? now.x + now.w - (before.x + before.w) : 0.f;
}

/// w's bounds without `pad`, whose left is at the side where the layout starts. Its insides are the
/// screen's: what is worked out left to right starts from bounds().inset(pad) instead.
inline Rect paddedBox(const Widget& w, const Insets& pad) {
    return mirrorIf(rtl(w), w.bounds(), w.bounds().inset(pad));
}

/// The part `uv` of a texture turned round left to right.
inline Rect flippedUv(Rect uv) { return {uv.x + uv.w, uv.y, -uv.w, uv.h}; }

// Each of these gives its argument back unless `on`.

/// Left and right exchanged.
inline Insets sided(Insets i, bool on) { return on ? Insets{i.right, i.top, i.left, i.bottom} : i; }

/// Start and End exchanged; Center and Fill kept.
inline Align sided(Align a, bool on) {
    if (!on) return a;
    return a == Align::Start ? Align::End : a == Align::End ? Align::Start : a;
}

/// Left and Right exchanged; other keys kept.
inline Key sided(Key k, bool on) {
    if (!on) return k;
    return k == Key::Left ? Key::Right : k == Key::Right ? Key::Left : k;
}

/// The D-pad's left and right exchanged, and the two shoulders; other buttons kept.
inline GamepadButton sided(GamepadButton b, bool on) {
    if (!on) return b;
    switch (b) {
    case GamepadButton::DPadLeft: return GamepadButton::DPadRight;
    case GamepadButton::DPadRight: return GamepadButton::DPadLeft;
    case GamepadButton::LeftShoulder: return GamepadButton::RightShoulder;
    case GamepadButton::RightShoulder: return GamepadButton::LeftShoulder;
    default: return b;
    }
}

}  // namespace wb::detail
