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
///   in the same update; focus changes run no user code) commit the text: empty text commits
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

    /// The text field (for a placeholder, a tooltip or a narrower filter).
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
/// setTime, setShowSeconds and setTwelveHour emit nothing. Each user change of the time emits
/// timeChanged once. While focused:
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
/// The keys with Ctrl, Alt or Super are left alone.
///
/// Accessibility (in the language of Context::strings(); here in English): one SpinButton node
/// (name label(), else "Time"; value text(); description
/// the current segment, "Hours", "Minutes", "Seconds" or "AM/PM"). Increment and Decrement step
/// the current segment, as Up and Down.
class TimeField : public Widget {
public:
    /// The pause, in seconds of Context::time(), after which a digit starts its segment afresh.
    static constexpr double kTypePause = 1.0;

    /// Starts at `time` (an invalid time counts as 00:00:00).
    explicit TimeField(TimeOfDay time = {});

    /// Shows `t`; an invalid time is ignored. Emits nothing.
    TimeField& setTime(TimeOfDay t);
    /// The time. The seconds are kept (and settable) while hidden.
    TimeOfDay time() const { return time_; }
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

    /// The text shown: "14:05", "14:05:30" with seconds, "2:05 PM" on a 12-hour clock.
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

    /// The user changed the time (a step, typed digits, the AM/PM keys, an accessibility action).
    Signal<TimeOfDay> timeChanged;

    /// Connects fn to timeChanged.
    TimeField& onTimeChanged(std::function<void(TimeOfDay)> fn) {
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
    /// {"segment"}.
    std::span<const std::string_view> styleParts() const override;
    /// SpinButton, named label() else "Time", value text().
    void describeAccessibility(AccessInfo& out) const override;
    /// Increment and Decrement step the current segment.
    bool performAccessibilityAction(AccessAction action, const AccessArgs& args) override;
    /// Ends a typed digit's run.
    void focusChanged(bool gained) override;

private:
    enum class Seg : std::uint8_t { Hour, Minute, Second, AmPm };
    Seg segAt(int index) const;
    /// The text of segment `index`.
    std::string segmentText(int index) const;
    /// Steps the current segment by `delta`, wrapping; emits timeChanged when it changed.
    void step(int delta);
    /// Applies `t` from the user: emits timeChanged when it changed.
    void userSet(TimeOfDay t);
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

    TimeOfDay time_{};
    bool seconds_ = false, twelve_ = false;
    std::string am_, pm_;  ///< setAmPmNames (empty: dateNames().amPm)
    int current_ = 0;
    int pending_ = -1;            ///< the first digit typed into the current segment, or -1
    double pendingAt_ = 0;        ///< Context::time() of that digit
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
