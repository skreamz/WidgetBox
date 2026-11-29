# WidgetBox Layer 4b: Long Press and Touch Selection (long-press context menus, word selection, handles, caret drag and the edit bar) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:**
- A touch held still on any widget opens its context menu: the same `Menu`, through the same `Window::openContextMenu` path, that a secondary click opens.
- A touch held still on text selects the word under it and shows two selection handles and an edit bar (Cut, Copy, Paste, Select All, and More when a context menu applies). It works in `TextField`, `TextEdit` and the code editor (a `TextEdit` with `wb::code::CodeEditor` attached), including read-only text and the code gutter. Today touch never selects (`text_field.hpp:54`, `text_edit.hpp:284`).
- Dragging after the hold extends the selection by words. Dragging a handle moves that end. A tap in a focused editable field shows a caret handle that drags the caret (no magnifier). Tapping the caret handle shows the edit bar with Paste.
- Handles and the edit bar never cover the text they select, follow the text when it scrolls, and are restyleable through the theme.
- Haptics where native apps use them: Medium when a hold is recognised, Selection when a handle is grabbed.

(Layer 4 design §6 "4b", goal 1's first two points, goal 3's "selection handle grabbed", §6 "Platform behaviour defaults" for the selection-handle placement, §4's touch anti-goals.)

**Architecture:**
- **A built-in touch hold in the window, not a recogniser.** `Window::routePointer` arms one hold per touch finger at its Down, only when something on the Down's path wants it: a widget whose new `acceptsTouchHold(point)` is true (the text widgets), or a context menu for the target (`contextMenuFor`). Arming adds one `Context::addTimer` deadline at `GestureSettings::longPressSeconds`. With nothing on the path, nothing is armed and routing is unchanged.
- **It joins 4a's arbitration as the lowest-priority participant.** A Move past the slop, a claim (a ScrollArea pan, a drag start), a recogniser winning the finger, a second finger, the target becoming unavailable, `suspend()`, and a `LongPressRecognizer` tracking the finger all disarm it. When it fires, it claims the finger the way a winning recogniser does (4a rule 2: the recognisers fail, the ScrollAreas forget it, the widgets holding it get one `Cancel`).
- **One shared touch-selection controller.** `detail::TouchSelection` (new, `src/core/touch_selection.*`) owns the handles and the edit bar for one text widget. It talks to its widget through a small adapter interface (`detail::TouchSelectionHost`) that `TextField` and `TextEdit` implement. The handles and the bar are overlay widgets (`detail::SelectionHandle`, `detail::EditBar`, both `Popup`s that never take focus and are never light-dismissed), styled by the theme types `SelectionHandle` and `EditBar`.
- **Positions follow the layout.** The controller re-places its overlay widgets from the host's `afterLayout`, through `Popup::moveNear` (no raise), the way `TextEdit::openPopupAt` already follows a moving position.

**Tech Stack:** As 4a: the C++26 common subset, CMake 4.4, Ninja, doctest 2.4.12; SDL 3.4.18 (lavapipe builds against Ubuntu's 3.4.2); NDK r30, Gradle (`platform/android`), Xcode (iOS 15 simulator). No new dependency.

**Spec:** `docs/superpowers/specs/2026-11-29-layer4-mobile-polish-design.md` (approved 2026-11-29). The overall design (`docs/superpowers/specs/2026-10-21-widgetbox-design.md`) and 4a's guarantees (`include/widgetbox/gesture.hpp` rules 1–8, `docs/guides/gestures.md`) still bind.

**Depends on** `main` at 684e30d (4a merged, CI green on all twelve jobs). The branch is `layer4b`.

## Global Constraints

- **Language and libraries:**
  - C++26, the subset all target compilers support.
  - The iOS 15 and NDK bans: no `std::filesystem`, `std::format`, `std::regex`, float `from_chars`/`to_chars`, `atomic::wait`, `barrier`/`latch`, `std::expected` or `std::span::at`, and no C++23 library feature missing from the NDK's or Apple's libc++.
  - MIT; ASCII-only public headers; `-Werror`. Every new target calls `wb_set_warnings`.
  - doctest test names contain no `;`. No enumerator is named `None` (X11).
  - No new enumerator in `PointerAction` (it would break users' exhaustive switches under `-Wswitch -Werror`).
- **The core takes no OS calls.** The hold, the selection controller, the handles and the bar live in `widgetbox::core`. The handle placement's platform default comes from `PlatformBackend::gestureDefaults()` (`src/sdl3/platform.cpp:432`).
- **Timing:**
  - Bounds are counted, never wall-clock, in tests. The hold and the caret handle's hide run on `Context::addTimer` and the frame clock.
  - Nothing polls. Every timer this layer adds ends: a window at rest, with or without a selection shown, has `timeUntilNextTimer() == nullopt` (the caret blink aside: unfocus the field in that test, or measure with the field unfocused).
- **Traps CI has already caught:**
  - No range-for over a member or `.at()` of a temporary (clang-20 `-Wdangling-gsl`): bind to a local first.
  - No `int += bool` (MSVC): `static_cast<int>`.
  - No `%zu` in `SDL_Log` (MinGW): cast to `unsigned long long`, `%llu`.
  - Zero-allocation tests warm up by running the whole measured script once (MSVC vectors grow 1.5x).
  - GCC `-Wshadow` ≈ MSVC C4458: never name a local after a member, inherited or of an enclosing class. In `Widget` subclasses that rules out `focused`, `blurred`, `destroyed`, `pressed`, `released`, `held`, `moved`, `scrolled`, `left`, `backRequested`; in `TextEdit` also `edited`, `selectionChanged`, `gutterPressed`, `viewChanged`, `contextMenuOpening`; in `TextField` also `changed`, `submitted`; in `Popup` subclasses also `closed`.
  - No implicit narrowing: `static_cast` where float meets double or int.
  - No SDL symbol newer than 3.4.2 without `SDL_VERSION_ATLEAST(3, 4, 3)`.
- **Android:**
  - Android testing runs only through `cmake -DJOB=android -P tools/ci/run.cmake`, on the isolated `widgetbox-test` emulator (port 5580).
  - Never run a bare adb. Never touch emulator-5554, emulator-5556 or device 3B15AB00E3K00000. Never move, rename or delete an AVD.
- **Local test jobs:**
  - `cmake -DJOB=<default|tsan|libcxx|lavapipe|nocode|android> -P tools/ci/run.cmake`; the gcc-15 proxy adds `-DCC=gcc-15 -DCXX=g++-15 -DBUILD_DIR=build-ci-gcc15`.
  - Iterate in `build-ci-default` only. Single files: `build-ci-default/tests/widgetbox_core_tests -sf="*<file>.cpp"`, `build-ci-default/tests/widgetbox_code_tests -sf="*<file>.cpp"`, `build-ci-default/tests/widgetbox_alloc_tests`, `build-ci-default/tests/widgetbox_sdl3_tests`.
  - Never push or trigger a workflow from a task.
- **Verification:**
  - Confirm `cmake --build <dir>` exited 0 before trusting ctest (stale binaries pass). Use `--no-tests=error`.
  - UBSan reports do not fail tests: log sanitizer output, check the exit code, `grep -c "runtime error"`, and for TSan `grep -c "WARNING: ThreadSanitizer"`.
  - Report anything not run as **not run**.
- **Existing behaviour is the default.** Mouse and pen behaviour does not change anywhere. Every existing test passes unchanged, with no edits to its assertions. The only intended changes are these, each pinned by a test of its own:
  1. A touch held `longPressSeconds` within `touchSlop` on a widget with a context menu opens that menu (Task 1). Before 4b it did nothing.
  2. A touch held on text in a `TextField` or `TextEdit` selects (Tasks 4–6). A touch tap still puts the caret where it lifts, and a touch pan still scrolls, exactly as before.
  3. A touch tap that places the caret in a focused, editable field shows a caret handle (Tasks 4–5).
  - If an existing test breaks, the cause is a bug in the new code, not the test; the one exception allowed is a test that holds a touch still for `longPressSeconds` on a widget with a context menu or on text and asserts that nothing happens. Report any such test by name with its reasoning before touching it.
- **Lifetime:**
  - Every new signal handler and virtual call runs inside a `Context::DispatchGuard`. A widget removed from its own handler is removed after the dispatch.
  - The hold's timer is cancelled with its window, its target's removal, and `suspend()`.
  - The overlay widgets are owned by the window's overlay and removed with their text widget (and moved with it to another window, as `TextEdit`'s own menu is, `text_edit.hpp:469-471`).
  - A text widget hidden, disabled, blurred, moved or removed while a selection is shown hides its handles and bar at once, with no signal.

## Review Focus

1. **A hold that fires while the text under it changes.**
   - Case: a `changed` handler or a timer edits or replaces the text between the Down and the deadline; the document is reset (`setText`) while handles are shown; `setDocument` replaces it.
   - Expected: the word is looked up at the deadline in the current text; handles are re-placed or hidden on the next layout; no stale `TextPosition` is ever dereferenced; ASan clean.
   - Test (Task 5): "setText while handles are shown hides them and a stale handle drag does nothing".
2. **Edge text.**
   - Cases: an empty field; a hold on whitespace, past the end of a line, or below the last row; a word of combining marks or an emoji ZWJ sequence; a password field.
   - Expected: empty or whitespace: the caret goes there and the bar shows Paste and Select All (no handles); clusters are never split (selection ends on caret stops); a password field selects all, and its bar has no Copy or Cut.
   - Tests: Task 4 "a hold on whitespace or in an empty field shows paste without a selection", "a password field selects all and offers no copy"; Task 5 "a hold on an emoji sequence selects whole clusters".
3. **The bar and handles near the window's edges.**
   - Cases: a selection on the first visible row (no room above for the bar); a selection at the window's right edge; a keyboard-sized short window; a selection scrolled half out of view.
   - Expected: the bar flips below the handles, is clamped into `contentRect()`, never covers the selected row; a handle whose end is scrolled out of the text box hides, and comes back when it scrolls in.
   - Tests (Task 3): "the bar flips below the selection when there is no room above", "a handle outside the text box hides and returns".
4. **Two fingers.**
   - Cases: a second finger lands while the first is held (before and after the deadline); a second finger lands on a handle while the first drags the other.
   - Expected: before the deadline the hold disarms (a second finger cancels a one-finger gesture); after it the first finger's selection drag ends where it is; each handle is dragged by at most one finger, and a second finger on the other handle drags it independently.
   - Tests: Task 1 "a second finger before the deadline disarms the hold"; Task 3 "two fingers drag the two handles independently".
5. **The tree changing mid-hold or mid-drag.**
   - Cases: the field removed from a `changed` handler fired by a Cut from the bar; a modal pushed while a handle drags; the field moved to another window with handles shown; the window destroyed with the bar open.
   - Expected: overlay widgets go with the field; the drag stops silently; no leak; ASan and LSan clean.
   - Tests: Task 3 "removing the host from an edit bar action leaves no overlay widget"; Task 5 "moving a TextEdit to another window with handles shown moves nothing stale".

---

## Decisions

### D1. Names

- `Widget` (protected virtuals, `widget.hpp`):
  - `virtual bool acceptsTouchHold(Vec2 point) const` — default false. Point in this widget's frame. Asked at a touch Down, target first, then each ancestor; no user code, no side effect.
  - `virtual void touchHeld(const PointerEvent& e)` — default nothing. Called at the deadline on the innermost widget whose `acceptsTouchHold` was true, after the window gave it the finger's capture. `e` is the finger's last event (its Down or last Move) mapped to this widget's frame, with `action` as received. The widget's handleEvent then gets the finger's later Moves, its Up or its Cancel.
  - `virtual void touchContextPress(Vec2 point)` — default nothing. On the menu path, called on every widget from the hit target up to the menu's owner, innermost first, before the menu opens: do here what a secondary press does in handleEvent. `ItemView` selects the pressed row as its button-2 Down does (`item_view.cpp:1289`); `TextEdit` puts its caret as its button-2 Down does (`text_edit.cpp` "A secondary press on the text outside every non-empty selection"). User code may run (selection signals).
- `GestureSettings` gains `SelectionHandles selectionHandles = SelectionHandles::Teardrop;` with `enum class SelectionHandles : std::uint8_t { Teardrop, Lollipop };` in `gesture_settings.hpp`.
- Internal (`src/core/touch_selection.hpp`, namespace `wb::detail`): `TouchSelectionHost`, `TouchSelection`, `SelectionHandle`, `EditBar`.
- Theme types: `SelectionHandle` (parts: none; `background` = the knob and stem colour, `radius` = the knob radius, `skin`/`mark` restyle as for any widget) and `EditBar` (the bar's own `background`, `radius`, `padding`, `shadow`, `border`; part `item` for each action: `foreground`, `padding`, `background` per state Hovered/Pressed; part `separator`: `background`, width 1).
- Edit bar labels, exactly: `Cut`, `Copy`, `Paste`, `Select All`, `More`.
- Constants: `TouchSelection::kHandleHitRadius = 22` (layout units: a 44-unit touch target), `kCaretHandleSeconds = 4.0`, `kBarGap = 8`.

### D2. The hold (Task 1)

- **Arming.** At a touch (only `PointerType::Touch`) button-0 Down, after its dispatch and after the arena joins (`input.cpp` Down case), the window walks from the hit target to the root, stopping at the modal region's edge as `openContextMenu` does (`input.cpp:581-588`). At each widget `w`, with the point mapped to `w`'s frame:
  - `w->acceptsTouchHold(local)` true → arm a **handler** hold on `w`; stop.
  - `w->contextMenuFor(target, local)` engaged: a non-null menu that `openContextMenu` would accept → arm a **menu** hold; null (the widget opens nothing here) → stop without arming.
  - A pen or mouse Down never arms. A Down that a popup's light dismiss swallowed never arms.
- **Disarming** (cancel the timer, forget the hold; nothing observable): the finger's Up or Cancel before the deadline; a Move whose position is more than `touchSlop` from the Down (window layout units); any other pointer's Down in the window; the arena claims or a recogniser wins the finger (4a rule 2/7: a ScrollArea pan capture, a drag start); the target or the handler becomes unavailable (hidden, disabled, removed, moved to another window, left outside a new modal); `Context::suspend()`.
- **At the deadline**, in order:
  1. A `LongPressRecognizer` tracking the finger (Possible or Began) → disarm. The app's long press wins.
  2. **Handler hold:** drop the finger's pending drag press if any (as a winning long press does, 4a rule 7); claim the finger (the arena's `claimed`, every ScrollArea from the target to the root `forgetTouch`es it); move its capture to the handler (`Context::moveCapture`: the old capturer gets `Cancel`, the release is no click); `Context::haptic(HapticFeedback::Medium)`; `handler->touchHeld(e)` inside a `DispatchGuard`.
  3. **Menu hold with a pending drag press for the finger** (the Context's drag press, or an item view's touch row drag): no menu now. The hold becomes **at-Up**: the drag still starts if the finger moves past the slop (and the hold is then forgotten); an Up with no drag started opens the menu (step 4) at the Up's position instead of delivering the Up. So a long press then drag drags a row; a long press then lift opens its menu.
  4. **Menu hold:** re-resolve the menu as `openContextMenu` does; if none would open now, disarm with no effect (the finger's Up then clicks as usual). Otherwise: claim the finger as in step 2 and drop its capture so its remaining events are ignored until its Up (the capturer and its ancestors get one `Cancel`); `haptic(Medium)`; call `touchContextPress(local)` from the target up to the menu's owner inside a `DispatchGuard`; re-check the target and the menu (a handler may remove either: then nothing opens); `openContextMenu(target, lastPos, false)`. Lifting the finger activates no item; the menu is used by a new tap.
- `contextMenuFor` and `acceptsTouchHold` are called only at the Down and at the deadline. A hold costs one timer and one small record per finger; the records live in a member vector that keeps its capacity.

### D3. Touch selection (Tasks 3–6)

- **Hold on text** (`touchHeld`): the field takes focus if it lacks it (as a tap does); the primary selection becomes the word at the point (the same word rule as a double click: `TextField::selectWordAt`, `TextEdit`'s `wordAt`); a `TextEdit` with several selections keeps only that one. Then two handles and the edit bar show.
  - On whitespace, past a line's end, below the last row, or in empty text: the caret goes there (nearest stop), no handles, the bar shows Paste (editable only) and Select All. A read-only field with empty text shows nothing.
  - A password `TextField`: select all; the bar offers no Copy and no Cut.
- **Drag after the hold** (the same finger, before its Up): the selection extends by words from the held word, both ways, as a double-click drag does (`dragUnit == 1` in `TextEdit`). A `TextEdit` auto-scrolls near the viewport edge as a mouse drag does (`armAutoScroll`); a `TextField` scrolls horizontally to keep the moving end visible. The bar hides during the drag and shows again at the Up.
- **Handles.**
  - Teardrop (Android, desktop touch, the bare `Context` default): a knob of `radius` hanging below the end's row, its point at the bottom of the caret line; the start handle leans left, the end handle right, a caret handle is centred.
  - Lollipop (iOS): a 2-unit stem over the end's row height; the start's knob above the row's top, the end's knob below the row's bottom. No caret handle in Lollipop mode (iOS has none): a tap still places the caret, and a hold on the caret drags it (the handler hold's drag moves the caret instead of selecting when the hold began on the caret position with no selection).
  - Neither covers the selected text. The hit area is a circle of `kHandleHitRadius` around the knob's centre, above the text in the overlay, so it wins Downs there.
  - Dragging a handle (one finger per handle): the end follows the finger minus the grab offset (the finger's offset from the end's point at the Down), snapped to caret stops; the two ends never cross (the selection keeps at least one stop). Auto-scroll as for the drag after the hold. `haptic(Selection)` at the grab.
  - A handle whose end is outside the field's visible text box is hidden and does not hit-test; it comes back when the end scrolls into view.
- **Caret handle** (Teardrop only): after a touch tap places the caret in a focused, editable field, a caret handle shows below the caret. Dragging it moves the caret (no selection). Tapping it toggles the bar (Paste, Select All). It hides `kCaretHandleSeconds` after the last touch on it or the tap that showed it, and at once on typing, a key, a mouse or pen press, blur, or any selection change not made by it.
- **The edit bar.**
  - Items, in order, each only when it applies: Cut (editable, non-empty selection, not password), Copy (non-empty selection, not password), Paste (editable and the platform clipboard non-empty: `PlatformBackend::clipboardText()`; without a platform, never), Select All (the selection is not already everything), More (a context menu would open for the field: `contextMenuFor` from the field up, as D2 resolves it).
  - Each item runs as input does (`TextEdit`: through `menuAction`, so `edited` and `selectionChanged` follow; `TextField`: the same functions shortcut keys call). Cut and Paste hide the handles and bar and show the caret handle; Copy hides the bar and keeps the selection and handles; Select All re-places the handles and the bar; More hides the bar and opens the context menu below the selection's first row (`Menu::showAt` at the bar's position).
  - Placement: centred above the selection's first visible row, `kBarGap` above the start handle's top (Lollipop knob) or the row's top; when there is no room above inside `contentRect()`, below the end handle's knob plus `kBarGap`; then clamped into `contentRect()`. It never covers the selected rows that are visible.
  - It never takes focus: pressing an item leaves focus, the selection and text input on the field. It is not dismissible: the controller hides it on a tap elsewhere in the field (that tap also places the caret, as before), a tap outside the field, typing, blur, Escape or Back (consumed while the bar shows), a scroll starting (and shows it again when the scroll and its fling end).
- **Mouse and pen:** a mouse or pen press anywhere hides the handles, the bar and the caret handle; mouse and pen selection behaviour is unchanged.

### D4. The code editor and its gutter (Task 6)

- `CodeEditor` adds nothing of its own: the behaviour comes from `TextEdit`. Its context menu items (2f's "Go to Definition", added through `contextMenuOpening`) are reached through More.
- A hold on the line-numbers column selects that line with its line break (as a primary press there does) and shows handles and the bar.
- A hold on any other gutter column (folding, markers) emits `gutterPressed(columnId, line, e)` with `e` the finger's event and `e.button == 2`, so a host that opens its own gutter menu on a secondary press (`text_edit.hpp:476`) does so on touch. Nothing else happens; no handles.

### D5. Platform defaults (Task 3)

- `GestureSettings::selectionHandles`: iOS `Lollipop`; Android and desktop `Teardrop`. `operator==` stays defaulted. `Context::setGestureSettings`'s sanitising rejects nothing new (any enumerator is valid).

---

## File Structure

- `include/widgetbox/widget.hpp` — the three protected virtuals (D1).
- `include/widgetbox/gesture_settings.hpp` — `SelectionHandles`, the new field.
- `include/widgetbox/context.hpp` — `Window`'s private hold records and their helpers.
- `src/core/input.cpp` — arming, disarming and the deadline (D2).
- `src/core/touch_selection.hpp`, `src/core/touch_selection.cpp` (new) — the controller, the handles and the bar.
- `src/core/themes_builtin.cpp` — the built-in `SelectionHandle` and `EditBar` rules for every built-in theme.
- `src/core/text_field.cpp`, `include/widgetbox/text_field.hpp` — the host adapter and the touch paths.
- `src/core/text_edit.cpp`, `src/core/text_edit_popups.cpp`, `src/core/text_edit_detail.hpp`, `include/widgetbox/text_edit.hpp` — the same for `TextEdit`, the gutter hold.
- `src/core/item_view.cpp`, `include/widgetbox/item_view.hpp` — `touchContextPress`.
- `src/sdl3/platform.cpp` — the handle default.
- Tests: `tests/core/test_touch_hold.cpp`, `tests/core/test_touch_selection.cpp`, `tests/core/test_text_field_touch.cpp`, `tests/core/test_text_edit_touch.cpp`, `tests/code/test_code_touch.cpp`, `tests/alloc/test_alloc_touch_selection.cpp`, plus additions to `tests/core/test_gesture_settings.cpp`, `tests/sdl3/test_platform_gestures.cpp` and `tests/core/test_theme.cpp`. Every new file is added to its target in `tests/CMakeLists.txt`.

---

### Task 1: The touch hold and long-press context menus

**Files:**
- Modify: `include/widgetbox/widget.hpp`, `include/widgetbox/context.hpp`, `src/core/input.cpp`, `src/core/gesture_arena.hpp`/`.cpp` (only if a query is missing: whether a `LongPressRecognizer` tracks a pointer), `src/core/item_view.cpp`, `include/widgetbox/item_view.hpp`, `src/core/text_edit.cpp` (only `touchContextPress`)
- Create: `tests/core/test_touch_hold.cpp`

**Interfaces:**
- Produces: `Widget::acceptsTouchHold`, `Widget::touchHeld`, `Widget::touchContextPress` (D1), with the semantics of D2. Tasks 4–6 override them.

- [ ] **Step 1: Write the failing tests** in `tests/core/test_touch_hold.cpp`, using the `touch`/`hold` helpers and `Rig` shape of `tests/core/test_gestures.cpp` (copy them; `longPressSeconds` 0.5 on the bare Context):
  - "a touch held on a widget with a context menu opens it at the deadline": a Panel with `setContextMenu(&menu)`; Down at (50,50); `hold(0.49)` → `!menu.isOpen()`; `hold(0.02)` → `menu.isOpen()`, at the Down point.
  - "a touch held on a button inside a panel with a menu opens the menu and the button does not click": `clicked` count 0 after the Up.
  - "lifting after a long-press menu opens activates no item": the menu's first item is under the finger; Up there → its action count 0, menu still open.
  - "a move past the slop before the deadline disarms the hold": Move by 9 → no menu after 1 s; `ctx.timeUntilNextTimer()` nullopt.
  - "a scroll pan in a ScrollArea disarms the hold": a menu on a row inside a vertical ScrollArea; drag 30 down in 0.2 s, hold → no menu, the area scrolled.
  - "a second finger before the deadline disarms the hold".
  - "a long press recogniser on the path wins over the menu": `LongPressRecognizer` on the panel → Began, no menu.
  - "a tap recogniser on the path fails when the menu opens": `TapRecognizer` on the panel, hold, Up → no tap.
  - "a drag source with a menu drags on hold then move and opens the menu on hold then lift": `setDragSource`; (a) hold 0.6 s then Move 20 → `ctx.dragActive()`, no menu; (b) hold 0.6 s then Up → menu open, no drag.
  - "a list row held opens the list menu with the row selected": a `ListView` with 5 rows and `setContextMenu`; hold on row 2 → row 2 selected, then menu open (the selection happened before `aboutToOpen`).
  - "a menu removed before the deadline opens nothing and the button still clicks at the up".
  - "the target removed before the deadline disarms the hold": no crash, nothing opens, no timer left.
  - "a modal pushed during the hold disarms it".
  - "suspend disarms the hold".
  - "a mouse or pen held still never opens the menu".
  - "nothing is armed where nothing wants a hold": a Down and 1 s hold on a plain Panel → `ctx.timeUntilNextTimer()` nullopt during the hold.
  - "the hold performs a medium haptic": `RecordingHaptics` (as in `test_gestures.cpp:115`) logs exactly `{Medium}`.
  - "a handler hold gives the finger to the handler": a test widget overriding `acceptsTouchHold` (true) and `touchHeld` (records `e.pos`, local frame) inside a ScrollArea; hold → `touchHeld` called once with the Down's local position; the following Moves reach its `handleEvent` and the ScrollArea does not scroll.
  - "a handler removed from its own touchHeld is removed after the dispatch".
- [ ] **Step 2: Run** `build-ci-default/tests/widgetbox_core_tests -sf="*test_touch_hold.cpp"`; they fail (the virtuals do not exist).
- [ ] **Step 3: Implement D2** in `Window` (`input.cpp`), the three virtuals in `widget.hpp` with their doc comments (D1 wording), and `touchContextPress` in `ItemView` (shares the row-selection code its button-2 Down runs; factor it into one private function) and `TextEdit` (shares the secondary press's caret placement). Update `widget.hpp`'s `setContextMenu` comment: a touch held `longPressSeconds` within `touchSlop` opens the menu too (D2), and point to `docs/guides/gestures.md`.
- [ ] **Step 4: Run** the new file and the whole core suite: all pass, none of the existing ones edited.
- [ ] **Step 5: Commit** `feat(input): a touch held still opens the context menu`.

### Task 2: The handle placement setting

**Files:**
- Modify: `include/widgetbox/gesture_settings.hpp`, `src/sdl3/platform.cpp`, `include/widgetbox/sdl3.hpp` (the gestureDefaults comment names the new field per platform)
- Test: `tests/core/test_gesture_settings.cpp`, `tests/sdl3/test_platform_gestures.cpp`

**Interfaces:**
- Produces: `wb::SelectionHandles { Teardrop, Lollipop }`, `GestureSettings::selectionHandles` (D5).

- [ ] **Step 1: Write the failing tests:** "a bare context uses teardrop handles" (`ctx.gestureSettings().selectionHandles == wb::SelectionHandles::Teardrop`); in the sdl3 test, the platform's default is `Lollipop` under `TARGET_OS_IOS` and `Teardrop` otherwise (the test mirrors the compile-time checks, as the 4a test does).
- [ ] **Step 2: Run** them; they fail to compile.
- [ ] **Step 3: Implement** D5.
- [ ] **Step 4: Run** `widgetbox_core_tests -sf="*test_gesture_settings.cpp"` and `widgetbox_sdl3_tests`; pass.
- [ ] **Step 5: Commit** `feat(gesture): the selection handle placement setting`.

### Task 3: The touch-selection controller, handles and edit bar

**Files:**
- Create: `src/core/touch_selection.hpp`, `src/core/touch_selection.cpp`, `tests/core/test_touch_selection.cpp`
- Modify: `src/core/CMakeLists.txt` (or wherever core sources are listed), `src/core/themes_builtin.cpp`, `tests/core/test_theme.cpp`

**Interfaces:**
- Produces (namespace `wb::detail`, all in `touch_selection.hpp`):
  ```cpp
  enum class EditAction : std::uint8_t { Cut, Copy, Paste, SelectAll };
  struct TouchSelectionHost {
      virtual ~TouchSelectionHost() = default;
      virtual Widget& hostWidget() = 0;
      // The primary selection's caret (caretEnd) or anchor end: its caret line, window layout
      // units. With no selection both are the caret.
      virtual Rect endRect(bool caretEnd) const = 0;
      virtual Rect visibleTextBox() const = 0;         // window layout units
      virtual bool hasSelection() const = 0;
      virtual bool selectionIsAll() const = 0;
      virtual bool editable() const = 0;
      virtual bool password() const = 0;
      // Moves one end to the stop nearest `windowPoint`, never crossing the other end (one stop
      // apart at least); caretOnly: there is no selection, move the caret.
      virtual void dragEndTo(bool caretEnd, Vec2 windowPoint, bool caretOnly) = 0;
      // Scrolls toward windowPoint when it is near or past the text box's edge.
      virtual void autoScrollToward(Vec2 windowPoint) = 0;
      virtual void runAction(EditAction a) = 0;  // as input: signals follow
      virtual bool openMoreMenu(Vec2 windowPoint) = 0;  // false: no context menu applies
      virtual bool moreApplies() = 0;
  };
  class TouchSelection {
  public:
      explicit TouchSelection(TouchSelectionHost& host);
      ~TouchSelection();  // removes its overlay widgets (deferred while dispatching)
      void showSelection();   // handles + bar (bar omitted while dragging)
      void showCaretHandle(); // Teardrop only; arms the kCaretHandleSeconds timer
      void showBarOnly();     // the whitespace/empty case: Paste/Select All, no handles
      void hideAll();         // no signal
      void hideBar();
      void setDragging(bool on);  // hides the bar while true, shows it after when a selection is shown
      void relayout();        // from the host's afterLayout: re-place or hide (out of the text box)
      void windowChanged();   // the host moved to another window: recreate the overlay widgets there
      bool barShown() const;
      bool handlesShown() const;
      bool caretHandleShown() const;
      static constexpr float kHandleHitRadius = 22, kBarGap = 8;
      static constexpr double kCaretHandleSeconds = 4.0;
  };
  ```
  `SelectionHandle` and `EditBar` (`Popup` subclasses, `typeName()` `"SelectionHandle"` / `"EditBar"`, `focusOnPress() == false`, never focusable themselves or through a child, `setDismissible(false)`) are declared in the same header for white-box tests; the bar exposes `std::span<const std::string_view> itemLabels() const` and `Rect itemRect(std::size_t) const` (window units) for tests.
- Consumes: `GestureSettings::selectionHandles` (Task 2), `Context::haptic`.

- [ ] **Step 1: Write the failing tests** in `test_touch_selection.cpp` with a fake host (a `Canvas` subclass implementing `TouchSelectionHost` over a fixed line of 10 stops 10 units apart at y 100..116; it records `dragEndTo` and `runAction` calls):
  - "handles hang below the ends in teardrop mode and never cover the row": both handles' rects have `top >= 116`.
  - "lollipop handles put the start knob above and the end knob below": start knob bottom `<= 100`, end knob top `>= 116`.
  - "the bar sits above the selection and lists the actions that apply": labels `{"Cut","Copy","Paste","Select All"}` with an editable host, a non-empty selection and a `FakePlatform` clipboard holding "x"; `{"Copy","Select All"}` read-only; `{"Paste","Select All"}` with `password()`; More appears when `moreApplies()`.
  - "the bar flips below the selection when there is no room above": the row at y 4.
  - "the bar is clamped into the window": a selection at the right edge.
  - "a handle outside the text box hides and returns": move `visibleTextBox` so the end is outside, `relayout()` → `!visible` and no hit; back → shown.
  - "dragging a handle follows the finger minus the grab offset": Down on the end knob 5 units right of its point, Move +30 → `dragEndTo(true, point + 25, false)`.
  - "two fingers drag the two handles independently".
  - "grabbing a handle performs a selection haptic".
  - "tapping a bar item runs its action and leaves focus on the host": a focused host; tap Copy → `runAction(Copy)`, `win.focused() == &host`.
  - "the bar hides while dragging and returns after".
  - "the caret handle hides after four seconds": `hold(3.99)` shown, `hold(0.02)` hidden, `timeUntilNextTimer()` nullopt.
  - "removing the host from an edit bar action leaves no overlay widget": `runAction` removes the host; after `update`, the overlay has no `SelectionHandle` or `EditBar` child.
  - "the overlay widgets are styled by the theme": a theme rule `SelectionHandle { background: #ff0000 }` paints the knob red (RecordingRenderer); `EditBar { background: ... }` likewise. In `test_theme.cpp`: "every built-in theme styles the selection handle and the edit bar" (resolve both types; non-transparent backgrounds).
- [ ] **Step 2: Run** `widgetbox_core_tests -sf="*test_touch_selection.cpp"`; fail.
- [ ] **Step 3: Implement** the controller, the two widgets, and the built-in rules: `SelectionHandle` background = the theme's primary, radius 11; `EditBar` background = the theme's surface-raised token (the one `Menu` uses), radius = the menu's, a shadow as the menu's; `EditBar.item` foreground = the text token, padding 12×8; Hovered/Pressed backgrounds as the menu item's. Painting: the knob is a filled circle (Teardrop: a circle with the quarter toward the end's point squared off; Lollipop: circle + stem).
- [ ] **Step 4: Run** the new file, `test_theme.cpp` and the whole core suite; pass.
- [ ] **Step 5: Commit** `feat(text): selection handles and the edit bar`.

### Task 4: Touch selection in TextField

**Files:**
- Modify: `include/widgetbox/text_field.hpp`, `src/core/text_field.cpp`
- Create: `tests/core/test_text_field_touch.cpp`

**Interfaces:**
- Consumes: Task 1's virtuals, Task 3's `TouchSelection`/`TouchSelectionHost`.
- `TextField` privately owns `std::unique_ptr<detail::TouchSelection>` (null until first used), implements the host through a private nested adapter (not by inheriting the host interface publicly).

- [ ] **Step 1: Write the failing tests** (a 300-unit `TextField` holding "alpha beta gamma", the mono test font, a `FakePlatform`):
  - "a hold on a word selects it and shows handles and the bar": hold on "beta" → `selectedText() == "beta"`, focus on the field, handles and bar shown.
  - "dragging after the hold extends by words": Move onto "gamma" → "beta gamma"; back onto "alpha" → "alpha beta".
  - "a hold on whitespace or in an empty field shows paste without a selection".
  - "a password field selects all and offers no copy".
  - "a tap still puts the caret where it lifts and shows the caret handle": the Layer 2 tap behaviour, plus the caret handle.
  - "dragging the caret handle moves the caret".
  - "in lollipop mode a tap shows no caret handle and a hold on the caret drags it": `setGestureSettings` with `Lollipop`; tap → no caret handle; hold at the caret, Move 30 right → the caret moved, no selection.
  - "tapping the caret handle shows paste".
  - "typing hides the caret handle and the bar".
  - "cut from the bar removes the word and emits changed once".
  - "paste from the bar replaces the selection".
  - "the bar's escape or back is consumed and hides it": Back with the bar shown → bar hidden, `backRequested` not emitted.
  - "a mouse press hides the touch selection and mouse selection is unchanged".
  - "a hold in a field inside a scroll area does not scroll and a quick pan still scrolls".
  - "blur hides everything without a signal".
- [ ] **Step 2: Run** `-sf="*test_text_field_touch.cpp"`; fail.
- [ ] **Step 3: Implement.** `acceptsTouchHold` is true while enabled; `touchHeld` per D3; the existing touch Down/Move/Up paths keep their behaviour and gain the caret-handle show at the tap's Up. Replace `text_field.hpp:54`'s "Touch never selects (long-press selection is Layer 4)" with the new behaviour, in the header's style.
- [ ] **Step 4: Run** the new file and the whole core suite (including `test_text_field.cpp` unchanged); pass.
- [ ] **Step 5: Commit** `feat(text): touch selection in TextField`.

### Task 5: Touch selection in TextEdit

**Files:**
- Modify: `include/widgetbox/text_edit.hpp`, `src/core/text_edit.cpp`, `src/core/text_edit_popups.cpp`, `src/core/text_edit_detail.hpp`
- Create: `tests/core/test_text_edit_touch.cpp`

**Interfaces:**
- Consumes: Tasks 1 and 3. The adapter lives in `TextEdit::Impl`. More opens the TextEdit's context menu (refilled, `contextMenuOpening` emitted, as a context click does) through `Window::openContextMenu(self, point, false)`.

- [ ] **Step 1: Write the failing tests** (a 400×200 `TextEdit` with 40 lines "line N word N", the mono test font, a `FakePlatform`):
  - "a hold on a word selects it and shows handles and the bar".
  - "a hold collapses several selections to the held word".
  - "dragging after the hold extends by words across lines and auto-scrolls": drag below the viewport; `hold` frames → `scrollOffset().y` grows, selection grows.
  - "a hold in read-only text selects and offers copy": labels `{"Copy","Select All","More"}`.
  - "more opens the text edit's context menu with the host's items": a `contextMenuOpening` handler adds "Extra"; tap More → the menu is open and holds "Extra".
  - "handles follow the text when it scrolls and hide when scrolled out".
  - "the bar hides during a pan and its fling and returns after".
  - "a hold on an emoji sequence selects whole clusters".
  - "setText while handles are shown hides them and a stale handle drag does nothing".
  - "moving a TextEdit to another window with handles shown moves nothing stale".
  - "a tap still places the caret on lift and a pan still scrolls" (the Layer 2 behaviour, with the caret handle).
  - "setEditMenu false leaves more to the host's menu": with `setEditMenu(false)` and no other menu, More is absent.
- [ ] **Step 2: Run** `-sf="*test_text_edit_touch.cpp"`; fail.
- [ ] **Step 3: Implement.** `acceptsTouchHold` is true over the text box (not over the scrollbars, `ScrollArea::claimsPointerAt`) and over the gutter (Task 6 fills the gutter case: until then, return false there); `touchHeld` per D3; the drag after the hold reuses the word-unit drag (`dragUnit = 1`, `dragOrigin = wordAt(at)`), with `dragging` set for the finger so the existing Move path extends and auto-scrolls; `relayout` from `afterLayout`. Update `text_edit.hpp:284-286` and the "Context menu" paragraph (`text_edit.hpp:469-486`: a touch hold opens the edit bar on text; More opens this menu).
- [ ] **Step 4: Run** the new file and the whole core suite (`test_text_edit*.cpp` unchanged); pass.
- [ ] **Step 5: Commit** `feat(text): touch selection in TextEdit`.

### Task 6: The code editor and its gutter

**Files:**
- Modify: `src/core/text_edit.cpp`, `src/core/text_edit_gutter.cpp`, `include/widgetbox/text_edit.hpp` (the gutter paragraph, `text_edit.hpp:388-395`)
- Create: `tests/code/test_code_touch.cpp` (in `widgetbox_code_tests`, which builds only when the code module does; the `nocode` job skips it)

**Interfaces:** D4.

- [ ] **Step 1: Write the failing tests:**
  - In `test_code_touch.cpp` (a `TextEdit` with `wb::code::CodeEditor` attached, Lua, line numbers and folding on; the fixture in `tests/code/code_fixture.hpp`):
    - "a hold in code selects the identifier": hold on `foo` in `local foo = 1` → "foo".
    - "a hold on the line numbers selects the line".
    - "a hold on the folding column reports a secondary gutter press": `gutterPressed` with `"folding"`, the line, `e.button == 2`; no selection change, no handles.
    - "more reaches go to definition while a service is open" (the 2f fake LSP fixture: the item is in the menu More opens).
  - In `test_text_edit_touch.cpp`: "a hold on a marker column reports a secondary gutter press" (core, no code module).
- [ ] **Step 2: Run** `widgetbox_code_tests -sf="*test_code_touch.cpp"` and the core file; fail.
- [ ] **Step 3: Implement** D4.
- [ ] **Step 4: Run** both suites, all pass; the `nocode` job builds and passes.
- [ ] **Step 5: Commit** `feat(code): touch holds in the code editor and its gutter`.

### Task 7: Zero cost and zero steady-state allocation

**Files:**
- Create: `tests/alloc/test_alloc_touch_selection.cpp`

**Interfaces:** none new.

- [ ] **Step 1: Write the tests:**
  - "touch selection cycles allocate nothing in steady state": a `TextField` and a `TextEdit` in a window, a `FakePlatform` with a clipboard. One cycle at 1/60 s frames, `update` + `paintWindow` every frame: hold on a word in each; drag after the hold; drag each handle; tap Copy; tap elsewhere; tap to place the caret, drag the caret handle; wait out `kCaretHandleSeconds`. Warm up by running the whole cycle once, then count the second: `after - before == 0`. Skipped under TSan, as the other alloc cases are.
  - "touches on widgets that want no hold arm nothing and allocate nothing": 120 frames of taps and holds on a plain Panel; 0 allocations, `timeUntilNextTimer()` nullopt between them.
- [ ] **Step 2: Run** `build-ci-default/tests/widgetbox_alloc_tests -sf="*test_alloc_touch_selection.cpp"`; fix any allocation in the hold, the controller or the overlay widgets (the overlay widgets are created once per host and kept hidden, not recreated per show), never by enlarging the warm-up.
- [ ] **Step 3: Run** the alloc tests in the default and `libcxx` jobs and the gcc-15 proxy, exit 0.
- [ ] **Step 4: Commit** `test(alloc): touch holds and selection allocate nothing in steady state`.

### Task 8: Device probes

**Files:**
- Modify: `tests/mobile/smoke_app.cpp`, `tests/mobile/run_desktop_smoke.cmake`, `tools/mobile/android_smoke.sh`, `tools/mobile/ios_smoke.sh`

**Interfaces:**
- The smoke app logs `WB_SMOKE selection-handles=<teardrop|lollipop>` beside its existing `gesture-defaults` line, and `WB_SMOKE touch-select text=<selectedText>` when its `TextProbe` field (`smoke_app.cpp:141`) has a non-empty selection made by touch (log once per change).
- Its read-only three-line `TextEdit` (`smoke_app.cpp:555`) logs `WB_SMOKE edit-bar items=<labels joined by ,>` when its bar shows.

- [ ] **Step 1: Write the checks.**
  - `run_desktop_smoke.cmake` requires `selection-handles=teardrop`.
  - `android_smoke.sh` (smoke mode), through `adbx` only: requires `selection-handles=teardrop`; after the existing steps, holds a word in the `TextProbe` field (`input motionevent DOWN x y; sleep 1; input motionevent UP x y`) and waits for `touch-select text=` with a non-empty word and `haptic=medium`; holds a word in the read-only `TextEdit` and waits for `edit-bar items=Copy,Select All`.
  - `ios_smoke.sh` requires `selection-handles=lollipop`. The hold on iOS goes on the manual checklist (`mobile.md`).
- [ ] **Step 2: Run** `mobile_smoke_desktop`; it fails on the missing line.
- [ ] **Step 3: Implement** the app changes.
- [ ] **Step 4: Verify:** `mobile_smoke_desktop` and the default job pass; `cmake -DJOB=android -P tools/ci/run.cmake` passes and its log shows the three lines. iOS is CI-only: report it **not run** locally.
- [ ] **Step 5: Commit** `test(mobile): touch selection and the edit bar on the device`.

### Task 9: Guides, notes, README and full verification

**Files:**
- Modify: `docs/guides/gestures.md`, `docs/guides/mobile.md`, `docs/guides/theming.md`, `docs/superpowers/notes/2026-10-21-layer1a-followups.md`, `README.md`

**Interfaces:** none.

- [ ] **Step 1: `gestures.md`:** a section "Long press: context menus and text" with D2's rules in plain words (what arms a hold, what disarms it, the order at the deadline, the drag-source hold-then-lift rule, how recognisers and the hold share a finger), and the three virtuals for custom widgets, with a 6-line example of a custom widget overriding `acceptsTouchHold`/`touchHeld`.
- [ ] **Step 2: `mobile.md`:** touch selection (D3) summarised with the platform's handle style; the manual iOS check (hold a word, drag both handles, Copy, Paste) added to the checklist; long-press menus and selection marked done in 4b.
- [ ] **Step 3: `theming.md`:** the `SelectionHandle` and `EditBar` types, their parts and the fields they read (D1), with one example rule each.
- [ ] **Step 4: The notes:** mark the 1d/1e/2e "touch long-press context menus and selection" items done; add a "From Layer 4b" section (Done per task; rulings in force; Open: no magnifier by design; no edit-bar customisation API beyond More; selection-change haptics per stop not done; the iOS hold is a manual check; the review minors).
- [ ] **Step 5: README:** a "Layer 4b: long press and touch selection" section of three lines and a link to the guide section.
- [ ] **Step 6: Full verification:** the `default`, `tsan`, `libcxx`, `lavapipe`, `nocode` and `android` jobs and the gcc-15 proxy; each: build exit 0, ctest exit 0, `grep -c "runtime error"` 0, TSan `grep -c "WARNING: ThreadSanitizer"` 0. MSVC, MinGW, macOS and iOS are CI-only: report them **not run**.
- [ ] **Step 7: Commit** `docs: long press and touch selection guide sections, Layer 4b notes and README [skip ci]`.
