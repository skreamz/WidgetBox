// The worked example of docs/guides/custom-drawing.md. test_guide_gauge.cpp paints it and checks
// that the guide's code block is this class word for word, from its first line to its last.
#pragma once

#include <algorithm>
#include <cmath>
#include <numbers>
#include <string>
#include <string_view>

#include <widgetbox/painter.hpp>
#include <widgetbox/theme.hpp>
#include <widgetbox/widget.hpp>

class Gauge : public wb::Widget {
public:
    static constexpr float kStart = -135, kSweep = 270;  // from bottom left, over the top, to bottom right
    explicit Gauge(float max) : max_(max) {}
    void setValue(float v) {
        value_ = std::clamp(v, 0.f, max_);
        invalidatePaint();
    }
    std::string_view typeName() const override { return "Gauge"; }  // what theme rules call it
    wb::Size measure(wb::Size) override { return {200, 200}; }

protected:
    void paintContent(wb::Painter& p) override {
        const auto& c = theme().tokens().palette;
        const wb::Rect b = bounds();
        const wb::Vec2 centre = b.center();
        const float radius = std::min(b.w, b.h) * 0.5f - 12;
        const float sweep = kSweep * value_ / max_;

        // The dial, then the value over it, both with round ends.
        p.strokeArc(centre, radius, kStart, kSweep, 14, c.border, wb::LineCap::Round);
        p.strokeArc(centre, radius, kStart, sweep, 14, c.primary, wb::LineCap::Round);

        // A needle from the hub, as a thin triangle. 0 degrees points up, so x is the sine.
        const float a = (kStart + sweep) * std::numbers::pi_v<float> / 180;
        const wb::Vec2 along{std::sin(a), -std::cos(a)}, across{std::cos(a), std::sin(a)};
        const float tip = radius - 16;
        const wb::Vec2 needle[] = {{centre.x + along.x * tip, centre.y + along.y * tip},
                                   {centre.x + across.x * 4, centre.y + across.y * 4},
                                   {centre.x - across.x * 4, centre.y - across.y * 4}};
        p.fillPolygon(needle, c.text);
        p.fillCircle(centre, 8, c.text);

        // The number, centred under the hub, and its unit just below it.
        const wb::Rect number = drawTextAt(p, std::to_string(std::lround(value_)), {centre.x, centre.y + radius * 0.5f},
                                           {.fontSize = 32.f, .fontWeight = 700, .align = wb::Align::Center});
        drawTextAt(p, "km/h", {centre.x, number.y + number.h},
                   {.fontSize = 13.f, .color = c.textMuted, .align = wb::Align::Center, .verticalAlign = wb::Align::Start});
    }

private:
    float max_, value_ = 0;
};
