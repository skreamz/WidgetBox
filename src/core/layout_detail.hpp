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

// A Column's (vertical) or Row's measure of self's visible children within `inner` (padding
// already removed; NaN or infinite: unbounded), with `spacing` between them: the content size,
// without padding. Children are measured through measureCached.
Size measureBoxChildren(Widget& self, bool vertical, Size inner, float spacing);

// A Column's or Row's arrange of self's visible children inside `inner`, through arrangeCached.
void arrangeBoxChildren(Widget& self, bool vertical, Rect inner, float spacing);

// The scroll along one axis that brings [pos, pos + len) inside [view, view + viewLen) from
// `offset`: none when it already is; the leading edges aligned when it starts before the view or
// is larger (ScrollArea's reveal, ItemView::scrollToIndex).
inline float revealAxis(float pos, float len, float view, float viewLen, float offset) {
    if (len > viewLen || pos < view) return offset + (pos - view);
    if (pos + len > view + viewLen) return offset + (pos + len - (view + viewLen));
    return offset;
}

}  // namespace wb::detail
