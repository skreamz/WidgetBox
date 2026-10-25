#pragma once
// Locale-free decimal conversion shared by the theme parser and the dock layout parser (not
// installed): integer accumulation of the digits followed by one division by an exact power of
// ten, so "0.12" is the float literal 0.12f under any C locale.
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string_view>

namespace wb::detail {

inline constexpr int kMaxSignificantDigits = 17;

// Powers of ten that are exact in each type: 10^10 = 2^10 * 5^10 with 5^10 < 2^24, and
// 10^22 = 2^22 * 5^22 with 5^22 < 2^53.
inline constexpr float kPow10f[] = {1e0f, 1e1f, 1e2f, 1e3f, 1e4f, 1e5f, 1e6f, 1e7f, 1e8f, 1e9f, 1e10f};
inline constexpr double kPow10d[] = {1e0,  1e1,  1e2,  1e3,  1e4,  1e5,  1e6,  1e7,
                                     1e8,  1e9,  1e10, 1e11, 1e12, 1e13, 1e14, 1e15,
                                     1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22};

// The value of [-]intDigits.fracDigits / 10^extraScale. With at most 7 significant digits
// (mantissa <= 2^24) and at most 10 decimals, both operands of the one float division are
// exact, so the result is correctly rounded: the same float as the C++ literal. Longer
// numbers divide in double (both operands exact) and round once more to float. nullopt for
// more than kMaxSignificantDigits significant digits or more than 22 decimals.
inline std::optional<float> decimalToFloat(bool negative, std::string_view intDigits,
                                           std::string_view fracDigits, int extraScale) {
    while (!fracDigits.empty() && fracDigits.back() == '0') fracDigits.remove_suffix(1);
    std::uint64_t mantissa = 0;
    int significant = 0;
    for (std::string_view part : {intDigits, fracDigits}) {
        for (char c : part) {
            auto d = static_cast<std::uint64_t>(c - '0');
            if (mantissa == 0 && d == 0) continue;
            if (++significant > kMaxSignificantDigits) return std::nullopt;
            mantissa = mantissa * 10 + d;
        }
    }
    const int scale = static_cast<int>(fracDigits.size()) + extraScale;
    float v = 0;
    if (mantissa == 0) {
        v = 0;
    } else if (scale == 0) {
        v = static_cast<float>(mantissa);
    } else if (mantissa <= (std::uint64_t{1} << 24) && scale <= 10) {
        v = static_cast<float>(mantissa) / kPow10f[scale];
    } else if (mantissa < (std::uint64_t{1} << 53) && scale <= 22) {
        v = static_cast<float>(static_cast<double>(mantissa) / kPow10d[scale]);
    } else {
        return std::nullopt;
    }
    return negative ? -v : v;
}

}  // namespace wb::detail
