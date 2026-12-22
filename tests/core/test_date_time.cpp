// wb::Date, wb::TimeOfDay and the process-wide DateNames (gap batch 7).
#include <doctest/doctest.h>

#include <optional>
#include <string>

#include "widgetbox/date_time.hpp"

namespace {

wb::Date ymd(int y, int m, int d) {
    return wb::Date{y, m, d};
}

// Restores the English names when a test that changed them ends, even on a failed check.
struct NamesGuard {
    wb::DateNames saved = wb::dateNames();
    NamesGuard() = default;
    NamesGuard(const NamesGuard&) = delete;
    NamesGuard& operator=(const NamesGuard&) = delete;
    ~NamesGuard() { wb::setDateNames(saved); }
};

}  // namespace

TEST_CASE("Date: default, validity and leap years") {
    CHECK(wb::Date{} == ymd(1970, 1, 1));
    CHECK(wb::Date{}.valid());

    CHECK(wb::Date::isLeap(2000));
    CHECK(wb::Date::isLeap(2024));
    CHECK_FALSE(wb::Date::isLeap(1900));
    CHECK_FALSE(wb::Date::isLeap(2026));

    CHECK(wb::Date::daysInMonth(2026, 2) == 28);
    CHECK(wb::Date::daysInMonth(2024, 2) == 29);
    CHECK(wb::Date::daysInMonth(2026, 4) == 30);
    CHECK(wb::Date::daysInMonth(2026, 12) == 31);
    CHECK(wb::Date::daysInMonth(2026, 0) == 0);
    CHECK(wb::Date::daysInMonth(2026, 13) == 0);

    CHECK(ymd(1, 1, 1).valid());
    CHECK(ymd(9999, 12, 31).valid());
    CHECK_FALSE(ymd(0, 12, 31).valid());
    CHECK_FALSE(ymd(10000, 1, 1).valid());
    CHECK_FALSE(ymd(-5, 1, 1).valid());
    CHECK_FALSE(ymd(2026, 2, 29).valid());
    CHECK(ymd(2024, 2, 29).valid());
    CHECK_FALSE(ymd(2026, 2, 30).valid());
    CHECK_FALSE(ymd(2026, 13, 1).valid());
    CHECK_FALSE(ymd(2026, 0, 1).valid());
    CHECK_FALSE(ymd(2026, 1, 0).valid());
    CHECK_FALSE(ymd(2026, 4, 31).valid());
}

TEST_CASE("Date: comparison") {
    CHECK(ymd(2026, 1, 31) < ymd(2026, 2, 1));
    CHECK(ymd(2025, 12, 31) < ymd(2026, 1, 1));
    CHECK(ymd(2026, 3, 5) > ymd(2026, 3, 4));
    CHECK(ymd(2026, 3, 5) == ymd(2026, 3, 5));
    CHECK(ymd(2026, 3, 5) != ymd(2026, 3, 6));
}

TEST_CASE("Date: weekday of known dates") {
    CHECK(ymd(2000, 1, 1).weekday() == 5);    // Saturday
    CHECK(ymd(2026, 12, 22).weekday() == 1);  // Tuesday
    CHECK(ymd(1970, 1, 1).weekday() == 3);    // Thursday
    CHECK(ymd(1, 1, 1).weekday() == 0);       // Monday, proleptic Gregorian
    CHECK(ymd(9999, 12, 31).weekday() == 4);  // Friday
    CHECK(ymd(2024, 2, 29).weekday() == 3);   // Thursday
    CHECK(ymd(2026, 2, 30).weekday() == -1);
    CHECK(ymd(0, 1, 1).weekday() == -1);
}

TEST_CASE("Date: addDays and daysUntil") {
    CHECK(ymd(2026, 12, 22).addDays(10) == ymd(2027, 1, 1));
    CHECK(ymd(2027, 1, 1).addDays(-10) == ymd(2026, 12, 22));
    CHECK(ymd(2024, 2, 28).addDays(1) == ymd(2024, 2, 29));
    CHECK(ymd(2026, 2, 28).addDays(1) == ymd(2026, 3, 1));
    CHECK(ymd(2026, 5, 5).addDays(0) == ymd(2026, 5, 5));

    CHECK(ymd(2000, 1, 1).daysUntil(ymd(2026, 12, 22)) == 9852);
    CHECK(ymd(2026, 12, 22).daysUntil(ymd(2000, 1, 1)) == -9852);
    CHECK(ymd(1, 1, 1).daysUntil(ymd(9999, 12, 31)) == 3652058);
    CHECK(ymd(2026, 1, 1).daysUntil(ymd(2026, 1, 1)) == 0);

    // The whole range in one step, both ways, and beyond it clamps.
    CHECK(ymd(1, 1, 1).addDays(3652058) == ymd(9999, 12, 31));
    CHECK(ymd(9999, 12, 31).addDays(-3652058) == ymd(1, 1, 1));
    CHECK(ymd(9999, 12, 30).addDays(5) == ymd(9999, 12, 31));
    CHECK(ymd(1, 1, 2).addDays(-5) == ymd(1, 1, 1));
    CHECK(ymd(5000, 6, 15).addDays(2147483647) == ymd(9999, 12, 31));
    CHECK(ymd(5000, 6, 15).addDays(-2147483647 - 1) == ymd(1, 1, 1));

    // Invalid dates.
    CHECK(ymd(2026, 2, 30).addDays(1) == ymd(2026, 2, 30));
    CHECK(ymd(2026, 2, 30).daysUntil(ymd(2026, 3, 1)) == 0);
    CHECK(ymd(2026, 3, 1).daysUntil(ymd(0, 1, 1)) == 0);
}

TEST_CASE("Date: addMonths and addYears clamp the day") {
    CHECK(ymd(2026, 1, 31).addMonths(1) == ymd(2026, 2, 28));
    CHECK(ymd(2024, 1, 31).addMonths(1) == ymd(2024, 2, 29));
    CHECK(ymd(2026, 3, 31).addMonths(1) == ymd(2026, 4, 30));
    CHECK(ymd(2026, 3, 31).addMonths(-1) == ymd(2026, 2, 28));
    CHECK(ymd(2026, 11, 15).addMonths(2) == ymd(2027, 1, 15));
    CHECK(ymd(2026, 1, 15).addMonths(-1) == ymd(2025, 12, 15));
    CHECK(ymd(2026, 1, 15).addMonths(-13) == ymd(2024, 12, 15));
    CHECK(ymd(2026, 1, 15).addMonths(24) == ymd(2028, 1, 15));

    CHECK(ymd(2024, 2, 29).addYears(1) == ymd(2025, 2, 28));
    CHECK(ymd(2024, 2, 29).addYears(4) == ymd(2028, 2, 29));
    CHECK(ymd(2024, 2, 29).addYears(-1) == ymd(2023, 2, 28));
    CHECK(ymd(2026, 6, 1).addYears(-25) == ymd(2001, 6, 1));

    // Out of range clamps to the ends.
    CHECK(ymd(9999, 11, 30).addMonths(2) == ymd(9999, 12, 31));
    CHECK(ymd(1, 2, 1).addMonths(-3) == ymd(1, 1, 1));
    CHECK(ymd(9990, 1, 1).addYears(20) == ymd(9999, 12, 31));
    CHECK(ymd(5, 1, 1).addYears(-10) == ymd(1, 1, 1));
    CHECK(ymd(5000, 1, 1).addMonths(2147483647) == ymd(9999, 12, 31));
    CHECK(ymd(5000, 1, 1).addMonths(-2147483647 - 1) == ymd(1, 1, 1));
    CHECK(ymd(5000, 1, 1).addYears(2147483647) == ymd(9999, 12, 31));
    CHECK(ymd(5000, 1, 1).addYears(-2147483647 - 1) == ymd(1, 1, 1));

    // Invalid dates come back unchanged.
    CHECK(ymd(2026, 13, 1).addMonths(1) == ymd(2026, 13, 1));
    CHECK(ymd(0, 1, 1).addYears(1) == ymd(0, 1, 1));
}

TEST_CASE("Date: ISO text") {
    CHECK(ymd(2026, 12, 22).toIso() == "2026-12-22");
    CHECK(ymd(1, 2, 3).toIso() == "0001-02-03");
    CHECK(wb::Date::fromIso("2026-12-22") == ymd(2026, 12, 22));
    CHECK(wb::Date::fromIso("2024-02-29") == ymd(2024, 2, 29));

    CHECK_FALSE(wb::Date::fromIso("2026-02-30"));
    CHECK_FALSE(wb::Date::fromIso("2026-13-01"));
    CHECK_FALSE(wb::Date::fromIso("2026-00-10"));
    CHECK_FALSE(wb::Date::fromIso("0000-01-01"));
    CHECK_FALSE(wb::Date::fromIso("2026-1-01"));
    CHECK_FALSE(wb::Date::fromIso("26-01-01"));
    CHECK_FALSE(wb::Date::fromIso("2026-01-01x"));
    CHECK_FALSE(wb::Date::fromIso("2026/01/01"));
    CHECK_FALSE(wb::Date::fromIso(""));
    CHECK_FALSE(wb::Date::fromIso("+026-01-01"));
    CHECK_FALSE(wb::Date::fromIso("2026-01- 1"));

    // A round trip over the whole range at a stride, which also checks addDays day by day.
    wb::Date d = ymd(1, 1, 1);
    int steps = 0;
    while (d <= ymd(9999, 9, 1)) {  // the last step still lands inside the range
        const std::string iso = d.toIso();
        const std::optional<wb::Date> back = wb::Date::fromIso(iso);
        REQUIRE(back);
        CHECK(*back == d);
        const wb::Date next = d.addDays(97);
        CHECK(d.daysUntil(next) == 97);
        CHECK(next.weekday() == (d.weekday() + 97) % 7);
        d = next;
        ++steps;
    }
    CHECK(steps > 37000);
}

TEST_CASE("Date: format with each token") {
    const wb::Date d = ymd(2026, 3, 7);
    CHECK(d.format("YYYY-MM-DD") == "2026-03-07");
    CHECK(d.format("D/M/YYYY") == "7/3/2026");
    CHECK(d.format("DD.MM.YYYY") == "07.03.2026");
    CHECK(d.format("D MMM YYYY") == "7 Mar 2026");
    CHECK(d.format("MMMM D, YYYY") == "March 7, 2026");
    CHECK(ymd(2026, 11, 25).format("D/M") == "25/11");
    CHECK(ymd(33, 1, 1).format("YYYY") == "0033");
    CHECK(d.format("") == "");
    CHECK(d.format("x") == "x");
}

TEST_CASE("Date: format writes an invalid date's fields as they are") {
    const wb::Date bad = ymd(2026, 13, -4);
    CHECK(bad.format("[MMMM][MMM][MM][M][DD][D]") == "[][][13][13][00][0]");
    CHECK(ymd(-7, 0, 31).format("YYYY-MM-DD MMM") == "0000-00-31 ");
    CHECK(ymd(2026, 2, 30).format("D MMMM YYYY") == "30 February 2026");
}

TEST_CASE("Date: parse with each token") {
    CHECK(wb::Date::parse("2026-03-07", "YYYY-MM-DD") == ymd(2026, 3, 7));
    CHECK(wb::Date::parse("7/3/2026", "D/M/YYYY") == ymd(2026, 3, 7));
    CHECK(wb::Date::parse("07/03/2026", "D/M/YYYY") == ymd(2026, 3, 7));
    CHECK(wb::Date::parse("25/11/2026", "D/M/YYYY") == ymd(2026, 11, 25));
    CHECK(wb::Date::parse("07.03.2026", "DD.MM.YYYY") == ymd(2026, 3, 7));
    CHECK(wb::Date::parse("7 Mar 2026", "D MMM YYYY") == ymd(2026, 3, 7));
    CHECK(wb::Date::parse("7 mar 2026", "D MMM YYYY") == ymd(2026, 3, 7));
    CHECK(wb::Date::parse("March 7, 2026", "MMMM D, YYYY") == ymd(2026, 3, 7));
    CHECK(wb::Date::parse("MARCH 7, 2026", "MMMM D, YYYY") == ymd(2026, 3, 7));
    CHECK(wb::Date::parse("May 1, 2026", "MMMM D, YYYY") == ymd(2026, 5, 1));

    // Two digits under MM and DD; four under YYYY.
    CHECK_FALSE(wb::Date::parse("2026-3-07", "YYYY-MM-DD"));
    CHECK_FALSE(wb::Date::parse("2026-03-7", "YYYY-MM-DD"));
    CHECK_FALSE(wb::Date::parse("26-03-07", "YYYY-MM-DD"));
    CHECK_FALSE(wb::Date::parse("123/3/2026", "D/M/YYYY"));

    // Literals must match, names must be known, the date must be valid.
    CHECK_FALSE(wb::Date::parse("2026/03/07", "YYYY-MM-DD"));
    CHECK_FALSE(wb::Date::parse("7 Mrz 2026", "D MMM YYYY"));
    CHECK_FALSE(wb::Date::parse("7 March 2026", "D MMM YYYY"));
    CHECK_FALSE(wb::Date::parse("30/2/2026", "D/M/YYYY"));
    CHECK_FALSE(wb::Date::parse("1/13/2026", "D/M/YYYY"));
    CHECK_FALSE(wb::Date::parse("0000-01-01", "YYYY-MM-DD"));
}

TEST_CASE("Date: parse refuses trailing text and missing parts") {
    CHECK_FALSE(wb::Date::parse("2026-03-07 ", "YYYY-MM-DD"));
    CHECK_FALSE(wb::Date::parse("2026-03-07x", "YYYY-MM-DD"));
    CHECK_FALSE(wb::Date::parse("2026-03-071", "YYYY-MM-DD"));
    CHECK_FALSE(wb::Date::parse("2026-03-", "YYYY-MM-DD"));
    CHECK_FALSE(wb::Date::parse("", "YYYY-MM-DD"));
    // A pattern without every part.
    CHECK_FALSE(wb::Date::parse("2026-03", "YYYY-MM"));
    CHECK_FALSE(wb::Date::parse("", ""));
}

TEST_CASE("Date: parse refuses a pattern that gives a field twice") {
    CHECK_FALSE(wb::Date::parse("March 03 7 2026", "MMMM MM D YYYY"));
    CHECK_FALSE(wb::Date::parse("Mar 3 7 2026", "MMM M D YYYY"));
    CHECK_FALSE(wb::Date::parse("7 07 3 2026", "D DD M YYYY"));
    CHECK_FALSE(wb::Date::parse("2026 7 3 2026", "YYYY D M YYYY"));
    // Even when both agree; each field once still parses.
    CHECK_FALSE(wb::Date::parse("2026-03-07 07", "YYYY-MM-DD DD"));
    CHECK(wb::Date::parse("2026-03-07", "YYYY-MM-DD") == ymd(2026, 3, 7));
}

TEST_CASE("Date: names follow setDateNames") {
    NamesGuard guard;
    CHECK(wb::dateNames().months[0] == "January");
    CHECK(wb::dateNames().monthsShort[8] == "Sep");
    CHECK(wb::dateNames().weekdays[0] == "Monday");
    CHECK(wb::dateNames().weekdaysShort[6] == "Sun");

    wb::DateNames de = wb::dateNames();
    de.months = {"Januar", "Februar", "März", "April", "Mai", "Juni",
                 "Juli", "August", "September", "Oktober", "November", "Dezember"};
    de.monthsShort = {"Jan", "Feb", "Mär", "Apr", "Mai", "Jun",
                      "Jul", "Aug", "Sep", "Okt", "Nov", "Dez"};
    de.weekdays = {"Montag", "Dienstag", "Mittwoch", "Donnerstag", "Freitag", "Samstag", "Sonntag"};
    de.weekdaysShort = {"Mo", "Di", "Mi", "Do", "Fr", "Sa", "So"};
    wb::setDateNames(de);

    CHECK(wb::dateNames().weekdays[1] == "Dienstag");
    CHECK(ymd(2026, 12, 22).format("D. MMMM YYYY") == "22. Dezember 2026");
    CHECK(ymd(2026, 10, 3).format("D MMM") == "3 Okt");
    CHECK(wb::Date::parse("22. dezember 2026", "D. MMMM YYYY") == ymd(2026, 12, 22));
    CHECK(wb::Date::parse("3 Okt 2026", "D MMM YYYY") == ymd(2026, 10, 3));
    CHECK_FALSE(wb::Date::parse("3 Oct 2026", "D MMM YYYY"));
}

TEST_CASE("Date: today is valid") {
    const wb::Date d = wb::Date::today();
    CHECK(d.valid());
    CHECK(d >= ymd(2020, 1, 1));
}

TEST_CASE("TimeOfDay: validity, ISO text and comparison") {
    CHECK(wb::TimeOfDay{} == wb::TimeOfDay{0, 0, 0});
    CHECK(wb::TimeOfDay{23, 59, 59}.valid());
    CHECK_FALSE(wb::TimeOfDay{24, 0, 0}.valid());
    CHECK_FALSE(wb::TimeOfDay{12, 60, 0}.valid());
    CHECK_FALSE(wb::TimeOfDay{12, 0, 60}.valid());
    CHECK_FALSE(wb::TimeOfDay{-1, 0, 0}.valid());

    CHECK(wb::TimeOfDay{9, 5, 3}.toIso() == "09:05:03");
    CHECK(wb::TimeOfDay::fromIso("09:05:03") == wb::TimeOfDay{9, 5, 3});
    CHECK(wb::TimeOfDay::fromIso("23:59") == wb::TimeOfDay{23, 59, 0});
    CHECK_FALSE(wb::TimeOfDay::fromIso("24:00"));
    CHECK_FALSE(wb::TimeOfDay::fromIso("12:60:00"));
    CHECK_FALSE(wb::TimeOfDay::fromIso("9:05"));
    CHECK_FALSE(wb::TimeOfDay::fromIso("09:05:"));
    CHECK_FALSE(wb::TimeOfDay::fromIso("09:05:03x"));
    CHECK_FALSE(wb::TimeOfDay::fromIso("09-05-03"));
    CHECK_FALSE(wb::TimeOfDay::fromIso(""));

    CHECK(wb::TimeOfDay{9, 5, 3} < wb::TimeOfDay{9, 5, 4});
    CHECK(wb::TimeOfDay{8, 59, 59} < wb::TimeOfDay{9, 0, 0});
}

TEST_CASE("TimeOfDay: addSeconds wraps at 24 h") {
    CHECK(wb::TimeOfDay{23, 59, 59}.addSeconds(1) == wb::TimeOfDay{0, 0, 0});
    CHECK(wb::TimeOfDay{0, 0, 0}.addSeconds(-1) == wb::TimeOfDay{23, 59, 59});
    CHECK(wb::TimeOfDay{10, 0, 0}.addSeconds(3725) == wb::TimeOfDay{11, 2, 5});
    CHECK(wb::TimeOfDay{10, 0, 0}.addSeconds(86400 * 3) == wb::TimeOfDay{10, 0, 0});
    CHECK(wb::TimeOfDay{10, 0, 0}.addSeconds(-86400 * 3 - 60) == wb::TimeOfDay{9, 59, 0});
    CHECK(wb::TimeOfDay{0, 0, 0}.addSeconds(2147483647).valid());
    CHECK(wb::TimeOfDay{23, 59, 59}.addSeconds(-2147483647 - 1).valid());
    CHECK(wb::TimeOfDay{25, 0, 0}.addSeconds(1) == wb::TimeOfDay{25, 0, 0});
}

TEST_CASE("TimeOfDay: now is valid") {
    CHECK(wb::TimeOfDay::now().valid());
}
