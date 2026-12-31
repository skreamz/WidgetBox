// The dashboard's own widgets, painted with wb::Painter: the gradient background, a sparkline, a
// line/area chart, a bar chart, a donut, and two small dots (a legend swatch and the pulsing
// "live" marker). The charts measure their text (axis labels, values, the legend) in the chart
// text style, so their margins grow with the font scale.
#pragma once

#include <array>
#include <cstddef>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <widgetbox/easing.hpp>
#include <widgetbox/layout.hpp>
#include <widgetbox/widget.hpp>

namespace dashboard {

// The series colours, the grid lines and the axis text for a theme (dark or light).
struct ChartColors {
    std::array<wb::Color, 5> series;
    wb::Color grid, text, strongText, track;
};
ChartColors chartColors(const wb::Theme& theme);

// --- Decoration ----------------------------------------------------------------------------

// The page: a Row whose background is a soft diagonal gradient with blurred colour blobs (what the
// glass cards blur).
class Backdrop : public wb::Row {
public:
    std::string_view typeName() const override { return "Backdrop"; }

protected:
    void paintContent(wb::Painter& p) override;
};

// A filled circle in a fixed colour, or in the chart series colour `series` of the theme.
class Dot : public wb::Widget {
public:
    explicit Dot(int series, float size = 10) : series_(series), size_(size) {}
    wb::Size measure(wb::Size) override { return {size_, size_}; }
    std::string_view typeName() const override { return "Dot"; }

protected:
    void paintContent(wb::Painter& p) override;

private:
    int series_;
    float size_;
};

// --- Charts --------------------------------------------------------------------------------

// The charts' common base: Role::Image (a named Generic node fails the accessibility check), and
// values that ease toward new data in tick().
class Chart : public wb::Widget {
public:
    wb::Role role() const override { return wb::Role::Image; }

protected:
    // Eases `shown` toward `target` (resizing it first); returns whether it still moves.
    bool ease(std::vector<float>& shown, std::span<const float> target, float dt) const;
    // Starts ticking after a data change (the eased values move toward it).
    void dataChanged();
    bool tick(float dt) override;
    // tick() only moves what is seen: a hidden chart lets the window idle.
    bool ticksWhenHidden() const override { return false; }
    // Called by tick(): ease the widget's values, returning whether any still moves.
    virtual bool step(float dt) = 0;
};

// A small line with a soft area under it and a dot at its last point.
class Sparkline : public Chart {
public:
    explicit Sparkline(int series) : series_(series) {}
    void setData(std::span<const float> values);
    std::size_t pointCount() const { return target_.size(); }
    wb::Size measure(wb::Size) override { return {120, 34}; }
    std::string_view typeName() const override { return "Sparkline"; }

protected:
    void paintContent(wb::Painter& p) override;
    bool step(float dt) override { return ease(shown_, target_, dt); }

private:
    int series_;
    std::vector<float> target_, shown_;
    std::vector<wb::Vec2> pts_;
};

// Two series over the same buckets: "this period" as a line over a gradient area, "previous
// period" as a thinner line, with a y grid, axis labels, a hover guide and per-point tooltips.
// A new bucket slides in from the right.
class LineChart : public Chart {
public:
    LineChart();
    // `shifted`: the data moved one bucket left since the last call (the chart slides it in).
    void setData(std::span<const float> current, std::span<const float> previous, bool shifted);
    void setLabels(std::function<std::string(std::size_t)> axis, std::function<std::string(std::size_t)> point);
    std::size_t pointCount() const { return current_.size(); }
    std::size_t previousCount() const { return previous_.size(); }
    // A point drawn highlighted (the pinned tooltip's), or none.
    void setPinned(std::optional<std::size_t> index);
    // Bucket i's point on the "this period" line (window layout units), as a 1x1 rect.
    wb::Rect pointRect(std::size_t i) const;
    // The span of the x-axis labels last painted (window layout units).
    wb::Rect labelExtent() const { return labelExtent_; }
    // Whether the y-axis labels last painted end before the plot starts.
    bool axisLabelsClear() const { return yLabelsEnd_ <= plot().x; }
    // The tooltip text of bucket i: its label and both values.
    std::string pointText(std::size_t i) const;
    // The axis margins (axisRoom) around a plot of at least kMinPlot.
    wb::Size measure(wb::Size) override;
    void arrange(wb::Rect r) override;
    std::string_view typeName() const override { return "LineChart"; }
    std::optional<wb::TooltipSpot> tooltipAt(wb::Vec2 point) const override;
    bool handleEvent(const wb::Event& e) override;

protected:
    void paintContent(wb::Painter& p) override;
    bool step(float dt) override;

private:
    static constexpr wb::Size kMinPlot{268, 164};
    // Between a y-axis label and the plot, and between the plot and the x-axis labels.
    static constexpr float kYLabelGap = 10, kXLabelGap = 9;
    // The least room above the plot (for the top line's markers) and the room right of it.
    static constexpr float kTop = 10, kRight = 8;
    // The room left of the plot (the widest y-axis label plus its gap), above it (kTop, or half a
    // label line for the top grid line's label) and below it (one x-axis label line plus its
    // gap), measured in the chart text style.
    struct AxisRoom {
        float left = 0, top = 0, bottom = 0;
    };
    AxisRoom axisRoom() const;
    wb::Rect plot() const;
    float scaleMax() const;
    float xOf(std::size_t i) const;
    float yOf(float v) const;
    std::optional<std::size_t> indexAt(float x) const;

    std::vector<float> current_, previous_, shownCurrent_, shownPrevious_;
    std::function<std::string(std::size_t)> axisLabel_, pointLabel_;
    std::optional<std::size_t> hover_, pinned_;
    wb::Tween slide_{};  // 1 -> 0 buckets after a shift
    wb::Rect labelExtent_{};
    float yLabelsEnd_ = 0;  // the right edge of the y-axis labels last painted
    std::vector<wb::Vec2> pts_;
    AxisRoom room_{};  // axisRoom() at the last arrange
};

// Vertical bars with their names below and values above; the largest in the accent colour.
class BarChart : public Chart {
public:
    void setBars(std::vector<std::string> names, std::span<const float> values);
    std::size_t barCount() const { return values_.size(); }
    // The hovered bar (a mouse over its column), and the middle of bar i (window layout units).
    std::optional<std::size_t> hovered() const { return hover_; }
    wb::Vec2 barCentre(std::size_t i) const { return barRect(i, maxValue(), maxValue()).center(); }
    // The value and name lines (barRoom) around bars at least kMinBars tall.
    wb::Size measure(wb::Size) override;
    void arrange(wb::Rect r) override;
    std::string_view typeName() const override { return "BarChart"; }
    std::optional<wb::TooltipSpot> tooltipAt(wb::Vec2 point) const override;
    bool handleEvent(const wb::Event& e) override;

protected:
    void paintContent(wb::Painter& p) override;
    bool step(float dt) override { return ease(shown_, values_, dt); }

private:
    static constexpr wb::Size kMinBars{280, 132};
    // The room above the bars (a value line and its gap) and below them (a name line and its
    // gap), measured in the chart text style.
    struct BarRoom {
        float top = 0, bottom = 0;
    };
    BarRoom barRoom() const;
    wb::Rect barRect(std::size_t i, float value, float maxValue) const;
    float maxValue() const;

    std::vector<std::string> names_;
    std::vector<float> values_, shown_;
    std::optional<std::size_t> hover_;
    BarRoom room_{};  // barRoom() at the last arrange
};

// A ring of segments with the total in the middle and a legend beside (or below) it.
class DonutChart : public Chart {
public:
    void setSegments(std::vector<std::string> names, std::span<const float> values);
    std::size_t segmentCount() const { return values_.size(); }
    // The span of the legend's dots and shares last painted (window layout units).
    wb::Rect legendExtent() const { return legendExtent_; }
    // A ring at least kMinRing across with the legend below it (the taller of its two
    // placements).
    wb::Size measure(wb::Size) override;
    void arrange(wb::Rect r) override;
    std::string_view typeName() const override { return "DonutChart"; }
    std::optional<wb::TooltipSpot> tooltipAt(wb::Vec2 point) const override;
    bool handleEvent(const wb::Event& e) override;

protected:
    void paintContent(wb::Painter& p) override;
    bool step(float dt) override { return ease(shown_, values_, dt); }

private:
    struct Geometry {
        wb::Vec2 centre;
        float radius, thickness;
        wb::Rect legend;  // as for left to right
        bool legendBelow;
    };
    static constexpr float kMinRing = 100, kLegendGap = 14;
    // A legend row: one line of the legend text plus room around it, at least 22 tall.
    float legendRow() const;
    // The legend's height below the ring (two columns of rows of `row`).
    float legendBelowHeight(float row) const;
    Geometry geometry() const;
    std::optional<std::size_t> segmentAt(wb::Vec2 p) const;

    std::vector<std::string> names_;
    std::vector<float> values_, shown_;
    std::optional<std::size_t> hover_;
    wb::Rect legendExtent_{};
    float row_ = 22;  // legendRow() at the last arrange
};

}  // namespace dashboard
