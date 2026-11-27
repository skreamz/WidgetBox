#pragma once

#include <span>
#include <vector>

#include "widgetbox/geometry.hpp"

namespace wb::detail {

// Sutherland-Hodgman: `subject` clipped by `clip`, both convex polygons in either winding,
// into `out` (cleared first; its capacity is kept, and no other allocation happens once the
// scratch has grown). An empty result means no overlap (or a bad polygon: fewer than three
// points, a non-finite point, a clip of no area), and so is a result of no area (shapes that
// only touch). `out` must not alias `subject` or `clip`.
void clipConvex(std::span<const Vec2> subject, std::span<const Vec2> clip, std::vector<Vec2>& out);

}  // namespace wb::detail
