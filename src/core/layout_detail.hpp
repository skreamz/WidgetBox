#pragma once
// Internal layout helpers shared with the overlay (not installed).
#include <optional>

#include "widgetbox/widget.hpp"

namespace wb::detail {

// Places c inside r as Canvas::arrange places each visible child (anchors, offsets, limits).
void arrangeCanvasChild(Widget& c, Rect r);

// lp.aspectRatio when it is a positive finite number, else 0 (none).
float aspectOf(const LayoutParams& lp);

// The box an aspect-ratio widget (aspectOf(lp) > 0) takes inside `slot`: the largest box with the
// ratio that fits the slot and lp.maxSize, clamped per axis to lp.minSize and lp.maxSize, placed
// across by alignX and down by alignY (Start, Center or End; Fill counts as Center). A box larger
// than the slot overhangs it the same way. Without a ratio, the slot unchanged.
Rect fitAspect(Rect slot, const LayoutParams& lp, Align alignX, Align alignY);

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

// The scroll along one axis, from `offset`, that brings [pos, pos + len) inside the view
// [view, view + viewLen) by `align`, unclamped (the caller clamps it to the content). Nearest:
// none when it already is inside; else the leading edges aligned when it starts before the view
// or is larger, the trailing edges when it ends after. Start and End align that edge, Center the
// centres (ScrollArea's reveal, ItemView::scrollToIndex, TextEdit::revealPosition).
inline float revealAxis(float offset, float view, float viewLen, float pos, float len, RevealAlign align) {
    switch (align) {
    case RevealAlign::Start: return offset + (pos - view);
    case RevealAlign::Center: return offset + ((pos + len * 0.5f) - (view + viewLen * 0.5f));
    case RevealAlign::End: return offset + (pos + len - (view + viewLen));
    case RevealAlign::Nearest: break;
    }
    if (len > viewLen || pos < view) return offset + (pos - view);
    if (pos + len > view + viewLen) return offset + (pos + len - (view + viewLen));
    return offset;
}

}  // namespace wb::detail
