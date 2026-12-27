#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "widgetbox/color.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/texture_id.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

/// @addtogroup game
/// @{

/// A marker on a Minimap (and a Compass). Ids start at 1 and are never reused within one widget.
enum class MarkerId : std::uint32_t {};

enum class MinimapShape : std::uint8_t { Circle, Rect };

/// One marker: a point of the world plane drawn as an icon or a dot.
struct MinimapMarker {
    Vec2 world{};
    TextureId icon = TextureId::Invalid;  ///< Invalid: a dot in part "marker"'s background, tinted
    Rect uv{0, 0, 1, 1};
    Size size{8, 8};
    Color tint{255, 255, 255, 255};
    /// Outside the shape: kept on the shape's boundary (true), or not drawn (false).
    bool clampToEdge = true;
    /// Degrees: the icon rotates to it (with the map); NaN: upright.
    float heading = std::numeric_limits<float>::quiet_NaN();
};

/// A round or rectangular view of a host map texture around a point of the world plane, with
/// markers and a player arrow at the centre.
///
/// The world plane: x is right on the map image and y is down on it (south). Heading 0 is north
/// (-y), and headings turn clockwise. With rotateWithHeading (the default) the map turns so the
/// heading points up and the player arrow points up; without it north stays up and the arrow
/// turns to the heading.
///
/// Scale: `range` world units span the distance from the content box's centre to its nearest
/// edge (half the smaller side). Invalid values are ignored and the last good value stays: a
/// range that is not finite or not positive, a heading or a centre that is not finite.
///
/// Paint, after the widget's own background and border. In Rect shape those are the ordinary
/// box with the style radius. In Circle shape the minimap paints them (and a shadow) as a
/// disc centred in its bounds, as wide as their smaller side: the style radius is ignored.
/// Neither shape touches the widget's tag.
///   1. The shape: a circle inscribed in the content box, as a polygon of
///      clamp(ceil(2 pi r_px / 6), 24, 128) segments (r_px the radius in raster pixels), or the
///      content box itself (Rect).
///   2. With a map, its world rect (cut to a box around the view, so a huge map stays in float
///      range) mapped to this frame (a convex quad) clipped against the
///      shape, drawn with Painter::imagePolygon; each vertex's uv is the inverse mapping of its
///      point, so the texture stays exact under any rotation.
///   3. The markers in insertion order, centred on their mapped points. A marker whose centre is
///      outside the shape is skipped unless clampToEdge; one whose centre is inside may poke past
///      the edge. A clampToEdge marker's centre is kept, along the ray
///      from the centre, within the shape's boundary inset by half its size (Circle: radially,
///      by half its larger side; Rect: the content box inset by half its width and height), so
///      it never pokes out and slides continuously onto the edge. A marker whose world point is
///      not finite, or whose size is not positive, is skipped. An icon is drawn with Painter::image (tinted), rotated about its centre when
///      its heading is set; without an icon a round dot in part "marker"'s skin or background
///      (built-in $warning), multiplied by the tint.
///   4. The player at the centre: part "player"'s skin, or by default a triangle 12 x 14 units
///      pointing along the heading in its background (built-in $primary).
/// A content box of no area draws only the background.
///
/// A widget view as the map: render a Window (a WorldScreen, say) into a host texture, register
/// it as an external texture and pass its id to setMap. The minimap itself only draws textures.
///
/// View changes and marker moves only repaint: they never relayout, and paint allocates nothing
/// once its scratch has grown. Adding markers may allocate.
class Minimap : public Widget {
public:
    static constexpr float kDefaultRange = 100;

    Minimap() = default;

    /// uv 0..1 spans `worldBounds`. TextureId::Invalid, or bounds of no area or not finite,
    /// means no map.
    Minimap& setMap(TextureId tex, Rect worldBounds);
    /// The center and the heading in degrees; each is ignored when not finite.
    Minimap& setView(Vec2 center, float headingDegrees);
    /// World units from the centre to the nearest content edge (default 100); ignored when not
    /// finite or not positive.
    Minimap& setRange(float worldRadius);
    /// Whether the map turns so the heading points up (default true); otherwise north stays up
    /// and the player arrow turns.
    Minimap& setRotateWithHeading(bool on);
    /// Default Circle: a round background and border (see Paint above). Rect: the style's box.
    Minimap& setShape(MinimapShape s);

    TextureId map() const { return mapTex_; }
    /// The world point at the map's center (setView).
    Vec2 center() const { return center_; }
    float heading() const { return heading_; }
    float range() const { return range_; }
    bool rotateWithHeading() const { return rotate_; }
    MinimapShape shape() const { return shape_; }

    /// Markers. setMarker, moveMarker and removeMarker return false for an unknown id.
    ///@{
    MarkerId addMarker(const MinimapMarker& m);
    bool setMarker(MarkerId id, const MinimapMarker& m);
    bool moveMarker(MarkerId id, Vec2 world);
    bool removeMarker(MarkerId id);
    void clearMarkers();
    std::size_t markerCount() const { return markers_.size(); }
    ///@}
    /// The marker, or null for an unknown id.
    const MinimapMarker* marker(MarkerId id) const;

    /// A world point in this widget's frame (the frame of bounds()), for tests and host hit
    /// tests. The content box's centre when it has no area.
    Vec2 worldToLocal(Vec2 world) const;

    /// {160, 160} plus the padding.
    Size measure(Size available) override;
    std::string_view typeName() const override { return "Minimap"; }
    Role role() const override { return Role::Image; }

protected:
    /// AccessRole Image, named by label(), else "Map"; value "heading N degrees" (N the heading
    /// rounded and wrapped into [0, 360)).
    void describeAccessibility(AccessInfo& out) const override;
    void paint(Painter& p) override;
    void paintContent(Painter& p) override;
    /// {"player", "marker"}.
    std::span<const std::string_view> styleParts() const override;

private:
    struct Entry {
        MarkerId id;
        MinimapMarker m;
    };
    /// The view's mapping: local = c + k * R(world - center), R turning by -heading when rotating.
    struct Frame {
        Vec2 c{};
        float radius = 0;  ///< layout units: half the content box's smaller side (0: no area)
        double k = 0;      ///< layout units per world unit
        double cosA = 1, sinA = 0;
        Rect content{};
    };
    /// In double, so a huge world point still has a finite direction.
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
    Vec2 center_{};
    float heading_ = 0;
    float range_ = kDefaultRange;
    bool rotate_ = true;
    MinimapShape shape_ = MinimapShape::Circle;
    std::uint32_t nextId_ = 1;
    std::vector<Entry> markers_;  ///< in insertion order, so ids ascend
    /// Paint scratch (capacity kept).
    std::vector<Vec2> shapePts_, clipped_, uvs_;
};

/// One marker on a Compass: a bearing drawn as an icon or a dot.
struct CompassMarker {
    float bearing = 0;  ///< degrees clockwise from north
    TextureId icon = TextureId::Invalid;  ///< Invalid: a 6-unit dot in part "marker"'s background, tinted
    Rect uv{0, 0, 1, 1};
    Size size{10, 10};
    Color tint{255, 255, 255, 255};
    /// Outside the field of view: kept at the nearest end (true), or not drawn (false).
    bool clampToEdge = true;
};

/// A horizontal heading strip: the bearings within the field of view around the heading scroll
/// past a centre mark, with ticks, the eight compass labels and markers.
///
/// Bearings are degrees clockwise from north (-y on the world plane, as Minimap). A bearing b is
/// drawn at x = centreX + wrap180(b - heading) / fieldOfView * width (the content box's centre and
/// width), where wrap180 maps to (-180, 180]: so with a 360 field of view the bearing exactly
/// opposite the heading is drawn once, at the right edge. Invalid values are ignored and the last
/// good value stays.
///
/// Paint (after the widget's own background and border), clipped to the content box:
///   1. Ticks, in part "tick"'s foreground (built-in $text-muted): one at every multiple of the
///      tick step in [0, 360) within the field of view (its ends included), 1 unit wide, rising
///      from the content box's bottom edge 40% of its height; 70% at multiples of 45, but a
///      major tick under a drawn label is capped at the height minus the label's run height, so
///      it never runs into the glyphs.
///   2. The labels (setLabels: N, NE, E, ... NW) at the multiples of 45 within the field of
///      view, whatever the tick step, in part "label"'s font and foreground (built-in $text,
///      size 11): centred on the bearing, the run's bottom on its (capped) major tick's top,
///      kept inside the content box at the top. Each is shaped once and then cached
///      (Context::textCache). An empty label is not drawn. A label part whose font family is
///      empty uses the widget's (its style's, else the theme's).
///   3. The markers in insertion order, centred on their bearing and on the content box
///      vertically. With clampToEdge the centre is kept within the content box inset by half the
///      marker's width, so a marker outside the field of view sits at its nearest end; without
///      it a marker outside the field of view is skipped. An icon is drawn with Painter::image
///      (tinted); without an icon a 6-unit round dot in part "marker"'s skin or background (built-in
///      $warning), multiplied by the tint. A marker whose bearing is not finite, or an icon whose
///      size is not positive, is skipped.
///   4. Part "center": a 2-unit line the content box's height at its centre, in its foreground
///      (built-in $primary).
/// A content box of no area draws only the background.
///
/// Heading, field of view, tick step, label and marker changes only repaint: they never relayout,
/// and paint allocates nothing once each label has been shaped. Adding markers may allocate.
class Compass : public Widget {
public:
    static constexpr float kDefaultFieldOfView = 180, kDefaultTickStep = 15;

    Compass();

    /// Degrees, wrapped into [0, 360); ignored when not finite.
    Compass& setHeading(float degrees);
    float heading() const { return heading_; }
    /// Degrees of bearing across the content box's width, clamped to [10, 360] (default 180);
    /// NaN is ignored.
    Compass& setFieldOfView(float degrees);
    float fieldOfView() const { return fov_; }
    /// Degrees between ticks, clamped to [1, 90] (default 15); NaN is ignored.
    Compass& setTickStep(float degrees);
    float tickStep() const { return step_; }
    /// The labels at 0, 45, ... 315 degrees (default N, NE, E, SE, S, SW, W, NW, in the language of
    /// Context::strings until setLabels is called).
    Compass& setLabels(std::array<std::string, 8> labels);
    const std::array<std::string, 8>& labels() const;

    /// Markers, with the Minimap's id rules: ids start at 1 and are never reused; setMarker,
    /// setMarkerBearing and removeMarker return false for an unknown id.
    ///@{
    MarkerId addMarker(const CompassMarker& m);
    bool setMarker(MarkerId id, const CompassMarker& m);
    bool setMarkerBearing(MarkerId id, float degrees);
    bool removeMarker(MarkerId id);
    void clearMarkers();
    std::size_t markerCount() const { return markers_.size(); }
    ///@}
    /// The marker, or null for an unknown id.
    const CompassMarker* marker(MarkerId id) const;

    /// The bearing from `from` to `to` on the world plane: degrees clockwise from north (-y), in
    /// [0, 360). 0 when the points are equal or the bearing is not finite.
    static float bearing(Vec2 from, Vec2 to);

    /// {240, 28} plus the padding.
    Size measure(Size available) override;
    std::string_view typeName() const override { return "Compass"; }
    Role role() const override { return Role::Generic; }

protected:
    void stringsChanged() override;
    /// AccessRole Text, named by label(), else "Compass"; value "heading N degrees", as Minimap.
    void describeAccessibility(AccessInfo& out) const override;
    void paintContent(Painter& p) override;
    /// {"tick", "label", "marker", "center"}.
    std::span<const std::string_view> styleParts() const override;

private:
    struct Entry {
        MarkerId id;
        CompassMarker m;
    };
    Entry* find(MarkerId id);
    const Entry* find(MarkerId id) const;

    float heading_ = 0;
    float fov_ = kDefaultFieldOfView;
    float step_ = kDefaultTickStep;
    /// The app's, or the library's letters, made again when read after a change of Context::strings.
    mutable std::array<std::string, 8> labels_;
    mutable std::shared_ptr<const Strings> labelsFrom_;  ///< the strings the letters were made from
    bool labelsSet_ = false;                             ///< labels_ are the app's
    std::uint32_t nextId_ = 1;
    std::vector<Entry> markers_;  ///< in insertion order, so ids ascend
};

/// @}

}  // namespace wb
