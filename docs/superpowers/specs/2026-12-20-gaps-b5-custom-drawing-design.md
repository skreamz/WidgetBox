# Gap batch 5: custom drawing — design

Gap 6 of `docs/superpowers/notes/2026-12-20-v1-gap-audit.md`, plus the item carried over from
batch 3 (custom widgets drawing decorated text). Additive API: existing calls draw exactly as today.

## Why

An app that draws its own widget (a chart, a gauge, a speedometer) can't fill a shape, draw a clean
arc, or draw and measure text the way the built-in widgets do. The dashboard example fakes all three:
its area fill is 2-unit gradient strips, its donut is short stroked lines, and its `drawText` helper
ignores the font scale, letter spacing, weight, outline and shadow. The media player and inventory
examples each carry a copy of the same text-measuring helper, with the same faults.

## Goals, non-goals, anti-goals

- Goals: filled polygons and areas; circles, arcs, pies and rings; two-colour gradients on those
  shapes; round line ends; text drawn and measured in a widget's style from any widget.
- Non-goals: Bezier paths and SVG, dashed lines, gradients with more than two colours, radial
  gradients, chart widgets, and rich text drawn by hand (a Label child does that).
- Anti-goals: text in a custom widget that differs from a Label with the same style; a seam or a
  darker overlap in a translucent ring; a per-frame allocation once warm.

## Approaches considered

1. **Shapes on Painter, text on Widget** (chosen). Painter knows only geometry and scale. A widget
   knows its style, theme, font scale and Context, which text needs. Each call sits where its inputs are.
2. **Everything on Painter.** One place to look, but Painter would need a Context and a theme, and
   code that measures text outside painting (layout, column widths) has no Painter.
3. **A separate Canvas/Path class** with fill and stroke. The most general, but a large new API for
   needs that a few calls cover. It can still be added later on top of this.

## Design

### 1. Shapes (Painter)

- `fillPolygon(points, Color)`: any simple polygon, convex or concave, either winding, with
  anti-aliased edges.
  - Convex shapes have no point limit. Concave ones take up to 4096 points; more draw nothing.
  - A self-intersecting polygon draws something bounded, but which parts fill is not specified.
- `fillArea(points, baseline, Color)`: the area between a line running left to right and a
  horizontal baseline, for charts. Its cost grows with the number of points, not its square, and
  the line may cross the baseline.
- `fillCircle(centre, radius, Color)` and `strokeCircle(centre, radius, width, Color)`.
- `fillPie(centre, radius, startDeg, sweepDeg, Color, innerRadius = 0)`: a pie slice, or a ring
  segment when `innerRadius` is above 0.
- `strokeArc(centre, radius, startDeg, sweepDeg, width, Color, LineCap = Butt)`: the stroke is
  centred on `radius`, as `strokePolyline` is on its line.
- **Angles** are degrees, clockwise, with 0 at the top, as on a clock or a compass. A negative
  sweep goes anticlockwise. A sweep of 360 or more is a closed ring with no seam.
- **Smoothness** follows the size in physical pixels, so large gauges stay round at any scale.
- **`LineCap { Butt, Round, Square }`** is also a new last argument of `strokePolyline`, defaulting
  to today's butt ends.
- Bad input (non-finite values, a size of 0 or less) draws nothing, as elsewhere in Painter.

### 2. Gradients

- `LinearGradient{Vec2 from, Vec2 to, Color start, Color end}`, in layout units. Colours before
  `from` and after `to` stay at the end colours.
- Overloads of `fillPolygon`, `fillArea`, `fillRoundedRect`, `fillCircle` and `fillPie` take it in
  place of the Color. The result is exact, not an approximation that depends on the triangles.
- `fillGradient` stays as it is.

### 3. Text (Widget)

One description serves both measuring and drawing, so the two can't disagree:

```cpp
struct TextSpec {
    const Style* style = nullptr;          // null: the widget's own style()
    std::optional<float> fontSize;         // before the font scale, like a theme's font-size
    std::optional<int> fontWeight;
    std::optional<Color> color;            // unset: the style's foreground
    Align align = Align::Start;            // across
    Align verticalAlign = Align::Center;   // down
    TextOptions options{};                 // wrap, elide, maxLines, ...
};
```

- `Size Widget::measureText(text, const TextSpec& = {}) const`
- `Rect Widget::drawText(Painter&, text, Rect box, const TextSpec& = {}) const`: placed in `box`
  by the two alignments and clipped to it when too big. Wrapped lines align one by one.
- `Rect Widget::drawTextAt(Painter&, text, Vec2 point, const TextSpec& = {}) const`: the alignments
  say which part of the text sits on `point` (Start: its left or top; End: its right or bottom).
  It isn't clipped.
- Both draw calls return the text's box, so a caller can put something beside it.
- They use the style's family, weight, italic, letter spacing, outline and shadow, and its line
  height for multi-line text. They share the built-in widgets' code and text cache, so the result
  matches a Label pixel for pixel.
- `options.letterSpacing` and `options.lineHeight` override the style's when they aren't 0. When
  `options.maxWidth` is unset, `drawText` uses the box's width.
- All three are public, so layout code can call `table.measureText(...)`. A widget outside a
  Context measures {0, 0} and draws nothing.
- `Style Widget::resolveStyle(type, tag, states, part) const`: `theme().resolve(...)` with the font
  scale applied, for measuring text another widget will draw (a grid's cells, a table's rows).
  Today's direct `theme().resolve` misses the font scale, which is the bug in both examples' helpers.

### 4. Examples and docs

- **dashboard:** `drawText`, `fillArea`, `fillCircle`, `withAlpha` (`Color::withAlpha` already
  exists) and the donut's arc code go.
- **media_player:** `textSize` and `textWidth` go; the spectrum's bars become one gradient-filled
  rounded rect each.
- **inventory:** `textWidth` goes.
- **Docs:** a new guide, `docs/guides/custom-drawing.md`, with a small gauge widget as its worked
  example (compiled by a test), and a README entry.

## Testing

- **Shapes:** coverage of filled pixels against the exact area at scales 1, 1.5 and 3; no pixel
  drawn twice in a translucent ring, pie, area or concave polygon; closed-ring seam; transforms,
  clips and opacity; bad input; no allocation once warm.
- **Gradients:** colours at sample points against the formula, including past both ends.
- **Text:** `drawText` equals a Label's draw commands for the same style (plain, spaced, bold,
  outlined, shadowed, wrapped, elided) at two font scales; `measureText` equals the drawn box.
- **Examples:** their smoke tests, plus before and after screenshots of the dashboard's charts and
  the media player's spectrum, rendered headless.

## Compatibility

- New public `Widget` members (`measureText`, `drawText`, `drawTextAt`, `resolveStyle`) can shadow
  or be hidden by same-named members of app subclasses. This joins the 1.0 release notes.
- Taking the address of `Painter::strokePolyline` or `fillRoundedRect` may need a new signature or a
  cast. Ordinary calls compile unchanged.
