#include "widgetbox/transform.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace wb {

Affine2 Affine2::translation(Vec2 t) { return {1, 0, 0, 1, t.x, t.y}; }

Affine2 Affine2::scaling(Vec2 s) { return {s.x, 0, 0, s.y, 0, 0}; }

Affine2 Affine2::rotation(float degrees) {
    if (!std::isfinite(degrees)) return {NAN, NAN, NAN, NAN, 0, 0};
    double deg = std::fmod(static_cast<double>(degrees), 360.0);
    if (deg < 0) deg += 360.0;
    float cs = 0, sn = 0;
    if (deg == 0.0) cs = 1;
    else if (deg == 90.0) sn = 1;
    else if (deg == 180.0) cs = -1;
    else if (deg == 270.0) sn = -1;
    else {
        const double rad = deg * std::numbers::pi / 180.0;
        cs = static_cast<float>(std::cos(rad));
        sn = static_cast<float>(std::sin(rad));
    }
    return {cs, sn, -sn, cs, 0, 0};
}

Vec2 Affine2::map(Vec2 p) const { return {a * p.x + c * p.y + tx, b * p.x + d * p.y + ty}; }

Rect Affine2::mapBounds(Rect r) const {
    const Vec2 p[4] = {map({r.x, r.y}), map({r.x + r.w, r.y}), map({r.x, r.y + r.h}),
                       map({r.x + r.w, r.y + r.h})};
    float x0 = p[0].x, y0 = p[0].y, x1 = p[0].x, y1 = p[0].y;
    for (const Vec2& q : p) {
        x0 = std::min(x0, q.x);
        y0 = std::min(y0, q.y);
        x1 = std::max(x1, q.x);
        y1 = std::max(y1, q.y);
    }
    return {x0, y0, x1 - x0, y1 - y0};
}

std::optional<Affine2> Affine2::inverted() const {
    for (float v : {a, b, c, d, tx, ty})
        if (!std::isfinite(v)) return std::nullopt;
    const double det = static_cast<double>(a) * d - static_cast<double>(b) * c;
    if (!(std::abs(det) >= 1e-12)) return std::nullopt;
    const double ia = d / det, ib = -b / det, ic = -c / det, id = a / det;
    const double itx = -(ia * tx + ic * ty), ity = -(ib * tx + id * ty);
    Affine2 out{static_cast<float>(ia), static_cast<float>(ib), static_cast<float>(ic),
                static_cast<float>(id), static_cast<float>(itx), static_cast<float>(ity)};
    for (float v : {out.a, out.b, out.c, out.d, out.tx, out.ty})
        if (!std::isfinite(v)) return std::nullopt;
    return out;
}

bool Affine2::isIdentity() const { return *this == Affine2{}; }

bool Affine2::isTranslation() const { return a == 1 && b == 0 && c == 0 && d == 1; }

// The largest singular value of the linear part (the spectral norm), in double:
// sqrt((p + sqrt(p^2 - 4 det^2)) / 2) with p = a^2 + b^2 + c^2 + d^2. Column lengths would
// under-estimate a sheared or non-uniformly scaled rotation (S(2, 1) R(45) stretches by 2).
float Affine2::maxScale() const {
    const double da = a, db = b, dc = c, dd = d;
    const double p = da * da + db * db + dc * dc + dd * dd;
    const double det = da * dd - db * dc;
    const double s = std::sqrt((p + std::sqrt(std::max(0.0, p * p - 4.0 * det * det))) * 0.5);
    // Past float's range the cast is undefined: say infinity (the caller treats it as degenerate).
    return s <= std::numeric_limits<float>::max() ? static_cast<float>(s)
                                                  : std::numeric_limits<float>::infinity();
}

Affine2 operator*(const Affine2& l, const Affine2& r) {
    return {l.a * r.a + l.c * r.b,         l.b * r.a + l.d * r.b,
            l.a * r.c + l.c * r.d,         l.b * r.c + l.d * r.d,
            l.a * r.tx + l.c * r.ty + l.tx, l.b * r.tx + l.d * r.ty + l.ty};
}

bool RenderTransform::isIdentity() const {
    return translate == Vec2{} && scale == Vec2{1, 1} && rotate == 0;
}

Affine2 RenderTransform::matrix(Rect b) const {
    const Vec2 o{b.x + origin.x * b.w, b.y + origin.y * b.h};
    return Affine2::translation(o + translate) * Affine2::rotation(rotate) * Affine2::scaling(scale) *
           Affine2::translation({-o.x, -o.y});
}

}  // namespace wb
