# Custom drawing

A widget of your own can draw a chart, a gauge or a map marker with the same tools the built-in widgets use. Shapes are calls on `wb::Painter` (`<widgetbox/painter.hpp>`): filled polygons and areas, circles, arcs, pies and rings, in one colour or a two-colour gradient, all with anti-aliased edges. Text is measured and drawn by calls on `wb::Widget`, in the widget's own style.

Derive from `wb::Widget`, override `measure` for the size you want and `paintContent` for the drawing, and call `invalidatePaint()` when what you draw changes. Positions are in layout units, in the same frame as `bounds()`. The `widgetbox_dashboard` example (`examples/dashboard/charts.cpp`) draws a line chart, bars, sparklines and a donut this way.

## 1. Shapes

```cpp
p.fillCircle(centre, 6, colour);
p.strokeCircle(centre, 40, 2, colour);              // 2 wide, centred on the radius

p.fillPie(centre, 40, 0, 90, colour);               // the top right quarter
p.fillPie(centre, 40, 0, 90, colour, 25);           // the same slice of a ring 15 thick
p.strokeArc(centre, 40, -135, 270, 10, colour, wb::LineCap::Round);

p.fillPolygon(points, colour);                      // convex or concave, either winding
p.fillArea(points, baseline, colour);               // under a chart's line
p.strokePolyline(points, 2, colour, wb::LineCap::Round);
```

- **Angles** are degrees, clockwise, with 0 at the top, as on a clock: 90 points right and 180 down. A slice or an arc is a start and a sweep. A negative sweep goes anticlockwise, and one of 360 or more is a closed ring with no seam. For a point at angle `a` on a circle, x is `centre.x + r * sin(a)` and y is `centre.y - r * cos(a)`.
- **Even fills.** No pixel inside one shape is covered twice, so a translucent colour stays even. Two shapes drawn over each other do add up.
- **Round at any size.** Curves are split by their size in physical pixels, so a large gauge on a dense display stays round.
- **`fillArea`** fills between a line that runs left to right and a horizontal baseline, which the line may cross. Data with several points a pixel is fine: each column of pixels fades from its lowest value to its highest, so a spike still shows. Its cost grows with the number of points, so use it for a chart rather than `fillPolygon`, whose concave shapes are limited to 4096 points (`Painter::kMaxConcavePoints`) and cost more.
- **Line ends** are `LineCap::Butt` (the default, stopping at the point), `Round` or `Square`.
- A size of 0 or less, or a value that isn't finite, draws nothing.

`strokePolyline` with two points is a line. For boxes there are `fillRect`, `fillRoundedRect` and `strokeRoundedRect`.

## 2. Gradients

`fillPolygon`, `fillArea`, `fillRoundedRect`, `fillCircle` and `fillPie` take a `wb::LinearGradient` in place of the colour:

```cpp
// A chart's area, fading out toward its baseline.
p.fillArea(points, bottom, wb::LinearGradient{.from = {0, top}, .to = {0, bottom},
                                              .start = colour.withAlpha(0.4f), .end = colour.withAlpha(0)});
```

`from` and `to` are points in layout units, so several shapes given the same gradient share one ramp. Past either point the colour stays the same.

## 3. Text

```cpp
drawText(p, "Lap 3", box);                                          // in a box
drawTextAt(p, "12.4", {x, y}, {.align = wb::Align::End});           // hanging off a point
const wb::Size size = measureText("12.4");
```

The text looks as a `Label` with the widget's style looks: its font, size, weight, letter spacing, line height, outline, shadow and colour (the style's `foreground`), and the font scale of the scale preset and the system. A theme rule for your widget's `typeName()` styles it. A `wb::TextSpec` changes one call:

| Field | What it does |
|-------|--------------|
| `style` | Another style instead of the widget's own: `&partStyle(i)`, or one from `resolveStyle` |
| `fontSize`, `fontWeight`, `color` | Replace the style's. `fontSize` is multiplied by the font scale, as a theme's size is |
| `align`, `verticalAlign` | Where the text sits: `Start`, `Center` or `End`. The defaults are `Start` (the left, or the right in a right-to-left layout) and centred down |
| `options` | Wrapping, eliding, a line limit, and `maxWidth` (`wb::TextOptions`) |

- **`drawText`** places the text in the box and clips it when it's too big. Wrapped or elided text fits the box's width unless you set `options.maxWidth`.
- **`drawTextAt`** puts the part of the text that the alignments name on the point: with `End` and `Center`, the text ends at the point and is centred on it down. It never clips.
- Both return the text's box, so you can place something beside it.
- Pass the same spec to `measureText` and it gives the size of that box. It has no box to take a width from, so set `options.maxWidth` when the text wraps or elides.
- With several lines, each is aligned on its own.
- Wrapped text keeps Korean words whole while `Context::setKeepKoreanWords` is on. Text that you lay out with the font provider itself has `TextOptions::keepKoreanWords` for that.
- For text in several colours or fonts, or with images in it, add a `Label` child with `setRichText` instead.

All three are public, so layout code can call them on any widget. To measure text that another widget draws, such as a grid's cells, resolve that style first. `resolveStyle` is `theme().resolve(...)` with the font scale applied:

```cpp
const wb::Style cell = grid.resolveStyle("GridCell", "", {});
const float width = grid.measureText(title, {.style = &cell}).w + cell.padding.left + cell.padding.right;
```

A widget outside a `Context` measures `{0, 0}` and draws nothing.

## 4. A gauge

A speedometer: a dial of 270 degrees, the value over it, a needle, and the number with its unit below it. It includes `<widgetbox/painter.hpp>`, `<widgetbox/theme.hpp>` and `<widgetbox/widget.hpp>`.

```cpp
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
```

```cpp
auto& speed = row.add<Gauge>(240.f);
speed.setValue(128);
```

The number and its unit follow the font scale, and a theme can restyle them:

```wbtheme
Gauge { text-shadow: 0 2 4 #00000080 }
```

Screen readers don't see a drawing. Give the widget a name with `setAccessibleName`, or describe its value in `describeAccessibility` ([accessibility guide](accessibility.md)).

In a right-to-left layout a drawing stays as it is, unless the widget asks for the reflected place of its parts with `mirrored(rect)` ([languages guide](languages.md#9-right-to-left-layout)). The gauge needs nothing: it is the same from both sides, and a dial turns the same way everywhere.

## 5. Cost

Drawing allocates nothing once warm: the painter keeps its scratch memory, and text comes from the `Context`'s cache, as the built-in widgets' does. A widget repaints only when something asks for it, so call `invalidatePaint()` when the data changes rather than drawing every frame.
