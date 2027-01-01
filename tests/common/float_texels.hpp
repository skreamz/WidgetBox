#pragma once
// Reads the texels of a float colour target back as numbers, for the GPU suites of both renderers.
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

namespace wb::test {

enum class FloatTexel { Rgba16, Rgba32, Rg11b10 };

inline std::size_t floatTexelBytes(FloatTexel kind) {
  if (kind == FloatTexel::Rgba32) return 16;
  return kind == FloatTexel::Rgba16 ? 8 : 4;
}

// An unsigned small float: 5 bits of exponent over `mantissaBits` of mantissa.
inline float smallFloat(std::uint32_t bits, int mantissaBits) {
  const std::uint32_t one = 1u << mantissaBits;
  const auto exponent = static_cast<int>((bits >> mantissaBits) & 0x1fu);
  const std::uint32_t mantissa = bits & (one - 1u);
  if (exponent == 31)
    return mantissa != 0 ? std::numeric_limits<float>::quiet_NaN() : std::numeric_limits<float>::infinity();
  if (exponent == 0) return std::ldexp(static_cast<float>(mantissa), -14 - mantissaBits);
  return std::ldexp(static_cast<float>(mantissa + one), exponent - 15 - mantissaBits);
}

inline float halfFloat(std::uint16_t h) {
  const float v = smallFloat(h & 0x7fffu, 10);
  return (h & 0x8000u) != 0 ? -v : v;
}

// {r, g, b, a} of texel `index` of `img` (rows tightly packed); a target without alpha reads 1.
inline std::array<float, 4> floatTexel(const std::vector<std::uint8_t>& img, FloatTexel kind, std::size_t index) {
  std::array<float, 4> out{0, 0, 0, 1};
  const std::uint8_t* at = img.data() + index * floatTexelBytes(kind);
  if (kind == FloatTexel::Rgba32) {
    std::memcpy(out.data(), at, 16);
  } else if (kind == FloatTexel::Rgba16) {
    std::array<std::uint16_t, 4> h{};
    std::memcpy(h.data(), at, 8);
    for (std::size_t c = 0; c < 4; ++c) out[c] = halfFloat(h[c]);
  } else {
    std::uint32_t v = 0;
    std::memcpy(&v, at, 4);
    out[0] = smallFloat(v & 0x7ffu, 6);
    out[1] = smallFloat((v >> 11) & 0x7ffu, 6);
    out[2] = smallFloat(v >> 22, 5);
  }
  return out;
}

}  // namespace wb::test
