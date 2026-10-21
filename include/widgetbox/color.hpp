#pragma once

#include <cstdint>

namespace wb {

struct Color {
    std::uint8_t r{}, g{}, b{}, a{255};

    static constexpr Color fromHex(std::uint32_t rrggbbaa) {
        return {static_cast<std::uint8_t>(rrggbbaa >> 24), static_cast<std::uint8_t>(rrggbbaa >> 16),
                static_cast<std::uint8_t>(rrggbbaa >> 8), static_cast<std::uint8_t>(rrggbbaa)};
    }
    constexpr std::uint32_t packABGR() const {
        return (std::uint32_t{a} << 24) | (std::uint32_t{b} << 16) | (std::uint32_t{g} << 8) | r;
    }
    // Replaces alpha with `alpha` in [0, 1] (clamped).
    Color withAlpha(float alpha) const;
    // Per-channel linear interpolation, rounded to nearest; t is clamped to [0, 1].
    friend Color lerp(Color a, Color b, float t);
    friend constexpr bool operator==(Color, Color) = default;
};

// Also declared at namespace scope so it can be called qualified, as wb::lerp(a, b, t).
Color lerp(Color a, Color b, float t);

}  // namespace wb
