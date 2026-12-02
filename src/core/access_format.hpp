#pragma once

// Small value-text formatters for accessible descriptions. They write into a string the caller
// reuses, so a description that is built again allocates nothing once the string has grown.

#include <charconv>
#include <cmath>
#include <string>

namespace wb::detail {

// "heading N degrees": N is `degrees` rounded and wrapped into [0, 360) (a finite heading of any
// size; a non-finite one counts as 0).
inline void headingText(std::string& out, float degrees) {
    double d = std::isfinite(degrees) ? std::fmod(static_cast<double>(degrees), 360.0) : 0.0;
    if (d < 0) d += 360.0;
    long n = std::lround(d);
    if (n >= 360) n -= 360;
    char digits[8];
    const auto r = std::to_chars(digits, digits + sizeof digits, n);
    out.assign("heading ");
    out.append(digits, r.ptr);
    out.append(" degrees");
}

}  // namespace wb::detail
