#include "widgetbox/easing.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace wb {

namespace {

constexpr double kBack = 1.70158;
constexpr double kBackInOut = kBack * 1.525;

double outBounce(double t) {
    constexpr double n = 7.5625, d = 2.75;
    if (t < 1 / d) return n * t * t;
    if (t < 2 / d) {
        t -= 1.5 / d;
        return n * t * t + 0.75;
    }
    if (t < 2.5 / d) {
        t -= 2.25 / d;
        return n * t * t + 0.9375;
    }
    t -= 2.625 / d;
    return n * t * t + 0.984375;
}

// One coordinate of the cubic Bezier through (0, 0), (p1, .), (p2, .), (1, 1) at s.
double bezier(double p1, double p2, double s) {
    const double u = 1 - s;
    return 3 * u * u * s * p1 + 3 * u * s * s * p2 + s * s * s;
}
double bezierSlope(double p1, double p2, double s) {
    const double u = 1 - s;
    return 3 * u * u * p1 + 6 * u * s * (p2 - p1) + 3 * s * s * (1 - p2);
}

double solveBezier(double x1, double y1, double x2, double y2, double t) {
    double s = t;
    bool newton = true;
    for (int i = 0; i < 8; ++i) {
        const double slope = bezierSlope(x1, x2, s);
        if (std::abs(slope) < 1e-6) {
            newton = false;
            break;
        }
        s = std::clamp(s - (bezier(x1, x2, s) - t) / slope, 0.0, 1.0);
    }
    // Newton can stall near a flat start (x1 = 0): bisect when it has not converged.
    if (newton && std::abs(bezier(x1, x2, s) - t) > 1e-6) newton = false;
    if (!newton) {
        double lo = 0, hi = 1;
        s = t;
        for (int i = 0; i < 20; ++i) {
            if (bezier(x1, x2, s) < t) lo = s;
            else hi = s;
            s = (lo + hi) / 2;
        }
    }
    return bezier(y1, y2, s);
}

float cleanTime(float v) { return std::isfinite(v) && v > 0 ? v : 0.f; }

}  // namespace

Easing Easing::cubicBezier(float p1x, float p1y, float p2x, float p2y) {
    auto unit = [](float v) { return std::isnan(v) ? 0.f : std::clamp(v, 0.f, 1.f); };
    auto any = [](float v) { return std::isfinite(v) ? v : 0.f; };
    Easing e{Ease::CubicBezier};
    e.x1 = unit(p1x);
    e.y1 = any(p1y);
    e.x2 = unit(p2x);
    e.y2 = any(p2y);
    return e;
}

float Easing::operator()(float tIn) const {
    if (!(tIn > 0)) return 0;  // NaN too
    if (tIn >= 1) return 1;
    const double t = tIn;
    double r = t;
    switch (ease) {
    case Ease::Linear: r = t; break;
    case Ease::Smoothstep: r = t * t * (3 - 2 * t); break;
    case Ease::InQuad: r = t * t; break;
    case Ease::OutQuad: r = 1 - (1 - t) * (1 - t); break;
    case Ease::InOutQuad: r = t < 0.5 ? 2 * t * t : 1 - std::pow(-2 * t + 2, 2) / 2; break;
    case Ease::InCubic: r = t * t * t; break;
    case Ease::OutCubic: r = 1 - std::pow(1 - t, 3); break;
    case Ease::InOutCubic: r = t < 0.5 ? 4 * t * t * t : 1 - std::pow(-2 * t + 2, 3) / 2; break;
    case Ease::InBack: r = (kBack + 1) * t * t * t - kBack * t * t; break;
    case Ease::OutBack: r = 1 + (kBack + 1) * std::pow(t - 1, 3) + kBack * std::pow(t - 1, 2); break;
    case Ease::InOutBack:
        r = t < 0.5 ? (std::pow(2 * t, 2) * ((kBackInOut + 1) * 2 * t - kBackInOut)) / 2
                    : (std::pow(2 * t - 2, 2) * ((kBackInOut + 1) * (t * 2 - 2) + kBackInOut) + 2) / 2;
        break;
    case Ease::OutElastic:
        r = std::pow(2, -10 * t) * std::sin((t * 10 - 0.75) * (2 * std::numbers::pi / 3)) + 1;
        break;
    case Ease::OutBounce: r = outBounce(t); break;
    case Ease::CubicBezier: {
        // Constructed members may hold anything: clean them as cubicBezier() does.
        const Easing c = cubicBezier(x1, y1, x2, y2);
        r = solveBezier(c.x1, c.y1, c.x2, c.y2, t);
        break;
    }
    }
    return static_cast<float>(r);
}

float Tween::value() const {
    const float d = cleanTime(delay), dur = cleanTime(duration);
    if (elapsed < d) return from;
    if (dur <= 0 || elapsed - d >= dur) return to;
    return from + (to - from) * easing((elapsed - d) / dur);
}

bool Tween::done() const { return !(elapsed < cleanTime(delay) + cleanTime(duration)); }

bool Tween::advance(float dt) {
    if (done()) return false;
    elapsed += cleanTime(dt);
    return !done();
}

void Tween::retarget(float newTo, float newDuration, float newDelay) {
    from = value();
    to = newTo;
    duration = newDuration;
    delay = newDelay;
    elapsed = 0;
}

void Tween::snap(float v) {
    from = to = v;
    duration = delay = elapsed = 0;
}

}  // namespace wb
