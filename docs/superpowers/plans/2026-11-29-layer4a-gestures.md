# WidgetBox Layer 4a: Gestures (recognisers, arbitration with the built-in touch paths, the per-finger double tap, overscroll and a haptics hook) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:**
- App developers attach public recognisers to any widget: tap, double tap, long press, pan, swipe, pinch and two-finger rotate.
- The recognisers sit inside WidgetBox's input routing. They do not fight `ScrollArea` panning, the fling, drag and drop, the touch controls or world-UI injection: one gesture wins each finger and the rest are cancelled, by the rules in Decisions D3.
- A double tap counts per finger (two fingers landing together are not a double tap), and a second finger cancels a one-finger gesture that has not been recognised yet.
- Scrolling past the end bounces (iOS, desktop touch) or stretches (Android). The theme or code can turn it off or pick the other style.
- The core has a haptics hook (`HapticsBackend`) and uses it where native apps do: a recognised long press, a touch drag start and a slider detent. No real haptics ship until 4d.
- Platform behaviour defaults (long-press delay, double-tap interval and slop, touch slop, overscroll style, haptics on/off) come from the platform backend and can be overridden in code. Overscroll can also be overridden in the theme.
- The game example's camera uses pan (look) and pinch (zoom).
- A gestures guide.

(Layer 4 design §6 "4a", goal 1 except long-press menus and text selection (4b), goal 2, goal 3's hook, §6 "Gesture arbitration" and "Platform behaviour defaults", §8's gesture tests, §4's touch anti-goals.)

**Architecture:**
- **Recognisers are owned by widgets.**
  - `Widget::addGesture<R>(...)` creates and stores them. The storage is one `unique_ptr`, null on a widget with none.
  - Each window gets a `detail::GestureArena`, created lazily on the first touch Down whose path holds a recogniser.
- **The arena is an overlay on `Window::routePointer`** (`src/core/input.cpp:645`), not a replacement:
  - Downs are dispatched as today, then offered to the recognisers on the path.
  - Moves, Ups and Cancels of a tracked pointer are offered to the recognisers before dispatch.
  - A pointer that a recogniser has won is routed to the winners only. The widgets that saw its early events get one `Cancel`, through the same code path a platform Cancel takes.
  - Where no recogniser is on the path, nothing is created and routing is unchanged.
- **The built-in touch paths are not rewritten.** `ScrollArea`'s pan, the drag press and touch drags, and the touch controls keep their code. They join the arbitration through small hooks:
  - a capture move or a drag start "claims" a pointer and cancels the recognisers that track it;
  - `ScrollArea::panWouldStart` and `Context::dragPressWouldStart` let the arena give the built-ins their innermost-first turn;
  - a multi-finger rule makes the enclosing ScrollAreas forget the pointers of a pinch.
- **Timing is on the frame clock.**
  - Long press, double tap and taps waiting for a double tap use `Context::addTimer` deadlines, so `timeUntilNextTimer` reports them and nothing polls.
  - Velocities use `Context::time()`.
  - Overscroll lives in `ScrollArea`: a rubber-band offset while panning, and a critically damped spring on the existing fling timer. Bounce moves the children; stretch is a paint-only scale.

**Tech Stack:** As 3g:
- the C++26 common subset, CMake 4.4, Ninja, doctest 2.4.12;
- SDL 3.4.18 (pinned; the lavapipe job builds against Ubuntu's 3.4.2);
- NDK r30, Gradle (`platform/android`), Xcode (iOS 15 simulator).

No new dependency.

**Spec:** `docs/superpowers/specs/2026-11-29-layer4-mobile-polish-design.md` (approved 2026-11-29). The overall design (`docs/superpowers/specs/2026-10-21-widgetbox-design.md`) still binds the rest.

**Depends on** `main` at 9d20934 (Layer 4 design approved; 3g merged, CI green). The branch is `layer4a`.

## Global Constraints

- **Language and libraries:**
  - C++26, the subset all target compilers support.
  - The iOS 15 and NDK bans: no `std::filesystem`, `std::format`, `std::regex`, float `from_chars`/`to_chars`, `atomic::wait`, `barrier`/`latch`, `std::expected` or `std::span::at`, and no C++23 library feature missing from the NDK's or Apple's libc++.
  - MIT; ASCII-only public headers; `-Werror`.
  - Every new target calls `wb_set_warnings`.
  - doctest test names contain no `;`. No enumerator is named `None` (X11): the theme word `none` maps to `Overscroll::Off`.
- **The core takes no OS calls.**
  - Recognisers, arbitration, overscroll and the settings live in `widgetbox::core` as data and logic.
  - Platform defaults come from `PlatformBackend::gestureDefaults()`, implemented in `wb::sdl3` by compile-time platform checks.
  - Real haptics are 4d's: in 4a no backend implements `HapticsBackend`, except test doubles and the smoke app's logger.
- **Timing:**
  - Bounds are counted, never wall-clock, in tests.
  - All gesture timing (long-press delay, double-tap interval, taps waiting for a double tap, velocities, the overscroll spring) runs on the injectable frame clock: `Context::update(dt)` and `Context::time()`, with deadlines as `Context::addTimer`.
  - Nothing polls. An idle window with recognisers attached has `timeUntilNextTimer() == nullopt`.
- **Traps CI has already caught:**
  - No range-for over a member or `.at()` of a temporary: clang-20's `-Wdangling-gsl` fails the `linux-min-clang20` and `linux-nocode` jobs, though local Clang accepts it. Bind the temporary to a local first.
  - No `int += bool` (MSVC). Cast with `static_cast<int>`.
  - No `%zu` in `SDL_Log` (MinGW). Cast to `unsigned long long` and use `%llu`.
  - Zero-allocation tests warm up to the measured peak, not just a few frames: MSVC vectors grow 1.5x, so the warm-up runs the whole measured script once.
  - GCC `-Wshadow` ≈ MSVC C4458. Never name a local after a member, inherited or of an enclosing class. Inside `Widget` subclasses that rules out `focused`, `blurred`, `destroyed`, `pressed`, `released`, `held`, `moved`, `scrolled`, `left` and `backRequested`. Inside recognisers it also rules out `tapped`, `doubleTapped`, `longPressed`, `panned`, `swiped`, `pinched`, `rotated` and `state`.
  - No implicit narrowing: `static_cast` where float meets double or int (C4244/C4267).
  - No SDL symbol newer than 3.4.2 without `SDL_VERSION_ATLEAST(3, 4, 3)`.
- **Android:**
  - Android testing runs only through `cmake -DJOB=android -P tools/ci/run.cmake`, on the isolated `widgetbox-test` emulator (port 5580).
  - Never run a bare adb. Never touch emulator-5554, emulator-5556 or device 3B15AB00E3K00000. Never move, rename or delete an AVD.
- **Local test jobs:**
  - `cmake -DJOB=<default|tsan|libcxx|lavapipe|nocode|android> -P tools/ci/run.cmake`.
  - The gcc-15 proxy: `-DCC=gcc-15 -DCXX=g++-15 -DBUILD_DIR=build-ci-gcc15`.
  - Iterate in `build-ci-default`, never in another job's directory.
  - Single files: `build-ci-default/tests/widgetbox_core_tests -sf="*<file>.cpp"`, `build-ci-default/tests/widgetbox_alloc_tests`, `build-ci-default/tests/widgetbox_sdl3_tests`, `build-ci-default/examples/widgetbox_game_ui_tests`.
  - Never push or trigger a workflow from a task.
- **Verification:**
  - Confirm `cmake --build <dir>` exited 0 before trusting ctest: a failed build leaves stale binaries that pass.
  - Use `--no-tests=error`.
  - UBSan reports do not fail tests. Send sanitizer output to a log, check `echo $?`, `grep -c "runtime error"` and, for TSan, `grep -c "WARNING: ThreadSanitizer"`.
  - Report anything not run as **not run**.
- **Existing behaviour is the default.** Where no recogniser is attached, Layer 1–3 routing, layout and paint do not change. Every existing test passes unchanged, with no edits to its assertions. The only intended changes are listed here, and each is pinned by a test of its own:
  1. Touch click counting is per finger (Task 1).
  2. On a `wb::App`, the long-press-driven touch drags and the ScrollArea's touch slop read the platform's values. On Android the long press is 0.4 s; on iOS the touch slop is 10 (Task 2). A bare `Context` keeps 0.5 s and 8.
  3. On a `wb::App`, a touch pan past a ScrollArea's end bounces (desktop, iOS) or stretches (Android) (Task 7). A bare `Context`, and so every core test, keeps `Overscroll::Off`.
  4. Haptics calls at a touch drag start and a touch slider detent (Task 2). With no `HapticsBackend` set, nothing is observable.
- **Lifetime:**
  - A recogniser never outlives its widget.
  - Signals run inside a `DispatchGuard`. A widget or recogniser removed from its own signal is removed after the dispatch.
  - A widget hidden, disabled, moved or removed mid-gesture stops its recognisers silently, as a dropped capture does (`widget.hpp:763`).
  - Timers are cancelled with their recogniser.

## Review Focus

1. **Reused and stale pointer ids.**
   - Cases:
     - SDL on Android reports the Android pointer index as the finger id, so the first finger of every touch is id 0;
     - an Up lost to a lifecycle switch leaves a pointer that looks still down.
   - Expected:
     - a Down for an id the arena already tracks ends the stale sequence first (Cancelled to a begun recogniser, a silent failure otherwise), then starts a new one;
     - an Up for an id nobody tracks is ignored.
   - Test (Task 3): "a down for a pointer id already tracked cancels the stale sequence first".
2. **Backgrounding mid-gesture.**
   - Case: the app is sent home while a long press is pending, a tap waits for a double tap, or a pan is live.
   - Expected:
     - `Context::suspend()` cancels every tracked sequence and pending deadline;
     - on resume nothing fires without a finger, and the next touch starts clean.
   - Test (Task 3): "suspend cancels tracked gestures and pending deadlines". The pending-tap case is in Task 4.
3. **Transformed, scrolled and world-screen widgets.**
   - Case: a recogniser on a widget with a render transform, inside a scrolled ScrollArea, or inside a `WorldScreen` fed by rays.
   - Expected:
     - positions are in the widget's own frame, as `handleEvent` sees them;
     - a pinch's scale and a rotation's angle do not depend on the transform's uniform scale;
     - injected world-screen pointers drive recognisers like real fingers.
   - Tests: Task 5's "a pinch under a 2x render transform reports the same scale and a local focus"; Task 6's "a world screen's injected pointers drive a pinch and cancelPointers cancels it".
4. **The tree changing under a live gesture.**
   - Cases: a modal pushed mid-pan; the widget hidden, disabled or moved to another window mid long press; the recogniser removed from its own handler.
   - Expected:
     - the gesture stops with no further signal;
     - the finger's remaining events are ignored until its Up;
     - the next sequence works;
     - ASan and LSan stay clean.
   - Tests (Task 3): "a modal pushed mid long press stops it silently" and "hiding, disabling or moving the widget mid gesture stops it silently".
5. **Content or viewport changing during overscroll.**
   - Cases: rows removed while bouncing; the window resized or rotated mid-spring; content that stops overflowing mid-pull.
   - Expected:
     - the overscroll settles to 0 and `scrollOffset()` stays inside `[0, content - viewport]`;
     - no NaN anywhere;
     - the spring's timer ends.
   - Test (Task 7): "content shrinking or the viewport resizing during a bounce settles at rest in range".

---

## Decisions

### D1. Names and spelling

- Identifiers use the codebase's American spelling (`normalize`, `sanitize`, `Color`): `GestureRecognizer`, `TapRecognizer` and so on. Prose and the guide say "recogniser".
- New public headers:
  - `include/widgetbox/gesture_settings.hpp`: `Overscroll`, `HapticFeedback`, `GestureSettings`. It has no dependencies, because `theme.hpp`, `backend.hpp` and `context.hpp` all need it.
  - `include/widgetbox/gesture.hpp`: the recognisers.
  - Both are added to `widgetbox.hpp`, so the hostile-macro test covers them.
- New internal files:
  - `src/core/gesture.cpp` (the recognisers);
  - `src/core/gesture_arena.hpp` and `src/core/gesture_arena.cpp` (`detail::GestureArena`);
  - `src/core/velocity.hpp` (`detail::VelocityTracker`).
  - Core sources are listed by hand in the top-level `CMakeLists.txt` (lines 29–110), so add them there.

### D2. The recogniser model (Tasks 3–5)

- **Participation.**
  - A pointer Down of an accepted type joins the enabled recognisers of every widget from the Down's hit target up to the widget that consumed the Down. When nothing consumed it, the walk goes to the root.
  - Accepted types: touch and pen always; the mouse only with `setAcceptsMouse(true)`; only button 0.
  - This is the rule `ScrollArea` tracking and drag sources already follow (`scroll_area.hpp:36-41`, `drag_drop.hpp:12-14`): a child that consumed the Down (a `Slider`, a `VirtualStick`, a `TextField`) keeps its gesture, and nothing above it sees that finger.
  - Recognisers are per pointer, iOS-style. A recogniser tracks the pointers whose Downs reached it. So with finger 1 on a touch stick, finger 2 on the HUD background drives a camera pan.
- **State.**
  - `GestureState { Possible, Began, Changed, Ended, Cancelled, Failed }`.
  - Discrete recognisers (tap, double tap, swipe) go Possible → Ended or Failed.
  - Continuous ones (long press, pan, pinch, rotate) go Possible → Began → Changed* → Ended or Cancelled.
  - `Failed` and the loss of arbitration are silent. A recogniser that loses while Possible never emits.
  - Every recogniser returns to Possible when the last of its pointers ends and nothing of it is pending.
- **Positions** are in the recogniser's widget's own frame (`Widget::mapFromWindow`), as `handleEvent` receives them. A widget under a singular transform fails its recognisers.
- **Custom recognisers** subclass `GestureRecognizer` through its protected hooks (Task 3 Interfaces). The seven built-in ones use the same hooks.

### D3. Arbitration rules (the guide and `gesture.hpp` state them; Tasks 3–6 test them)

1. **Order.**
   - Downs are dispatched first, then the recognisers join.
   - A Move, Up or Cancel of a tracked pointer is offered to its recognisers before it is dispatched, innermost first: path order, then attach order within a widget.
   - The built-ins take their place in that order (rule 7).
2. **Winning.**
   - A recogniser wins its pointers when it begins (continuous) or recognises (discrete).
   - Every other recogniser tracking any of those pointers fails, unless they are linked with `recognizeWith`.
   - Each won pointer that a widget holds gets one `Cancel` through the window's Cancel path (`input.cpp:787-849`). That covers the capturer, bubbling, the drag press and ScrollArea tracks. The window calls it with the arena muted.
   - From then on the pointer's events go to the winners only, until its Up or Cancel.
3. **Waiting.**
   - `a.requireToFail(b)`: when `a` would win while `b` is still Possible, `a` waits.
   - `a` wins when `b` fails, and fails when `b` wins.
   - A waiting recogniser that has no pointers left (a tap after its Up) keeps no pointer and is resolved by `b`'s deadline, `b`'s failure, or the next Down in the window.
4. **Tap and double tap.**
   - Attaching a `TapRecognizer` and a `DoubleTapRecognizer` to the same widget makes the tap `requireToFail` the double tap, whichever was added first.
   - Across widgets the link is the app's to make.
   - So a lone tap fires at once, and a tap beside a double tap fires at the double-tap deadline (`doubleTapSeconds` after its Up) or at the next Down that does not join that double tap, whichever comes first. A tap is never lost to waiting.
5. **Controls keep their clicks.**
   - Tap and double tap fail at the Down when its hit target is a focusable, enabled widget strictly inside the recogniser's widget: a `Button` in a tappable card clicks, and the card does not tap.
   - Long press, pan, swipe, pinch and rotate do not yield. A long press on a card wins over a button in it, as on iOS and Android.
6. **Fingers.**
   - A pointer joining a Possible recogniser that already has `maxPointers()` pointers fails it. With the default of 1, that is "a second finger cancels a one-finger gesture".
   - A Began recogniser at its maximum ignores extra pointers: they are neither tracked nor routed to it, as ScrollArea's "one finger pans at a time" does.
   - A pointer joining a Possible recogniser with `minPointers() >= 2` that now has enough pointers makes every `ScrollArea` from that recogniser's widget up to the root forget those pointers (`ScrollArea::forgetTouch`). Two fingers on a pinchable widget therefore never scroll it or its ancestors.
   - **Pan into pinch on the same widget (controller ruling).**
     - Attaching a `PanRecognizer` and a `PinchRecognizer` (or a `RotateRecognizer`) to the same widget links them with `recognizeWith` automatically, whichever was added first. Rule 4's tap/double-tap link works the same way.
     - So on a map or a game camera, a second finger landing during a begun one-finger pan starts the pinch, and the pan keeps going. This is what users expect from map apps.
     - Across widgets, and for a ScrollArea's own pan, the link stays the app's to make, so the "late second finger starts no pinch" ScrollArea test still holds.
     - Test (Task 5): "a pan and a pinch on one widget are linked: a second finger during a begun pan begins the pinch". Down 1, Moves past the slop → pan `Began`; Down 2, span change past the slop → pinch `Began` while the pan stays Changed.
7. **The built-ins**, each keeping its current behaviour:
   - **ScrollArea pan.**
     - A ScrollArea on a tracked pointer's path takes its turn at its depth.
     - When `panWouldStart(e)` (the exact test of `scroll_area.cpp:483-492`) is true, the arena stops offering the event to the recognisers outside it, and dispatch lets the ScrollArea capture as today.
     - Its `capturePointer` (`Window::moveCapture`, `input.cpp:412`) claims the pointer: every recogniser tracking it fails.
     - So an inner pan beats its ScrollArea (it reaches its slop no later), a ScrollArea beats an outer pan along its axis, and an outer horizontal pan beats a vertical ScrollArea.
   - **Fling.** A Down on a flinging ScrollArea hits the ScrollArea itself (`claimsPointerAt`), so only recognisers on it and above join. The 2b-1 rule "the tap that stops a fling clicks nothing" holds for child recognisers too.
   - **Drag and drop.**
     - The drag press takes its turn at the drag source's depth through `Context::dragPressWouldStart` (the test of `drag_drop.cpp:352-375` without side effects).
     - `Context::beginDrag` (`drag_drop.cpp:386`) claims the pointer.
     - A long press whose widget strictly contains the pointer's drag-press source fails at its deadline: the inner drag source wins.
     - A long press on the source itself, or inside it, wins and drops the drag press.
   - **Touch controls.** `VirtualStick` and `TouchButton` consume their Down (`touch_controls.cpp:254-263`, and `TouchButton::handleEvent`), so no recogniser above sees their finger. `TouchControls`' empty space passes the pointer through, as it does today.
   - **World UI.** A `WorldScreen`'s window has its own arena. Its injected pointers (`world_screen.hpp:60-77`) are ordinary pointer events, and `cancelPointers()` cancels them like a platform Cancel.
8. **Stopping.**
   - A platform Cancel notifies Cancelled to a begun recogniser and fails the others.
   - So do a stale Down for a tracked id and `Context::suspend()`.
   - A widget hidden, disabled, moved to another window, removed, or left outside a new modal (`Window::onSubtreeUnavailable`, `input.cpp:490`) stops its recognisers silently, and its pointers are ignored until their Up.
   - `removeGesture` stops one recogniser silently, and destroys it when the outermost dispatch ends.

### D4. Settings, platform defaults and haptics (Task 2)

- **`GestureSettings` is Context state.**
  - Defaults equal the Layer 3 constants: `longPressSeconds` 0.5 (`kLongPressSeconds`, `drag_drop.hpp:276`), `touchSlop` 8 (`ScrollArea::kTouchSlop`), `doubleTapSeconds` 0.3, `doubleTapSlop` 16 (`Window::kDoubleClickTouchSlop`), `overscroll` `Off`, `haptics` true.
  - `Context::setPlatform` copies `PlatformBackend::gestureDefaults()` in when it answers and `setGestureSettings` has never been called. Code always wins.
  - `Context::doubleClickInterval` (`PointerEvent::clicks`) is unchanged and separate. The recognisers use the settings.
- **`wb::sdl3::Platform::gestureDefaults()`:**

| Platform | longPressSeconds | doubleTapSeconds | touchSlop | doubleTapSlop | overscroll |
|---|---|---|---|---|---|
| Android | 0.4 (ViewConfiguration's default since API 31) | 0.3 (DOUBLE_TAP_TIMEOUT) | 8 | 100 (DOUBLE_TAP_SLOP, dp) | Stretch |
| iOS | 0.5 (UILongPressGestureRecognizer) | 0.35 | 10 (allowableMovement) | 32 | Bounce |
| Windows, macOS, Linux (touchscreens) | 0.5 | 0.5 | 8 | 16 | Bounce |

  `haptics` is true everywhere. The values are constants, not OS queries, because querying the OS is 4d's platform module. The table goes in the guide.
- **The settings now feed the existing touch paths.** The touch long-press checks at `drag_drop.cpp:363`, `tab_bar.cpp:537`, `table_header.cpp:304` and `item_view.cpp:1377` read `longPressSeconds`. `ScrollArea`'s pan reads `touchSlop`. A bare Context keeps the old numbers.
- **Haptics:**
  - `HapticsBackend` (in `backend.hpp`) is a separate interface set with `Context::setHaptics`, not a `PlatformBackend` method. 4d's native module attaches to embedded hosts that bring their own `PlatformBackend` (spec §6 "A new platform module").
  - `Context::haptic(f)` does nothing without a backend or with `haptics` off, and swallows a throw.
  - Built-in uses:
    - a recognised long press (Medium, per recogniser, `setHaptic`);
    - a touch drag start in `beginDrag` (Medium);
    - a `Slider` with a step, dragged by touch across a step (Selection).
    The mouse never ticks.
- **Selection-handle placement** is a platform default too (spec §6), but nothing in 4a reads it. 4b adds that field to `GestureSettings`.

### D5. Overscroll (Task 7)

- **`Style::overscroll`** (`Overscroll::Platform` by default, which reads `GestureSettings::overscroll`). In theme files: `overscroll: platform | none | bounce | stretch`, snapping at t >= 0.5 in `lerp`. No built-in rule sets it.
- **When.**
  - Only a touch pan, and a fling that reaches an edge.
  - Only along an axis that scrolls and overflows.
  - Wheel, keys, thumb drags, reveals and `setScrollOffset` never overscroll. `setScrollOffset` and a reveal snap a live overscroll to 0. Desktop mouse behaviour is unchanged.
  - `scrollOffset()` stays inside `[0, content - viewport]`. The excess is `overscroll()`, in signed layout units: negative past the start, positive past the end.
- **Pull curve** (UIKit's rubber band): for a finger excess `x` past the edge on an axis of viewport extent `d`, `o = (1 - 1 / (x * kOverscrollResistance / d + 1)) * d`, with `kOverscrollResistance = 0.55`. A Down during the spring catches it: the pan restarts from the excess that gives the current `o` (the curve's inverse), so nothing jumps.
- **Release and fling** use a critically damped spring on the existing fling timer (`kFlingFrame`, integrating real elapsed `time()`):
  - `o(t) = (o0 + (v0 + w * o0) * t) * e^(-w * t)`, with `w = kOverscrollSpring = 12` per second.
  - A fling reaching an edge hands its remaining velocity on as `v0` (from `o0 = 0`). That replaces today's stop at the edge only when overscroll is on, so the bounce never fights the fling.
  - `|o|` is capped at `kOverscrollMaxFraction = 0.5` of the extent.
  - The spring ends (`o = 0`, timer gone) when `|o| < kOverscrollRest = 0.5` and the speed is below `kFlingStopSpeed`.
- **Bounce** moves the children by the overscroll, the way a scroll does (`translateChildren`), so hit-testing follows. Subclasses that place their content (`translatesOnScroll() == false`) get a content box shifted by it.
- **Stretch** is a paint-only scale of the children along the axis, about the edge being pulled: `1 + kStretchRatio * |o| / d`, with `kStretchRatio = 0.25`. It comes through a new protected `Widget::childrenPaintTransform()` that `Widget::paintChildren` (`render.cpp:157`) pushes. Hit-testing ignores it, which the guide documents: the finger that pulls is captured anyway.
- **No `scrolled` emission** for overscroll alone (the offset did not change). It requests redraws only.
- **Velocity.** `detail::VelocityTracker`, a fixed ring of 32 `(time, pos)` samples with the 2b-1 formula (`scroll_area.cpp:509-531`), replaces `ScrollArea::samples_`. Pan, swipe, pinch and rotate use it too, so there is one velocity estimate.

### D6. The game camera belongs in 4a, not 4h (Task 10)

- Spec goal 2 and goal 12 both name it. 4a takes it for three reasons:
  - It is the only end-to-end use of the arbitration rules against real touch controls, a HUD and a world screen in one window.
  - The other 4h work (icons, store targets, screen readers) never touches input.
  - Leaving it to 4h would reopen recogniser code after 4a's review.
- The change is small: a transparent camera surface under the HUD, with a one-finger `PanRecognizer` (look) and a `PinchRecognizer` (zoom). `PlayerInput` gets `look` and `zoom`, and the tour gets a `game-tour camera` step.
- 4h keeps the rest of goal 12.

### D7. Zero cost and zero allocation

- **With no recogniser on a Down's path:**
  - no arena is created;
  - the extra cost is one walk from the target to the consumer, reading a null pointer per widget;
  - Moves and Ups cost one null check.
- **In steady state, recognisers allocate nothing:**
  - pointers sit in fixed arrays (`kMaxGesturePointers = 5` per recogniser);
  - the arena's vectors keep their capacity;
  - deadlines are `addTimer` calls capturing only `this`, which fits every standard library's small-function buffer;
  - the velocity ring is fixed.
- Task 8 measures it. Growth may allocate: the first arena, a first-time vector size.

---

## File Structure

- **Create:**
  - `include/widgetbox/gesture_settings.hpp`, `include/widgetbox/gesture.hpp`
  - `src/core/gesture.cpp`, `src/core/gesture_arena.hpp`, `src/core/gesture_arena.cpp`, `src/core/velocity.hpp`
  - `tests/core/test_gesture_settings.cpp`, `tests/core/test_gestures.cpp`, `tests/core/test_gesture_recognizers.cpp`, `tests/core/test_gesture_multitouch.cpp`, `tests/core/test_gesture_arbitration.cpp`, `tests/core/test_overscroll.cpp`
  - `tests/alloc/test_alloc_gestures.cpp`, `tests/sdl3/test_platform_gestures.cpp`
  - `docs/guides/gestures.md`
- **Modify:**
  - `CMakeLists.txt` (core sources)
  - `include/widgetbox/widgetbox.hpp`, `include/widgetbox/backend.hpp`, `include/widgetbox/context.hpp`, `src/core/context.cpp`, `src/core/backend.cpp` (Tasks 2, 3)
  - `src/core/input.cpp` (Tasks 1, 3, 6)
  - `include/widgetbox/widget.hpp`, `src/core/widget.cpp`, `src/core/render.cpp` (Tasks 3, 7)
  - `include/widgetbox/scroll_area.hpp`, `src/core/scroll_area.cpp` (Tasks 2, 6, 7)
  - `src/core/drag_drop.cpp`, `src/core/tab_bar.cpp`, `src/core/table_header.cpp`, `src/core/item_view.cpp`, `src/core/range_widgets.cpp` (Tasks 2, 6)
  - `include/widgetbox/theme.hpp`, `src/core/theme.cpp`, `src/core/theme_parse.cpp` (Task 7)
  - `include/widgetbox/sdl3.hpp`, `src/sdl3/platform.cpp` (Task 2)
  - `tests/core/test_support.hpp` (TestAccess hooks), `tests/core/test_input.cpp` (Task 1), `tests/core/test_theme_parse.cpp` (Task 7)
  - `tests/mobile/smoke_app.cpp`, `tests/mobile/run_desktop_smoke.cmake`, `tools/mobile/android_smoke.sh`, `tools/mobile/ios_smoke.sh` (Task 9)
  - `examples/game_ui/core/world.hpp`, `examples/game_ui/core/world.cpp`, `examples/game_ui/core/screens/hud_screen.hpp`, `examples/game_ui/core/screens/hud_screen.cpp`, `examples/game_ui/host/tour.cpp`, `examples/CMakeLists.txt` (smoke regex), `tests/examples/game_ui/test_input.cpp`, `tests/examples/game_ui/alloc_hud.cpp` (Task 10)
  - `README.md`, `docs/guides/mobile.md`, `docs/guides/theming.md`, `docs/guides/game-ui.md`, `docs/superpowers/notes/2026-10-21-layer1a-followups.md` (Task 11)

---

### Task 1: The per-finger double tap

Closes the 2b-1 note "touch double-tap counting is keyed by pointer type, not finger id" (notes, "From Layer 2b-1").

**Files:**
- Modify: `src/core/input.cpp:620-643` (`Window::countClick`), `include/widgetbox/context.hpp:522-529` (`LastDown`), the `PointerEvent::clicks` comment in `include/widgetbox/event.hpp`
- Test: `tests/core/test_input.cpp`

**Interfaces:** no public signature change. The counting rule becomes: a touch Down continues a count only from a touch record whose finger has been released, and only while this window holds no touch capture entry, live or dropped. Mouse and pen are unchanged.

- [ ] **Step 1: Write the failing tests** in `test_input.cpp`, with a widget that records each Down's `clicks`:
  - "two fingers landing together are not a double tap": Downs for touch ids 1 and 2, 4 units apart, in one update. `clicks == {1, 1}`.
  - "a tap then a tap by a new finger id is a double tap": Down 1, Up 1, `update(0.1)`, Down 2 at 4 units. `clicks == {1, 2}`.
  - "a second finger during a held double tap counts 1": Down 1, Up 1, Down 2 (2), then Down 3 while 2 is held. The third count is 1.
  - "a reused finger id still double taps": Down 0, Up 0, Down 0. `clicks == {1, 2}`.
  - "mouse double clicks are unchanged": two mouse Downs within the interval and `kDoubleClickSlop`. `{1, 2}`.
- [ ] **Step 2: Run and see the first and third fail:** `build-ci-default/tests/widgetbox_core_tests -sf="*test_input.cpp"`.
- [ ] **Step 3: Implement.**
  - `LastDown` gains `bool released = false`, set by the touch pointer's Up or Cancel in `routePointer` (the record is keyed by type, so it holds one touch record).
  - `countClick` continues a touch record only if it is released and no `captures_` entry has `pointer.type == PointerType::Touch`.
  - Update the `PointerEvent::clicks` comment to "touch counts per finger".
- [ ] **Step 4: Run** `test_input.cpp`, `test_item_view_input.cpp` and `test_list_view.cpp` (item views count through `clicks`), then `cmake -DJOB=default -P tools/ci/run.cmake`, exit 0.
- [ ] **Step 5: Commit** `fix(input): count touch double taps per finger`.

### Task 2: Gesture settings, platform defaults and the haptics hook

**Files:**
- Create: `include/widgetbox/gesture_settings.hpp`, `tests/core/test_gesture_settings.cpp`, `tests/sdl3/test_platform_gestures.cpp`
- Modify: `include/widgetbox/backend.hpp`, `include/widgetbox/context.hpp`, `src/core/context.cpp` (`setPlatform` lives where it is today), `include/widgetbox/sdl3.hpp`, `src/sdl3/platform.cpp`, `src/core/drag_drop.cpp:363` and `beginDrag`, `src/core/tab_bar.cpp:537`, `src/core/table_header.cpp:304`, `src/core/item_view.cpp:1377`, `src/core/scroll_area.cpp:487-488`, `src/core/range_widgets.cpp:110-140` (`Slider::handleEvent`), `include/widgetbox/widgetbox.hpp`

**Interfaces:**
- Produces:
  ```cpp
  // gesture_settings.hpp (namespace wb)
  enum class Overscroll : std::uint8_t { Platform, Off, Bounce, Stretch };  // Platform: in a Style, read the settings; in the settings, Off
  enum class HapticFeedback : std::uint8_t { Selection, Light, Medium, Heavy };
  struct GestureSettings {
      double longPressSeconds = 0.5;   // == kLongPressSeconds (static_assert in gesture.cpp)
      double doubleTapSeconds = 0.3;
      float touchSlop = 8;             // == ScrollArea::kTouchSlop
      float doubleTapSlop = 16;        // == Window::kDoubleClickTouchSlop
      Overscroll overscroll = Overscroll::Off;
      bool haptics = true;
      friend bool operator==(const GestureSettings&, const GestureSettings&) = default;
  };
  // backend.hpp
  class HapticsBackend {
  public:
      virtual ~HapticsBackend() = default;
      virtual void perform(HapticFeedback f) = 0;   // devices without haptics do nothing
  };
  // PlatformBackend, appended:
  virtual std::optional<GestureSettings> gestureDefaults() const { return std::nullopt; }
  // Context
  const GestureSettings& gestureSettings() const;
  // Sanitised: a non-finite or non-positive longPressSeconds, a non-finite or negative
  // doubleTapSeconds, touchSlop or doubleTapSlop, take the default value.
  void setGestureSettings(GestureSettings s);
  void setHaptics(HapticsBackend* h);              // not owned; null clears
  HapticsBackend* haptics() const;
  void haptic(HapticFeedback f);                   // no backend or !haptics: nothing; a throw is swallowed
  // sdl3::Platform
  std::optional<GestureSettings> gestureDefaults() const override;  // D4's table
  ```
- `setPlatform(p)` applies `p->gestureDefaults()` only while `setGestureSettings` has never been called (a private `bool gestureSettingsSet_`).

- [ ] **Step 1: Write the failing tests** in `test_gesture_settings.cpp`:
  - "gesture settings default to the Layer 3 constants": `longPressSeconds == kLongPressSeconds`, `touchSlop == ScrollArea::kTouchSlop`, `doubleTapSlop == Window::kDoubleClickTouchSlop`, `doubleTapSeconds == 0.3`, `overscroll == Overscroll::Off`, `haptics`.
  - "setGestureSettings sanitises": NaN `longPressSeconds` → 0.5; -1 `touchSlop` → 8; infinite `doubleTapSeconds` → 0.3; 0 `doubleTapSeconds` is kept.
  - "setPlatform takes the platform's defaults until code sets its own": a fake platform answers `{longPressSeconds = 0.4, overscroll = Stretch}`. After `setPlatform`, 0.4. After `setGestureSettings({.longPressSeconds = 0.6})` and `setPlatform(&other)`, 0.6.
  - "a platform without defaults leaves the settings".
  - "haptic reaches the backend only when enabled": a `RecordingHaptics`; `haptic(Medium)` records `{Medium}`. With `haptics = false`, nothing. After `setHaptics(nullptr)`, nothing. A throwing backend does not propagate.
  - "touch drags follow the long-press setting": `longPressSeconds = 0.3` and a `setDragSource` widget. A touch held 0.35 s and moved past `kLongPressSlop` starts a drag (`ctx.dragActive()`). Held 0.25 s, it does not. Repeat for a `TabBar` tab reorder and a drag-enabled `ListView` row.
  - "a ScrollArea pans at the touch slop setting": with `touchSlop = 12`, a Move of 10 does not pan and a Move of 13 does.
  - "a touch drag start ticks Medium": a touch drag via a drag source records `{Medium}`. A mouse drag records nothing.
  - "a touch-dragged Slider ticks Selection once per step": `setRange(0, 10)`, `setStep(1)`. A touch drag across 3 steps records 3 Selection; a continuous slider records none; a mouse drag records none.
  - In `tests/sdl3/test_platform_gestures.cpp`, "the SDL platform's gesture defaults follow the build platform": under `#if defined(__ANDROID__)` and the other branches, the fields equal D4's table row. The Linux CI row is `{0.5, 0.5, 8, 16, Bounce, true}`.
- [ ] **Step 2: Run and see them fail to compile:** `build-ci-default/tests/widgetbox_core_tests -sf="*test_gesture_settings.cpp"`.
- [ ] **Step 3: Implement.**
  - Wire the four long-press sites and the ScrollArea slop to `context()->gestureSettings()`. Outside a context, keep the constants.
  - `beginDrag` calls `haptic(Medium)` for a touch pointer after the session starts.
  - `Slider` remembers the last snapped step during a touch drag and calls `haptic(Selection)` when it changes.
  - `sdl3::Platform::gestureDefaults` uses `__ANDROID__` and `TARGET_OS_IOS` (from `<TargetConditionals.h>`), else the desktop row.
- [ ] **Step 4: Run** the new tests, `test_drag_drop.cpp`, `test_tab_bar.cpp`, `test_table_view.cpp`, `test_item_view_drag.cpp`, `test_scroll_area.cpp`, `test_range.cpp` and `widgetbox_sdl3_tests -sf="*test_platform_gestures.cpp"`. Then run the default job, exit 0. The existing files pass unchanged: this proves the bare-Context defaults.
- [ ] **Step 5: Commit** `feat(core): gesture settings, platform gesture defaults and the haptics hook`.

### Task 3: The recogniser framework, tap and long press

**Files:**
- Create: `include/widgetbox/gesture.hpp`, `src/core/gesture.cpp`, `src/core/gesture_arena.hpp`, `src/core/gesture_arena.cpp`, `tests/core/test_gestures.cpp`
- Modify: `include/widgetbox/widget.hpp` (storage, `addGesture`), `src/core/widget.cpp`, `include/widgetbox/context.hpp` (`Window`: the arena member, a muted-Cancel helper, friend; `Context::suspend` hook), `src/core/input.cpp` (`routePointer`, `moveCapture`, `onSubtreeUnavailable`), `src/core/backend.cpp:251` (`suspend`), `src/core/drag_drop.cpp` (`beginDrag`'s claim), `tests/core/test_support.hpp`, `CMakeLists.txt`, `include/widgetbox/widgetbox.hpp`

**Interfaces:**
- Produces (namespace `wb`, `gesture.hpp`):
  ```cpp
  inline constexpr int kMaxGesturePointers = 5;
  enum class GestureState : std::uint8_t { Possible, Began, Changed, Ended, Cancelled, Failed };

  class GestureRecognizer {
  public:
      virtual ~GestureRecognizer();          // cancels its deadline; leaves its arena
      GestureRecognizer(const GestureRecognizer&) = delete;
      GestureRecognizer& operator=(const GestureRecognizer&) = delete;
      GestureState state() const;
      Widget* widget() const;                // the owner (never null once added)
      GestureRecognizer& setEnabled(bool on); bool enabled() const;   // off: fails now, joins nothing
      GestureRecognizer& setAcceptsMouse(bool on); bool acceptsMouse() const;  // default false
      GestureRecognizer& requireToFail(GestureRecognizer& other);    // D3.3; a destroyed other counts as failed
      GestureRecognizer& recognizeWith(GestureRecognizer& other);    // symmetric; both may win one pointer
      int pointerCount() const;              // pointers tracked now
      Vec2 centroid() const;                 // their mean, widget frame; {} with none
  protected:
      GestureRecognizer();
      struct Pointer { std::uint64_t id; PointerType type; Vec2 start, pos; double downTime; };
      std::span<const Pointer> pointers() const;
      virtual void pointerDown(const Pointer&) {}
      virtual void pointerMoved(const Pointer&) {}
      virtual void pointerUp(const Pointer&) {}
      virtual void deadlinePassed() {}
      virtual void sequenceReset() {}        // back to Possible: clear per-sequence state
      virtual int minPointers() const { return 1; }
      virtual int maxPointers() const { return 1; }
      virtual bool yieldsToControls() const { return false; }   // D3.5
      virtual void notify(GestureState s) = 0;  // Began, Changed, Ended, Cancelled; emit the signal here
      void recognize();                      // discrete: win (or wait), then Ended
      void begin();                          // continuous: win (or wait), then Began
      void change();                         // after Began: Changed
      void end();                            // after Began: Ended
      void fail();
      void setDeadline(double seconds);      // Context::addTimer; replaces the previous one
      void clearDeadline();
      const GestureSettings& settings() const;  // the widget's Context's, else the defaults
      double now() const;                    // Context::time(), 0 outside one
  private:
      friend class detail::GestureArena;
      // ...
  };

  struct TapGesture { Vec2 pos; };                          // the Down position, widget frame
  class TapRecognizer final : public GestureRecognizer {    // yields to controls; fails past touchSlop
  public:
      Signal<const TapGesture&> tapped;
  };
  struct LongPressGesture { GestureState state; Vec2 pos; };
  class LongPressRecognizer final : public GestureRecognizer {
  public:
      // Began after settings().longPressSeconds held within touchSlop; Changed per Move (no slop
      // after Began); Ended at the Up.
      Signal<const LongPressGesture&> longPressed;
      LongPressRecognizer& setHaptic(std::optional<HapticFeedback> h);  // default Medium, at Began
      std::optional<HapticFeedback> haptic() const;
  };
  // Widget (public)
  template <class R, class... A> R& addGesture(A&&... args);
  GestureRecognizer& addGesture(std::unique_ptr<GestureRecognizer> r);  // throws std::invalid_argument for null
  void removeGesture(GestureRecognizer& r);   // ignored if not this widget's; deferred destruction (D3.8)
  std::span<const std::unique_ptr<GestureRecognizer>> gestures() const;  // empty without any
  ```
- Produces (`src/core/gesture_arena.hpp`, namespace `wb::detail`):
  ```cpp
  class GestureArena {
  public:
      explicit GestureArena(Window& w);
      void pointerDown(const PointerEvent& e, Widget& target, Widget* consumer);  // after dispatch
      enum class Fed : std::uint8_t { Pass, Taken };
      Fed pointerEvent(const PointerEvent& e);   // Move/Up/Cancel before dispatch; Taken: do not dispatch
      void claimed(std::uint64_t id, PointerType t);     // a capture move or drag took the pointer
      void dropIn(const Widget& w, bool silent);         // onSubtreeUnavailable
      void detach(GestureRecognizer& r);
      void cancelAll();                                  // suspend
      bool tracking() const;                             // any pointer or waiting recogniser
  };
  ```
- `TestAccess::hasGestureArena(const Window&)`.
- `Window::routePointer` hooks:
  - **Down:** a stale tracked id → `pointerEvent(Cancel)` first; after `dispatchConsumer`, if any widget from target to consumer has gestures → `arena().pointerDown(e, *target, consumer)`.
  - **Move, Up, Cancel:** when the arena exists → `pointerEvent(e)`; `Taken` returns.
  - These go right after the `dragOwns` check (`input.cpp:678-682`).
- `Window::moveCapture` and `Context::beginDrag` call `claimed`. The muted Cancel of D3.2 is a private `Window::cancelForGesture(PointerKey, Vec2)` that runs the Cancel branch.

- [ ] **Step 1: Write the failing tests** in `test_gestures.cpp`. Helpers: `touch(ctx, win, action, pos, id)` queues and runs `update(0)`; `hold(ctx, seconds)` runs `update(seconds)`.
  - "a tap emits tapped at the Up in the widget's frame": a Panel at (100, 50), tap at window (110, 60), `tapped` once with `pos == {10, 10}`.
  - "a movement past the touch slop fails a tap": a Move of 9 → no tap.
  - "the mouse reaches a recogniser only with setAcceptsMouse and only with button 0": a mouse click → no tap. With `setAcceptsMouse(true)`, a tap. A right click → none, and a context menu set on the widget still opens.
  - "a pen taps by default".
  - "a long press begins after the setting's delay on the frame clock with a Medium haptic":
    - Down, `hold(0.49)` → nothing; `ctx.timeUntilNextTimer()` is about 0.01.
    - `hold(0.02)` → `{Began}` and haptics `{Medium}`.
    - A Move of 30 → `Changed`; Up → `Ended`.
    - `setHaptic(std::nullopt)` gives no haptic.
  - "a recognised long press cancels the child's press with no click": a Button inside a Panel with the long press. After the hold, the Button is not `Pressed` and the Up emits no `clicked`.
  - "a tap on a Button inside a tappable card clicks the Button and not the card", and "a tap on a Label inside the card taps the card".
  - "a Down consumed by a child reaches no recogniser above it": a Slider in a Panel with a long press and a tap. Hold 1 s, drag, release → no gesture signal; the Slider moved.
  - "innermost first: a child's tap wins over its parent's": both have taps; the child taps, the parent does not.
  - "requireToFail makes the parent's tap wait for the child's long press": a quick tap → the child's long press fails at the Up and the parent taps in the same update. A hold → the long press begins and the parent never taps.
  - "recognizeWith lets two recognisers win one finger": long presses on a parent and its child, linked → both `Began` in the same update.
  - "a second finger fails a one-finger recogniser that has not won": a tap and a long press on one Panel. Down 1, Down 2 inside, `hold(1)`, Ups → no signal at all.
  - "a won long press ignores a second finger": after `Began`, Down 2 and Moves of 2 → no `Changed` from finger 2; finger 1's Up ends it.
  - "a disabled recogniser takes part in nothing".
  - "removing the widget from its own handler is safe", for `tapped` and for `longPressed`'s `Began`: no further signal, ASan clean, the next touch elsewhere routes normally.
  - "removing the recogniser from its own handler is safe": `gestures().empty()` after the update.
  - "a destroyed widget mid long press emits nothing and its finger's Up is ignored" (§8): `remove()` during the hold from a timer. The Up reaches no widget.
  - RF1: "a down for a pointer id already tracked cancels the stale sequence first": long press `Began` with id 0, then a Down for id 0 elsewhere with no Up → `{Began, Cancelled}`, and a new hold of id 0 begins again.
  - RF2: "suspend cancels tracked gestures and pending deadlines": Down, `ctx.suspend()`, `hold(1)`, `resume()`, Up → no signal; `timeUntilNextTimer()` is nullopt.
  - RF4: "a modal pushed mid long press stops it silently", and "hiding, disabling or moving the widget mid gesture stops it silently" (three SUBCASEs). No signal after the change; the Up is ignored; a new tap on a fresh widget works.
  - "a non-finite pointer position fails the recogniser and never emits NaN".
  - "no recogniser on the path creates no arena": a touch sequence over a tree without recognisers → `!TestAccess::hasGestureArena(win)`.
  - "an idle recogniser schedules nothing": after any finished sequence, `timeUntilNextTimer() == std::nullopt`.
- [ ] **Step 2: Run and see them fail to compile:** `build-ci-default/tests/widgetbox_core_tests -sf="*test_gestures.cpp"`.
- [ ] **Step 3: Implement** the arena (D3.1, 2, 3, 6, 8 and the claim hook; the built-in turns come in Task 6), the base class, `TapRecognizer` and `LongPressRecognizer`.
  - Signals emit inside the routing's or the timer's `DispatchGuard`.
  - `removeGesture` and widget removal inside a dispatch defer destruction to the guard's end. Reuse the deferred-removal flush or a retired list flushed there.
  - Waiting and tracked members live in vectors that keep their capacity.
- [ ] **Step 4: Run** `test_gestures.cpp`, `test_input.cpp`, `test_scroll_area.cpp`, `test_drag_drop.cpp`, `test_touch_controls.cpp` and `test_world_screen.cpp`, then the default job, exit 0. The existing files pass unchanged: this is the "no recogniser, no change" proof for the routing hooks.
- [ ] **Step 5: Commit** `feat(gesture): recogniser framework and arbitration, tap and long press`.

### Task 4: Double tap, pan and swipe

**Files:**
- Create: `src/core/velocity.hpp`
- Modify: `include/widgetbox/gesture.hpp`, `src/core/gesture.cpp`
- Test: `tests/core/test_gesture_recognizers.cpp`

**Interfaces:**
- Consumes: Task 3's base class and its protected hooks.
- Produces:
  ```cpp
  class DoubleTapRecognizer final : public GestureRecognizer {
      // Ended at the second Up: the second Down within settings().doubleTapSeconds of the first
      // Up and within doubleTapSlop of the first Down, neither tap moving past touchSlop.
      // Yields to controls. Same-widget TapRecognizers require it to fail (D3.4).
  public:
      Signal<const TapGesture&> doubleTapped;   // pos: the first Down
  };
  struct PanGesture { GestureState state; Vec2 pos; Vec2 translation; Vec2 velocity; int pointers; };
  class PanRecognizer final : public GestureRecognizer {
      // Began when the centroid moves past touchSlop along an allowed axis with at least min
      // pointers down; translation from the centroid at the Down (1:1, as ScrollArea), velocity
      // from VelocityTracker (units/s, set on every state).
  public:
      PanRecognizer& setDirections(bool horizontal, bool vertical);  // default both
      PanRecognizer& setPointers(int minPointers, int maxPointers);   // clamped to [1, kMaxGesturePointers], max >= min; default 1, 1
      Signal<const PanGesture&> panned;
  };
  enum class SwipeDirection : std::uint8_t { Left, Right, Up, Down };
  struct SwipeGesture { SwipeDirection direction; Vec2 pos; Vec2 velocity; };
  class SwipeRecognizer final : public GestureRecognizer {
      // Ended at the Up when the speed over the last kFlingSampleWindow is >= kMinSpeed and the
      // travel >= kMinDistance along the dominant axis, if that direction is allowed.
  public:
      static constexpr float kMinSpeed = 500, kMinDistance = 30;
      SwipeRecognizer& setDirections(bool horizontal, bool vertical);  // default both
      Signal<const SwipeGesture&> swiped;
  };
  // velocity.hpp (wb::detail)
  struct VelocityTracker {
      void reset();
      void add(double t, Vec2 p);          // ring of 32
      Vec2 velocity(double now) const;     // ScrollArea's 2b-1 formula: samples in the last
                                           // kFlingSampleWindow, the rest before lifting minus one kFlingFrame
  };
  ```

- [ ] **Step 1: Write the failing tests** in `test_gesture_recognizers.cpp`:
  - "two taps within the interval and slop double tap at the second Up" (`doubleTapped` once, `pos` the first Down).
  - "a slow second tap, a far second tap and a moved tap do not double tap" (three SUBCASEs: `hold(0.31)`; 17 units; a Move of 9).
  - "two fingers landing together do not double tap" (§8 "a second finger cancelling").
  - "with both attached the tap waits for the double-tap deadline": tap, Up, `hold(0.29)` → no tap; `hold(0.02)` → `tapped` once. In either add order.
  - "with both attached a double tap emits no tap".
  - "a pending tap fires when the next touch lands elsewhere": tap the card, then a Down on another widget at `hold(0.1)`. `tapped` fires in that update, before the other widget sees its Down (record the order).
  - "without a double tap the tap fires at once": no `hold` needed.
  - "removing the widget while its tap waits emits nothing and cancels the deadline": `timeUntilNextTimer()` is nullopt after the next update.
  - RF2 (pending case): "suspend fails a waiting tap".
  - "a pan begins past the slop and reports translation from the Down and velocity": Moves of 4 then 12 → `Began` at the second with `translation == {12, 0}`. Further Moves → `Changed`. Up after Moves at 1/60 s steps of 10 units → `Ended` with `velocity.x` about 600 (within 5 %).
  - "setDirections(true, false) ignores a vertical drag".
  - "setPointers(2, 2) needs two fingers and reports the centroid".
  - "a second finger fails a possible one-finger pan; a begun one keeps going and ignores it".
  - "a mouse-accepting pan pans with button 0 only and a right click still opens the context menu".
  - "a fast flick swipes in its dominant direction": 4 Moves of 20 units at 1/60 s, then Up → `swiped{Right}`, `velocity.x > 500`.
  - "a slow drag does not swipe", "a disallowed direction does not swipe".
  - "a pan on the same widget wins over a swipe" (pan `Began`, no `swiped`).
- [ ] **Step 2: Run and see them fail.**
- [ ] **Step 3: Implement** the three classes and `VelocityTracker`. The same-widget link is made in `Widget::addGesture` when the second of the pair is added.
- [ ] **Step 4: Run** `test_gesture_recognizers.cpp`, `test_gestures.cpp`, then the default job, exit 0.
- [ ] **Step 5: Commit** `feat(gesture): double tap, pan and swipe recognisers`.

### Task 5: Pinch and two-finger rotate

**Files:**
- Modify: `include/widgetbox/gesture.hpp`, `src/core/gesture.cpp`, `src/core/gesture_arena.cpp`, `include/widgetbox/scroll_area.hpp` (`friend class detail::GestureArena`, which Task 6 also uses)
- Test: `tests/core/test_gesture_multitouch.cpp`

**Interfaces:**
- Produces:
  ```cpp
  struct PinchGesture { GestureState state; Vec2 focus; float scale; float velocity; };   // scale/s
  class PinchRecognizer final : public GestureRecognizer {
      // min = max = 2. Began when |span - span0| > touchSlop, span0 = the fingers' distance when
      // the second one landed; scale = span / span0 (continuous from 1, no jump by the slop);
      // focus = the centroid. Ended when either finger lifts; Cancelled on a Cancel.
  public:
      Signal<const PinchGesture&> pinched;
  };
  struct RotateGesture { GestureState state; Vec2 focus; float radians; float velocity; };  // clockwise +, rad/s
  class RotateRecognizer final : public GestureRecognizer {
  public:
      static constexpr float kSlopRadians = 0.1f;   // Began past it; radians from the second finger's landing
      Signal<const RotateGesture&> rotated;
  };
  ```
- D3.6's ScrollArea forget for `minPointers() >= 2` is implemented here, in the arena's join step.

- [ ] **Step 1: Write the failing tests** in `test_gesture_multitouch.cpp`:
  - "a pinch begins when the span changes past the slop and scales from the second finger's landing": fingers at x = 100 and 200. Moves to 95 and 205 (span 110) → `Began` with `scale == 1.1f` (within 1e-4). Then 50 and 250 → `Changed` with `scale == 2`.
  - "the pinch focus is the centroid in the widget's frame".
  - "one finger never pinches".
  - "lifting one of two fingers ends the pinch and a third finger is ignored".
  - "a rotate begins past kSlopRadians and reports radians since the second finger landed": rotate the pair by 0.05 → nothing; by 0.3 → `Began`, then `radians` about 0.3.
  - "pinch and rotate are exclusive unless recognizeWith links them": unlinked, the first to pass its slop wins and the other never begins. Linked, both begin.
  - "a pan and a pinch on one widget are linked: a second finger during a begun pan begins the pinch". Down 1, Moves past the slop → pan `Began`; Down 2, span change past the slop → pinch `Began` while the pan keeps sending `Changed`. A `RotateRecognizer` on the same widget as a pan links the same way (Decisions D3 rule 6: the automatic link happens in `addGesture`).
  - RF3: "a pinch under a 2x render transform reports the same scale and a local focus": `setTransform(scale 2)` on the widget. The same window-space finger moves → the same `scale`, and the `focus` maps back to the window centroid through `mapToWindow`.
  - "two fingers whose Downs hit two different children both reach a pinch on the parent".
  - "a second finger on a possible pinch inside a ScrollArea makes it forget both fingers": after the second Down, Moves of finger 1 beyond `kTouchSlop` leave `scrollOffset()` at 0. They still do after finger 2 lifts (the pinch failed): the ScrollArea forgot finger 1 for the rest of its sequence.
  - "a velocity on Ended": scale per second within 5 % for a uniform spread at 1/60 s steps.
- [ ] **Step 2: Run and see them fail.**
- [ ] **Step 3: Implement** both classes, and the forget in the arena (it calls `ScrollArea::forgetTouch`, through the friend declaration, for each ScrollArea from the recogniser's widget to the root).
  - Rotation is `atan2` of the finger vector, unwrapped across ±π.
  - Positions come from `Pointer::pos` (widget frame), which is why the transform test holds.
- [ ] **Step 4: Run** the three gesture files, `test_scroll_area.cpp`, then the default job, exit 0.
- [ ] **Step 5: Commit** `feat(gesture): pinch and rotate recognisers`.

### Task 6: Arbitration with the built-in touch paths

**Files:**
- Modify: `src/core/gesture_arena.cpp`, `include/widgetbox/scroll_area.hpp` (`panWouldStart`), `src/core/scroll_area.cpp`, `include/widgetbox/context.hpp` (`dragPressWouldStart`), `src/core/drag_drop.cpp`
- Test: `tests/core/test_gesture_arbitration.cpp`

**Interfaces:**
- Consumes: Tasks 3–5.
- Produces (private, with `friend class detail::GestureArena`):
  ```cpp
  bool ScrollArea::panWouldStart(const PointerEvent& e) const;   // e in this widget's frame; the exact test of scroll_area.cpp:483-492, no side effect
  bool Context::dragPressWouldStart(const Window& w, const PointerEvent& e) const;  // dragPressMoved's test, no side effect
  ```
  The arena's offer loop (D3.1) checks, at each widget's depth, the ScrollArea's `panWouldStart` and, for the drag-press source, `dragPressWouldStart`. On true it stops offering the event to the recognisers outside, and returns `Pass`. `LongPressRecognizer`'s deadline fails when a drag press whose source lies strictly inside its widget is pending for that pointer (D3.7).

- [ ] **Step 1: Write the failing tests** in `test_gesture_arbitration.cpp`. The first eight are §8's list, by name:
  - "a scroll versus a long press: a pan past the slop scrolls and the long press never fires": a long press on a row inside a vertical ScrollArea. A Move of 20 down → `scrollOffset().y > 0`. Then `hold(1)` while resting → no `Began`.
  - "a scroll versus a long press: holding still long-presses and the ScrollArea never pans": `hold(0.6)` → `Began`. Moves of 40 → `Changed`, and `scrollOffset()` stays `{0, 0}`. No fling after the Up.
  - "a pinch versus a scroll: two fingers on a pinchable child never scroll": the offset stays 0 through the whole pinch; `pinched` `Began`.
  - "a one-finger pan scrolls even with a pinch attached and a late second finger starts no pinch".
  - "a double tap versus a tap" (Task 4's pair inside a ScrollArea: a double tap → `doubleTapped` only; one tap → `tapped` at the deadline; a tap and drag → scroll only).
  - "a gesture inside a ScrollArea inside a touch-controls layer": `TouchControls` holds a `VirtualStick` and a ScrollArea whose child has a `PanRecognizer(setDirections(false, true))`.
    - Finger 1 presses the stick and moves it: `value()` is non-zero.
    - Finger 2 pans the child vertically: `panned` `Began`, and the ScrollArea's offset stays 0.
    - Finger 2's Up does not release the stick (`active()`).
    - The family stays Touch.
  - "a second finger cancelling" (the arbitration form): a long press inside a ScrollArea, a second finger lands → the long press never begins and the ScrollArea does not pan on finger 1's later Move.
  - "a destroyed widget mid-gesture inside a ScrollArea": removing the panned child from `panned` → no crash, the ScrollArea does not start panning on that finger, and the next pan works.
  - "an inner pan recogniser wins over its ScrollArea" (a map in a page).
  - "an outer horizontal pan wins when the vertical ScrollArea cannot scroll that way" (a pager).
  - "a ScrollArea's pan fails an outer recogniser on the same finger": an outer vertical pan never begins.
  - "a tap that stops a fling reaches only recognisers on the ScrollArea and above": a child tap does not fire; a tap on the ScrollArea does.
  - "a long press around a touch drag source lets the drag win", and "a long press on the drag source itself wins and no drag starts".
  - "a drag start fails mouse-accepting recognisers on its pointer".
  - "item views keep their touch row drags with a long press on an ancestor".
  - RF3 (world UI): "a world screen's injected pointers drive a pinch and cancelPointers cancels it": a `WorldScreen` whose content has a `PinchRecognizer`. Two pointers through `pointerMove(uv, id, Touch)` and `pointerButton` → `Began`; `cancelPointers()` → `Cancelled`.
- [ ] **Step 2: Run and see the built-in cases fail:** `build-ci-default/tests/widgetbox_core_tests -sf="*test_gesture_arbitration.cpp"`.
- [ ] **Step 3: Implement** the two predicates and the arena's turn-taking. The predicates are extracted from the existing code paths, which then call them, so the slop and long-press tests exist once.
- [ ] **Step 4: Run** the arbitration file, then `test_scroll_area.cpp`, `test_drag_drop.cpp`, `test_item_view_drag.cpp`, `test_tab_bar.cpp`, `test_touch_controls.cpp`, `test_world_screen.cpp` and `test_dock_drag.cpp`. These are unchanged: no recogniser is attached in them. Then run the default and `tsan` jobs, exit 0.
- [ ] **Step 5: Commit** `feat(gesture): arbitration with scroll, fling, drag and drop, touch controls and world UI`.

### Task 7: Overscroll bounce and stretch

**Files:**
- Modify: `include/widgetbox/scroll_area.hpp`, `src/core/scroll_area.cpp` (pan, `flingStep` at 68, `applyOffset` at 146, `placeChildren`), `include/widgetbox/widget.hpp` (`childrenPaintTransform`), `src/core/render.cpp:157`, `include/widgetbox/theme.hpp` (`Style`, `StylePatch`), `src/core/theme.cpp` (`applyTo`, `lerp`), `src/core/theme_parse.cpp:1173` (beside `skin-fit`)
- Test: `tests/core/test_overscroll.cpp`, `tests/core/test_theme_parse.cpp`, `tests/core/test_theme.cpp`

**Interfaces:**
- Consumes: `GestureSettings::overscroll` (Task 2), `detail::VelocityTracker` (Task 4).
- Produces:
  ```cpp
  // Style / StylePatch
  Overscroll overscroll = Overscroll::Platform;
  std::optional<Overscroll> overscroll{};
  // ScrollArea (public)
  static constexpr float kOverscrollResistance = 0.55f, kStretchRatio = 0.25f,
                         kOverscrollRest = 0.5f, kOverscrollMaxFraction = 0.5f;
  static constexpr double kOverscrollSpring = 12;   // per second, critically damped
  Vec2 overscroll() const;          // signed layout units; {0, 0} at rest
  Overscroll overscrollStyle() const;  // the style's, Platform resolved through the settings
  // Widget (protected)
  // Pushed around the children's paint (not hit-testing); nullopt (default) pushes nothing.
  virtual std::optional<Affine2> childrenPaintTransform() const { return std::nullopt; }
  ```
  `ScrollArea::samples_` becomes a `detail::VelocityTracker`.

- [ ] **Step 1: Write the failing tests.**
  - In `test_theme_parse.cpp`, "overscroll parses platform, none, bounce and stretch and warns on other words".
  - In `test_theme.cpp`, "lerp snaps overscroll at 0.5".
  - In `test_overscroll.cpp` (viewport 200 high, content 1000, settings or theme set per case):
    - "Off keeps today's clamp": a pan 100 past the top → `scrollOffset().y == 0`, `overscroll() == {0, 0}`.
    - "bounce follows the finger past the edge on the rubber-band curve": finger excess 100 → `overscroll().y == -(1 - 1 / (100 * 0.55f / 200 + 1)) * 200` (about -43.14, within 0.01). The first child's `bounds().y` moved by +43.14 too.
    - "a bounce springs back on release and ends at rest": Up, then 1/60 s frames. `|overscroll().y|` decreases monotonically to exactly 0 within 60 frames, `timeUntilNextTimer()` is then nullopt, and `scrolled` was not emitted for the overscroll.
    - "a fling into the edge hands its velocity to the bounce": a fling started 20 from the top. From the frame `scrollOffset().y` reaches 0 it stays 0. `overscroll().y` keeps one sign until it returns to 0, and its peak is at most `v / (12 * e) + 1`, where `v` is the fling's speed in the frame it reached the edge.
    - "catching a bounce continues from where it is": mid-spring Down → `overscroll()` unchanged in that update; a further Move of 10 deepens it monotonically.
    - "stretch scales the painted content about the pulled edge and leaves bounds alone": Stretch, excess giving `o = -40` → the children's bounds are unchanged; a child filling y 100..150 is painted at 105..157.5 (within 0.01, in the draw list's vertices).
    - "wheel, keys and thumb drags never overscroll", even with Bounce.
    - "only an overflowing scrollable axis overscrolls": content shorter than the viewport → 0; a horizontal pull on a vertical area → 0.
    - "an item view overscrolls its rows": a `ListView` with Bounce, pulled down 100 → its first row is drawn 43.14 lower.
    - "the theme overrides the settings": settings Stretch with `ScrollArea { overscroll: none }` → none. `platform` → Stretch.
    - "setScrollOffset during a bounce snaps the overscroll to 0".
    - RF5: "content shrinking or the viewport resizing during a bounce settles at rest in range". Three SUBCASEs mid-spring: remove all but one child; `win.resize({300, 120})`; content shrinks below the viewport. Within 60 frames: `overscroll() == {0, 0}`, `scrollOffset()` inside `[0, max]`, every value finite, `timeUntilNextTimer()` nullopt.
- [ ] **Step 2: Run and see them fail.**
- [ ] **Step 3: Implement** D5.
  - The pan's offset target is clamped as today. The excess feeds the curve only while `overscrollStyle() != Off`.
  - The spring and the fling share `flingTimer_`.
  - Bounce changes the content's placement offset: `offset_ + overscroll_` in `placeChildren` and `translateChildren`. `scrollOffset()` never includes it.
  - Stretch returns `childrenPaintTransform()`. `paintChildren` pushes it and maps the cull clip through its inverse, as `paintTree` does for a transformed widget.
- [ ] **Step 4: Run** `test_overscroll.cpp`, `test_scroll_area.cpp` (the fling tests prove the tracker refactor), `test_list_view.cpp`, `test_table_view.cpp`, `test_text_edit.cpp` (a ScrollArea subclass), the theme tests and `test_theme_file_examples.cpp`. Then run the default job, exit 0.
- [ ] **Step 5: Commit** `feat(scroll): overscroll bounce and stretch, themeable, with the platform default`.

### Task 8: Zero steady-state allocation for recognisers

**Files:**
- Create: `tests/alloc/test_alloc_gestures.cpp`

**Interfaces:** none new.

- [ ] **Step 1: Write the test.** "touch sequences through every recogniser allocate nothing in steady state".
  - **The tree:** a Panel with `TapRecognizer` + `DoubleTapRecognizer`, `LongPressRecognizer`, `PanRecognizer`, `SwipeRecognizer`, and `PinchRecognizer` linked by `recognizeWith` to a `RotateRecognizer`. It sits inside a `ScrollArea` set to `overscroll: bounce`. A `RecordingHaptics` with fixed capacity is set.
  - **One script cycle** (all at 1/60 s frames, every frame `update` + `paintWindow`): a tap; a double tap; a long press held 0.6 s with Moves; a one-finger pan; a swipe; a two-finger pinch and rotate; a pull past the ScrollArea's top, released, and the spring run to rest.
  - **3a's convention, extended per the constraints:** run the whole cycle once as warm-up (growth to the peak), then count the second, identical cycle. `after - before == 0`.
  - Skipped under TSan, as the other alloc cases are.
  - A second case: "an idle window with recognisers allocates nothing and schedules nothing" (120 frames, 0 allocations, `timeUntilNextTimer()` nullopt).
- [ ] **Step 2: Run** `build-ci-default/tests/widgetbox_alloc_tests -sf="*test_alloc_gestures.cpp"`. Fix any allocation it finds in the arena or recognisers, never by enlarging the warm-up beyond one cycle.
- [ ] **Step 3: Run** the alloc tests in the default and `libcxx` jobs (libc++'s `std::function` buffer differs), exit 0. The gcc-15 proxy job too.
- [ ] **Step 4: Commit** `test(alloc): recognisers and overscroll allocate nothing in steady state`.

### Task 9: Device probes: platform defaults and a long press with its haptic

**Files:**
- Modify: `tests/mobile/smoke_app.cpp`, `tests/mobile/run_desktop_smoke.cmake`, `tools/mobile/android_smoke.sh`, `tools/mobile/ios_smoke.sh`

**Interfaces:**
- **The smoke app:**
  - It sets a `LogHaptics : HapticsBackend` that logs `WB_SMOKE haptic=<selection|light|medium|heavy>`.
  - At its first frame it logs `WB_SMOKE gesture-defaults long-press=%.2f double-tap=%.2f slop=%.0f overscroll=<platform|off|bounce|stretch> haptics=%d`.
  - It adds a `LongPressRecognizer` to its existing "Tap" button (`smoke_app.cpp:546-548`). The recogniser logs `WB_SMOKE long-press` at `Began`. The existing quick-tap path is unchanged.

- [ ] **Step 1: Write the checks.**
  - `run_desktop_smoke.cmake` requires `gesture-defaults long-press=0.50 double-tap=0.50 slop=8 overscroll=bounce haptics=1`.
  - `android_smoke.sh` (smoke mode):
    - waits for `gesture-defaults long-press=0.40 double-tap=0.30 slop=8 overscroll=stretch haptics=1`;
    - after the existing tap step, holds the Tap button: `input motionevent DOWN x y; sleep 1; input motionevent UP x y`, through `adbx`, at the tap's point;
    - waits for `WB_SMOKE long-press` then `WB_SMOKE haptic=medium`;
    - checks with `count` that no new `WB_SMOKE tap` line followed.
  - `ios_smoke.sh` waits for `gesture-defaults long-press=0.50 double-tap=0.35 slop=10 overscroll=bounce haptics=1`. The long press on iOS goes on the manual checklist (`mobile.md` §10).
- [ ] **Step 2: Run `mobile_smoke_desktop`** and see it fail on the missing line.
- [ ] **Step 3: Implement** the app changes.
- [ ] **Step 4: Verify.**
  - `mobile_smoke_desktop` passes; the default job, exit 0.
  - `cmake -DJOB=android -P tools/ci/run.cmake`: the log shows the Android defaults line, `long-press` and `haptic=medium`.
  - iOS is CI-only: report it **not run** locally.
- [ ] **Step 5: Commit** `test(mobile): gesture defaults and a long press with its haptic on the device`.

### Task 10: The game camera uses pan and pinch

**Files:**
- Modify: `examples/game_ui/core/world.hpp`, `examples/game_ui/core/world.cpp`, `examples/game_ui/core/screens/hud_screen.hpp`, `examples/game_ui/core/screens/hud_screen.cpp`, `examples/game_ui/host/tour.cpp`, `examples/CMakeLists.txt` (the tour's PASS regex), `tools/mobile/android_smoke.sh` and `tools/mobile/ios_smoke.sh` (game-mode markers)
- Test: `tests/examples/game_ui/test_input.cpp`, `tests/examples/game_ui/alloc_hud.cpp`

**Interfaces:**
- `PlayerInput` gains `wb::Vec2 look{}` (radians this frame: x yaw, y pitch) and `float zoom = 1` (the field-of-view divisor this frame).
- `GameWorld::update`:
  - `yaw += look.x`;
  - `pitch = clamp(pitch + look.y, kMinPitch, kMaxPitch)`, with `kMinPitch = -1.2f` and `kMaxPitch = 0.2f`;
  - `fovY = clamp(fovY / zoom, kMinFov, kMaxFov)`, with `kMinFov = 0.6f` and `kMaxFov = 1.4f`.
- `HudScreen`:
  - Its first child (under every HUD widget, so the touch controls and the chat stay on top) is a transparent, hit-test-visible `wb::Panel` tagged `camera`.
  - The Panel has a one-finger `PanRecognizer` (`look += delta * kLookRadiansPerUnit`, with `kLookRadiansPerUnit = 0.005f`; screen-down pans pitch down) and a `PinchRecognizer` (`zoom *= scale / lastScale`).
  - Both are gated by the HUD's input gate. `heldInput()` hands out the accumulated `look` and `zoom` and resets them; `releaseInput()` clears them.
  - Mouse stays on WASD and the keys: `setAcceptsMouse(false)`.
- The tour step after `game-tour hud` logs `game-tour camera yaw=<%.2f> fov=<%.2f>`. It injects a one-finger touch drag of 100 units and a two-finger spread from span 100 to 150 through `Context::queueEvent`, then checks that yaw changed by `0.5` (±0.01) and `fovY` shrank by 1.5x (±0.01).

- [ ] **Step 1: Write the failing tests** in `test_input.cpp`:
  - "a one-finger drag on the hud turns the camera": a drag of 100 units right → yaw +0.5 (±1e-4).
  - "a drag down clamps the pitch".
  - "a pinch on the hud zooms within its limits": span 100 → 150 → `fovY` divided by 1.5; repeated spreads stop at `kMinFov`.
  - "the stick and a camera drag work at once with two fingers": finger 1 holds the stick forward and finger 2 drags. Both the player's position and yaw change in the same frames.
  - "a drag that starts on the stick never turns the camera".
  - "menus and chat swallow camera gestures": with the pause menu open, or chat open, the yaw is unchanged.
  - In `alloc_hud.cpp`, "a held camera pan allocates nothing per frame", with 3a's warm-up.
- [ ] **Step 2: Run** `build-ci-default/examples/widgetbox_game_ui_tests -sf="*test_input.cpp"`, and see them fail.
- [ ] **Step 3: Implement**, then add `game-tour camera` to the desktop PASS regex and the Android and iOS game-mode marker lists.
- [ ] **Step 4: Verify.**
  - The game tests; `example_game_ui_smoke` (desktop, both renderers where built); the default and `lavapipe` jobs (lavapipe with `VK_DRIVER_FILES=/usr/share/vulkan/icd.d/radeon_icd.json`), exit 0.
  - `cmake -DJOB=android -P tools/ci/run.cmake`: game mode reaches `game-tour camera` on both renderers.
- [ ] **Step 5: Commit** `feat(example): the game camera looks with a pan and zooms with a pinch`.

### Task 11: Guides, notes, README and full verification

**Files:**
- Create: `docs/guides/gestures.md`
- Modify: `docs/guides/mobile.md` (§12, §14), `docs/guides/theming.md` (§6 "Properties": the `overscroll` row), `docs/guides/game-ui.md` (the camera), `docs/superpowers/notes/2026-10-21-layer1a-followups.md`, `README.md`

**Interfaces:** none.

- [ ] **Step 1: Write `docs/guides/gestures.md`:**
  1. Attaching recognisers: `addGesture<R>`, the seven classes and their signals, positions in the widget's frame.
  2. The arbitration rules: D3.1–D3.8, verbatim in intent, each with its one-line example (a map in a page; a pager over lists; a card with a button; pinch in a scroll view; the stick and the camera).
  3. Waiting: `requireToFail`, the automatic tap and double tap pair, and the guarantee that a waiting tap is never lost.
  4. Simultaneous recognition: `recognizeWith` (pinch with rotate on a map).
  5. Custom recognisers through the protected hooks.
  6. Platform defaults: D4's table, `setGestureSettings`, and what reads them (the touch drags, ScrollArea's slop).
  7. Overscroll: the styles, the theme property, the curves and constants, the paint-only stretch (hit-testing ignores it).
  8. Haptics: `HapticsBackend`, the built-in uses, the setting, and "real haptics arrive with 4d".
  9. Testing gestures with an injected clock: the tests' `touch` and `hold` helpers.
- [ ] **Step 2: Update `mobile.md`:**
  - §12 links the guide.
  - In §14, gestures, overscroll and the double-tap fix are marked done in 4a, and long-press menus stay listed for 4b.
- [ ] **Step 3: Update `theming.md`** with the `overscroll` row (`platform`, `none`, `bounce`, `stretch`; default `platform`; `overscroll`). Update `game-ui.md` with the camera surface and the two-finger stick-plus-look case.
- [ ] **Step 4: Update the notes.**
  - Mark the 2b-1 per-finger double-tap item done (Task 1).
  - Mark the 1d and 3e "gestures and long press" pointers: gestures done in 4a, long-press menus and selection → 4b.
  - Add a "From Layer 4a" section in the 3g section's format: Done (per task); rulings in force; Open. Open includes:
    - trackpad pinch and Ctrl+wheel zoom are not recognisers;
    - stretch is paint-only;
    - the platform values are constants until 4d queries the OS;
    - iOS long press is a manual check;
    - reduced motion for the overscroll spring → 4c;
    - the review minors.
- [ ] **Step 5: Add a README section** "Layer 4a: gestures", with one example:
  ```cpp
  auto& map = page.add<MapView>();
  map.addGesture<wb::PinchRecognizer>().pinched.connect([&](const wb::PinchGesture& g) { map.zoomBy(g.scale); });
  ```
  The README also gets the overscroll line and a link to the guide.
- [ ] **Step 6: Full verification.**
  - The `default`, `tsan`, `libcxx`, `lavapipe`, `nocode` and `android` jobs, and the gcc-15 proxy (`-DCC=gcc-15 -DCXX=g++-15 -DBUILD_DIR=build-ci-gcc15`).
  - Each one: build exit 0, ctest exit 0, `grep -c "runtime error"` 0, and for TSan `grep -c "WARNING: ThreadSanitizer"` 0.
  - MSVC, MinGW, macOS and iOS are CI-only: report them **not run**.
- [ ] **Step 7: Commit** `docs: gestures guide, Layer 4a notes and README [skip ci]`.
