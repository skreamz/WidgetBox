#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string_view>
#include <vector>

#include "widgetbox/color.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/texture_id.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

// A marker on a Minimap (and a Compass). Ids start at 1 and are never reused within one widget.
enum class MarkerId : std::uint32_t {};

enum class MinimapShape : std::uint8_t { Circle, Rect };

// One marker: a point of the world plane drawn as an icon or a dot.
struct MinimapMarker {
    Vec2 world{};
    TextureId icon = TextureId::Invalid;  // Invalid: a dot in part "marker"'s background, tinted
    Rect uv{0, 0, 1, 1};
    Size size{8, 8};
    Color tint{255, 255, 255, 255};
    // Outside the shape: kept on the shape's boundary (true), or not drawn (false).
    bool clampToEdge = true;
    // Degrees: the icon rotates to it (with the map); NaN: upright.
    float heading = std::numeric_limits<float>::quiet_NaN();
};

// A round or rectangular view of a host map texture around a point of the world plane, with
// markers and a player arrow at the centre.
//
// The world plane: x is right on the map image and y is down on it (south). Heading 0 is north
// (-y), and headings turn clockwise. With rotateWithHeading (the default) the map turns so the
// heading points up and the player arrow points up; without it north stays up and the arrow
// turns to the heading.
//
// Scale: `range` world units span the distance from the content box's centre to its nearest
// edge (half the smaller side). Invalid values are ignored and the last good value stays: a
// range that is not finite or not positive, a heading or a centre that is not finite.
//
// Paint (after the widget's own background and border, as every widget; the built-in radius of
// 999 makes that background round, and Minimap.rect's ordinary radius squares it):
//   1. The shape: a circle inscribed in the content box, as a polygon of
//      clamp(ceil(2 pi r_px / 6), 24, 128) segments (r_px the radius in raster pixels), or the
//      content box itself (Rect).
//   2. With a map, its world rect (cut to a box around the view, so a huge map stays in float
//      range) mapped to this frame (a convex quad) clipped against the
//      shape, drawn with Painter::imagePolygon; each vertex's uv is the inverse mapping of its
//      point, so the texture stays exact under any rotation.
//   3. The markers in insertion order, centred on their mapped points. A marker outside the
//      shape is skipped unless clampToEdge. A clampToEdge marker's centre is kept, along the ray
//      from the centre, within the shape's boundary inset by half its size (Circle: radially,
//      by half its larger side; Rect: the content box inset by half its width and height), so
//      it never pokes out and slides continuously onto the edge. A marker whose world point is
//      not finite, or whose size is not positive, is skipped. An icon is drawn with Painter::image (tinted), rotated about its centre when
//      its heading is set; without an icon a round dot in part "marker"'s skin or background
//      (built-in $warning), multiplied by the tint.
//   4. The player at the centre: part "player"'s skin, or by default a triangle 12 x 14 units
//      pointing along the heading in its background (built-in $primary).
// A content box of no area draws only the background.
//
// A widget view as the map: render a Window (a WorldScreen, say) into a host texture, register
// it as an external texture and pass its id to setMap. The minimap itself only draws textures.
//
// View changes and marker moves only repaint: they never relayout, and paint allocates nothing
// once its scratch has grown. Adding markers may allocate.
class Minimap : public Widget {
public:
    static constexpr float kDefaultRange = 100;

    Minimap() = default;

    // uv 0..1 spans `worldBounds`. TextureId::Invalid, or bounds of no area or not finite,
    // means no map.
    Minimap& setMap(TextureId tex, Rect worldBounds);
    // The centre and the heading in degrees; each is ignored when not finite.
    Minimap& setView(Vec2 centre, float headingDegrees);
    // World units from the centre to the nearest content edge (default 100); ignored when not
    // finite or not positive.
    Minimap& setRange(float worldRadius);
    Minimap& setRotateWithHeading(bool on);
    // Default Circle. Rect also gives the widget the tag "rect" when it has no tag (and Circle
    // removes that tag again), so the theme can square its background: the built-in rule
    // Minimap.rect has the ordinary corner radius ($radius-md) instead of 999. A widget with a
    // tag of its own keeps it, and its theme picks the look.
    Minimap& setShape(MinimapShape s);

    TextureId map() const { return mapTex_; }
    Vec2 centre() const { return centre_; }
    float heading() const { return heading_; }
    float range() const { return range_; }
    bool rotateWithHeading() const { return rotate_; }
    MinimapShape shape() const { return shape_; }

    // Markers. setMarker, moveMarker and removeMarker return false for an unknown id.
    MarkerId addMarker(const MinimapMarker& m);
    bool setMarker(MarkerId id, const MinimapMarker& m);
    bool moveMarker(MarkerId id, Vec2 world);
    bool removeMarker(MarkerId id);
    void clearMarkers();
    std::size_t markerCount() const { return markers_.size(); }
    // The marker, or null for an unknown id.
    const MinimapMarker* marker(MarkerId id) const;

    // A world point in this widget's frame (the frame of bounds()), for tests and host hit
    // tests. The content box's centre when it has no area.
    Vec2 worldToLocal(Vec2 world) const;

    // {160, 160} plus the padding.
    Size measure(Size available) override;
    std::string_view typeName() const override { return "Minimap"; }
    Role role() const override { return Role::Image; }

protected:
    void paintContent(Painter& p) override;
    // {"player", "marker"}.
    std::span<const std::string_view> styleParts() const override;

private:
    struct Entry {
        MarkerId id;
        MinimapMarker m;
    };
    // The view's mapping: local = c + k * R(world - centre), R turning by -heading when rotating.
    struct Frame {
        Vec2 c{};
        float radius = 0;  // layout units: half the content box's smaller side (0: no area)
        double k = 0;      // layout units per world unit
        double cosA = 1, sinA = 0;
        Rect content{};
    };
    // In double, so a huge world point still has a finite direction.
    struct DVec {
        double x = 0, y = 0;
    };
    Frame frame() const;
    DVec toLocal(const Frame& f, Vec2 world) const;
    Vec2 toWorld(const Frame& f, Vec2 local) const;
    Entry* find(MarkerId id);
    const Entry* find(MarkerId id) const;

    TextureId mapTex_ = TextureId::Invalid;
    Rect mapBounds_{};
    Vec2 centre_{};
    float heading_ = 0;
    float range_ = kDefaultRange;
    bool rotate_ = true;
    MinimapShape shape_ = MinimapShape::Circle;
    std::uint32_t nextId_ = 1;
    std::vector<Entry> markers_;  // in insertion order, so ids ascend
    // Paint scratch (capacity kept).
    std::vector<Vec2> shapePts_, clipped_, uvs_;
};

}  // namespace wb
