# Gap batch 5 (custom drawing) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Gap 6: public polygons, areas, circles, arcs, pies and rings, two-colour gradients, and text measured and drawn in a widget's style.

**Architecture:** Shapes are Painter methods that tessellate into the existing DrawList with the existing half-pixel fringe. Text is public Widget methods over `src/core/widget_text.cpp`, the code the built-in widgets already use.

**Tech Stack:** C++23, doctest, CMake/ninja.

**Spec:** docs/superpowers/specs/2026-12-20-gaps-b5-custom-drawing-design.md

## Global Constraints

- Additive: existing calls emit the same vertices and commands as today, and existing tests pass unchanged.
- Angles are degrees, clockwise on screen, 0 at the top. A negative sweep goes anticlockwise. |sweep| >= 360 is a closed ring with no seam.
- Bad input (non-finite, or a size <= 0) emits nothing. A singular transform emits nothing.
- No solid pixel of one shape is covered twice, so translucent shapes are even.
- No allocation once warm: scratch lives in `detail::PainterScratch`.
- Segment counts come from the radius in physical pixels (`scale()`), with a chord error of at most 0.1 px and a stated upper limit.
- Avoid X11 macro names (None, Bool, Status, Success, Always) in public headers.
- CI traps: no implicit int-to-float conversions; no `std::map::at` with a string_view key; no `%zu` in SDL_Log; no range-for over a member of a temporary; no `[[gnu::...]]` attributes (MSVC C5030); watch -Wshadow.

## Review Focus

1. A polygon thinner than a pixel, or with repeated or collinear points: no spikes, no NaN, no crash.
2. An area line that crosses its baseline, has two points at the same x, or runs right to left: bounded output, no fill outside the line and baseline.
3. A pie or arc with a tiny sweep, or an inner radius >= the outer one: nothing, or a sensible sliver; never an inverted shape.
4. Text drawn while a scale transform is pushed is shaped at the painter's scale, but its returned box and measureText stay in layout units and agree.
5. A TextSpec whose `style` came from resolveStyle: the font scale is applied once, not twice.

---

### Task 1: Polygons, areas and line caps

**Files:** `include/widgetbox/painter.hpp`, `src/core/painter.cpp`, `src/core/animation_detail.hpp` (scratch); tests `tests/core/test_painter_shapes.cpp` (new).

**Produces:**
- `void fillPolygon(std::span<const Vec2> points, Color c)`: public. The private overload with `insetPx` keeps its job under another name (`fillConvexPx`). Convex takes the fan path; concave is ear-clipped, up to `static constexpr std::size_t kMaxConcavePoints = 4096`.
- `void fillArea(std::span<const Vec2> points, float baseline, Color c)`: linear in the point count. Points whose x is less than the one before are skipped, documented. Crossings of the baseline are split exactly.
- `enum class LineCap : std::uint8_t { Butt, Round, Square }`, and `strokePolyline(points, width, c, LineCap cap = LineCap::Butt)`.

- [ ] Write a test rasteriser helper: sample the DrawList's triangles at pixel centres, giving coverage and an overdraw count of full-alpha vertices' triangles. Reuse one if tests/core has it.
- [ ] Tests first:
  - A square, a triangle, an L, a star and a spiral, both windings: covered area within the fringe's tolerance of the shoelace area, and no overdraw, at scales 1, 1.5 and 3.
  - A 5000-point convex polygon draws; a 5000-point concave one emits nothing.
  - Areas: a flat line, a zigzag, a baseline crossing, vertical steps. The same coverage and overdraw checks.
  - Each cap extends the line by 0 or width / 2; caps don't overdraw the body.
  - Review Focus 1 and 2; transform, clip and opacity; a second identical frame allocates nothing.
- [ ] Commit `feat(painter): polygons, areas and line caps`.

### Task 2: Circles, arcs, pies and rings

**Files:** as Task 1.

**Produces:**
- `void fillCircle(Vec2 centre, float radius, Color c)`
- `void strokeCircle(Vec2 centre, float radius, float width, Color c)`
- `void fillPie(Vec2 centre, float radius, float startDeg, float sweepDeg, Color c, float innerRadius = 0)`
- `void strokeArc(Vec2 centre, float radius, float startDeg, float sweepDeg, float width, Color c, LineCap cap = LineCap::Butt)`

- [ ] Tests first:
  - Coverage against the exact area at radii 3, 40 and 400 and scales 1 and 3. No overdraw.
  - Direction: `fillPie(c, r, 0, 90)` covers the top right quarter only; -90 covers the top left.
  - Sweeps of 360, 400 and -720 give the same closed ring, with no gap or overdraw at the top.
  - `width` >= 2 * radius on strokeCircle and strokeArc fills to the centre without inverting.
  - Round caps on an arc; caps whose ends would meet don't overdraw.
  - Review Focus 3; no allocation once warm.
- [ ] Commit `feat(painter): circles, arcs, pies and rings`.

### Task 3: Two-colour gradients

**Files:** as Task 1; tests `tests/core/test_painter_gradients.cpp` (new).

**Consumes:** the fills of Tasks 1 and 2.

**Produces:**
- `struct LinearGradient { Vec2 from{}; Vec2 to{}; Color start{}; Color end{}; }` in painter.hpp.
- Overloads taking `const LinearGradient&` where the Color goes: `fillPolygon`, `fillArea`, `fillRoundedRect`, `fillCircle`, `fillPie`.
- Triangles, fringe included, are cut at the `from` and `to` lines, so the clamped ends are exact. `from == to` or a non-finite end emits nothing.

- [ ] Tests first:
  - Sampled colours against the formula (within 1 per channel) along horizontal, vertical and diagonal gradients, inside and past both ends, for each shape.
  - Equal colours give the same coverage as the Color overload.
  - Alpha ramps to 0; opacity multiplies; transforms carry the gradient with the shape.
- [ ] Commit `feat(painter): two-colour gradients on shapes`.

### Task 4: Text from any widget

**Files:** `include/widgetbox/widget.hpp` (or a new `text_spec.hpp` it includes), `src/core/widget_text.{hpp,cpp}`, `src/core/widget.cpp`; tests `tests/core/test_widget_text_api.cpp` (new).

**Produces:** `struct TextSpec` with exactly the spec's fields, and on Widget, public:
- `Size measureText(std::string_view text, const TextSpec& spec = {}) const`
- `Rect drawText(Painter& p, std::string_view text, Rect box, const TextSpec& spec = {}) const`
- `Rect drawTextAt(Painter& p, std::string_view text, Vec2 point, const TextSpec& spec = {}) const`
- `Style resolveStyle(std::string_view type, std::string_view tag, WidgetStates states, std::string_view part = {}) const`, with the parameters of `Theme::resolve`.

`fontSize` is multiplied by `Context::fontFactor()`; `style->fontSize` is not, because a resolved style already has it. One internal function builds the shape request for measuring and drawing. Avoid copying a Style per call. `Align::Fill` counts as Start.

- [ ] Tests first, with the real FontSystem where glyphs matter:
  - drawText's vertices and commands equal a Label's for the same style and box: plain, spaced, weight 600, outline, shadow, wrapped, elided; at font factors 1 and 1.5.
  - measureText equals the size of the box drawText returns.
  - drawTextAt for all nine alignment pairs.
  - An overflowing drawText is clipped; drawTextAt isn't.
  - resolveStyle applies the font factor once (Review Focus 5), and honours a scoped theme.
  - Review Focus 4; a widget outside a Context; empty text; a transparent fill with an outline.
  - Changing the font factor changes both results. No allocation once warm.
- [ ] Any built-in widget code that duplicates what these do may call them, only where the output is identical.
- [ ] Commit `feat(widget): measure and draw text in a widget's style`.

### Task 5: Examples and docs

- [ ] Render the dashboard and media_player examples headless to files before changing them, for comparison. Never capture the real screen.
- [ ] dashboard: delete `drawText`, `fillArea`, `fillCircle`, `withAlpha` and the donut's arc lambda. Use the new API; fix the comments in charts.cpp and main.cpp that describe the old tricks.
- [ ] media_player: delete `textSize` and `textWidth`. Use `resolveStyle` for the cell, section and row styles. The spectrum's bars become gradient-filled rounded rects.
- [ ] inventory: delete `textWidth`.
- [ ] Check every other example and `src/core` for a hand-rolled circle or arc that the new API replaces. Library widgets change only when their tests pass unchanged.
- [ ] `docs/guides/custom-drawing.md`: shapes, angles, gradients, text, and a gauge widget as the worked example, compiled and painted by a test. Link it from the README, and update theming.md and the docs index if they list guides.
- [ ] Gap audit note: mark gap 6 and the carried item done, and add the Compatibility points to the release-notes list.
- [ ] Full build, full ctest, g++-15 and clang -Werror on the changed files, docs check.
- [ ] Commit `refactor(examples): batch 5 custom drawing; docs`.
