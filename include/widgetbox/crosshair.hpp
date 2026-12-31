#pragma once

#include <span>
#include <string_view>

#include "widgetbox/easing.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

/// @addtogroup game
/// @{

/// A game crosshair: the screen-anchored HUD piece at the centre of the view. Shapes: Cross (four
/// arms around a gap), Dot, CrossDot (arms and a dot) and Circle (a ring just outside the gap).
///
/// The spread (0..1) widens the gap from setGap() to setMaxSpreadGap() (a weapon's bloom); a new
/// target is eased toward over kSpreadSeconds. hitMarker() shows an X of four diagonal strokes for
/// kHitMarkerSeconds. An idle crosshair (spread settled, no marker) does not tick or repaint.
///
/// Paint: part "outline" (its background) first, a 1 physical px outline around every arm, the dot
/// and the ring, so the crosshair reads on any backdrop; then the arms, dot and ring in the
/// widget's foreground; then the X in the part "hit" foreground. Lengths, thickness and gap are in
/// layout units and are snapped to whole physical pixels: the arms are symmetric about the
/// widget's centre, which is a pixel centre when the physical thickness is odd and a pixel edge
/// when it is even. The gap is measured from that centre. The dot's diameter is twice the
/// thickness. Built-in rules: foreground $text, hit $danger, outline black at 50%.
///
/// Spread and marker changes only repaint (never relayout) and allocate nothing. The widget does
/// not take pointer input (hitTestVisible is off). Decoration: it is hidden from screen readers
/// (setAccessibilityHidden(true) in the constructor; an app may show it again).
///
/// While it is not drawn (hidden, or an ancestor is, or scaled to nothing) neither its animation nor
/// a new spread or marker asks for a frame or wakes the app (Widget::ticksWhenHidden is false). The
/// time still passes: shown again, it looks as if it had been awake. Until the next update
/// displayedSpread() and hitMarkerVisible() can be older than that. A subclass inherits this: one whose
/// tick() does more than move what is seen overrides ticksWhenHidden() to return true.
class Crosshair : public Widget {
public:
    enum class Shape { Cross, Dot, CrossDot, Circle };
    static constexpr float kSpreadSeconds = 0.08f, kHitMarkerSeconds = 0.25f;

    Crosshair();

    Crosshair& setShape(Shape s);
    Shape shape() const { return shape_; }
    /// Layout units; defaults 8 and 2. Not finite or not positive is ignored. Relayouts.
    Crosshair& setArm(float length, float thickness);
    /// The gap between the centre and the arms at spread 0, layout units; default 4. Negative or
    /// not finite is ignored.
    Crosshair& setGap(float gap);
    /// The gap at spread 1; default 16. Negative or not finite is ignored. Relayouts. Never
    /// narrower than the spread-0 gap when painting.
    Crosshair& setMaxSpreadGap(float gap);
    /// Clamped to [0, 1]; NaN is ignored. Eases toward it over kSpreadSeconds.
    Crosshair& setSpread(float spread);
    /// As setSpread, jumping there.
    Crosshair& setSpreadImmediate(float spread);
    float spread() const { return target_; }
    float displayedSpread() const { return spread_.value(); }
    /// Shows the hit marker for kHitMarkerSeconds (restarting it). Ignored outside a window.
    void hitMarker();
    bool hitMarkerVisible() const { return hitLeft_ > 0; }

    /// Square: 2 * (maxSpreadGap + arm) + thickness.
    Size measure(Size available) override;
    std::string_view typeName() const override { return "Crosshair"; }
    Role role() const override { return Role::Generic; }

protected:
    void paintContent(Painter& p) override;
    /// {"hit", "outline"}.
    std::span<const std::string_view> styleParts() const override;
    bool tick(float dt) override;
    /// false: see the class comment.
    bool ticksWhenHidden() const override { return false; }

private:
    /// Eases the spread and ages the marker by dt seconds; false once both are done.
    bool easeOn(float dt);
    /// Before a change: hidden while the app rested, both go on to where they would be by now.
    void catchUp();

    Shape shape_ = Shape::Cross;
    float arm_ = 8, thickness_ = 2, gap_ = 4, maxGap_ = 16;
    float target_ = 0;
    Tween spread_{};
    float hitLeft_ = 0;
    float ahead_ = 0;  ///< seconds of the next tick's dt that catchUp has applied already
};

/// @}

}  // namespace wb
