#pragma once

#include <array>
#include <compare>
#include <optional>
#include <string>
#include <string_view>

namespace wb {

/// @addtogroup values
/// @{

/// A calendar date in the proleptic Gregorian calendar (the Gregorian rules carried back before
/// 1582), with no time zone. A plain value: any field values may be stored, and valid() says
/// whether they name a real day in years 1 to 9999.
///
/// Arithmetic on an invalid date returns it unchanged (addDays, addMonths, addYears) or 0
/// (daysUntil), and weekday() returns -1. A result past either end of the range is clamped to
/// 0001-01-01 or 9999-12-31. Nothing here overflows, whatever the argument.
///
/// Comparison is by year, then month, then day.
struct Date {
    int year = 1970;  ///< The year, 1 to 9999 when valid.
    int month = 1;    ///< The month, 1 (January) to 12.
    int day = 1;      ///< The day of the month, 1 to daysInMonth(year, month).

    /// Whether the year is 1 to 9999 and the month and day name a day of it.
    bool valid() const;
    /// The days in `month` (1 to 12) of `year`: 28 to 31, or 0 for a month outside 1 to 12.
    static int daysInMonth(int year, int month);
    /// Whether `year` is a Gregorian leap year: divisible by 4, and not by 100 unless by 400.
    static bool isLeap(int year);

    /// The day of the week: 0 = Monday ... 6 = Sunday; -1 for an invalid date.
    int weekday() const;
    /// The date `days` later (earlier when negative), clamped to the range.
    Date addDays(int days) const;
    /// The same day `months` later (earlier when negative), clamped to the length of the month it
    /// lands in (January 31 + 1 month is February 28, or 29 in a leap year), then to the range.
    Date addMonths(int months) const;
    /// The same day `years` later (earlier when negative); February 29 becomes February 28 in a
    /// year that is not leap. Clamped to the range.
    Date addYears(int years) const;
    /// The days from this date to `other`: negative when `other` is earlier, 0 when either is
    /// invalid.
    int daysUntil(Date other) const;

    /// ISO 8601 text, "YYYY-MM-DD", the year with four digits.
    std::string toIso() const;
    /// The date from exactly "YYYY-MM-DD" (four, two and two digits); nullopt for any other text
    /// or an invalid date.
    static std::optional<Date> fromIso(std::string_view text);

    /// The date as text by `pattern`. Tokens, matched longest first: YYYY (the four-digit year),
    /// MMMM (the month's full name), MMM (its short name), MM (two-digit month), M (month without
    /// a leading zero), DD (two-digit day) and D (day without a leading zero). Names come from
    /// dateNames(): with a day in the pattern, MMMM is DateNames::monthsInDate's name if it has
    /// one. Every other character, including a single Y, is copied as it is. An invalid date's
    /// fields are written as they are, a negative one as 0, with no name for a month outside 1 to
    /// 12.
    std::string format(std::string_view pattern) const;
    /// The date from `text` laid out by `pattern`, with format's tokens; the whole text must
    /// match. YYYY takes exactly four digits, MM and DD exactly two, M and D one or two. MMMM and
    /// MMM take a full (months or monthsInDate) or short name from dateNames(), ignoring ASCII
    /// case (the longest that matches). Every other pattern character must appear in the text as it is. nullopt when
    /// the text does not match, has text left over, the pattern lacks the year, month or day or
    /// gives one of them twice (as "MMMM MM" or "D DD"), or the date is invalid.
    static std::optional<Date> parse(std::string_view text, std::string_view pattern);

    /// Compares by year, then month, then day.
    auto operator<=>(const Date&) const = default;

    /// Today's date in the local time zone (the C library's localtime), or 1970-01-01 if the
    /// clock cannot be read.
    static Date today();
};

/// A time of day on a 24-hour clock, with no date or time zone. A plain value: valid() says
/// whether the fields are in range. Comparison is by hour, then minute, then second.
struct TimeOfDay {
    int hour = 0;    ///< The hour, 0 to 23 when valid.
    int minute = 0;  ///< The minute, 0 to 59.
    int second = 0;  ///< The second, 0 to 59 (no leap seconds).

    /// Whether the hour is 0 to 23 and the minute and second 0 to 59.
    bool valid() const;
    /// ISO 8601 text, "HH:MM:SS", always with seconds.
    std::string toIso() const;
    /// The time from exactly "HH:MM" or "HH:MM:SS" (two digits each); nullopt for any other text
    /// or an out-of-range field.
    static std::optional<TimeOfDay> fromIso(std::string_view text);
    /// The time `seconds` later (earlier when negative), wrapping around midnight. An invalid
    /// time comes back unchanged.
    TimeOfDay addSeconds(int seconds) const;

    /// The time as text by `pattern`. Tokens, matched longest first: HH (the hour 00 to 23, two
    /// digits), H (0 to 23, no leading zero), hh (the 12-hour hour 01 to 12, two digits), h (1 to
    /// 12), mm (the minute, two digits), ss (the second, two digits) and A (the AM or PM name
    /// from dateNames().amPm: AM for hours 0 to 11). On the 12-hour clock midnight is 12 AM and
    /// noon 12 PM. Every other character, including a single m or s, is copied as it is. An
    /// invalid time's fields are written as they are, a negative one as 0.
    std::string format(std::string_view pattern) const;
    /// The time from `text` laid out by `pattern`, with format's tokens; the whole text must
    /// match. HH, hh, mm and ss take exactly two digits, H and h one or two. A takes the AM or PM
    /// name from dateNames().amPm, ignoring ASCII case (the longer when both match). Every other
    /// pattern character must appear in the text as it is. The minute and second are 0 when the
    /// pattern has none. nullopt when the text does not match or has text left over, the
    /// pattern lacks the hour, gives a field twice (as "HH h" or "mm:mm"), has hh or h without
    /// A or A without hh or h, or a field is out of range (an hh or h outside 1 to 12).
    static std::optional<TimeOfDay> parse(std::string_view text, std::string_view pattern);

    /// Compares by hour, then minute, then second.
    auto operator<=>(const TimeOfDay&) const = default;

    /// The local time now (the C library's localtime), or 00:00:00 if the clock cannot be read.
    /// A leap second reads as 59.
    static TimeOfDay now();
};

/// Month, weekday and AM/PM names, as Date's and TimeOfDay's format and parse and the date and
/// time widgets use them. English
/// by default; an app localises them with setDateNames.
struct DateNames {
    /// Full month names, January first.
    std::array<std::string, 12> months{"January", "February", "March",     "April",
                                       "May",     "June",     "July",      "August",
                                       "September", "October", "November", "December"};
    /// Short month names, January first.
    std::array<std::string, 12> monthsShort{"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                            "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    /// Full weekday names, Monday first.
    std::array<std::string, 7> weekdays{"Monday", "Tuesday",  "Wednesday", "Thursday",
                                        "Friday", "Saturday", "Sunday"};
    /// Short weekday names, Monday first.
    std::array<std::string, 7> weekdaysShort{"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};
    /// The 12-hour clock's names, AM first: TimeOfDay::format and parse's A token, and
    /// TimeField's AM/PM segment (unless TimeField::setAmPmNames overrides them).
    std::array<std::string, 2> amPm{"AM", "PM"};
    /// Full month names as they stand in a date with a day, January first, for a language that
    /// has a form of its own there (Polish "maj", but "24 maja"). An empty one, the default, uses
    /// `months`. Date::format writes them for MMMM in a pattern with a day, the date widgets in a
    /// spoken day, and Date::parse reads both.
    std::array<std::string, 12> monthsInDate{};
};

/// The process-wide month and weekday names (English until setDateNames). UI thread only.
const DateNames& dateNames();
/// Replaces the process-wide names. Widgets that already show take them at the next
/// Context::setStrings, or setRegion with another region, so call this before it. UI thread only,
/// with no locking: call it before other threads format dates, or not at all from them. A
/// reference from dateNames() stays valid, and sees the new names.
void setDateNames(DateNames names);

/// @}

}  // namespace wb
