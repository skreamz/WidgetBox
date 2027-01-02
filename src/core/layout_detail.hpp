#pragma once
// Internal layout helpers shared with the overlay (not installed).
#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <span>

#include "widgetbox/widget.hpp"

namespace wb::detail {

// Sanitising helpers shared by the layout containers (layout.cpp, flow_grid.cpp, wrap_row.cpp).
// NaN, infinite and negative values all become 0.
inline float clean(float v) { return std::isfinite(v) && v > 0.f ? v : 0.f; }
// A maximum: NaN means none (+inf); negatives become 0.
inline float cleanMax(float v) { return std::isnan(v) ? std::numeric_limits<float>::infinity() : std::max(v, 0.f); }
inline float clampTo(float v, float lo, float hi) { return std::min(std::max(v, lo), hi); }
inline Insets cleanInsets(Insets i) { return {clean(i.left), clean(i.top), clean(i.right), clean(i.bottom)}; }
inline Rect cleanRect(Rect r) {
    return {std::isfinite(r.x) ? r.x : 0.f, std::isfinite(r.y) ? r.y : 0.f, clean(r.w), clean(r.h)};
}
// Available size minus padding, clamped at 0; unbounded (NaN or infinite) is +inf.
inline float availInner(float v, float pad) {
    return std::isfinite(v) ? std::max(0.f, v - pad) : std::numeric_limits<float>::infinity();
}

// The float error allowed in a sum of sizes, margins and gaps: a residue below it is no free space,
// and a position that close under a whole unit counts as on it.
inline constexpr float kLayoutSlack = 0.01f;

// Read-only access: the non-const Widget::layout() would invalidate layout mid-arrange.
inline const LayoutParams& paramsOf(const Widget& w) { return w.layout(); }

// A widget's size limits, sanitised: min clean, max at least min (NaN max: none).
struct Limits { Size min, max; };
inline Limits limitsOf(const LayoutParams& lp) {
    Limits l{{clean(lp.minSize.w), clean(lp.minSize.h)}, {cleanMax(lp.maxSize.w), cleanMax(lp.maxSize.h)}};
    l.max.w = std::max(l.max.w, l.min.w);
    l.max.h = std::max(l.max.h, l.min.h);
    return l;
}

// Position and size of a child inside `avail` (margins already removed) on one axis: Fill takes
// the room, otherwise its preferred size capped at the room; then clamped to [lo, hi] and placed
// by `a` (Start and Fill at the start).
struct Placed { float offset, size; };
inline Placed alignIn(float avail, float pref, float lo, float hi, Align a) {
    const float size = a == Align::Fill ? clampTo(avail, lo, hi) : clampTo(std::min(pref, avail), lo, hi);
    float off = 0;
    if (a == Align::Center) off = (avail - size) * 0.5f;
    else if (a == Align::End) off = avail - size;
    return {off, size};
}

// Places c inside r as Canvas::arrange places each visible child (anchors, offsets, limits). With
// `mirror` the place is reflected in r.
void arrangeCanvasChild(Widget& c, Rect r, bool mirror);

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

// A minContent child's floor on one axis (vertical: the height): what it measures with zero
// room on that axis and `avail` across, within its limits `l`. With an aspect ratio, the natural
// size the ratio gives the measure (unshrunk). 0 without minContent. Shared by Row, Column,
// WrapRow, Grid and FlowGrid.
float minContentOf(Widget& c, bool vertical, Size avail, const Limits& l);

// A child of a Row, Column (vertical) or WrapRow line while it is laid out: its sizes, limits and
// margins along the main axis and across (cross...).
struct BoxItem {
    Widget* w;
    float pref, lo, hi, size, cross, crossLo, crossHi, stretch, lead, trail, crossLead, crossTrail;
    // An aspect child's main size at which its ratio box fills the cross room: stretch space
    // beyond it goes to the other stretch children first (infinite without a ratio).
    float fill = std::numeric_limits<float>::infinity();
};

// The steps the box layouts are made of. boxItem: c at its preferred size within `avail` (each axis
// finite and not negative, or +inf), its cross margins taken off.
BoxItem boxItem(Widget& c, bool vertical, Size avail);
// Gives `free` to the items with a stretch, or when it is negative shrinks each toward its `lo`.
void distributeBox(std::span<BoxItem> items, float free);
// Height for width, not for a Column: the height of each item at its final size, within `innerCross`.
void measureRowHeights(std::span<BoxItem> items, float innerCross);
// Arranges the sized items in `room`, as arrangeBoxChildren does.
void arrangeBoxItems(Widget& self, std::span<BoxItem> items, bool vertical, Rect room, float gap, MainAlign align);

// A Column's (vertical) or Row's measure of self's visible children within `inner` (padding
// already removed; NaN or infinite: unbounded), with `spacing` between them: the content size,
// without padding. Children are measured through measureCached.
Size measureBoxChildren(Widget& self, bool vertical, Size inner, float spacing);

// A Column's or Row's arrange of self's visible children inside `inner`, through arrangeCached.
// `align` places them where they leave space over along the main axis. When self is laid out right to
// left the children are reflected in `inner`: the caller passes it with the padding's left at the
// right, and reflects no child itself.
void arrangeBoxChildren(Widget& self, bool vertical, Rect inner, float spacing,
                        MainAlign align = MainAlign::Start);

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

// Whether the reveal being asked for now comes from the app's own Widget::scrollIntoView, which
// a ScrollArea with smooth scrolling animates (widget.cpp). False outside scrollIntoView and
// inside scrollIntoViewInstant.
bool revealAnimates();
// Widget::scrollIntoView for the toolkit's own reveals (focus moved by keys, a radio or menu
// item made current): always instant, whatever the ScrollAreas' smooth scrolling says.
void scrollIntoViewInstant(Widget& w, RevealAlign align = RevealAlign::Nearest);

}  // namespace wb::detail
