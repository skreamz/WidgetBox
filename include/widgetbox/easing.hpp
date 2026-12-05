#pragma once

#include <cstdint>

namespace wb {

/// @addtogroup animation
/// @{

/// The easing curves. Penner's forms (back overshoot 1.70158, elastic period 0.3); Smoothstep is
/// t * t * (3 - 2 t), the curve style transitions have always used; CubicBezier uses the
/// control points of an Easing made by Easing::cubicBezier.
enum class Ease : std::uint8_t {
    Linear, Smoothstep, InQuad, OutQuad, InOutQuad, InCubic, OutCubic, InOutCubic, InBack, OutBack,
    InOutBack, OutElastic, OutBounce, CubicBezier
};

/// A curve from [0, 1] to values that start at 0 and end at 1 (Back, Elastic and Bounce leave
/// [0, 1] in between). Plain data: an Easing converts implicitly from an Ease.
struct Easing {
    Ease ease = Ease::Linear;
    /// CubicBezier's control points (CSS cubic-bezier(x1, y1, x2, y2)); unused by the other curves.
    float x1 = 0, y1 = 0, x2 = 1, y2 = 1;

    Easing() = default;
    Easing(Ease e) : ease(e) {}  // NOLINT(google-explicit-constructor): Ease::OutCubic is an Easing
    /// A CSS cubic-bezier: x1 and x2 are clamped to [0, 1] (NaN 0), as CSS requires; y1 and y2
    /// may overshoot (a non-finite one counts as 0).
    static Easing cubicBezier(float p1x, float p1y, float p2x, float p2y);

    /// t is clamped to [0, 1] (NaN counts as 0); 0 maps to exactly 0 and 1 to exactly 1.
    /// CubicBezier solves x(s) = t with 8 Newton steps, falling back to 20 bisection steps when
    /// the slope is below 1e-6 or Newton has not converged (|x(s) - t| > 1e-6).
    float operator()(float t) const;

    friend bool operator==(const Easing&, const Easing&) = default;
};

/// One eased value over time, for a widget that animates its own state from tick() (level 1 of
/// the animation engine; the Animator is level 2). Plain data: aggregate-initialise it, then
/// advance it with each tick's dt.
///
/// A delay or duration that is NaN, infinite or negative counts as 0; a duration of 0 has the
/// tween at `to` as soon as its delay has passed.
struct Tween {
    float from = 0, to = 0, duration = 0, delay = 0, elapsed = 0;
    Easing easing{Ease::OutCubic};

    /// `from` until the delay has passed, then eased towards `to`; exactly `to` once done.
    float value() const;
    /// Adds dt (cleaned as Context::update cleans it: a NaN, infinite or negative dt adds
    /// nothing) and returns whether the tween still runs (its delay included). A finished tween
    /// stays finished.
    bool advance(float dt);
    bool done() const;
    /// Starts again from the current value(): from = value(), elapsed = 0.
    void retarget(float newTo, float newDuration, float newDelay = 0);
    /// Jumps to v and finishes (from = to = v).
    void snap(float v);
};

/// @}

}  // namespace wb
