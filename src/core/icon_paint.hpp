#pragma once
// The one place an Icon is drawn (internal, not installed).
#include "mirror.hpp"
#include "widgetbox/command.hpp"
#include "widgetbox/painter.hpp"

namespace wb::detail {

/// Draws `icon` over `dst`, which the caller has already reflected: in `foreground` when it is monochrome,
/// and turned round when it asks for that (Icon::mirrored) and `w` is laid out right to left.
inline void paintIcon(Painter& p, const Widget& w, const Icon& icon, Rect dst, Color foreground) {
    p.image(icon.texture, dst, icon.mirrored && rtl(w) ? flippedUv(icon.uv) : icon.uv,
            icon.monochrome ? foreground : Color{255, 255, 255, 255});
}

}  // namespace wb::detail
