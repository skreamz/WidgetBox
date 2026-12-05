#pragma once

#include <array>
#include <cstdint>
#include <optional>

#include "widgetbox/color.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/texture_id.hpp"

namespace wb {

/// @addtogroup animation
/// @{

/// @file
/// Per-widget visual effects: drawn by rendering the widget's subtree into an offscreen layer and
/// compositing it (spread, colour, deform, custom shader, isolate), or by blurring what is behind
/// it (backdrop). Units are logical pixels unless stated. Out-of-range values are cleaned by
/// detail::sanitize (Widget::effects() is always sanitised): a non-finite value becomes the field's
/// default, radii clamp to [0, 64], amounts to [0, 1], strength to [0, 4] and grids to [1, 64]
/// cells per axis.
// Member initializers keep partial designated initialization warning-free.

enum class SpreadKind : std::uint8_t { Glow, Outline, DropShadow };

/// Something drawn under the content, from its alpha:
/// - Glow: the alpha blurred by `radius` and tinted with `color`.
/// - Outline: the alpha dilated by `radius`.
/// - DropShadow: the blurred alpha shifted by `offset`.
/// `strength` multiplies the spread's alpha (0..4).
struct SpreadEffect {
    SpreadKind kind = SpreadKind::Glow;
    Color color{255, 255, 255, 255};
    float radius = 8;
    Vec2 offset{};
    float strength = 1;
    friend bool operator==(const SpreadEffect&, const SpreadEffect&) = default;
};

enum class ColorEffectKind : std::uint8_t { Tint, Desaturate, Dissolve, Shine };

/// A change of the content's colour:
/// - Tint: mixes RGB toward `color` by `amount`.
/// - Desaturate: mixes toward luma by `amount`.
/// - Dissolve: discards where detail::hashNoise(px / 8, seed) < amount and draws `color` within
///   2 px of the edge.
/// - Shine: a band `width` wide, at `angle` degrees, crossing the layer once every 1 / speed
///   seconds, adding color * color.a where the content has alpha. `speed` 0 holds the band at
///   `amount` (0..1 across).
struct ColorEffect {
    ColorEffectKind kind = ColorEffectKind::Tint;
    Color color{255, 255, 255, 255};
    float amount = 1;
    float angle = 30;
    float width = 24;
    float speed = 1;
    std::uint32_t seed = 0;
    friend bool operator==(const ColorEffect&, const ColorEffect&) = default;
};

enum class DeformKind : std::uint8_t { Wobble, Ripple, ScalePulse };

/// A displacement of the layer drawn as a gridX x gridY mesh (u, v run 0..1 over the layer; t is
/// Context::time(); phase is in cycles; see detail::deformOffset):
/// - Wobble: each vertex moves by amplitude * (sin(2 pi (f v + s t + phase)),
///   cos(2 pi (f u + s t + phase))).
/// - Ripple: amplitude * sin(2 pi (f r / R - s t + phase)) along the radius from the centre (R is
///   the half-diagonal).
/// - ScalePulse: a uniform scale about the centre by 1 + amplitude / 100 * sin(2 pi (s t + phase))
///   (amplitude in percent).
struct DeformEffect {
    DeformKind kind = DeformKind::Wobble;
    float amplitude = 4;
    float frequency = 1.5f;
    float speed = 1;
    float phase = 0;
    int gridX = 16;
    int gridY = 16;
    friend bool operator==(const DeformEffect&, const DeformEffect&) = default;
};

/// Blurs what is behind the widget's rect (its border box) by `radius`, then draws `tint` over it
/// (source-over). cornerRadius < 0 uses the style's radius.
struct BackdropBlur {
    float radius = 12;
    Color tint{0, 0, 0, 0};
    float cornerRadius = -1;
    friend bool operator==(const BackdropBlur&, const BackdropBlur&) = default;
};

/// A custom shader registered with the renderers (wb::sdl3::Renderer::registerShader,
/// wb::vulkan::Renderer::registerShader). Ids come from one process-wide counter
/// (detail::nextShaderId), so one id can name the same shader on two renderers.
enum class ShaderId : std::uint32_t { Invalid = 0 };

/// A custom fragment shader the layer is composited with, its parameters and up to two textures.
struct CustomShader {
    ShaderId id = ShaderId::Invalid;
    std::array<float, 16> params{};
    std::array<TextureId, 2> textures{};
    friend bool operator==(const CustomShader&, const CustomShader&) = default;
};

/// A widget's effects (Widget::setEffects, Style::effects): at most one of each slot.
struct Effects {
    std::optional<SpreadEffect> spread{};
    std::optional<ColorEffect> color{};
    std::optional<DeformEffect> deform{};
    std::optional<BackdropBlur> backdrop{};
    std::optional<CustomShader> shader{};
    /// Draw the subtree through a layer even with no other effect: true group opacity.
    bool isolate = false;

    /// Any slot set, or isolate.
    bool any() const;
    /// Drawn through a layer: spread, color, deform or shader set, or isolate.
    bool needsLayer() const;
    /// Changes with time (the widget ticks while drawn): a deform or a shine with speed != 0, or
    /// a shader. Idle: a drawn time-driven effect is an endless animation the app started, an
    /// exception to the rest rule (a still window has needsRedraw() false and
    /// Context::timeUntilNextTimer() nullopt): it asks for frames while it is drawn.
    bool timeDriven() const;
    friend bool operator==(const Effects&, const Effects&) = default;
};

/// Each slot interpolates its floats and colours when both sides are set with the same kind (a
/// custom shader: the same id), and otherwise snaps at t >= 0.5, as Style's lerp does (t clamped
/// to [0, 1], NaN means 0); the enums, ints, seeds and textures, and isolate, snap at t >= 0.5.
Effects lerp(const Effects& a, const Effects& b, float t);

namespace detail {
/// A new custom shader id from a process-wide atomic counter: never Invalid, never handed out
/// twice. The renderers' registerShader take theirs from it.
ShaderId nextShaderId();
/// Cleans every parameter in place (see the top of this header).
void sanitize(Effects& e);
/// The value noise of Dissolve, in [0, 1): a PCG hash of (x, y, seed). The GLSL port computes the
/// same bits (effects.cpp documents the algorithm).
float hashNoise(std::uint32_t x, std::uint32_t y, std::uint32_t seed);
/// The displacement, in pixels, of the mesh vertex at uv (0..1 over a layer sizePx pixels large)
/// at time `time` (seconds). `scale` converts the amplitude's logical pixels to pixels (Wobble,
/// Ripple); ScalePulse's percent needs none.
Vec2 deformOffset(const DeformEffect& d, Vec2 uv, Size sizePx, float time, float scale);
/// How far a spread draws past the content, in the spread's units: Outline its radius; Glow and
/// DropShadow radius * 3 + |offset| (a blur's sigma is radius / 2: a 1.5-radius tail, doubled
/// for safety). Widget::inkBounds and the layer rect's padding (Painter::endLayer) both use it.
float spreadReach(const SpreadEffect& s);
/// How far a deform moves the composite past what it draws, which reaches `spread` past content
/// whose half-diagonal is `halfDiagonal` (same units): Wobble and Ripple their amplitude;
/// ScalePulse (halfDiagonal + spread) * amplitude / 100, since the spread is drawn inside the
/// pulsing composite. `scale` converts Wobble's and Ripple's logical amplitude to those units.
float deformReach(const DeformEffect& d, float halfDiagonal, float spread, float scale = 1);
}  // namespace detail

/// @}

}  // namespace wb
