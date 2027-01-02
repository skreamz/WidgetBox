#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include "widgetbox/date_time.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

/// @addtogroup widgets
/// @{

class Button;

/// A month grid that picks one date. typeName "Calendar", focusable, parts "header", "weekday",
/// "day", "today" and "outside".
///
/// Layout, top to bottom inside the padding: the header (part "header": the visible month's name
/// from dateNames().months and the year, in the order of the text StringId::CalendarTitle,
/// centred, between a previous and a next month button),
/// a row of weekday names (part "weekday": dateNames().weekdaysShort, starting at
/// firstWeekday()), then always 6 rows of 7 days, so the size does not change between months.
/// In a right-to-left layout a week starts at the right, and the previous month button is there too.
/// The first cell is the visible month's first day, or the days before it back to the first
/// weekday. A day is drawn with part "today" when it is Date::today(), else "outside" when it
/// lies in the month before or after the visible one, else "day". Each day cell is resolved in
/// its own states: Checked (`:checked`) for the selected date, Hovered under a mouse or pen,
/// Pressed while pressed, Disabled outside the range or while the Calendar is disabled. The
/// selected cell draws its part's focus ring while the Calendar has visible focus; when the page
/// does not show the selection (setVisibleMonth, the month buttons), the first selectable day of
/// the visible month draws it instead (else the first selectable day on the page, else the
/// Calendar's own bounds, with the day part's ring). The previous
/// and next buttons are child Buttons with typeName "CalendarButton" (accessible names
/// "Previous month" and "Next month" in English); they change the visible month only, take no focus when
/// clicked, and are disabled where the month they would show is past the range or the years 1
/// to 9999.
///
/// The selection is always a valid date inside the range. setDate, setRange, setFirstWeekday and
/// setVisibleMonth emit nothing. A user change of the selection emits dateChanged once and
/// shows the month of the new date:
/// - a click on an enabled day that is not selected selects it (an outside day also turns the
///   month);
/// - Left and Right move by a day the way they point (Left to the next day in a right-to-left
///   layout), Up and Down by a week;
/// - Page Up and Page Down move by a month (the day clamped to the new month's length), and with
///   Shift by a year;
/// - Home and End go to the first and last day of the week (by firstWeekday()).
/// A move that would land past the range stops at its end; at the end already, nothing moves.
/// Disabled days can never be selected. Arrows are used while focused, even when nothing moves,
/// so they never move focus away. The gamepad D-pad is not a key: it moves focus between widgets,
/// as everywhere else.
///
/// dateActivated fires with date() on Enter, Space, gamepad A, the accessibility Activate on the
/// Calendar, and a click on the selected day; Widget::activated follows it, and also follows
/// every other completed click on the Calendar (Widget's rule). Inside a Dialog with a default
/// button, Enter clicks that button instead (the Calendar is not one of the controls a Dialog
/// leaves Enter to), while Space still emits dateActivated. Signals may destroy the Calendar.
///
/// Accessibility (the texts are Context::strings()'s, here in English): a Grid (name label(), else
/// "Calendar"; value the selected date's full name;
/// description the header's month and year; 6 rows, 7 columns) with one Cell part per day, named
/// with its full date from dateNames() ("Tuesday 22 December 2026"; a month in monthsInDate's
/// form), selectable,
/// selected for the selection, disabled outside the range. Activate on a cell is a click on it.
class Calendar : public Widget {
public:
    /// The smallest side of a day cell.
    static constexpr float kCellSize = 32;
    /// The side of the previous and next month buttons, and the header's smallest height.
    static constexpr float kNavSize = 28;
    /// The number of day cells: 6 rows of 7.
    static constexpr int kCells = 42;

    /// Selects Date::today().
    Calendar();
    /// Selects `date` (today when it is invalid).
    explicit Calendar(Date date);

    /// Selects `d`, clamped into the range, and shows its month. An invalid date is ignored.
    /// Emits nothing.
    Calendar& setDate(Date d);
    /// The selected date: always valid and inside the range.
    Date date() const { return date_; }
    /// The earliest and latest dates the user may select (nullopt: no limit). An invalid date
    /// counts as nullopt; a minimum later than the maximum is swapped with it. A selection
    /// outside the new range is clamped into it, silently, and its month shown.
    Calendar& setRange(std::optional<Date> min, std::optional<Date> max);
    /// The earliest selectable date, if limited.
    std::optional<Date> minimum() const { return min_; }
    /// The latest selectable date, if limited.
    std::optional<Date> maximum() const { return max_; }
    /// Whether `d` is valid and inside the range: a day the user can select.
    bool selectable(Date d) const;
    /// The weekday of the grid's first column, 0 (Monday) to 6 (Sunday); a value outside 0 to 6
    /// is ignored. Without a call it is the region's (Context::region(), Monday by default); the
    /// one set here wins over every region.
    Calendar& setFirstWeekday(int weekday);
    /// The weekday of the grid's first column, 0 = Monday.
    int firstWeekday() const;
    /// Shows the month `month` (1 to 12) of `year` (1 to 9999), leaving the selection; values
    /// outside those are ignored.
    Calendar& setVisibleMonth(int year, int month);
    /// The year of the visible month.
    int visibleYear() const { return visYear_; }
    /// The visible month, 1 to 12.
    int visibleMonth() const { return visMonth_; }

    /// The date of day cell `index` (0 to kCells - 1, row by row from the top, each from the
    /// side where the layout starts); nullopt for an index outside that and for a cell before
    /// 0001-01-01 or after 9999-12-31.
    std::optional<Date> cellDate(int index) const;
    /// Day cell `index` in the coordinates of bounds() (empty for an index outside 0 to
    /// kCells - 1).
    Rect cellRect(int index) const;
    /// The day cell under `point` (the coordinates of bounds()), if any.
    std::optional<int> cellAt(Vec2 point) const;
    /// The header's box, in the coordinates of bounds().
    Rect headerRect() const;
    /// The day cell a mouse or pen hovers (drawn Hovered), if any.
    std::optional<int> hoveredCell() const;
    /// The previous month button.
    Button& previousButton() const { return *prev_; }
    /// The next month button.
    Button& nextButton() const { return *next_; }

    /// Widget::setTooltip, returning this type for fluent chains.
    Calendar& setTooltip(std::string text) {
        Widget::setTooltip(std::move(text));
        return *this;
    }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    Calendar& setTooltip(RichText text) {
        Widget::setTooltip(std::move(text));
        return *this;
    }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    Calendar& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }

    /// The user changed the selection (a click, a key, the accessibility Activate on a cell).
    Signal<Date> dateChanged;
    /// The user activated the selected date: Enter, Space, gamepad A, the accessibility Activate,
    /// or a click on the selected day. Named apart from Widget::activated, which follows it.
    Signal<Date> dateActivated;

    /// Connects fn to dateChanged.
    Calendar& onDateChanged(std::function<void(Date)> fn) {
        dateChanged.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to dateActivated.
    Calendar& onDateActivated(std::function<void(Date)> fn) {
        dateActivated.connect(std::move(fn));
        return *this;
    }

    std::string_view typeName() const override { return "Calendar"; }
    bool focusable() const override { return true; }
    /// 7 cells across and the header, weekday row and 6 cell rows down, plus the padding. A cell
    /// is kCellSize square, or larger for a day number's text and the day part's padding.
    Size measure(Size available) override;
    /// Places the header buttons; a larger box grows the cells to fill it.
    void arrange(Rect r) override;
    /// The pointer (hover, and the day pressed and released that a click selects) and the keys
    /// above; a subclass that handles some events itself calls this for the rest.
    bool handleEvent(const Event& e) override;

protected:
    /// dateActivated after a click on the selected day, Enter, Space, gamepad A or the
    /// accessibility Activate; a click on another enabled day selects it (dateChanged).
    void activate() override;
    /// The header, the weekday names, then the days.
    void paintContent(Painter& p) override;
    /// {"header", "weekday", "day", "today", "outside"}.
    std::span<const std::string_view> styleParts() const override;
    /// Clears the hovered cell when the pointer leaves.
    void hoverWithinChanged(bool inside) override;
    /// Ends a press whose capture was dropped.
    void captureDropped(PointerType type, std::uint64_t pointerId) override;
    /// Grid, named label() else "Calendar", value the selected date's full name.
    void describeAccessibility(AccessInfo& out) const override;
    /// Activate (Enter's action) emits dateActivated.
    bool performAccessibilityAction(AccessAction action, const AccessArgs& args) override;
    /// kCells: one Cell part per day.
    int accessibilityPartCount() const override { return kCells; }
    /// Cell `index`: its full date, row and column, selectable, selected, disabled.
    void describeAccessibilityPart(int index, AccessInfo& out) const override;
    /// cellRect(index).
    Rect accessibilityPartRect(int index) const override;
    /// Activate on cell `index` is a click on it.
    bool performAccessibilityPartAction(int index, AccessAction action, const AccessArgs& args) override;
    /// @cond WB_INTERNAL
    std::uint64_t accessibilityPartsChange() const override;
    std::shared_ptr<detail::AccessPartTarget> accessibilityPartTarget(int index) override;
    int accessibilityPartOfTarget(const detail::AccessPartTarget& target) const override;
    /// @endcond
    /// The day cell that draws the focus ring: the selection's when the page shows it, else the
    /// first selectable day of the visible month, else the first selectable day on the page;
    /// nullopt when no day on the page is selectable (the Calendar's bounds draw it then).
    std::optional<int> focusCell() const;

private:
    /// The first visible day's offset from the visible month's first day (0 to -6).
    int leadDays() const;
    /// The part a day `d` draws, given today's date: 2 day, 3 today, 4 outside (indexes into
    /// styleParts()).
    std::size_t cellPart(Date d, Date today) const;
    /// The style of part `part` in `state` (Hovered, Pressed, Disabled, Checked), cached.
    const Style& cellStyle(std::size_t part, WidgetStates state) const;
    /// Clamps `d` into the range.
    Date clampToRange(Date d) const;
    /// Selects `d` (already clamped and valid) and shows its month; true when it changed.
    bool select(Date d);
    /// A user move by key to `target`, stopped at the range's ends: selects it and emits
    /// UiFeedback::FocusMove, then dateChanged, when the selection changed.
    void userMove(Date target);
    /// A click on (or Activate of) cell `index`.
    void clickCell(int index);
    /// Turns the visible month by `months`, within years 1 to 9999.
    void turnMonth(int months);
    /// Enables the header buttons by the months they would show.
    void syncButtons();
    void setHoverCell(int cell);
    /// Header and weekday-row heights and the smallest cell side, from the current styles.
    struct Metrics {
        float header = 0, weekday = 0, cell = 0;
    };
    Metrics metrics() const;

    Date date_{};
    std::optional<Date> min_, max_;
    std::optional<int> firstWeekday_;  ///< the app's; without one the region's
    int visYear_ = 1970, visMonth_ = 1;
    Button* prev_ = nullptr;
    Button* next_ = nullptr;
    float headerH_ = 0, weekdayH_ = 0;  ///< set by arrange
    bool fromRight_ = false;            ///< laid out right to left, as of the last arrange
    int hoverCell_ = -1;
    /// The day pressed, not its cell: another first weekday or month moves the days under the pointer.
    std::optional<Date> pressed_;
    /// The pointer of the last primary press.
    PointerType pressType_ = PointerType::Mouse;
    std::uint64_t pressId_ = 0;
    /// Set by a primary release: the cell it clicked (pressed and released on its day), or -1 for a
    /// release elsewhere. activate() reads and clears it; a Down, a key or an action clears it.
    std::optional<int> click_;
    struct StyleCache {
        const Theme* theme = nullptr;
        std::uint64_t generation = 0, skins = 0;
        std::string tag;
        std::array<std::array<std::optional<Style>, 32>, 3> styles;  ///< day, today, outside
    };
    mutable StyleCache cache_;
};

/// @}

}  // namespace wb
