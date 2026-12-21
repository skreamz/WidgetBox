#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <span>

#include "widgetbox/geometry.hpp"
#include "widgetbox/painter.hpp"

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
// The part of the ring between the radii `inner` and `outer` that `sweepDeg` covers from
// `startDeg` (degrees, clockwise from the top): a pie slice when inner is 0 (or less), a closed
// ring or a disc for 360 degrees or more either way.
bool tessellateSector(PainterScratch& s, Vec2 centre, float inner, float outer, float startDeg, float sweepDeg, float scale);
// The stroke of an arc, `width` wide around `radius`.
bool tessellateArc(PainterScratch& s, Vec2 centre, float radius, float startDeg, float sweepDeg, float width, LineCap cap,
                   float scale);

// The triangles of a stroke's cap (Round or Square), sharing the end's row of vertices: row[0..3]
// lie at `at` + across * (-(hw + 0.5), -(hw - 0.5), hw - 0.5, hw + 0.5) with coverage 0, 1, 1, 0,
// for a stroke 2 hw pixels wide (at least 1). `away` is the unit direction out of the stroke.
// add(position, coverage) makes a vertex and gives its index; tri(a, b, c) a triangle.
template <class Add, class Tri>
void emitCap(LineCap cap, const std::uint32_t (&row)[4], Vec2 at, Vec2 across, Vec2 away, float hw, Add&& add, Tri&& tri) {
    const float in = hw - 0.5f, out = hw + 0.5f;
    if (cap == LineCap::Square) {
        const Vec2 far = at + away * in, edge = at + away * out;
        const std::uint32_t f[4] = {add(far - across * out, 0.f), add(far - across * in, 1.f), add(far + across * in, 1.f),
                                    add(far + across * out, 0.f)};
        const std::uint32_t e[4] = {add(edge - across * out, 0.f), add(edge - across * in, 0.f), add(edge + across * in, 0.f),
                                    add(edge + across * out, 0.f)};
        for (int k = 0; k < 3; ++k) {
            tri(row[k], row[k + 1], f[k + 1]);
            tri(row[k], f[k + 1], f[k]);
        }
        tri(f[1], f[0], e[0]);  // the corners fall off from the solid one
        tri(f[1], e[0], e[1]);
        tri(f[1], e[1], e[2]);
        tri(f[1], e[2], f[2]);
        tri(f[2], e[2], e[3]);
        tri(f[2], e[3], f[3]);
        return;
    }
    const float half = std::numbers::pi_v<float>;
    const int seg = arcSegments(out, half);
    std::uint32_t solid = row[1], clear = row[0];
    for (int k = 1; k <= seg; ++k) {
        std::uint32_t nextSolid = row[2], nextClear = row[3];
        if (k < seg) {
            const float a = half * static_cast<float>(k) / static_cast<float>(seg);
            const Vec2 dir = away * std::sin(a) - across * std::cos(a);
            nextSolid = add(at + dir * in, 1.f);
            nextClear = add(at + dir * out, 0.f);
            tri(row[2], solid, nextSolid);
        }
        tri(solid, nextSolid, nextClear);
        tri(solid, nextClear, clear);
        solid = nextSolid;
        clear = nextClear;
    }
}

}  // namespace wb::detail
