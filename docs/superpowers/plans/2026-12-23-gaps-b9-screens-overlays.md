# Gap batch 9: screens and overlays — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** close gaps 22, 23, 24, 28, 29, 43 and 48, the per-subtree text-size note and the carried popup auto-close note, then delete the examples' workarounds.

**Architecture:** every feature builds on a mechanism that exists: timers on `Context::addTimer`, clocks on the Animator's time scale, overlay exits on the widget ghost exits that `on-disappear` drives, feedback in the shape of the haptics hook. Library tasks first, in dependency order (the subtree time scale before exits and ScreenStack, which use it); the examples move last, in two tasks.

**Tech Stack:** C++26, doctest, CMake/Ninja, the existing WidgetBox core.

**Spec:** `docs/superpowers/specs/2026-12-23-gaps-b9-screens-overlays-design.md`

## Global Constraints

- **Additive.** Existing tests pass unchanged, except where the spec's three listed behaviour changes require an update (a popup rescued in round 2, `themeChanged()` on font changes, screens painted under a translucent screen); each such test edit is named in the task's report.
- **Defaults keep today's behaviour:** `ScreenOptions{}` covers below with the stack's transition and no pause; `setTimeScale` 1; `setSmoothScrolling(false)`; `setPullToRefresh(false)`; `setFixedTextSize(false)`; no `on-disappear` on an overlay means an immediate close. The built-in themes gain no exit animations.
- **New enum values and struct fields go at the end**, so positional and designated initialisers still compile.
- **Exact values from the spec:** `ScrollAnimation{0.25f, Ease::OutCubic}`; `kRefreshPull = 64` layout units; exits capped by `Animator::kMaxExitSeconds`; `UiFeedback { Hover, Activate, Toggle, Step, FocusMove, Back, Open, Close, Error }` in that order; `SlideFrom { Right, Left, Top, Bottom }` with Right the default.
- **Clocks.** Timers run on `Context::time()` (unscaled) and are never scaled by any time scale. Everything else the spec lists in goal 5 uses `effectiveTimeScale()`.
- **Signals and destruction.** UI thread only. A slot may destroy the emitter, a Timer may be destroyed or restarted from its own callback, and a feedback or focusChanged handler may run any user code: none of them is emitted from inside layout or paint.
- **No real system access.** No test reaches the session bus, the accessibility bus, the real display or an audio device.
- **CI traps:**
  - no int-to-float conversion without a cast (clang `-Wimplicit-int-float-conversion`, MSVC C4244);
  - no `std::map::at` with string_view; no range-for over a member of a temporary;
  - `if constexpr` for constant conditions (MSVC C4127); no `[[gnu::...]]` attributes;
  - no ';' in a doctest test name;
  - no new virtual overload of an existing virtual name (clang `-Woverloaded-virtual`): new virtuals get new names;
  - a test subclass that adds fields to a widget whose plain form the same file also creates marks its overrides `WB_TEST_NOINLINE`, as `tests/core/test_hud.cpp` does;
  - float checks far from the origin use an absolute tolerance (`std::abs(a - b) < 0.01f`), not `Approx`.
- **Documentation.**
  - Each public addition gets a doc comment; the docs gate (`widgetbox_docs_check`) stays clean.
  - Guides: `docs/guides/animation.md` (exits, subtree time scale; remove the line saying toolkit closes are always immediate), `docs/guides/game-ui.md` (ScreenStack options, replace, translucent screens, feedback), `docs/guides/layout.md` (smooth scrolling, pull-to-refresh), `docs/guides/accessibility.md` (the refresh action), plus a "Timers" section in whichever guide already documents `addTimer` (else game-ui.md).
  - The release-notes list in `docs/superpowers/notes/2026-12-20-v1-gap-audit.md` gets every public change that could affect existing code, including the spec's three behaviour changes.
  - Internal friends in public headers sit inside `/// @cond WB_INTERNAL` … `/// @endcond`.
- **Commands.**
  - Build: `cmake --build build-gcc -j10`, then check its output for errors before running tests (a failed build leaves stale test binaries that pass).
  - Tests: `ctest --test-dir build-gcc -R '<pattern>' --output-on-failure` (test names are doctest case names).
  - Test files in `tests/core/` are globbed. New library sources go into the root `CMakeLists.txt` list in alphabetical place (next to `src/core/screen_stack.cpp` and friends).
- **Examples.** No helper or workaround for anything this batch adds. Each example's own `--exit` checks move to the new API.

## Review Focus

1. **A Timer destroyed, moved from or restarted inside its own callback**, and a Timer whose Context update runs it once after a long stall: no use after free, no double fire, and a restarted one-shot fires once at its new time. Tests in Task 1.
2. **An overlay destroyed, re-opened or its anchor destroyed while its exit ghost plays**: the ghost goes away cleanly, a re-open shows a fresh open surface with no ghost left, and nothing receives input meant for the live surface. Tests in Task 4.
3. **ScreenStack edge cases**: `replace` at depth 0 (acts as a push) and depth 1; `replace` or `pop` while a transition runs (the running one finishes first, as push and pop do today); a translucent screen over another translucent one (both below stay painted down to the first that covers); `pauseBelow` restored to 1 when the pausing screen leaves. Tests in Task 5.
4. **Time scale through tree changes**: a widget moved out of a frozen subtree resumes at once; NaN, negative and infinite scales count as 0 (infinite: as 0, not as a huge speed-up). Tests in Task 3.
5. **Pull-to-refresh misuse**: content shorter than the view still pulls; `endRefresh()` with no refresh running does nothing; turning pull-to-refresh off while refreshing ends the refresh without emitting; a second pull while refreshing does not emit again. Tests in Task 7.

---

### Task 1: Timers (gap 43)

**Files:**
- Create: `include/widgetbox/timer.hpp`, `src/core/timer.cpp` (add to the root `CMakeLists.txt`; include from the umbrella header `include/widgetbox/widgetbox.hpp`)
- Modify: `include/widgetbox/context.hpp` (`addTimer` :1313, `cancelTimer` :1315, `timeUntilNextTimer` :1322, the timer record near :2046), `src/core/context.cpp` (the timer step)
- Test: `tests/core/test_timer_object.cpp` (new); `tests/core/test_timers.cpp` stays unchanged

**Interfaces:**
- Produces:
  - `TimerId Context::addRepeatingTimer(double intervalSeconds, std::function<void()> fn);` returns `TimerId::Invalid` for an interval that is not positive and finite or an empty fn; cancelled with `cancelTimer`.
  - `class Timer` in namespace `wb`: `explicit Timer(Context&)`; destructor cancels; move-only (`Timer(Timer&&) noexcept`, `Timer& operator=(Timer&&) noexcept`, copy deleted; a moved-from Timer is stopped and safe to destroy); `void start(double seconds, std::function<void()> fn);` `void startRepeating(double interval, std::function<void()> fn);` `void restart();` `void stop();` `bool active() const;` `double remaining() const;` (seconds until the next fire, 0 when stopped). Starting an active Timer replaces its schedule. `restart()` on a never-started Timer does nothing. A Timer must not outlive its Context (documented precondition).

- [ ] **Step 1: Write the failing tests** in `tests/core/test_timer_object.cpp`:
  - `"a repeating timer does not drift"`: interval 0.1, updates of dt 0.03 for 1.0 s total; fires exactly 10 times, and the fire times (Context::time() inside fn) are within 0.03 of k·0.1.
  - `"a repeating timer after a large dt fires once and skips the missed periods"`: interval 0.1, one update of dt 1.05; one fire; the next fire is at t = 1.1.
  - `"addRepeatingTimer refuses a bad interval"`: 0, -1, NaN, infinity and an empty fn give `TimerId::Invalid`.
  - `"cancelTimer stops a repeating timer, also from inside its callback"`.
  - `"Timer start, remaining and active"`: `start(0.5, fn)`, update 0.2: `active()`, `remaining() ≈ 0.3`; update 0.3: fired once, `!active()`, `remaining() == 0`.
  - `"Timer restart is a debounce"`: start(0.3), at 0.2 restart(), at 0.4 not fired, at 0.5 fired once.
  - `"Timer destructor cancels"`, `"a moved-from Timer is stopped and the moved-to one fires"`.
  - `"a Timer destroyed inside its own callback"` (heap-allocated, deleted in fn; ASan-clean), `"a Timer restarted inside its own callback fires again"`.
  - `"timers are not slowed by the animator time scale"`: `Animator::setTimeScale(0)`; a 0.2 Timer still fires after 0.2 s of updates.
  - `"timeUntilNextTimer includes repeating and Timer timers"`.
- [ ] **Step 2: Run to see them fail** (`cmake --build build-gcc -j10`: no timer.hpp). Expected.
- [ ] **Step 3: Implement.** A repeating entry stores its interval; after firing, its next due time is `due + interval`, advanced past `time()` by whole intervals when behind (one fire per update). Timer wraps a TimerId plus its last delay, repeat flag and callback; the callback the Context holds must not reference a destroyed Timer (route through a small shared state, or clear the id before calling fn).
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'timer|Timer|tooltip|toast' --output-on-failure`. Expect PASS.
- [ ] **Step 5: Docs and commit.** Doc comments; the guide's "Timers" section (one-shot, repeating, debounce with restart, app clock not scaled). Commit `feat(core): wb::Timer and repeating timers on the app clock`.

### Task 2: Font factor signal and a per-subtree fixed text size (gap 48, smaller note)

**Files:**
- Modify: `include/widgetbox/context.hpp` (:1494 `themeChanged`, :1527-1594 the scale preset and text scale API), `src/core/context.cpp` (:932-1004 `setScalePreset`, `setSystemTextScale`, `setTextScaleSettings`, `textScaleChanged`)
- Modify: `include/widgetbox/widget.hpp` (`themeChanged` :1143 and its doc :1134), `src/core/widget.cpp`, and wherever a widget's font size is resolved from `fontFactor()` (style snapping; find it from `textScaleChanged`)
- Test: `tests/core/test_font_factor_signal.cpp` (new)

**Interfaces:**
- Produces:
  - `Signal<> Context::fontFactorChanged;` emitted once in the next update after `fontFactor()` changed, from any of the three paths; not emitted when the value ends equal.
  - On the same step, `Widget::themeChanged()` runs on every widget of every window (the Context-wide theme-change walk).
  - `Widget& Widget::setFixedTextSize(bool on);` `bool Widget::fixedTextSize() const;` (effective: true when it or an ancestor set it). Inside, text uses `scalePreset().fontScale` alone (clamped as fontFactor is), ignoring the system and app text scale.

- [ ] **Step 1: Write the failing tests:**
  - `"fontFactorChanged fires once per update for each of the three paths"` (three SUBCASEs: `setScalePreset`, `setSystemTextScale`, `setTextScaleSettings`); two changes in one update fire once.
  - `"no fontFactorChanged when the factor ends where it started"` (2 then back to 1 in one update).
  - `"themeChanged runs on a custom widget when the font factor changes"` (a subclass counting calls; once per change).
  - `"a fixed text size subtree ignores the system text scale"`: a Label inside `setFixedTextSize(true)` measures the same at system text scale 1 and 2; a sibling Label outside grows.
  - `"fixed text size still follows the scale preset font scale"`.
  - `"fixedTextSize is inherited and turning it off restores the scaled size"`; moving a Label out of the subtree relayouts it at the scaled size.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** Record `fontFactor()` at the end of each update's text-scale step; emit once when it differs. Changing `setFixedTextSize` or reparenting across the boundary snaps the subtree's styles and requests layout, as a text-scale change does.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'text_scale|font|theme|scale_preset|form_keyboard' --output-on-failure`. Expect PASS.
- [ ] **Step 5: Docs and commit.** Release notes: `themeChanged()` also runs on font changes. Commit `feat(core): fontFactorChanged, and a fixed text size per subtree`.

### Task 3: Per-subtree time scale (gap 29)

**Files:**
- Modify: `include/widgetbox/widget.hpp` (tick and onTick docs :1056-1081), `src/core/widget.cpp`, `include/widgetbox/animation.hpp` (:203, :267-275), `src/core/animation.cpp` (or wherever the Animator steps instances, ticks and exits), `include/widgetbox/transients.hpp` and its source (time scale 0 freezing), `src/core/context.cpp` (`timeUntilNextTimer` / next-wake logic)
- Test: `tests/core/test_subtree_time_scale.cpp` (new)

**Interfaces:**
- Produces: `Widget& Widget::setTimeScale(float s);` (default 1; NaN, negative or infinite count as 0), `float Widget::timeScale() const;` (as set) and `float Widget::effectiveTimeScale() const;` (product up the tree times `Animator::timeScale()`). Ticks and onTick get `dt * effectiveTimeScale()`; animation instances, theme transitions, exit ghosts and a TransientLayer use the scale of the widget they belong to. A subtree at 0 is not woken for animation (the next-wake time ignores it).

- [ ] **Step 1: Write the failing tests:**
  - `"onTick dt is scaled by the subtree and the global scale"`: parent 0.5, global 0.5 → dt·0.25.
  - `"time scale 0 freezes an animation instance and a theme transition in the subtree only"`; a sibling outside keeps running.
  - `"a frozen subtree freezes its exit ghost and its transients"`.
  - `"a widget moved out of a frozen subtree resumes at once"`.
  - `"NaN, negative and infinite scales count as 0"`.
  - `"timers ignore the subtree time scale"` (a Timer started by a frozen widget's code still fires).
  - `"a frozen subtree does not keep the app awake"`: with only a frozen animation, `timeUntilNextTimer`/next-wake reports no animation deadline.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** Cache the effective scale per widget and invalidate it on `setTimeScale` and reparenting (cheap walk up when dirty).
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'anim|tick|transient|exit|skin_animation|effect' --output-on-failure`. Expect PASS.
- [ ] **Step 5: Docs and commit.** `animation.md` "Time scale per subtree". Commit `feat(animation): per-subtree time scale`.

### Task 4: Exit animations for Popup, Dialog, Menu, Toast and Tooltip (gap 22)

**Files:**
- Modify: `include/widgetbox/popup.hpp` (closing docs :52-79, `close` :113-120), `src/core/popup.cpp` (including the tooltip popup, :461), `include/widgetbox/menu.hpp` (Menu :161), `src/core/menu.cpp`, `include/widgetbox/dialog.hpp` (:25-29 scrim, :99-124), `src/core/dialog.cpp`, `include/widgetbox/toast.hpp` (:86-96), `src/core/toast.cpp`, the widget exit path in `src/core/widget.cpp`
- Test: `tests/core/test_overlay_exits.cpp` (new)

**Interfaces:**
- Consumes: the existing `on-disappear` trigger and ghost exits; Task 3's `effectiveTimeScale()` for the ghost's clock.
- Produces: no new public API beyond docs. Behaviour: when the theme gives the surface's type (`Popup`, `Menu`, `Dialog`, `Toast`, or the tooltip popup) an `on-disappear` animation, closing plays it as a ghost capped by `Animator::kMaxExitSeconds`; a Dialog's scrim fades out over the same time. At the moment of closing: `isOpen()` false, the surface off the popup/modal stack, no input or hit tests, focus returned, `closed` / `finished` / accept / reject emitted. A re-open during the exit drops the ghost and opens fresh. Reduced motion skips the exit.

- [ ] **Step 1: Write the failing tests** (a test theme that gives each type an `on-disappear` fade of 0.2 s):
  - `"a popup with an exit is closed at once but drawn until its exit ends"`: after `close()`, `!isOpen()`, `closed` fired, focus back on the anchor, a click on its area reaches what is beneath; after 0.1 s it is still painted (exiting()); after 0.25 s gone.
  - `"with no on-disappear the close is immediate"` (each of the five types, SUBCASEs).
  - `"a dialog's scrim fades with its exit and blocks nothing"`; `finished` fires at close time.
  - `"a menu chain closes with exits and a new context menu opens at once"`.
  - `"a toast closed by its timer and by close() plays its exit"`; the toast stack restacks at close time.
  - `"a tooltip hides with its exit"`.
  - `"re-opening during the exit opens fresh with no ghost left"`.
  - `"destroying the popup, its anchor or its owner during the exit"` (three SUBCASEs, ASan-clean).
  - `"reduced motion skips overlay exits"`.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement** by driving each close through the widget ghost exit after the stack bookkeeping, so all state changes come first and the picture last.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'popup|dialog|menu|toast|tooltip|exit|text_popups|file_dialog|combo|dropdown' --output-on-failure`. Expect PASS.
- [ ] **Step 5: Docs and commit.** `animation.md`: replace "the toolkit's own closes are immediate" with the opt-in exits; `theming.md` example of an overlay `on-disappear`. Commit `feat(overlays): theme exit animations for popups, dialogs, menus, toasts and tooltips`.

### Task 5: ScreenStack options, replace and translucent screens (gap 23)

**Files:**
- Modify: `include/widgetbox/screen_stack.hpp` (:25-115), `src/core/screen_stack.cpp`
- Test: `tests/core/test_screen_stack_options.cpp` (new); `tests/core/test_screen_stack.cpp` unchanged

**Interfaces:**
- Consumes: Task 3's `Widget::setTimeScale`.
- Produces:
  - `enum class SlideFrom : std::uint8_t { Right, Left, Top, Bottom };` and `SlideFrom ScreenTransition::from = SlideFrom::Right;` (appended field). A pop mirrors it.
  - `struct ScreenOptions { bool coversBelow = true; std::optional<ScreenTransition> enter; std::optional<ScreenTransition> exit; bool pauseBelow = false; };`
  - `template <class T, class... A> T& pushWith(ScreenOptions, A&&...);` `ScreenStack& push(Widget&, ScreenOptions);`
  - `template <class T, class... A> T& replace(A&&...);` `template <class T, class... A> T& replaceWith(ScreenOptions, A&&...);` `ScreenStack& replace(Widget&, ScreenOptions = {});` — pops the top (one `popped`) and pushes (one `pushed`) with one transition, the new screen's `enter` else the stack's. At depth 0 it is a push.
  - `pop()` and `popTo()` play the leaving top screen's `exit`, else the stack's transition.
  - A top screen with `coversBelow = false`: the screens below, down to and including the first that covers, stay visible, laid out and painted, with no input and no focus; back and focus stay on the top. With `pauseBelow`, each of those screens gets `setTimeScale(0)` while the pausing screen is on top, and its previous scale back afterwards.

- [ ] **Step 1: Write the failing tests:**
  - `"pushWith uses the screen's enter and pop its exit"` (a Slide enter, a Fade exit; check which transform/opacity animates).
  - `"SlideFrom Top starts the screen above the stack"` (initial render transform y = −height), and Left/Bottom.
  - `"replace swaps the top with one transition and one popped and pushed"`; the replaced created screen is destroyed after its exit; depth unchanged.
  - `"replace at depth 0 is a push"`; `"replace with a widget already on the stack does nothing"`.
  - `"replace and pop during a running transition finish it first"`.
  - `"a translucent screen keeps the one below painted and without input"`: a click on the below screen's button area does nothing to it; Tab never focuses it.
  - `"two translucent screens keep everything painted down to the first that covers"`.
  - `"pauseBelow freezes the screens below and restores them when popped"` (an onTick counter below stops, then resumes; a below screen's own `setTimeScale(0.5)` comes back as 0.5).
  - `"push and push(Widget&) without options behave as before"`.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** Each stack entry stores its ScreenOptions. Reuse the exiting-screen input skip for screens shown below a translucent top.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'screen_stack|ScreenStack|focus|back' --output-on-failure`. Expect PASS.
- [ ] **Step 5: Docs and commit.** `game-ui.md` "Screens": options, replace, translucent pause over a HUD. Release note: screens below a translucent screen are laid out and painted. Commit `feat(screen-stack): per-screen transitions, replace, translucent and pausing screens`.

### Task 6: Animated scrolling (gap 28, part 1)

**Files:**
- Modify: `include/widgetbox/scroll_area.hpp` (:91-262), `src/core/scroll_area.cpp`, `src/core/item_view.cpp` (`scrollToIndex`), `src/core/text_edit.cpp` (`revealPosition`), the keyboard Page/Home/End handling in scroll_area.cpp and item_view.cpp
- Test: `tests/core/test_smooth_scroll.cpp` (new)

**Interfaces:**
- Produces:
  - `struct ScrollAnimation { float seconds = 0.25f; Easing ease = Ease::OutCubic; };`
  - `ScrollArea& ScrollArea::scrollTo(Vec2 offset, ScrollAnimation anim);` (the spec's `Point` is the codebase's `Vec2`, as `setScrollOffset` takes) — animates from the current offset; the target is clamped again each frame if the content changes; seconds not positive and finite means instant.
  - `ScrollArea& ScrollArea::setSmoothScrolling(bool on);` `bool ScrollArea::smoothScrolling() const;` (default off). When on, the public reveal calls (`scrollToChild`, `Widget::scrollIntoView`, `TextEdit::revealPosition`, `ItemView::scrollToIndex`) and keyboard Page Up/Down, Home and End animate with the default ScrollAnimation.
  - `bool ScrollArea::scrollAnimating() const;`
- **Ruling (refines the spec's "small reveals stay instant"):** reveals the toolkit makes on its own — a caret move, focus following Tab, a selection moved by arrow keys — stay instant; only the calls and keys listed above animate.

- [ ] **Step 1: Write the failing tests:**
  - `"scrollTo animates over its seconds with the ease"`: halfway in time the offset equals the OutCubic value at 0.5 (within 0.5 units); at the end exactly the target; `scrolled` emitted on each frame.
  - `"a new scrollTo retargets from the current offset"`; `"setScrollOffset during the animation stops it and wins"`.
  - `"a wheel, a drag or a fling stops the animation"` (SUBCASEs).
  - `"reduced motion makes scrollTo instant"`.
  - `"the target is clamped again when the content shrinks mid-animation"`.
  - `"smooth scrolling animates scrollToIndex and Page Down, not a caret move"`.
  - `"smooth scrolling off keeps reveals instant"`.
  - `"scrollTo under a frozen subtree"`: uses the subtree's time scale (Task 3), so time scale 0 holds it.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement** on the existing fling timer/tick so one motion owns the offset at a time (starting one stops the other).
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'scroll|reveal|overscroll|item_view|list_view|text_edit|gutter' --output-on-failure`. Expect PASS.
- [ ] **Step 5: Docs and commit.** `layout.md` "Smooth scrolling". Commit `feat(scroll): animated scrollTo and opt-in smooth scrolling`.

### Task 7: Pull-to-refresh (gap 28, part 2)

**Files:**
- Modify: `include/widgetbox/scroll_area.hpp`, `src/core/scroll_area.cpp` (overscroll and touch drag paths), `include/widgetbox/accessibility.hpp` (:40-43 `AccessAction`), each platform accessibility bridge that maps actions (`src/` grep for `AccessAction::Dismiss` and add `Refresh` beside it), the built-in theme files that define ScrollArea parts
- Test: `tests/core/test_pull_to_refresh.cpp` (new)

**Interfaces:**
- Produces:
  - `static constexpr float ScrollArea::kRefreshPull = 64.f;`
  - `ScrollArea& setPullToRefresh(bool on);` `bool pullToRefresh() const;` `Signal<> refreshRequested;` `bool refreshing() const;` `void endRefresh();`
  - `AccessAction::Refresh`, appended after `Dismiss`; offered while pull-to-refresh is on and not refreshing; performing it is a pull: `refreshRequested` once and the refreshing state.
  - A theme part for the indicator, named after the existing ScrollArea part naming (builder's call, e.g. `refresh-indicator`), drawn as a spinner in the pulled-open space; the built-in themes style it.
- Behaviour: a touch pull down at the top past `kRefreshPull` layout units, released, emits `refreshRequested` once and holds the indicator open (the content offset by the indicator's height) until `endRefresh()`, then springs back (instant under reduced motion). With overscroll Off the pull still works: the content follows the finger up to the threshold with no spring. A release short of the threshold springs back without emitting. Wheel and mouse do not pull.

- [ ] **Step 1: Write the failing tests:**
  - `"a pull past 64 units emits refreshRequested once and holds"`; `"a pull short of the threshold springs back and emits nothing"`.
  - `"endRefresh springs back and clears refreshing"`; `"endRefresh without a refresh does nothing"`.
  - `"a second pull while refreshing does not emit again"`.
  - `"turning pull-to-refresh off while refreshing ends it without emitting"`.
  - `"pull-to-refresh works with overscroll Off and with content shorter than the view"`.
  - `"the refresh accessibility action requests a refresh"` (through the accessibility tree's action entry point, the in-process tree only).
  - `"the indicator part paints while pulled and refreshing"` (a recording painter or theme part probe, as other part tests do).
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement** on the existing overscroll state, measuring the pull in layout units before resistance.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'scroll|overscroll|access|refresh|theme' --output-on-failure`. Expect PASS.
- [ ] **Step 5: Docs and commit.** `layout.md` "Pull to refresh", `accessibility.md` the Refresh action, `theming.md`/`skinning.md` the indicator part. Release note: new `AccessAction` value. Commit `feat(scroll): pull-to-refresh with a themed indicator and an accessibility action`.

### Task 8: UI feedback and focus-changed signals (gap 24)

**Files:**
- Modify: `include/widgetbox/context.hpp` (beside `setHaptics` :1262; Window signals near :206), `src/core/focus.cpp` (`Window::setFocus` :66, `focusWithinMoved` :109, `focus_nav.cpp` :240), and the emit points: `src/core/widgets.cpp` or wherever Button, Checkbox/Radio/Switch, Slider live; NumberField and any stepper; `src/core/menu.cpp`; item views' activation; `src/core/popup.cpp`, `dialog.cpp`, `screen_stack.cpp`; the back routing; `TextField::rejected` and invalid commits
- Test: `tests/core/test_ui_feedback.cpp` (new)

**Interfaces:**
- Produces:
  - `enum class UiFeedback : std::uint8_t { Hover, Activate, Toggle, Step, FocusMove, Back, Open, Close, Error };` in context.hpp.
  - `Signal<UiFeedback, Widget*> Context::feedback;` — the Widget* is the widget concerned (the button, the popup, the screen), or null when there is none.
  - `Signal<Widget*, Widget*> Window::focusChanged;` (old, now), once per change of `focusedWidget()`, including to and from null, after the change.
- Moments (exactly once each): Hover when a mouse or pen pointer enters an enabled activatable widget (not touch); Activate for a button, menu item or item-view activation; Toggle for Checkbox, Radio, Switch and a checkable Button; Step for one step of Slider, NumberField or a stepper (a drag that moves several steps emits per step); FocusMove for keyboard or gamepad focus moves, not pointer or code focus; Back for a consumed back input (ScreenStack pop, Dialog reject, popup dismiss by key); Open and Close for Popup, Menu, Dialog, and ScreenStack push/pop (the screen); Error for `TextField::rejected` and a refused commit. All emitted outside layout and paint: a close from auto-close or a layout-time path emits with `closed`, after the layout pass.

- [ ] **Step 1: Write the failing tests:**
  - `"a keyboard menu walk emits the expected feedback sequence"`: open a Menu with the keyboard, Down, Down, Enter → `Open, FocusMove, FocusMove, Activate, Close` (exact vector).
  - `"hover feedback for mouse, not touch, not disabled widgets"`.
  - `"toggle and step feedback"` (Checkbox, Switch, Slider by keyboard: one Step per key press).
  - `"back feedback on a screen pop and a dialog reject"`; `"open and close for push and pop"`.
  - `"error feedback on a rejected text edit"`.
  - `"focusChanged fires once with old and new, including to null"`; `"focusChanged is not emitted for an unchanged focus"`.
  - `"a feedback handler may destroy the widget"` (ASan-clean).
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement** with one internal `Context::emitFeedback(UiFeedback, Widget*)` helper.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'feedback|focus|menu|button|slider|toggle|switch|dialog|popup|screen_stack|text_field' --output-on-failure`. Expect PASS.
- [ ] **Step 5: Docs and commit.** `game-ui.md` "Sounds and feedback". Commit `feat(core): UiFeedback signal and Window::focusChanged`.

### Task 9: Popup auto-close waits for the last layout round (carried note)

**Files:**
- Modify: `src/core/context.cpp` (`layoutWindows` :824-890, the auto-close loop :866), `src/core/popup.cpp` (`markAutoClose` :763, :262-263, :364), `src/core/input.cpp` (:784-791), `include/widgetbox/context.hpp` (:1226-1234 docs), `include/widgetbox/popup.hpp` (:67-69 docs)
- Test: `tests/core/test_popup_autoclose_rounds.cpp` (new)

**Interfaces:**
- Produces: no API. Round 1 (and any round before the last) only marks; after the update's last layout round each marked popup, tooltip and `openNear` popup closes only if its anchor's `visibleBounds()` is still empty (or the anchor is hidden). An anchor destroyed still closes at once, as today. An `open()` before the check cancels the mark, as today.

- [ ] **Step 1: Write the failing tests:**
  - `"a popup whose anchor a resized handler brings back in round 2 stays open"`: a shell `resized` handler swaps to a layout where the anchor is visible again.
  - `"a popup whose anchor stays out of view still closes after the last round"`, with `closed` emitted once.
  - `"a tooltip and an openNear popup are rescued the same way"`.
  - `"an anchor destroyed during the update still closes at once"`.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement** by moving the auto-close drain after the last round of `layoutWindows`.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'popup|tooltip|menu|combo|dropdown|layout' --output-on-failure`. Expect PASS.
- [ ] **Step 5: Docs and commit.** Release note: a popup whose anchor comes back in the same update no longer closes. Remove the carried batch 9 note from the gap audit's "Carried into later batches" (mark it done). Commit `fix(popup): auto-close waits for the update's last layout round`.

### Task 10: Examples onto the timers

**Files:**
- Modify: `examples/dashboard/main.cpp` (:325, :380, :770-777), `examples/scene_editor/core/skin_panel.cpp` (:76-111), `examples/editor_shell/engine_api_service.hpp` (:51-71), `examples/editor_shell/main.cpp` (:684-690), `examples/code_ide/starfall_service.cpp` (:172-192), `examples/code_ide/main.cpp` (:754-773), and each example's header where the TimerId member lives

**Interfaces:**
- Consumes: Task 1's `wb::Timer` and `Context::addRepeatingTimer`.

- [ ] **Step 1:** Dashboard: the clock is one `wb::Timer` started with `startRepeating(1.0, ...)` reading the wall time for display only; no `SDL_GetTicksNS` re-arming, no manual cancel in the destructor.
- [ ] **Step 2:** The four debounces become a `wb::Timer` member with `restart()` (start once with the callback, restart on each change); the hand-written cancel/add pairs and destructor cleanup go.
- [ ] **Step 3:** code_ide's build output chain becomes a repeating `wb::Timer` stopped when the output is done.
- [ ] **Step 4: Run** each moved example's smoke test: `ctest --test-dir build-gcc -R 'dashboard|scene_editor|editor_shell|code_ide' --output-on-failure`. Expect PASS. Add a dashboard `--exit` check that the clock label changes after one second of updates, if none exists.
- [ ] **Step 5: Commit** `examples: move the debounces and clocks onto wb::Timer`.

### Task 11: Examples onto screens, overlays, text size, refresh and auto-close

**Files:**
- Modify: `examples/game_ui/core/game_ui.cpp` (:36-40 `useFixedTextSize`, :64, :161, :177-193 `leaveHud`/`syncModal`, :211-224 `syncStack`, :299-307 Loading→HUD, :350-401 pushes/pops), `examples/game_ui/core/game_ui.hpp`, `examples/game_ui/core/screens/pause_menu.hpp` (:8-10), `examples/game_ui/core/screens/lobby_screen.cpp` (:129-133), the game_ui smoke/test file
- Modify: `examples/hud_demo/main.cpp` (:372-383), `examples/hud_demo/hud.wbtheme` (:41)
- Modify: `examples/inventory/screen.cpp` (:135-136, :874-881)

**Interfaces:**
- Consumes: Tasks 2, 4, 5, 7, 8 and 9.

- [ ] **Step 1: game_ui.**
  - Delete `syncStack()` and every per-push `setTransition`: the stack keeps one default (Slide); the Pause screen is pushed with `pushWith<PauseMenu>(ScreenOptions{.coversBelow = false, .enter = kFade, .exit = kFade, .pauseBelow = true}, ...)`.
  - Loading → HUD is `replace`; `quitToMenu` keeps `popTo(main)` (now with no Loading under the HUD).
  - `useFixedTextSize` goes; the HUD root calls `setFixedTextSize(true)`; menus follow the system text size.
  - `leaveHud`/`syncModal` lose whatever existed only because the HUD was hidden under Pause.
  - The lobby's phone layout turns on pull-to-refresh, wired to the same refresh as its button, calling `endRefresh()` when the list is rebuilt.
  - Smoke checks: under Pause the HUD is visible and frozen (`effectiveTimeScale() == 0`) while the menu animates; Loading is gone from the stack after the HUD shows (depth check); a pull on the lobby emits one refresh; a keyboard walk of the main menu yields the expected `Context::feedback` sequence (FocusMove … Activate, Open for the pushed screen).
- [ ] **Step 2: hud_demo.** The pause overlay becomes a `Dialog`; its fade moves to the theme as a `Dialog` `on-disappear`; the hand show/hide code goes. Smoke check: after closing, `isOpen()` is false at once and the dialog is painted until the fade ends.
- [ ] **Step 3: inventory.** Delete the `win_.resized` connection; the compact layout is chosen from `shell_->resized` alone. Smoke check: with `--tooltip`, a resize across the compact breakpoint keeps the tooltip open.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'game_ui|hud_demo|inventory' --output-on-failure` and the full `ctest --test-dir build-gcc -j10`. Expect PASS.
- [ ] **Step 5: Docs.** Re-run the examples audit for this batch's gaps and record it in the gap audit ("Examples audit, re-run at the end of batch 9"), and mark gaps 22, 23, 24, 28, 29, 43, 48 done with their commits. **Commit** `examples: move game_ui, hud_demo and inventory onto batch 9`.
