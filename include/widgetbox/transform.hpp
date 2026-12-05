#pragma once

#include <optional>

#include "widgetbox/geometry.hpp"

namespace wb {

/// @addtogroup animation
/// @{

/// A 2D affine map in layout units: x' = a x + c y + tx, y' = b x + d y + ty. `l * r` applies `r`
/// first. The predicates and operator== compare exactly.
struct Affine2 {
    float a = 1, b = 0, c = 0, d = 1, tx = 0, ty = 0;

    static Affine2 translation(Vec2 t);
    static Affine2 scaling(Vec2 s);
    /// Clockwise on screen (y down): a = cos, b = sin, c = -sin, d = cos. Whole quarter turns are
    /// exact (rotation(90) maps (1, 0) to exactly (0, 1)).
    static Affine2 rotation(float degrees);

    Vec2 map(Vec2 p) const;
    /// The axis-aligned box of the four mapped corners.
    Rect mapBounds(Rect r) const;
    /// Empty when |det| < 1e-12 or any entry is not finite.
    std::optional<Affine2> inverted() const;
    bool isIdentity() const;
    /// A pure translation: the linear part is exactly the identity.
    bool isTranslation() const;
    /// The largest factor the linear part stretches any direction by (its largest singular
    /// value, computed in double). Not finite when that overflows float.
    float maxScale() const;

    friend Affine2 operator*(const Affine2& l, const Affine2& r);
    friend bool operator==(const Affine2&, const Affine2&) = default;
};

/// A widget's render transform. `translate` is in layout units, `rotate` in degrees clockwise,
/// and `origin` is the fraction of the bounds that scale and rotation pivot on.
struct RenderTransform {
    Vec2 translate{};
    Vec2 scale{1, 1};
    float rotate = 0;
    Vec2 origin{0.5f, 0.5f};

    /// True when translate, scale and rotate are the identity (origin is ignored).
    bool isIdentity() const;
    /// T(o + translate) * R(rotate) * S(scale) * T(-o), o = {b.x + origin.x * b.w,
    /// b.y + origin.y * b.h}.
    Affine2 matrix(Rect bounds) const;

    friend bool operator==(const RenderTransform&, const RenderTransform&) = default;
};

/// @}

}  // namespace wb
