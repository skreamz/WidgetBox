#pragma once

#include <memory>
#include <vector>

#include "widgetbox/geometry.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/transform.hpp"

namespace wb::detail {

// Everything a Painter grows while painting: its clip, transform and opacity stacks and the
// tessellation scratch. A window keeps one (Context::paintWindow) and reuses it frame to frame,
// so a steady-state frame allocates nothing. A Painter clears the stacks when it starts.
struct PainterScratch {
    std::vector<Rect> clips;        // physical pixels; the viewport first
    std::vector<Affine2> transforms;  // composed layout-to-layout matrices; empty is the identity
    std::vector<float> opacities;   // composed; empty is 1
    // Tessellation (each primitive clears what it uses).
    std::vector<Vec2> outline;   // roundedOutline's points
    std::vector<Vec2> arc;       // roundedOutline's points before duplicates are removed
    std::vector<Vec2> normals;   // outwardNormals' result
    std::vector<Vec2> edges;     // outwardNormals' edge normals
    std::vector<Vec2> polyline;  // strokePolyline's points in physical pixels
    std::vector<Vec2> segments;  // strokePolyline's segment normals
};

std::unique_ptr<PainterScratch, PainterScratchDeleter> makePainterScratch();

// A widget's visual state beyond its style (Widget::visual_, allocated on first use): the render
// transform and opacity. Later tasks add the animation bookkeeping here.
struct WidgetVisual {
    RenderTransform transform{};
    float opacity = 1;
};

}  // namespace wb::detail
