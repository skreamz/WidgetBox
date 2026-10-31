# WidgetBox Layer 3a: Animation (transforms and opacity without relayout, the tween and keyframe engine, theme-file animations and triggers, HUD bars and counters) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** The animation layer of the game kit (design §2 goals 1 and 2, §6 "3a"): every widget gets a visual transform (translate, scale, rotate about an origin) and an opacity that animate without relayout and stay crisp; input (hit-testing, captured pointers, focus rings, injected pointers) follows what is drawn; an engine runs tweens and keyframed animations as data, with easing, delays, repeats, yoyo, staggers, sequences across widgets, completion callbacks and an injectable frame clock, allocating nothing per frame in steady state; theme files define named animations and trigger them on appear, disappear and state changes, with hot reload; `ValueBar` (with the lagging second bar) and `Counter` are the engine's first users.

**Architecture:**
- **The transform lives on the widget and is applied by the Painter, at paint time, to vertices.** A lazily allocated per-widget visual block holds the `RenderTransform` and opacity; `Widget::paintTree` pushes them onto a Painter transform and opacity stack around the widget's subtree. Nothing is rasterised and then stretched: geometry and text are generated at a raster scale snapped *up* to a quarter-octave ladder, and only a residual of at most 1 (plus rotation and translation) moves the vertices. With no transform and opacity 1 the draw list is byte-identical to today's.
- **Input maps through the inverse.** Hit-testing applies each visited widget's inverse transform once; every position a widget's handler receives is in that widget's own (untransformed) layout frame, so existing widget code (sliders, text fields, item views) works unchanged inside a scaled or rotated parent.
- **Two engine levels on one clock.** `Context::update(dt)` is the frame clock (tests inject dt). Level 1: `Tween` values and widget ticks (`Widget::startTicking`/`tick`), for widgets that animate their own state (ValueBar, Counter, 3f's transients). Level 2: `Animation` data (tracks of keyframes on widget properties) run by the Context's `Animator`, started from code (`animate(w)...`) or from theme triggers. The app redraws only while something animates.

**Tech Stack:** C++26 mode (common subset), CMake 4.4, Ninja, doctest 2.4.12, SDL 3.4.18 (renderer only: one fragment-shader line, recompiled with the pinned `tools/compile_shaders.cmake` tools). Compilers: GCC 16.2, Clang 23, NDK r30.

**Spec:** `docs/superpowers/specs/2026-10-31-layer3-game-kit-design.md` (§2 goal 1 "Text and vector shapes stay sharp at every scale … Nothing is drawn at a low resolution and stretched up", "Only what changed is rebuilt. A health bar moving does not relayout the screen"; goal 2 in full; goal 8 first bullet, "Bars and counters that animate between values, including a 'lagging' second bar"; §4 "allocation spikes, relayout every frame"; §5 "Bounds are counted, never wall-clock, in tests. Animation time comes from the frame clock and is injectable for tests"; §6 "3a", "Input follows what the player sees"; §7 "per-state style transitions (`transitionSeconds`), which 3a extends rather than replaces", lifetime rules; §8 "allocates nothing per frame in steady state", "Behaviour tests for animation timing (injected clock)", the three checkers). **Depends on** Layer 2f-2 merged to `main`.

## Global Constraints

- Everything in 2f-2's Global Constraints that applies to core, verbatim: the C++26 subset and the iOS 15 / NDK bans (no `std::filesystem`, `std::format`, `std::regex`, float `from_chars`/`to_chars`, `atomic::wait`, `barrier`/`latch`, `std::expected`), and no C++23 library feature missing from the NDK's or Apple's libc++ (heterogeneous `erase`/`find` on unordered containers included; `std::map` with `std::less<>` lookup is C++14 and allowed), MIT and no new dependency, no OS calls in core (only `src/sdl3/` touches SDL; no SDL in core), ASCII public headers (`\u` escapes in `.cpp`), `-Werror`, `-Wshadow` clean (`wb_set_warnings` on every new target), single-threaded UI with safe removal from any handler, doctest with no `;` in test names, layout units, counted (never timed) bounds in tests.
- **No enumerator named `None`** (X11 macro; `tests/core/test_hostile_macros.cpp`): this plan uses `Ease::Linear`, `AnimFill::Hold`, `RemoveMode::Immediate`.
- **Theme rules:** a task that adds built-in rules adds them in the same task to `src/core/themes_builtin.cpp` (`addRules`), `examples/theme_switcher/themes/widgets.wbtheme` (same order, tokens as `$name`) and `kBuiltinTriples` in `tests/core/test_theme_file_examples.cpp`. Built-in themes define no animations and no triggers.
- **Layout rule:** `measure` and `arrange` run no user code; signals and callbacks run from handlers, `afterLayout()`, timers or the animation step, never from `measure`/`arrange`/`paint`. Transform, opacity, animated style colours and radius, and host animatable properties never call `invalidateLayout()`.
- **Fluent helpers:** every public `Signal` has an `onName` helper; new widgets re-declare `setTooltip` returning their own type.
- **Lifetime (Layer 1, verbatim in spirit):** user code (completion callbacks, host property setters, `tick` overrides) runs inside a `Context::DispatchGuard`, may remove or destroy any widget or start and stop animations, and an exception propagates from `update()` after the engine's state is consistent. An animation never calls back for a destroyed target. `~Widget` runs no user code.
- **Zero allocation per frame in steady state** is proven by `widgetbox_alloc_tests` (Task 1), never assumed.
- **Builds:** `build` (GCC, SDL3 off), `build-clang` (Clang, SDL3, examples), `build-text-asan`, `build-asan-sdl3`, `build-code-tsan`, `build-nocode`. Every verification step first runs `cmake --build <dir>` and confirms it exited 0: a failed reconfigure or build leaves stale binaries that still pass. Each task runs its own files with `build/tests/widgetbox_core_tests -sf="*test_a.cpp"` (the `=` form; the space form silently filters nothing) and then the whole suite; ASan runs use `build-text-asan/tests/widgetbox_core_tests -sf="*test_a.cpp"`; allocation tests run `build/tests/widgetbox_alloc_tests`; SDL tests are filtered with `-R sdl3`. Core cases are registered by `doctest_discover_tests(widgetbox_core_tests)` with no prefix; the new allocation executable uses `TEST_PREFIX "alloc: "` (the `"code: "` pattern; doctest_discover_tests drops the space, so ctest filters are `-R "alloc:"` and `-R "code:"`, never with a space, which matches nothing). Sanitizer output is grepped for `runtime error` (UBSan prints and continues): `... 2>&1 | grep -c "runtime error"` must print 0.
- **SDL tests and smoke runs** use `SDL_VIDEODRIVER=offscreen`; nothing in this plan opens a window on the user's desktop.
- **Android:** only through `cmake -DJOB=android -P tools/ci/run.cmake` (the isolated widgetbox-test AVD on port 5580). Never a bare `adb`; never emulator-5554, emulator-5556 or device 3B15AB00E3K00000. CI jobs run one at a time. Never push.
- **Text in core:** core never includes FreeType or HarfBuzz; tests in `tests/core` use `MonoTestFont` (a code point advances `0.6 * size`, lines are `1.2 * size`: 8.4 and 16.8 at the default 14).
- **Carried rulings:** pimpl for every public class with state; every public mutator that can reach widgets or run user code holds a `Context::DispatchGuard`; sanitizer trees grepped for `runtime error`; tests never touch the user's own folders (scratch files only under the build tree's `tests/tmp`).

## Review Focus

1. **Targets dying mid-animation** (a widget removed by its own `onFinish`; a host property setter that removes the widget it animates; the parent of an exiting widget removed; the window or the `Context` destroyed with animations, exits and `AnimationHandle`s alive; a `ScopedAnimation` outliving its `Context`). No use after free, no callback for a dead target, handles answer `running() == false`. Tests: Task 4 "a destroyed target drops its tracks and never calls back", "a widget destroyed by its own completion callback is safe", "a handle outlives its Context"; Task 5 "a custom setter that removes its widget is safe"; Task 6 "removing the parent of an exiting widget tears both down at once", "destroying the Context mid-exit is safe".
2. **Input on transformed widgets** (a click on a slid-in, scaled-up or rotated button where it is drawn; a slider dragged inside a parent scaled 2x; a text field's caret and IME rect inside a scaled panel; a capture whose widget is scaled to 0 mid-drag; a dropdown on a translated panel; drag-and-drop onto a translated target). The hit, the handler positions, the popup position and the IME rect all match the drawing. Tests: Task 3, all of them.
3. **Degenerate values** (NaN, infinite or negative durations, delays, dt and time scale; scale 0; opacity outside [0, 1]; keys out of order or with NaN `at`; a track with no keys; `repeat` of 1 000 000; a non-finite evaluated value). Nothing crashes, nothing is drawn or hit through a singular transform, the clock never goes backwards. Tests: Task 1 "a singular transform draws nothing"; Task 2 "non-finite transform components are ignored"; Task 4 "degenerate timings are cleaned", "keys out of order clamp to the previous key", "non-finite values leave the property unchanged"; Task 7 diagnostics.
4. **Theme changes while animations run** (hot reload retiming a looping hover animation; a reload that deletes the animation; a failed reload; switching from a theme file to `themes::light()`; a tag change). Running theme-started animations restart by name at the same elapsed time or stop and revert; no dangling `Animation`. Tests: Task 6 "a theme change restarts a running theme animation by name", "a theme without the animation stops it with revert"; Task 7 "a hot reload retimes a running looping animation", "a failed reload keeps the running animations".
5. **Exit animations** (`remove()` twice; `setVisible(true)` during an exit; an endless exit; focus inside an exiting panel; the toolkit's own row recycling and menu rebuilding under a theme that puts `on-disappear` on every widget). Exits are bounded by `Animator::kMaxExitSeconds`, focus leaves at once, and the toolkit's own removals are immediate. Tests: Task 6 "remove() during an exit removes at once", "setVisible(true) during an exit cancels it and replays appear", "an endless exit is cut at kMaxExitSeconds", "the toolkit's own removals skip exits".

---

## Decisions

- **Staging and scope.** 10 tasks. HUD bars and counters are in 3a: the spec's staging line puts them here ("HUD bars and counters build on it") and 3f's list (world anchors, pooled transients, minimap and compass, world UI) does not include them; they are also the natural proof of "a moving value does not relayout". New public headers: `transform.hpp` (`Affine2`, `RenderTransform`), `easing.hpp` (`Ease`, `Easing`, `Tween`), `animation.hpp` (data, `Animator`, handles, builder), `hud.hpp` (`ValueBar`, `Counter`; 3f adds to it), all in `widgetbox::core` and in the `widgetbox.hpp` umbrella. Internal: `src/core/animation_detail.hpp` (`detail::WidgetVisual`, `detail::AnimatorCore`, `detail::PainterScratch`). New sources (listed in the root `CMakeLists.txt` core source list): `src/core/transform.cpp`, `easing.cpp`, `widget_visual.cpp`, `animator.cpp`, `animation_builder.cpp`, `hud.cpp`. Paint is still rebuilt on every redraw, as today; goal 1's "only what changed is rebuilt" binds layout and text shaping here (3c's layers add draw reuse).
- **Transforms** (`transform.hpp`).
  - `struct Affine2 { float a = 1, b = 0, c = 0, d = 1, tx = 0, ty = 0; static Affine2 translation(Vec2 t); static Affine2 scaling(Vec2 s); static Affine2 rotation(float degrees); Vec2 map(Vec2 p) const; Rect mapBounds(Rect r) const; std::optional<Affine2> inverted() const; bool isIdentity() const; bool isTranslation() const; float maxScale() const; friend Affine2 operator*(const Affine2& l, const Affine2& r); friend bool operator==(const Affine2&, const Affine2&) = default; };` (`x' = a x + c y + tx`, `y' = b x + d y + ty`; `l * r` applies `r` first; `rotation` is clockwise on screen (y down): `a = cos, b = sin, c = -sin, d = cos`; `mapBounds` is the axis-aligned box of the four mapped corners; `inverted` is nullopt when `|det| < 1e-12` or any entry is non-finite; `maxScale` is `max(hypot(a, b), hypot(c, d))`; the predicates compare exactly).
  - `struct RenderTransform { Vec2 translate{}; Vec2 scale{1, 1}; float rotate = 0; Vec2 origin{0.5f, 0.5f}; bool isIdentity() const; Affine2 matrix(Rect bounds) const; friend bool operator==(const RenderTransform&, const RenderTransform&) = default; };` `translate` is layout units, `rotate` degrees clockwise, `origin` a fraction of `bounds` that scale and rotation pivot on. `matrix(b) = T(o + translate) * R(rotate) * S(scale) * T(-o)` with `o = {b.x + origin.x * b.w, b.y + origin.y * b.h}`. `isIdentity` ignores `origin`.
  - A widget's effective transform is the product of its ancestors' and its own `renderTransform().matrix(bounds())`, root first (`Widget::windowTransform()`). The overlay's popups are not children of their anchors, so they are not transformed; they are placed at the anchor's drawn box (Task 3).
- **Where it is applied: the Painter, per vertex, at paint time.** `Widget::paintTree` pushes a non-identity transform and an opacity below 1 around the widget's paint, its children and `paintOverChildren`. The Painter composes `M` (layout to layout) and draws with **raster scale** `k = base * rasterStep(M.maxScale())` (`base = dpiScale * userScale`): every primitive is generated at `k` exactly as today (fringes 0.5 px, pixel snapping, glyph origins rounded), then each vertex position goes through the **residual** `R(q) = (M_linear / step) q + base * M_translation`. The residual's scale is at most 1, so nothing is magnified.
  - `static float Painter::rasterStep(float s)`: `2^(ceil(4 * log2 s) / 4)` clamped to `[1/16, 16]`; a value within `1e-4` relative of a ladder step snaps to it (so 1 is exactly 1); `s <= 0` or non-finite gives 0. A quarter-octave ladder bounds minification at 16 % and the distinct text sizes a scale animation shapes (cached by `TextCache` and the atlas, so a looping animation shapes nothing after its first loop).
  - **Crispness rules.** A residual that is a pure translation is rounded to whole physical pixels (a slide stays pixel-aligned; hit-testing uses the exact value, at most half a pixel apart). A residual equal to the identity takes today's code path untouched. Text: widgets shape at `p.scale()` (as `widget_text.cpp` already does), which is now `k`, so glyphs are rasterised at or above their drawn size. Under rotation glyph bitmaps are resampled (SDF glyphs stay deferred: follow-up). Under a rotating residual `fillRect` and radius-0 `fillRoundedRect` take the anti-aliased polygon path, so rotated edges are smooth.
  - **Clipping.** Clip rects stay axis-aligned scissors: `pushClip` under a residual intersects with the mapped box of the rect (exact for translate and scale; under rotation a clipping descendant clips to its rotated clip's bounding box: documented; 3c's layers clip exactly). Culling maps the clip into the transformed widget's frame (`inverse.mapBounds(clip)`) before the `inkBounds` test; a singular transform culls the subtree.
  - **Shadows under rotation** (a draw-data contract change, the one renderer change in 3a). `Effect::Shadow` vertices already carry their offset from the shadow rect's centre in `uv` (untransformed px); the contract now says backends evaluate the shadow at `uv` against a rect of `shadowRect`'s size centred at 0, so the residual moves positions and the shadow rotates with its widget. `ui.frag` mode 4 becomes `vec2 h = (shadowRect.zw - shadowRect.xy) * 0.5; c.a *= shadow(-h, h, vUv, max(params.y, 0.5), params.x);`, recompiled with `cmake -P tools/compile_shaders.cmake` (pinned tools, network on first run) and checked by the `shaders` CI job. 3b's Vulkan renderer implements the same contract.
  - **No allocation while painting.** `Painter` keeps its clip, transform and opacity stacks and its outline, normal and polygon scratch in a `detail::PainterScratch`. `Context::paintWindow` passes the window's own scratch (a private Painter constructor, `friend class Context`), reused frame to frame; the public constructor owns a fresh one (documented: hosts that paint every frame with their own Painter allocate its stacks once per Painter).
- **Opacity** (3a semantics). `Widget::setOpacity(float)` is a per-widget multiplier, clamped to [0, 1] (NaN ignored); the Painter multiplies it into every vertex colour's alpha (`round(a * opacity)`), nested opacities multiply. Overlapping children of a translucent parent show through each other (no group compositing); 3c's layers will offer group opacity. An effective opacity of 0 culls painting but not hit-testing (CSS semantics; use `setVisible(false)` or `setHitTestVisible(false)`).
- **Input follows what is drawn.**
  - `Window::hitTest(w, p)` maps `p` by `w`'s inverse local matrix (one inversion per visited transformed widget; `detail::transformInversions()` counts them for tests) before its clip, `claimsPointerAt` and bounds tests; a singular transform is never hit.
  - Every `PointerEvent`, `ScrollEvent` and `DragEvent` a widget's `handleEvent` or drop hook receives (routed, bubbled, captured, or a Cancel) has `pos` in that widget's own frame: the router copies the event with `pos = *mapFromWindow(windowPos)` when the widget's chain has a transform (O(depth) per widget reached), and passes it untouched otherwise (bit-identical). A capturer whose chain became singular loses its capture on its pointer's next event (`captureDropped`, nothing delivered).
  - `visibleBounds()` is in the widget's own frame (ancestor clips above a transform are mapped as bounding boxes); window-space call sites use the new `visibleAt(windowPoint)`. Rects handed to the window or platform (popup and tooltip anchors, context-menu points from a handler position, the IME caret rect, `Menu`'s press-drag hit-test) go through `mapToWindow`/`mapRectToWindow`. `scrollIntoView` and layout stay in layout space.
  - The hover is re-hit-tested after an update in which a transform changed (`hoverDirty_`), so a button sliding under a resting pointer becomes hovered.
- **Widget API** (`widget.hpp`): `void setRenderTransform(const RenderTransform& t);` (a non-finite component makes the call a no-op; repaints, marks the hover dirty, never relayouts) `RenderTransform renderTransform() const;` `void setOpacity(float alpha); float opacity() const; float effectiveOpacity() const;` `Affine2 windowTransform() const;` `std::optional<Vec2> mapFromWindow(Vec2 windowPoint) const;` (nullopt through a singular chain) `Vec2 mapToWindow(Vec2 p) const; Rect mapRectToWindow(Rect r) const;` `bool visibleAt(Vec2 windowPoint) const;` `void setAnimatableProperty(std::string name, std::function<void(float)> set, std::function<float()> get);` (an empty `set` removes it) `void clearAnimatedStyle();` `enum class RemoveMode : std::uint8_t { Animated, Immediate }; void remove(RemoveMode mode = RemoveMode::Animated);` `bool exiting() const;` and protected `void startTicking(); virtual bool tick(float dt) { return false; }`. All state lives in `std::unique_ptr<detail::WidgetVisual, detail::WidgetVisualDeleter> visual_`, allocated on first use (the `dragHooks_` precedent), so an untouched widget costs one null pointer.
- **The frame clock and redraw on demand.** `Context::update(dt)` is the clock: `dt` is cleaned as for timers (finite and positive, else 0) and multiplied by `Animator::timeScale()` (default 1; NaN, negative or infinite ignored; 0 freezes). The update order becomes: route events, posted jobs, timers, **animations** (widget ticks, then animation instances, then due completion callbacks), styles (state triggers start here), layout rounds, **appear starts**, the deferred-flush rethrow, the caret rectangle. While any tick or unpaused, started instance runs, the step requests a redraw; delayed (not yet started) and paused instances do not, and `timeUntilNextTimer()` also reports the earliest delayed start, so `App` sleeps until it.
- **Animation data** (`animation.hpp`; plain values so a timeline editor can edit them):
  - `enum class AnimProperty : std::uint8_t { TranslateX, TranslateY, ScaleX, ScaleY, Rotate, OriginX, OriginY, Opacity, Background, Foreground, BorderColor, Radius, Custom };` (`Background`, `Foreground`, `BorderColor` are colours; the rest floats) `enum class AnimFill : std::uint8_t { Hold, Revert };` `enum class AnimationEnd : std::uint8_t { Completed, Stopped };` `enum class Edge : std::uint8_t { Left, Top, Right, Bottom };`
  - `struct AnimationKey { float at = 0; float value = 0; Color color{}; bool fromCurrent = false; bool ofSize = false; Easing easing{}; friend bool operator==(const AnimationKey&, const AnimationKey&) = default; };` (`at` is a fraction of the track's duration; `fromCurrent` takes the property's value when the instance starts; `ofSize` makes `value` a fraction of the target's own width (`TranslateX`) or height (`TranslateY`), read at every evaluation; `easing` shapes the segment from this key to the next).
  - `struct AnimationTrack { AnimProperty property = AnimProperty::Opacity; std::string custom{}; std::uint16_t target = 0; float start = 0, duration = 0; std::vector<AnimationKey> keys{}; friend bool operator==(...) = default; };` (`target` indexes the instance's targets, 0 being the started widget; `start` and `duration` are seconds within one iteration).
  - `struct Animation { std::string name{}; std::vector<AnimationTrack> tracks{}; float delay = 0; int repeat = 0; bool yoyo = false; AnimFill fill = AnimFill::Hold; float stagger = 0; float iterationSeconds() const; std::optional<float> totalSeconds() const; void normalize(); friend bool operator==(...) = default; };` (`repeat` counts extra iterations, -1 forever (any other negative is 0); `yoyo` reverses every odd iteration; `stagger > 0`: started on a widget, it plays on each of that widget's visible children instead, child i offset by `i * stagger`; `iterationSeconds` is the largest `start + duration`; `totalSeconds` is `delay + iteration * (repeat + 1)`, nullopt for -1; `normalize` sorts keys stably by `at`, clamps `at` to [0, 1], drops keys with a non-finite `at`, and cleans timings: non-finite or negative `start`, `duration`, `delay`, `stagger` become 0).
  - **Evaluation** at track time τ: `u = duration > 0 ? clamp(τ / duration, 0, 1) : 1`; a key whose `at` is below the previous key's counts as the previous key's (so unnormalised data is deterministic); before the first key, the first value; between keys i and i+1, `lerp(v_i, v_{i+1}, keys[i].easing(local))` (colours with `wb::lerp(Color)`); after the last, the last value. Every track applies its first key's value from the instance's start (backwards fill), so a later step in a sequence never flashes its old value. A track with no keys is dropped at start. A non-finite result leaves the property unchanged.
- **Easing and Tween** (`easing.hpp`). `enum class Ease : std::uint8_t { Linear, Smoothstep, InQuad, OutQuad, InOutQuad, InCubic, OutCubic, InOutCubic, InBack, OutBack, InOutBack, OutElastic, OutBounce, CubicBezier };` `struct Easing { Ease ease = Ease::Linear; float x1 = 0, y1 = 0, x2 = 1, y2 = 1; Easing() = default; Easing(Ease e); static Easing cubicBezier(float x1, float y1, float x2, float y2); float operator()(float t) const; friend bool operator==(const Easing&, const Easing&) = default; };` (`t` clamped to [0, 1], NaN 0; Penner forms, back overshoot 1.70158, elastic period 0.3; `cubicBezier` clamps `x1`, `x2` to [0, 1] as CSS does and solves `x(s) = t` with 8 Newton steps, falling back to 20 bisection steps when the derivative is below `1e-6`). `struct Tween { float from = 0, to = 0, duration = 0, delay = 0, elapsed = 0; Easing easing{Ease::OutCubic}; float value() const; bool advance(float dt); bool done() const; void retarget(float newTo, float newDuration, float newDelay = 0); void snap(float v); };` (`advance` cleans `dt`, returns true while running (the delay included); `retarget` sets `from = value()`, `elapsed = 0`; a non-positive or NaN duration finishes at once).
- **The runtime** (`Animator`, owned by the `Context`, `Context::animator()`).
  - `class Animator { public: struct StartOptions { std::vector<Widget*> extraTargets{}; std::function<void(AnimationEnd)> onFinish{}; }; AnimationHandle start(Widget& target, std::shared_ptr<const Animation> animation, StartOptions options = {}); void stopAll(Widget& target); std::size_t running() const; void setTimeScale(float s); float timeScale() const; static constexpr double kMaxExitSeconds = 5.0; struct Stats { std::uint64_t updates = 0, trackEvaluations = 0, instancesStarted = 0, callbacksRun = 0; }; const Stats& stats() const; };` (pimpl over `std::shared_ptr<detail::AnimatorCore>`; `start` on a widget outside a window of this Context, or with a null animation, returns an inert handle).
  - `class AnimationHandle { public: AnimationHandle() = default; bool running() const; bool paused() const; void pause(); void resume(); void stop(); void finish(); float elapsed() const; void seek(float seconds); };` holds a `std::weak_ptr` to the core and an instance id with a generation, so it is safe after the animation ended or the Context died (everything answers false or 0 and does nothing). `stop()` freezes the values (a `Revert` fill restores them) and ends `Stopped`; `finish()` jumps to the end (the fill applies) and ends `Completed`; neither calls back synchronously: the `onFinish` runs in the next update's callback phase. `class ScopedAnimation` (move-only; owns a handle; stops it on destruction; `release()`).
  - **Ownership of properties: the newest wins.** The visual block records, per property (and per custom property), the instance that drives it; a new instance takes it, the older one drops that track, and an instance left with no tracks ends `Stopped`.
  - **Lifetime.** `~Widget` (and teardown) tells the core: the widget's tracks are dropped and every instance it was a target of is marked orphaned, which never calls `onFinish`; an orphan with no tracks left is recycled. Callbacks run after every instance advanced, inside a `DispatchGuard`, in end order; a throwing callback propagates and the remaining due callbacks stay queued for the next update (the timer rule). Callbacks and setters may start, stop and destroy anything: new instances join the next update; stopped ones are skipped.
  - **Zero allocation in steady state.** Instances live in a vector with a free list; a finished instance keeps its vectors' capacity and the next `start` reuses it, so restarting a shared animation (a theme hover pulse) on a warm pool allocates nothing, and a running instance allocates nothing per update. Widget ticks are a vector of `Widget*` (registration once). `ValueBar` and `Counter` use ticks and `Tween`s, never new instances per value change.
  - **Exits** are instances flagged `exit`: they always restore the values they changed when they end (the widget is hidden or gone afterwards, so the next show starts clean), and the core ends any exit after `kMaxExitSeconds` (`Completed`).
- **Style values extend Layer 1's transitions** rather than replace them. The theme's per-state transition runs as before (from `transitionSeconds`), with one addition: `Style::transitionEase` (default `Ease::Smoothstep`, today's curve) and `StylePatch::transitionEase`, read from the target style like `transitionSeconds`. Animated style fields (`Background`, `Foreground`, `BorderColor`, `Radius`; never padding, border width or font fields, which relayout) are overrides written into the widget's current style after every style update, so `style()` and paint see them and a state transition runs underneath; the visual block keeps the overridden fields' theme values, restored by `clearAnimatedStyle()` or a `Revert` fill. Overrides apply to the widget's own style, not its parts.
- **Triggers** (theme and code alike, through `Style`).
  - `struct AnimationTriggers { std::shared_ptr<const Animation> appear, disappear, enter, leave; friend bool operator==(const AnimationTriggers&, const AnimationTriggers&) = default; };` `Style::triggers`; `StylePatch::onAppear`, `onDisappear`, `onEnter`, `onLeave` (`std::optional<std::shared_ptr<const Animation>>`; an engaged null clears). `lerp(Style)` snaps them at t >= 0.5 like the other optionals; triggers are always read from the resolved target style (`StyleTrack::to`), never the interpolated one.
  - **Appear:** when a widget becomes effectively visible in a window it was not effectively visible in before (added under visible ancestors, `setVisible(true)`, a move from under a hidden parent or from another window), the newly visible subtree is walked top-down (visible children only) and each widget whose trigger is set is queued; the queue starts after the update's layout rounds, before anything paints, so the first frame already shows the animation's first values. A same-window `moveTo` between visible parents does not replay it.
  - **Enter and leave follow the state cascade:** on a state change, with `old` the previous target style and `new` the new one, `new.triggers.enter` starts when it differs from `old.triggers.enter`, and `old.triggers.leave` starts when it differs from `new.triggers.leave`. `Button:hover { on-enter: wiggle; on-leave: settle }` therefore plays `wiggle` when hovered and `settle` when the hover ends.
  - **Disappear** plays only on the widget whose own `setVisible(false)` or `remove()` is called (its subtree goes with it), when it is in a window, effectively visible and has the trigger. `setVisible(false)`: `visible()` is false at once, the subtree becomes unavailable as today (focus leaves with `blurred`, hover and captures drop) and leaves the layout (siblings close the gap), and the widget is painted as a ghost at its last bounds while `exiting()`. `remove()` (`RemoveMode::Animated`, the default): the same, plus the widget counts as awaiting removal (`removalPendingFor` is true, `moveTo` refuses) and is removed when the exit ends, at most `kMaxExitSeconds` later; `remove()` again, `remove(RemoveMode::Immediate)`, its parent's removal, its window's or the Context's destruction remove it at once. `setVisible(true)` during an exit stops the exit (values restored) and replays appear. Every `remove()` call in `src/core` and `src/code` on a widget the toolkit created (rows, items, popup content, drag ghosts, cards, dock parts, toasts, property editors) passes `RemoveMode::Immediate`, so a theme's exits never change the toolkit's own child counts (follow-up: let Toast and Dialog closings opt into exits).
  - **Theme changes** (hot reload, `setTheme`, `setTag`, a different theme object): when a resolved widget re-snaps, each running instance a trigger started on it is replaced by the theme's animation of the same name, if the new theme has one, started at the same elapsed time (so an artist retunes a looping animation live); otherwise it is stopped with `Revert`. Code-started instances are untouched.
- **Themes hold named animations.** `Theme& setAnimation(std::shared_ptr<const Animation> a);` (keyed by `a->name`; null or an empty name is ignored; renews the generation) `std::shared_ptr<const Animation> animation(std::string_view name) const;` `std::vector<std::string> animationNames() const;` copied by the copy constructor and `assign`.
- **Theme-file syntax** (in `theme_parse.cpp`; grammar documented in `theming.md` by Task 10):
  ```
  @animation pop-in {
      duration: 0.3;          // seconds, required, > 0
      delay: 0.05;            // default 0
      repeat: 2 | infinite;   // default 0
      yoyo: true;             // default false
      fill: hold | revert;    // default hold
      ease: out-back;         // the keys' default easing; default smoothstep
      stagger: 0.04;          // > 0: plays on each visible child, offset
      from, 0% { opacity: 0; scale: 0.8; translate-y: 20% }
      60%      { scale: 1.05; ease: in-out-quad }
      to       { opacity: 1; scale: 1; translate-y: 0 }
  }
  Panel.menu   { on-appear: pop-in; on-disappear: fade-out }
  Button:hover { on-enter: wiggle; transition-ease: out-cubic }
  ```
  Keyframe selectors are percents (0% to 100%), `from` (0%) and `to` (100%), comma-separated. Properties: `translate: x y`, `translate-x`, `translate-y` (numbers are layout units, percents a fraction of the own size), `scale: s | sx sy`, `scale-x`, `scale-y`, `rotate` (degrees), `origin: fx fy` (numbers or percents, fractions), `opacity` (number or percent), `background`, `color`, `border-color` (absolute colours, `mix(a, b, p%)`, `alpha(c, p%)`, tokens; a relative `mix(c, p%)` is an Error), `radius`, `x-<name>` (a host property `<name>`), and `ease` (that key's easing). One track per property, start 0, duration the animation's; a property with no 0% key gets a `fromCurrent` key at 0, and one with no 100% key a `fromCurrent` key at 1 (it returns to its starting value), as CSS does. Easing names: `linear`, `smoothstep`, `ease`, `ease-in`, `ease-out`, `ease-in-out` (CSS's beziers (0.25, 0.1, 0.25, 1), (0.42, 0, 1, 1), (0, 0, 0.58, 1), (0.42, 0, 0.58, 1)), `in-quad`, `out-quad`, `in-out-quad`, `in-cubic`, `out-cubic`, `in-out-cubic`, `in-back`, `out-back`, `in-out-back`, `out-elastic`, `out-bounce`, `cubic-bezier(x1, y1, x2, y2)`. An animation must be defined before a rule names it (the token rule), across imports. Errors (exact text): `unknown animation '<name>'`, `animation '<name>' is already defined`, `an @animation needs a positive duration`, `a keyframe must be a percent from 0% to 100%, 'from' or 'to'`, `unknown easing '<name>'`, `expected a number`, `a relative mix() cannot be animated`. Warning: `unknown animation property '<name>'` (skipped, as unknown rule properties are).
- **The builder** (`animation.hpp`, `animation_builder.cpp`). `AnimationBuilder animate(Widget& target);` `AnimationBuilder animate(std::span<Widget* const> targets, float stagger = 0);` `class AnimationBuilder { public: AnimationBuilder(AnimationBuilder&&) noexcept; ~AnimationBuilder(); AnimationBuilder& duration(float seconds); AnimationBuilder& ease(Easing e); AnimationBuilder& delay(float seconds); AnimationBuilder& translate(Vec2 from, Vec2 to); AnimationBuilder& translateTo(Vec2 to); AnimationBuilder& slideFrom(Edge edge); AnimationBuilder& slideFrom(Edge edge, float distance); AnimationBuilder& slideTo(Edge edge); AnimationBuilder& fade(float from, float to); AnimationBuilder& fadeTo(float to); AnimationBuilder& scale(float from, float to); AnimationBuilder& scaleTo(float to); AnimationBuilder& rotate(float fromDegrees, float toDegrees); AnimationBuilder& rotateTo(float degrees); AnimationBuilder& origin(Vec2 fraction); AnimationBuilder& color(AnimProperty p, Color from, Color to); AnimationBuilder& colorTo(AnimProperty p, Color to); AnimationBuilder& radius(float from, float to); AnimationBuilder& property(std::string name, float from, float to); AnimationBuilder& keys(AnimProperty p, std::vector<AnimationKey> keys); AnimationBuilder& then(); AnimationBuilder& with(Widget& other); AnimationBuilder& repeat(int count); AnimationBuilder& yoyo(bool on = true); AnimationBuilder& fill(AnimFill f); AnimationBuilder& startDelay(float seconds); AnimationBuilder& onFinish(std::function<void(AnimationEnd)> fn); Animation build() &&; AnimationHandle start(); };` Defaults: duration 0.25, ease `OutCubic`. Tracks added go into the current step at `stepStart + delay`; `then()` opens a step starting where everything so far ends; `with(w)` sends later tracks to `w` (a new target index); `slideFrom(Edge::Left)` is `TranslateX` from -100 % of the own width (`ofSize`) to 0 (`Right` +100 %, `Top`/`Bottom` the height), `slideFrom(edge, distance)` in layout units; the `...To` forms start `fromCurrent`; `scale` writes `ScaleX` and `ScaleY`; `origin` is a zero-duration pair of tracks. With `animate(targets, stagger)` each track is added once per target, target i offset by `i * stagger`. The destructor starts the animation unless `start()` or `build()` ran or an exception is unwinding (`std::uncaught_exceptions()` grew since construction), so `animate(panel).slideFrom(Edge::Left).fade(0, 1);` runs as written.
- **HUD bars and counters** (`hud.hpp`, `hud.cpp`).
  - `class ValueBar : public Widget { public: static constexpr float kDefaultFillSeconds = 0.15f, kDefaultLagDelay = 0.4f, kDefaultLagSeconds = 0.5f; ValueBar& setRange(float minimum, float maximum); ValueBar& setValue(float v); ValueBar& setValueImmediate(float v); float value() const; float minimum() const; float maximum() const; float displayedValue() const; float trailingValue() const; ValueBar& setTiming(float fillSeconds, float lagDelay, float lagSeconds); ValueBar& setEasing(Easing e); ValueBar& setFillFrom(Edge e); ValueBar& setTooltip(std::string text); Size measure(Size available) override; std::string_view typeName() const override { return "ValueBar"; } Role role() const override { return Role::ProgressBar; } protected: void paintContent(Painter& p) override; std::span<const std::string_view> styleParts() const override; bool tick(float dt) override; };` Parts `{"fill", "lag", "gain"}`. Range defaults 0..1; a range with `maximum <= minimum` or a non-finite end is ignored; values are clamped, NaN ignored. A decrease: the fill tweens to the value over `fillSeconds`; the trailing (lag) value holds at the highest of its current value and the fill's for `lagDelay`, then tweens to the value over `lagSeconds` (a further hit during the delay restarts it). An increase: the trailing (gain) value jumps to the value; the fill holds for `lagDelay`, then tweens to it over `lagSeconds`. Paint: track (the widget's own background, radius), then the lag span (fill to trailing, above the fill) or the gain span, then the fill, each a rounded rect from the `setFillFrom` edge (default `Left`). `measure` is `{160 + padding, 8 + padding}`. Moving bars repaint only; the bar ticks only while a tween runs.
  - `class Counter : public Widget { public: static constexpr float kDefaultSeconds = 0.6f; explicit Counter(std::int64_t value = 0); Counter& setValue(std::int64_t v); Counter& setValueImmediate(std::int64_t v); std::int64_t value() const; std::int64_t displayedValue() const; std::string_view displayedText() const; Counter& setSeconds(float s); Counter& setEasing(Easing e); Counter& setGrouping(bool on); Counter& setPrefix(std::string s); Counter& setSuffix(std::string s); Counter& setReserveDigits(int n); Counter& setTooltip(std::string text); Size measure(Size available) override; std::string_view typeName() const override { return "Counter"; } Role role() const override { return Role::Label; } protected: void paintContent(Painter& p) override; bool tick(float dt) override; };` Counts from the displayed value to the new one over `seconds` (interpolated in `double`, the end exact; `llround`). Text is `prefix + digits (with ',' every three when grouping, '-' for negatives) + suffix`, built in a fixed `std::array<char, 64>` with integer `std::to_chars`; it is drawn one character at a time from cached single-character shapes (`TextCache` hits after warm-up), right-aligned in the content box, so counting allocates nothing. `measure` reserves `max(reserveDigits (default 1), digits of value(), digits of displayedValue())` digits at the widest digit's advance, plus separators, sign, prefix, suffix and padding; `setValue` invalidates layout only when that reserve grows, so a count never relayouts.
- **Allocation tests** (`tests/alloc/`, executable `widgetbox_alloc_tests`, `TEST_PREFIX "alloc: "`, its own `test_main.cpp`, includes `tests/common` and `tests/core`). `alloc_counter.cpp` replaces the global `operator new`/`new[]`/`delete`/`delete[]` (plain, sized and nothrow; not the aligned forms) with `std::malloc`/`std::free` wrappers that bump a relaxed `std::atomic<std::size_t>`; `alloc_counter.hpp` declares `std::size_t wb::test::allocations();`. Each case builds its scene, warms up, reads the counter, runs the measured frames (`ctx.update(1.0 / 60)` then `ctx.paintWindow(win)`), reads it again, and only then asserts (doctest allocates).

## File Structure

```
include/widgetbox/transform.hpp, easing.hpp, animation.hpp, hud.hpp (new)
include/widgetbox/painter.hpp                transform and opacity stacks, rasterStep, scratch constructor
include/widgetbox/draw.hpp, backend.hpp      the Shadow uv contract
include/widgetbox/widget.hpp                 transform, opacity, mapping, RemoveMode, exits, ticks, host properties
include/widgetbox/context.hpp                Context::animator(), update order, timeUntilNextTimer, Window painter scratch
include/widgetbox/theme.hpp                  Style::transitionEase/triggers, StylePatch fields, Theme animations
include/widgetbox/widgetbox.hpp              umbrella includes
src/core/animation_detail.hpp (new)          WidgetVisual, AnimatorCore, PainterScratch
src/core/transform.cpp, easing.cpp, widget_visual.cpp, animator.cpp, animation_builder.cpp, hud.cpp (new)
src/core/painter.cpp, render.cpp, widget.cpp, input.cpp, popup.cpp, menu.cpp, drag_drop.cpp,
  dock_drag.cpp, dock_frame.cpp, dock_space.cpp, context.cpp, theme.cpp, theme_parse.cpp,
  themes_builtin.cpp, and every src/core, src/code remove() call site (RemoveMode::Immediate)
src/sdl3/shaders/ui.frag, src/sdl3/shaders/compiled/ui.frag.{spv,msl,dxil}
CMakeLists.txt                               the new core sources
tests/CMakeLists.txt                         widgetbox_alloc_tests
tests/alloc/alloc_counter.hpp, alloc_counter.cpp, test_main.cpp, test_alloc_paint.cpp,
  test_alloc_animation.cpp, test_alloc_hud.cpp (new)
tests/core/test_painter_transform.cpp, test_widget_transform.cpp, test_transform_input.cpp,
  test_easing.cpp, test_animator.cpp, test_animate_builder.cpp, test_animation_triggers.cpp,
  test_theme_parse_animation.cpp, test_theme_file_animation.cpp, test_hud.cpp (new)
tests/core/test_support.hpp                  TestAccess::hasVisual, test::transformInversions
tests/core/test_theme_file_examples.cpp      kBuiltinTriples (ValueBar)
tests/sdl3/gpu/test_gpu_render.cpp           the rotated shadow
examples/hud_demo/main.cpp, examples/hud_demo/hud.wbtheme (new); examples/CMakeLists.txt
examples/theme_switcher/themes/widgets.wbtheme
README.md, docs/guides/animation.md (new), docs/guides/theming.md,
  docs/superpowers/notes/2026-10-21-layer1a-followups.md
```

---

### Task 1: Painter transforms, opacity, crisp raster scale, the shadow contract and the allocation harness

**Files:**
- Create: `include/widgetbox/transform.hpp`, `src/core/transform.cpp`, `src/core/animation_detail.hpp` (only `detail::PainterScratch` in this task), `tests/core/test_painter_transform.cpp`, `tests/alloc/alloc_counter.hpp`, `tests/alloc/alloc_counter.cpp`, `tests/alloc/test_main.cpp`, `tests/alloc/test_alloc_paint.cpp`
- Modify: `include/widgetbox/painter.hpp`, `src/core/painter.cpp`, `include/widgetbox/draw.hpp` and `include/widgetbox/backend.hpp` (Shadow comment), `include/widgetbox/context.hpp` (`Window` owns `std::unique_ptr<detail::PainterScratch, detail::PainterScratchDeleter>`), `src/core/render.cpp` (`paintWindow` uses it), `src/sdl3/shaders/ui.frag`, `src/sdl3/shaders/compiled/ui.frag.*`, `tests/sdl3/gpu/test_gpu_render.cpp`, `CMakeLists.txt`, `tests/CMakeLists.txt`, `include/widgetbox/widgetbox.hpp`

**Interfaces:**
- Consumes: today's `Painter`, `DrawList`, `Context::paintWindow`.
- Produces: `Affine2`, `RenderTransform` per Decisions "Transforms". On `Painter`: `void pushTransform(const Affine2& m); void popTransform(); void pushOpacity(float alpha); void popOpacity(); float opacity() const; const Affine2& transform() const; float scale() const; float baseScale() const; bool degenerate() const; static float rasterStep(float s);` (`scale()` is the raster scale `k`; `pushTransform` composes after the current transform in layout units; `pushOpacity` multiplies, clamps to [0, 1], NaN counts as 1; pops without a push are ignored; `degenerate()` is true while a singular transform is pushed, and every primitive then emits nothing). The private `Painter(DrawList&, float scale, Rect viewport, detail::PainterScratch&)` for `Context`. `wb::test::allocations()` and the `widgetbox_alloc_tests` target.

- [ ] **Step 1: Write the failing tests** (`test_painter_transform.cpp`; a helper paints a fixed scene: `fillRect`, `fillRoundedRect` r 4, `strokeRoundedRect`, `shadow` blur 6, `nineSlice`, `fillGradient`, `strokePolyline`, and a `glyphRun` shaped by `MonoTestFont`):
  - "rasterStep snaps up to quarter octaves" (`rasterStep(1.f) == 1.f`, `rasterStep(1.00005f) == 1.f`, `rasterStep(0.9f) == 1.f`, `rasterStep(1.1f) == Approx(1.18920712f)`, `rasterStep(0.6f) == Approx(0.70710678f)`, `rasterStep(0.5f) == 0.5f`, `rasterStep(100.f) == 16.f`, `rasterStep(0.001f) == 0.0625f`, `rasterStep(0.f)`, `rasterStep(-1.f)` and `rasterStep(NAN)` are 0).
  - "Affine2 composes, inverts and maps bounds" (`(translation({10, 0}) * scaling({2, 2})).map({1, 1}) == Vec2{12, 2}`; `rotation(90).map({10, 0})` is `{0, 10}` within 1e-5; `inverted()` of `scaling({0, 1})` is nullopt; `rotation(45).mapBounds({0, 0, 10, 10})` has width `Approx(14.142136f)`).
  - "an identity transform and opacity 1 leave the draw list byte-identical" (the scene with and without `pushTransform(Affine2{})` + `pushOpacity(1)`: vertices, indices and commands equal).
  - "a translation residual is rounded to whole physical pixels" (base 1.5, `pushTransform(translation({10.2f, 3.3f}))`, `fillRect({0, 0, 10, 10})`: first vertex `{15, 5}`).
  - "a scale transform tessellates at the raster step with a half-pixel fringe" (base 1, `scaling({2, 2})`: `p.scale() == 2`, the largest vertex x of `fillRoundedRect({0, 0, 20, 20}, 4, c)` is `Approx(40.5f)`; `scaling({1.1f, 1.1f})`: `k = rasterStep(1.1f)`, `p.scale() == k`, largest x `Approx((20 * k + 0.5f) * (1.1f / k))`).
  - "text is never magnified" (for s in {0.3, 0.75, 1, 1.05, 1.5, 2.3, 7}, under `scaling({s, s})` at base 1.25: `p.transform().maxScale() * p.baseScale() / p.scale() <= 1 + 1e-6`).
  - "a rotation maps vertices, anti-aliases fillRect and clips to the bounding box" (`rotation(30)`: `fillRect` emits 8 vertices, 4 with alpha 0; `pushClip({0, 0, 10, 20})` under `rotation(90)` about the origin gives the command clip `{-20, 0, 20, 10}`).
  - "a shadow keeps its local frame in uv under rotation" (the shadow quad's `uv` equal with and without `rotation(45)` about its centre; positions rotated).
  - "opacity multiplies vertex alpha and nests" (`pushOpacity(0.5)` twice, a colour with alpha 200: vertex alpha 50; after one pop, 100; `pushOpacity(2)` acts as 1; `pushOpacity(NAN)` as 1).
  - "a singular transform draws nothing" (`scaling({0, 1})`: no vertices, `degenerate()` true; after `popTransform()`, false and drawing resumes).
  - "pops without a push are ignored".
  - `test_alloc_paint.cpp`: "painting a static window allocates nothing after warm-up" (a 400 x 300 window, a Panel holding a Button "OK", a Label "Score", a Checkbox and a ProgressBar at 0.4; 3 warm-up frames; 100 measured frames; delta 0).
  - `test_gpu_render.cpp`: "a shadow rotated 90 degrees by a Painter transform is the rotated shadow" (a 40 x 10 shadow, blur 4, rotated 90 about its centre: the read-back pixel 12 px below the centre is within 1 per channel of the unrotated shadow's pixel 12 px right of the centre, and the pixel 12 px right is at most the clear colour plus 2).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build`: compile errors (no `transform.hpp`, no `pushTransform`, no `widgetbox_alloc_tests`).
- [ ] **Step 3: Implement** per Decisions "Transforms" and "Where it is applied" (residual applied in `addVertex`; opacity in `addVertex`; the anti-aliased rotated path; scratch reuse; the private constructor), then the shader line, then `cmake -P tools/compile_shaders.cmake` to regenerate `src/sdl3/shaders/compiled/ui.frag.*`.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_painter*"`, the whole core suite, `build/tests/widgetbox_alloc_tests`; `cmake --build build-text-asan` (exit 0) and `build-text-asan/tests/widgetbox_core_tests -sf="*test_painter_transform.cpp" 2>&1 | grep -c "runtime error"` prints 0 and the run passes; `cmake --build build-clang` (exit 0) and `ctest --test-dir build-clang -L gpu --output-on-failure` (passes, or skips with 77 without a GPU backend); `cmake -DJOB=shaders -P tools/ci/run.cmake` passes (committed bytecode matches the source).
- [ ] **Step 5: Commit.** `feat(core): Painter transforms and opacity at a crisp raster scale; shadows evaluate in their own frame`

---

### Task 2: Widget transforms and opacity, painted without relayout

**Files:**
- Create: `src/core/widget_visual.cpp`, `tests/core/test_widget_transform.cpp`
- Modify: `include/widgetbox/widget.hpp`, `src/core/animation_detail.hpp` (`detail::WidgetVisual`: transform, opacity), `src/core/widget.cpp`, `src/core/render.cpp` (`paintTree`), `tests/core/test_support.hpp` (`TestAccess::hasVisual(const Widget&)`), `CMakeLists.txt`

**Interfaces:**
- Consumes: Task 1's Painter stacks and `Affine2`/`RenderTransform`.
- Produces: `setRenderTransform`, `renderTransform`, `setOpacity`, `opacity`, `effectiveOpacity`, `windowTransform`, `mapFromWindow`, `mapToWindow`, `mapRectToWindow` per Decisions "Widget API"; the `visual_` block.

- [ ] **Step 1: Write the failing tests** (`test_widget_transform.cpp`, with `test_relayout.cpp`'s counting `Leaf` pattern):
  - "transform and opacity repaint without relayout" (a Row of 20 Leaves; 60 updates each setting a new translate and opacity on one leaf: every leaf's `measures` and `arranges` stay 0 after the first layout; `needsRedraw()` after each set).
  - "renderTransform defaults to identity and non-finite components are ignored" (`setRenderTransform({.translate = {NAN, 1}})` leaves the identity; `setOpacity(NAN)` keeps 1; `setOpacity(-1)` gives 0, `setOpacity(3)` gives 1).
  - "matrix pivots on the origin" (`RenderTransform{.scale = {2, 2}}.matrix({10, 10, 20, 20})`: `map({20, 20}) == {20, 20}`, `map({10, 10}) == {0, 0}`; `{.rotate = 90}`: `map({30, 20})` is `{20, 30}` within 1e-4).
  - "a transformed widget paints its subtree through the transform" (a Panel `{0, 0, 100, 50}` with a child Panel, both with backgrounds, translated `{30, 0}` at base 1: every vertex of both is 30 px right of the untransformed paint).
  - "opacity propagates to descendants" (parent 0.5, child 0.5, child background alpha 255: the child's vertices have alpha 64).
  - "an effective opacity of 0 culls painting" (no vertices for that subtree).
  - "the focus ring follows the transform" (a focused Button with focus visible, rotated 90: the ring's vertex bounds equal its untransformed ring bounds rotated about the button's centre, within 1 px).
  - "culling uses the transformed ink bounds" (a Panel laid out at x = -200, w 100, translated +250: painted; one inside the window translated -1000: no vertices).
  - "a clipping widget under scale clips to its scaled rect" (a ScrollArea scaled 2 about its top-left: the content's command clip is twice its `childClipRect()` in px).
  - "mapping composes ancestors" (parent translated `{10, 0}`, child scaled 2 about its top-left at `{0, 0}`: `child.mapToWindow({5, 5}) == {20, 10}`, `*child.mapFromWindow({20, 10}) == {5, 5}`, `mapRectToWindow` is the box; a child scaled to `{0, 1}` gives nullopt).
  - "untouched widgets allocate no visual block" (after layout, paint and a hit-test, `TestAccess::hasVisual(w)` is false; after `setOpacity(0.5)`, true).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build`: compile errors (no `setRenderTransform`).
- [ ] **Step 3: Implement** per Decisions (`paintTree` pushes and pops around paint, children and `paintOverChildren`; the clip mapped into the frame for culling; setters invalidate paint and set the window's `hoverDirty_`).
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_widget_transform.cpp"`, the whole core suite, `build/tests/widgetbox_alloc_tests`; the ASan run of the file prints 0 `runtime error`.
- [ ] **Step 5: Commit.** `feat(core): widget render transforms and opacity, painted without relayout`

---

### Task 3: Input follows what is drawn

**Files:**
- Create: `tests/core/test_transform_input.cpp`
- Modify: `src/core/input.cpp`, `src/core/widget.cpp` (`visibleBounds` in the own frame, `visibleAt`), `src/core/widget_visual.cpp`, `src/core/popup.cpp`, `src/core/menu.cpp`, `src/core/drag_drop.cpp`, `src/core/dock_drag.cpp`, `src/core/dock_frame.cpp`, `src/core/dock_space.cpp`, `src/core/context.cpp` (the IME caret rect), `include/widgetbox/widget.hpp` (doc of `visibleBounds`, `visibleAt`), `tests/core/test_support.hpp` (`test::transformInversions()` over `detail::transformInversions()`)

**Interfaces:**
- Consumes: Task 2's mapping functions.
- Produces: `bool Widget::visibleAt(Vec2 windowPoint) const`; the routing rule of Decisions "Input follows what is drawn"; `std::uint64_t detail::transformInversions()`.

- [ ] **Step 1: Write the failing tests** (`test_transform_input.cpp`; a `Probe` widget records each `handleEvent` position):
  - "a click lands where a translated button is drawn" (Button `{0, 0, 80, 30}` translated `{200, 0}`: a click at (240, 15) clicks once; at (40, 15) not).
  - "a scaled button is hit in its scaled area" (scale 2 about its centre: a click 10 px outside its layout bounds, inside the drawn area, clicks).
  - "a rotated button is hit by its rotated shape" (100 x 20 centred at (200, 200), rotated 90: (200, 240) clicks; (240, 200) does not).
  - "handlers receive positions in their own frame" (a Probe translated `{200, 0}` under a parent Probe: a press at (240, 15) records (40, 15) on the child and, bubbled, (240, 15) on the untransformed parent; a Slider inside a parent scaled 2 about its top-left reaches the value its unscaled drag would).
  - "a scale of zero is never hit and drops its capture" (press, then scale `{0, 0}`, move, release: `captureDropped` ran, no click).
  - "a release inside the drawn area counts as inside" (a translated Button pressed and released at the drawn position clicks; `visibleAt` agrees).
  - "the hover follows a moving transform after the next update" (pointer resting at (150, 10); a Button `{0, 0, 100, 20}` gains `Hovered` in the update after `translate = {100, 0}`).
  - "a context click on a transformed widget opens at the pointer" (the menu's top-left is the click's window point).
  - "a dropdown on a translated panel opens below the drawn anchor" (popup y equals the anchor's mapped bottom).
  - "wheel events reach the ScrollArea under the drawn position".
  - "drop targets get positions in their own frame" (a `DropHandler` on a translated widget records `DragEvent::pos` in its frame).
  - "the caret and the IME rect follow a scaled text field" (a TextField in a parent scaled 2 about its top-left: a click at window x = 2 * (padding + 3 * 8.4) places the caret at 3; the `FakePlatform`'s last `textAreas` rect is the mapped box).
  - "identity transforms leave routing bit-identical" (a widget with `setRenderTransform({})` records exactly the window position).
  - "a hit-test inverts each visited transformed widget once" (a 200-widget tree with 50 transformed widgets on the hit path's siblings: one hit-test raises `test::transformInversions()` by at most the number of transformed widgets it visited (counted by a recursive walk in the test), and by 0 for a tree without transforms).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build`: compile errors (no `visibleAt`, no `test::transformInversions`); with those two declared and stubbed, `build/tests/widgetbox_core_tests -sf="*test_transform_input.cpp"` fails (clicks miss, positions are window positions).
- [ ] **Step 3: Implement** per Decisions (hit-test inversion; event copies per widget with a transformed chain; singular capturers dropped; `visibleAt` at the window-space call sites; mapped popup, tooltip, menu, IME rects).
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), the file, the whole core suite (every existing input, popup, menu, drag, dock and text test still passes: identity chains are untouched), `build/tests/widgetbox_alloc_tests`; the ASan run of the file prints 0 `runtime error`.
- [ ] **Step 5: Commit.** `feat(core): hit-testing, captures, popups and the IME follow visual transforms`

---

### Task 4: Easing, Tween, widget ticks and the Animator

**Files:**
- Create: `include/widgetbox/easing.hpp`, `include/widgetbox/animation.hpp` (data types, `AnimationHandle`, `ScopedAnimation`, `Animator`; the builder comes in Task 5), `src/core/easing.cpp`, `src/core/animator.cpp`, `tests/core/test_easing.cpp`, `tests/core/test_animator.cpp`, `tests/alloc/test_alloc_animation.cpp`
- Modify: `include/widgetbox/context.hpp` (`Animator& animator();`, update-order and `timeUntilNextTimer` docs), `src/core/context.cpp` (the animation step), `include/widgetbox/widget.hpp` (`startTicking`, `tick`), `src/core/animation_detail.hpp` (`AnimatorCore`; per-property owners in `WidgetVisual`), `src/core/widget.cpp` (teardown notifies the core), `src/core/widget_visual.cpp`, `CMakeLists.txt`, `include/widgetbox/widgetbox.hpp`

**Interfaces:**
- Consumes: Task 2's transform and opacity setters (the Animator writes through them).
- Produces: `Ease`, `Easing`, `Tween`, `AnimProperty`, `AnimFill`, `AnimationEnd`, `Edge`, `AnimationKey`, `AnimationTrack`, `Animation`, `AnimationHandle`, `ScopedAnimation`, `Animator` per Decisions; transform and opacity properties (`TranslateX` to `Opacity`) only in this task; `Widget::startTicking()` (idempotent) and `virtual bool tick(float dt)`.

- [ ] **Step 1: Write the failing tests.**
  - `test_easing.cpp`: "every easing maps 0 to 0 and 1 to 1, clamps and treats NaN as 0"; "known values" (`OutCubic(0.5) == Approx(0.875)`, `InQuad(0.5) == 0.25`, `Smoothstep(0.25) == Approx(0.15625)`, `InOutCubic(0.25) == Approx(0.0625)`, `OutBack(0.5) == Approx(1.0876975)`, `OutBounce(0.5) == Approx(0.765625)`); "cubic-bezier matches CSS" (`cubicBezier(0.25f, 0.1f, 0.25f, 1)(0.5f) == Approx(0.8024).epsilon(1e-3)`; `cubicBezier(0, 0, 1, 1)(0.3f) == Approx(0.3f).epsilon(1e-5)`; `cubicBezier(-1, 0, 2, 1)` equals `cubicBezier(0, 0, 1, 1)` at 0.3); "a tween waits for its delay, then eases to its target" (`{.from = 0, .to = 10, .duration = 1, .delay = 0.5, .easing = Ease::Linear}`: after `advance(0.25)` value 0 and running; after `advance(0.5)` 2.5; after `advance(1)` 10, `advance` returned false, `done()`); "retarget starts from the current value" (at 5, `retarget(0, 1)`, `advance(0.5)` gives 2.5); "degenerate timings are cleaned" (duration NaN finishes on the first `advance` at `to`; `advance(NAN)` and `advance(-1)` move nothing).
  - `test_animator.cpp` (a 1 s linear opacity 0 to 1 on a Panel unless said; `test::clearRedraw` before checking redraws):
    - "an animation advances with update(dt) and holds its end" (`update(0.25)`: 0.25; `update(1)`: 1, `running() == false`; after `clearRedraw` and `update(0.1)`: `needsRedraw()` false).
    - "the first values apply at start, before any update" (opacity 0 right after `start`).
    - "delay, repeat and yoyo" (delay 0.5, repeat 1, yoyo: t = 0.25 gives 0; 1.0 gives 0.5; 1.75 gives 0.75; at 2.6 it has ended at 0 and `onFinish(Completed)` ran once).
    - "repeat forever never completes and keeps requesting redraws" (60 updates: running, `needsRedraw` after each).
    - "a delayed animation lets the app sleep until it starts" (only an animation with delay 2: after `update(0.5)` and `clearRedraw`, `needsRedraw()` false and `timeUntilNextTimer() == Approx(1.5)`).
    - "timeScale scales time and 0 freezes without redraws" (`setTimeScale(0.5)`, `update(0.5)`: 0.25; `setTimeScale(0)`: value fixed, no redraw; `setTimeScale(NAN)` keeps 0).
    - "fill revert restores the values from before the start" (opacity 0.7, fade to 0 with `Revert`: after the end, 0.7).
    - "the newest animation takes a property" (A: opacity and translate-x; B: opacity; A keeps translate-x and completes `Completed`; when B takes both, A ends `Stopped`).
    - "stop freezes, finish jumps to the end, and callbacks wait for the next update" (`stop()` at 0.25: value 0.25, no callback until the next update, then `Stopped`; `finish()`: 1 at once, `Completed` next update).
    - "pause, resume and seek" (paused: 10 updates move nothing, `running()` true, no redraw; `seek(0.75)`: 0.75).
    - "a destroyed target drops its tracks and never calls back" (remove the panel at 0.5: the callback never runs, `running()` false).
    - "a widget destroyed by its own completion callback is safe" (onFinish removes the panel and starts an animation on a sibling, which runs).
    - "a callback that throws propagates and the others run on the next update" (two ending together, the first throws: `update` throws; the next `update` runs the second).
    - "a handle outlives its Context" (after `~Context`: `running()` false, `stop()`, `pause()`, `seek()` no-ops; a `ScopedAnimation` destroyed afterwards is safe).
    - "ScopedAnimation stops on destruction".
    - "ticking widgets tick until tick returns false" (a Probe counting ticks stops at 3; `startTicking()` twice ticks once per update; a removed ticking widget is not ticked).
    - "degenerate timings are cleaned" (duration 0 and NaN jump to the end on the first update; repeat 1 000 000 at duration 0.001 over `update(1)` evaluates each track once, not per iteration; `update(NAN)`, `update(-1)` move nothing).
    - "keys out of order clamp to the previous key" (keys at 0 (0), 0.8 (1), 0.4 (0.5): at u = 0.6 the value is the 0 to 1 segment's 0.75).
    - "non-finite values leave the property unchanged" (a key value NaN: opacity keeps its value).
    - "start on a widget outside a window is inert".
    - "stagger plays on each visible child, offset" (stagger 0.1, three children, the middle one hidden: the two visible children start at 0 and 0.1).
    - "work per update is proportional to running tracks" (1000 Panels, 100 animating with two tracks: `stats().trackEvaluations` grows by 200 per update).
  - `test_alloc_animation.cpp`: "a running looping animation allocates nothing per frame" (50 Panels with infinite yoyo translate-x, scale and opacity; warm-up 30 frames; 120 measured frames; delta 0); "restarting a shared animation on a warm pool allocates nothing" (20 start/`finish`/update warm-ups; 100 measured: delta 0).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build`: compile errors (no `easing.hpp`, no `animator()`).
- [ ] **Step 3: Implement** per Decisions "The frame clock", "Animation data", "Easing and Tween", "The runtime" (the step in `Context::update` between timers and styles; callbacks after all instances advanced; teardown hook; the free list).
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_easing.cpp,*test_animator.cpp,*test_timers.cpp"`, the whole core suite, `build/tests/widgetbox_alloc_tests`; ASan: the two files print 0 `runtime error` and pass; `cmake --build build-code-tsan` (exit 0) and `TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1 build-code-tsan/tests/widgetbox_core_tests -sf="*test_animator.cpp"` shows no `WARNING: ThreadSanitizer`.
- [ ] **Step 5: Commit.** `feat(core): easing, tweens, widget ticks and the Animator on the frame clock`

---

### Task 5: The fluent builder, sequences across widgets, style values and host properties

**Files:**
- Create: `src/core/animation_builder.cpp`, `tests/core/test_animate_builder.cpp`
- Modify: `include/widgetbox/animation.hpp` (`AnimationBuilder`, `animate`), `include/widgetbox/widget.hpp` (`setAnimatableProperty`, `clearAnimatedStyle`), `src/core/animator.cpp` (colour, radius and custom tracks), `src/core/widget.cpp` (overrides re-applied after `snapStyle` and `updateStyle`), `src/core/widget_visual.cpp`, `src/core/animation_detail.hpp`, `CMakeLists.txt`

**Interfaces:**
- Consumes: Task 4's `Animator`, data and handles.
- Produces: `AnimationBuilder`, `animate(Widget&)`, `animate(std::span<Widget* const>, float)` per Decisions "The builder"; `Background`, `Foreground`, `BorderColor`, `Radius` and `Custom` tracks per Decisions "Style values"; `Widget::setAnimatableProperty`, `Widget::clearAnimatedStyle`.

- [ ] **Step 1: Write the failing tests** (`test_animate_builder.cpp`):
  - "then builds sequential steps" (`animate(p).duration(0.2f).fade(0, 1).then().duration(0.3f).scale(1, 2).build()`: an Opacity track at start 0 for 0.2, ScaleX and ScaleY at 0.2 for 0.3, `iterationSeconds() == Approx(0.5)`).
  - "slideFrom(Edge::Left) starts one own width to the left" (a laid-out Panel 120 wide: right after start `renderTransform().translate.x == -120`; at the end 0; `slideFrom(Edge::Top, 40)` starts at y -40).
  - "the To forms start from the current value" (opacity 0.4, `fadeTo(1)`: 0.4 at start).
  - "the builder starts on destruction unless built or started" (`animate(p).fade(0, 1);` leaves `running() == 1`; `auto a = animate(p).fade(0, 1).build();` leaves 0; a builder destroyed while an exception unwinds starts nothing).
  - "with() sequences another widget and fills backwards" (`animate(a).fade(0, 1).then().with(b).fade(0, 1)`: `b.opacity() == 0` from the start, rising only after 0.25 s).
  - "animate over targets staggers them" (three targets, stagger 0.1: tracks for targets 0, 1, 2 start at 0, 0.1, 0.2).
  - "style colours and radius override the theme until cleared" (a Button `colorTo(AnimProperty::Background, red)`: at the end `style().background == red`; a hover transition then changes `style().border` but not the background; `clearAnimatedStyle()` gives `style() == theme().resolve("Button", "", state())`).
  - "animated style values never relayout" (a radius animation on a Leaf-sized Button: its parent's measure and arrange counts stay 0).
  - "host properties drive their setters" (`setAnimatableProperty("fill", set, get)` with `get` returning 0.2: `property("fill", 0, 1)` calls `set` with increasing values ending at 1; an unknown name drops the track and the animation still completes).
  - "a custom setter that removes its widget is safe" (the setter calls `remove()`: no further setter call, no callback, ASan clean).
  - "the newest builder on a property wins" (two `fadeTo` on one widget: the first ends `Stopped`).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build`: compile errors (no `animate`).
- [ ] **Step 3: Implement** per Decisions.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), the file, the whole core suite, `build/tests/widgetbox_alloc_tests`; the ASan run of the file prints 0 `runtime error`.
- [ ] **Step 5: Commit.** `feat(core): the animate() builder, sequences across widgets, style values and host properties`

---

### Task 6: Triggers: appear, enter and leave, disappear and exits, theme changes

**Files:**
- Create: `tests/core/test_animation_triggers.cpp`
- Modify: `include/widgetbox/theme.hpp` (`AnimationTriggers`, `Style::transitionEase`, `Style::triggers`, the `StylePatch` fields, `Theme::setAnimation`/`animation`/`animationNames`; it includes `easing.hpp` and forward-declares `Animation`), `src/core/theme.cpp` (`applyTo`, `lerp`, copy and `assign`), `include/widgetbox/widget.hpp` (`RemoveMode`, `remove(RemoveMode)`, `exiting`), `src/core/widget.cpp` (`updateStyle` uses `transitionEase` and starts enter/leave; `snapStyle` re-starts theme instances; `setVisible`, attach and `moveTo` queue appears; `remove`), `src/core/render.cpp` (ghosts), `src/core/context.cpp` (appear starts after the layout rounds), `src/core/animator.cpp`, and every `remove()` call site in `src/core/*.cpp` and `src/code/*.cpp` (`RemoveMode::Immediate`)

**Interfaces:**
- Consumes: Tasks 4 and 5.
- Produces: the trigger and exit behaviour of Decisions "Triggers", "Style values" (`transitionEase`) and "Themes hold named animations"; `Widget::remove(RemoveMode)`, `Widget::exiting()`.

- [ ] **Step 1: Write the failing tests** (`test_animation_triggers.cpp`; `fade` is opacity 0 to 1 over 1 s linear, `out` is 1 to 0 over 0.5 s, set through `std::make_shared<Theme>(*themes::dark())` rules):
  - "triggers resolve by cascade and an engaged null clears them" (`{"Panel"}` `onAppear = fade`, `{"Panel", "plain"}` `onAppear = nullptr`: `resolve("Panel", "plain", 0).triggers.appear == nullptr`).
  - "on-appear plays when a widget is added, before its first paint" (add a `Panel.pop` and `update(0)`: `opacity() == 0` and the painted background alpha is 0; after `update(0.5)`: 0.5).
  - "on-appear plays for each newly visible widget of a shown subtree" (a hidden Panel with two `pop` children shown: both start in the same update).
  - "a move between visible parents of one window does not replay appear".
  - "on-enter and on-leave follow the state cascade" (`{"Button", "", Hovered}` with `onEnter = A`, `onLeave = B`: hovering starts A, unhovering starts B; pressing while hovered starts neither again).
  - "transition-ease shapes state transitions" (`transitionSeconds = 1`, `transitionEase = Ease::Linear`: 0.25 s after hover the background is `lerp(normal, hovered, 0.25)`).
  - "setVisible(false) plays the exit on a ghost" (`onDisappear = out`: after hiding, `visible()` false, `exiting()` true, not hit, focus gone (blurred fired), vertices still painted at the last bounds; after 0.5 s `exiting()` false, nothing painted, `opacity() == 1`).
  - "remove() waits for the exit" (`destroyed` fires in the update at 0.5 s, not before; until then the parent still lists it, `removalPendingFor` is true, `moveTo` returns false).
  - "remove() during an exit removes at once", and "remove(RemoveMode::Immediate) skips the exit".
  - "setVisible(true) during an exit cancels it and replays appear".
  - "an endless exit is cut at kMaxExitSeconds" (repeat -1: `destroyed` fires in the first update at or past 5 s).
  - "removing the parent of an exiting widget tears both down at once"; "destroying the Context mid-exit is safe" (ASan).
  - "the toolkit's own removals skip exits" (a theme with `{""}` (every widget) `onDisappear = out`: a ListView whose model is reset has exactly its visible rows as children after one update; a Menu closed and reopened has its item count; no widget is `exiting()` except those the test hid itself).
  - "a theme change restarts a running theme animation by name" (a looping enter animation `pulse` running 0.3 s; `theme->assign(t2)` where `t2`'s `pulse` has different values: the next update evaluates the new values at 0.3 s plus dt).
  - "a theme without the animation stops it with revert" (opacity returns to its pre-animation value).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build`: compile errors (no `StylePatch::onAppear`).
- [ ] **Step 3: Implement** per Decisions; change the `remove()` sites, then check `grep -rn "remove()" src/core src/code` lists only `Widget::remove`'s own definition and comments.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), the file, the whole core suite, `cmake --build build-clang` (exit 0) and `ctest --test-dir build-clang -R "code:" --output-on-failure` (the code module's removals), `build/tests/widgetbox_alloc_tests`; ASan: the file and `test_theme.cpp` print 0 `runtime error` and pass.
- [ ] **Step 5: Commit.** `feat(core): appear, enter, leave and disappear triggers; exits defer removal`

---

### Task 7: Theme-file animations and hot reload

**Files:**
- Create: `tests/core/test_theme_parse_animation.cpp`, `tests/core/test_theme_file_animation.cpp`
- Modify: `src/core/theme_parse.cpp`

**Interfaces:**
- Consumes: Task 6's `Theme::setAnimation` and `StylePatch` fields; `Animation::normalize`.
- Produces: the `@animation` statement, keyframes, easing names and the rule properties `on-appear`, `on-disappear`, `on-enter`, `on-leave`, `transition-ease` per Decisions "Theme-file syntax".

- [ ] **Step 1: Write the failing tests.**
  - `test_theme_parse_animation.cpp`:
    - "@animation parses settings and keyframes into tracks" (Decisions' `pop-in` block: `animation("pop-in")` has delay 0.05, repeat 2, yoyo, `Hold`, stagger 0.04; an Opacity track with keys (0, 0) and (1, 1); ScaleX and ScaleY with keys at 0 (0.8), 0.6 (1.05, easing `InOutQuad`), 1 (1); the other keys' easing `OutBack`; every track start 0, duration 0.3; TranslateY keys (0, 0.2, `ofSize`) and (1, 0)).
    - "from, to and comma lists" (`from, 50% { opacity: 0 }` makes keys at 0 and 0.5).
    - "a property missing at 0% or 100% returns to its starting value" (`50% { rotate: 10 }`: keys at 0 and 1 are `fromCurrent`).
    - "percents: translate of the own size, origin and opacity as fractions" (`translate: 10 -50%`; `origin: 50% 100%`; `opacity: 40%` is 0.4).
    - "x- properties are host properties" (`x-fill: 0.5` is a `Custom` track named `fill`).
    - "rules name animations and none clears them" (`on-appear: pop-in` resolves to the same pointer as `animation("pop-in")`; `on-appear: none` resolves to null).
    - "transition-ease takes every easing name and cubic-bezier" (each name in Decisions maps to its `Easing`; `cubic-bezier(0.1, 0.7, 1, 0.1)`).
    - "an animation defined in an import is visible after it".
    - "animation diagnostics" (each formatted exactly, with line and column, for: a rule naming an undefined animation, a duplicate `@animation`, a missing `duration`, `duration: 0`, `120% { }`, `ease: wobbly`, `opacity: ;`, `background: mix(white, 6%)` in a keyframe (Errors), and `glow: 1` in a keyframe (Warning, skipped, the theme still loads)).
  - `test_theme_file_animation.cpp` (a `ThemeFile` over `ThemeFileOptions::read` serving an in-memory map, `watch = false`):
    - "a hot reload retimes a running looping animation" (a hovered Button running a looping `on-enter` animation; the file's duration changes and `reload()` returns true; after the next update the instance evaluates the new definition at the same elapsed time).
    - "a reload that removes an animation stops its instances with revert".
    - "a failed reload keeps the running animations" (a syntax error: `ok()` false, the instance still runs the old definition).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_theme_parse_animation.cpp,*test_theme_file_animation.cpp"` fails (`unknown at-rule`).
- [ ] **Step 3: Implement** per Decisions (definitions collected in parse order, shared with the rules and stored with `setAnimation`; each `Animation` normalised).
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), the two files, `*test_theme*`, the whole core suite; ASan: both files print 0 `runtime error` and pass.
- [ ] **Step 5: Commit.** `feat(core): @animation, keyframes and trigger properties in theme files`

---

### Task 8: HUD bars and counters

**Files:**
- Create: `include/widgetbox/hud.hpp`, `src/core/hud.cpp`, `tests/core/test_hud.cpp`, `tests/alloc/test_alloc_hud.cpp`
- Modify: `src/core/themes_builtin.cpp`, `examples/theme_switcher/themes/widgets.wbtheme`, `tests/core/test_theme_file_examples.cpp`, `CMakeLists.txt`, `include/widgetbox/widgetbox.hpp`

**Interfaces:**
- Consumes: Task 4's `Tween`, `Easing`, `startTicking`/`tick`.
- Produces: `ValueBar`, `Counter` per Decisions "HUD bars and counters"; built-in rules `t.rule({"ValueBar"}, {.background = p.border, .radius = 3.f}); t.rule({"ValueBar", "", 0, "fill"}, {.background = p.primary, .radius = 3.f}); t.rule({"ValueBar", "", 0, "lag"}, {.background = p.warning, .radius = 3.f}); t.rule({"ValueBar", "", 0, "gain"}, {.background = p.success, .radius = 3.f});` after the ProgressBar rules (and the same four lines in `widgets.wbtheme`, four triples).

- [ ] **Step 1: Write the failing tests** (`test_hud.cpp`; a bar 0..100 at 100 with `setTiming(0.2f, 0.4f, 0.5f)` and `setEasing(Ease::Linear)` unless said):
  - "a hit drains the lag bar after its delay" (`setValue(60)`: after 0.1 s displayed 80 and trailing 100; at 0.2 s 60 and 100; at 0.6 s trailing 100; at 0.85 s trailing 80; at 1.1 s 60).
  - "a hit during the delay keeps the lag at its highest and restarts the delay" (`setValue(60)`, 0.3 s, `setValue(40)`: trailing stays 100 until 0.7 s after the second hit).
  - "a heal shows the gain at once and the fill catches up after the delay" (from 40, `setValue(70)`: trailing 70 at once, displayed 40 until 0.4 s, 70 at 0.9 s).
  - "setValueImmediate snaps every bar"; "the range clamps and NaN is ignored" (`setRange(10, 10)` ignored; `setValue(500)` gives 100; `setValue(NAN)` changes nothing).
  - "a moving bar never relayouts" (a bar and a Leaf in a Row; 120 updates with `setValue` every frame: the bar's and the Leaf's measure and arrange counts stay 0).
  - "the bar paints track, lag and fill from the fill edge" (mid-drain at base 1: the fill's rect, then the lag span above it, in that command order, x extents matching the values; with `setFillFrom(Edge::Right)` mirrored).
  - "a settled bar stops ticking" (after the drain, `clearRedraw` and an update: `needsRedraw()` false).
  - "a counter counts from the displayed value" (`setSeconds(1)`, linear: 0 to 100, at 0.5 s `displayedValue() == 50`, at 1 s 100).
  - "grouping, prefix and suffix" (`setGrouping(true)`, prefix `$`, suffix ` pts`, `setValueImmediate(1234567)`: `displayedText() == "$1,234,567 pts"`; `INT64_MIN`: `"$-9,223,372,036,854,775,808 pts"`).
  - "counting never relayouts and measure reserves digits" (`setReserveDigits(6)`, no grouping: measured width `6 * 8.4 + padding`; counting 0 to 999999 relayouts nothing; `setValue(1234567)` relayouts exactly once).
  - "extremes interpolate without overflow" (`INT64_MIN` to `INT64_MAX`, linear, half-way: `displayedValue()` within 2^11 of 0; at the end exactly `INT64_MAX`; UBSan clean).
  - `test_alloc_hud.cpp`: "a draining bar and a counting counter allocate nothing per frame" (a ValueBar given a new value every frame and a Counter given a new target every 10 frames; warm-up of 30 frames covering every digit; 120 measured frames; delta 0).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build`: compile errors (no `hud.hpp`).
- [ ] **Step 3: Implement** per Decisions and the built-in rules (three places).
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_hud.cpp,*test_theme_file_examples.cpp"`, the whole core suite, `build/tests/widgetbox_alloc_tests`; ASan: `test_hud.cpp` prints 0 `runtime error` and passes.
- [ ] **Step 5: Commit.** `feat(core): ValueBar with a lagging bar and an animated Counter`

---

### Task 9: The HUD demo example

**Files:**
- Create: `examples/hud_demo/main.cpp`, `examples/hud_demo/hud.wbtheme`
- Modify: `examples/CMakeLists.txt`

**Interfaces:**
- Consumes: everything above through public headers only.
- Produces: `widgetbox_hud_demo` (desktop, like the theme switcher) with `WB_HUD_THEME_DIR="${CMAKE_CURRENT_SOURCE_DIR}/hud_demo"`, and the smoke test `example_hud_demo_smoke` (the existing loop's environment, plus `FAIL_REGULAR_EXPRESSION "\\.wbtheme(:[0-9]+:[0-9]+)?: (error|warning):"`).

- [ ] **Step 1: Write the example.** `hud.wbtheme` (`@base dark`): `@animation menu-in` (stagger 0.05, translate-x from -100 %, opacity 0 to 1, `out-cubic`, 0.35 s), `@animation wiggle` (rotate 0, -4, 4, 0 over 0.3 s), `@animation fade-out` (opacity to 0, 0.2 s), `@animation spin` (rotate 0 to 360, 2 s, `linear`, `repeat: infinite`); rules `Column.menu { on-appear: menu-in }`, `Button:hover { on-enter: wiggle }`, `Panel.pause { on-disappear: fade-out }`. `main.cpp`: an `App` loading the theme with hot reload; a menu Column of four Buttons; a HUD Row with a health `ValueBar` (0..100), a score `Counter` (grouping, reserve 7 digits), and an icon Panel spun by `animate(icon).rotate(0, 360).duration(2).ease(Ease::Linear).repeat(-1)`; "Damage" (-17), "Heal" (+25) and "Score" (+1250) Buttons; "Pause" toggles a `Panel.pause` with `setVisible`, whose show uses `animate(pause).scale(0.9f, 1).fade(0, 1)`. In smoke mode (`WIDGETBOX_APP_HEADLESS`) it presses Damage once at startup and, after the smoke frames, returns 1 (logging `hud-check-failed`) unless `health.value() == 83` and `health.trailingValue() >= health.displayedValue()`, else logs `hud-ready`.
- [ ] **Step 2: Run it.** `cmake --build build-clang` (exit 0); `SDL_VIDEODRIVER=offscreen ctest --test-dir build-clang -R "example_" --output-on-failure` passes (every example, the new one included).
- [ ] **Step 3: Commit.** `feat(examples): a HUD demo with theme-file animations, a lagging health bar and a counter`

---

### Task 10: Docs, dispositions and full verification

**Files:**
- Create: `docs/guides/animation.md`
- Modify: `docs/guides/theming.md`, `README.md`, `docs/superpowers/notes/2026-10-21-layer1a-followups.md`

**Interfaces:**
- Consumes: everything above; no new library API (a missing one is a gap in an earlier task: fix it there with its test).

- [ ] **Step 1: Write the docs.** `animation.md`: transforms and opacity (what they do and do not change: layout, `scrollIntoView`; the crispness rules: raster ladder, rounded slides, rotated text resampled, rotated clipping by bounding box, opacity overlap and 3c's group opacity); input in the widget's own frame (`mapFromWindow`, `visibleAt`, custom widgets that call window APIs from handlers map with `mapToWindow`); the frame clock (`update(dt)`, injecting it in tests, `timeScale`, redraw on demand, delayed starts); the data model (`Animation`, tracks, keys, easing table with curves, evaluation and backwards fill, `normalize`, the timeline-editor intent); the builder with examples (`slideFrom`, `then`, `with`, stagger, `onFinish`); handles, `ScopedAnimation`, lifetime and callback rules; "newest wins"; style values and `clearAnimatedStyle`; host properties; ticks and `Tween` for custom widgets; triggers (appear, enter/leave cascade, disappear and exits with `kMaxExitSeconds`, `RemoveMode`); theme changes; `ValueBar` and `Counter`; performance (zero allocation in steady state, what allocates: starting a new non-shared animation, the first shape of each raster size). `theming.md`: section 4's transitions gain `transition-ease`; section 6 gains the `@animation` statement, keyframes, animatable properties, easing names, the trigger properties and the new diagnostics; section 8 the hot-reload rule for running animations. README: the animation layer, `hud_demo`, release notes (the `remove(RemoveMode)` default, positions in the widget's own frame, the Shadow `uv` contract). Notes: a "From Layer 3a" section (Done list; rulings in force: raster ladder, residual rounding, events in the own frame, newest wins, exits revert, toolkit removals immediate; follow-ups: SDF glyphs for rotated text, exact rotated clipping and group opacity (3c), Toast and Dialog exits, a timeline editor).
- [ ] **Step 2: Verify the boundaries.** `grep -rn 'SDL' src/core include/widgetbox/*.hpp | grep -v "sdl3.hpp\|app.hpp"` prints nothing new; `grep -rnE 'std::(regex|format|filesystem|jthread|latch|barrier|expected)|from_chars.*(float|double)|to_chars.*(float|double)' src/core include/widgetbox` prints nothing; `LC_ALL=C grep -rnP '[^\x00-\x7F]' include/widgetbox` prints nothing.
- [ ] **Step 3: Run everything.** Each after its `cmake --build` exits 0: `ctest --test-dir build --output-on-failure`, `ctest --test-dir build-clang`, `ctest --test-dir build-text-asan 2>&1 | grep -c "runtime error"` (0) and the run passes, `ctest --test-dir build-asan-sdl3`, `ctest --test-dir build-nocode`, `TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1 ctest --test-dir build-code-tsan -LE "gpu|consumer" -j 4` (no ThreadSanitizer warning), then one at a time `cmake -DJOB=default -P tools/ci/run.cmake`, `cmake -DJOB=tsan -P tools/ci/run.cmake`, `cmake -DJOB=nocode -P tools/ci/run.cmake`, `cmake -DJOB=shaders -P tools/ci/run.cmake`, `cmake -DJOB=android -P tools/ci/run.cmake` (the only device step). Once, in the default tree: `ctest --test-dir build-clang -R widgetbox_consumer_find_package --output-on-failure` passes (the installed package carries the new headers). The `ios`, `macos` (Metal compile of the new `ui.frag.msl`), `msvc` and `lavapipe` jobs run on their CI runners.
- [ ] **Step 4: Commit.** `docs: animation guide, theme-file animations; dispositions for Layer 3a`

---

## Revision log

Preflight rulings and final-review fixes are recorded here as they are applied, in the 2b-2f plans' form ("P1: what changed (where)").
