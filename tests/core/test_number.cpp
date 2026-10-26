// Locale-free number text (src/core/number_detail.hpp): parseDecimal, evaluateExpression and
// formatDecimal.
#include <doctest/doctest.h>

#include <bit>
#include <clocale>
#include <cmath>
#include <cstdio>
#include <random>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "number_detail.hpp"

namespace {

using wb::detail::evaluateExpression;
using wb::detail::formatDecimal;
using wb::detail::parseDecimal;

// The distance in units in the last place between two finite doubles of the same sign.
std::uint64_t ulpDistance(double a, double b) {
    const auto ia = std::bit_cast<std::int64_t>(a), ib = std::bit_cast<std::int64_t>(b);
    return ia > ib ? static_cast<std::uint64_t>(ia - ib) : static_cast<std::uint64_t>(ib - ia);
}

// Switches LC_NUMERIC to a decimal-comma locale for its lifetime and restores the previous one.
struct CommaLocale {
    std::string previous;
    bool active = false;
    CommaLocale() {
        if (const char* now = std::setlocale(LC_NUMERIC, nullptr)) previous = now;
        const char* loc = std::setlocale(LC_NUMERIC, "de_DE.UTF-8");
        if (!loc) loc = std::setlocale(LC_NUMERIC, "de_DE");
        active = loc != nullptr && std::localeconv()->decimal_point[0] == ',';
    }
    ~CommaLocale() { std::setlocale(LC_NUMERIC, previous.empty() ? "C" : previous.c_str()); }
};

}  // namespace

TEST_CASE("parseDecimal reads plain, signed, comma and exponent forms") {
    CHECK(parseDecimal("12.5") == 12.5);
    CHECK(parseDecimal(" -3 ") == -3.0);
    CHECK(parseDecimal("+7") == 7.0);
    CHECK(parseDecimal("0,5") == 0.5);
    CHECK(parseDecimal("1e3") == 1000.0);
    CHECK(parseDecimal("2.5E-2") == 0.025);
    CHECK(parseDecimal("0.1") == 0.1);
    CHECK(parseDecimal(".5") == 0.5);
    CHECK(parseDecimal("5.") == 5.0);
    CHECK(parseDecimal("0") == 0.0);
    CHECK(parseDecimal("-0") == 0.0);
    CHECK(parseDecimal("123456789.125") == 123456789.125);
    CHECK(parseDecimal("9007199254740993") == 9007199254740992.0);  // 2^53 + 1 rounds to even
    {
        CommaLocale comma;
        if (!comma.active) {
            MESSAGE("no de_DE locale installed: the decimal-comma check was skipped");
        } else {
            CHECK(parseDecimal("0.5") == 0.5);
            CHECK(parseDecimal("0,5") == 0.5);
            CHECK(evaluateExpression("1.5*2") == 3.0);
        }
    }
    CHECK(parseDecimal("0.5") == 0.5);
}

TEST_CASE("parseDecimal stays within one ulp past the exact range") {
    struct Case { std::string_view text; double literal; };
    for (const Case& c : {Case{"1e-300", 1e-300}, Case{"1.7976931348623157e308", 1.7976931348623157e308},
                          Case{"4.9e-324", 4.9e-324}, Case{"2.2250738585072014e-308", 2.2250738585072014e-308},
                          Case{"123456789012345678901234567890", 123456789012345678901234567890.0},
                          Case{"1.23456789012345678901234567890e-5", 1.23456789012345678901234567890e-5},
                          Case{"0.000000000000000000000000000001", 1e-30}, Case{"3.14159265358979323846e100", 3.14159265358979323846e100},
                          Case{"6.02214076e23", 6.02214076e23}, Case{"1e23", 1e23}, Case{"8.98846567431158e307", 8.98846567431158e307}}) {
        CAPTURE(c.text);
        const std::optional<double> got = parseDecimal(c.text);
        REQUIRE(got.has_value());
        CHECK(ulpDistance(*got, c.literal) <= 1);
        // The negated text gives the negated value.
        const std::optional<double> neg = parseDecimal("-" + std::string(c.text));
        REQUIRE(neg.has_value());
        CHECK(*neg == -*got);
    }
}

TEST_CASE("parseDecimal and evaluateExpression refuse what is not a finite number") {
    for (std::string_view s : {"", "   ", "abc", "--5", "+-5", "1e400", "-1e400", "nan", "inf", "1..2", "(1", "1/0",
                               "1e308*10", "1e", "1e+", ".", "-", "1,2,3", "1 2", "0x10", "1.5.", "5-", "*2",
                               "2**3", "()", "(1))", "1e99999999999999999999"}) {
        CAPTURE(s);
        CHECK_FALSE(parseDecimal(s).has_value());
        CHECK_FALSE(evaluateExpression(s).has_value());
    }
    CHECK_FALSE(evaluateExpression("1/(2-2)").has_value());
    CHECK_FALSE(evaluateExpression("1e300*1e300/1e300").has_value());  // a non-finite intermediate
    CHECK_FALSE(evaluateExpression("1e308+1e308").has_value());
}

TEST_CASE("evaluateExpression follows precedence and parentheses") {
    CHECK(evaluateExpression("2+3*4") == 14.0);
    CHECK(evaluateExpression("(2+3)*4") == 20.0);
    CHECK(evaluateExpression("-(1.5)") == -1.5);
    CHECK(evaluateExpression("10/4") == 2.5);
    CHECK(evaluateExpression("2*-3") == -6.0);
    CHECK(evaluateExpression(" 7 ") == 7.0);
    CHECK(evaluateExpression("8-2-1") == 5.0);
    CHECK(evaluateExpression("16/4/2") == 2.0);
    CHECK(evaluateExpression("+4 - -2") == 6.0);
    CHECK(evaluateExpression("0,5*4") == 2.0);
    CHECK(evaluateExpression("1e3/2.5E1") == 40.0);
    CHECK(evaluateExpression("2 * ( 3 + 4 ) - 1") == 13.0);
}

TEST_CASE("an expression nested past 64 levels is refused") {
    auto nested = [](std::size_t n) { return std::string(n, '(') + "1" + std::string(n, ')'); };
    CHECK(wb::detail::kMaxExpressionDepth == 64);
    CHECK(evaluateExpression(nested(64)) == 1.0);
    CHECK_FALSE(evaluateExpression(nested(65)).has_value());
    // Refused at level 65, never recursing 10 000 deep (ASan's stack would catch it otherwise).
    CHECK_FALSE(evaluateExpression(nested(10000)).has_value());
    CHECK_FALSE(evaluateExpression(std::string(10000, '-') + "1").has_value());
    CHECK(evaluateExpression("-(" + nested(63) + ")") == -1.0);
}

TEST_CASE("formatDecimal writes fixed and exponent forms locale-free") {
    auto all = [] {
        CHECK(formatDecimal(1.5, 3) == "1.5");
        CHECK(formatDecimal(2, 3) == "2");
        CHECK(formatDecimal(-0.0, 2) == "0");
        CHECK(formatDecimal(-0.0001, 2) == "0");
        CHECK(formatDecimal(-2.5, 1) == "-2.5");
        CHECK(formatDecimal(0.125, 2) == "0.13");
        CHECK(formatDecimal(1e20, 3) == "1e+20");
        CHECK(formatDecimal(123456.0, 0) == "123456");
        CHECK(formatDecimal(1e14, 9) == "100000000000000");
        CHECK(formatDecimal(123456789.125, 9) == "123456789.125");
        CHECK(formatDecimal(1e12, 9) == "1000000000000");
        CHECK(formatDecimal(-1e12, 9) == "-1000000000000");
        CHECK(formatDecimal(1e300, 9) == "1e+300");
        CHECK(formatDecimal(-1e300, 9) == "-1e+300");
        CHECK(formatDecimal(1e15, 3) == "1e+15");
        CHECK(formatDecimal(123456789012345678.0, 3) == "1.23457e+17");
        CHECK(formatDecimal(9007199254740992.0, 0) == "9.0072e+15");
        CHECK(formatDecimal(std::numeric_limits<double>::max(), 9) == "1.79769e+308");
        CHECK(formatDecimal(999999999999999.9, 0) == "1000000000000000");
        CHECK(formatDecimal(0.1 + 0.2, 9) == "0.3");
        CHECK(formatDecimal(1.5, 3, false) == "1.500");
        CHECK(formatDecimal(2, 2, false) == "2.00");
        CHECK(formatDecimal(1e20, 3, false) == "1.00000e+20");
        CHECK(formatDecimal(1e-20, 9) == "0");
        CHECK(formatDecimal(0.000123, 9) == "0.000123");
        CHECK(formatDecimal(5, -3) == "5");    // decimals below 0 count as 0
        CHECK(formatDecimal(0.5, 40) == "0.5");  // decimals above 22 count as 22
        // Never passed by callers, but defined: no undefined behaviour.
        CHECK(formatDecimal(std::numeric_limits<double>::quiet_NaN(), 3) == "nan");
        CHECK(formatDecimal(std::numeric_limits<double>::infinity(), 3) == "inf");
        CHECK(formatDecimal(-std::numeric_limits<double>::infinity(), 9) == "-inf");
    };
    all();
    CommaLocale comma;
    if (!comma.active) {
        MESSAGE("no de_DE locale installed: the decimal-comma check was skipped");
        return;
    }
    all();
}

TEST_CASE("formatDecimal output parses back to the value it shows") {
    for (double v : {0.1, 1.0 / 3, 2.0 / 3, 1234.5678, -98765.4321, 1e-9, 5e14 + 0.5, 1e14 + 0.1}) {
        CAPTURE(v);
        const std::string s = formatDecimal(v, 9);
        const std::optional<double> back = parseDecimal(s);
        REQUIRE(back.has_value());
        CHECK(std::abs(*back - v) <= std::max(1e-9, std::abs(v) * 1e-15));
    }
}

namespace {

// The expected fixed form of |v| < 1e15 at d decimals (no trimming): the exact decimal expansion
// of the double (snprintf, in the test only: the library never calls it), rounded half away from
// zero at d decimals.
std::string exactFixed(double v, int d) {
    std::vector<char> buf(1200);
    std::snprintf(buf.data(), buf.size(), "%.1100f", std::abs(v));
    const std::string s(buf.data());
    const std::size_t dot = s.find('.');
    std::string kept = s.substr(0, dot) + s.substr(dot + 1, static_cast<std::size_t>(d));
    if (s[dot + 1 + static_cast<std::size_t>(d)] >= '5') {
        int i = static_cast<int>(kept.size()) - 1;
        for (; i >= 0 && kept[static_cast<std::size_t>(i)] == '9'; --i) kept[static_cast<std::size_t>(i)] = '0';
        if (i < 0) kept.insert(0, "1");
        else ++kept[static_cast<std::size_t>(i)];
    }
    while (kept.size() < static_cast<std::size_t>(d) + 1) kept.insert(0, "0");
    std::string out = kept.substr(0, kept.size() - static_cast<std::size_t>(d));
    if (d > 0) out += "." + kept.substr(kept.size() - static_cast<std::size_t>(d));
    const bool zero = out.find_first_not_of("0.") == std::string::npos;
    return (v < 0 && !zero ? "-" : "") + out;
}

// The decimals formatDecimal uses: maxDecimals lowered until |v| * 10^d < 2^53.
int usedDecimals(double v, int maxDecimals) {
    int d = maxDecimals;
    while (d > 0 && !(std::abs(v) * wb::detail::kPow10d[d] < 9007199254740992.0)) --d;
    return d;
}

}  // namespace

TEST_CASE("formatDecimal rounds the exact value half away from zero") {
    CHECK(formatDecimal(-4812856051.8828125, 6) == "-4812856051.882813");
    CHECK(formatDecimal(18522662.681152344, 8) == "18522662.68115234");
    CHECK(formatDecimal(0.125, 2) == "0.13");
    CHECK(formatDecimal(2.5, 0) == "3");
    CHECK(formatDecimal(-2.5, 0) == "-3");
    CHECK(formatDecimal(1.005, 2) == "1");  // the double is 1.00499999999999989...
    std::mt19937_64 rng(12345);
    int checked = 0, misrounded = 0;
    for (int it = 0; it < 200000; ++it) {
        double v;
        if (it % 3 == 0) {
            v = std::ldexp(static_cast<double>(rng() % 1000000000000ULL), -static_cast<int>(rng() % 40));
        } else {
            v = std::bit_cast<double>(static_cast<std::uint64_t>(rng()));
            if (!std::isfinite(v) || !(std::abs(v) < 1e15)) v = std::ldexp(static_cast<double>(rng() % (1ULL << 53)), -static_cast<int>(rng() % 60));
        }
        if (!(std::abs(v) < 1e15)) continue;  // the exponent form
        if (rng() % 2) v = -v;
        const int d = static_cast<int>(rng() % 10);
        const std::string want = exactFixed(v, usedDecimals(v, d));
        const std::string got = formatDecimal(v, d, false);
        ++checked;
        if (got != want) {
            if (++misrounded <= 5) MESSAGE(v, " at ", d, ": got ", got, ", want ", want);
        }
    }
    CHECK(checked > 150000);
    CHECK(misrounded == 0);
}

TEST_CASE("a long fraction cannot beat the exponent saturation") {
    // 20 000 001 fraction digits and an exponent of 99 999 999: the true value is 1e79999998.
    const std::string huge = "0." + std::string(20000000, '0') + "1e99999999";
    CHECK_FALSE(parseDecimal(huge).has_value());
    // A fraction the exponent exactly cancels.
    const std::string one = "0." + std::string(1999999, '0') + "1e2000000";
    CHECK(parseDecimal(one) == 1.0);
    CHECK(parseDecimal("1e999999999999999999999999") == std::nullopt);
    CHECK(parseDecimal("1e-999999999999999999999999") == 0.0);
}
