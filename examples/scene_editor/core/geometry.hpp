#pragma once

#include <optional>

#include <widgetbox/geometry.hpp>

#include "core/scene.hpp"

namespace scene_editor {

/// The part of a node's rectangle under a point: one of the eight resize handles, the body, or
/// nothing.
enum class Handle { None, Move, N, NE, E, SE, S, SW, W, NW };

/// The handle of `r` under `p`. The handles are squares of side `handleSize` centred on the
/// corners and the edge midpoints; corners win where squares overlap, then edges. A point inside
/// `r` that is on no handle is Move; anywhere else is None.
Handle handleAt(wb::Rect r, wb::Vec2 p, float handleSize);

/// A node's offset and size, as Node holds them.
struct Geometry {
    wb::Vec2 offset, size;
};

/// The smallest width and height a drag leaves a node with, in layout units.
inline constexpr float kMinNodeSize = 8;

/// The geometry a node gets when its rectangle, placed in `parent` from `start`, is dragged by
/// `delta` (design units) with `handle`. Move moves the rectangle; a resize handle moves the edges
/// it names. With a positive `grid`, the moved edges snap to multiples of it (for Move, the left
/// edge when delta.x is not 0 and the top edge when delta.y is not 0). A resize keeps the opposite
/// edge where it was and never leaves the rectangle smaller than kMinNodeSize, however far the
/// handle goes past that edge. The result is written back in the node's own anchor: a Center node
/// resized from its E handle keeps its W edge.
///
/// A Stretch node keeps one inset per axis for both sides, so its rectangle always stays centred
/// in the parent: a resize handle grows or shrinks it on both sides at once by the distance the
/// handle's edge moved, and Move leaves it where it is.
Geometry dragGeometry(const Node& node, wb::Rect parent, Geometry start, Handle handle, wb::Vec2 delta,
                      float grid);

/// The topmost visible node under `designPoint`, never the root: later siblings are over earlier
/// ones and children over their parent. A hidden node hides its subtree.
std::optional<NodeId> nodeAt(const Scene& scene, wb::Vec2 designPoint);

}  // namespace scene_editor
