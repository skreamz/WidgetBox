# Gap batch 1, widget basics: design

Date: 2026-12-20. Status: for the user's approval. Part of the v1.0 gap programme
(docs/superpowers/notes/2026-12-20-v1-gap-audit.md, items 1, 3, 5, 7, 8 and 12). The user decided
that every audit gap ships before 1.0, and that Claude makes the design calls for the user to
approve.

## Intent

These are the everyday things an app does to one widget that today need a theme tag, a subclass
or a hand-written helper. The examples wrote the same workaround widgets twice: Shell for
resizes, TickDriver for per-frame work, and tag-per-colour theme rules. Later batches build on
this one, through the resize signal, the style patch and the per-frame handler.

## Goals

1. **Style from code.** These go on `Widget`:
   - `Widget& setStylePatch(std::string_view part, WidgetStates states, std::optional<StylePatch> p)`
   - `Widget& setStylePatch(std::optional<StylePatch> p)` is a shorthand for part "", no states.
   - `Widget& clearStylePatches()`.

   They work like `setSkin`:
   - Entries are keyed by part and states.
   - An entry matches when `state().hasAll(states)`.
   - Entries apply in order of how many states they name; ties apply in the order they were first set.

   They apply after every theme rule and after the code skins, so they win over both. Animated values (`AnimProperty`) still apply on top.

   A change re-resolves at once, without a transition. It relayouts only when the patch sets a field that affects layout: padding, borderWidth, fontSize or fontFamily. Otherwise it repaints. This makes "make this one label red" or "colour this bar by rarity" one call.
2. **Resize signal.** `Signal<Size> resized` on `Widget`:
   - It is emitted when the widget's bounds size changes after a layout pass. That includes the first layout, when the size goes from 0 to its first size.
   - It is emitted outside arrange, through the existing after-layout step, so handlers may run user code.
   - Whatever a handler invalidates is laid out again in the same update, the after-layout second round.
   - The root's `resized` serves as the window's resize signal, in layout units. `Window::resized` (logical size) is added for hosts.
3. **Design-resolution scaling.**
   - `float wb::fitScale(Size available, Size design, ScaleFit fit)`, where `enum class ScaleFit { Contain, Cover, Width, Height }`, returns the user scale that fits a design size into the available size.
   - `AppOptions::designSize` (`std::optional<Size>`) and `AppOptions::designFit` (default Contain) make `wb::App` keep `Context::setUserScale(fitScale(window size, designSize, fit))` up to date as its window resizes.
   - It is only for the App's single main window. Multi-window apps call `fitScale` themselves.
4. **Per-frame handler without a subclass.**
   - `Widget& Widget::onTick(std::function<bool(float dt)> fn)` stores fn and calls `startTicking()`.
   - The base `tick(dt)` runs it with the same dt and rules as `tick`, and keeps ticking while it returns true.
   - An empty fn removes the handler. Destroying the widget ends it, so its lifetime is safe.
   - Subclasses that override `tick` are unchanged; the handler runs only through the base `tick`.
5. **Cursor and focusable without a subclass.**
   - `Widget& setCursor(std::optional<PlatformBackend::Cursor> c)` and `Widget& setFocusable(std::optional<bool> f)`. An engaged value wins over the virtual `cursor()` and `focusable()`; nullopt goes back to them.
   - The library asks through non-virtual `effectiveCursor()` and `isFocusable()` everywhere it asks today (about 29 `focusable()` call sites and 12 `cursor()` call sites in `src/`).
   - Taking focus away from the focused widget blurs it, as disabling does.
   - The Cursor enum gains `Wait`, `Progress`, `Crosshair`, `Grab` and `Grabbing`. Backends that lack one fall back to Arrow; Grab and Grabbing map to Hand where there is no closed hand.
6. **Hover signal.** `Signal<bool> hoverChanged` on `Widget`:
   - It fires when the hover enters (true) or leaves (false) this widget's subtree, with the same enter and leave rules as `hoverWithinChanged`.
   - It is emitted after the event dispatch that changed the hover, so it may run user code, in the same innermost-first order.
   - It is not emitted for widgets being destroyed.
7. **Tree queries** on `Widget`:
   - `template <class T = Widget> T* findChild(std::string_view tag = {}, bool recursive = true) const`. It returns the first match, depth-first in child order. A non-empty tag must equal `tag()`, and the cast is a `dynamic_cast`.
   - `template <class T = Widget> std::vector<T*> findChildren(std::string_view tag = {}, bool recursive = true) const`.
   - `bool isAncestorOf(const Widget& w) const`. It walks parents only, not popup anchors, and is false for itself.
   - `bool hasFocusWithin() const` and `bool hasHoverWithin() const`.

## Non-goals

- No theme-file syntax changes.
- No per-window userScale. Design scaling is Context-wide, applied for the App's main window.
- No new widget states.

## Anti-goals

- No change to existing apps' look or behaviour with none of these set. Subclass overrides of `cursor()`, `focusable()` and `tick()` keep working exactly.
- No user code run inside arrange, `hoverWithinChanged` or teardown.

## Approaches

- **Style from code:**
  - **Chosen:** a public patch list mirroring `setSkin`, one consistent idea.
  - Rejected: making the private `setStyleOverride` public. It covers four fields and is the animation system's slot.
  - Rejected: individual setters (`setBackground` and so on). Many methods, and every new style field would need another.
- **Resize:**
  - **Chosen:** a signal emitted from the after-layout step.
  - Rejected: a virtual `resized()`. That needs a subclass, the very thing we're removing.
- **Design scaling:**
  - **Chosen:** a pure helper, plus an App option.
  - Rejected: a per-window scale. It would touch every layout, input and paint conversion; deferred unless a multi-window need appears.

## Constraints

- **Toolchain:** C++26, with the repo's warnings, at the clang 20 / gcc 15 minimums. g++-15 and clang -Werror checks on changed files, and the project-memory traps (MSVC C4244, clang int-to-float, no C++26-only library calls, MinGW stringop on byte vectors).
- **Docs:** every new public member is documented; `docs/undocumented.txt` must not grow; README and the relevant guides are updated.
- **Tests:** doctest for each goal, covering the edge cases listed in the plan's Review Focus.
- **Examples:** media_player's and inventory's Shell and TickDriver, and the dashboard's and inventory's tag-per-colour rules, move to the new API. That proves the API in real code; their smoke tests must stay green.

## Left to the builder

- Storage for the patches: beside the code skins, in the visual block.
- How `resized` tracks the last emitted size: a per-widget field, set only when connected or always.
- Exact SDL cursor mapping per backend.
