# Gap batch 1, widget basics: implementation plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Style patches from code, a resize signal, design-resolution scaling, a per-frame handler, cursor and focusable setters, a hover signal, and tree queries, all on `wb::Widget` or beside it.

**Architecture:** Each feature extends existing machinery:
- the style patches go through the same re-resolve path as `setSkin`;
- `resized` and `hoverChanged` are emitted from the after-layout and post-dispatch steps;
- `onTick` sits on top of `startTicking`;
- the setters are read through non-virtual wrappers.

**Tech Stack:** C++26, doctest, CMake/Ninja (`build-gcc`, `build-clang`).

**Spec:** docs/superpowers/specs/2026-12-20-gaps-b1-widget-basics-design.md

## Global Constraints

- **Additive only:** with nothing set, apps look and behave exactly as before. Subclass overrides of `cursor()`, `focusable()` and `tick()` keep working.
- **No user code** inside arrange, `hoverWithinChanged`, `focusChanged` or teardown.
- **Docs:** a `///` comment on every new public member. `docs/undocumented.txt` must not grow; check with the `widgetbox_docs_check` target. README sections that describe these areas are updated.
- **Portability:** clean gcc 16 build. `/usr/bin/g++-15 -fsyntax-only` and local clang `-Werror` on changed .cpp files:
  - for g++-15, take the commands from `ninja -C build-gcc -t commands <target>`, swap the compiler, and drop -fmodule*, -fdeps*, -MD/-MF/-MT and -o;
  - for clang, take only the `clang++ -c` lines from `ninja -C build-clang -t commands <target>`, drop -MD/-MT/-MF and `@…modmap`, set `-o /dev/null`, and run them from inside build-clang.
- **Code traps:**
  - float literals and `static_cast<float>` wherever ints meet floats;
  - no heterogeneous `map::at`;
  - no `std::set` or `<=>` on byte vectors;
  - no `%zu` in SDL_Log;
  - no range-for over a member of a temporary.
- **Tests:**
  - Use the full ctest, and grep for "runtime error"; expect none.
  - Check the build output before trusting ctest.
  - `vkgpu: rebinding an external every frame…` can flake under load; if it is the only failure, re-run it alone.
- **Commits:**
  - The trailer is exactly:
    ```
    Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>
    Claude-Session: https://claude.ai/code/session_01QXvxqez1FtzKfVmTS4kZNE
    ```
  - Stage files by name. Never push, merge or force.

## Review Focus

1. **A style patch that changes fontSize or padding** must relayout, and one that changes only colour must not: count layouts. Covered by Task 1, `"a layout-field patch relayouts, a colour patch only repaints"`.
2. **A resized handler that changes layout** (adds or hides a child) settles in the same update, without an infinite loop: the second round's requests wait. Covered by Task 2, `"resized handler that relayouts settles in one update"`.
3. **Taking focus away from the focused widget.** `setFocusable(false)` on the focused widget blurs it, and Tab skips it. Covered by Task 5, `"setFocusable(false) blurs and skips"`.
4. **A hoverChanged handler that removes the hovered widget** must not crash. Removal is deferred, and the widget being destroyed is not signalled. Covered by Task 6, `"hoverChanged handler removing the widget"`.
5. **An onTick handler that destroys its own widget.** Ticking stops; nothing runs after destruction. Covered by Task 4, `"onTick handler destroying its widget"`.

---

### Task 1: Style patches from code

**Files:** `include/widgetbox/widget.hpp`; `src/core/widget_visual.cpp`, or wherever `setSkin` and `resolveSlot` live (find them with grep); tests in `tests/core/test_widget_style_patch.cpp`, a new file registered the way the other core tests are (check `tests/CMakeLists.txt`).

**Interfaces:**
```cpp
Widget& setStylePatch(std::string_view part, WidgetStates states, std::optional<StylePatch> p);
Widget& setStylePatch(std::optional<StylePatch> p);   // part "", no states
Widget& clearStylePatches();
```

- [ ] **Step 1: write the failing tests.**
  - `"a style patch overrides the theme's background"`: Label, `setStylePatch(StylePatch{.background = red})`, update; `style().background == red`.
  - `"patches apply after code skins"`: a skin and a patch that both set skinTint; the patch's value wins.
  - `"a state patch applies only in that state"`: a patch for Hovered sets foreground; after a hover, it applies; after the leave, the theme's value is back.
  - `"a part patch styles the part"`: a Checkbox's mark part, patched markTint, shows in `partStyle`. Use the existing part-style accessor; grep for how the skin tests read parts.
  - `"nullopt removes a patch, clearStylePatches removes all"`.
  - `"a layout-field patch relayouts, a colour patch only repaints"`: a fontSize patch changes `measure`; a background patch leaves the layout pass count unchanged. Use whatever layout counter the existing tests use; grep the tests for `layoutCount` or `measureCount`.
  - `"animated values still apply over a patch"`: animate the background; it overrides the patch while it runs.
- [ ] **Step 2: build and see the tests fail to compile.**
- [ ] **Step 3: implement.**
  - Storage goes beside the code skins.
  - In `resolveSlot`, apply the matching patches after the skins, in the same ordering rule: more states first, then the order first set.
  - The setter re-resolves without a transition, as `skinsChanged()` does. It also calls `invalidateLayout()` if any of padding, borderWidth, fontSize or fontFamily is set in the old or new patch.
  - Document it beside `setSkin`.
- [ ] **Step 4: run the tests.** All pass, and the existing skin and theme tests are unchanged.
- [ ] **Step 5: portability and docs checks, then commit** `feat(core): style patches from code (Widget::setStylePatch)`.

### Task 2: The resized signal

**Files:** `widget.hpp`, `context.hpp` (Window); the layout pass and after-layout code in `src/core/` (grep for `requestAfterLayout`); tests in `tests/core/test_widget_resized.cpp`.

**Interfaces:**
- `Signal<Size> resized;` on Widget: the new bounds size, in layout units.
- `Signal<Size> resized;` on Window: the new logical `size()`, emitted from `Window::resize` when the size changes.

- [ ] **Step 1: write the failing tests.**
  - `"resized fires on the first layout and on a size change, not on a move"`.
  - `"no resized when the size is unchanged"`.
  - `"the root's resized follows the window"`: `win.resize`, then update, gives the root's resized with the layout size.
  - `"resized handler that relayouts settles in one update"`: the handler hides a child at width < 500. After a resize to 400 and one update, the child is hidden and its sibling's bounds reflect that. A second update emits nothing new.
  - `"Window::resized fires with the logical size"`.
- [ ] **Step 2: see them fail.**
- [ ] **Step 3: implement.**
  - After a layout pass, a widget whose bounds size differs from its last emitted size, and whose `resized` has connections, is queued. This avoids work for widgets nobody listens to; keep an always-correct last size or a lazy one, as the builder chooses.
  - The queue is emitted in the after-layout step, in tree order, parents first.
  - Handlers' invalidations go through the existing second layout round.
  - A widget connected after its first layout gets its next change, not a replay. Document that.
- [ ] **Step 4: run the tests and the full suite.**
- [ ] **Step 5: checks, then commit** `feat(core): Widget::resized and Window::resized signals`.

### Task 3: Design-resolution scaling

**Files:** a new `include/widgetbox/scale_fit.hpp`, or add to `scale_preset.hpp`; `src/core/…`; `include/widgetbox/app.hpp` and `src/sdl3/app.cpp`, or wherever `wb::App` lives; tests in `tests/core/test_scale_fit.cpp` plus an App headless test beside the existing App tests.

**Interfaces:**
- `enum class ScaleFit { Contain, Cover, Width, Height };`
- `float fitScale(Size available, Size design, ScaleFit fit);`
- `AppOptions::designSize` (`std::optional<Size>`) and `AppOptions::designFit` (default `ScaleFit::Contain`).

- [ ] **Step 1: write the failing tests.**
  - `fitScale({1920,1080},{1280,720},Contain) == 1.5`
  - `fitScale({1000,1000},{1280,720},Contain) == 1000/1280.f`
  - `Cover` takes the max of the axis ratios.
  - `Width` uses w only; `Height` uses h only.
  - A zero, negative or non-finite design or available size gives 1.
  - App headless: with `designSize = {1280,720}` and a 1920×1080 window, `userScale() == 1.5` (within 1e-4). After resizing to 1280×720, it is 1.
- [ ] **Step 2: see them fail.**
- [ ] **Step 3: implement.**
  - The App recomputes on the main window's `Window::resized` (Task 2) and once at start.
  - It multiplies with nothing: it sets the host user scale, and a scale preset still multiplies in as today.
- [ ] **Step 4: run the tests.**
- [ ] **Step 5: checks, then commit** `feat(core): fitScale and AppOptions::designSize`.

### Task 4: The per-frame handler

**Files:** `widget.hpp`, the widget animation code (grep for `startTicking`); tests in `tests/core/test_widget_on_tick.cpp`.

**Interface:** `Widget& onTick(std::function<bool(float dt)> fn);`. An empty fn removes the handler.

- [ ] **Step 1: write the failing tests.**
  - `"onTick runs each update with dt until it returns false"`.
  - `"dt is scaled by the animator time scale and none runs at time scale 0"`.
  - `"an empty function stops it"`.
  - `"a subclass tick override still runs and the handler is not called"`.
  - `"onTick handler destroying its widget"`: the handler calls `remove()` on its own widget. There is no crash and no later call; run under the sanitizer build if available.
  - `"onTick before the widget is in a window starts when it is added"`. If startTicking does nothing outside a window, onTick must start it on window attach. Check `windowChanged`.
- [ ] **Step 2: see them fail.**
- [ ] **Step 3: implement.** The base `tick()` calls the handler if set. If startTicking is a no-op outside a window, `windowChanged` re-starts it when a handler is set.
- [ ] **Step 4: run the tests.**
- [ ] **Step 5: checks, then commit** `feat(core): Widget::onTick per-frame handler`.

### Task 5: Cursor and focusable setters, and more cursor shapes

**Files:** `widget.hpp`, `backend.hpp` (the Cursor enum); every call site of `focusable()` and `cursor()` in `src/`, about 29 and 12 (grep); the SDL3 backend's cursor mapping (grep `ResizeNESW` in `src/sdl3`); tests in `tests/core/test_widget_cursor_focus.cpp`.

**Interfaces:**
```cpp
Widget& setCursor(std::optional<PlatformBackend::Cursor> c);
Widget& setFocusable(std::optional<bool> f);
PlatformBackend::Cursor effectiveCursor() const;   // override, else cursor()
bool isFocusable() const;                          // override, else focusable()
```
The enum gains `Wait, Progress, Crosshair, Grab, Grabbing`, appended after `ResizeNESW`.

- [ ] **Step 1: write the failing tests.**
  - `"setCursor wins over cursor() and nullopt restores it"`: the window's platform cursor, through the test backend's last set cursor (grep how the existing cursor tests read it), shows Hand over a Label after `setCursor(Hand)`.
  - `"setCursor on the hovered widget updates the cursor at once"`.
  - `"setFocusable(true) makes a Label a Tab stop"`.
  - `"setFocusable(false) blurs and skips"`: a focused Button gets `setFocusable(false)`; it is blurred, Tab skips it, and a click no longer focuses it.
  - `"a subclass focusable() override still applies with no setter"`.
- [ ] **Step 2: see them fail.**
- [ ] **Step 3: implement.**
  - Replace the library's calls with the wrappers; the virtuals stay.
  - setCursor on the cursor owner calls the existing cursor refresh (around `widget.hpp:765`).
  - `setFocusable(false)` on the focused widget blurs it the same way disabling does.
  - In the SDL mapping: Wait to SDL_SYSTEM_CURSOR_WAIT, Progress to PROGRESS, Crosshair to CROSSHAIR, Grab to POINTER (no SDL open hand) and Grabbing to MOVE. Document that.
  - Other backends (Android, iOS, embedded) fall back to Arrow.
- [ ] **Step 4: run the tests and the full suite.**
- [ ] **Step 5: checks, then commit** `feat(core): Widget::setCursor and setFocusable; more cursor shapes`.

### Task 6: The hover signal

**Files:** `widget.hpp`, the window's hover update (grep `hoverWithinChanged` in `src/core`); tests in `tests/core/test_widget_hover_signal.cpp`.

**Interface:** `Signal<bool> hoverChanged;`. True when the hover enters the subtree, false when it leaves.

- [ ] **Step 1: write the failing tests.**
  - `"hoverChanged fires true on enter and false on leave"`: on a card with a child, moving between the card and the child fires nothing.
  - `"order is innermost first, leaves before enters"`.
  - `"no signal for a widget being destroyed"`.
  - `"hoverChanged handler removing the widget"`: the handler calls `remove()`; no crash; it can be run under ASan.
  - `"setVisible(false) on the hovered widget's parent fires false"`.
- [ ] **Step 2: see them fail.**
- [ ] **Step 3: implement.**
  - Where `hoverWithinChanged` is called, also record (widget, inside) pairs, held weakly: check each is still alive at emission time, using the codebase's existing liveness guard (grep for how deferred signals check `dying`).
  - Emit them after the dispatch or update step that changed the hover, inside a dispatch scope.
- [ ] **Step 4: run the tests.**
- [ ] **Step 5: checks, then commit** `feat(core): Widget::hoverChanged signal`.

### Task 7: Tree queries

**Files:** `widget.hpp`, plus a small .cpp for the non-templates; tests in `tests/core/test_widget_queries.cpp`.

**Interfaces:**
```cpp
template <class T = Widget> T* findChild(std::string_view tag = {}, bool recursive = true) const;
template <class T = Widget> std::vector<T*> findChildren(std::string_view tag = {}, bool recursive = true) const;
bool isAncestorOf(const Widget& w) const;
bool hasFocusWithin() const;
bool hasHoverWithin() const;
```
The finds return non-const `T*`, as `children()` gives non-const access today; check its signature and match it.

- [ ] **Step 1: write the failing tests.** These cover:
  - depth-first child order;
  - the tag filter;
  - non-recursive mode;
  - the type filter (a Button inside Columns);
  - `findChildren` order and count;
  - `isAncestorOf`: false for itself, false for a popup's anchor relation, true for a grandparent;
  - `hasFocusWithin` and `hasHoverWithin` following focus and hover;
  - widgets pending removal are skipped by find.
- [ ] **Step 2: see them fail.**
- [ ] **Step 3: implement.**
- [ ] **Step 4: run the tests.**
- [ ] **Step 5: checks, then commit** `feat(core): Widget tree queries`.

### Task 8: Move the examples to the new API, and update the docs

**Files:**
- `examples/media_player/widgets.hpp` and `examples/inventory/widgets.hpp`: Shell goes to `resized`, TickDriver to `onTick`, and inventory's hover bounce to `hoverChanged`.
- The dashboard's `goal-N` rules and the inventory's `tip-<rarity>` rules go to `setStylePatch`, where that simplifies them.
- Examples with hand-written `dynamic_cast` walks, where `findChild` reads better. Keep this light; only clear wins.
- README.md (the Widget and API sections) and `docs/guides/` pages that describe these areas.

- [ ] **Step 1: make the changes.** The examples' smoke tests keep passing unchanged, which proves the behaviour is equivalent.
- [ ] **Step 2: full build and full ctest.** All pass, with no "runtime error".
- [ ] **Step 3: run g++-15 and clang -Werror on the changed example files, and the docs check.**
- [ ] **Step 4: commit** `refactor(examples): use the batch 1 widget API; docs`.
