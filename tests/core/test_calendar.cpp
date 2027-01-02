#include <doctest/doctest.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/calendar.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/date_time.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widgets.hpp"

// Task 6 of gap batch 7: the Calendar month grid.

namespace {

using wb::Date;

// A window holding one Calendar at its measured size, focused, with every signal recorded.
struct Fixture {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{400, 400}});
    wb::Calendar& cal = win.root().add<wb::Column>().add<wb::Calendar>(Date{2026, 12, 22});
    std::vector<Date> changed, activatedDates;
    int activated = 0;
    std::vector<std::string> order;  // "date" and "widget" activations, in order

    Fixture() {
        cal.onDateChanged([this](Date d) { changed.push_back(d); });
        cal.onDateActivated([this](Date d) {
            activatedDates.push_back(d);
            order.emplace_back("date");
        });
        cal.activated.connect([this] {
            ++activated;
            order.emplace_back("widget");
        });
        ctx.update(0);
        cal.focus();
        ctx.update(0);
    }
    void key(wb::Key k, wb::Modifiers mods = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, mods});
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, mods});
        ctx.update(0);
    }
    void click(wb::Vec2 p) {
        ctx.queueEvent(win.id(), wb::PointerEvent{wb::PointerAction::Down, wb::PointerType::Mouse, p});
        ctx.queueEvent(win.id(), wb::PointerEvent{wb::PointerAction::Up, wb::PointerType::Mouse, p});
        ctx.update(0);
        // Apart from the next click, so no two clicks make a double click.
        ctx.update(1.0);
    }
    void clickCell(int index) { click(cal.cellRect(index).center()); }
    void move(wb::Vec2 p) {
        ctx.queueEvent(win.id(), wb::PointerEvent{wb::PointerAction::Move, wb::PointerType::Mouse, p});
        ctx.update(0);
    }
    // The cell showing d, or -1.
    int cellOf(Date d) const {
        for (int i = 0; i < wb::Calendar::kCells; ++i)
            if (cal.cellDate(i) == d) return i;
        return -1;
    }
};

struct ProbeCalendar : wb::Calendar {
    using wb::Calendar::Calendar;
    using wb::Calendar::focusCell;
};

}  // namespace

TEST_CASE("Calendar: the first cell is the month's first day or the days back to the first weekday") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 400}});
    auto& cal = win.root().add<wb::Calendar>(Date{2026, 12, 22});
    // December 2026 begins on a Tuesday.
    REQUIRE(Date{2026, 12, 1}.weekday() == 1);
    const Date want[7] = {{2026, 11, 30}, {2026, 12, 1}, {2026, 11, 25}, {2026, 11, 26},
                          {2026, 11, 27}, {2026, 11, 28}, {2026, 11, 29}};
    for (int fw = 0; fw < 7; ++fw) {
        CAPTURE(fw);
        cal.setFirstWeekday(fw);
        CHECK(cal.firstWeekday() == fw);
        CHECK(cal.cellDate(0) == want[fw]);
    }
    // Every month of two years under every first weekday: the first cell is on the first
    // weekday, at most 6 days before the 1st, and the 42 cells run on day by day.
    for (int fw = 0; fw < 7; ++fw) {
        cal.setFirstWeekday(fw);
        for (int y = 2024; y <= 2025; ++y) {
            for (int m = 1; m <= 12; ++m) {
                CAPTURE(fw);
                CAPTURE(y);
                CAPTURE(m);
                cal.setVisibleMonth(y, m);
                const std::optional<Date> first = cal.cellDate(0);
                REQUIRE(first.has_value());
                CHECK(first->weekday() == fw);
                const int lead = first->daysUntil(Date{y, m, 1});
                CHECK(lead >= 0);
                CHECK(lead <= 6);
                for (int i = 1; i < wb::Calendar::kCells; ++i) CHECK(cal.cellDate(i) == first->addDays(i));
            }
        }
    }
    CHECK_FALSE(cal.cellDate(-1).has_value());
    CHECK_FALSE(cal.cellDate(wb::Calendar::kCells).has_value());
}

TEST_CASE("Calendar: setters ignore values out of range and emit nothing") {
    Fixture f;
    CHECK(f.cal.typeName() == "Calendar");
    CHECK(f.cal.isFocusable());
    CHECK(f.cal.date() == Date{2026, 12, 22});
    CHECK(f.cal.visibleYear() == 2026);
    CHECK(f.cal.visibleMonth() == 12);
    f.cal.setFirstWeekday(7);
    f.cal.setFirstWeekday(-1);
    CHECK(f.cal.firstWeekday() == 0);
    f.cal.setVisibleMonth(2026, 13);
    f.cal.setVisibleMonth(10000, 1);
    f.cal.setVisibleMonth(0, 5);
    CHECK(f.cal.visibleMonth() == 12);
    CHECK(f.cal.visibleYear() == 2026);
    f.cal.setDate(Date{2026, 2, 30});  // invalid: ignored
    CHECK(f.cal.date() == Date{2026, 12, 22});
    // setDate shows the date's month; setVisibleMonth leaves the selection.
    f.cal.setVisibleMonth(2025, 3);
    CHECK(f.cal.date() == Date{2026, 12, 22});
    f.cal.setDate(Date{2027, 7, 4});
    CHECK(f.cal.visibleYear() == 2027);
    CHECK(f.cal.visibleMonth() == 7);
    f.cal.setRange(Date{2027, 1, 1}, Date{2027, 12, 31});
    CHECK(f.changed.empty());
    CHECK(f.activatedDates.empty());
    // An invalid Date in the constructor selects today.
    wb::Calendar other(Date{2026, 13, 1});
    CHECK(other.date().valid());
    CHECK(wb::Calendar().date().valid());
}

TEST_CASE("Calendar: measures 7 cells across and the header, weekdays and 6 rows down") {
    Fixture f;
    const wb::Size s = f.cal.measure({1000, 1000});
    CHECK(s.w >= 7 * wb::Calendar::kCellSize);
    CHECK(s.h >= 6 * wb::Calendar::kCellSize + wb::Calendar::kNavSize);
    // The grid keeps 6 rows in every month: February 2021 fits in 4 but still shows 6.
    f.cal.setFirstWeekday(0);
    f.cal.setVisibleMonth(2021, 2);
    CHECK(f.cal.cellDate(0) == Date{2021, 2, 1});
    CHECK(f.cal.cellDate(41) == Date{2021, 3, 14});
    const wb::Size feb = f.cal.measure({1000, 1000});
    CHECK(feb.w == s.w);
    CHECK(feb.h == s.h);
    // Cells: 7 equal columns, rows below the header, left to right then down.
    const wb::Rect c0 = f.cal.cellRect(0), c1 = f.cal.cellRect(1), c7 = f.cal.cellRect(7);
    CHECK(c0.w >= wb::Calendar::kCellSize);
    CHECK(c1.x == doctest::Approx(c0.x + c0.w));
    CHECK(c7.y == doctest::Approx(c0.y + c0.h));
    CHECK(c0.y >= f.cal.headerRect().y + f.cal.headerRect().h);
    CHECK(f.cal.cellAt(c7.center()) == 7);
    CHECK_FALSE(f.cal.cellAt(f.cal.headerRect().center()).has_value());
    CHECK(f.cal.cellRect(42).empty());
}

TEST_CASE("Calendar: arrows move by a day and a week, across months and years") {
    Fixture f;
    f.cal.setDate(Date{2026, 12, 31});
    f.key(wb::Key::Right);
    CHECK(f.cal.date() == Date{2027, 1, 1});
    CHECK(f.cal.visibleYear() == 2027);
    CHECK(f.cal.visibleMonth() == 1);
    f.key(wb::Key::Left);
    CHECK(f.cal.date() == Date{2026, 12, 31});
    CHECK(f.cal.visibleMonth() == 12);
    f.key(wb::Key::Down);
    CHECK(f.cal.date() == Date{2027, 1, 7});
    f.key(wb::Key::Up);
    f.key(wb::Key::Up);
    CHECK(f.cal.date() == Date{2026, 12, 24});
    f.cal.setDate(Date{2026, 1, 3});
    f.key(wb::Key::Up);
    CHECK(f.cal.date() == Date{2025, 12, 27});
    CHECK(f.cal.visibleYear() == 2025);
    // One dateChanged per move, with the new date; focus stays.
    CHECK(f.changed == std::vector<Date>{{2027, 1, 1}, {2026, 12, 31}, {2027, 1, 7}, {2026, 12, 31},
                                         {2026, 12, 24}, {2025, 12, 27}});
    CHECK(f.cal.hasFocus());
    CHECK(f.activatedDates.empty());
}

TEST_CASE("Calendar: Page Up and Page Down move by a month, with Shift by a year") {
    Fixture f;
    f.cal.setDate(Date{2026, 1, 31});
    f.key(wb::Key::PageDown);
    CHECK(f.cal.date() == Date{2026, 2, 28});
    CHECK(f.cal.visibleMonth() == 2);
    f.cal.setDate(Date{2026, 3, 31});
    f.key(wb::Key::PageUp);
    CHECK(f.cal.date() == Date{2026, 2, 28});
    f.cal.setDate(Date{2026, 12, 15});
    f.key(wb::Key::PageDown);
    CHECK(f.cal.date() == Date{2027, 1, 15});
    f.key(wb::Key::PageUp);
    f.key(wb::Key::PageUp);
    CHECK(f.cal.date() == Date{2026, 11, 15});
    const wb::Modifiers shift{.shift = true};
    f.cal.setDate(Date{2024, 2, 29});
    f.key(wb::Key::PageDown, shift);
    CHECK(f.cal.date() == Date{2025, 2, 28});
    CHECK(f.cal.visibleYear() == 2025);
    f.key(wb::Key::PageUp, shift);
    f.key(wb::Key::PageUp, shift);
    CHECK(f.cal.date() == Date{2023, 2, 28});
    CHECK(f.changed.size() == 8);
}

TEST_CASE("Calendar: Home and End go to the ends of the week by the first weekday") {
    Fixture f;
    f.cal.setDate(Date{2026, 12, 23});  // a Wednesday
    f.key(wb::Key::Home);
    CHECK(f.cal.date() == Date{2026, 12, 21});  // Monday
    f.key(wb::Key::End);
    CHECK(f.cal.date() == Date{2026, 12, 27});  // Sunday
    f.key(wb::Key::End);  // already there: nothing moves, nothing is emitted
    CHECK(f.changed.size() == 2);
    f.cal.setFirstWeekday(6);  // weeks from Sunday
    f.cal.setDate(Date{2026, 12, 23});
    f.key(wb::Key::Home);
    CHECK(f.cal.date() == Date{2026, 12, 20});
    f.key(wb::Key::End);
    CHECK(f.cal.date() == Date{2026, 12, 26});
    // Across a month and a year.
    f.cal.setFirstWeekday(0);
    f.cal.setDate(Date{2027, 1, 1});  // a Friday
    f.key(wb::Key::Home);
    CHECK(f.cal.date() == Date{2026, 12, 28});
    CHECK(f.cal.visibleYear() == 2026);
    f.key(wb::Key::End);
    CHECK(f.cal.date() == Date{2027, 1, 3});
}

TEST_CASE("Calendar: keys with Ctrl, Alt or a stray Shift are left alone") {
    Fixture f;
    f.key(wb::Key::Right, {.ctrl = true});
    f.key(wb::Key::Right, {.alt = true});
    f.key(wb::Key::Right, {.shift = true});
    CHECK(f.cal.date() == Date{2026, 12, 22});
    CHECK(f.changed.empty());
}

TEST_CASE("Calendar: Enter and Space emit dateActivated, then Widget::activated") {
    Fixture f;
    f.key(wb::Key::Enter);
    CHECK(f.activatedDates == std::vector<Date>{{2026, 12, 22}});
    CHECK(f.activated == 1);
    CHECK(f.order == std::vector<std::string>{"date", "widget"});
    f.key(wb::Key::Space);
    CHECK(f.activatedDates.size() == 2);
    CHECK(f.changed.empty());
}

TEST_CASE("Calendar: a click selects a day, and a click on the selected day activates it") {
    Fixture f;
    const int c24 = f.cellOf(Date{2026, 12, 24});
    REQUIRE(c24 >= 0);
    f.clickCell(c24);
    CHECK(f.cal.date() == Date{2026, 12, 24});
    CHECK(f.changed == std::vector<Date>{{2026, 12, 24}});
    CHECK(f.activatedDates.empty());
    f.clickCell(c24);
    CHECK(f.activatedDates == std::vector<Date>{{2026, 12, 24}});
    CHECK(f.changed.size() == 1);
    CHECK(f.cal.hasFocus());
    // A press on one day released on another clicks nothing.
    const int c10 = f.cellOf(Date{2026, 12, 10});
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{wb::PointerAction::Down, wb::PointerType::Mouse,
                                                 f.cal.cellRect(c10).center()});
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{wb::PointerAction::Up, wb::PointerType::Mouse,
                                                 f.cal.cellRect(c10 + 1).center()});
    f.ctx.update(0);
    f.ctx.update(1.0);
    CHECK(f.cal.date() == Date{2026, 12, 24});
    CHECK(f.changed.size() == 1);
    // After such a click, Enter still activates as a key does.
    f.key(wb::Key::Enter);
    CHECK(f.activatedDates.size() == 2);
}

TEST_CASE("Calendar: a click on an outside day selects it and turns the month") {
    Fixture f;
    f.cal.setFirstWeekday(0);
    // The first cell of December 2026 (from Monday) is November 30.
    REQUIRE(f.cal.cellDate(0) == Date{2026, 11, 30});
    f.clickCell(0);
    CHECK(f.cal.date() == Date{2026, 11, 30});
    CHECK(f.cal.visibleMonth() == 11);
    CHECK(f.changed == std::vector<Date>{{2026, 11, 30}});
    // The last cell of November 2026 is in December.
    const std::optional<Date> last = f.cal.cellDate(41);
    REQUIRE(last.has_value());
    CHECK(last->month == 12);
    f.clickCell(41);
    CHECK(f.cal.date() == *last);
    CHECK(f.cal.visibleMonth() == 12);
}

TEST_CASE("Calendar: the header buttons turn the month without selecting or taking focus") {
    Fixture f;
    wb::Button& prev = f.cal.previousButton();
    wb::Button& next = f.cal.nextButton();
    CHECK(prev.typeName() == "CalendarButton");
    f.click(next.bounds().center());
    CHECK(f.cal.visibleMonth() == 1);
    CHECK(f.cal.visibleYear() == 2027);
    f.click(prev.bounds().center());
    f.click(prev.bounds().center());
    CHECK(f.cal.visibleMonth() == 11);
    CHECK(f.cal.date() == Date{2026, 12, 22});
    CHECK(f.changed.empty());
    CHECK(f.cal.hasFocus());
    // Disabled where the month they would show is past the range.
    f.cal.setRange(Date{2026, 11, 5}, Date{2026, 12, 20});
    CHECK(f.cal.date() == Date{2026, 12, 20});
    f.ctx.update(0);
    CHECK_FALSE(f.cal.nextButton().enabled());
    f.cal.setVisibleMonth(2026, 11);
    CHECK_FALSE(prev.enabled());
    CHECK(next.enabled());
    // And at the ends of the calendar.
    f.cal.setRange(std::nullopt, std::nullopt);
    f.cal.setVisibleMonth(9999, 12);
    CHECK_FALSE(next.enabled());
    CHECK(prev.enabled());
    f.cal.setVisibleMonth(1, 1);
    CHECK_FALSE(prev.enabled());
}

TEST_CASE("Calendar: setRange swaps min and max and clamps the selection silently") {
    Fixture f;
    // Review Focus 2: min > max, and a selection outside the range.
    f.cal.setRange(Date{2026, 12, 10}, Date{2026, 12, 1});
    CHECK(f.cal.minimum() == Date{2026, 12, 1});
    CHECK(f.cal.maximum() == Date{2026, 12, 10});
    CHECK(f.cal.date() == Date{2026, 12, 10});
    f.cal.setRange(Date{2027, 3, 1}, std::nullopt);
    CHECK(f.cal.date() == Date{2027, 3, 1});
    CHECK(f.cal.visibleMonth() == 3);
    f.cal.setDate(Date{2020, 1, 1});  // clamped too
    CHECK(f.cal.date() == Date{2027, 3, 1});
    // An invalid bound is no bound.
    f.cal.setRange(Date{2027, 2, 31}, Date{2027, 1, 0});
    CHECK_FALSE(f.cal.minimum().has_value());
    CHECK_FALSE(f.cal.maximum().has_value());
    f.cal.setDate(Date{2020, 1, 1});
    CHECK(f.cal.date() == Date{2020, 1, 1});
    // The same day as both ends.
    f.cal.setRange(Date{2021, 6, 6}, Date{2021, 6, 6});
    CHECK(f.cal.date() == Date{2021, 6, 6});
    CHECK(f.cal.selectable(Date{2021, 6, 6}));
    CHECK_FALSE(f.cal.selectable(Date{2021, 6, 7}));
    CHECK_FALSE(f.cal.selectable(Date{2021, 2, 30}));
    CHECK(f.changed.empty());
    f.ctx.update(0);  // paints and lays out without trouble
}

TEST_CASE("Calendar: disabled days cannot be selected by clicks or keys") {
    Fixture f;
    f.cal.setRange(Date{2026, 12, 8}, Date{2026, 12, 24});
    f.cal.setDate(Date{2026, 12, 22});
    // A click on a day past the range does nothing.
    f.clickCell(f.cellOf(Date{2026, 12, 25}));
    f.clickCell(f.cellOf(Date{2026, 12, 7}));
    CHECK(f.cal.date() == Date{2026, 12, 22});
    CHECK(f.changed.empty());
    CHECK(f.activatedDates.empty());
    // A move past the range stops at its end, once; at the end nothing moves.
    f.key(wb::Key::Down);
    CHECK(f.cal.date() == Date{2026, 12, 24});
    f.key(wb::Key::Down);
    f.key(wb::Key::Right);
    f.key(wb::Key::PageDown);
    f.key(wb::Key::PageDown, {.shift = true});
    f.key(wb::Key::End);
    CHECK(f.cal.date() == Date{2026, 12, 24});
    CHECK(f.changed == std::vector<Date>{{2026, 12, 24}});
    f.key(wb::Key::PageUp);
    CHECK(f.cal.date() == Date{2026, 12, 8});
    f.key(wb::Key::Up);
    f.key(wb::Key::Left);
    f.key(wb::Key::Home);  // Monday the 7th is out of range
    f.key(wb::Key::PageUp, {.shift = true});
    CHECK(f.cal.date() == Date{2026, 12, 8});
    CHECK(f.changed.size() == 2);
}

TEST_CASE("Calendar: cells past the ends of the calendar are blank") {
    Fixture f;
    f.cal.setFirstWeekday(6);
    f.cal.setVisibleMonth(1, 1);  // 0001-01-01 is a Monday
    REQUIRE(Date{1, 1, 1}.weekday() == 0);
    CHECK_FALSE(f.cal.cellDate(0).has_value());
    CHECK(f.cal.cellDate(1) == Date{1, 1, 1});
    f.cal.setDate(Date{1, 1, 1});
    f.key(wb::Key::Left);
    f.key(wb::Key::Home);
    f.key(wb::Key::PageUp, {.shift = true});
    CHECK(f.cal.date() == Date{1, 1, 1});
    f.clickCell(0);
    CHECK(f.cal.date() == Date{1, 1, 1});
    f.cal.setFirstWeekday(0);
    f.cal.setDate(Date{9999, 12, 31});
    const int last = f.cellOf(Date{9999, 12, 31});
    REQUIRE(last >= 0);
    CHECK_FALSE(f.cal.cellDate(last + 1).has_value());
    f.key(wb::Key::Right);
    f.key(wb::Key::End);
    f.key(wb::Key::PageDown);
    CHECK(f.cal.date() == Date{9999, 12, 31});
    CHECK(f.changed.empty());
    f.ctx.update(0);
}

TEST_CASE("Calendar: the mouse hovers one cell at a time") {
    Fixture f;
    CHECK_FALSE(f.cal.hoveredCell().has_value());
    f.move(f.cal.cellRect(9).center());
    CHECK(f.cal.hoveredCell() == 9);
    f.move(f.cal.cellRect(10).center());
    CHECK(f.cal.hoveredCell() == 10);
    f.move(f.cal.headerRect().center());
    CHECK_FALSE(f.cal.hoveredCell().has_value());
    f.move(f.cal.cellRect(3).center());
    f.move({399, 399});  // off the Calendar
    CHECK_FALSE(f.cal.hoveredCell().has_value());
}

TEST_CASE("Calendar: a slot may destroy the Calendar") {
    Fixture f;
    bool gone = false;
    f.cal.destroyed.connect([&] { gone = true; });
    f.cal.onDateChanged([&](Date) { f.cal.remove(wb::Transition::Immediate); });
    f.key(wb::Key::Right);
    f.ctx.update(0);
    CHECK(gone);
    // And from dateActivated.
    auto& cal2 = f.win.root().add<wb::Calendar>(Date{2026, 1, 1});
    f.ctx.update(0);
    cal2.focus();
    bool gone2 = false;
    cal2.destroyed.connect([&] { gone2 = true; });
    cal2.onDateActivated([&](Date) { cal2.remove(wb::Transition::Immediate); });
    f.key(wb::Key::Enter);
    f.ctx.update(0);
    CHECK(gone2);
}

TEST_CASE("Calendar: the built-in themes style every part and state") {
    for (const auto& theme : {wb::themes::dark(), wb::themes::light(), wb::themes::editorDark(),
                              wb::themes::editorLight()}) {
        const wb::Color primary = theme->tokens().palette.primary;
        const wb::Color muted = theme->tokens().palette.textMuted;
        using S = wb::WidgetState;
        for (const char* part : {"day", "today", "outside"}) {
            CAPTURE(part);
            CHECK(theme->resolve("Calendar", "", S::Checked, part).background == primary);
            const wb::Style rest = theme->resolve("Calendar", "", {}, part);
            const wb::Style hover = theme->resolve("Calendar", "", S::Hovered, part);
            CHECK(hover.background != rest.background);
            CHECK(theme->resolve("Calendar", "", S::Disabled, part).foreground != rest.foreground);
            // Pressed under the mouse (hovered too) darkens or lightens the hover.
            CHECK(theme->resolve("Calendar", "", S::Hovered | S::Pressed, part).background != hover.background);
            CHECK(theme->resolve("Calendar", "", S::Checked | S::Pressed, part).background != primary);
        }
        CHECK(theme->resolve("Calendar", "", {}, "weekday").foreground == muted);
        CHECK(theme->resolve("Calendar", "", {}, "today").border == primary);
        CHECK(theme->resolve("CalendarButton", "", S::Disabled).foreground == muted);
    }
}

TEST_CASE("Calendar: a press released off the Calendar leaves no click for gamepad A") {
    Fixture f;
    const wb::Vec2 day = f.cal.cellRect(f.cellOf(Date{2026, 12, 24})).center();
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{wb::PointerAction::Down, wb::PointerType::Mouse, day});
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{wb::PointerAction::Move, wb::PointerType::Mouse, {399, 399}});
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{wb::PointerAction::Up, wb::PointerType::Mouse, {399, 399}});
    f.ctx.update(0);
    f.ctx.update(1.0);
    CHECK(f.cal.date() == Date{2026, 12, 22});
    REQUIRE(f.cal.hasFocus());
    f.ctx.queueEvent(f.win.id(), wb::GamepadEvent{wb::GamepadButton::A, true});
    f.ctx.queueEvent(f.win.id(), wb::GamepadEvent{wb::GamepadButton::A, false});
    f.ctx.update(0);
    CHECK(f.activatedDates == std::vector<Date>{{2026, 12, 22}});
    CHECK(f.changed.empty());
    // A press released on the header (on the Calendar, on no day) activates nothing.
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{wb::PointerAction::Down, wb::PointerType::Mouse, day});
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{wb::PointerAction::Up, wb::PointerType::Mouse,
                                                 f.cal.headerRect().center()});
    f.ctx.update(0);
    f.ctx.update(1.0);
    CHECK(f.activatedDates.size() == 1);
    CHECK(f.changed.empty());
}

TEST_CASE("Calendar: the focus ring falls on the first selectable day when the page hides the selection") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 400}});
    auto& cal = win.root().add<ProbeCalendar>(Date{2026, 12, 22});
    ctx.update(0);
    cal.focus();
    const auto cellOf = [&](Date d) {
        for (int i = 0; i < wb::Calendar::kCells; ++i)
            if (cal.cellDate(i) == d) return i;
        return -1;
    };
    CHECK(cal.focusCell() == cellOf(Date{2026, 12, 22}));
    // Another month: its 1st, not a leading day of the month before.
    cal.setVisibleMonth(2027, 3);
    CHECK(cal.focusCell() == cellOf(Date{2027, 3, 1}));
    // The selection shown as an outside day still holds the ring.
    cal.setDate(Date{2026, 12, 2});
    cal.setVisibleMonth(2026, 11);
    REQUIRE(cellOf(Date{2026, 12, 2}) >= 0);
    CHECK(cal.focusCell() == cellOf(Date{2026, 12, 2}));
    // The first selectable day of the month, past the range's start.
    cal.setRange(Date{2026, 12, 10}, Date{2027, 3, 20});
    cal.setVisibleMonth(2027, 3);
    CHECK(cal.focusCell() == cellOf(Date{2027, 3, 1}));
    cal.setDate(Date{2027, 3, 15});
    cal.setVisibleMonth(2026, 12);
    CHECK(cal.focusCell() == cellOf(Date{2026, 12, 10}));
    // No selectable day on the page: no cell (the Calendar's bounds draw the ring).
    cal.setVisibleMonth(2026, 6);
    CHECK_FALSE(cal.focusCell().has_value());
    ctx.update(0);
    ctx.render();
}

TEST_CASE("Calendar: Page keys at the ends of the calendar") {
    Fixture f;
    f.cal.setDate(Date{9999, 12, 15});
    f.key(wb::Key::PageDown);  // addMonths clamps to the last day there is
    CHECK(f.cal.date() == Date{9999, 12, 31});
    f.key(wb::Key::PageDown);
    f.key(wb::Key::PageDown, {.shift = true});
    CHECK(f.cal.date() == Date{9999, 12, 31});
    f.cal.setDate(Date{1, 1, 20});
    f.key(wb::Key::PageUp);
    CHECK(f.cal.date() == Date{1, 1, 1});
    f.cal.setDate(Date{1, 1, 20});
    f.key(wb::Key::PageUp, {.shift = true});
    CHECK(f.cal.date() == Date{1, 1, 1});
    CHECK(f.changed == std::vector<Date>{{9999, 12, 31}, {1, 1, 1}, {1, 1, 1}});
}

TEST_CASE("Calendar: a range inside the visible month disables both header buttons") {
    Fixture f;
    f.cal.setRange(Date{2026, 12, 5}, Date{2026, 12, 20});
    CHECK(f.cal.date() == Date{2026, 12, 20});
    CHECK_FALSE(f.cal.previousButton().enabled());
    CHECK_FALSE(f.cal.nextButton().enabled());
    f.cal.setRange(Date{2026, 12, 1}, Date{2026, 12, 31});  // the whole month, still no other
    CHECK_FALSE(f.cal.previousButton().enabled());
    CHECK_FALSE(f.cal.nextButton().enabled());
    f.cal.setRange(Date{2026, 11, 30}, std::nullopt);
    CHECK(f.cal.previousButton().enabled());
    CHECK(f.cal.nextButton().enabled());
}

TEST_CASE("another finger's lost release leaves a day's press alone") {
    Fixture f;
    const auto touch = [&](wb::PointerAction a, wb::Vec2 p, std::uint64_t id) {
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{a, wb::PointerType::Touch, p, 0, id});
        f.ctx.update(0);
    };
    const int cell = f.cellOf(Date{2026, 12, 15});
    const wb::Vec2 day = f.cal.cellRect(cell).center(), outside{395, 395};
    REQUIRE(f.win.widgetAt(outside) != &f.cal);
    touch(wb::PointerAction::Down, f.cal.cellRect(cell + 1).center(), 2);
    touch(wb::PointerAction::Down, day, 1);
    touch(wb::PointerAction::Down, outside, 2);  // finger 2's release never came
    touch(wb::PointerAction::Up, day, 1);
    CHECK(f.changed == std::vector<Date>{Date{2026, 12, 15}});
}
