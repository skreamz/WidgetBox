# HUD and world UI

WidgetBox has what a game HUD needs on top of animation: widgets that follow 3D points, floating damage numbers, a minimap and a compass, and windows that live in the 3D world. WidgetBox stays backend-agnostic and knows nothing of your camera, scene or engine: you give it a projection callback and, for world screens, a texture and a ray hit. The runnable `widgetbox_hud_demo` example (`examples/hud_demo`, the World tab) uses most of it.

The full game built on all of it, a menu, a HUD over a 3D scene and a terminal clicked through a camera ray, is `widgetbox_game_ui` (`examples/game_ui`), explained in the [game UI guide](game-ui.md).

Everything here is opt-in. Existing windows lay out and paint as before. A world screen redirects input only after `enterFocus()`.

Headers: `<widgetbox/hud.hpp>` has the world anchor layer, the transient layer, the minimap and the compass; `<widgetbox/world_screen.hpp>` (also in `<widgetbox/widgetbox.hpp>`) has `WorldScreen`.

## 1. The projection recipe

A `WorldProjector` turns a `wb::Vec3` into a `wb::Projection`, or `nullopt` when the point cannot be projected (the anchored widget then hides):

```cpp
struct Projection {
    Vec2 viewport;        // a fraction of the WidgetBox window: (0, 0) top-left, (1, 1) bottom-right
    bool behind = false;  // the point is behind the camera (clip.w <= 0)
    float distance = 0;   // from the camera, in your world units; used for fade, scale, maxDistance
};
```

From clip coordinates (your view-projection times the point):

```cpp
wb::WorldProjector projector = [&](wb::Vec3 p) -> std::optional<wb::Projection> {
    const Vec4 clip = viewProj * Vec4{p.x, p.y, p.z, 1};
    if (!std::isfinite(clip.w) || clip.w == 0) return std::nullopt;
    const float w = std::fabs(clip.w);                 // |w|: a point behind keeps its side
    return wb::Projection{{clip.x / w * 0.5f + 0.5f, 0.5f - clip.y / w * 0.5f},
                          clip.w <= 0, distanceFromCamera(p)};
};
```

Dividing by `|w|` keeps left as left for points behind the camera, so an edge indicator for a target behind you points to the correct side. `viewport` is a fraction of the **window**, not of the layer: if the 3D view fills only part of the window, map your fraction into the window's. (The demo does: it maps its view rect into window fractions.) The same projector type serves `WorldAnchorLayer` and `TransientLayer`.

## 2. Anchors: pivot, offset, fade and scale

```cpp
auto& layer = hudRoot.add<wb::WorldAnchorLayer>();   // fills its parent like a stretched child
layer.setProjector(projector);
auto& name = layer.addAnchored<wb::Label>({.position = enemy.pos, .pivot{0.5f, 1.0f},
                                           .offset{0, -4}, .fadeNear = 20, .fadeFar = 40,
                                           .scaleNear = 15, .scaleFar = 40, .minScale = 0.6f,
                                           .maxDistance = 60}, "Goblin");
```

`addAnchored<T>(anchor, args...)` creates a `T` in an internal slot and returns it. Anchors are plain data (`WorldAnchor`):

- **Pivot** is the point of the widget placed on the target, as fractions of its size: `{0.5, 1}` (the default) puts the bottom centre on the point, `{0.5, 0.5}` centres it. **Offset** is added after, in layout units.
- **Fade**: opacity is 1 at distance `<= fadeNear` and 0 at `>= fadeFar`, linear between. Faded to 0 the anchor stays shown, but takes no pointer hits and is no focus or navigation target until it fades back in. **Scale**: 1 at `<= scaleNear`, `minScale` at `>= scaleFar`. A pair whose near is not below its far, or that is not finite, is off (the default, infinity). **maxDistance**: beyond it the anchor hides.
- The anchor hides when there is no projection, any field is NaN, the anchored widget itself is hidden, or (in `Offscreen::Hide`, the default) the point is behind the camera or outside the layer.

Each frame, after moving your camera and targets, call `layer.reproject()` (and `setAnchorPosition(widget, pos)` to move one: the hot path, no allocation). Nothing calls it for you, so a paused game keeps tracking and an idle editor costs nothing. The slot is placed by render transform and opacity only, so moving, fading and scaling anchors never relayout. A window resize re-places every anchor from its cached projection at the next layout, without calling the projector.

The projector is user code: it may throw (anchors not yet projected keep their placement and the exception propagates), remove the anchored widget or the layer, or add an anchor (placed at the next `reproject()`). Removing or destroying the anchored widget removes its slot.

## 3. Edge indicators and the behind rule

Set `.offscreen = wb::Offscreen::Edge` and an anchor whose target is outside the layer, or behind the camera, stays at the layer's edge pointing toward the target, instead of hiding. The layer draws an arrow (part `"arrow"`) on the boundary, turned toward the target; `layer.atEdge(w)`, `onScreen(w)` and `edgeAngle(w)` (degrees, 0 = right, clockwise) tell you the state.

- The clamp rect is the layer's bounds intersected with `Window::safeRect()`, inset by `setEdgeInset()` (default 24), so an indicator stays clear of notches and the layer's edge.
- **The behind rule**: a point behind the camera turns around, so its ray points down (keeping its side) and it is never drawn mid-screen. Huge coordinates clamp to the edge; NaN and `nullopt` hide the anchor, in Edge mode too.
- The anchored widget sits at the edge with its centre there (pivot and offset are ignored), shifted to lie fully inside. Distance fade and scale still apply.
- The arrow is a filled triangle, 12 x 12 units (`WorldAnchorLayer::kArrowSize`), in the part's background (built-in `$primary`). There is no min-size style property: the size is fixed. A part skin (`WorldAnchorLayer::arrow { skin: ... }`) replaces the triangle and turns with it.

Limits: with the inset at 0, half the arrow sits outside the bounds; a layer smaller than twice the inset stacks its edge anchors at the centre.

## 4. Transients: damage numbers, short texts, icons

`TransientLayer` is a fixed pool of short-lived elements (default capacity 256, `setCapacity` clamps to [1, 4096]) painted from cached glyph runs: one widget holds them all, and spawning, ticking and expiring call no `measure()` and allocate nothing once every glyph has been shaped.

```cpp
auto& numbers = hudRoot.add<wb::TransientLayer>();
numbers.setProjector(projector);
const auto crit = numbers.addKind({.seconds = 1.1f, .velocity{0, -60}, .spread = 25,
                                   .color{255, 90, 70, 255}, .plusSign = false});
numbers.spawnNumber(enemy.pos, 42, crit);        // a world point: follows the target
numbers.spawnNumber(wb::Vec2{100, 80}, 7);       // a point in the layer's frame
numbers.spawnText(enemy.pos, "Miss");
```

A `TransientKind` gives life, velocity, gravity, a random x spread, a pop (scale easing from `popScale` to 1), the fraction of life where fading starts, a colour (alpha 0: the style foreground) and a font scale. Kinds are sanitised when added.

- **Overloads**: each `spawn*` takes a `Vec2` (a point in the layer) or a `Vec3` (a world point). A bare braced point, `spawnNumber({x, y}, 5)`, is ambiguous between them and does not compile: write `wb::Vec2{x, y}` or `wb::Vec3{x, y, z}`.
- **Capacity**: spawning into a full pool replaces the oldest entry, with no allocation. Text lives in an inline buffer of 23 bytes (`kMaxText`), cut at a UTF-8 boundary.
- **Dropped spawns** return false: a non-finite position, empty text, an unknown kind, no projector or window, a `nullopt`, NaN or behind projection.
- A world entry follows its target at each `layer.reproject()`; while behind or unprojected it is skipped but keeps ageing.
- **Time** is animation time (`dt * timeScale`): time scale 0 freezes entries, a dt spike expires them instead of flinging them. A hidden layer neither ticks nor paints and resumes where it was at its next paint. Transients are never hit-tested.

## 5. Minimap and compass

**Minimap**: a round (default) or rectangular view of a host map texture around a point of the world plane, with markers and a player arrow.

```cpp
auto& map = hud.add<wb::Minimap>();
map.setMap(mapTexture, {-500, -500, 1000, 1000})   // uv 0..1 spans these world bounds
   .setView(player.xy, player.headingDegrees)
   .setRange(120);                                  // world units from the centre to the nearest edge
const wb::MarkerId bossMarker = map.addMarker({.world = boss.xy, .size{10, 10}});
map.moveMarker(bossMarker, boss.xy);                    // every frame: a repaint, no layout
```

- **Conventions**: x is right and y is down (south) on the map image; heading 0 is north (-y) and turns clockwise. With `setRotateWithHeading(true)` (the default) the map turns so the heading points up and the player arrow points up; without it north stays up and the arrow turns.
- **From your world to the map plane**: the plane is x right and y down (south): north is -y and bearings turn clockwise. A world whose ground is x/y with +y north (z up, as in the `hud_demo`, or a y-up 2D world) feeds every point as (x, -y):

  ```cpp
  auto onPlane = [](wb::Vec3 w) { return wb::Vec2{w.x, -w.y}; };  // ground x/y, +y north
  // A y-up 3D world whose ground is x/z with -z north: wb::Vec2{w.x, w.z}.
  const wb::Vec2 at = onPlane(player.pos);
  const float heading = wb::Compass::bearing(at, onPlane(player.pointAhead));  // where it faces
  map.setView(at, heading);
  compass.setHeading(heading);
  map.moveMarker(bossMarker, onPlane(boss.pos));
  compass.setMarkerBearing(bossBearing, wb::Compass::bearing(at, onPlane(boss.pos)));
  ```

  Feeding (x, y) of such a world unchanged mirrors the map: east and west swap, and the map turns the wrong way.
- Invalid values (a range not finite or not positive, a NaN heading or centre) are ignored and the last good value stays. With no map only the background and markers draw.
- A marker without an icon is a dot in part `"marker"`; with `icon` it is drawn tinted, rotated by its `heading`. `clampToEdge` (default true) keeps a marker that left the shape on its boundary; without it a marker whose centre is outside the shape is skipped, and one whose centre is inside is drawn whole, so it may poke past the shape's edge. A marker at exactly the centre sits under the player arrow.
- `setShape(MinimapShape::Circle)` (the default) paints the widget's background and border as a disc centred in its bounds, ignoring the style radius; `setShape(MinimapShape::Rect)` paints the ordinary box with the style radius (built-in `$radius-md`). The shape never touches the widget's tag.
- The map is drawn with `Painter::imagePolygon` (a convex polygon with uv, anti-aliased like the other shapes), so it stays exact under any rotation. A huge map stays in float range.

**Compass**: a horizontal heading strip.

```cpp
auto& compass = hud.add<wb::Compass>();
compass.setHeading(player.headingDegrees).setFieldOfView(180);
compass.addMarker({.bearing = wb::Compass::bearing(player.xy, quest.xy)});
```

- Bearings are degrees clockwise from north. A bearing is drawn at `centre + wrap180(bearing - heading) / fieldOfView * width`, so labels move continuously across north, and with a 360 field of view each label shows once. `Compass::bearing(from, to)` computes a bearing between two world points.
- Ticks (part `"tick"`, every `tickStep` degrees, 15 by default) and the eight labels N to NW (`setLabels` replaces them; part `"label"`). A labelled major tick is capped under its label so it never runs into the glyphs.
- Markers are icons or 6-unit dots (part `"marker"`); `clampToEdge` pins one that left the field of view to its nearest end. Part `"center"` draws the centre line.

Both widgets repaint on any change without relayout, and paint allocates nothing once their scratch has grown (adding markers may allocate).

### A widget view as the map

The minimap only draws textures, so a map that is itself UI (a strategic view, a radar made of widgets) goes through a window: render a `Window` (a `WorldScreen`, say) into a host texture, register it as an external texture, and pass its id to `setMap`. Rendering a window into a texture needs a borrowing SDL3 renderer (`Renderer::createBorrowing`) or the Vulkan renderer. `wb::App`'s owning renderer ignores `setTarget`; it keeps a `WorldScreen`'s texture itself (`Renderer::setWorldScreen`, section 6), as a Vulkan `Presenter` does. See the [embedding guide](embedding-sdl3.md), `examples/embedded` and `examples/vulkan_embedded`. Re-render when `needsRender()` says so (section 6), and the minimap follows. The circle crops the square UI.

## 6. World screens

A `WorldScreen` is a window you render into a texture and draw on a surface in your 3D world: a terminal, a cockpit display, a menu on a wall. The library does not know the world: you cast the ray, turn a hit into uv on the screen, and feed it in.

```cpp
wb::WorldScreen terminal(ctx, {.size{320, 200}, .pixelsPerUnit = 2, .title = "terminal"});
terminal.content().add<wb::Button>("Open door");   // content() is a Canvas: place by anchors/offsets
```

The screen owns an ordinary window of the context, `size` logical units at `dpiScale` = `pixelsPerUnit`, so its texture is `pixelSize()` pixels (computed on each call, so it follows `window().resize()` and `setDpiScale()`). Destroy the screen before its Context.

**Scale**: the screen is a surface in the world, not a display, so it ignores safe areas: its `safeRect()` and `contentRect()` are the whole window, whatever its safe insets and the scale preset's overscan and `safeMargin` (a phone or TV preset does not inset it). The context's `userScale` and the preset's `minTargetSize` still apply, because they are the player's accessibility settings: the content lays out in `size / userScale` and `pixelSize()` stays `size * pixelsPerUnit`, so a larger `userScale` draws bigger content into the same texture.

**Host order, each frame**: (1) `ctx.update(dt)`; (2) `ctx.prepareFrame()` (it paints every window) or `ctx.paintWindow(screen.window())`; (3) for each screen with `needsRender()`, render its window into the screen's texture (SDL3: `Renderer::setTarget(window.id(), RenderTarget{texture, ...})`; Vulkan: `renderToImage`), then `markRendered()`; (4) `ctx.render()`. The screen's texture must be drawn by your scene after step 3. See `tests/sdl3/gpu/test_gpu_world_screen.cpp` and `tests/vulkan/gpu/test_vk_world_screen.cpp`.

With `wb::App`, or an owning SDL3 renderer of your own, the renderer does this for you: `renderer->setWorldScreen(terminal)` keeps the texture and draws it when it changed, and your scene (`Renderer::setScene`, a picture drawn under the window's UI with SDL_GPU) samples `renderer->worldTexture(terminal.window().id())`. There `setTarget` is ignored, and `needsRender()` and `markRendered()` are not needed. A Vulkan `Presenter` does the same: `presenter->setWorldScreen(terminal)`, `presenter->setScene(window, scene)` and `presenter->worldTexture(id)` ([Vulkan guide](vulkan.md), section 9). In your own host, rendering a window into a texture needs a borrowing SDL3 renderer or the Vulkan renderer. See the [embedding guide](embedding-sdl3.md), `examples/embedded` and `examples/vulkan_embedded`; the `hud_demo` terminal is a host-drawn plate that only demonstrates the ray input.

**Ray input**: `pointerMove(uv)`, `pointerDown(button)`, `pointerUp(button)`, `scroll(delta)`, with `uv` in `Projection::viewport`'s convention over the screen. Each call queues an event at `uv * window().size()`, routed at the next `update()`.

- A move inside [0, 1] sends a Move; a miss (`nullopt`, or uv outside [0, 1]) sends one `Leave`. While a button is held a finite uv is passed through, so a drag can run off the screen's edge; a miss while a button is down sends nothing and the press still gets its release, at the last position.
- Up to 4 pointers at once (give each a pointer id); `cancelPointers()` when the ray source goes away sends a Cancel for each held button and a Leave for each position. `scroll()` goes at the mouse's last position. Pointer input allocates nothing.

**Focus and back**: `enterFocus()` redirects the context's keyboard, text and gamepad input to the screen (`Context::redirectInput`), shows the focus ring and focuses the content; the last `enterFocus()` wins and the other screen's `hasFocus()` becomes false. While it has focus, a back input (gamepad B, Escape, Back; not a repeat) is taken: an open popup inside closes first; otherwise `backRequested` fires and, with `setBackLeaves(true)` (the default), the screen leaves focus (`left` fires on every leave). `Context::redirectInput(Window*)` is the general mechanism; it routes events, not the platform's text input (see the limits below). Destroying a focused screen clears the redirect and input returns to the window you address; its `left` does not fire, but `inputRedirectChanged(nullptr)` does (an exception from a slot is rethrown by the next `update()`, never out of the destructor). The redirect is unconditional: a modal opened in the main window while a screen has focus gets no keys or pad input until you call `leaveFocus()`, so call `leaveFocus()` before opening a main-window modal. The redirect is a routing overlay: each event goes where the redirect is when it is routed, so a release whose press was routed before a redirect change goes to the newly addressed window, and a gamepad's held directions stay with the window their events were addressed to (their repeats and releases go there after the redirect ends).

**`needsRender()`** is true while `Window::contentHash()` differs from its value at the last `markRendered()` (or before the first), and after `invalidateRender()` until the next `markRendered()`. The hash covers the whole draw data and costs one pass with no allocation. Caveats: texture pixels are not in it, only ids and uv, so an external texture's new content or a texture updated in place with `Context::updateTexture` (same id and uv) leaves it unchanged: call `invalidateRender()` when one the screen draws changes. And a time-driven effect (a shader, a deform, a moving shine, a blinking caret) changes it every frame it is drawn, so a focused text field with a blinking caret re-renders each blink.

**External-texture caveats**: the texture you render into is yours: create it with colour-target and sampler usage on the renderer's device, register it (`registerExternal`), re-create and re-bind it after a device reset, and keep it alive until the frames that sample it have finished. A screen created before the main window renders first within `Context::render`.

## 6a. The crosshair

`wb::Crosshair` (`<widgetbox/crosshair.hpp>`) is the centred, screen-anchored piece every shooter HUD has. It is a plain widget, not an anchor: place it at the middle of the view and it needs no projector.

```cpp
auto& cross = hud.add<wb::Crosshair>();
cross.setShape(wb::Crosshair::Shape::CrossDot);      // Cross (default), Dot, CrossDot or Circle
cross.setArm(8, 2).setGap(4).setMaxSpreadGap(16);    // layout units
// each frame:
cross.setSpread(std::min(1.f, speed / topSpeed));    // 0..1: the gap eases open over 0.08 s
if (hit) cross.hitMarker();                          // an X for 0.25 s
```

- **Spread** widens the gap from `setGap()` to `setMaxSpreadGap()`, as a weapon's bloom. `setSpreadImmediate` jumps there.
- **Hit marker**: four diagonal strokes in the part `"hit"` (built-in `$danger`), shown for `kHitMarkerSeconds` and restarted by each call.
- **Paint**: the arms, dot and ring in the foreground (built-in `$text`), each with a one-physical-pixel outline in the part `"outline"` (black at 50 %) so it reads on any backdrop. Sizes snap to whole physical pixels and the arms are symmetric about the widget's centre.
- It measures a square of `2 * (maxSpreadGap + arm) + thickness`, so give it a fixed-size slot at the view's centre (the example uses a 50-unit box on the centre anchor). It takes no pointer input, never relayouts for spread or marker changes, repaints only while it eases or shows the marker, and allocates nothing.

The game example drives it from the HUD's per-frame sync: spread from ground speed and each shot, the marker on every damage event (`examples/game_ui/core/screens/hud_screen.cpp:129-131` and `HudScreen::sync`, `:247-308`).

## 6b. Screen readers

A HUD is mostly decoration to a screen reader; what matters is spoken. The [accessibility guide](accessibility.md) has the model; for a HUD:

- **Decoration is hidden.** `Crosshair` and `TransientLayer` call `setAccessibilityHidden(true)` in their constructors, so the crosshair and every damage number are absent from the tree (call `setAccessibilityHidden(false)` to bring one back). Hide your own decorative widgets the same way: `vignette.setAccessibilityHidden(true)` removes the widget and its subtree.
- **What changes is announced, not shown.** A damage number is paint; when an event matters to the player, call `ctx.announce("Enemy down")` (or `ctx.announce(text, wb::AccessLive::Assertive)`). It costs nothing while no screen reader is on.
- **What remains speaks itself.** A `ValueBar` is a `ProgressBar` with its range (its value changes reach the reader at most every 0.5 s), a `Counter` speaks its displayed text, the `Minimap` ("Map") and the `Compass` speak the heading, a `ButtonPrompt` its prompt. Name the bars with `setLabel` or `setAccessibleName` ("Health").
- **Anchored widgets** keep their place: a `WorldAnchorLayer`'s children are nodes at their projected rects.
- **World screens.** A world screen's tree hangs under an OS window's root as a `Group` named by its title. Give it the uv-to-window projection the host already uses for ray input, so touch exploration finds its controls:

```cpp
terminal.setAccessibilityProjection(app.window().id(), [&](wb::Rect ui) -> std::optional<wb::Rect> {
    return projectScreenRect(ui);  // the screen's corners through the camera, in window layout units
});
```

`nullopt` keeps the node, navigable by swipe, with an empty rect. Without a projection the screen is still reachable by swipe, under the first OS window, with empty rects. The projection must not throw or change widgets (an exception is deferred to the next `update()`); after a camera-only move call `terminal.content().notifyAccessibilityChanged()` so the rects are projected again. See the [accessibility guide](accessibility.md), section 7.

The reference HUD allocates nothing per frame with a reader active, and the reader adds roughly 3 to 8 us per frame to the bench ([accessibility guide](accessibility.md), section 8).

## 7. Performance

The budget is the spec's reference HUD (1280 x 720): 2 `ValueBar`s and a `Counter`, a circle minimap with 12 markers (4 moving each frame), a compass with 6 markers, a `WorldAnchorLayer` with 20 anchors (14 name plates, 4 of them edge indicators, 6 small bars), a transient layer spawning 2 numbers a frame (about 100 live), and touch controls, under an orbiting camera. The budget is **1 ms per frame** for the host's work plus update, prepare and render on the CPU.

Measured with `widgetbox_hud_bench` (600 frames after warm-up, on a renderer that keeps nothing): local mean 75.4 us (p99 93.9, max 121.7). Time is reported, never asserted in a test; tests count work instead.

What allocates, and when:

- **Nothing per steady-state frame** (after warm-up: the reference HUD case runs one full 360-frame orbit and 30 more frames, then measures 120): `reproject()` of an unchanged anchor set, transient spawns and expiry within capacity, minimap and compass paint and marker moves, world-screen pointer input, `contentHash()`, and the reference HUD as a whole. The first shaping of each new string or glyph size (the text cache) is growth: a HUD whose numbers pass through new sizes allocates until each is cached, so warm up in your own measurements for an orbit or a few seconds.
- **Growth allocates**: adding anchors, kinds or markers; `setCapacity`; creating widgets.
- A `reproject()` call hides and shows an anchor only when its on-screen state changes, which re-arranges only the anchor layer; a stable cluster costs no layout. Keep fast-moving anchors from toggling on and off each frame.
- Prefer `setAnchorPosition` and `moveMarker` over `setAnchor` and `setMarker` in a loop.

## 8. Limits

- Text input and IME for world screens are not routed: the redirect carries keys and gamepad events, but the platform's text input (IME, the soft keyboard) follows each window's own focused widget, so text typed into a world screen's TextField needs host support.
- A live widget subtree has no circular mask without a texture: crop a minimap's map by texture, or use the minimap's circle shape.
- Occlusion of anchors by scene depth is the host's job: return `nullopt` from the projector for an occluded point.
- The reference-HUD bench on CI (Linux default job) runs at a mean of 87.8 us per frame (p99 103.5 us) against the 1 ms budget.
