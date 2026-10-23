#pragma once
// Internal layout helpers shared with the overlay (not installed).
#include <optional>

#include "widgetbox/widget.hpp"

namespace wb::detail {

// Places c inside r as Canvas::arrange places each visible child (anchors, offsets, limits).
void arrangeCanvasChild(Widget& c, Rect r);

// c's size as a layout would give it within `available` (NaN or infinite: unbounded): its
// preferred size, else its measure, clamped to its min and max sizes. A fixedWidth replaces
// layout().preferred.w (the height is then measured at that width).
Size preferredSize(Widget& c, Size available, std::optional<float> fixedWidth = std::nullopt);

}  // namespace wb::detail
