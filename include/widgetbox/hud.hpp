#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include "widgetbox/animation.hpp"
#include "widgetbox/easing.hpp"
#include "widgetbox/minimap.hpp"
#include "widgetbox/transients.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/world_anchor.hpp"

namespace wb {

/// @addtogroup game
/// @{

/// A game-style value bar: a health or mana bar whose fill eases to each new value, with a
/// second bar that shows what a change took or gave.
///
/// A decrease (a hit): the fill eases to the new value over fillSeconds; the trailing value
/// holds at the highest of its own value and the fill's until fillSeconds + lagDelay after the
/// latest hit (a further hit restarts the hold from that hit), then eases to the new value over
/// lagSeconds. An increase (a heal): the trailing value jumps to the new value (unless it is
/// still above it from a hit: it then stays, ending at the new value on its own schedule); the
/// fill holds for lagDelay, then eases to it over lagSeconds. Only hits restart a hold: a heal
/// while the fill already heads up (regeneration) keeps its remaining delay or its progress, and
/// a heal while the fill still drains keeps the drain's pace.
///
/// Paint: the track (the widget's own background and radius, as every widget), then the part
/// "gain" from the fill up to min(value(), trailing) and the part "lag" from max(fill, value())
/// up to the trailing value, then the part "fill" up to the fill, each a rounded rect in its
/// part's background and radius, growing from the fillFrom() edge inside the
/// content box. Built-in rules: the track $border, fill $primary, lag $warning, gain $success,
/// radius 3.
///
/// A value change only repaints: it never relayouts, starts no Animator instance and allocates
/// nothing. The bar ticks (Widget::tick) only while a tween runs, and sleeps (no repaint) while
/// every running tween only waits out its delay (Widget::sleepTicking). Outside a window (before
/// it is added) a value change snaps every bar, as setValueImmediate does.
///
/// While it is not drawn (hidden, or an ancestor is, or scaled to nothing) neither its tweens nor a
/// new value ask for a frame or wake the app (Widget::ticksWhenHidden is false). Its time still
/// passes: shown again, it looks as if it had been awake. Until the next update displayedValue() and
/// trailingValue() can be older than that; value() is always right. A subclass inherits this: one
/// whose tick() does more than move what is seen overrides ticksWhenHidden() to return true.
class ValueBar : public Widget {
public:
    static constexpr float kDefaultFillSeconds = 0.15f, kDefaultLagDelay = 0.4f, kDefaultLagSeconds = 0.5f;

    ValueBar() = default;

    /// Ignored when maximum <= minimum or either end is not finite. Defaults to 0..1. value() is
    /// clamped into the new range and every bar snaps to it.
    ValueBar& setRange(float minimum, float maximum);
    /// Clamped to the range; NaN is ignored. Starts the fill and trailing tweens described above.
    ValueBar& setValue(float v);
    /// Clamped; NaN is ignored. The fill and the trailing value jump to v (no lag, no gain).
    ValueBar& setValueImmediate(float v);
    float value() const { return value_; }
    float minimum() const { return min_; }
    float maximum() const { return max_; }
    /// The fill's current value and the trailing (lag or gain) value's, in the range's units.
    float displayedValue() const { return fill_.value(); }
    float trailingValue() const { return trail_.value(); }
    /// Seconds; ignored when any is negative or not finite. Applies from the next value change.
    ValueBar& setTiming(float fillSeconds, float lagDelay, float lagSeconds);
    /// The curve of every tween; default Ease::OutCubic. Applies from the next value change.
    ValueBar& setEasing(Easing e);
    /// The edge the bars grow from (Top and Bottom fill vertically): a real side, whatever the layout's
    /// direction. Until it is called they grow from the side where the layout starts, the left one,
    /// or the right one in a right-to-left layout.
    ValueBar& setFillFrom(Edge e);
    /// The edge in force: the one set, else the side where the layout starts now.
    Edge fillFrom() const;
    /// Widget::setTooltip, returning this type for fluent chains.
    ValueBar& setTooltip(std::string text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    ValueBar& setTooltip(RichText text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    ValueBar& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }
    /// {160, 8} plus the padding.
    Size measure(Size available) override;
    std::string_view typeName() const override { return "ValueBar"; }
    Role role() const override { return Role::ProgressBar; }

protected:
    /// AccessRole ProgressBar, named by label(), with the range {min, max, value()} (the target,
    /// not the tween's displayed value) and the value text "NN%" (its place in the range, rounded).
    void describeAccessibility(AccessInfo& out) const override;
    void paintContent(Painter& p) override;
    /// {"fill", "lag", "gain"}.
    std::span<const std::string_view> styleParts() const override;
    bool tick(float dt) override;
    /// false: see the class comment.
    bool ticksWhenHidden() const override { return false; }

private:
    float clampValue(float v) const;
    /// Repaints, and ticks while a tween runs (snapping both outside a window).
    void changed();

    float min_ = 0, max_ = 1, value_ = 0;
    float fillSeconds_ = kDefaultFillSeconds, lagDelay_ = kDefaultLagDelay, lagSeconds_ = kDefaultLagSeconds;
    Easing easing_{Ease::OutCubic};
    std::optional<Edge> edge_;  ///< unset: the side where the layout starts
    Tween fill_{}, trail_{};
    float ahead_ = 0;  ///< seconds of the next tick's dt that setValue has applied already
};

/// How a Counter reads its number as a time: seconds shown as m:ss, m:ss.fff or h:mm:ss.
enum class CounterTime {
    Off,           ///< a plain number with decimals() places (not `None`: X11 defines a `None` macro)
    MinSec,        ///< m:ss (whole seconds; minutes past 59 keep counting)
    MinSecMillis,  ///< m:ss.fff (milliseconds after the decimal separator)
    HourMinSec,    ///< h:mm:ss (whole seconds)
};

/// A number that counts to each new value: a score, a coin total, a damage number, a timer.
///
/// The value is a double: setNumber sets it, and the integer setValue is the same value
/// (setValue(n) equals setNumber(n), but value() keeps an integer given to setValue exact across
/// the whole int64 range). A number outside the int64 range clamps to it; NaN is ignored.
///
/// setValue and setNumber count from the displayed value to the new one over seconds() along the
/// easing (interpolated in double; the last frame shows the exact value). The text is prefix +
/// the formatted number + suffix:
/// - CounterTime::Off: '-' before a negative value, its integer part (with grouping on,
///   groupSeparator() between every three digits) and, with decimals() > 0, decimalSeparator()
///   and that many digits. It is rounded half away from zero at decimals() places: the value times
///   10^decimals() is rounded as a whole (below 2^53), so a half that a double holds a hair under,
///   such as 1.995 at 2 places, rounds up as 0.125 does; a value that rounds to zero has no '-'.
/// - A time format reads the value as seconds, with a leading '-' when negative; decimals and
///   grouping do not apply. MinSec and HourMinSec round to whole seconds at rest and, while a
///   count runs, show the whole seconds passed (the magnitude truncated). MinSecMillis rounds to
///   milliseconds, written after decimalSeparator(), by the same rule (59.9995 shows 1:00.000):
///   a rounding carry reaches the seconds, minutes and hours.
///
/// It is drawn right-aligned in the content box, in a right-to-left layout too (its last digit stays put, and
/// the prefix stays left of the number), in style().foreground and font, one digit or
/// separator at a time from cached shapes, so counting neither relayouts nor allocates once every
/// piece has been drawn once.
///
/// measure() reserves room for max(reserveDigits, the integer-part digits of value() and of the
/// displayed value) digits at the widest digit's advance (for a time, the digits of the leading
/// field: minutes or hours), plus their group separators, the decimal separator and decimals or
/// the time's fixed fields and separators, a '-' (only while either value shows one), the prefix,
/// the suffix and the padding. So values with the same number of integer digits measure the same.
/// A new value invalidates the layout only when that reserve grows, so a count never relayouts. An
/// easing that overshoots (OutBack) may draw past the reserve for a moment.
///
/// While it is not drawn (hidden, or an ancestor is, or scaled to nothing) neither a count nor a new
/// value asks for a frame or wakes the app (Widget::ticksWhenHidden is false), except that a value
/// which needs more room lays out where that room still counts. The time still passes: shown again, it
/// shows what it would have counted to. Until the next update displayedValue() and displayedText() can
/// be older than that; value() and number() are always right. A subclass inherits this: one whose
/// tick() does more than move what is seen overrides ticksWhenHidden() to return true.
class Counter : public Widget {
public:
    static constexpr float kDefaultSeconds = 0.6f;
    /// The most decimals setDecimals takes.
    static constexpr int kMaxDecimals = 6;

    Counter() : Counter(0) {}
    explicit Counter(std::int64_t value);

    /// Counts to v (from the displayed value). Outside a window it jumps there.
    Counter& setValue(std::int64_t v);
    /// Shows v at once, stopping a count in progress.
    Counter& setValueImmediate(std::int64_t v);
    /// The value rounded half away from zero (exact for a value given to setValue).
    std::int64_t value() const { return value_; }
    /// The displayed value rounded half away from zero, clamped to the int64 range.
    std::int64_t displayedValue() const { return displayed_; }
    /// Counts to v like setValue. NaN is ignored; beyond the int64 range it clamps.
    Counter& setNumber(double v);
    /// Shows v at once like setValueImmediate. NaN is ignored; beyond the int64 range it clamps.
    Counter& setNumberImmediate(double v);
    /// The value as a double.
    double number() const { return target_; }
    /// prefix + the formatted displayed value + suffix.
    std::string_view displayedText() const { return text_; }
    /// Ignored when negative or not finite; 0 jumps. Applies from the next setValue.
    Counter& setSeconds(float s);
    float seconds() const { return seconds_; }
    /// Default Ease::OutCubic. Applies from the next setValue.
    Counter& setEasing(Easing e);
    /// groupSeparator() between every three digits of the integer part. Default off.
    Counter& setGrouping(bool on);
    /// The text between digit groups. Without a call it is the region's (Context::region(), ","
    /// by default); the text set here wins over every region. Empty turns grouping off, like
    /// setGrouping(false). Where one of the two separators is set here and the region's other one
    /// is the same, the region's becomes "." (or "," when the set one is "."), as in Region.
    /// Relayouts.
    Counter& setGroupSeparator(std::string s);
    /// The text before the decimals and a time's milliseconds. Without a call it is the region's
    /// (Context::region(), "." by default); the text set here wins over every region. Relayouts.
    Counter& setDecimalSeparator(std::string s);
    /// The digits after the decimal separator, clamped to [0, kMaxDecimals]. Default 0. Not used
    /// by a time format. Relayouts.
    Counter& setDecimals(int n);
    /// The digits after the decimal separator (setDecimals).
    int decimals() const { return decimals_; }
    /// Reads the value as seconds (default CounterTime::Off). Relayouts.
    Counter& setTimeFormat(CounterTime t);
    /// How the value reads as a time (setTimeFormat).
    CounterTime timeFormat() const { return time_; }
    /// Text drawn before and after the digits (default empty). Relayouts.
    ///@{
    Counter& setPrefix(std::string s);
    Counter& setSuffix(std::string s);
    ///@}
    /// The fewest integer-part digits measure() reserves, clamped to [1, 19]. Default 1.
    Counter& setReserveDigits(int n);
    /// Widget::setTooltip, returning this type for fluent chains.
    Counter& setTooltip(std::string text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    Counter& setTooltip(RichText text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    Counter& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }
    Size measure(Size available) override;
    std::string_view typeName() const override { return "Counter"; }
    Role role() const override { return Role::Label; }

protected:
    /// AccessRole Text, named by label(), its value displayedText().
    void describeAccessibility(AccessInfo& out) const override;
    void paintContent(Painter& p) override;
    bool tick(float dt) override;
    /// false: see the class comment.
    bool ticksWhenHidden() const override { return false; }
    /// Takes the region's separators, where the app set none. A subclass that overrides it calls
    /// Counter::stringsChanged().
    void stringsChanged() override;

private:
    /// Takes the region's separators, where the app set none, and writes the text again when they
    /// changed.
    void followRegion();
    /// A value split for display: its sign, whole units (seconds for a time) and the digits after
    /// the decimal separator.
    struct Parts {
        bool negative = false;
        std::uint64_t whole = 0;
        std::uint32_t fraction = 0;
        bool operator==(const Parts&) const = default;
    };
    static constexpr std::size_t kMaxPieces = 40;

    /// Starts a count (or a jump outside a window) to v; exact is v rounded, or the exact integer.
    void setTarget(double v, std::int64_t exact);
    /// Counts on by dt seconds; false at the end.
    bool countOn(float dt);
    /// Shows the target at once.
    void snapToTarget();
    /// x split under the current format; rounded is x rounded to int64 (exact when it came from
    /// setValue). counting truncates whole-second times.
    Parts split(double x, std::int64_t rounded, bool counting) const;
    /// The digits of the leading integer field (the integer part, minutes or hours) of p.
    int leadDigits(const Parts& p) const;
    /// Re-splits the displayed value; rebuilds the text when the parts changed or force is set.
    void refresh(bool counting, bool force);
    /// Writes text_ and the piece offsets from shown_.
    void format();
    /// Invalidates the layout when the reserve measure() would take grows past the last one.
    void checkReserve();
    void reserveText();
    bool groups() const { return grouping_ && !groupSeparator_.empty(); }

    double target_ = 0, shown_ = 0, from_ = 0;
    std::int64_t value_ = 0, displayed_ = 0;
    Parts targetParts_{}, shownParts_{};
    float seconds_ = kDefaultSeconds;
    Easing easing_{Ease::OutCubic};
    Tween progress_{};  ///< 0 to 1, eased
    float ahead_ = 0;   ///< seconds of the next tick's dt that a new value has applied already
    bool grouping_ = false;
    bool groupSet_ = false, decimalSet_ = false;  ///< the app's separators, not the region's
    int decimals_ = 0;
    CounterTime time_ = CounterTime::Off;
    int reserveDigits_ = 1;
    /// What the last measure() reserved (digits and whether a sign).
    int reservedDigits_ = 0;
    bool reservedSign_ = false;
    std::string prefix_, suffix_, groupSeparator_ = ",", decimalSeparator_ = ".";
    /// Where each digit or separator of the formatted value starts in text_; bodyEnd_ ends the last.
    std::array<std::size_t, kMaxPieces> pieceStart_{};
    std::size_t pieceCount_ = 0, bodyEnd_ = 0;
    std::string text_;
};

/// @}

}  // namespace wb
