// The dashboard's own widgets, painted with wb::Painter: the gradient background, the card grid
// that reflows 4 -> 2 -> 1 columns, a sparkline, a line/area chart, a bar chart, a donut, and
// two small dots (a legend swatch and the pulsing "live" marker).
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

// --- The card grid -------------------------------------------------------------------------

// The grid's column count for a width (layout units): 4 from kFourColumns, 2 from kTwoColumns,
// else 1.
inline constexpr float kFourColumns = 1000, kTwoColumns = 560;
int columnsFor(float width);
// Places cards left to right, top to bottom: each spans min(span, columns) columns, starts a new
// row when it does not fit, and a row is as tall as its tallest card. Returns a rect per card,
// relative to (0, 0), and the total height in `height`.
std::vector<wb::Rect> flowCards(std::span<const int> spans, std::span<const float> heights, float width,
                                float gap, float* height = nullptr);

// Lays its cards out with flowCards at its own width, every layout (so a resize reflows it).
// Hand-built until GridView picks its own columns and cell sizes (gap 35, batch 8).
class CardGrid : public wb::Widget {
public:
    CardGrid() { setHitTestVisible(false); }
    // Registers a child (added with add<T>()) with its span (in a 4-column row) and height.
    void addCard(wb::Widget& card, int span, float height);
    std::size_t cardCount() const { return cards_.size(); }
    // The column count of the last arrange.
    int columns() const { return columns_; }
    wb::Size measure(wb::Size available) override;
    void arrange(wb::Rect r) override;
    std::string_view typeName() const override { return "CardGrid"; }

private:
    struct Card {
        wb::Widget* widget;
        int span;
        float height;
    };
    std::vector<Card> cards_;
    std::vector<int> spans_;
    std::vector<float> heights_;
    int columns_ = 0;
};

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
    // The tooltip text of bucket i: its label and both values.
    std::string pointText(std::size_t i) const;
    wb::Size measure(wb::Size) override { return {320, 200}; }
    std::string_view typeName() const override { return "LineChart"; }
    std::optional<wb::TooltipSpot> tooltipAt(wb::Vec2 point) const override;
    bool handleEvent(const wb::Event& e) override;

protected:
    void paintContent(wb::Painter& p) override;
    bool step(float dt) override;

private:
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
    std::vector<wb::Vec2> pts_;
};

// Vertical bars with their names below and values above; the largest in the accent colour.
class BarChart : public Chart {
public:
    void setBars(std::vector<std::string> names, std::span<const float> values);
    std::size_t barCount() const { return values_.size(); }
    // The hovered bar (a mouse over its column), and the middle of bar i (window layout units).
    std::optional<std::size_t> hovered() const { return hover_; }
    wb::Vec2 barCentre(std::size_t i) const { return barRect(i, maxValue(), maxValue()).center(); }
    wb::Size measure(wb::Size) override { return {280, 180}; }
    std::string_view typeName() const override { return "BarChart"; }
    std::optional<wb::TooltipSpot> tooltipAt(wb::Vec2 point) const override;
    bool handleEvent(const wb::Event& e) override;

protected:
    void paintContent(wb::Painter& p) override;
    bool step(float dt) override { return ease(shown_, values_, dt); }

private:
    wb::Rect barRect(std::size_t i, float value, float maxValue) const;
    float maxValue() const;

    std::vector<std::string> names_;
    std::vector<float> values_, shown_;
    std::optional<std::size_t> hover_;
};

// A ring of segments with the total in the middle and a legend beside (or below) it.
class DonutChart : public Chart {
public:
    void setSegments(std::vector<std::string> names, std::span<const float> values);
    std::size_t segmentCount() const { return values_.size(); }
    wb::Size measure(wb::Size) override { return {240, 180}; }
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
        wb::Rect legend;
        bool legendBelow;
    };
    Geometry geometry() const;
    std::optional<std::size_t> segmentAt(wb::Vec2 p) const;

    std::vector<std::string> names_;
    std::vector<float> values_, shown_;
    std::optional<std::size_t> hover_;
    std::vector<wb::Vec2> pts_;
};

}  // namespace dashboard
