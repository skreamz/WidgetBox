#include "widgetbox/date_time.hpp"

#include "date_names.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <utility>

namespace wb {

namespace {

// Day numbers count days from 1970-01-01, in 64 bits so no argument can overflow them. The
// conversions are Howard Hinnant's public-domain days_from_civil and civil_from_days.
using DayNumber = std::int64_t;

constexpr DayNumber daysFromCivil(std::int64_t y, std::int64_t m, std::int64_t d) {
    y -= m <= 2 ? 1 : 0;
    const std::int64_t era = (y >= 0 ? y : y - 399) / 400;
    const std::int64_t yoe = y - era * 400;                                  // [0, 399]
    const std::int64_t doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;  // [0, 365]
    const std::int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;          // [0, 146096]
    return era * 146097 + doe - 719468;
}

constexpr Date civilFromDays(DayNumber z) {
    z += 719468;
    const std::int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const std::int64_t doe = z - era * 146097;                                     // [0, 146096]
    const std::int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;  // [0, 399]
    const std::int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);              // [0, 365]
    const std::int64_t mp = (5 * doy + 2) / 153;                                   // [0, 11]
    const std::int64_t d = doy - (153 * mp + 2) / 5 + 1;                           // [1, 31]
    const std::int64_t m = mp < 10 ? mp + 3 : mp - 9;                              // [1, 12]
    const std::int64_t y = yoe + era * 400 + (m <= 2 ? 1 : 0);
    return Date{static_cast<int>(y), static_cast<int>(m), static_cast<int>(d)};
}

constexpr int kMinYear = 1;
constexpr int kMaxYear = 9999;

DayNumber dayNumber(const Date& d) {
    return daysFromCivil(d.year, d.month, d.day);
}

constexpr DayNumber kFirstDay = daysFromCivil(kMinYear, 1, 1);
constexpr DayNumber kLastDay = daysFromCivil(kMaxYear, 12, 31);

Date fromDayNumber(DayNumber z) {
    return civilFromDays(std::clamp(z, kFirstDay, kLastDay));
}

// The date in `year` and `month` (both 64-bit, possibly out of range), with `day` clamped to the
// month's length, then clamped to the range.
Date clampedDate(std::int64_t year, int month, int day) {
    if (year < kMinYear) return Date{kMinYear, 1, 1};
    if (year > kMaxYear) return Date{kMaxYear, 12, 31};
    const int y = static_cast<int>(year);
    return Date{y, month, std::min(day, Date::daysInMonth(y, month))};
}

DateNames& names() {
    static DateNames n;
    return n;
}

bool isDigit(char c) {
    return c >= '0' && c <= '9';
}

char asciiLower(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool startsWithNoCase(std::string_view text, std::string_view prefix) {
    if (prefix.empty() || text.size() < prefix.size()) return false;
    for (std::size_t i = 0; i < prefix.size(); ++i)
        if (asciiLower(text[i]) != asciiLower(prefix[i])) return false;
    return true;
}

// Appends `value` with at least `width` digits (value is never negative here).
void appendNumber(std::string& out, int value, int width) {
    const std::string digits = std::to_string(value);
    for (int i = static_cast<int>(digits.size()); i < width; ++i) out += '0';
    out += digits;
}

// Reads between `minDigits` and `maxDigits` digits (as many as there are) from `text` at `pos`.
std::optional<int> readNumber(std::string_view text, std::size_t& pos, int minDigits,
                              int maxDigits) {
    int value = 0;
    int count = 0;
    while (count < maxDigits && pos < text.size() && isDigit(text[pos])) {
        value = value * 10 + (text[pos] - '0');
        ++pos;
        ++count;
    }
    if (count < minDigits) return std::nullopt;
    return value;
}

// Reads the longest of `list` that starts `text` at `pos`, ignoring ASCII case; 1-based.
template <std::size_t N>
std::optional<int> readName(std::string_view text, std::size_t& pos,
                            const std::array<std::string, N>& list) {
    const std::string_view rest = text.substr(pos);
    int best = 0;
    std::size_t bestLength = 0;
    for (std::size_t i = 0; i < N; ++i) {
        if (list[i].size() > bestLength && startsWithNoCase(rest, list[i])) {
            best = static_cast<int>(i) + 1;
            bestLength = list[i].size();
        }
    }
    if (best == 0) return std::nullopt;
    pos += bestLength;
    return best;
}

enum class Token { Literal, Year, MonthName, MonthShort, Month2, Month1, Day2, Day1 };

// The token at the start of `pattern`, and its length.
std::pair<Token, std::size_t> tokenAt(std::string_view pattern) {
    if (pattern.starts_with("YYYY")) return {Token::Year, 4};
    if (pattern.starts_with("MMMM")) return {Token::MonthName, 4};
    if (pattern.starts_with("MMM")) return {Token::MonthShort, 3};
    if (pattern.starts_with("MM")) return {Token::Month2, 2};
    if (pattern.starts_with("M")) return {Token::Month1, 1};
    if (pattern.starts_with("DD")) return {Token::Day2, 2};
    if (pattern.starts_with("D")) return {Token::Day1, 1};
    return {Token::Literal, 1};
}

// Whether the pattern writes a day, so that a full month name stands inside a date.
bool hasDay(std::string_view pattern) {
    for (std::size_t i = 0; i < pattern.size();) {
        const auto [token, length] = tokenAt(pattern.substr(i));
        if (token == Token::Day1 || token == Token::Day2) return true;
        i += length;
    }
    return false;
}

// Reads a full month name in either of its forms, the longest that matches.
std::optional<int> readMonth(std::string_view text, std::size_t& pos, const DateNames& n) {
    std::size_t aloneEnd = pos, inDateEnd = pos;
    const std::optional<int> alone = readName(text, aloneEnd, n.months);
    const std::optional<int> inDate = readName(text, inDateEnd, n.monthsInDate);
    const bool second = inDateEnd > aloneEnd;
    pos = second ? inDateEnd : aloneEnd;
    return second ? inDate : alone;
}

// Converts std::tm to local time, false on failure.
bool localNow(std::tm& out) {
    const std::time_t t = std::time(nullptr);
    if (t == static_cast<std::time_t>(-1)) return false;
#if defined(_WIN32)
    return localtime_s(&out, &t) == 0;
#else
    return localtime_r(&t, &out) != nullptr;
#endif
}

}  // namespace

bool Date::isLeap(int y) {
    return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
}

int Date::daysInMonth(int y, int m) {
    static constexpr std::array<int, 12> kDays{31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m < 1 || m > 12) return 0;
    if (m == 2 && isLeap(y)) return 29;
    return kDays[static_cast<std::size_t>(m - 1)];
}

bool Date::valid() const {
    return year >= kMinYear && year <= kMaxYear && month >= 1 && month <= 12 && day >= 1 &&
           day <= daysInMonth(year, month);
}

int Date::weekday() const {
    if (!valid()) return -1;
    // 1970-01-01 was a Thursday (3); day numbers in range are > -719163, so +7 * 10^6 keeps the
    // sum positive.
    return static_cast<int>((dayNumber(*this) + 3 + 7 * 1000000) % 7);
}

Date Date::addDays(int days) const {
    if (!valid()) return *this;
    return fromDayNumber(dayNumber(*this) + days);
}

Date Date::addMonths(int months) const {
    if (!valid()) return *this;
    const std::int64_t index = static_cast<std::int64_t>(year) * 12 + (month - 1) + months;
    // Floor division: a negative index (months near INT_MIN) lands in a year below 1, which
    // clampedDate maps to the first day.
    std::int64_t y = index / 12;
    std::int64_t m = index % 12;
    if (m < 0) {
        m += 12;
        --y;
    }
    return clampedDate(y, static_cast<int>(m) + 1, day);
}

Date Date::addYears(int years) const {
    if (!valid()) return *this;
    return clampedDate(static_cast<std::int64_t>(year) + years, month, day);
}

int Date::daysUntil(Date other) const {
    if (!valid() || !other.valid()) return 0;
    return static_cast<int>(dayNumber(other) - dayNumber(*this));
}

const std::string& detail::monthName(const DateNames& n, int month, bool inDate) {
    const auto i = static_cast<std::size_t>(month - 1);
    return inDate && !n.monthsInDate[i].empty() ? n.monthsInDate[i] : n.months[i];
}

std::string Date::toIso() const {
    return format("YYYY-MM-DD");
}

std::optional<Date> Date::fromIso(std::string_view text) {
    return parse(text, "YYYY-MM-DD");
}

std::string Date::format(std::string_view pattern) const {
    const DateNames& n = names();
    const bool monthOk = month >= 1 && month <= 12;
    const auto monthIndex = static_cast<std::size_t>(monthOk ? month - 1 : 0);
    std::string out;
    out.reserve(pattern.size() + 8);
    std::size_t i = 0;
    while (i < pattern.size()) {
        const auto [token, length] = tokenAt(pattern.substr(i));
        switch (token) {
            case Token::Year: appendNumber(out, std::max(year, 0), 4); break;
            case Token::MonthName:
                if (monthOk) out += detail::monthName(n, month, hasDay(pattern));
                break;
            case Token::MonthShort:
                if (monthOk) out += n.monthsShort[monthIndex];
                break;
            case Token::Month2: appendNumber(out, std::max(month, 0), 2); break;
            case Token::Month1: appendNumber(out, std::max(month, 0), 1); break;
            case Token::Day2: appendNumber(out, std::max(day, 0), 2); break;
            case Token::Day1: appendNumber(out, std::max(day, 0), 1); break;
            case Token::Literal: out += pattern[i]; break;
        }
        i += length;
    }
    return out;
}

std::optional<Date> Date::parse(std::string_view text, std::string_view pattern) {
    const DateNames& n = names();
    std::optional<int> y, m, d;
    std::size_t pos = 0;
    std::size_t i = 0;
    while (i < pattern.size()) {
        const auto [token, length] = tokenAt(pattern.substr(i));
        if (token == Token::Literal) {
            if (pos >= text.size() || text[pos] != pattern[i]) return std::nullopt;
            ++pos;
        } else {
            std::optional<int> value;
            switch (token) {
                case Token::Year: value = readNumber(text, pos, 4, 4); break;
                case Token::MonthName: value = readMonth(text, pos, n); break;
                case Token::MonthShort: value = readName(text, pos, n.monthsShort); break;
                case Token::Month2:
                case Token::Day2: value = readNumber(text, pos, 2, 2); break;
                case Token::Month1:
                case Token::Day1: value = readNumber(text, pos, 1, 2); break;
                case Token::Literal: break;
            }
            if (!value) return std::nullopt;
            std::optional<int>& field = token == Token::Year                          ? y
                                        : token == Token::Day2 || token == Token::Day1 ? d
                                                                                       : m;
            if (field) return std::nullopt;  // the pattern gives this field twice
            field = value;
        }
        i += length;
    }
    if (pos != text.size() || !y || !m || !d) return std::nullopt;
    const Date result{*y, *m, *d};
    if (!result.valid()) return std::nullopt;
    return result;
}

Date Date::today() {
    std::tm tm{};
    if (!localNow(tm)) return Date{};
    const Date result{tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday};
    return result.valid() ? result : Date{};
}

bool TimeOfDay::valid() const {
    return hour >= 0 && hour <= 23 && minute >= 0 && minute <= 59 && second >= 0 && second <= 59;
}

std::string TimeOfDay::toIso() const {
    std::string out;
    out.reserve(8);
    appendNumber(out, std::max(hour, 0), 2);
    out += ':';
    appendNumber(out, std::max(minute, 0), 2);
    out += ':';
    appendNumber(out, std::max(second, 0), 2);
    return out;
}

std::optional<TimeOfDay> TimeOfDay::fromIso(std::string_view text) {
    if (text.size() != 5 && text.size() != 8) return std::nullopt;
    std::size_t pos = 0;
    TimeOfDay t;
    const std::optional<int> h = readNumber(text, pos, 2, 2);
    if (!h || pos >= text.size() || text[pos++] != ':') return std::nullopt;
    const std::optional<int> m = readNumber(text, pos, 2, 2);
    if (!m) return std::nullopt;
    t.hour = *h;
    t.minute = *m;
    if (text.size() == 8) {
        if (text[pos++] != ':') return std::nullopt;
        const std::optional<int> s = readNumber(text, pos, 2, 2);
        if (!s) return std::nullopt;
        t.second = *s;
    }
    if (!t.valid()) return std::nullopt;
    return t;
}

TimeOfDay TimeOfDay::addSeconds(int seconds) const {
    if (!valid()) return *this;
    constexpr std::int64_t kDay = 24 * 60 * 60;
    std::int64_t total = static_cast<std::int64_t>(hour) * 3600 + minute * 60 + second + seconds;
    total %= kDay;
    if (total < 0) total += kDay;
    return TimeOfDay{static_cast<int>(total / 3600), static_cast<int>(total / 60 % 60),
                     static_cast<int>(total % 60)};
}

namespace {

enum class TimeToken { Literal, Hour24x2, Hour24, Hour12x2, Hour12, Minute, Second, AmPm };

// The time token at the start of `pattern`, and its length.
std::pair<TimeToken, std::size_t> timeTokenAt(std::string_view pattern) {
    if (pattern.starts_with("HH")) return {TimeToken::Hour24x2, 2};
    if (pattern.starts_with("H")) return {TimeToken::Hour24, 1};
    if (pattern.starts_with("hh")) return {TimeToken::Hour12x2, 2};
    if (pattern.starts_with("h")) return {TimeToken::Hour12, 1};
    if (pattern.starts_with("mm")) return {TimeToken::Minute, 2};
    if (pattern.starts_with("ss")) return {TimeToken::Second, 2};
    if (pattern.starts_with("A")) return {TimeToken::AmPm, 1};
    return {TimeToken::Literal, 1};
}

}  // namespace

std::string TimeOfDay::format(std::string_view pattern) const {
    const DateNames& n = names();
    const int h = std::max(hour, 0);
    const int h12 = h % 12 == 0 ? 12 : h % 12;
    std::string out;
    out.reserve(pattern.size() + 8);
    std::size_t i = 0;
    while (i < pattern.size()) {
        const auto [token, length] = timeTokenAt(pattern.substr(i));
        switch (token) {
            case TimeToken::Hour24x2: appendNumber(out, h, 2); break;
            case TimeToken::Hour24: appendNumber(out, h, 1); break;
            case TimeToken::Hour12x2: appendNumber(out, h12, 2); break;
            case TimeToken::Hour12: appendNumber(out, h12, 1); break;
            case TimeToken::Minute: appendNumber(out, std::max(minute, 0), 2); break;
            case TimeToken::Second: appendNumber(out, std::max(second, 0), 2); break;
            case TimeToken::AmPm: out += n.amPm[h < 12 ? 0 : 1]; break;
            case TimeToken::Literal: out += pattern[i]; break;
        }
        i += length;
    }
    return out;
}

std::optional<TimeOfDay> TimeOfDay::parse(std::string_view text, std::string_view pattern) {
    const DateNames& n = names();
    std::optional<int> h24, h12, m, s, pm;
    std::size_t pos = 0;
    std::size_t i = 0;
    while (i < pattern.size()) {
        const auto [token, length] = timeTokenAt(pattern.substr(i));
        if (token == TimeToken::Literal) {
            if (pos >= text.size() || text[pos] != pattern[i]) return std::nullopt;
            ++pos;
            i += length;
            continue;
        }
        std::optional<int> value;
        std::optional<int>* field = nullptr;
        switch (token) {
            case TimeToken::Hour24x2: value = readNumber(text, pos, 2, 2); field = &h24; break;
            case TimeToken::Hour24: value = readNumber(text, pos, 1, 2); field = &h24; break;
            case TimeToken::Hour12x2: value = readNumber(text, pos, 2, 2); field = &h12; break;
            case TimeToken::Hour12: value = readNumber(text, pos, 1, 2); field = &h12; break;
            case TimeToken::Minute: value = readNumber(text, pos, 2, 2); field = &m; break;
            case TimeToken::Second: value = readNumber(text, pos, 2, 2); field = &s; break;
            case TimeToken::AmPm:
                value = readName(text, pos, n.amPm);  // 1 AM, 2 PM
                field = &pm;
                break;
            case TimeToken::Literal: break;
        }
        if (!value || !field) return std::nullopt;
        // The pattern gives this field twice (both hour kinds count as one field).
        if (*field || (field == &h24 && h12) || (field == &h12 && h24)) return std::nullopt;
        *field = value;
        i += length;
    }
    if (pos != text.size()) return std::nullopt;
    // A 12-hour hour needs AM or PM, and AM or PM needs a 12-hour hour.
    if (h12.has_value() != pm.has_value()) return std::nullopt;
    TimeOfDay t{0, m.value_or(0), s.value_or(0)};
    if (h24) {
        t.hour = *h24;
    } else if (h12) {
        if (*h12 < 1 || *h12 > 12) return std::nullopt;
        t.hour = *h12 % 12 + (*pm == 2 ? 12 : 0);
    } else {
        return std::nullopt;  // no hour
    }
    if (!t.valid()) return std::nullopt;
    return t;
}

TimeOfDay TimeOfDay::now() {
    std::tm tm{};
    if (!localNow(tm)) return TimeOfDay{};
    // tm_sec may be 60 in a leap second.
    const TimeOfDay result{tm.tm_hour, tm.tm_min, std::min(tm.tm_sec, 59)};
    return result.valid() ? result : TimeOfDay{};
}

const DateNames& dateNames() {
    return names();
}

void setDateNames(DateNames n) {
    names() = std::move(n);
}

}  // namespace wb
