#include "widgetbox/effects.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <limits>

namespace wb {

namespace {

constexpr float kTwoPi = 6.28318530717958647692f;
constexpr float kMaxRadius = 64;
constexpr float kMaxStrength = 4;
constexpr int kMaxGrid = 64;

// As Style's lerp: NaN is 0, infinities clamp.
float clamp01(float t) { return std::isnan(t) ? 0.f : std::clamp(t, 0.f, 1.f); }
float mix(float a, float b, float t) { return a + (b - a) * t; }
Vec2 mix(Vec2 a, Vec2 b, float t) { return {mix(a.x, b.x, t), mix(a.y, b.y, t)}; }

// A non-finite value becomes `def`.
void finiteOr(float& v, float def) {
    if (!std::isfinite(v)) v = def;
}
// A non-finite value becomes `def`, then it is clamped to [lo, hi].
void clampOr(float& v, float def, float lo, float hi) {
    finiteOr(v, def);
    v = std::clamp(v, lo, hi);
}

// Both set with the same kind: blend; otherwise snap at t >= 0.5.
template <class T, class Blend>
std::optional<T> lerpSlot(const std::optional<T>& a, const std::optional<T>& b, float t, Blend blend) {
    if (a && b && blend(*a, *b, t)) {
        T r = t >= 0.5f ? *b : *a;  // the fields that do not interpolate snap
        blend(*a, *b, t, r);
        return r;
    }
    return t >= 0.5f ? b : a;
}

// The PCG hash of Jarzynski and Olano, "Hash Functions for GPU Rendering" (JCGT 2020), on 32-bit
// unsigned integers with wrapping arithmetic. The GLSL port is the same expression on uint.
std::uint32_t pcg(std::uint32_t v) {
    const std::uint32_t state = v * 747796405u + 2891336453u;
    const std::uint32_t word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

}  // namespace

bool Effects::any() const { return spread || color || deform || backdrop || shader || isolate; }

bool Effects::needsLayer() const { return spread || color || deform || shader || isolate; }

bool Effects::timeDriven() const {
    if (shader) return true;
    if (deform && deform->speed != 0) return true;
    return color && color->kind == ColorEffectKind::Shine && color->speed != 0;
}

Effects lerp(const Effects& a, const Effects& b, float t) {
    t = clamp01(t);
    Effects r;
    // Each blend is called twice: (x, y, t) asks whether x and y blend, (x, y, t, out) writes the
    // interpolated fields into out (which already holds the snapped ones).
    struct SpreadBlend {
        bool operator()(const SpreadEffect& x, const SpreadEffect& y, float) const { return x.kind == y.kind; }
        void operator()(const SpreadEffect& x, const SpreadEffect& y, float u, SpreadEffect& o) const {
            o.color = lerp(x.color, y.color, u);
            o.radius = mix(x.radius, y.radius, u);
            o.offset = mix(x.offset, y.offset, u);
            o.strength = mix(x.strength, y.strength, u);
        }
    };
    struct ColorBlend {
        bool operator()(const ColorEffect& x, const ColorEffect& y, float) const { return x.kind == y.kind; }
        void operator()(const ColorEffect& x, const ColorEffect& y, float u, ColorEffect& o) const {
            o.color = lerp(x.color, y.color, u);
            o.amount = mix(x.amount, y.amount, u);
            o.angle = mix(x.angle, y.angle, u);
            o.width = mix(x.width, y.width, u);
            o.speed = mix(x.speed, y.speed, u);
        }
    };
    struct DeformBlend {
        bool operator()(const DeformEffect& x, const DeformEffect& y, float) const { return x.kind == y.kind; }
        void operator()(const DeformEffect& x, const DeformEffect& y, float u, DeformEffect& o) const {
            o.amplitude = mix(x.amplitude, y.amplitude, u);
            o.frequency = mix(x.frequency, y.frequency, u);
            o.speed = mix(x.speed, y.speed, u);
            o.phase = mix(x.phase, y.phase, u);
        }
    };
    struct BackdropBlend {
        bool operator()(const BackdropBlur&, const BackdropBlur&, float) const { return true; }
        void operator()(const BackdropBlur& x, const BackdropBlur& y, float u, BackdropBlur& o) const {
            o.radius = mix(x.radius, y.radius, u);
            o.tint = lerp(x.tint, y.tint, u);
            // A negative radius means the style's: blend only two of the same sign, else keep the
            // snapped side's.
            if ((x.cornerRadius < 0) == (y.cornerRadius < 0)) o.cornerRadius = mix(x.cornerRadius, y.cornerRadius, u);
        }
    };
    struct ShaderBlend {
        bool operator()(const CustomShader& x, const CustomShader& y, float) const { return x.id == y.id; }
        void operator()(const CustomShader& x, const CustomShader& y, float u, CustomShader& o) const {
            for (std::size_t i = 0; i < o.params.size(); ++i) o.params[i] = mix(x.params[i], y.params[i], u);
        }
    };
    r.spread = lerpSlot(a.spread, b.spread, t, SpreadBlend{});
    r.color = lerpSlot(a.color, b.color, t, ColorBlend{});
    r.deform = lerpSlot(a.deform, b.deform, t, DeformBlend{});
    r.backdrop = lerpSlot(a.backdrop, b.backdrop, t, BackdropBlend{});
    r.shader = lerpSlot(a.shader, b.shader, t, ShaderBlend{});
    r.isolate = t >= 0.5f ? b.isolate : a.isolate;
    return r;
}

namespace detail {

ShaderId nextShaderId() {
    static std::atomic<std::uint32_t> next{1};
    return ShaderId{next.fetch_add(1, std::memory_order_relaxed)};
}

void sanitize(Effects& e) {
    if (e.spread) {
        SpreadEffect& s = *e.spread;
        clampOr(s.radius, SpreadEffect{}.radius, 0, kMaxRadius);
        finiteOr(s.offset.x, 0);
        finiteOr(s.offset.y, 0);
        clampOr(s.strength, SpreadEffect{}.strength, 0, kMaxStrength);
    }
    if (e.color) {
        ColorEffect& c = *e.color;
        const ColorEffect def{};
        clampOr(c.amount, def.amount, 0, 1);
        finiteOr(c.angle, def.angle);
        clampOr(c.width, def.width, 0, std::numeric_limits<float>::max());
        finiteOr(c.speed, def.speed);
    }
    if (e.deform) {
        DeformEffect& d = *e.deform;
        const DeformEffect def{};
        finiteOr(d.amplitude, def.amplitude);
        finiteOr(d.frequency, def.frequency);
        finiteOr(d.speed, def.speed);
        finiteOr(d.phase, def.phase);
        d.gridX = std::clamp(d.gridX, 1, kMaxGrid);
        d.gridY = std::clamp(d.gridY, 1, kMaxGrid);
    }
    if (e.backdrop) {
        BackdropBlur& b = *e.backdrop;
        clampOr(b.radius, BackdropBlur{}.radius, 0, kMaxRadius);
        finiteOr(b.cornerRadius, BackdropBlur{}.cornerRadius);
    }
    if (e.shader)
        for (float& p : e.shader->params) finiteOr(p, 0);
}

// hashNoise(x, y, seed) = (pcg(x + pcg(y + pcg(seed))) >> 8) / 2^24, every + and * wrapping
// modulo 2^32, where
//   pcg(v): state = v * 747796405 + 2891336453;
//           word = ((state >> ((state >> 28) + 4)) ^ state) * 277803737;
//           return (word >> 22) ^ word;
// The top 24 bits convert to float exactly, so the result is exact and below 1. GLSL:
//   float(pcg(x + pcg(y + pcg(seed))) >> 8u) * (1.0 / 16777216.0)
float hashNoise(std::uint32_t x, std::uint32_t y, std::uint32_t seed) {
    const std::uint32_t h = pcg(x + pcg(y + pcg(seed)));
    return static_cast<float>(h >> 8u) * (1.f / 16777216.f);
}

Vec2 deformOffset(const DeformEffect& d, Vec2 uv, Size sizePx, float time, float scale) {
    const float f = d.frequency, s = d.speed;
    // The vertex relative to the layer's centre, in pixels.
    const Vec2 p{(uv.x - 0.5f) * sizePx.w, (uv.y - 0.5f) * sizePx.h};
    switch (d.kind) {
    case DeformKind::Wobble: {
        const float a = d.amplitude * scale;
        return {a * std::sin(kTwoPi * (f * uv.y + s * time + d.phase)),
                a * std::cos(kTwoPi * (f * uv.x + s * time + d.phase))};
    }
    case DeformKind::Ripple: {
        const float r = std::hypot(p.x, p.y);
        const float bigR = 0.5f * std::hypot(sizePx.w, sizePx.h);
        if (!(r > 0) || !(bigR > 0)) return {0, 0};
        const float a = d.amplitude * scale * std::sin(kTwoPi * (f * r / bigR - s * time + d.phase));
        return {p.x / r * a, p.y / r * a};
    }
    case DeformKind::ScalePulse: {
        const float k = d.amplitude / 100.f * std::sin(kTwoPi * (s * time + d.phase));
        return {p.x * k, p.y * k};
    }
    }
    return {0, 0};
}

float spreadReach(const SpreadEffect& s) {
    return s.kind == SpreadKind::Outline ? s.radius : s.radius * 3 + std::hypot(s.offset.x, s.offset.y);
}

float deformReach(const DeformEffect& d, float halfDiagonal, float spread, float scale) {
    const float amplitude = std::abs(d.amplitude);
    return d.kind == DeformKind::ScalePulse ? (halfDiagonal + spread) * amplitude / 100.f : amplitude * scale;
}

}  // namespace detail

}  // namespace wb
