#pragma once

// Small value-text formatters for accessible descriptions. They write into a string the caller
// reuses, so a description that is built again allocates nothing once the string has grown.

#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "strings_detail.hpp"
#include "widgetbox/strings.hpp"

namespace wb::detail {

// A whole number as the texts below show it (the one place that writes it).
class WholeNumber {
public:
    explicit WholeNumber(long long n) : end_(std::to_chars(digits_, digits_ + sizeof digits_, n).ptr) {}
    WholeNumber(const WholeNumber&) = delete;
    WholeNumber& operator=(const WholeNumber&) = delete;
    std::string_view text() const { return {digits_, static_cast<std::size_t>(end_ - digits_)}; }

private:
    char digits_[24];
    const char* end_;
};

// "N%".
inline void percentText(std::string& out, const Strings& strings, int percent) {
    const WholeNumber n(percent);
    StringsInto::format(out, strings, StringId::ValuePercent, {{"number", n.text()}});
}

// A text counted by {degrees}; `degrees` is not negative.
inline void degreesText(std::string& out, const Strings& strings, StringId id, long degrees) {
    const WholeNumber n(degrees);
    StringsInto::plural(out, strings, id, static_cast<std::uint64_t>(degrees), {{"degrees", n.text()}});
}

// "heading N degrees": N is `degrees` rounded and wrapped into [0, 360) (a finite heading of any
// size; a non-finite one counts as 0).
inline void headingText(std::string& out, const Strings& strings, float degrees) {
    double d = std::isfinite(degrees) ? std::fmod(static_cast<double>(degrees), 360.0) : 0.0;
    if (d < 0) d += 360.0;
    long n = std::lround(d);
    if (n >= 360) n -= 360;
    degreesText(out, strings, StringId::CompassHeading, n);
}

}  // namespace wb::detail
