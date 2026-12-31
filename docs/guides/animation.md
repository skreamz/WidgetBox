# Animation

WidgetBox adds motion to the widget tree without touching layout:

- render transforms and opacity on every widget (`<widgetbox/transform.hpp>`, `Widget::setRenderTransform`, `Widget::setOpacity`), drawn crisp and hit where they are drawn;
- easing curves and a one-value `Tween` (`<widgetbox/easing.hpp>`);
- animations as plain data, the `Animator` that runs them, handles, and the `animate()` builder (`<widgetbox/animation.hpp>`);
- triggers in styles and theme files: on-appear, on-disappear (exit animations), on-enter and on-leave ([theming](theming.md), section 6);
- two HUD widgets, `ValueBar` and `Counter` (`<widgetbox/hud.hpp>`).

Everything is in `widgetbox::core` and in the `<widgetbox/widgetbox.hpp>` umbrella. The `widgetbox_hud_demo` example shows all of it: a health bar and a score counter, a spinning icon from the builder, a menu that slides in from a theme file and a pause panel with a theme exit.

```cpp
#include <widgetbox/animation.hpp>

wb::animate(panel).slideFrom(wb::Edge::Left).fade(0, 1);   // starts at the ';'
```

## 1. Transforms and opacity

```cpp
button.setRenderTransform({.translate = {0, -4}, .scale = {1.1f, 1.1f}, .rotate = 5});
button.setOpacity(0.5f);
```

`RenderTransform` is `translate` (layout units), `scale`, `rotate` (degrees, clockwise on screen) and `origin`, the fraction of the widget's bounds that scale and rotation pivot on (default the centre, `{0.5, 0.5}`). Its matrix is `T(o + translate) * R(rotate) * S(scale) * T(-o)`; `Affine2` is the 2D affine map behind it. A widget's transform applies to it and its whole subtree; nested transforms compose. A call with a non-finite component is ignored.

**What they change, and what not.** A transform and an opacity are applied when painting, around the layout: `bounds()`, `measure`, `arrange` and `scrollIntoView` see the widget as laid out, siblings do not move, and a change only repaints (it never relayouts). That is what makes a moving HUD cheap: a sliding panel or a pulsing button costs a repaint, no layout and no text shaping.

**Crisp at any scale up to 16x.** The Painter does not draw at 1x and stretch. It generates every primitive at a raster scale `k = base * rasterStep(s)` (`base` is the DPI scale times the user zoom, `s` the transform's largest stretch) and then maps each vertex by the residual transform, which never magnifies. `rasterStep` is a quarter-octave ladder (`2^(ceil(4 log2 s) / 4)`, clamped to [1/16, 16]), so a scale animation shapes text at a handful of sizes, cached after its first loop. The rules:

- A residual that is a pure translation is rounded to whole physical pixels: a slide stays pixel-aligned (hit-testing uses the exact value, at most half a pixel apart). An identity residual takes the untransformed path unchanged.
- Text is shaped at the raster scale, so glyphs are rasterised at or above their drawn size.
- Under rotation, rectangles take the anti-aliased polygon path, and gradients, images and nine-slices get a half-pixel transparent fringe around their outer edge (sampling their edge texels), so rotated edges are smooth. Shadows rotate and scale with their widget (the `Effect::Shadow` `uv` contract in `draw.hpp`).
- Clips stay axis-aligned scissors. Under translation and scale they are exact; under rotation a clipping descendant clips to its rotated clip's bounding box (layers clip exactly).

**The documented deviations**: above 16x the raster step stays 16, to bound atlas and tessellation memory, so the residual stretches by `s / 16`. Rotated text is sharp only for glyph runs whose effect is `Effect::SdfText` (a font provider with distance-field glyphs). `wb::text`'s `FontSystem` produces coverage glyphs only, so its rotated text is resampled (slightly soft). Both are known limitations (SDF glyphs in `FontSystem`; scales above 16x). Everyday UI, a 1.1x hover or a 5-degree wiggle, never reaches either.

**Opacity** is a per-widget multiplier, clamped to [0, 1] (NaN is ignored), applied to every vertex alpha of the widget and its subtree; nested opacities multiply (`effectiveOpacity()`). There is no group compositing: the overlapping children of a translucent parent show through each other. Fade a single widget, or children that do not overlap; layers add group opacity. An effective opacity of 0 skips painting but not hit-testing (as in CSS): use `setVisible(false)` or `setHitTestVisible(false)` for an invisible widget that must not take input.

**Culling.** Painting still culls a subtree with its parent: a child translated outside its parent's ink is not drawn while the parent is culled (off-screen or clipped away). Slide the parent, not only the child, in from outside the view.

**Memory.** A widget whose transform and opacity were never set costs one null pointer: the state lives in a block allocated on first use.

## 2. Input follows the drawing

A click on a slid-in, scaled or rotated button lands where the button is drawn:

- `Window::hitTest` maps the pointer through each transform on the way down. A widget whose chain has a singular level (a scale of 0) is neither drawn nor hit, and a capture it holds is dropped at its pointer's next event.
- **Positions are in the widget's own frame.** Every `PointerEvent`, `ScrollEvent` and `DragEvent` a widget's `handleEvent` (or drop hook) receives, routed, bubbled, captured or a Cancel, has `pos` in that widget's frame, the frame of its `bounds()`. Without transforms it is the window's frame, bit for bit as before. A slider dragged inside a parent scaled 2x moves its thumb under the pointer.
- `mapFromWindow(windowPoint)` (nullopt through a singular chain), `mapToWindow(p)`, `mapRectToWindow(r)` and `windowTransform()` convert. `visibleBounds()` is in the own frame; `visibleAt(windowPoint)` answers "is this window point on the widget where it is drawn".
- `tooltipAt(point)` and `contextMenuFor(target, point)` receive the point in the asked widget's own frame, and a tooltip spot's anchor is read in it (the window maps it with `mapRectToWindow`).
- The toolkit maps whatever it hands to the window or the platform: popup anchors (Dropdowns, ComboBoxes, menus, the TextEdit's completion and code cards), tooltip anchors, context-menu points, the IME caret rectangle and Menu's press-drag. A **custom widget that calls a window API from a handler** (`Popup::openAt`, `Popup::openNear`, `Widget::showContextMenuAt`) must map its own-frame rects with `mapRectToWindow` and points with `mapToWindow` first.
- The hover is re-hit-tested after an update in which a transform changed, so a button sliding under a resting pointer becomes hovered.
- **Focus moves by what is drawn.** Arrow keys and the gamepad's D-pad pick the next widget by the drawn rects (`mapRectToWindow(bounds())`), so in a carousel or a menu fanned out by transforms focus goes the way the player sees; a widget whose transform draws nothing is skipped. `scrollIntoView()` (which keyboard and gamepad moves call) reveals the drawn rect too.

Documented gaps:

- An **open popup** is placed at its anchor's drawn box when it is laid out; a transform change alone does not move it. A popup anchored to a widget that keeps moving re-places at the next layout.
- **Transforms between a `DockArea` and its stacks** are not handled by docking (drop markers and drags assume the area's frame). Docking inside an animated transform is not a game-UI case.
- A widget that moves its own bounds by pointer deltas (a dragged frame) should not carry a scale or rotation of its own while dragged: its frame moves with it and the deltas drift.
- A handler that sets a render transform on an ancestor in the middle of a bubble: the next level of that one dispatch gets a position mapped before the change (theoretical; the next event is right).

## 3. The frame clock

`Context::update(dt)` is the clock. `dt` is cleaned as for timers (a NaN, infinite or negative `dt` counts as 0) and multiplied by `Animator::timeScale()` (default 1; 0 freezes everything; NaN, negative or infinite values are ignored). Each update, after the timers, the animation step runs: widget ticks, then animation instances, then the `onFinish` callbacks due, in end order. Then come the styles (enter and leave triggers, theme restarts), layout, and the appear starts, before anything paints, so a widget's first frame already shows its animation's first values. That holds for size-relative values too (`slideFrom(edge)`, `slideTo(edge)`, percent translations in theme files): an animation started on a widget that has not been laid out yet (just added, or shown for the first time) is evaluated again after the layout, before the first paint, so it never flashes at its resting place for a frame.

```cpp
ctx.animator().setTimeScale(0.25f);   // slow motion; 0 pauses every animation and tick
```

**What begins in an update** gets at most one frame, 1/60 s, of that update's `dt`. An app that rests wakes on an event, and `dt` is then the whole wait: a counter, a hover fade or an `animate()` that the event starts was not there for it, so it plays from its beginning. Everything that was running gets all of `dt`, and an animation that changes course (a new value for a counting `Counter`, a new target for a running `scrollTo`, an `animate()` on a property that another one drives) or is stopped (`stop()`) first moves on to where it is by now. `Context::time()` and the timers that were running go on by all of `dt` as well.

This covers what events, jobs (`Context::post`), timers and ticks start, and with `wb::App` also what its handlers start ahead of an update: the update handler, the event filter, and those for a close, a resize and the lifecycle. **A timer or a toast** started in one of these counts from the moment of the call, though `Context::time()` moves on only in the update that follows: `addTimer(0.3, ...)` fires 0.3 s later, however long the app rested before. In a loop of your own, what you start between two updates counts from the update before, so the next `dt` ages it in full: after a long wait, start it in one of those places, or after the update. One thing the library cannot see: a widget of your own that is ticking already gets the whole `dt` in `tick`, also when it has just begun something new.

**A pause ended by a click** follows the same rule. What `resume()` or a time scale set back from 0 (`Animator::setTimeScale`, `Widget::setTimeScale`) lets go on in an update gets one frame of its `dt`, and so does an instance after `seek()`: a game that rested under its pause menu goes on from where it stood. What the pause did not hold gets all of `dt`: style and theme transitions go on under `Animator::setTimeScale(0)`. The other way round, what an update pauses or freezes is first given the time that passed before; a widget is ticked once more for it in that update, with `effectiveTimeScale()` at 0 already (so do not divide `dt` by it). A change from one scale above 0 to another is no pause: the new scale counts for the whole `dt`. A widget moved out of a frozen subtree gets the whole `dt` as well.

**Redraw on demand.** While a tick or an unpaused instance past its delay runs on something drawn, the update requests a redraw. Delayed instances, paused instances and sleeping ticks do not, and neither do instances whose targets are not drawn: hidden, under a hidden ancestor, in no window, or under an ancestor's transform that draws nothing (a scale of 0); their changes request no redraw either. A target's own transform does not count: a pop-in from scale 0, or a keyframe hold at 0, redraws every frame. `Context::timeUntilNextTimer()` reports the earliest delayed start or wake in real seconds (animation time divided by the time scale; nothing while the scale is 0, the Animator's or a subtree's: see "Time scale per subtree" below), and for an instance whose targets are not drawn, its end (so its `onFinish` runs on time); an endless one on hidden widgets (a spinner on a closed loading screen) lets `wb::App` sleep, and catches up from the elapsed time when something wakes it.

**Skins are not scaled.** Sprite-sheet skins run on `Context::time()`, the unscaled frame clock, not on the Animator's scaled time: a paused game (time scale 0) still animates its menus' flipbooks. They redraw only when a frame changes, and `Context::timeUntilNextTimer()` includes the next change ([skinning guide](skinning.md), section 8).

### Time scale per subtree

`Widget::setTimeScale(s)` scales one subtree's animation time: a HUD frozen under a pause menu, a slowed-down board, while the rest of the window runs normally. Scales multiply down the tree, and `effectiveTimeScale()` is the product over the widget and its ancestors times `Animator::timeScale()`.

```cpp
hud.setTimeScale(0);        // the HUD holds still under the pause menu
board.setTimeScale(0.5f);   // half speed for the board and everything in it
float s = piece.effectiveTimeScale();   // 0.5 * animator().timeScale()
hud.setTimeScale(1);        // runs again from where it stopped
```

- It scales the subtree's ticks and `onTick` dt, the animation instances that belong to it (an instance belongs to the widget it was started on, theme triggers included), its exits (an exit ghost plays on at the subtree's speed), its `TransientLayer`s, and its state and theme transitions. Style and theme transitions use the subtree's product alone, without `Animator::timeScale()`, which has never applied to them.
- 0 freezes all of that: no ticks (but for one, for the time before: when an update that took long freezes it, or while a sleeping widget is being woken), no advance, no redraws, and `Context::timeUntilNextTimer()` ignores the frozen subtree, so a frozen HUD's endless spinner does not keep `wb::App` awake. A ticking widget stays ticking and resumes with no time banked. Reduced motion still finishes and freezes instances, and snaps transitions, in a frozen subtree.
- A NaN, negative or infinite scale counts as 0 (infinite is not a huge speed-up); `timeScale()` returns what was stored. A product too large for a float is the largest float.
- A widget moved out of a frozen subtree (`moveTo`) runs again at once, and one moved into it freezes. Changing a scale requests a redraw, so a thawed subtree runs in the next update.
- **Timers are never scaled.** `Context::addTimer`, `addRepeatingTimer` and `wb::Timer` run on `Context::time()`, so a timer started by a frozen widget's code still fires on time. Per-frame work that should pause with its subtree belongs in `onTick`.

**In tests**, drive the clock yourself: `ctx.update(1.0 / 60)` advances every animation by one 60 Hz frame, deterministically; the project's tests count frames, never wall-clock time.

## 4. Animations as data

An `Animation` is plain data, so a tool can build, save or edit it (a timeline editor is the intended consumer):

```cpp
auto pulse = std::make_shared<wb::Animation>();
pulse->name = "pulse";
pulse->repeat = -1;   // forever
pulse->yoyo = true;   // every odd iteration backwards
for (wb::AnimProperty p : {wb::AnimProperty::ScaleX, wb::AnimProperty::ScaleY})
    pulse->tracks.push_back({.property = p, .duration = 0.5f,
                             .keys = {{.at = 0, .value = 1, .easing = wb::Ease::InOutQuad}, {.at = 1, .value = 1.1f}}});
wb::AnimationHandle h = ctx.animator().start(button, pulse);
```

- `AnimationTrack`: one property (`AnimProperty`: `TranslateX`, `TranslateY`, `ScaleX`, `ScaleY`, `Rotate`, `OriginX`, `OriginY`, `Opacity`, the style colours `Background`, `Foreground`, `BorderColor`, `Radius`, the effect values of the [effects guide](effects.md) section 3, the skin values `SkinTint` and `SkinFrame` (section 7), and `Custom`, a host property named by `custom`), of one target (`target` 0 is the started widget, i the i-th of `StartOptions::extraTargets`), from `start` for `duration` seconds within one iteration.
- `AnimationKey`: `at` (a fraction of the track's duration), `value` (or `color`), `fromCurrent` (take the value from the property: at offset 0 its value when the instance starts, so an animation that interrupts another continues from where it was; at a later offset its underlying value, see below), `ofSize` (`value` is a fraction of the target's own width for `TranslateX`, height for `TranslateY`, read at every evaluation), and `easing`, which shapes the segment from this key to the next.
- `Animation`: `tracks`, `delay`, `repeat` (extra iterations; -1 forever), `yoyo`, `fill` (`Hold` keeps the last values; `Revert` restores each property's underlying value) and `stagger` (started on a widget, the animation plays on each of its visible children instead, child i offset by `i * stagger`). `iterationSeconds()` and `totalSeconds()` give the timing; `normalize()` sorts keys, clamps `at` to [0, 1] and cleans timings.

**Evaluation.** At track time `tau`, `u = tau / duration` clamped to [0, 1]; before the first key the first value, between keys `lerp(v_i, v_i+1, keys[i].easing(local))` (colours lerp too), after the last the last value. Every track applies its first value from the instance's start (during the delay too), so a later step never flashes an old value. Tracks on the same property of the same target form a sequence: only the latest one that has started writes. Degenerate data is safe: NaN, infinite or negative timings count as 0, a key whose `at` is below the previous key's counts as the previous key's, a track with no keys is dropped, and a non-finite result leaves the property unchanged.

**Underlying values.** The newest animation wins each (widget, property): one that takes a property from an animation still running on it continues from where that one was (its `fromCurrent` keys at offset 0), but it inherits that animation's *underlying* value, the property's value from before the first of them started. Implicit end keys (`fromCurrent` past offset 0, such as a theme keyframe list without `to`), `Revert` fills and exits return to that value. So a popup whose pop-in is closed and reopened half way, or a hover pulse interrupted by its leave, ends at its resting values, never at the half-finished ones the interrupted animation left (as CSS animations return to the underlying value).

**Easing.** `Ease` names the curves: `Linear`, `Smoothstep` (the style transitions' curve), `InQuad`, `OutQuad`, `InOutQuad`, `InCubic`, `OutCubic`, `InOutCubic`, `InBack`, `OutBack`, `InOutBack` (overshoot 1.70158), `OutElastic` (period 0.3), `OutBounce`, and `CubicBezier`, made by `Easing::cubicBezier(x1, y1, x2, y2)` as in CSS (the x values are clamped to [0, 1]; the y values may overshoot). Back, Elastic and Bounce leave [0, 1] in between.

**Do not modify an `Animation` while an instance runs on it** (the instances read it every update). Change a copy and start that; theme reloads and editors replace the `shared_ptr`.

## 5. The builder

`animate(widget)` returns an `AnimationBuilder`; the chain starts at the end of the statement:

```cpp
wb::animate(panel).slideFrom(wb::Edge::Left).fade(0, 1);
wb::animate(card).scaleTo(1.1f).then().scaleTo(1);                    // 1 -> 1.1 -> 1
wb::animate(title).fade(0, 1).then().with(body).fade(0, 1);           // body after title
wb::animate(icon).duration(2).ease(wb::Ease::Linear).rotate(0, 360).repeat(-1);
wb::AnimationHandle h = wb::animate(toast).delay(3).slideTo(wb::Edge::Right).start();
```

- **Settings come before the tracks they shape.** `duration` (default 0.25 s) and `ease` (default `OutCubic`) apply to the tracks added after them, in this step and the later ones: write `duration(2).rotate(0, 360)`, not `rotate(0, 360).duration(2)`. `delay` applies to the tracks added after it in the current step; `then()` resets it to 0, while duration and ease carry on.
- **Steps.** Tracks go into the current step. `then()` opens a step that starts where everything so far ends. `with(w)` sends the tracks added after it to another widget.
- **Two-value forms** go from `from` to `to`: `translate`, `fade`, `scale` (ScaleX and ScaleY), `rotate`, `color` (`Background`, `Foreground` or `BorderColor`), `radius`, `property(name, from, to)` (a host property, section 7). `slideFrom(edge)` translates from one own width (Left, Right) or height (Top, Bottom) away to 0, read at every update; `slideFrom(edge, distance)` from `distance` layout units away; `slideTo(edge)` to one own size away. `origin(fraction)` sets the pivot; `keys(property, keys)` adds a track with your own keys.
- **To forms continue.** `translateTo`, `fadeTo`, `scaleTo`, `rotateTo`, `colorTo`, `radiusTo` and `propertyTo` start from the property's value when the animation starts, or, when an earlier step already animates that property on that target, from where that step ends. So `scaleTo(1.1f).then().scaleTo(1)` goes 1 -> 1.1 -> 1, and an HP-style `propertyTo("hp", 40)` continues from wherever it is.
- **Whole-animation settings:** `repeat`, `yoyo`, `fill`, `startDelay` (the animation's `delay`), and `onFinish`, which runs once when a started instance ends (`AnimationEnd::Completed` or `Stopped`).
- **Several targets with a stagger:** `animate(targets, stagger)` adds every track once per target, target i offset by `i * stagger`:

  ```cpp
  std::array<wb::Widget*, 3> rows{&a, &b, &c};
  wb::animate(rows, 0.04f).slideFrom(wb::Edge::Bottom, 20).fade(0, 1);
  ```

  A `then()` after staggered tracks starts after the last target's tracks end, so put each target's whole sequence in one step (with `delay()` offsets) when every target should run its steps back to back.
- **Ending the chain.** `start()` starts it and returns the handle; `build()` returns the `Animation` and starts nothing (a second `build()` returns the same data; `onFinish` is not part of the data). Otherwise the destructor starts it, unless an exception is unwinding. A moved-from builder is inert. Do not keep a reference to the temporary: `auto& b = animate(w).fade(0, 1);` dangles at the `;` (write `auto b = animate(w); b.fade(0, 1);`).

## 6. Handles, lifetime and "newest wins"

`AnimationHandle` answers `running()`, `paused()` and `elapsed()`, and can `pause()`, `resume()`, `stop()` (end `Stopped`: values stay, or revert with `AnimFill::Revert`), `finish()` (jump to the end, end `Completed`) and `seek(seconds)`. Neither `stop()` nor `finish()` calls back synchronously: the `onFinish` runs in the next update. A handle is a weak reference: one for an ended instance, a destroyed widget or a destroyed `Context` is inert (false, 0, does nothing). `ScopedAnimation` owns a handle and stops it on destruction, with its values where the last update left them (`release()` gives it up); `Animator::stopAll(widget)` stops every instance on a widget.

**Lifetime.** Completion callbacks, host setters and ticks are user code: they run inside a `DispatchGuard` and may remove or destroy any widget and start or stop animations. A widget destroyed mid-animation drops its tracks; an animation never calls back for a destroyed target (its `onFinish` does not run). Instances started from a callback, tick or setter advance from the next update. `~Widget` runs no user code.

**Newest wins.** Each (widget, property) is driven by one instance: starting an animation takes the properties it animates from the instance that drove them, which drops those tracks (an instance left with no tracks ends `Stopped`). Hovering on and off quickly therefore never fights: the latest animation owns the scale.

**Errors.** A throwing callback, tick or setter propagates from `update()` once the engine is consistent; the callbacks still due run in the next update. Where throwing is impossible, the error is deferred and rethrown from the next `Context::update()`: a host setter that throws during the builder's destructor start, a `ScopedAnimation`'s destructor stop, or an exit's first values. An explicit `start()`, `stop()` or `stopAll()` propagates directly; what it stops has ended all the same. An instance whose start threw has ended without calling back (and without reverting the values already applied).

## 7. Style values and host properties

**Style values.** `Background`, `Foreground`, `BorderColor` and `Radius` animate the widget's own style (not its parts). They are overrides on top of the theme: the state transitions keep running underneath, `style()` and paint see the override, and `Widget::clearAnimatedStyle()` (or a `Revert` fill) brings the theme's values back. Padding, border width and font fields are never animated (they would relayout).

**Skin values**. `SkinTint` animates the widget's own `skinTint` (through the key's `color`) and `SkinFrame` the frame of its own skin's sprite sheet (floored and clamped to `[0, count - 1]`); parts' skins are not reached. Builder: `.skinTint(Color from, Color to)` and `.skinFrame(float from, float to)`; theme keyframes: `skin-tint` and `skin-frame`.

```cpp
wb::animate(heart).duration(0.4f).skinTint({255, 255, 255, 255}, {255, 80, 80, 255}).repeat(1).yoyo();  // a hit flash
wb::animate(gauge).duration(1).skinFrame(0, 15);                                                     // scrub a 16-frame sheet
```

Like the effect values they replace their field (absolute) and never relayout. A held value outlives the skin it was written on and applies again when a skin is set again; `clearAnimatedStyle()` drops it. While a `SkinFrame` value is held it replaces the frame clock's frame, and the widget requests no clock redraws for its skin, so a HUD can show a sheet by value (a charge level, a gauge) with no flipbook running.

**Host properties.** Anything the host owns can be animated by name:

```cpp
light.setAnimatableProperty("intensity",
    [&](float v) { scene.setLightIntensity(v); },     // set: from the animation step, a start or a stop
    [&] { return scene.lightIntensity(); });          // get: for keys that start from the current value
wb::animate(light).property("intensity", 0, 1).then().propertyTo("intensity", 0.3f);
```

A theme file reaches it as `x-intensity` (section 6 of the [theming guide](theming.md)). The setter never runs from layout or paint; an empty `set` removes the property.

## 8. Ticks and Tween for custom widgets

A custom widget that animates its own state uses level 1 of the engine: `startTicking()` (protected) makes `tick(dt)` run in every update until it returns false, and each update in which a tick ran requests a redraw (see "While it is hidden" below). `Tween` is one eased value:

```cpp
class Flash : public wb::Widget {
public:
    void hit() { glow_ = {.from = 1, .to = 0, .duration = 0.4f}; startTicking(); }

protected:
    bool tick(float dt) override { return glow_.advance(dt); }
    void paintContent(wb::Painter& p) override {
        p.fillRoundedRect(bounds(), 4, wb::Color{255, 64, 64, static_cast<std::uint8_t>(255 * glow_.value())});
    }

private:
    wb::Tween glow_{};
};
```

`Tween` has `from`, `to`, `duration`, `delay`, `elapsed` and `easing` (default `OutCubic`); `advance(dt)` returns whether it still runs (its delay included), `retarget(to, duration)` continues from the current value, `snap(v)` jumps. A widget with nothing to show for a while (a delay) calls `sleepTicking(seconds)`: its ticks pause, it requests no redraw, and `timeUntilNextTimer()` reports the wake. `wakeTicking()` wakes it early and returns the time slept, so a widget about to change course can first apply it. `startTicking` does nothing for a widget in no window: call it once the widget is in one.

**While it is hidden.** A tick may be a timer, so by default a widget ticks and keeps the app awake also while it is not drawn: hidden itself or by an ancestor, or scaled to nothing. When `tick` only moves what is seen, say so:

```cpp
protected:
    bool ticksWhenHidden() const override { return false; }
```

Then, while the widget is not drawn, its ticks ask for no redraw and `timeUntilNextTimer()` leaves it out, so the app can rest. It still ticks in the updates that run for other reasons, and `dt` covers the time between, so shown again it is where it would have been. Between two updates its animated value can be an old one. `ValueBar`, `Counter`, `Crosshair`, `Switch` and the refresh spinner of a `ScrollArea` do this, and a new value given to a hidden one of the first four asks for no redraw either. A subclass of one of them whose own `tick` must go on while hidden returns true again. An `onTick` handler keeps ticking on a widget that says nothing, and on a `Switch` or a `ScrollArea`, which look for one. On a widget of your own that returns false and whose `tick` calls `Widget::tick`, the handler no longer wakes the app while the widget is hidden: return true when a handler matters.

**Without a subclass.** `Widget::onTick(fn)` runs `fn(dt)` through the base `tick` in every update (same `dt` and rules) while it returns true; once it returns false it is removed, and calling `onTick` again starts a new run. An empty `fn` removes it, and a handler set before the widget is in a window starts when it is added. A per-frame driver needs no widget of its own:

```cpp
root.onTick([&](float dt) {
    playback.advance(dt);
    return playback.playing();   // false: the handler is removed and the window can idle
});
```

A subclass that overrides `tick` without calling `Widget::tick` never runs the handler.

## 9. Triggers: appear, disappear, enter and leave

A style can name animations to play (`Style::triggers`, `StylePatch::onAppear`, `onDisappear`, `onEnter`, `onLeave`; in a theme file `on-appear: pop-in`):

```wbtheme
Panel.menu   { on-appear: pop-in; on-disappear: fade-out }
Button:hover { on-enter: wiggle; on-leave: settle }
```

- **Appear** plays when a widget becomes effectively visible in a window: added under visible ancestors, `setVisible(true)`, moved from under a hidden parent or from another window. The newly visible subtree is walked top-down and every widget with the trigger starts it, after that update's layout and before anything paints. A move between visible parents of one window does not replay it. `setVisible(true, Transition::Immediate)` shows without playing appear: the virtualized views (ListView, TreeView, TableView, GridView) re-show recycled rows that way, so scrolling never replays on-appear. A TabView page switch is a real appear and plays it.
- **Enter and leave** follow the state cascade: on a state change, the new style's enter starts when it differs from the old style's, and the old style's leave starts when it differs from the new one's. They do not play for the state a widget is created in, for a change that comes with a whole re-resolve (a theme change, hot reload or `setTag` in the same update), or on a widget that is hidden or exiting. When the state that named an enter is left (the new style's enter differs), a **repeating** enter (any `repeat` but 0, `infinite` or finite) still running stops and reverts, as a CSS animation ends with its selector: a `Button:hover { on-enter: pulse }` pulses only while hovered. The leave starts first, so a leave that animates the same properties takes them from where the enter was (`Button:hover { on-enter: pulse; on-leave: settle }` settles from the current scale), and only what the leave does not animate reverts. An enter that plays once plays to its end.
- **Disappear (exits).** `remove()` and `setVisible(false)` on a widget that is effectively visible in a window and has a disappear trigger play it as an exit. The widget leaves the layout at once (siblings close the gap), focus, hover and captures leave (`blurred` fires), and it is painted as a ghost at its last bounds while `exiting()`, never hit. `remove()` then removes it when the exit ends; meanwhile `removalPendingFor` is true and `moveTo` refuses. An exit always restores the values it changed when it ends (their underlying values: an exit that interrupts a half-finished appear restores the values from before the appear), so the next show starts clean, and it is cut after `Animator::kMaxExitSeconds` (5 s of animation time). An exit with nothing to animate is a plain hide or removal.

`Transition` chooses, for shows, hides and removals alike: `remove()`, `setVisible(false)` and `setVisible(true)` mean `Transition::Animated`; `remove(Transition::Immediate)` and `setVisible(false, Transition::Immediate)` skip the exit, `setVisible(true, Transition::Immediate)` the appear. (It is about these appear and disappear animations, not the theme's state transitions.) **The toolkit's own removals and hides are immediate** (rows, items, popup content, drag ghosts, cards, dock parts), so a theme that puts `on-disappear` on every widget never changes the toolkit's own child counts; so are its re-shows of its own parts (a property editor shown again after an error, a code card's label, a dock part or a toolbar's overflow button), which never replay on-appear.

**Overlay exits (opt-in).** Closing a `Popup` (and so a `Menu`, a Dropdown's list or a submenu), a `Dialog`, a `Toast` or the window's tooltip plays an exit only when the surface has an `on-disappear` of its own: from a theme rule naming its type (`Popup`, `Menu`, `Dialog`, `Toast`, `Tooltip`) or a tag it carries, or from its code style (`setStylePatch`). A rule for every widget (no type, no tag) does not count, so such a theme still closes overlays at once, and the built-in themes define no exits. Everything but the picture changes at the moment of closing: `isOpen()` is false, the surface is off the popup or modal stack and takes no input or hit tests (a click on its area reaches what is beneath), focus has returned, and `closed`, `finished` (accept or reject) are emitted, so app logic never waits on an animation. The surface is then painted as a ghost until the exit ends (capped by `Animator::kMaxExitSeconds`, on the clock of its subtree's `effectiveTimeScale()`, the Animator's global scale included). So under `Animator::setTimeScale(0)`, or with the surface's own subtree frozen, a closed overlay's ghost holds, painted but inert, until time runs again. To pause a game while its menus stay live, freeze the game's subtree (`Widget::setTimeScale(0)` on it, or `ScreenOptions::pauseBelow`) instead of the global scale. A Dialog's scrim fades out over the exit's time, whatever the exit animates. A closed Toast leaves the stack at once (the others restack) and is removed when its exit ends. Opening the surface again during its exit drops the ghost and opens it fresh; destroying it, its anchor or its owner meanwhile ends the ghost cleanly. Under reduced motion the exit ends in the next update, as every exit does. A content tooltip (`setTooltipContent`) fades with its content widget, which is removed when the exit ends (or at once when another tooltip shows). What decides is the rule that wins the `on-disappear` cascade, not the animation: `* { on-disappear: fade-out }` with `Menu { on-disappear: fade-out }` gives menus the exit and leaves the other overlays immediate.

```cpp
// fadeOut and slideDown: std::shared_ptr<const wb::Animation> (or a theme file's @animation)
auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
theme->rule({"Menu"}, {.onDisappear = fadeOut});    // menus and submenus fade out
theme->rule({"Dialog"}, {.onDisappear = slideDown}); // the scrim fades with it
```

The edge cases, as built:

- `remove()` again, `remove(Transition::Immediate)`, the parent's removal, or the window's or Context's destruction during an exit removes the widget at once. `setVisible(true)` during a `remove()` exit removes it at once too (the removal wins); during a `setVisible(false)` exit it stops the exit (values restored) and plays appear again.
- A host setter that throws while an exit's first values are applied leaves a plain hide (or removal); the error comes out of the next `update()`. The values the exit's earlier tracks had already applied stay applied.
- A throwing appear start propagates from `update()` and drops that update's remaining appear starts.

**Theme changes.** When a widget re-resolves against a changed theme (hot reload, `setTheme`, `setTag`, a different theme object), each running animation one of its triggers started is restarted in the next update with the new theme's animation of the same name, at the same elapsed time (so an artist retunes a looping animation live), or stopped with its values reverted when the new theme has none (unless the widget's new style still names that very animation object: it runs on). Code-started animations are never touched. The built-in themes define no animations and no triggers.

## 10. ValueBar and Counter

**ValueBar** is a game-style health or mana bar:

```cpp
auto& health = hud.add<wb::ValueBar>();
health.setRange(0, 100).setValueImmediate(100);
damage.onClick([&] { health.setValue(health.value() - 17); });
```

- **A hit** (a decrease): the fill eases to the value over `fillSeconds` (default 0.15); the trailing **lag** bar holds at the higher of its value and the fill's until `fillSeconds + lagDelay` (0.4) after the latest hit, then eases down over `lagSeconds` (0.5). Every hit restarts that hold, so frequent hits keep the lag held at its highest until they stop: what a burst took shows as one block.
- **A heal** (an increase): the trailing **gain** bar jumps to the value; the fill holds for `lagDelay`, then eases up over `lagSeconds`. Only hits restart a hold: regeneration (a heal every frame while the fill already heads up) keeps the fill moving on its curve, and a heal while the fill still drains keeps the drain's pace.
- `setTiming(fill, lagDelay, lag)`, `setEasing(e)` (default `OutCubic`; an overshooting easing such as `OutBack` may push the fill past the trailing bar for a few frames) and `setFillFrom(edge)` (by default the side where the layout starts: `Left`, or `Right` in a right-to-left layout; `Top` and `Bottom` fill vertically). `displayedValue()` and `trailingValue()` read the bars.
- Theme parts `fill`, `lag` and `gain` over the widget's own background (the track); built-in rules: track `$border`, fill `$primary`, lag `$warning`, gain `$success`, radius 3.

**Counter** counts to each new value: a score, a coin total, a percentage, a timer.

```cpp
auto& score = hud.add<wb::Counter>();
score.setGrouping(true).setReserveDigits(7).setPrefix("$");
score.setValue(score.value() + 1250);   // counts over 0.6 s

auto& lap = hud.add<wb::Counter>();
lap.setTimeFormat(wb::CounterTime::MinSecMillis).setReserveDigits(2);
lap.setNumberImmediate(lapSeconds);     // "1:15.400", every frame without counting
```

It counts from the displayed value over `seconds` (default 0.6) along the easing (default `OutCubic`), interpolated in `double` and clamped to the `int64_t` range; the last frame shows the exact value. `setValue` takes an integer (exact over the whole `int64_t` range) and `setNumber` a double; the `Immediate` forms jump. The text is prefix, the number and suffix, right-aligned:

- **Plain** (`CounterTime::Off`): `-` for negatives, the integer part (with `setGroupSeparator`, every three digits when grouping) and `setDecimals(n)` digits (0 to 6) after `setDecimalSeparator`, rounded half away from zero. Without a call the two separators are the region's (`Context::setRegion`; `,` and `.` by default); one that you set wins over every region. Where you set one and the region's other one is the same, the region's becomes `.` (or `,` when yours is `.`).
- **Time**: the value is seconds. `MinSec` is m:ss, `MinSecMillis` m:ss.fff (the decimal separator before the milliseconds) and `HourMinSec` h:mm:ss; minutes or hours keep counting past 59. Whole seconds round at rest and show the seconds passed while counting. Grouping and decimals do not apply.

`measure` reserves `max(reserveDigits, the integer or leading time field's digits of value() and of the displayed value)` digits, plus the fixed separators, decimals and time fields, so a count never relayouts; an overshooting easing (`OutBack`) may draw a digit past the reserve for a moment.

Both widgets only repaint as they move: no relayout, no `Animator` instance per change, no allocation. They tick only while a tween runs, and a ValueBar holding its lag sleeps (no redraws) until the hold ends.

## 11. Performance

**Zero allocation per frame in steady state**, proven by `widgetbox_alloc_tests` (desktop): painting a static window, a moving, scaled, rotated and translucent subtree, a running looping animation, style colour, radius and host property tracks, exits and trigger animations, a draining ValueBar, a counting Counter, and skinned widgets cross-fading and running flipbooks ([skinning guide](skinning.md), section 13) all allocate nothing per frame after warm-up; restarting a shared animation (a theme's hover pulse) on a warm pool allocates nothing, and hovering in and out of looping enter animations (each loop stopped by its leave) adds no allocation to what resolving the hovered styles costs.

What does allocate:

- starting a new animation that is not shared: each builder chain builds a fresh `Animation`;
- the first time a text size is shaped: the first frame at each raster step of a scale animation, the first draw of each Counter character;
- a widget's first transform, opacity, ticks or animation (its visual block, once);
- a `Painter` made with its public constructor allocates its stacks once per Painter (`Context::paintWindow` reuses each window's).

Counted work: a moving value never runs layout; transforms and animated style values only repaint. Each widget lists the instances that animate it, so closing a window, a theme reload and `stopAll` visit only those (linear in the animated widgets), never the whole pool once per widget.

## 12. Reduced motion

`Context::reducedMotion()` is the app's `setReducedMotionOverride` if set, else the system's setting (`setSystemReducedMotion`, reported by the native module or the App; [mobile guide](mobile.md), section 16). Under it:

- **Finite animations jump to their end.** A running non-essential animation applies its final values in the next update (an `AnimFill::Revert` one restores its underlying values instead) and ends `Completed` in that update's callback phase, so `onFinish` runs once. One started under reduced motion ends in the update after its start. Theme triggers and `ScreenStack` transitions follow the same rule.
- **Endless ones freeze.** An animation that repeats forever goes back to its first values and holds them: it stays running, requests no redraws, and ends only when stopped.
- **Exits always end**, endless ones included, restoring their values, so a removed widget goes.
- **Snaps.** Style state `transition`s and `Context::setTheme(theme, seconds)` blends snap; `ScrollArea::overscrollStyle()` is `Off` (a fling still runs).
- **Essential animations run normally.** One that conveys meaning, a progress indicator or a loading spinner, is started with `Animator::StartOptions::essential = true`. `AnimationBuilder` has no `essential()` setter yet, so start such an animation through `Animator::start` with the option.

Turning reduced motion on finishes or freezes the running non-essential animations in the next update; a paused one is reduced when it is resumed. Turning it off affects only animations started afterwards. Time-driven effects, animated skins, `Tween`s a custom widget runs itself, `ValueBar` and `Counter` keep moving: check `reducedMotion()` in your own ticks.
