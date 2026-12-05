#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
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
/// part's background and radius, growing from the setFillFrom edge (default Left) inside the
/// content box. Built-in rules: the track $border, fill $primary, lag $warning, gain $success,
/// radius 3.
///
/// A value change only repaints: it never relayouts, starts no Animator instance and allocates
/// nothing. The bar ticks (Widget::tick) only while a tween runs, and sleeps (no repaint) while
/// every running tween only waits out its delay (Widget::sleepTicking). Outside a window (before
/// it is added) a value change snaps every bar, as setValueImmediate does.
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
    /// The edge the bars grow from; default Edge::Left (Top and Bottom fill vertically).
    ValueBar& setFillFrom(Edge e);
    Edge fillFrom() const { return edge_; }
    /// Widget::setTooltip, returning this type for fluent chains.
    ValueBar& setTooltip(std::string text) { Widget::setTooltip(std::move(text)); return *this; }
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

private:
    float clampValue(float v) const;
    /// Repaints, and ticks while a tween runs (snapping both outside a window).
    void changed();

    float min_ = 0, max_ = 1, value_ = 0;
    float fillSeconds_ = kDefaultFillSeconds, lagDelay_ = kDefaultLagDelay, lagSeconds_ = kDefaultLagSeconds;
    Easing easing_{Ease::OutCubic};
    Edge edge_ = Edge::Left;
    Tween fill_{}, trail_{};
};

/// An integer that counts to each new value: a score, a coin total, a damage number.
///
/// setValue counts from the displayed value to the new one over seconds() along the easing
/// (interpolated in double, clamped to [INT64_MIN, INT64_MAX]; the last frame shows the exact
/// value). The text is prefix + digits + suffix: '-' before the digits of a negative value and,
/// with grouping on, ',' between every three digits. It is drawn right-aligned in the content box
/// in style().foreground and font, one character at a time from cached single-character shapes,
/// so counting neither relayouts nor allocates once every character has been drawn once.
///
/// measure() reserves room for max(reserveDigits, the digits of value(), the digits of the
/// displayed value) digits at the widest digit's advance, plus their separators (with grouping),
/// a '-' (only while either value is negative), the prefix, the suffix and the padding. setValue
/// invalidates the layout only when that reserve grows, so a count never relayouts. An easing
/// that overshoots (OutBack) may draw past the reserve for a moment.
class Counter : public Widget {
public:
    static constexpr float kDefaultSeconds = 0.6f;

    Counter() : Counter(0) {}
    explicit Counter(std::int64_t value);

    /// Counts to v (from the displayed value). Outside a window it jumps there.
    Counter& setValue(std::int64_t v);
    /// Shows v at once, stopping a count in progress.
    Counter& setValueImmediate(std::int64_t v);
    std::int64_t value() const { return value_; }
    std::int64_t displayedValue() const { return displayed_; }
    /// prefix + the displayed value's digits + suffix.
    std::string_view displayedText() const { return text_; }
    /// Ignored when negative or not finite; 0 jumps. Applies from the next setValue.
    Counter& setSeconds(float s);
    float seconds() const { return seconds_; }
    /// Default Ease::OutCubic. Applies from the next setValue.
    Counter& setEasing(Easing e);
    /// ',' between every three digits. Default off.
    Counter& setGrouping(bool on);
    /// Text drawn before and after the digits (default empty). Relayouts.
    ///@{
    Counter& setPrefix(std::string s);
    Counter& setSuffix(std::string s);
    ///@}
    /// The fewest digits measure() reserves, clamped to [1, 19]. Default 1.
    Counter& setReserveDigits(int n);
    /// Widget::setTooltip, returning this type for fluent chains.
    Counter& setTooltip(std::string text) { Widget::setTooltip(std::move(text)); return *this; }
    Size measure(Size available) override;
    std::string_view typeName() const override { return "Counter"; }
    Role role() const override { return Role::Label; }

protected:
    /// AccessRole Text, named by label(), its value displayedText().
    void describeAccessibility(AccessInfo& out) const override;
    void paintContent(Painter& p) override;
    bool tick(float dt) override;

private:
    /// Writes the displayed value's sign and digits into digits_ and rebuilds text_.
    void format();
    /// Invalidates the layout when the reserve measure() would take grows past the last one.
    void checkReserve();
    void reserveText();

    std::int64_t value_ = 0, displayed_ = 0, from_ = 0;
    float seconds_ = kDefaultSeconds;
    Easing easing_{Ease::OutCubic};
    Tween progress_{};  ///< 0 to 1, eased
    bool grouping_ = false;
    int reserveDigits_ = 1;
    /// What the last measure() reserved (digits and whether a sign).
    int reservedDigits_ = 0;
    bool reservedSign_ = false;
    std::string prefix_, suffix_;
    std::array<char, 32> digits_{};  ///< sign and digits (grouped), not terminated
    std::size_t digitCount_ = 0;
    std::string text_;
};

/// @}

}  // namespace wb
