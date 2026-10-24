# WidgetBox Layer 2b-1: Virtualized Views (scrolling, models, selection, list, tree) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** The virtualization core of the data views and its first two views: a `ListView` and a `TreeView` that stay smooth at 100k rows, with incremental models, multi-selection, keyboard and gamepad navigation, double-click activation, context menus at the current row, keyboard scrolling of plain scroll areas and kinetic touch scrolling. The table, thumbnail grid and drag and drop follow in **2b-2** (`2026-10-24-layer2b2-table-grid-dnd.md`), which builds on everything here.

**Architecture:**
- **Scrolling:** `ScrollArea` gains protected content hooks (measure, place, translate-or-replace on scroll), keyboard scrolling when it is the focus (a focusable viewport), and kinetic flings after a touch pan. Pointer events gain a platform click count and modifiers.
- **Layout:** `Context::layoutWindows` runs a second layout round for windows that `afterLayout()` hooks invalidated, so a view binds rows (user code, never inside `arrange`) and shows them in the same update.
- **Models:** `ListModel` and `TreeModel` are host objects held by `std::shared_ptr`, with incremental change signals; `StringListModel` and `TreeStore` are ready-made. Rows are identified by an `ItemKey` (the model row for lists, the host's id for trees); `ItemSelection` stores keys as ranges.
- **Views:** `ItemView` (a `ScrollArea`) materialises only the visible rows as pooled `ViewItem` widgets, rebinding them as they scroll, with an optional `ItemDelegate` for custom row content. `ListView` and `TreeView` (flattened expanded nodes) derive from it.

**Tech Stack:** C++26 mode (common subset), CMake 4.4, Ninja, doctest 2.4.12, SDL 3.4.18. Compilers: GCC 16.2, Clang 23, NDK r30.

**Spec:** `docs/superpowers/specs/2026-10-24-layer2-editor-kit-design.md` (§2 goal 5, §6 "2b", §7, §8, §9 "data model shape"), under `docs/superpowers/specs/2026-10-21-widgetbox-design.md` (still binding: §6.4 callbacks and lifetime, §6.5 layout, §6.7 theming, §8 quality bar). Scope inputs: the items marked 2b in `docs/superpowers/notes/2026-10-21-layer1a-followups.md` (disposition table at the end). **Depends on** 2a-1 and 2a-2 (merged on `main`); their Decisions and Global Constraints apply here unchanged.

## Global Constraints

- Everything in 2a-1's Global Constraints, verbatim: the C++26 subset and the iOS 15 bans (no `std::filesystem`, `std::format`, float `from_chars`/`to_chars`, `atomic::wait`, `barrier`/`latch`, `expected`), MIT and no new dependency, no OS calls in core, ASCII public headers (non-ASCII text in `.cpp` files as `\u` escapes), `-Wall -Wextra -Wpedantic -Werror`, unnamed unused parameters in header defaults, single-threaded UI with safe removal from any handler, doctest with no `;` in test names, `RESOURCE_LOCK gpu` for GPU tests, layout units, counted (not timed) performance tests.
- **Android:** device steps run only through `cmake -DJOB=android -P tools/ci/run.cmake` or `tools/mobile/android_smoke.sh` (their own emulator on port 5580). Never run a bare `adb`, never touch emulator-5554, emulator-5556 or device 3B15AB00E3K00000. Never push.
- **Theme rules:** every task that adds built-in rules adds them, in the same task, to `src/core/themes_builtin.cpp` (in `addRules`), to `examples/theme_switcher/themes/widgets.wbtheme` (same order, tokens as `$name`) and every new (type, tag, part) triple to `kBuiltinTriples` in `tests/core/test_theme_file_examples.cpp`. Below, `highlight` is `alpha(primary, 0x33)` (`alpha($primary, 20%)`), `selected` is `alpha(primary, 0x66)` (`alpha($primary, 40%)`) and `inactive` is `alpha(textMuted, 0x33)` (`alpha($text-muted, 20%)`).
- New widgets follow Layer 1 and 2a patterns: parts for composite looks, `ScopedConnection` members for every cross-object link, `holdsCapture()` before acting on a release, `focusChanged()`/`hoverWithinChanged()` for internal bookkeeping, timers cancelled on hide and in the destructor, `inkBounds()` for anything drawn outside bounds.
- **Layout rule (2a-1 Task 2):** every new container places children with `measureCached`/`arrangeCached`. **`arrange` and `measure` run no user code:** a view never calls a model, a delegate or a signal from them; it reads counts and state it cached from model signals and binds rows from `afterLayout()` or event handlers. Signals are emitted from handlers or `afterLayout()`.
- **Fluent helpers (Task 1 rule):** every public `Signal` a widget class declares has a helper `T& onName(std::function<...>)` that connects and returns `*this` as the declaring class; built-in subclasses re-declare inherited helpers returning their own type (as with `setTooltip`). Existing verb-form names stay (`onClick`, `onToggle`, `onChange`, `onSubmit`, `onTriggered`).
- **Target:** all of 2b-1 lives in `widgetbox::core` (no new target, install component or test executable), as all of 2a did: core routing calls the views' context-menu hook, and the views use core's uninstalled helpers (`detail::measureText`/`paintText`, `layout_detail.hpp`). `widgetbox::editor` stays reserved for the 2c/2d preflight.
- Builds: `build` (GCC, SDL3 off), `build-clang` (Clang, SDL3, examples), `build-text-asan` (ASan), `build-asan-sdl3` (ASan with SDL3). No CMakePresets. ASan runs select tests by source file with the `=` form, `build-text-asan/tests/widgetbox_core_tests -sf="*test_a.cpp,*test_b.cpp"` (the space form `-sf "..."` silently runs nothing), or run `ctest --test-dir build-text-asan -R widgetbox_core_all`.

## Review Focus

1. **A model changes while the view is laid out or mid-gesture** (rows removed under the hovered, pressed, current or focused row; a reset from a bind or activated handler). No dangling item, the selection and current row follow the change, the pool stays bounded. Tests: Task 7, "removing rows parks their items and the pool stays bounded" and "a bind that removes the view is safe"; Task 8, "rows removed under the current row move current to the next row"; Task 9, "removing an item removes its visible subtree and its selection".
2. **Keyboard focus inside recycled rows.** A row whose content holds focus (a text field in a delegate) is never rebound to another row while it has focus. Test: Task 7, "a focused delegate content is not recycled while focused".
3. **The first frame and a resize.** Rows show in the same update that first lays the view out, after a resize and after `setScrollOffset`, with no blank frame. Tests: Task 5, "a widget invalidated from afterLayout is laid out again in the same update"; Task 7, "rows show in the first update" and "a taller window shows the new rows in the same update".
4. **Touch on a phone.** A tap selects on release, a pan never selects, a fast swipe flings and a tap stops the fling. Tests: Task 4, "a touch Down stops a fling"; Task 8, "a touch tap selects on release and a pan selects nothing".
5. **Huge models.** 100 000 rows and a 50 000-child tree node cost model calls proportional to the visible rows per scroll, and O(children) to expand. Tests: Task 7, "scrolling one row binds one row"; Task 9, "a 100000-item tree expands with O(children) model calls and scrolls binding only visible rows".

---

## Decisions

- **Staging.** Design §6 lists 2b as one stage (virtualization, tree, table, grid, drag and drop); like 2a it is too large for one plan. 2b-1 (10 tasks) is the scrolling substrate, models, selection and the list and tree, usable on its own (a hierarchy and a long list). 2b-2 (7 tasks) adds the table, the thumbnail grid and drag and drop. The `data_views` example starts here (Task 10) and grows in 2b-2.
- **Rows are pooled widgets.** Only the visible rows (plus 2 on each side, `ItemView::kOverscan`) exist as `ViewItem` widgets; scrolling rebinds them to other rows. A parked item (no row) is hidden, so Tab, spatial navigation and hit-testing never reach its content; parking and unparking happen only in `afterLayout()` or handlers (P11). So any row content is possible (a delegate builds widgets once per pooled item and fills them per row), rows are themed like any widget, and hover, hit-testing and clipping are the core's. Rows have one height per view (`setRowHeight`, else derived from the row style); variable row heights are out of scope (recorded).
- **No user code in arrange.** A view caches its row count from model signals; `measure` and `arrange` only place bound items. Rows that need binding are bound in `afterLayout()` (user code: the model and the delegate), which invalidates the view; `Context::layoutWindows` then runs **a second layout round** for every window that, after the first round's hooks, is layout-dirty or has pending `afterLayout()` requests: layout if dirty (only the dirty path re-lays out, through the caches), auto-close, then the pending hooks (requested by round-1 hooks or round-2 arranges). Requests made by round-2 hooks wait for the next update (P8). Two rounds bound the work per update.
- **Scroll offset changes re-place rows.** An `ItemView` returns false from the new `ScrollArea::translatesOnScroll()`, so a scroll places the bound rows at once (no user code) and binds missing ones through the rule above.
- **Models** (design §9 leaves the shape to the builder): abstract `ListModel` and `TreeModel` classes the host derives from, held by `std::shared_ptr` (a view keeps its model alive), with change signals emitted by the model after it changed: rows inserted, removed, changed and reset for lists; children inserted, removed, item changed and reset for trees. Ready-made `StringListModel` and `TreeStore` cover simple cases and the tests. A model may be shared by several views.
- **Keys and selection.** `ItemKey` (`std::uint64_t`) names a row: the model row for list models (keys shift on insert and remove), the host's stable id for trees (`kRootItem` = 0 is the invisible root, never a real item). `ItemSelection` keeps keys as sorted, disjoint, inclusive ranges, with a bulk add (sort and merge) so a 100k Shift-range is O(n log n). Modes `NoSelection`, `Single`, `Multi`; default `Single`.
- **Pointer selection.** Mouse and pen select on Down; touch selects on Up when the finger did not pan. Primary (Ctrl, or Cmd with `Context::appleModifiers()`) toggles; Shift extends from the anchor (replacing the selection, or adding with Primary). A plain Down on a row that is already part of a multi-selection keeps the selection until the Up (so 2b-2 can drag it). A secondary-button Down selects an unselected row (keeping a selection that holds it) before the context menu opens.
- **Keyboard.** A view is one focusable widget and one Tab stop; its rows are not focusable (the note's "one focused widget stands for many rows"). Up/Down move the current row; Home/End; PageUp/PageDown by the rows that fit minus one; Shift extends; Primary moves current only and Primary+Space toggles (`Multi`); Primary+A selects all (`Multi`); Space selects the current row; Enter and gamepad A emit `activated`; D-pad up/down follow the arrows. Up/Down are consumed whenever the view has rows (so spatial navigation does not leave the list at its ends); Left/Right are not consumed by a list (the tree uses them). Letters and digits with no Ctrl, Alt or Super are type-ahead: keys typed within 1 s form a prefix; the next row (wrapping) whose column-0 text starts with it, ASCII case-insensitive, becomes current; repeating one letter cycles through its matches. The current row is revealed after every keyboard move.
- **Context menus** (notes: Menu key and Shift+F10 in virtualized views). The view handles the Menu key and Shift+F10 itself: with a current row it calls the new protected `Widget::showContextMenuAt(Vec2)` at the current row's bottom-left (clamped into the viewport), which opens the nearest context menu from the keyboard (first item focused) under the 2a-2 rules. With no current row the view declines the key and the window's existing fallback opens the menu below the view (P9). The host reads `current()` and `selection()` in `aboutToOpen`.
- **Double-click timing from the platform** (notes). `PointerEvent` gains `int clicks` (the press count of a Down; 0 means the platform did not count) and `Modifiers mods`. The SDL3 backend fills `clicks` from `SDL_MouseButtonEvent::clicks` (the OS double-click time and distance) and `mods` from `SDL_GetModState()`. When `clicks` is 0 (touch, pen, hosts that do not count), the window counts: the same pointer and button within `Context::doubleClickInterval()` (default 0.5 s, settable) and within 4 units (16 for touch) of the previous Down increments the count, else it restarts at 1. Views activate on a Down with `clicks == 2`.
- **Keyboard scrolling of plain scroll areas** (notes). The focusable-viewport model: `ScrollArea::setKeyboardScroll(KeyboardScroll)` with `Auto` (default), `Always`, `Never`. Under `Auto` a ScrollArea is focusable (a Tab stop; a mouse or pen Down that bubbles to it unconsumed focuses it unless focus is already inside it, P4) when, at its last arrange, a scrolling axis overflowed and no descendant was focusable (as browsers make such scrollers keyboard-focusable). While it is the focused widget, the arrows and the D-pad scroll by `kLineStep` (40) along the scrolling axes, consumed only when the offset changed; arrows bubbling from a focused descendant are left to spatial navigation. PageUp/PageDown/Home/End keep their bubbling rule. A ScrollArea that stops qualifying keeps focus until focus moves. Item views are always focusable.
- **Kinetic scrolling** (mobile). A touch pan released faster than `kFlingMinSpeed` (120 units/s) keeps scrolling with exponential decay (`v(t) = v0 * e^(-t / 0.325 s)`, so it travels about `v0 * 0.325`), stepped by a Context timer every 1/60 s, until the speed drops below 10 units/s or the content edge is reached. Velocity comes from the pan's Moves in the last 0.1 s, clamped to 8000 units/s. A Down that reaches the ScrollArea, a wheel, `setScrollOffset`, `scrollToChild`, hiding (the tick finds empty `visibleBounds()`) and destruction stop it. While flinging, `claimsPointerAt` claims touch, so the tap that stops a fling reaches no child and clicks or selects nothing (P7). Overscroll bounce is out of scope (Layer 4).
- **Row looks.** A `ViewItem` takes its view's row type (`"ListRow"`, `"TreeRow"`; 2b-2 adds `"TableRow"`, `"GridCell"`). Selected rows have the `Checked` state. The view sets every row's tag to `"inactive"` while focus is not on the view or inside it (tracked with the new protected `Widget::focusWithinChanged(bool)`, P14), `""` otherwise, so themes can dim the selection of an unfocused view (`ListRow.inactive:checked`). The current row draws its own focus ring (style `focusRing`) while the view has focus and `Window::focusVisible()`; the view itself draws none. Row text is elided. Rows have no style transition: a rebind must not fade one row's look into another's (P13).
- **Performance** (design §8 "within a frame budget"): proven by counting, as 2a-1 ruled: model and delegate calls per scroll step are bounded by the visible rows, nothing is O(row count) per frame, and the pool is bounded. Wall-clock time is not gated.
- **Fluent helpers** (notes: uneven `onX`). The rule in Global Constraints; Task 1 sweeps the existing widgets once (`Toast::onClosed`, `Splitter::onSizesChanged`, `Splitter::onHandleMoved`, `Menu::onAboutToOpen`, `Menu::onNavigateOut`, `Menu::onClosed` re-declared). Base `Widget` signals (`destroyed`, `focused`, `blurred`) and non-widget services (`Command::changed`, `UndoStack`, `ThemeFile`, `Window::backRequested`) are outside the rule: they are connected directly.
- **Target:** `widgetbox::core` (Global Constraints).
- **Out of scope, recorded:** variable row heights; rubber-band selection in lists and trees (2b-2 adds it to the grid); overscroll bounce and touch long-press context menus (Layer 4); tree connector lines; sub-unit row precision past about 4x10^5 rows of 20 units (offsets are floats, controller ruling Task 7); drag and drop, table and grid (2b-2).

---

## File Structure

```
include/widgetbox/event.hpp         PointerEvent::clicks, PointerEvent::mods
include/widgetbox/widget.hpp        Role additions, showContextMenuAt
include/widgetbox/context.hpp       doubleClickInterval/setDoubleClickInterval; click tracking; layout rounds;
                                    Window::openContextMenu(target, point, fromKeyboard); deferError
include/widgetbox/scroll_area.hpp   KeyboardScroll, setKeyboardScroll, kLineStep, fling constants, content hooks
include/widgetbox/item_model.hpp    (new) ItemKey, kRootItem, ListModel, StringListModel, TreeModel, TreeStore
include/widgetbox/item_selection.hpp (new) SelectionMode, ItemSelection
include/widgetbox/item_view.hpp     (new) ViewItem, ItemDelegate, ItemView
include/widgetbox/list_view.hpp     (new) ListView
include/widgetbox/tree_view.hpp     (new) TreeView
include/widgetbox/toast.hpp, splitter.hpp, menu.hpp   onX helpers (Task 1)
include/widgetbox/widgetbox.hpp     includes the new headers
src/core/context.cpp, input.cpp, focus.cpp, widget.cpp, scroll_area.cpp, themes_builtin.cpp
src/core/item_model.cpp, item_selection.cpp, item_view.cpp, list_view.cpp, tree_view.cpp   (new)
src/sdl3/events.cpp                 clicks and mods
CMakeLists.txt                      WIDGETBOX_CORE_SOURCES
examples/data_views/main.cpp (new), examples/CMakeLists.txt
examples/theme_switcher/themes/widgets.wbtheme
tests/core/test_input.cpp, test_scroll_area.cpp, test_relayout.cpp, test_menu_bar.cpp, test_dialog.cpp,
  test_splitter.cpp, test_toast.cpp, test_menu.cpp, test_item_model.cpp (new), test_item_selection.cpp (new),
  test_list_view.cpp (new), test_item_view_input.cpp (new), test_tree_view.cpp (new), test_theme_file_examples.cpp
tests/sdl3/test_events.cpp
tests/mobile/smoke_app.cpp, tools/mobile/android_smoke.sh
README.md, docs/guides/theming.md, docs/superpowers/notes/2026-10-21-layer1a-followups.md
```

The core test glob picks up new test files. New core sources go into `WIDGETBOX_CORE_SOURCES`; new headers into `widgetbox.hpp`.

---

### Task 1: Carried 2a residuals: modalLost errors, the Splitter item-4 test, fluent helpers

**Files:**
- Modify: `src/core/input.cpp` (the `modalLost` loop in `Window::onSubtreeUnavailable`), `include/widgetbox/context.hpp` (private `Context::deferError`), `src/core/context.cpp`, `include/widgetbox/toast.hpp`, `include/widgetbox/splitter.hpp`, `include/widgetbox/menu.hpp`
- Test: `tests/core/test_dialog.cpp`, `tests/core/test_splitter.cpp`, `tests/core/test_toast.cpp`, `tests/core/test_menu.cpp`

**Interfaces:**
- Produces (context.hpp, private, Window is a friend): `void Context::deferError(std::exception_ptr e)` stores `e` when no error is stored yet (the `flushDeferred` rule), for `rethrowDeferred()`.
- The `modalLost` loop calls each `d->modalLost()` in its own `try`, passing any exception to `deferError`, so every lost dialog is told; the first error is rethrown by the next `update()`/`render()` outside dispatch.
- Produces: `Toast& Toast::onClosed(std::function<void()>)`; `Splitter& Splitter::onSizesChanged(std::function<void()>)`, `Splitter& Splitter::onHandleMoved(std::function<void(std::size_t)>)`; `Menu& Menu::onAboutToOpen(std::function<void(Widget&, Vec2)>)`, `Menu& Menu::onNavigateOut(std::function<void(int)>)`, `Menu& Menu::onClosed(std::function<void()>)` (re-declared).

- [ ] **Step 1: Write the failing tests:**
  - test_dialog: "a throwing finished handler still lets every lost dialog finish": two open dialogs in one hidden Panel, the first's `finished` throws `std::runtime_error`; hide the Panel, then `CHECK_THROWS_AS(ctx.update(0), std::runtime_error)`; both `finished` handlers ran (log size 2); then `CHECK_NOTHROW(ctx.update(0))` (P1).
  - test_splitter: replace "a second pointer pressing a gap does not delay the end of a drag that lost its capture" with "a drag that lost its capture ends while another pointer stays pressed elsewhere": a Row holding the Splitter and a sibling Leaf; mouse Down on handle 0 and a Move; a touch Down (id 7) on the sibling Leaf; `sp.setEnabled(false)`, `setEnabled(true)`, `update(0)`: `changed == 1` before the touch's Up, and the Leaf still has `Pressed` (`(leaf.state() & wb::Pressed) != 0`), so the second capture survived the disable; after the touch Up `changed` is still 1.
  - test_toast, test_menu, test_splitter: "the onX helpers connect and chain": each helper returns the same object (`&t.onClosed(f) == &t`) and its handler runs when the signal fires.
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `Toast::onClosed`; the dialog test fails with one handler run.
- [ ] **Step 3: Implement** as specified. Delete nothing else from test_splitter.cpp.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build -R "dialog|splitter|toast|menu" --output-on-failure`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_dialog.cpp,*test_splitter.cpp"`.
- [ ] **Step 5: Commit.** `fix(core): lost dialogs all finish when one handler throws; a discriminating splitter capture test; onX helpers for Toast, Splitter and Menu`

---

### Task 2: Click counts and modifiers on pointer events

**Files:**
- Modify: `include/widgetbox/event.hpp`, `include/widgetbox/context.hpp`, `src/core/input.cpp` (`Window::routePointer` fills the count on Down), `src/core/context.cpp`, `src/sdl3/events.cpp`
- Test: `tests/core/test_input.cpp`, `tests/sdl3/test_events.cpp`

**Interfaces:**
- Produces (event.hpp): `PointerEvent` gains, after `pointerId`, `int clicks = 0;` (on a Down: 1 single, 2 double, ...; 0 when queued means "not counted", and the window fills it before dispatch) and `Modifiers mods{};` (the keyboard modifiers at the event). Existing positional initialisers keep compiling.
- Produces (context.hpp): `double Context::doubleClickInterval() const` (default 0.5), `void Context::setDoubleClickInterval(double seconds)` (NaN and negative ignored); `static constexpr float Window::kDoubleClickSlop = 4, kDoubleClickTouchSlop = 16;`. Private `Window` state: per `PointerKey` the last Down's time, position, button and count.
- SDL3: mouse button Down/Up carry `e.button.clicks`; every mouse, pen and touch event carries `modsFromSdl(SDL_GetModState())`.

- [ ] **Step 1: Write the failing tests** (test_input.cpp, with a probe widget that records each Down's `clicks`; `update()` advances `time()` before routing, so each event is routed by an update whose dt is the gap before it, P2):
  - "a second Down within the interval and slop counts two": Down/Up at (10, 10), `update(0)`; Down at (12, 11), `update(0.2)`: clicks `{1, 2}`; a third within the interval gives 3.
  - "after the interval the count restarts": the second Down routed by `update(0.6)` is 1; with `setDoubleClickInterval(1.0)` it is 2.
  - "a Down outside the slop restarts the count": 5 units away (mouse) is 1; a touch 12 units away is 2.
  - "another button restarts the count".
  - "a count from the platform is kept": a queued Down with `clicks = 3` reaches the probe as 3, and the next uncounted Down inside the interval counts 4.
  - "modifiers reach the widget": a Down queued with `mods.shift` arrives with `mods.shift`.
  - test_events.cpp: "mouse button clicks and modifiers are translated" (ctest adds the `sdl3: ` prefix): with `SDL_SetModState(SDL_KMOD_LSHIFT)`, an `SDL_EVENT_MOUSE_BUTTON_DOWN` with `clicks = 2` gives `PointerEvent::clicks == 2` and `mods.shift`; the mod state is reset to `SDL_KMOD_NONE` after (P3).
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `PointerEvent::clicks`.
- [ ] **Step 3: Implement** as specified. The count is filled in `routePointer` before light dismiss and dispatch, so every consumer sees it.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build -R "input|pointer" --output-on-failure`, the whole suite, `ctest --test-dir build-clang -R "sdl3: " --output-on-failure`.
- [ ] **Step 5: Commit.** `feat(core): pointer events carry the platform click count and modifiers, with a window-side count for touch and pen`

---

### Task 3: Keyboard scrolling of a ScrollArea with no focusable descendant

**Files:**
- Modify: `include/widgetbox/scroll_area.hpp`, `src/core/scroll_area.cpp`, `src/core/themes_builtin.cpp`, `examples/theme_switcher/themes/widgets.wbtheme`, `tests/core/test_theme_file_examples.cpp`
- Test: `tests/core/test_scroll_area.cpp`

**Interfaces:**
- Produces (scroll_area.hpp): `enum class KeyboardScroll { Auto, Always, Never };`, `ScrollArea& setKeyboardScroll(KeyboardScroll)`, `KeyboardScroll keyboardScroll() const`, `static constexpr float kLineStep = 40;`, `bool focusable() const override` (Decisions; `Auto` reads a flag computed in `arrange` from the overflow and a descendant scan), `ScrollArea& onScrolled(...)` unchanged. `handlePointer` focuses the ScrollArea on a mouse or pen Down that bubbles to it unconsumed when `focusable()` and focus is not already inside it (P4).
- Gamepad D-pad events reach the focused ScrollArea through `handleEvent` (GamepadEvent) and scroll like the arrows.
- Built-in rule (and widgets.wbtheme `ScrollArea { focus-ring: 2 -2 $focus-ring }`, triple `{"ScrollArea", "", ""}`): `ScrollArea {focusRing {palette.focusRing, 2, -2}}` (inset, so a full-window area shows its ring).

- [ ] **Step 1: Write the failing tests** (window 300x200, a ScrollArea of 20 Labels 40 high):
  - "an overflowing scroll area of labels is a Tab stop": Tab focuses it.
  - "a scroll area with a focusable child is not a Tab stop": one Button among the labels; Tab focuses the Button.
  - "a scroll area with nothing to scroll is not a Tab stop": 2 labels.
  - "clicking a scroll area of labels focuses it and PageDown scrolls it".
  - "arrows scroll a focused scroll area by a line and stop being consumed at the end": Down gives `scrollOffset().y == 40`; End then Down is not consumed (an ancestor probe receives it).
  - "arrows from a focused child still move focus": two Buttons inside; Down from the first focuses the second.
  - "Always and Never override the automatic rule".
  - "the D-pad scrolls a focused scroll area".
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `ScrollArea::setKeyboardScroll`.
- [ ] **Step 3: Implement** as specified, plus the rule in all three places.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build -R "scroll|focus|theme|example_theme_switcher" --output-on-failure`, the whole suite.
- [ ] **Step 5: Commit.** `feat(core): keyboard scrolling of a scroll area with nothing focusable inside it`

---

### Task 4: Kinetic touch scrolling

**Files:**
- Modify: `include/widgetbox/scroll_area.hpp`, `src/core/scroll_area.cpp`
- Test: `tests/core/test_scroll_area.cpp`

**Interfaces:**
- Consumes: `Context::addTimer`, `cancelTimer`, `time()`.
- Produces (scroll_area.hpp): `static constexpr float kFlingMinSpeed = 120, kFlingStopSpeed = 10, kFlingMaxSpeed = 8000;`, `static constexpr double kFlingTimeConstant = 0.325, kFlingFrame = 1.0 / 60, kFlingSampleWindow = 0.1;`, `bool flinging() const`, `void stopFling()`. `~ScrollArea` cancels the timer. `claimsPointerAt` returns true for touch while flinging (P7). The Decisions rules apply.

- [ ] **Step 1: Write the failing tests** (window 300x200, content 5000 high; the Down, each Move and the Up routed by its own `update(0.01)`; velocity comes from the Moves in the 0.1 s before the Up, P6):
  - "a fast swipe keeps scrolling after the finger lifts and comes to rest": a pan of 100 units up in five 20-unit Moves (0.05 s), then the Up: offset grows after `update(0.1)`; after `update(3)` two further updates leave it unchanged, and the travel after release is `Approx(2000 * 0.325).epsilon(0.1)`.
  - "a slow drag released does not fling": 10 units in 0.2 s.
  - "a touch Down stops a fling", "the wheel stops a fling", "setScrollOffset stops a fling".
  - "a tap that stops a fling clicks nothing": a Button under the finger gets no Down and no click (P7).
  - "a fling stops at the end of the content": `flinging()` false at the end, offset `content - viewport`.
  - "hiding the scroll area stops its fling".
  - "removing the scroll area mid-fling is safe" (ASan).
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `ScrollArea::flinging`.
- [ ] **Step 3: Implement** as specified (each tick re-arms the timer; a tick integrates the decay over the real elapsed `time()` since the previous one).
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build -R scroll --output-on-failure`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_scroll_area.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): kinetic scrolling after a fast touch pan`

---

### Task 5: Virtualization substrate: a second layout round, ScrollArea content hooks, context menus at a point

**Files:**
- Modify: `src/core/context.cpp` (`layoutWindows`), `include/widgetbox/scroll_area.hpp`, `src/core/scroll_area.cpp`, `include/widgetbox/widget.hpp`, `src/core/widget.cpp`, `include/widgetbox/context.hpp`, `src/core/input.cpp` (`openContextMenu`), `src/core/focus.cpp` (its caller)
- Test: `tests/core/test_relayout.cpp`, `tests/core/test_scroll_area.cpp`, `tests/core/test_menu_bar.cpp`

**Interfaces:**
- Produces (context.cpp): `layoutWindows` runs: layout of dirty windows, auto-close, `afterLayout()` requests; then once more for every window that is layout-dirty or has pending requests after those hooks (layout if dirty, auto-close, the requests made by round-1 hooks or round-2 arranges). Requests made by round-2 hooks wait for the next update (P8). The comment in context.hpp's "Order inside update()" block and `Widget::requestAfterLayout`'s comment say so.
- Produces (scroll_area.hpp, protected):
  - `virtual Size measureContent(Size available)`: default `BoxLayout::measure(available)`; `measure` and `arrange` use it.
  - `virtual void placeContent(Rect contentBox)`: default `BoxLayout::arrange(contentBox)`; `placeChildren` calls it, then restores the viewport bounds as today.
  - `virtual bool translatesOnScroll() const { return true; }`: false makes `applyOffset` place the content at once (`placeChildren`) instead of `translateChildren`.
- Produces (widget.hpp, protected): `bool showContextMenuAt(Vec2 windowPoint)`: opens this widget's nearest context menu (the Menu key rules: same window, modal region, other menu chains close first) with its top-left at the point, from the keyboard (first item focused). Returns whether one opened. `Window::openContextMenu(Widget& target, std::optional<Vec2> point, bool fromKeyboard)` (private) gains the flag; the right-click caller passes false, the Menu-key caller `nullopt, true`.

- [ ] **Step 1: Write the failing tests:**
  - test_relayout: "a widget invalidated from afterLayout is laid out again in the same update": a probe whose first `arrange` requests `afterLayout`, whose `afterLayout` changes its measured size and invalidates: after one `update(0)` its arrange count is 2 and its bounds have the new size.
  - test_relayout: "afterLayout requests made in the second round wait for the next update": a probe that re-requests in every `afterLayout`: exactly 2 calls per `update(0)`.
  - test_relayout: "a second round re-lays out only the invalidated path": the 2a-1 Row of 10 Columns; a Leaf invalidated from `afterLayout` re-arranges only its own Column's subtree in round 2.
  - test_scroll_area: "measureContent sizes the content": a subclass returning `{w, 10000}` gives `contentSize().h == 10000` and a vertical bar.
  - test_scroll_area: "placeContent receives the content box at the offset": after `setScrollOffset({0, 300})` and `update(0)`, the box's `y == bounds().y - 300`.
  - test_scroll_area: "a scroll area that does not translate re-places its content on a wheel": placeContent count rises by one per wheel event and no `update` is needed for the new box.
  - test_menu_bar: "showContextMenuAt opens the nearest context menu at the point with the first item focused"; "showContextMenuAt outside the modal region opens nothing".
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `ScrollArea::measureContent`.
- [ ] **Step 3: Implement** as specified. Update any existing test that asserted a one-update delay for an `afterLayout` invalidation, naming each in the commit body.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build --output-on-failure`, `ctest --test-dir build-clang`, `build-text-asan/tests/widgetbox_core_tests -sf="*test_relayout.cpp,*test_scroll_area.cpp,*test_menu_bar.cpp,*test_splitter.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): a second layout round for afterLayout invalidations, ScrollArea content hooks, showContextMenuAt`

---

### Task 6: Item models and ItemSelection

**Files:**
- Create: `include/widgetbox/item_model.hpp`, `include/widgetbox/item_selection.hpp`, `src/core/item_model.cpp`, `src/core/item_selection.cpp`, `tests/core/test_item_model.cpp`, `tests/core/test_item_selection.cpp`
- Modify: `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`

**Interfaces:**
- Consumes: `Icon` (command.hpp), `Signal`.
- Produces (item_model.hpp):
  - `using ItemKey = std::uint64_t;` `inline constexpr ItemKey kRootItem = 0;`
  - `class ListModel`: `virtual ~ListModel() = default;` `virtual std::size_t rowCount() const = 0;` `virtual std::string text(std::size_t row, std::size_t column) const;` (default empty) `virtual std::optional<Icon> icon(std::size_t row, std::size_t column) const;` (default none). `Signal<std::size_t, std::size_t> rowsInserted, rowsRemoved, rowsChanged;` (first, count; emitted after the change) `Signal<> reset;`
  - `class StringListModel : public ListModel`: `StringListModel() = default;` `explicit StringListModel(std::vector<std::string> rows);` `void setRows(std::vector<std::string>)` (emits `reset`), `void insert(std::size_t row, std::string)`, `void remove(std::size_t row, std::size_t count = 1)` (clamped), `void set(std::size_t row, std::string)`, `const std::string& at(std::size_t row) const`; text is column 0 only.
  - `class TreeModel`: `virtual std::size_t childCount(ItemKey parent) const = 0;` `virtual ItemKey child(ItemKey parent, std::size_t index) const = 0;` `virtual bool hasChildren(ItemKey item) const;` (default `childCount(item) > 0`) `virtual std::string text(ItemKey, std::size_t column) const;` `virtual std::optional<Icon> icon(ItemKey, std::size_t column) const;` `Signal<ItemKey, std::size_t, std::size_t> childrenInserted, childrenRemoved;` (parent, first, count) `Signal<ItemKey> itemChanged;` `Signal<> reset;`
  - `class TreeStore : public TreeModel`: `ItemKey add(ItemKey parent, std::string text, std::optional<Icon> icon = std::nullopt, std::size_t index = static_cast<std::size_t>(-1))` (ids from 1, never reused; throws `std::invalid_argument` for an unknown parent), `void remove(ItemKey)` (with its subtree), `bool move(ItemKey item, ItemKey newParent, std::size_t index)` (false when `newParent` is the item or inside it; emits removed then inserted), `void setText(ItemKey, std::string)`, `void setIcon(ItemKey, std::optional<Icon>)`, `bool contains(ItemKey) const`, `ItemKey parentOf(ItemKey) const`, `std::size_t indexOf(ItemKey) const`, `std::size_t size() const`.
- Produces (item_selection.hpp):
  - `enum class SelectionMode { NoSelection, Single, Multi };`
  - `class ItemSelection`: `struct Range { ItemKey first, last; friend bool operator==(const Range&, const Range&) = default; };` (inclusive) `bool contains(ItemKey) const` (O(log ranges)), `bool empty() const`, `std::uint64_t count() const`, `std::span<const Range> ranges() const`, `void add(ItemKey first, ItemKey last)`, `void add(std::span<const ItemKey> keys)` (sort and merge, O(n log n)), `void remove(ItemKey first, ItemKey last)`, `void toggle(ItemKey)`, `void clear()`, `void shiftInserted(ItemKey first, std::uint64_t count)`, `void shiftRemoved(ItemKey first, std::uint64_t count)` (drops the removed keys, moves later keys down), `friend bool operator==(const ItemSelection&, const ItemSelection&) = default;`

- [ ] **Step 1: Write the failing tests:**
  - test_item_selection: "adding adjacent and overlapping ranges merges them": add 1-3, 5-7, 4-4 gives one range 1-7; "removing from the middle splits a range"; "toggle adds and removes one key"; "count sums the ranges"; "a bulk add of 100000 shuffled contiguous keys gives one range"; "shiftInserted moves later keys and splits a range at the insertion point": {2-5} with 2 inserted at 4 gives {2-3, 6-7}; "shiftRemoved drops removed keys and closes the gap": {2-9} removing 4 at 3 gives {2-5}.
  - test_item_model: "StringListModel emits inserted removed changed and reset with first and count"; "remove clamps to the rows that exist"; "TreeStore ids start at 1 and are never reused"; "TreeStore add inserts at an index and emits childrenInserted"; "removing a TreeStore item removes its subtree and emits childrenRemoved once"; "move refuses a move into the item's own subtree"; "move emits removed then inserted"; "hasChildren follows the child count"; "adding under an unknown parent throws invalid_argument".
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `widgetbox/item_model.hpp`.
- [ ] **Step 3: Implement** as specified.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build -R "model|selection|TreeStore|StringListModel" --output-on-failure`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_item_model.cpp,*test_item_selection.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): list and tree item models, StringListModel, TreeStore and range-based ItemSelection`

---

### Task 7: ItemView and ListView: pooled, virtualized rows

**Files:**
- Create: `include/widgetbox/item_view.hpp`, `include/widgetbox/list_view.hpp`, `src/core/item_view.cpp`, `src/core/list_view.cpp`, `tests/core/test_list_view.cpp`
- Modify: `include/widgetbox/widget.hpp` (Role), `src/core/themes_builtin.cpp`, `widgets.wbtheme`, `test_theme_file_examples.cpp`, `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`

**Interfaces:**
- Consumes: Task 5 (`measureContent`, `placeContent`, `translatesOnScroll`, the second round), Task 6 (models, `ItemKey`, `ItemSelection`).
- Produces (widget.hpp): `Role` appends `ListView, TreeView, ViewItem` (2b-2 appends its own).
- Produces (item_view.hpp):
  - `class ViewItem : public Widget`: `class Passkey { Passkey() = default; friend class ItemView; };` `ViewItem(Passkey, std::string_view type);` `std::size_t index() const;` `ItemKey key() const;` `bool selected() const;` `bool isCurrent() const;` `std::size_t depth() const;` (0 outside a tree) `ViewItem& setText(std::string);` `const std::string& text() const;` `ViewItem& setIcon(std::optional<Icon>);` `const std::optional<Icon>& icon() const;` `Widget* content() const;` (the delegate's widget). typeName the given type, `Role::ViewItem`, not focusable, `styleParts()` `{"branch"}`. Paints its background, then (without content) the icon (16, tinted with `style().foreground` when monochrome) and elided text in the content box; the focus ring per Decisions. `arrange` places `content()` with `arrangeCached` in the content box after the view's leading inset (the tree indent, 0 in a list) (P12). The view sets its index, key, depth, `Checked` and tag.
  - `struct ItemDelegate { std::function<Widget&(ViewItem& item)> create; std::function<void(ViewItem& item, Widget& content)> bind; };` `create` runs once per pooled item and adds the content (`item.add<T>(...)`); `bind` runs on every bind, after `text()`/`icon()` were filled from the model.
  - `class ItemView : public ScrollArea` (abstract): `static constexpr std::size_t kOverscan = 2;` `static constexpr float kIconSize = 16;` `std::size_t count() const;` `ItemView& setRowHeight(float)` (0: derived), `float rowHeight() const` (effective: `fonts().metrics(family, fontSize, scale).lineHeight` of the row style, at least `kIconSize`, plus the row padding), `ItemView& setDelegate(ItemDelegate)`, `Rect itemRect(std::size_t index) const` (window units at the current offset, as of the last layout), `std::optional<std::size_t> indexAt(Vec2 windowPoint) const`, `ItemView& scrollToIndex(std::size_t)` (revealed at the next layout), `ViewItem* itemAt(std::size_t) const` (materialised only), `bool focusable() const override` (true).
  - Protected for subclasses: `explicit ItemView(std::string_view itemType);` `virtual ItemKey keyAt(std::size_t index) const = 0;` `virtual std::optional<std::size_t> indexOfKey(ItemKey) const = 0;` `virtual void bindItem(ViewItem& item, std::size_t index) = 0;` (fills text and icon from the model; called only from `afterLayout()` or handlers) `void itemsInserted(std::size_t first, std::size_t n);` `void itemsRemoved(std::size_t first, std::size_t n);` `void itemsChanged(std::size_t first, std::size_t n);` `void itemsReset(std::size_t newCount);` (bookkeeping; rebinding is deferred to `afterLayout`) `virtual Size contentExtent(Size viewport) const;` (default `{viewport.w, count() * rowHeight()}`) `virtual Rect itemBox(std::size_t index, Rect contentBox) const;` (default a full-width row) `virtual std::pair<std::size_t, std::size_t> visibleRange(Rect contentBox, Rect viewport) const;` (half-open, before overscan). `translatesOnScroll()` returns false. `afterLayout()` calls `ScrollArea::afterLayout()` first (the `scrolled` signal), then binds (P21).
  - Pool rules: items for indices in range are `arrangeCached` at `itemBox`; unused items are parked (hidden, and arranged 1 unit above the viewport) and reused first; parking and unparking happen only in `afterLayout` or handlers, while `arrange` places bound items that left the range outside the viewport without changing their visibility (P11); an item whose subtree holds the window's focus or a pointer capture is never rebound; parked items beyond twice the last needed count are removed in `afterLayout`.
- Produces (list_view.hpp): `class ListView : public ItemView`: `ListView();` `ListView& setModel(std::shared_ptr<ListModel>)` (null clears; connects the four signals with `ScopedConnection` members), `ListModel* model() const`. `keyAt(i) == i`. typeName `"ListView"`, `Role::ListView`, rows `"ListRow"`. Re-declares `setTooltip` and `onScrolled`.
- Built-in rules (and widgets.wbtheme, triples `{"ListView", "", ""}`, `{"ListRow", "", ""}`, `{"ListRow", "inactive", ""}`):
  - `ListView {background surface, focusRing FocusRing{}}` (`focus-ring: none`, which parses to `FocusRing{}`, P20)
  - `ListRow {background transparent, foreground text, padding {itemPadX, itemPadY, itemPadX, itemPadY}, focusRing {palette.focusRing, 1, -1}}` (no `transitionSeconds`, P13); `ListRow:hover {background highlight}`; `ListRow:checked {background selected}`; `ListRow.inactive:checked {background inactive}`

- [ ] **Step 1: Write the failing tests** (`test_list_view.cpp`; window 300x200; a `CountingModel : ListModel` that counts `rowCount`/`text` calls; `setRowHeight(20)` unless noted):
  - "a list of 100000 rows materialises only the visible rows": after one `update(0)`, children count `<= 10 + 2 * kOverscan + 1` and text calls the same bound; `contentSize().h == 2000000`.
  - "rows show in the first update": after a single `update(0)`, `itemAt(0)` exists, `bounds().y == list.bounds().y` and `text() == "Row 0"`.
  - "scrolling one row binds one row": after warm-up, `setScrollOffset({0, 20})`, `update(0)`: text calls rise by exactly 1; a wheel notch (48 units) binds at most 3.
  - "a jump to the end binds at most one screen of rows and lays out nothing else": a sibling Leaf's arrange count is unchanged.
  - "a taller window shows the new rows in the same update": `resize({300, 400})`, `update(0)`: `itemAt(19)` exists.
  - "inserting rows above shows the new content in place": rows show the model's text after insert at 0.
  - "removing rows parks their items and the pool stays bounded": remove 99990 rows: `count() == 10`, children `<= 15`.
  - "rowsChanged rebinds only bound rows in the range": changing rows 50000-50010 while showing 0-14 calls `text` 0 times.
  - "a reset rebinds every visible row".
  - "the default row height follows the row style": with `setRowHeight(0)`, `rowHeight()` equals `max(MonoTestFont line height (1.2 x the theme font size), kIconSize) + 2 * itemPadY` (dark 16.8 + 10; editorDark 16 + 4, the icon floor) (P10).
  - "a delegate creates content once per pooled item and binds it per row": create calls equal the pool size; bind calls rise by 1 per one-row scroll.
  - "a focused delegate content is not recycled while focused": a TextField delegate; focus row 0's field, scroll to the end: the field keeps focus and its item's `index() == 0`; scrolling back shows that same widget in row 0.
  - "hover follows the row under a resting mouse after a wheel scroll".
  - "Tab never reaches a parked row's content": a TextField delegate, 100 rows, scroll to the end then shrink the model to 3 rows: Tab from the view leaves the view's subtree after at most the 3 bound fields (P11).
  - "a bind that removes the view is safe" (ASan) and "destroying the model's last owner while the view shows it is safe": `setModel(nullptr)` then `update(0)` (ASan).
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `widgetbox/list_view.hpp`.
- [ ] **Step 3: Implement** as specified, plus the rules in all three places.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build -R "list|theme" --output-on-failure`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_list_view.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): ItemView and ListView with pooled, virtualized rows and delegates`

---

### Task 8: Item view interaction: selection, keys, activation, type-ahead, context menus

**Files:**
- Modify: `include/widgetbox/item_view.hpp`, `src/core/item_view.cpp`, `include/widgetbox/list_view.hpp`, `include/widgetbox/widget.hpp` and `src/core/focus.cpp` (`focusWithinChanged`, P14)
- Test: `tests/core/test_item_view_input.cpp` (new), `tests/core/test_focus.cpp`

**Interfaces:**
- Consumes: Task 2 (`clicks`, `mods`), Task 5 (`showContextMenuAt`), Task 6 (`ItemSelection`, `SelectionMode`), Task 7.
- Produces (item_view.hpp, `ItemView`):
  - `ItemView& setSelectionMode(SelectionMode)`, `SelectionMode selectionMode() const`, `const ItemSelection& selection() const`, `ItemView& setSelection(ItemSelection)`, `ItemView& clearSelection()`, `bool isSelected(ItemKey) const`.
  - `std::optional<ItemKey> current() const`, `bool setCurrent(ItemKey)` (false when the key has no row), `std::optional<std::size_t> currentIndex() const`.
  - `Signal<> selectionChanged; Signal<std::optional<ItemKey>> currentChanged; Signal<ItemKey> activated;` with `onSelectionChanged`, `onCurrentChanged`, `onActivated` (ListView re-declares them).
  - `static constexpr double kTypeAheadSeconds = 1.0;`
  - Protected: `virtual bool keysAreIndices() const` (true for lists: a Shift range is one `add(first, last)`), `virtual bool handleItemKey(const KeyEvent&)` (subclass keys first: the tree's Left/Right, the grid's 2D moves), `virtual void itemDoubleClicked(std::size_t index)` (default emits `activated`), `virtual bool handleItemPress(std::size_t index, const PointerEvent& e)` (default false; called on the selecting event, a mouse or pen Down or a touch tap's Up, before selection; true skips selection and double-click activation: the tree's branch arrow, P16).
  - Produces (widget.hpp, protected): `virtual void focusWithinChanged(bool inside)`, called by the window's focus change on the old focus's ancestors that lose it and the new focus's ancestors that gain it (innermost first, O(depth)), under `hoverWithinChanged`'s rules (no user code, no throw). The view uses it for the `inactive` tag (P14).
  - Model bookkeeping (Task 7's `itemsInserted`/`itemsRemoved`) shifts list keys (`ItemSelection::shiftInserted`/`shiftRemoved`), the current row and the anchor; a removed current row moves to the row now at its index (else the last row). Signals are emitted from the model handlers.
- Behaviour as in Decisions ("Pointer selection", "Keyboard", "Context menus"). The view focuses itself on a mouse or pen Down on a row. The page is `floor(viewport / rowHeight) - 1` rows (at least 1). Touch Downs go on to `ScrollArea` first, so pans and flings work over rows.

- [ ] **Step 1: Write the failing tests** (`test_item_view_input.cpp`; ListView of 1000 `StringListModel` rows, window 300x200, row height 20; `setAppleModifiers(false)`):
  - "a click selects the row and makes it current": click at y 50: `selection()` holds 2 only, `current() == 2`, `selectionChanged` and `currentChanged(2)` once each, the view has focus.
  - "Primary click toggles and Shift click extends from the anchor" (`Multi`): click 2, Ctrl-click 5 gives {2, 5}; Shift-click 8 gives 5-8; Ctrl+Shift-click 10 gives 5-8 and 8-10 merged to 5-10; with Apple modifiers Cmd (super) toggles instead of Ctrl.
  - "in Single mode modifier clicks select one row"; "in NoSelection mode clicks select nothing but move current".
  - "pressing a row of a multi-selection keeps the selection until the release": {2, 5, 8}, Down on 5: unchanged; Up: {5}.
  - "a right click on an unselected row selects it and on a selected row keeps the selection", and the view's context menu opens after it.
  - "a touch tap selects on release and a pan selects nothing".
  - "a double click activates the row": Down (clicks 1), Up, Down (clicks 2), Up: `activated(4)` once.
  - "Down and Up move the current row and select it"; "Up and Down are consumed at the ends".
  - "Shift+Down extends and Primary+Down moves current only, Primary+Space toggles" (`Multi`).
  - "Home End PageUp and PageDown move by the page": PageDown from 0 gives 9.
  - "Primary+A selects all in Multi mode": `ranges()` is `{{0, 999}}`.
  - "Enter and gamepad A activate the current row and the D-pad moves it" (P15).
  - "type-ahead jumps to the next row starting with the typed letters": rows `Apple, Banana, Blueberry, Cherry`: B gives Banana, B again Blueberry, then after `update(1.1)` C gives Cherry; B, L within 1 s gives Blueberry.
  - "keyboard moves reveal the current row": End gives `scrollOffset().y == contentSize().h - viewport`.
  - "the Menu key opens the context menu at the current row": the menu's top-left is `itemRect(current)`'s bottom-left, its first item focused; with no current row the view declines and the window's fallback opens the menu below the view (P9).
  - "rows inserted above shift the selection and current"; "rows removed under the current row move current to the next row".
  - "the current row shows the focus ring only while the view has focus and focus is visible" (ring quads counted after Tab vs after a click).
  - "selected rows have the checked state and the inactive tag while the view has no focus"; "focus in a delegate's field keeps the rows active" (P14).
  - test_focus: "focusWithinChanged follows focus into and out of a subtree" (P14).
  - "removing the view from an activated handler is safe" (ASan).
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `ItemView::setSelectionMode`.
- [ ] **Step 3: Implement** as specified.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build -R "item|list|menu|focus" --output-on-failure`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_item_view_input.cpp,*test_list_view.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): item view selection, keyboard and gamepad navigation, double-click activation, type-ahead and row context menus`

---

### Task 9: TreeView

**Files:**
- Create: `include/widgetbox/tree_view.hpp`, `src/core/tree_view.cpp`, `tests/core/test_tree_view.cpp`
- Modify: `src/core/themes_builtin.cpp`, `widgets.wbtheme`, `test_theme_file_examples.cpp`, `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`

**Interfaces:**
- Consumes: Tasks 6-8 (`TreeModel`, `TreeStore`, `ItemView` and its protected hooks).
- Produces (tree_view.hpp): `class TreeView : public ItemView`:
  - `TreeView();` `TreeView& setModel(std::shared_ptr<TreeModel>)`, `TreeModel* model() const`.
  - `void expand(ItemKey, bool recursive = false)`, `void collapse(ItemKey, bool recursive = false)`, `void toggle(ItemKey)`, `bool isExpanded(ItemKey) const`. Expansion is remembered per key, also for items not shown yet (shown expanded when their parent expands).
  - `TreeView& setIndent(float)` (default 16), `TreeView& setExpandOnDoubleClick(bool)` (default true), `std::optional<ItemKey> parentOf(ItemKey) const` and `std::optional<std::size_t> depthOf(ItemKey) const` (shown items only).
  - `Signal<ItemKey> expanding, expanded, collapsed;` with `onExpanding`, `onExpanded`, `onCollapsed`. `expanding` is emitted before the children are read, so a lazy model fills them in its handler; it is emitted for every item whose children are read, including remembered-expanded descendants restored by a parent's expansion (P18).
  - Re-declares `setTooltip`, `onScrolled`, `onSelectionChanged`, `onCurrentChanged` and `onActivated` returning `TreeView&` (P17).
  - Keys are the model's ids. The flattened list holds, per shown row, the key, depth and a `hasChildren` read at bind and cached (`expand()` reads only `childCount` and `child`, P18); a key-to-row map is rebuilt lazily after a splice. Collapsing removes the descendant rows, deselects them and moves current to the collapsed item. Children inserted under a shown, expanded parent are spliced in place (with their remembered expansion); under a collapsed parent only its branch arrow updates. Removed items leave the selection and the expansion set. `reset` rebuilds from the root and clears selection and current.
  - Keys: Right expands a collapsed parent, else moves to the first child; Left collapses an expanded parent, else moves to the parent. A press on the branch arrow (`TreeRow::branch`, 12 square at `depth * indent` inside the padding; touch on the Up), taken through `handleItemPress` (P16), toggles it without changing the selection; with Alt it expands or collapses the whole subtree. A double click on a parent toggles it (when enabled) and emits `activated`.
  - typeName `"TreeView"`, `Role::TreeView`, rows `"TreeRow"`; a row's content starts at `(depth + 1) * indent` inside its padding.
- Built-in rules (and widgets.wbtheme, triples `{"TreeView", "", ""}`, `{"TreeRow", "", ""}`, `{"TreeRow", "inactive", ""}`, `{"TreeRow", "", "branch"}`): as ListView and ListRow with `TreeView`/`TreeRow` (no `transitionSeconds`, P13), plus `TreeRow::branch {foreground textMuted}`, `TreeRow::branch:hover {foreground text}`.

- [ ] **Step 1: Write the failing tests** (`test_tree_view.cpp`; a TreeStore with A (A1, A2, A3 (A3a)) and B):
  - "a tree shows top-level items collapsed": `count() == 2`.
  - "expanding inserts the children below their parent at depth 1": `expand(A)`: `count() == 5`, the row after A shows A1 with `depth() == 1`; `expanded(A)` once.
  - "expanding emits expanding first so a lazy model can fill the children".
  - "collapsing removes the descendants, deselects them and moves current to the collapsed item".
  - "re-expanding restores the expansion of descendants".
  - "Right expands then moves to the first child, Left collapses then moves to the parent".
  - "a click on the branch arrow toggles without changing the selection"; "Alt+click on the arrow expands the whole subtree".
  - "a double click on a parent toggles it and activates it"; with `setExpandOnDoubleClick(false)` it only activates.
  - "children inserted under an expanded parent appear in place"; "children added under a collapsed parent only show its branch arrow".
  - "removing an item removes its visible subtree and its selection".
  - "selection keys are item ids and survive expanding above them".
  - "rows indent by depth": with a Label delegate, A3a's `content()->bounds().x == row.x + padding.left + 3 * 16` (P12).
  - "a 100000-item tree expands with O(children) model calls and scrolls binding only visible rows": a counting TreeModel with 100000 children under one node: `expand()` alone calls `childCount` once, `child` 100000 times and `hasChildren` and `text` 0 times (the model overrides `hasChildren` and counts it); after `update(0)`, one-row scroll steps call `text` and `hasChildren` at most 3 times each.
  - "a reset rebuilds from the root and clears the selection".
  - "removing the tree from an expanding handler is safe" (ASan).
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `widgetbox/tree_view.hpp`.
- [ ] **Step 3: Implement** as specified, plus the rules in all three places.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build -R "tree|theme" --output-on-failure`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_tree_view.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): TreeView over a TreeModel with lazy expansion, incremental updates and tree keys`

---

### Task 10: data_views example, mobile list smoke, docs, dispositions, CI

**Files:**
- Create: `examples/data_views/main.cpp`
- Modify: `examples/CMakeLists.txt` (`widgetbox_data_views`, desktop only, `data_views` in the smoke-test loop), `tests/mobile/smoke_app.cpp`, `tools/mobile/android_smoke.sh`, `README.md`, `docs/guides/theming.md`, `docs/superpowers/notes/2026-10-21-layer1a-followups.md`

**Interfaces:**
- Consumes: everything above; no new library API (if the example needs one, that is a gap in an earlier task: fix it there).
- The example: `wb::App` with `themes::editorDark()`; a horizontal Splitter with a TreeView (a `TreeStore` "Project" of folders three levels deep with 2000 leaves) and a `ListView` of 100 000 `StringListModel` rows (`Multi`), a status Label showing the selection count and the last activated item; a context menu on the list (Copy Name, Delete, bound to commands; Delete removes the selected rows from the model).
- The smoke run (`WIDGETBOX_APP_SMOKE_ITERATIONS=3`) drives queued real input (positions times `ctx.userScale()`, as editor_shell does) and returns 1 on a failed check: click the first tree row, Right expands it, a double click (Down `clicks` 1, Up, `update(0.05)`, Down `clicks` 2, Up) on a child activates it; click list row 3 and Shift-click row 6 (4 selected); 10 wheel notches scroll the list; End makes the last row current and shown; the Menu key opens the list's context menu and Delete removes the 4 rows; a touch pan (Down, Moves, Up) scrolls the list.
- Mobile smoke: `smoke_app.cpp` gains a ListView of 10 000 rows in the band between the tap button and the probe field, logging `WB_SMOKE list-scrolled` once its offset passes one row; `android_smoke.sh` sends one `input swipe` over that band after the tap step and waits for the marker (the iOS script has no touch driver: the mobile guide lists it as manual).
- README: the Layer 2b-1 widget and service list. theming.md section 2's parts table gains ListView, ListRow, TreeView, TreeRow (`branch`), the `inactive` row tag and the ScrollArea focus ring. Notes: update the 2b rows of the "Layer 2a-1 follow-up dispositions" table in place (keyboard scrolling, double-click timing) and add rows for the "From Layer 2a" items 2b-1 closed (Splitter item 4, modalLost, Menu key in virtualized views, fluent helpers); add a "From Layer 2b-1" section for anything new. Duplicate no row.

- [ ] **Step 1: Write the example and register the smoke test.** `ctest --test-dir build-clang -R example_data_views` fails until it builds and runs.
- [ ] **Step 2: Implement** the example and the mobile smoke change.
- [ ] **Step 3: Update the docs and the notes** as listed. Document the accepted behaviours: a tap that stops a fling clicks nothing (P7); a ScrollArea that stops qualifying for keyboard scrolling keeps focus until it moves; a ScrollArea's inset focus ring is drawn under its content, so opaque content hides it (P5); row heights are uniform; rows have no style transition (P13).
- [ ] **Step 4: Verify.** `grep -nE '(->|\.)(measure|arrange)\(' src/core/*.cpp`: the new views appear only through the cached forms. Then `ctest --test-dir build --output-on-failure`, `ctest --test-dir build-clang`, `ctest --test-dir build-text-asan`, `ctest --test-dir build-asan-sdl3`, `cmake -DJOB=default -P tools/ci/run.cmake`, `cmake -DJOB=tsan -P tools/ci/run.cmake` and `cmake -DJOB=android -P tools/ci/run.cmake` (the only device step: the swipe marker must appear).
- [ ] **Step 5: Commit.** `feat(examples): data_views example with a tree and a 100k-row list; mobile list smoke; docs and follow-up dispositions for Layer 2b-1`

---

## Follow-up disposition (2b)

| Item (notes source) | Where |
|---|---|
| Keyboard scrolling of a ScrollArea with no focusable descendant (1e-1 final review; 2a table "2b") | 2b-1 Task 3 (focusable viewport, `KeyboardScroll`) |
| Double-click timing from the platform (1e-1 out of scope; 2a table "2b") | 2b-1 Task 2 (`PointerEvent::clicks`, SDL clicks, window count) |
| Splitter "item 4" test does not discriminate (From Layer 2a) | 2b-1 Task 1 (rewritten with a capture outside the Splitter) |
| A throwing `finished` handler skips other lost dialogs (From Layer 2a) | 2b-1 Task 1 (`Context::deferError`) |
| Sticky table header must be a sibling of the clipping viewport (From Layer 2a) | 2b-2 Task 1 (`TableView` = `TableHeader` + `TableBody`) |
| Menu key / Shift+F10 in virtualized views (From Layer 2a) | 2b-1 Tasks 5 and 8 (`showContextMenuAt` at the current row) |
| Uneven fluent `onX` helpers (From Layer 2a) | 2b-1 Task 1 (rule and sweep) |
| Virtualization core, tree view (design §6 2b) | 2b-1 Tasks 5-9 |
| List/table with sortable, resizable columns; thumbnail grid; drag and drop (design §6 2b) | 2b-2 |
| Performance test: 100k-row tree and table scrolling (design §8) | 2b-1 Tasks 7, 9 (counted); 2b-2 Tasks 1-2 (table) |
| Variable row heights, list/tree rubber-band selection, overscroll bounce | Out of scope (Decisions) |

---

## Revision log

Preflight rulings (`.superpowers/sdd/2026-10-24-layer2b-list-tree/preflight.md`) applied to this plan.

- P1: the throwing-`finished` test hides, then `CHECK_THROWS_AS(update(0))`, then `CHECK_NOTHROW(update(0))` (Task 1).
- P2: click-count tests route each Down with an update whose dt is the gap (`update()` advances time before routing) (Task 2).
- P3: the SDL test case drops the `sdl3: ` prefix ctest adds and asserts `mods.shift` via `SDL_SetModState` (Task 2).
- P4: a mouse or pen Down bubbling unconsumed to a focusable ScrollArea focuses it (Labels are hit-test visible, so `routePointer` never focuses it) (Decisions, Task 3).
- P5: a ScrollArea's inset ring is drawn under its content: accepted and documented (Task 10).
- P6: the fling test routes the Up with `update(0.01)`; velocity from the Moves in the 0.1 s before the Up (Task 4).
- P7: while flinging, `claimsPointerAt` claims touch, so the stopping tap clicks and selects nothing; new test; doc line changed (Decisions, Task 4, Task 10).
- P8: round 2 runs for windows that are dirty or have pending `afterLayout` requests after round 1's hooks; round-2 hook requests wait (Decisions, Task 5).
- P9: Menu key with no current row: the view declines and the window fallback opens the menu below the view (Decisions, Task 8).
- P10: the default row height test includes the `kIconSize` floor (editorDark 16 + 4) (Task 7).
- P11: parked items are hidden; parking only in `afterLayout`/handlers; test "Tab never reaches a parked row's content" (Decisions, Task 7).
- P12: `ViewItem::arrange` places `content()` with `arrangeCached` after the leading inset; the indent test reads a Label delegate's bounds (Tasks 7, 9).
- P13: no `transitionSeconds` on ListRow/TreeRow (rows are recycled) (Decisions, Tasks 7, 9, 10).
- P14: protected `Widget::focusWithinChanged(bool)` drives the `inactive` tag; `widget.hpp`, `focus.cpp`, `test_focus.cpp` added to Task 8 (Decisions, Task 8).
- P15: test name without `;` (Task 8).
- P16: protected `ItemView::handleItemPress(index, PointerEvent)` before selection; TreeView's branch arrow uses it (Tasks 8, 9).
- P17: TreeView re-declares `setTooltip`, `onScrolled`, `onSelectionChanged`, `onCurrentChanged`, `onActivated` (Task 9).
- P18: `hasChildren` read at bind, not at expand; `expanding` emitted for restored descendants too; the 100k count is taken around `expand()` alone (Task 9).
- P19: performance stays counted, not timed (spec §8 "frame budget" argued by 2a-1's ruling); no plan change.
- P20: the ListView rule spells "no ring" as `FocusRing{}` (Task 7).
- P21: `ItemView::afterLayout` chains to `ScrollArea::afterLayout` (Task 7).

- Controller ruling (Task 6): `SelectionMode::None` renamed `NoSelection` — X11 defines a `None` macro and the project convention (draw.hpp `Invalid`, widgets.hpp) is to avoid the name rather than push_macro it.
- Controller ruling (Task 8): `currentChanged` is `Signal<std::optional<ItemKey>>`, emitting nullopt when the current row goes from some to none (reset, last row removed, model cleared); TreeView and 2b-2 TableView forward it as such.
