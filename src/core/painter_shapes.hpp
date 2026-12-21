#pragma once

#include <cstddef>
#include <span>

#include "widgetbox/geometry.hpp"

// Tessellation behind Painter's filled shapes and arcs (painter_shapes.cpp). Each tessellate
// function rebuilds PainterScratch::mesh in physical pixels, before the painter's residual
// transform, and returns false (an empty mesh) when there is nothing to draw. Inputs are layout
// units times `scale`. A mesh holds a solid interior (coverage 1) half a pixel inside the outline
// and a fringe that falls to 0 half a pixel outside it; its solid triangles never overlap.
namespace wb::detail {

struct PainterScratch;

// The segments an arc of `sweep` radians at `radiusPx` pixels is cut into: a chord error of at
// most 0.1 px, up to kMaxTurnSegments per full turn (reached at a radius of about 21000 px).
inline constexpr int kMaxTurnSegments = 1024;
int arcSegments(float radiusPx, float sweep);

bool tessellatePolygon(PainterScratch& s, std::span<const Vec2> points, float scale, std::size_t maxConcave);
bool tessellateArea(PainterScratch& s, std::span<const Vec2> points, float baseline, float scale);

}  // namespace wb::detail
