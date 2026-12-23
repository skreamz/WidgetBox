# Gap batch 9, screens and overlays: design

Date: 2026-12-23. Status: for the user's approval. Part of the v1.0 gap programme
(docs/superpowers/notes/2026-12-20-v1-gap-audit.md): gaps 22, 23, 24, 28, 29, 43 and 48, the
carried popup auto-close note, and the "smaller note" that the system text-size opt-out is per
Context, not per subtree. The user decided that every audit gap ships before 1.0, and that Claude
makes the design calls for the user to approve.

## Intent

This batch is about how an app moves between screens and overlays, and the clocks underneath:
pausing a game over its HUD, a dialog that fades out instead of vanishing, a loading screen that
gives way to the HUD, timers that repeat or debounce, smooth scrolling, and a hook for UI
sounds. The examples carry the workarounds today. game_ui resets its stack transition every
frame and keeps Loading under the HUD. Four examples hand-write debounces. The dashboard re-arms
a one-shot timer against SDL's clock. hud_demo builds its pause overlay from a plain Panel so it
can fade out.

## Approaches

- **Build on what exists (chosen).** Exit animations reuse the widget ghost exits that
  `on-disappear` already drives. Screen and subtree clocks reuse the Animator's time scale.
  Timers reuse `addTimer`. Feedback follows the shape of the haptics hook. Every addition stays
  small, and no existing behaviour changes unless an app or theme opts in.
- **A new overlay manager** that owns popups, dialogs, toasts and screens with one animation and
  input model. It would be cleaner on paper, but it would rewrite working, tested code across
  five widgets just before 1.0, and break the API freeze's spirit.
- **Leave it to themes and apps.** That is today's state, and the examples show what it costs.

## Goals and decisions

### 1. Timers (gap 43)

- `wb::Timer` is an RAII timer object on a Context. It cancels itself in its destructor and is
  move-only.
  - `Timer(Context&)`, then `start(double seconds, std::function<void()> fn)` for a one-shot and
    `startRepeating(double interval, std::function<void()> fn)`.
  - `restart()` starts the same timer again from now with its last delay and callback: this is
    the debounce.
  - `stop()`, `active()` and `remaining()` (seconds, or 0 when stopped).
- `Context::addRepeatingTimer(double interval, fn) -> TimerId`, cancelled with `cancelTimer`.
- A repeating timer is drift-free: each due time is the last due time plus the interval, not
  "now plus the interval". After a large dt it fires once and skips the periods it missed, as
  one-shot re-adds already do. An interval that is not positive and finite returns Invalid.
- Timers run on the app clock, `Context::time()` (unscaled). A paused subtree (goal 5) does not
  pause them; per-frame work that should pause uses `onTick`, which goal 5 scales.
- The dashboard's clock moves to a repeating timer, and the four debounces and code_ide's
  hand-chained build output move to `wb::Timer`.

### 2. Font scale changes (gap 48) and a per-subtree text-size opt-out (smaller note)

- `Signal<> Context::fontFactorChanged` is emitted once in the next update after
  `fontFactor()` changes, whatever changed it: a scale preset, the system text scale, or
  `setTextScaleSettings`. Today `setTextScaleSettings` emits nothing.
- The same change runs `Widget::themeChanged()` on every widget, as a theme change does, so a
  custom widget's font-dependent cache is told. This is what gap 44's hook was documented to
  cover.
- `Widget& setFixedTextSize(bool)` exempts a subtree from the user's text-size setting: it
  keeps the scale preset's font scale but ignores the system and app text scale. It is inherited,
  and `fixedTextSize()` reports the effective value. This is for a HUD whose layout is tuned to
  fixed sizes while its menus follow the system. game_ui's whole-Context opt-out moves onto its
  HUD subtree.

### 3. Exit animations for popups, dialogs, menus, toasts and tooltips (gap 22)

- When the theme gives a Popup, Dialog, Menu, Toast or Tooltip surface an `on-disappear`
  animation, closing plays it as a ghost through the existing exit system, capped by
  `Animator::kMaxExitSeconds`. A dialog's scrim fades with it. With no such animation, closing
  is immediate, as today. The built-in themes don't add one, so existing apps look the same.
- Closing takes effect at once in everything but the picture:
  - `isOpen()` turns false;
  - the surface takes no more input and no hit tests;
  - focus returns where it was;
  - `closed` (and accept or reject) emits.
  So an app's logic never waits on an animation.
- Opening again during the exit drops the ghost and opens fresh. Reduced motion skips exits, as
  it does for widgets.
- hud_demo's pause overlay becomes a Dialog with an exit fade in its theme.

### 4. ScreenStack (gap 23)

- `ScreenOptions` holds, per screen:
  - `bool coversBelow = true`;
  - `std::optional<ScreenTransition> enter` and `exit`, used when it is pushed and when it
    leaves, instead of the stack-wide transition;
  - `bool pauseBelow = false`.
- `pushWith<T>(ScreenOptions, args...)` and `push(Widget&, ScreenOptions)` take the options.
  `push<T>(args...)` keeps working, with default options.
- `replace<T>(...)`, `replaceWith<T>(ScreenOptions, ...)` and `replace(Widget&, ScreenOptions)`
  pop the top screen and push a new one with one transition: the new screen's enter.
  Loading → HUD becomes a replace.
- `pop()` uses the leaving screen's `exit`, else the stack's transition.
- **A screen with `coversBelow = false` is translucent.** The screens below it, down to and
  including the first one that covers, stay laid out and painted. They take no input, and focus
  and back stay on the top screen. With `pauseBelow`, those screens' time scale is 0 while it is
  on top (goal 5), so the HUD under Pause freezes while the menu animates.
- `ScreenTransition` gets `SlideFrom from = SlideFrom::Right`, with Left, Top and Bottom.
- game_ui drops `syncStack()` and its per-push `setTransition` calls, replaces Loading with the
  HUD, and shows the HUD frozen under a translucent Pause.

### 5. Per-subtree time scale (gap 29)

- `Widget& setTimeScale(float)` (default 1; NaN or negative counts as 0) and
  `effectiveTimeScale()`, the product up the tree times the Animator's global scale.
- It scales a subtree's ticks and `onTick` dt, its animation instances, theme transitions, exits
  and the transient layer under it. 0 freezes them. Timers are not scaled (goal 1).
- `timeUntilNextTimer` accounts for frozen subtrees, as it does for the global scale today.

### 6. Animated scrolling and pull-to-refresh (gap 28)

- `ScrollAnimation{float seconds = 0.25f; Easing ease = Ease::OutCubic}`.
- `ScrollArea& scrollTo(Point offset, ScrollAnimation)` animates to an offset, clamped again
  each frame if the content changes.
- `ScrollArea& setSmoothScrolling(bool)` (default off). When on, every programmatic reveal
  animates: `scrollToChild`, `scrollIntoView`, `revealPosition` and `scrollToIndex`. So do
  keyboard Page Up and Down, Home and End. Small reveals, such as caret moves, stay instant.
- Under reduced motion the jump is instant. A user wheel, drag or fling stops the animation. A
  new reveal retargets it. `scrolled` emits on every frame of the motion.
- **Pull-to-refresh:**
  - `ScrollArea& setPullToRefresh(bool)` (default off) and `Signal<> refreshRequested`;
  - `refreshing()` and `endRefresh()`.
  - Pulling the top past `kRefreshPull` (64 layout units) and letting go emits once, holds a
    themed "refresh" indicator (a spinner part) open until `endRefresh()`, then springs back.
  - It works with overscroll Off too; there the pull follows the finger with no spring.
  - It is an accessibility action, "refresh", so it is not touch-only.
- game_ui's lobby gets pull-to-refresh on its phone layout.

### 7. Feedback hooks and global focus and activation signals (gap 24)

- `enum class UiFeedback { Hover, Activate, Toggle, Step, FocusMove, Back, Open, Close, Error }`.
- `Signal<UiFeedback, Widget*> Context::feedback` is emitted by the toolkit, at these moments:
  - **Hover:** the pointer enters an enabled activatable widget.
  - **Activate:** a button, menu item or list activation.
  - **Toggle:** a check, switch or radio.
  - **Step:** a slider, spin or stepper changes by one step.
  - **FocusMove:** keyboard or gamepad focus moves; not pointer focus.
  - **Back.**
  - **Open and Close:** a popup, dialog, menu or screen.
  - **Error:** a refused edit (TextField `rejected`) or an invalid commit.

  It follows the haptics hook's shape, but as a signal, so an app plays its own sounds with no
  backend class. It is emitted outside layout and paint, so handlers may run user code.
- `Signal<Widget* old, Widget* now> Window::focusChanged`, emitted once per focus change.
- game_ui plays nothing (it has no audio), but its test checks the sequence of feedback for a
  menu walk.

### 8. Popup auto-close waits for the last layout round (carried note)

- Today round 1 of a layout closes a popup whose anchor left the view before a `resized` handler
  can put the anchor back in round 2. From now on, round 1 only marks such popups. After the
  update's last layout round each mark is checked again, and a popup closes only if its anchor
  is still out of view. Tooltips and `openNear` popups follow the same rule.
- inventory drops the `Window::resized` workaround and chooses its compact layout from its
  shell's `resized` signal alone.

## Gaps found by this survey, for a new batch

The survey for this batch found open audit items that no batch covers. They are item-view and
layout work, not screens:
- gap 11, ListModel `rowsMoved`;
- gap 27, inline cell editing in list, table and tree;
- gap 33, variable row heights;
- two smaller notes: Row and Column main-axis alignment (the examples use about 30 Spacers),
  and a stable `TableColumn` id.

I propose a batch 9b, "item views and layout leftovers", straight after this one, so that the
batch numbers stay as the user knows them. It gets its own design for approval. The audit's
other smaller note, a `PropertyDesc` setter that can refuse, was done in batch 7.

## Non-goals

- Exit animations in the built-in themes (the capability is opt-in; changing every app's look
  just before 1.0 is a separate call).
- An audio backend or bundled sounds.
- Wall-clock timers (the app clock is real elapsed time; timers that must survive a suspend use
  the platform).
- Momentum or physics for code-driven scrolling beyond the ease curve.

## Compatibility

Everything is additive, apart from these behaviour changes, which go in the release notes:
- a popup whose anchor leaves the view and comes back within one update no longer closes;
- `Widget::themeChanged()` also runs on font scale changes;
- screens below a translucent screen keep being laid out and painted.

## Testing

Each goal gets doctest coverage in tests/core, including:
- repeating-timer drift and a large dt;
- `Timer` restart and its destructor;
- the signal and hook on all three font paths;
- `setFixedTextSize` inheritance;
- close-time state during an exit, a re-open mid-exit, and reduced motion;
- push, replace and pop transitions; input and focus under a translucent screen; `pauseBelow`;
- subtree time scale on ticks, instances and transients;
- smooth scroll retarget, cancel and reduced motion; the pull-to-refresh threshold, signal,
  `endRefresh` and its accessibility action;
- the feedback sequence for a keyboard menu walk; `focusChanged`;
- the round-2 rescue of a popup.

The moved examples keep their smoke tests, plus a check per change: game_ui's HUD visible and
frozen under Pause, its lobby refresh, the dashboard clock, and inventory's resize with an open
tooltip.

## Left to the builder

Internal structure; the exact theme part names for the refresh indicator (following the existing
ScrollArea part naming); and where feedback is emitted inside each widget, as long as each
moment in goal 7 emits exactly once.
