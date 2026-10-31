#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include "widgetbox/event.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/transform.hpp"

namespace wb {
class Widget;
}  // namespace wb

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

// Input follows what is drawn (widget_visual.cpp).
// m's inverse, counted by transformInversions(); nullopt when m is singular.
std::optional<Affine2> invertCounted(const Affine2& m);
// How many inversions invertCounted has run, process-wide (tests read differences).
std::uint64_t transformInversions();
// Whether w or an ancestor has a render transform other than the identity. O(depth).
bool chainTransformed(const Widget& w);
// w.handleEvent(e) with e in w's own frame: a pointer or scroll event is copied with its window
// position mapped by w.mapFromWindow when w's chain is transformed (and not delivered, false,
// through a singular chain); every other event, and every event for an untransformed chain, is
// passed as it is.
bool handleInFrame(Widget& w, const Event& e);

}  // namespace wb::detail
