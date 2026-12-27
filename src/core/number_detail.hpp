#pragma once
// Locale-free decimal conversion (not installed), shared by the theme parser, the dock layout
// parser and NumberField: integer accumulation of the digits followed by multiplications or
// divisions by exact powers of ten, so "0.12" is the literal 0.12 under any C locale. Nothing here
// calls strtod, printf, from_chars, to_chars or std::format.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string>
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

// --- Double precision (NumberField) -----------------------------------------------------------

inline constexpr int kMaxExpressionDepth = 64;

namespace num {

// A double-double: hi + lo with |lo| <= half an ulp of hi, about 106 significant bits. Products
// and quotients use std::fma, which is exact on every target (in hardware or software).
struct DD {
    double hi = 0, lo = 0;
};

inline DD quickTwoSum(double a, double b) {
    const double s = a + b;
    return {s, b - (s - a)};
}

inline DD twoSum(double a, double b) {
    const double s = a + b;
    const double bb = s - a;
    return {s, (a - (s - bb)) + (b - bb)};
}

inline DD mul(DD a, DD b) {
    const double p = a.hi * b.hi;
    double e = std::fma(a.hi, b.hi, -p);
    e += a.hi * b.lo + a.lo * b.hi;
    return quickTwoSum(p, e);
}

inline DD mul(DD a, double b) {
    const double p = a.hi * b;
    double e = std::fma(a.hi, b, -p);
    e += a.lo * b;
    return quickTwoSum(p, e);
}

inline DD sub(DD a, DD b) {
    DD s = twoSum(a.hi, -b.hi);
    s.lo += a.lo - b.lo;
    return quickTwoSum(s.hi, s.lo);
}

inline DD div(DD a, DD b) {
    const double q1 = a.hi / b.hi;
    DD r = sub(a, mul(b, q1));
    const double q2 = r.hi / b.hi;
    r = sub(r, mul(b, q2));
    const double q3 = r.hi / b.hi;
    const DD q = quickTwoSum(q1, q2);
    DD s = twoSum(q.hi, q3);
    s.lo += q.lo;
    return quickTwoSum(s.hi, s.lo);
}

// 10^n for 0 <= n <= 308: products of the exact 10^22 and 10^(n mod 22), each rounded to about
// 2^-105.
inline DD pow10(int n) {
    DD r{1, 0};
    while (n >= 22) {
        r = mul(r, DD{1e22, 0});
        n -= 22;
    }
    return mul(r, DD{kPow10d[n], 0});
}

inline bool isDigit(char c) { return c >= '0' && c <= '9'; }

// How many bytes of s at i are a decimal point: a '.', a ',' or `point`, the region's own (one
// character of any length; empty: none). 0 where none stands.
inline std::size_t pointAt(std::string_view s, std::size_t i, std::string_view point) {
    if (i >= s.size()) return 0;
    if (s[i] == '.' || s[i] == ',') return 1;
    return !point.empty() && s.substr(i).starts_with(point) ? point.size() : 0;
}

// Where parseDecimal's exponent saturates (10^15).
inline constexpr long long kExponentLimit = 1000000000000000LL;

// The 128-bit product of two 64-bit integers, as {high, low} words (portable: no __int128,
// which 32-bit targets lack).
struct U128 {
    std::uint64_t hi = 0, lo = 0;
};

inline U128 mul64(std::uint64_t a, std::uint64_t b) {
    const std::uint64_t a0 = a & 0xFFFFFFFFu, a1 = a >> 32, b0 = b & 0xFFFFFFFFu, b1 = b >> 32;
    const std::uint64_t p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1;
    const std::uint64_t mid = (p00 >> 32) + (p01 & 0xFFFFFFFFu) + (p10 & 0xFFFFFFFFu);
    return {p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32), (mid << 32) | (p00 & 0xFFFFFFFFu)};
}

// round(a * 10^d) for finite a >= 0 and 0 <= d <= 22, computed exactly from the double's
// mantissa and exponent (a = m * 2^e, 10^d = 5^d * 2^d) and rounded half away from zero. The
// result must be below 2^63.
inline std::uint64_t scaledRound(double a, int d) {
    if (a == 0) return 0;
    int exp = 0;
    const double fr = std::frexp(a, &exp);  // a = fr * 2^exp, fr in [0.5, 1)
    const auto m = static_cast<std::uint64_t>(std::ldexp(fr, 53));  // exact
    std::uint64_t five = 1;
    for (int k = 0; k < d; ++k) five *= 5;  // 5^22 < 2^52
    const U128 p = mul64(m, five);          // < 2^105
    const int shift = exp - 53 + d;         // a * 10^d = p * 2^shift
    if (shift >= 0) return p.lo << shift;   // small enough by the caller's bound
    const int k = -shift;
    if (k >= 106) return 0;  // p / 2^k < 0.5
    std::uint64_t q = 0;
    bool half = false;
    if (k < 64) {
        q = (p.lo >> k) | (p.hi << (64 - k));
        half = ((p.lo >> (k - 1)) & 1) != 0;
    } else {
        q = p.hi >> (k - 64);
        half = k == 64 ? (p.lo >> 63) != 0 : ((p.hi >> (k - 65)) & 1) != 0;
    }
    return q + (half ? 1 : 0);
}

// The value of [-] digits(intDigits fracDigits) * 10^(exp10 - fracDigits.size()); nullopt when
// it is not finite. Leading zeros are skipped, the first 19 significant digits form the
// mantissa and the rest only scale it (a relative error below 1e-18).
inline std::optional<double> decimalToDouble(bool negative, std::string_view intDigits, std::string_view fracDigits,
                                             long long exp10) {
    std::uint64_t m = 0;
    int kept = 0;
    // |exp10| <= kExponentLimit and a fraction is shorter than kExponentLimit digits in any
    // memory, so the scale below stays far inside long long.
    const long long fracLength = static_cast<std::uint64_t>(fracDigits.size()) > static_cast<std::uint64_t>(kExponentLimit)
                                     ? kExponentLimit
                                     : static_cast<long long>(fracDigits.size());
    long long scale = exp10 - fracLength;
    for (std::string_view part : {intDigits, fracDigits}) {
        for (char c : part) {
            const auto d = static_cast<std::uint64_t>(c - '0');
            if (m == 0 && d == 0) continue;
            if (kept == 19) {
                ++scale;  // a digit past the mantissa: counted, not kept
                continue;
            }
            m = m * 10 + d;
            ++kept;
        }
    }
    if (m == 0) return 0.0;
    while (m % 10 == 0) {
        m /= 10;
        --kept;
        ++scale;
    }
    // m has `kept` digits: the value lies in [10^(scale + kept - 1), 10^(scale + kept)).
    if (scale + kept - 1 > 308) return std::nullopt;
    if (scale + kept < -330) return 0.0;
    const int e = static_cast<int>(scale);
    double v = 0;
    if (m < (std::uint64_t{1} << 53) && e >= -22 && e <= 22) {
        // One correctly rounded operation on exact operands.
        v = e >= 0 ? static_cast<double>(m) * kPow10d[e] : static_cast<double>(m) / kPow10d[-e];
    } else {
        // In double-double, scaled by 2^s so that neither overflow near the largest double nor
        // the subnormal range loses bits before the last rounding (at most 1 ulp in all).
        const double hi = static_cast<double>(m);
        const auto rest = static_cast<std::int64_t>(m - static_cast<std::uint64_t>(hi));
        const int s = e > 0 ? -64 : (e < -250 ? 128 : 0);
        const DD mant{std::ldexp(hi, s), std::ldexp(static_cast<double>(rest), s)};
        DD r;
        if (e >= 0) {
            r = mul(mant, pow10(e));
        } else if (-e <= 308) {
            r = div(mant, pow10(-e));
        } else {
            r = div(div(mant, pow10(308)), pow10(-e - 308));
        }
        v = std::ldexp(r.hi, -s);
    }
    if (!std::isfinite(v)) return std::nullopt;
    if (v == 0) return 0.0;
    return negative ? -v : v;
}

}  // namespace num

// A decimal number: `[+-]? digits [('.' | ',') digits] ([eE] [+-]? digits)?` with at least one
// digit in the mantissa (".5" and "5." are accepted), surrounded by optional spaces and tabs. A
// ',' is a decimal point, so "0,5" is 0.5 in any locale. Correctly rounded when the significant
// digits fit 2^53 and the decimal exponent is within +-22 (one exact multiply or divide);
// otherwise at most 1 ulp off. nullopt for anything else, or a result that is not finite ("1e400",
// "nan", "inf"). A result below the smallest subnormal is 0; -0 is 0. `point` is one more decimal
// point: the region's, for text that a person typed (never for a file or a property's text).
inline std::optional<double> parseDecimal(std::string_view s, std::string_view point = {}) {
    auto space = [](char c) { return c == ' ' || c == '\t'; };
    while (!s.empty() && space(s.front())) s.remove_prefix(1);
    while (!s.empty() && space(s.back())) s.remove_suffix(1);
    std::size_t i = 0;
    bool negative = false;
    if (i < s.size() && (s[i] == '+' || s[i] == '-')) negative = s[i++] == '-';
    const std::size_t intStart = i;
    while (i < s.size() && num::isDigit(s[i])) ++i;
    const std::string_view intDigits = s.substr(intStart, i - intStart);
    std::string_view fracDigits;
    if (const std::size_t n = num::pointAt(s, i, point); n > 0) {
        const std::size_t fracStart = i += n;
        while (i < s.size() && num::isDigit(s[i])) ++i;
        fracDigits = s.substr(fracStart, i - fracStart);
    }
    if (intDigits.empty() && fracDigits.empty()) return std::nullopt;
    long long exp10 = 0;
    if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
        ++i;
        bool expNegative = false;
        if (i < s.size() && (s[i] == '+' || s[i] == '-')) expNegative = s[i++] == '-';
        const std::size_t expStart = i;
        // Saturates at kExponentLimit, far past any double and any fraction a string can hold,
        // so a long fraction cannot bring a saturated exponent back into range.
        for (; i < s.size() && num::isDigit(s[i]); ++i)
            exp10 = exp10 <= (num::kExponentLimit - 9) / 10 ? exp10 * 10 + (s[i] - '0') : num::kExponentLimit;
        if (i == expStart) return std::nullopt;
        if (expNegative) exp10 = -exp10;
    }
    if (i != s.size()) return std::nullopt;
    return num::decimalToDouble(negative, intDigits, fracDigits, exp10);
}

// v as text. When |v| < 1e15: fixed notation with d decimals, where d starts at maxDecimals
// (clamped to [0, 22]) and is lowered until |v| * 10^d (as a double product) < 2^53, so no more
// than about 16 significant digits show (123456789.125 with 9 decimals keeps 7 of them). The
// digits are the exact decimal value of the double correctly rounded at d decimals, ties away
// from zero (0.125 with 2 decimals is "0.13"; 1.005 is the double 1.00499999999999989..., so
// "1" at 2 decimals), computed in integers from its mantissa and exponent. Trailing fraction
// zeros, and then the point, are trimmed when trimZeros. Otherwise `m.mmmmme+N` with 6 significant
// digits from the same integer method (the mantissa's trailing zeros trimmed when trimZeros:
// "1e+20"). -0, and a value that rounds to zero, print "0". Callers keep values finite; NaN prints
// "nan" and the infinities "inf" and "-inf".
inline std::string formatDecimal(double v, int maxDecimals, bool trimZeros = true) {
    if (std::isnan(v)) return "nan";
    if (std::isinf(v)) return v < 0 ? "-inf" : "inf";
    constexpr double kTwo53 = 9007199254740992.0;
    const double a = std::fabs(v);
    std::string out;
    if (a < 1e15) {
        int d = std::clamp(maxDecimals, 0, 22);
        while (d > 0 && !(a * kPow10d[d] < kTwo53)) --d;
        const std::uint64_t n = num::scaledRound(a, d);
        std::string digits = std::to_string(n);
        if (digits.size() < static_cast<std::size_t>(d) + 1)
            digits.insert(0, static_cast<std::size_t>(d) + 1 - digits.size(), '0');
        std::string frac = digits.substr(digits.size() - static_cast<std::size_t>(d));
        digits.resize(digits.size() - static_cast<std::size_t>(d));
        if (trimZeros)
            while (!frac.empty() && frac.back() == '0') frac.pop_back();
        if (n != 0 && v < 0) out += '-';
        out += digits;
        if (!frac.empty()) out += "." + frac;
        return out;
    }
    // 6 significant digits: round(|v| / 10^(e - 5)) for the decimal exponent e of |v|.
    int e = static_cast<int>(std::floor(std::log10(a)));
    auto mantissaAt = [a](int exp) {
        return std::round(num::div(num::DD{a, 0}, num::pow10(exp - 5)).hi);
    };
    double n = mantissaAt(e);
    if (n < 1e5) n = mantissaAt(--e);
    if (n >= 1e6) n = mantissaAt(++e);
    if (n >= 1e6) n = mantissaAt(++e);  // 999999.5 rounded up
    const std::string digits = std::to_string(static_cast<std::uint64_t>(n));
    std::string frac = digits.substr(1);
    if (trimZeros)
        while (!frac.empty() && frac.back() == '0') frac.pop_back();
    if (v < 0) out += '-';
    out += digits.substr(0, 1);
    if (!frac.empty()) out += "." + frac;
    out += "e+" + std::to_string(e);
    return out;
}

// formatDecimal's text as a person reads it: with `point`, the region's decimal separator.
inline std::string withPoint(std::string number, std::string_view point) {
    if (const std::size_t at = number.find('.'); at != std::string::npos && point != ".") number.replace(at, 1, point);
    return number;
}
inline std::string showDecimal(double v, int maxDecimals, std::string_view point) {
    return withPoint(formatDecimal(v, maxDecimals), point);
}

namespace num {

// Recursive descent over the expression grammar of evaluateExpression.
struct ExpressionParser {
    std::string_view s;
    std::size_t i = 0;
    int depth = 0;
    std::string_view point{};  // parseDecimal's

    void skipSpaces() {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
    }
    bool finite(double v) const { return std::isfinite(v); }

    std::optional<double> sum() {
        std::optional<double> l = product();
        while (l) {
            skipSpaces();
            if (i >= s.size() || (s[i] != '+' && s[i] != '-')) break;
            const char op = s[i++];
            const std::optional<double> r = product();
            if (!r) return std::nullopt;
            const double v = op == '+' ? *l + *r : *l - *r;
            if (!finite(v)) return std::nullopt;
            l = v;
        }
        return l;
    }

    std::optional<double> product() {
        std::optional<double> l = signedOperand();
        while (l) {
            skipSpaces();
            if (i >= s.size() || (s[i] != '*' && s[i] != '/')) break;
            const char op = s[i++];
            const std::optional<double> r = signedOperand();
            if (!r) return std::nullopt;
            if (op == '/' && *r == 0) return std::nullopt;
            const double v = op == '*' ? *l * *r : *l / *r;
            if (!finite(v)) return std::nullopt;
            l = v;
        }
        return l;
    }

    // At most one sign per operand: "--5" and "+-5" are refused.
    std::optional<double> signedOperand() {
        skipSpaces();
        bool negative = false;
        if (i < s.size() && (s[i] == '+' || s[i] == '-')) {
            negative = s[i++] == '-';
            skipSpaces();
        }
        const std::optional<double> v = operand();
        if (!v) return std::nullopt;
        return negative ? -*v : *v;
    }

    std::optional<double> operand() {
        if (i < s.size() && s[i] == '(') {
            if (++depth > kMaxExpressionDepth) return std::nullopt;  // before recursing
            ++i;
            const std::optional<double> v = sum();
            skipSpaces();
            if (!v || i >= s.size() || s[i] != ')') return std::nullopt;
            ++i;
            --depth;
            return v;
        }
        // A number token: digits, one optional point or comma, digits, then an exponent only
        // when digits follow it ("1e" leaves the "e" unparsed, which fails the whole).
        const std::size_t start = i;
        while (i < s.size() && isDigit(s[i])) ++i;
        i += pointAt(s, i, point);
        while (i < s.size() && isDigit(s[i])) ++i;
        if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
            std::size_t j = i + 1;
            if (j < s.size() && (s[j] == '+' || s[j] == '-')) ++j;
            if (j < s.size() && isDigit(s[j])) {
                while (j < s.size() && isDigit(s[j])) ++j;
                i = j;
            }
        }
        if (i == start) return std::nullopt;
        return parseDecimal(s.substr(start, i - start), point);
    }
};

}  // namespace num

// An arithmetic expression over parseDecimal's numbers: binary + - * / with the usual
// precedence (left to right), one optional unary + or - per operand ("-(1.5)" and "2*-3" are
// accepted, "--5" and "+-5" are not), parentheses and spaces. nullopt for anything else, for
// nesting deeper than kMaxExpressionDepth parentheses (refused before recursing further), for a
// division by zero and for a non-finite intermediate or result. `point` as for parseDecimal.
inline std::optional<double> evaluateExpression(std::string_view s, std::string_view point = {}) {
    num::ExpressionParser p{.s = s, .point = point};
    const std::optional<double> v = p.sum();
    p.skipSpaces();
    if (!v || p.i != s.size()) return std::nullopt;
    return v;
}

}  // namespace wb::detail
