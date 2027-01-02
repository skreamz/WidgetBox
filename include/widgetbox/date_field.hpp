#pragma once

#include <array>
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
class Calendar;
class Popup;
class Strings;
class TextField;
namespace detail {
class DateText;
class DateCalendar;
}  // namespace detail

/// A date entry: a TextField for typing the date and a button that opens a Calendar in a Popup.
/// typeName "DateField"; the field is a TextField (typeName "TextField", so the TextField rules
/// style it) and the button a Button with typeName "DateFieldButton" (a calendar glyph in its
/// foreground). The DateField itself takes no focus, so Widget::focus() on it does nothing: focus
/// it with `textField().focus()` (Tab reaches the text field by itself). In a right-to-left
/// layout the button is at the left and the text at the right of its field; the date itself still
/// reads from left to right. The button stays out of the Tab order (the keys below open the
/// popup). It measures the text field's size plus kGap and kButtonWidth across; the button is as
/// tall as the field.
///
/// The value is `std::optional<Date>`: nullopt while the field is empty. setDate, setFormat and
/// setRange emit nothing. A user commit emits dateChanged once, when the date differs from the
/// last one:
/// - Typing goes through the text field's edit gate, with a filter (TextField's base filter: an
///   app's setInputFilter on textField() can only narrow it) that keeps the digits, the
///   pattern's other characters and, for a pattern with MMM or MMMM, the characters of the month
///   names in either ASCII case (dateNames() as it is at construction, at setFormat and at a
///   change of the strings or the region).
/// - Enter (after the field's `submitted`) and focus leaving the text field (from afterLayout()
///   in the same update; focus changes run no user code) commit the text, and so does an edit that no
///   focus loss follows: a screen reader's SetText, or one without the focus, such as text dragged
///   out (from afterLayout() too). Empty text commits
///   nullopt; text that Date::parse reads with format() and that lies in the range commits that
///   date, and the text is rewritten as format() writes it ("5 march 2027" becomes "5 March
///   2027"). Other text commits nothing and leaves the field invalid (below). Text that is still
///   as the field wrote it is no entry: it is not read again, and date() stays.
/// - The popup: Down, Alt+Down or F4 in the text field (ComboBox's keys), a click on the button
///   or the text field's accessibility Expand opens it below the text field; never while the
///   text field is read-only (setReadOnly on textField(): the keys bubble then). Opening
///   first commits the typed text. The Calendar (typeName "Calendar", with the field's range)
///   shows date(), else today, and takes focus. Its arrows, Page keys and Home and End only move
///   the selection; Enter, Space, gamepad A or a click on an enabled day commits that day, closes
///   the popup and returns focus to the text field. Escape, F4, Alt+Up or Alt+Down in the
///   Calendar, the text field's accessibility Collapse, or a press outside the popup closes it
///   and commits nothing.
///
/// The format is Context::region()'s until setFormat, which wins over every region. When the strings
/// or the region change while the field shows, the text is written again from date(); a typed
/// entry and a composition are kept. The date stays and no signal is emitted. An entry is read,
/// and its error's dates written, in the format it was typed in; the region's new format applies
/// once the entry is committed, dropped, deleted or replaced as a whole (typed or pasted over, set
/// by a screen reader). Undo brings an entry back in the format it was typed in.
///
/// Invalid text: the text field and the DateField both get the reason as
/// Widget::setInvalidReason, so both have WidgetState::Invalid (`:invalid` in theme files; the
/// built-in themes draw the field's border in the danger colour) and the text field's
/// accessibility description gives the reason, in the language of Context::strings() (it follows
/// a change of it), in English: "Not a date (expected 2026-12-31)"
/// (December 31 of this year as format() writes it), "Before the earliest date 2026-01-01" or
/// "After the latest date 2026-12-31" (dates in format()). The next commit that succeeds, and
/// setDate, setFormat and setRange, clear it. They clear only a reason the DateField set and
/// that still holds: a reason another writer gave the text field since (a PropertyGrid refusal)
/// stays, and a reason the app gave the DateField itself is neither replaced nor cleared,
/// also when it says the same.
///
/// Accessibility: name the DateField as any widget (setLabeledBy, setAccessibleName or
/// setLabel). It is a Group of that name, and the text field, which takes the focus, a TextField
/// of the same name, else of its placeholder, else "Date" (Context::strings()); a name or label given to textField()
/// itself wins. The text field is expandable (expanded while the popup is open), with Expand while
/// closed and Collapse while open, as ComboBox; the button is a Button named "Choose date"
/// (Context::strings()).
///
/// Lifetime: the popup belongs to the window's overlay, made on the first open. Destroying the
/// DateField removes it; moving the DateField to another window drops it (the next open makes a
/// new one). Handlers of dateChanged may remove or destroy the DateField.
class DateField : public Widget {
public:
    /// The button's width.
    static constexpr float kButtonWidth = 28;
    /// The space between the text field and the button.
    static constexpr float kGap = 4;

    /// Starts with `date` (nullopt: empty) in the format "YYYY-MM-DD", or the region's once it is
    /// in a window and laid out.
    explicit DateField(std::optional<Date> date = std::nullopt);
    ~DateField() override;

    /// Shows `d` (nullopt: an empty field), clamped into the range; an invalid date is ignored.
    /// Clears the invalid state. Emits nothing.
    DateField& setDate(std::optional<Date> d);
    /// The last committed (or set) date; nullopt while empty.
    std::optional<Date> date() const { return date_; }
    /// The Date::format and Date::parse pattern the field shows and reads, over the region's
    /// (Region::dateFormat, "YYYY-MM-DD" by default) from then on. Rewrites the text from date(),
    /// clears the invalid state and rebuilds the typing filter. Emits nothing.
    DateField& setFormat(std::string pattern);
    /// The pattern in use: setFormat's, or the region's as of the last update; while the text is a
    /// typed entry, the one it was typed in.
    const std::string& format() const { return format_; }
    /// The earliest and latest dates a commit accepts (nullopt: no limit), as Calendar::setRange:
    /// an invalid bound counts as none, and a minimum later than the maximum is swapped with it.
    /// A date outside the new range is clamped into it, silently; the invalid state clears.
    DateField& setRange(std::optional<Date> min, std::optional<Date> max);
    /// The earliest date, if limited.
    std::optional<Date> minimum() const { return min_; }
    /// The latest date, if limited.
    std::optional<Date> maximum() const { return max_; }

    /// Opens the Calendar popup (committing the typed text first). A no-op without a window,
    /// while disabled, while the text field is read-only, or while open.
    void open();
    /// Closes the popup without committing. A no-op unless open.
    void close();
    /// Whether the popup is open.
    bool isOpen() const;

    /// The text field (for a placeholder, a tooltip or a narrower filter). Its `committed` has the raw
    /// text, which may be no date: use dateChanged for the date.
    TextField& textField() const;
    /// The button that opens the popup.
    Button& button() const { return *button_; }
    /// The popup's Calendar, made on the first open (null before).
    Calendar* calendar() const;

    /// Widget::setTooltip, returning this type for fluent chains.
    DateField& setTooltip(std::string text) {
        Widget::setTooltip(std::move(text));
        return *this;
    }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    DateField& setTooltip(RichText text) {
        Widget::setTooltip(std::move(text));
        return *this;
    }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    DateField& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }

    /// The user committed another date (typed text, the popup): the new date, or nullopt for an
    /// empty field.
    Signal<std::optional<Date>> dateChanged;

    /// Connects fn to dateChanged.
    DateField& onDateChanged(std::function<void(std::optional<Date>)> fn) {
        dateChanged.connect(std::move(fn));
        return *this;
    }

    std::string_view typeName() const override { return "DateField"; }
    /// The text field's size, plus kGap and kButtonWidth across.
    Size measure(Size available) override;
    /// The text field first, the button at the end edge (the right one, or the left one in a
    /// right-to-left layout), both the full height.
    void arrange(Rect r) override;

protected:
    /// A Group named label().
    void describeAccessibility(AccessInfo& out) const override;
    /// Drops a popup left in another window.
    void windowChanged(Window* old) override;
    /// Writes the text and the invalid reason again. A subclass that overrides it calls
    /// DateField::stringsChanged().
    void stringsChanged() override;
    void afterLayout() override;

private:
    /// What is wrong with the typed text.
    enum class Problem : std::uint8_t { Nothing, NotADate, TooEarly, TooLate };
    /// @cond WB_INTERNAL
    friend class detail::DateText;
    friend class detail::DateCalendar;
    /// @endcond
    /// Commits the text field's text (Enter, blur, opening the popup).
    void commitText();
    /// Commits `d` from the popup: closes it, shows `d`, emits dateChanged when it changed.
    void pick(Date d);
    /// Shows `d` (already checked) in the text field and clears the invalid state.
    void show(std::optional<Date> d);
    /// Marks the text field and the DateField invalid (Widget::setInvalidReason); Nothing clears the
    /// reasons this DateField set, where they still hold.
    void setInvalid(Problem problem);
    std::string reasonText(Problem problem) const;
    /// Takes the region's format, unless the app set one.
    void syncFormat();
    /// Reads the text in `format` from now on. The text stays.
    void readIn(const std::string& format);
    /// Takes the strings' language, the date names and the region's format as they are now. It
    /// waits for the end of a composition, and with the format for that of an entry.
    void followRegion();
    /// Clamps `d` into the range.
    Date clampToRange(Date d) const;
    void rebuildFilter();
    void dropPopup();

    std::optional<Date> date_;
    std::string format_ = "YYYY-MM-DD";
    bool formatSet_ = false;   ///< format_ is the app's, not the region's
    std::string shown_;        ///< what show() last put in the text field: another text is an entry
    bool followOwed_ = false;  ///< followRegion() waits for the end of a composition or an entry
    std::shared_ptr<const Strings> textsFrom_;  ///< the table followRegion() last read
    Problem problem_ = Problem::Nothing;
    std::optional<Date> min_, max_;
    std::string textReason_;  ///< the invalid reason this DateField last gave its text field
    std::string selfReason_;  ///< the invalid reason this DateField last gave itself
    detail::DateText* text_ = nullptr;
    Button* button_ = nullptr;
    Popup* popup_ = nullptr;
    ScopedConnection popupGone_;
};

/// A time entry in segments: hours, minutes, seconds (setShowSeconds) and AM/PM (setTwelveHour),
/// drawn as text ("14:05", "14:05:00", "2:05 PM": 24-hour hours with two digits, 12-hour hours
/// without a leading zero, minutes and seconds with two). typeName "TimeField", focusable, part
/// "segment": each segment's box, drawn Focused (`:focus`) for the current segment while the
/// field has focus (the built-in themes fill it with the selection colour), Disabled while
/// disabled. Each number segment is as wide as "00" (or its text, when wider) and the AM/PM
/// segment as its wider name, plus the segment part's padding; the separators (":" and a space
/// before AM/PM) are drawn in the field's own style. It measures the segments in a row plus the
/// padding. A wider field has them where the layout starts, so at the right in a right-to-left
/// layout; their order stays, the hours at the left.
///
/// The value is `std::optional<TimeOfDay>`: nullopt while the field is empty, which is how it starts. An
/// empty field shows "--" in each number segment and the AM name, all in the foreground of the
/// part "placeholder" (built-in: textMuted), and text() is "".
///
/// setTime, setRange, setShowSeconds and setTwelveHour emit nothing. Each user change of time()
/// emits timeChanged once. While focused:
/// - Left and Right move to the segment on that side, in both layouts (used at the ends too). A
///   click on a segment makes it the current one.
/// - Up and Down step the current segment by one, wrapping within it with no carry: minute 59
///   goes to 0 and the hour stays; the 12-hour hour runs 12, 1, ..., 11 and keeps AM or PM. On
///   the AM/PM segment they switch the half (the hour moves by 12). The mouse wheel steps the
///   same way (a notch a step; up increments).
/// - Digits (text input) type into the current segment: the first digit sets it at once, and a
///   second digit typed within kTypePause seconds completes a two-digit value and moves to the
///   next segment. A first digit no two-digit value can start (above 2 for 24-hour hours, above
///   1 for 12-hour hours, above 5 for minutes and seconds) moves on at once. A second digit that
///   would pass the segment's range starts the segment again with that digit. A 12-hour hour of
///   0 is not set. After a pause, or Left or Right, the next digit starts afresh. On the AM/PM
///   segment, the first letter of the AM or PM name (ASCII case ignored) picks that half.
/// - In an empty field the first digit, letter or step starts from the earliest time of the range, else
///   from 00:00, and then applies to the current segment.
/// - Delete and Backspace empty the field, which emits nullopt, and make the hours current, so a
///   time typed next is read from its start. With setClearable(false) they do nothing.
/// The keys with Ctrl, Alt or Super are left alone.
///
/// The range (setRange): time() is always nullopt or a time in it.
/// - An entry outside it, typed or picked with the AM/PM letters, shows but isn't committed: time()
///   keeps the last good time. The first of two digits commits at once when it gives a time in the
///   range, as it does without one. When the second then gives a time outside, time() goes back to
///   what it was before that first digit, and timeChanged reports it: with a latest time of 17:30,
///   "18" typed over 14:05 emits 01:05 and then 14:05. Another time or range the app sets between the
///   two stands. So does the first digit's time when no second one follows.
/// - The field gets the reason as Widget::setInvalidReason (WidgetState::Invalid, `:invalid` in theme
///   files; the built-in themes draw the border in the danger colour). A segment typed to its end, and
///   Right or a move to a later segment, give it only when no value of the segments still to come
///   could bring the time into the range: "2" for 2:00 PM gives none on a 12-hour clock from 9 AM,
///   since P may follow. Left or a move to an earlier segment, Enter, a step, and the focus leaving
///   give it at once; the entry and the reason then stay. The first of two digits gives none, since
///   "1" may be on its way to "10", and clears that of the entry before it, unless nothing typed
///   after it could help: then the reason is its own.
/// - The reason is, in English, "Before the earliest time 09:00", "After the latest time 17:30" or,
///   for a range over midnight, "Not between 22:00 and 06:00", in the field's own clock format and
///   the language of Context::strings() (it follows a change of it). The next entry in the range,
///   emptying the field, setTime, setRange, setShowSeconds and setTwelveHour clear it; the setters
///   show time() again. A reason the app gave the field is neither replaced nor cleared, also when it
///   says the same.
/// - A step goes to the next value of its segment that the range has a time for. The segments after
///   it change as little as that needs, those before it never: from 09:30 on, an hour down from
///   10:00 is 09:30. At the range's end it stops, and doesn't wrap. From an entry outside the range
///   a step goes towards it: to the next such value of the segment, else to the end of the range
///   that lies that way; a step away from the range does nothing.
/// - With the seconds hidden, a shown minute is in the range when any second of it is, and time()
///   takes the nearest of them. So with a latest time of 17:30:15, "17:30" typed is 17:30:00, and
///   with an earliest one of 09:00:30, "09:00" is 09:00:30.
///
/// Accessibility (in the language of Context::strings(); here in English): one SpinButton node
/// (name label(), else "Time"; value text(), so none while empty; description
/// the current segment, "Hours", "Minutes", "Seconds" or "AM/PM", and while the field has an invalid
/// reason that too, "Hours. Before the earliest time 09:00"; setAccessibleDescription wins over
/// both). Increment and Decrement step the current segment, as Up and Down.
///
/// Handlers of timeChanged may change, remove or destroy the TimeField.
class TimeField : public Widget {
public:
    /// The pause, in seconds of Context::time(), after which a digit starts its segment afresh.
    static constexpr double kTypePause = 1.0;

    /// Starts with `time` (nullopt, or an invalid time: empty).
    explicit TimeField(std::optional<TimeOfDay> time = std::nullopt);

    /// Shows `t` (nullopt: an empty field, whatever clearable() says), moved to the nearer end of
    /// the range when it lies outside; an invalid time is ignored. Clears the invalid state.
    /// Emptying a field that showed a time makes the hours current, as Delete does. Emits nothing.
    /// The time that the field has and shows changes nothing, so a handler of timeChanged may write
    /// each time back while the user types; an entry outside the range stays then too. Outside such a
    /// handler setTime(time()) replaces that entry, and empties the field when time() is nullopt.
    TimeField& setTime(std::optional<TimeOfDay> t);
    /// The last committed (or set) time; nullopt while empty. The seconds are kept (and settable)
    /// while hidden.
    std::optional<TimeOfDay> time() const { return time_; }
    /// Whether Delete and Backspace empty the field (default true). Turning it off leaves an empty
    /// field empty.
    TimeField& setClearable(bool on);
    /// Whether the user can empty the field.
    bool clearable() const { return clearable_; }
    /// The earliest and latest times that are accepted, both included (nullopt: no limit).
    /// An `earliest` later than `latest` is a range over midnight: 22:00 to 06:00 takes 23:15 and
    /// 05:00 (DateField::setRange swaps such ends instead). Equal ends allow that one time. The
    /// seconds count, also while hidden. An invalid bound counts as none. A time outside the new
    /// range is moved to its nearer end, silently; an empty field stays empty; the invalid state
    /// clears. Giving the range that is already set is setTime(time()): it replaces an entry outside
    /// the range, except in a handler of timeChanged, and otherwise changes nothing.
    TimeField& setRange(std::optional<TimeOfDay> earliest, std::optional<TimeOfDay> latest);
    /// The earliest time, if limited. Later than latest() for a range over midnight.
    std::optional<TimeOfDay> earliest() const { return earliest_; }
    /// The latest time, if limited.
    std::optional<TimeOfDay> latest() const { return latest_; }
    /// Whether a seconds segment shows (default false).
    TimeField& setShowSeconds(bool on);
    /// Whether the seconds show.
    bool showSeconds() const { return seconds_; }
    /// Whether the hours run 12, 1, ..., 11 with an AM/PM segment (default false: 0 to 23).
    TimeField& setTwelveHour(bool on);
    /// Whether the clock is 12-hour.
    bool twelveHour() const { return twelve_; }
    /// This field's own AM/PM segment names, over the process-wide dateNames().amPm (the
    /// default: "AM" and "PM" until setDateNames); an empty name keeps the one before (the
    /// field's own, or else the process-wide one).
    TimeField& setAmPmNames(std::string am, std::string pm);
    /// The AM name: the field's own (setAmPmNames), else dateNames().amPm[0].
    const std::string& amName() const;
    /// The PM name: the field's own (setAmPmNames), else dateNames().amPm[1].
    const std::string& pmName() const;

    /// The text shown: "14:05", "14:05:30" with seconds, "2:05 PM" on a 12-hour clock; "" while
    /// empty. An entry outside the range is shown too, while time() is still the one before it.
    std::string text() const;
    /// The number of segments: 2 to 4.
    int segmentCount() const;
    /// The current segment, 0 (the hours) to segmentCount() - 1.
    int currentSegment() const { return current_; }
    /// Makes segment `index` current; an index outside the segments is ignored.
    TimeField& setCurrentSegment(int index);
    /// Segment `index`'s box, in the coordinates of bounds() (empty for an index outside them).
    Rect segmentRect(int index) const;

    /// Widget::setTooltip, returning this type for fluent chains.
    TimeField& setTooltip(std::string text) {
        Widget::setTooltip(std::move(text));
        return *this;
    }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    TimeField& setTooltip(RichText text) {
        Widget::setTooltip(std::move(text));
        return *this;
    }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    TimeField& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }

    /// The user changed the time (a step, typed digits, the AM/PM keys, an accessibility action):
    /// the new time, or nullopt for a field that was emptied.
    Signal<std::optional<TimeOfDay>> timeChanged;

    /// Connects fn to timeChanged.
    TimeField& onTimeChanged(std::function<void(std::optional<TimeOfDay>)> fn) {
        timeChanged.connect(std::move(fn));
        return *this;
    }

    std::string_view typeName() const override { return "TimeField"; }
    bool focusable() const override { return true; }
    /// Takes digits (and the AM/PM letters) as text input while enabled.
    bool acceptsTextInput() const override { return enabled(); }
    /// The number keyboard.
    TextInputOptions textInputOptions() const override;
    /// The widest text plus the padding.
    Size measure(Size available) override;
    bool handleEvent(const Event& e) override;

protected:
    /// The segments, each on its "segment" box, and the separators between them.
    void paintContent(Painter& p) override;
    /// {"segment", "placeholder"}.
    std::span<const std::string_view> styleParts() const override;
    /// SpinButton, named label() else "Time", value text().
    void describeAccessibility(AccessInfo& out) const override;
    /// Increment and Decrement step the current segment.
    bool performAccessibilityAction(AccessAction action, const AccessArgs& args) override;
    /// Ends a typed digit's run, and marks an entry outside the range invalid.
    void focusChanged(bool gained) override;
    /// Writes the invalid reason again. A subclass that overrides it calls
    /// TimeField::stringsChanged().
    void stringsChanged() override;

private:
    enum class Seg : std::uint8_t { Hour, Minute, Second, AmPm };
    /// What is wrong with the shown time.
    enum class Problem : std::uint8_t { Nothing, TooEarly, TooLate, Outside };
    Seg segAt(int index) const;
    /// The text of segment `index` for `t` (nullopt: empty).
    std::string segmentText(int index, const std::optional<TimeOfDay>& t) const;
    /// `t` as this field writes it.
    std::string clockText(TimeOfDay t) const;
    /// The range's ends, or the day's where it has none.
    TimeOfDay rangeStart() const { return earliest_.value_or(TimeOfDay{}); }
    TimeOfDay rangeEnd() const { return latest_.value_or(TimeOfDay{23, 59, 59}); }
    bool inRange(TimeOfDay t) const;
    /// The time of the range nearest to `t` among those in the same `span` seconds of the day (an
    /// hour, a minute); nullopt when that holds none.
    std::optional<TimeOfDay> nearest(TimeOfDay t, int span) const;
    /// The time to commit for the shown `t`: itself, with the seconds moved into the range while
    /// they are hidden; nullopt when it is outside.
    std::optional<TimeOfDay> accepted(TimeOfDay t) const { return nearest(t, seconds_ ? 1 : 60); }
    /// Where an entry in an empty field starts.
    TimeOfDay startTime() const;
    /// Steps the current segment by `delta`; emits timeChanged when the time changed.
    void step(int delta);
    /// `t` with its segment `seg` one step up or down (`dir` 1 or -1); `t` when there is none.
    TimeOfDay stepped(TimeOfDay t, Seg seg, int dir) const;
    /// Shows `t` from the user, and commits it when it is in the range; outside it, gives back the
    /// time from before the digit run. Emits timeChanged when the time changed. The segments from
    /// `open` on are still to come: a time that they can bring into the range gets no reason.
    void enter(TimeOfDay t, int open);
    /// enter() for the first of two digits.
    void enterDigit(TimeOfDay t);
    /// Commits `t` and the problem of what is shown; emits timeChanged when the time changed.
    void commit(std::optional<TimeOfDay> t, Problem problem);
    /// Shows `t`, in the segments alone.
    void display(const std::optional<TimeOfDay>& t);
    /// Whether some value of the segments from `open` on brings `t` into the range.
    bool canFit(TimeOfDay t, int open) const;
    /// Why `t`, a time outside the range, is refused.
    Problem problemOf(TimeOfDay t) const;
    /// Delete and Backspace.
    void clear();
    /// Shows `t` (already checked) and clears the invalid state.
    void show(std::optional<TimeOfDay> t);
    /// Ends a typed digit's run: what it committed stands.
    void endRun();
    /// Ends the run, and gives an entry outside the range its reason unless the segments from `open`
    /// on can bring it in.
    void settle(int open);
    void internalDescribeInvalid(std::string& out, const std::string& reason) const override;
    /// The current segment's name, for a screen reader.
    const std::string& segmentName() const;
    /// Gives the field the reason (Widget::setInvalidReason); Nothing clears the one this
    /// TimeField set, where it still holds.
    void setInvalid(Problem problem);
    std::string reasonText(Problem problem) const;
    /// Writes the reason again in the strings' language and the field's clock format.
    void rewordReason();
    /// One typed character.
    void typeChar(char32_t c);
    /// Sets the current segment to the typed value `v` (in the segment's own terms); false when
    /// `v` is outside its range.
    bool setTyped(int v, TimeOfDay& t) const;
    /// The segment style in `state` (Focused, Disabled), cached.
    const Style& segmentStyle(WidgetStates state) const;
    /// The layout of the text: each segment's box from the text's left.
    struct Piece {
        float x = 0, w = 0;
    };
    std::array<Piece, 4> layoutSegments() const;
    /// The box of the whole text, segments and separators, which stands where the layout starts.
    Rect textBox(const std::array<Piece, 4>& pieces) const;

    std::optional<TimeOfDay> time_;
    std::optional<TimeOfDay> shown_;  ///< what the segments show: time_, or an entry outside the range
    std::optional<TimeOfDay> earliest_, latest_;
    Problem problem_ = Problem::Nothing;
    std::string reason_;  ///< the invalid reason this TimeField last gave itself
    bool clearable_ = true;
    bool seconds_ = false, twelve_ = false;
    std::string am_, pm_;  ///< setAmPmNames (empty: dateNames().amPm)
    int current_ = 0;
    int pending_ = -1;            ///< the first digit typed into the current segment, or -1
    double pendingAt_ = 0;        ///< Context::time() of that digit
    /// time_ from before the digit run, to give back when its entry is refused; none once the app
    /// set another time or range.
    std::optional<std::optional<TimeOfDay>> beforeRun_;
    bool telling_ = false;        ///< timeChanged is being emitted
    float wheel_ = 0;             ///< wheel notches not yet stepped
    struct StyleCache {
        const Theme* theme = nullptr;
        std::uint64_t generation = 0, skins = 0;
        std::string tag;
        std::array<std::optional<Style>, 4> styles;  ///< by Focused and Disabled
    };
    mutable StyleCache cache_;
};

/// @}

}  // namespace wb
