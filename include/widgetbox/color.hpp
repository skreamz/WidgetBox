#pragma once

#include <cstdint>

namespace wb {

/// @addtogroup theming
/// @{

/// An sRGB-encoded colour, 8 bits per channel, with straight (not premultiplied) alpha.
struct Color {
    std::uint8_t r{}, g{}, b{}, a{255};

    static constexpr Color fromHex(std::uint32_t rrggbbaa) {
        return {static_cast<std::uint8_t>(rrggbbaa >> 24), static_cast<std::uint8_t>(rrggbbaa >> 16),
                static_cast<std::uint8_t>(rrggbbaa >> 8), static_cast<std::uint8_t>(rrggbbaa)};
    }
    constexpr std::uint32_t packABGR() const {
        return (std::uint32_t{a} << 24) | (std::uint32_t{b} << 16) | (std::uint32_t{g} << 8) | r;
    }
    /// Replaces alpha with `alpha` in [0, 1] (clamped).
    Color withAlpha(float alpha) const;
    // Per-channel linear interpolation, rounded to nearest; t is clamped to [0, 1].
    friend Color lerp(Color a, Color b, float t);
    friend constexpr bool operator==(Color, Color) = default;
};

/// Also declared at namespace scope so it can be called qualified, as wb::lerp(a, b, t).
Color lerp(Color a, Color b, float t);

/// A colour in sRGB-encoded floats with straight alpha, as a colour picker holds it: components
/// are >= 0, and above 1 only for HDR colours (ColorPicker::setHdr); alpha is in [0, 1].
struct ColorF {
    float r = 0, g = 0, b = 0, a = 1;

    /// Each channel divided by 255.
    static ColorF from(Color c);
    /// Each channel clamped to [0, 1] and rounded to the nearest of 0..255 (NaN gives 0).
    Color toColor() const;
    friend bool operator==(const ColorF&, const ColorF&) = default;
};

/// @}

}  // namespace wb
