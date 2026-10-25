# WidgetBox Layer 2c-2: Tear-off into OS Windows, Re-docking and Platform Capabilities Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Panels marked detachable tear off into their own OS windows and dock back, Unity-style: on X11, Windows and macOS a window-sized ghost follows the cursor outside every window and drop targets light up across windows; on Wayland the compositor places torn-off windows and re-docking uses a click-to-dock mode and "Dock Back". It works in embedded mode through optional, queryable `PlatformBackend` capabilities with documented fallbacks (floating frames inside the main window on phones and on hosts without them), and layouts with OS windows save and restore across displays.

**Architecture:**
- **Capabilities:** `PlatformBackend` gains a `PlatformCapabilities` query and optional calls (move and raise a window, the global pointer, pointer capture, displays), `WindowDesc` gains a window kind (`Preview`: borderless, always on top, not focusable, never a drop target) and an initial desktop position, and windows get close handlers. `wb::sdl3::Platform` implements them where SDL allows and tracks the stacking order for `windowAt`.
- **Session:** the 2b-2 drag session shows its preview in a preview OS window while the pointer is outside every window, captures the pointer where it can, and gains sticky (click-to-drop) drags for the Wayland pick mode.
- **Docking:** 2c-1's `DockSpace` floats detachable panels into detached `Window`s whose root holds a floating `DockArea`; tab drags cross between those windows through the existing cross-window session; the model's `osWindow` floats are saved with desktop positions and restored onto the displays that exist.

**Tech Stack:** C++26 mode (common subset), CMake 4.4, Ninja, doctest 2.4.12, SDL 3.4.18. Compilers: GCC 16.2, Clang 23, NDK r30.

**Spec:** `docs/superpowers/specs/2026-10-24-layer2-editor-kit-design.md` (§2 goal 1 "torn off into separate OS windows where the platform allows … embedded mode too"; §4 "tearing off breaks focus or input"; §6 "2c", "Tear-off on Wayland", "Platform capabilities", "Drag and drop … between OS windows"; §7 "multi-window and embedded mode"; §8), under `docs/superpowers/specs/2026-10-21-widgetbox-design.md` (§6.3: extra OS windows through the platform layer, the host's own adapter in embedded mode, "if a platform can't create extra windows (phones, consoles), torn-off panels fall back to floating panels inside the main window", tear-off opt-in per panel with `setDetachable(true)`; Android and iOS must run). **Depends on** `2026-10-25-layer2c-docking.md` (2c-1), merged into main; its Decisions and Global Constraints apply here unchanged.

## Global Constraints

- Everything in 2c-1's Global Constraints, verbatim: the C++26 subset and the iOS 15 bans (no `std::filesystem`, `std::format`, float `from_chars`/`to_chars`, `atomic::wait`, `barrier`/`latch`, `expected`), MIT and no new dependency, no OS calls in core (only `src/sdl3/` touches SDL), ASCII public headers (`\u` escapes in `.cpp`), `-Werror`, single-threaded UI with safe removal from any handler, doctest with no `;` in test names, layout units, counted (not timed) performance tests, no enumerator named `None` (this plan: `WindowKind::Normal`, `FloatClose::ClosePanels`), the three-place theme rules, the layout rule (no user code in `measure`/`arrange`; the dock reconcile and window creation run from public calls, handlers and `afterLayout()`), fluent helpers, `widgetbox::core` as the target, the builds and filters (confirm each `cmake --build` exited 0 before trusting ctest; `-sf="..."`; SDL `-R sdl3`).
- **Android:** only through `cmake -DJOB=android -P tools/ci/run.cmake` or `tools/mobile/android_smoke.sh` (port 5580). Never a bare `adb`; never emulator-5554, emulator-5556 or device 3B15AB00E3K00000. Never push.
- **Backend compatibility:** every new `PlatformBackend` member has a default (capabilities all false, calls doing nothing and answering `nullopt`/false/empty), so custom and embedded backends compile and behave as in 2c-1. A throwing capability call is treated as unsupported (false or `nullopt`), never propagated out of a drag or the dock.
- **SDL tests and smoke runs** use `SDL_VIDEODRIVER=offscreen` (as every existing SDL test); nothing in this plan opens a window on the user's desktop. The Wayland path is tested with a FakePlatform that reports no positions; the real Wayland session check is a manual checklist the user runs (Task 7), never run by an implementer.

## Review Focus

1. **An OS window going away at the wrong moment** (the user closes a float during a drag over it, a `closed` handler of a float's panel closes another float, the DockSpace is removed while floats exist, `~Context` with floats open). Panels are closed or docked back, never left in a dead window; the drag ends; no window or preview window leaks. Tests: Task 4, "closing the OS window from its own handler while a drag is over it is safe", "removing the DockSpace destroys its OS windows"; Task 3, "destroying the source of a sticky drag ends it safely".
2. **Focus and input after a tear-off or re-dock** (design §4). The focused widget of a torn-off panel is focused in the new window, that window is raised, text input moves with it, and a re-dock focuses it back in the main window; the preview window never takes focus or input. Tests: Task 4, "tearing off keeps focus on the panel's focused widget in the new window and raises it"; Task 5, "re-docking into the main window focuses the panel's widget there"; Task 3, "a preview window is never a drop target even under the pointer".
3. **Windows on displays that changed** (a layout saved on a second display now unplugged, displays of different scales, overlapping windows). Restored windows land on a display with their tab strip reachable; drags between scaled displays land where the pointer is; the topmost of overlapping windows is the target. Tests: Task 6, "a float saved on a display that is gone is moved onto the nearest display" and "a float on a second display with another scale restores at its desktop position"; Task 2, "windowAt prefers the most recently raised of overlapping windows and skips preview windows".
4. **Platforms without capabilities** (Wayland: no positions, no moves; phones and embedded hosts: no extra windows). Nothing breaks: tear-off is compositor-placed or falls back to frames, re-dock works through the pick mode and Dock Back, the same layout text restores as frames. Tests: Task 4, "without window positions a release outside the window still tears off and the platform places the window"; Task 5, "without window positions a tab released outside its float enters the pick mode"; Task 6, "without multiple windows OS floats restore as frames inside the window".
5. **A sticky (pick-mode) drag that never gets its click** (the user Alt-Tabs away, presses in a third app, presses Escape, a window closes). It cancels cleanly and swallows nothing it should not. Tests: Task 3, "Escape and a secondary press cancel a sticky drag" and "a sticky drag ends when its window closes".

---

## Decisions

- **Capabilities** (design §6 "Platform capabilities"). `struct PlatformCapabilities { bool windowPositions, moveWindows, raiseWindows, previewWindows, globalPointer, pointerCapture, displays; }` (all false by default), from `PlatformBackend::capabilities()`. Each flag documents the call it enables: `windowPositions` (`windowOrigin`/`windowAt` answer), `moveWindows` (`moveWindow`, `WindowDesc::desktopPos`), `raiseWindows` (`raiseWindow`), `previewWindows` (`WindowKind::Preview`), `globalPointer` (`globalPointerPos`), `pointerCapture` (`setPointerCapture`), `displays` (`displays()`). Fallbacks: no `previewWindows` or no `moveWindows` → the drag preview stays inside windows (2b-2); no `windowPositions` → the Wayland mode below; `supportsMultipleWindows()` false → floating frames inside the main window (2c-1); no `displays` → restored positions are used as saved; no `raiseWindows` → nothing is raised.
- **Window kinds.** `enum class WindowKind { Normal, Preview };` in `WindowDesc` with `std::optional<Vec2> desktopPos`. A Preview window has no OS decoration, stays above other windows, never takes focus, keyboard or text input, is skipped by `windowAt`, by the drag session's targeting and by focus navigation, and is never placed under the pointer (its top-left is the pointer plus 12 right and 16 down, in the pointer's window's desktop units). `Window::kind()` reports it.
- **Close requests.** `Window::setCloseHandler(std::function<void()>)` and `bool Window::requestClose()` (runs the handler in a dispatch scope; false when there is none). `wb::App` calls `requestClose()` for a detached window's close request and destroys the window only when it returns false; the main window still quits. Embedded hosts call `requestClose()` from their own close events (documented in `docs/guides/embedding-sdl3.md`).
- **Stacking order** (2b-2 accepted limit: SDL cannot read it). `wb::sdl3::Platform` keeps a raise sequence per window, bumped by creation, `SDL_EVENT_WINDOW_SHOWN`, `SDL_EVENT_WINDOW_FOCUS_GAINED` and `raiseWindow`; `windowAt` returns the window with the highest sequence whose rect holds the point (Preview windows skipped), which matches what the user sees whenever WidgetBox or the user raised it last. Accepted: a window raised by another app's action without a focus change is not seen.
- **Preview outside windows** (2b-2's deferred "borderless OS preview window"). While a drag's pointer is outside every window (window positions known, the desktop point outside every non-Preview window) and the platform has `previewWindows` and `moveWindows`, the session shows the DragPreview (tag `window`) in a Preview window of `DragOptions::previewSize` (default: the in-window preview's measured size), moved with `moveWindow` on each Move; re-entering a window destroys it and the in-window preview returns. It is destroyed when the drag ends, also by `~Context` without platform calls (the 1c teardown rule). Dock drags set `previewSize` to the panel's floating size, so the ghost is the would-be window (Unity's tear-off feel) without moving live content mid-drag.
- **Pointer capture.** With `pointerCapture`, the session calls `setPointerCapture(origin, true)` when a drag starts and `false` when it ends, so the drag keeps its pointer outside the window even where the host disabled SDL's auto-capture.
- **Sticky drags** (the Wayland pick mode). `Context::startStickyDrag(source, data, options)` starts a drag with no pointer held: mouse and pen Moves without buttons in any window of the Context are drag positions in that window (local; no desktop space needed, the pointer is inside it); the next button-0 Down (or a touch tap) drops there, consuming that Down and its Up; a secondary Down, Escape, Back or gamepad B cancels, as do the source's or the window's destruction. A Leave of the window it is over clears the target (no preview) until the next Move. While it runs, hover and tooltips are suppressed and the cursor follows 2b-2's drag rule.
- **Where a panel floats.** A dock drag released over no target, `Float` from the tab menu, and `floatPanel` choose: every dragged panel `detachable()` and `supportsMultipleWindows()` → an OS window; otherwise a 2c-1 frame (a release outside the window puts it at the nearest clamped point). The OS window: `WindowDesc{.title = current panel's title, .size = the float size, .detached = true, .desktopPos = release desktop point - kGrabOffset * scale}` (no `desktopPos` without window positions: the compositor places it), whose root holds a floating `DockArea` filling it. Focus: when focus was inside a moved panel, that widget is focused in the new window after the move (a cross-window `moveTo` drops it first) and the window is raised. The window's title follows its first stack's current panel.
- **Closing an OS float** (Unity closes the window's panels). `DockSpace::setFloatCloseAction(FloatClose)`: `enum class FloatClose { ClosePanels, DockBack };` default `ClosePanels`. Each panel's `setCanClose` is asked; a panel that refuses keeps the window open. `DockBack` docks its panels back (`dockBack`). The emptied window is destroyed (deferred).
- **Re-docking across windows.** With window positions, a tab dragged from an OS float targets any DockArea of the same DockSpace under the pointer, in any window (2b-2's cross-window session), with that window's `DockDropOverlay`; a drop that empties a float destroys its window. A dock drag resting over one window for `kDockRaiseDelay` 0.4 s raises it (`raiseWindow`), so a window behind another can be reached. `dockBack` works from OS floats.
- **Tear-off on Wayland** (design §6, the degraded native mode; detected as `capabilities().windowPositions == false` while multiple windows are supported). A tab drag from the main area released outside its window tears off into a compositor-placed OS window. A tab drag from an OS float released outside that float (where another WidgetBox window may be under the pointer) does not tear off again: it continues as the pick mode (`beginDockTo`), so moving into another window shows its targets and a click docks there; Escape, or a click on no target, leaves the panel where it was. The tab menu gains "Dock To..." (the pick mode, on every platform) after "Dock Back". On X11, Windows and macOS the full path above applies.
- **Persistence.** An OS float is written `float x=<x> y=<y> w=<w> h=<h> os desktop=<dx>,<dy>`: `x, y` its position in the main window's layout units (the space of 2c-1's frame rects, the overlay's; not offset by the safe-area insets; P28) and `desktop` its top-left in the desktop space (both when window positions are known; else `x=0 y=0` and no `desktop`), `w, h` its size. Restore: with multiple windows, an OS window at `desktop` (with `moveWindows`), moved onto a display if needed: when its top strip (w x 32 units) meets no rect of `displays()`, it goes to the display whose centre is nearest the saved rect's centre, at that display's usable top-left plus (32, 32), its size clamped to the display; without `displays` as saved; without `moveWindows` the platform places it. Without multiple windows, the same entry restores as a frame at `x, y` (clamped, 2c-1). Restoring the same layout again keeps an OS float whose first panel id matches (the window is reused, not re-created).
- **Phones and embedded hosts.** Nothing extra: `supportsMultipleWindows()` false (Android, iOS, hosts without windows) gives 2c-1's frames; touch drags work as 2c-1's (long press). The mobile smoke app gains a two-panel DockSpace and a long-press dock (Task 7).
- **Out of scope, recorded:** live window content following the cursor during a tear-off (the ghost stands in for it); OS-level drag and drop out of the app (design: not Layer 2); native popup windows for menus (2c-1 ruling); moving a float by its tab strip under WidgetBox control (the OS title bar moves it); per-monitor "snap" layouts.

---

## File Structure

```
include/widgetbox/backend.hpp       WindowKind, WindowDesc::kind/desktopPos, PlatformCapabilities, capabilities(),
                                    moveWindow, raiseWindow, globalPointerPos, setPointerCapture, displays
include/widgetbox/context.hpp       Window::kind, setCloseHandler, requestClose; Context::startStickyDrag
include/widgetbox/drag_drop.hpp     DragOptions::previewSize; the outside-preview and sticky rules
include/widgetbox/dock.hpp          FloatClose, setFloatCloseAction, beginDockTo, kDockRaiseDelay, OS floats
include/widgetbox/sdl3.hpp, src/sdl3/platform.cpp, src/sdl3/app.cpp
src/core/context.cpp, input.cpp, focus.cpp, drag_drop.cpp, dock_space.cpp, dock_drag.cpp, dock_frame.cpp,
  themes_builtin.cpp
tests/core/test_support.hpp (FakePlatform capabilities), test_backend.cpp, test_drag_drop.cpp,
  test_dock_os.cpp, test_dock_os_persist.cpp (new), test_theme_file_examples.cpp
tests/sdl3/test_platform.cpp, tests/sdl3/test_app.cpp
tests/mobile/smoke_app.cpp, tools/mobile/android_smoke.sh, tools/mobile/ios_smoke.sh
examples/editor_shell/main.cpp, examples/theme_switcher/themes/widgets.wbtheme
README.md, docs/guides/embedding-sdl3.md, docs/guides/mobile.md, docs/guides/theming.md,
  docs/superpowers/notes/2026-10-21-layer1a-followups.md
```

---

### Task 1: Platform capabilities, window kinds and close requests (core)

**Files:**
- Modify: `include/widgetbox/backend.hpp`, `include/widgetbox/context.hpp`, `src/core/context.cpp`, `src/core/backend.cpp`, `src/core/drag_drop.cpp` (`dragLocate` skips Preview windows), `src/core/focus.cpp` (no focus in Preview windows), `tests/core/test_support.hpp`
- Test: `tests/core/test_backend.cpp`, `tests/core/test_drag_drop.cpp`

**Interfaces:**
- Consumes: 2b-2 `windowOrigin`/`windowScale`/`windowAt`, `Context::createWindow`, `Window` (`detached_`, `platformWindow_`).
- Produces (backend.hpp): `enum class WindowKind { Normal, Preview };` `WindowDesc::kind` (default Normal) and `WindowDesc::desktopPos` (`std::optional<Vec2>`); `struct PlatformCapabilities` (Decisions); `virtual PlatformCapabilities PlatformBackend::capabilities() const { return {}; }`; `virtual bool moveWindow(WindowId, Vec2 desktopTopLeft) { return false; }`; `virtual void raiseWindow(WindowId) {}`; `virtual std::optional<Vec2> globalPointerPos() { return std::nullopt; }` (desktop space); `virtual bool setPointerCapture(WindowId, bool on) { return false; }`; `virtual std::vector<Rect> displays() { return {}; }` (usable bounds, desktop space). `windowAt`'s comment: never a Preview window; the topmost by the platform's stacking where windows overlap.
- Produces (context.hpp): `WindowKind Window::kind() const`; `Window& Window::setCloseHandler(std::function<void()>)`; `bool Window::requestClose()`.
- FakePlatform: `PlatformCapabilities caps;` `std::vector<std::pair<WindowId, Vec2>> moves;` `std::vector<WindowId> raised;` `std::vector<std::pair<WindowId, bool>> captureCalls;` `std::optional<Vec2> pointer;` `std::vector<Rect> displayRects;` `std::vector<WindowId> zOrder;` (front is top; `createWindow` and `raiseWindow` move an id to the front); `windowAt` skips windows created with `WindowKind::Preview` and returns the first id of `zOrder` (else by id) whose origin-and-size rect holds the point.

- [ ] **Step 1: Write the failing tests:**
  - test_backend.cpp: "the capability defaults are all off and the optional calls answer nothing" (a minimal backend subclass); "WindowDesc kind and desktopPos reach createWindow"; "requestClose runs the close handler in a dispatch scope and reports it" (the handler removes a root child: removed after `requestClose` returns, not during); "a window without a close handler reports false"; "a Preview window takes no focus" (`focus()` on a widget in it is a no-op).
  - test_drag_drop.cpp: "a preview window is never a drop target even under the pointer" (a platform that returns the Preview window's id from `windowAt` anyway: the drag targets the window below, or none).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `wb::WindowKind`.
- [ ] **Step 3: Implement** as specified.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_backend.cpp,*test_drag_drop.cpp,*test_focus.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_backend.cpp,*test_drag_drop.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): optional platform capabilities, preview window kind, desktop positions and window close handlers`

---

### Task 2: The SDL3 capabilities, stacking order and close routing

**Files:**
- Modify: `include/widgetbox/sdl3.hpp`, `src/sdl3/platform.cpp`, `src/sdl3/app.cpp`, `include/widgetbox/app.hpp` (close docs), `docs/guides/embedding-sdl3.md` (requestClose for hosts)
- Test: `tests/sdl3/test_platform.cpp`, `tests/sdl3/test_app.cpp`

**Interfaces:**
- Consumes: Task 1; `Platform::makeWindow`, `Entry`, `positionsKnown()`, `onScreen()`, `processEvent`.
- Produces (`wb::sdl3::Platform`): `capabilities()`: on the desktop (not Android or iOS) `raiseWindows`, and, unless the video driver is Wayland, `windowPositions`, `moveWindows`, `previewWindows`, `globalPointer`, `pointerCapture`, `displays`; on Wayland only `raiseWindows`; on phones none. `createWindow` builds windows with `SDL_CreateWindowWithProperties`: `desktopPos` as `SDL_PROP_WINDOW_CREATE_X_NUMBER`/`_Y_NUMBER` (SDL global coordinates, as `windowOrigin`); a Preview window with `SDL_PROP_WINDOW_CREATE_BORDERLESS_BOOLEAN`, `_ALWAYS_ON_TOP_BOOLEAN`, `_UTILITY_BOOLEAN` true and `_FOCUSABLE_BOOLEAN` false, shown without activation. `Entry` gains `kind` and `raiseSeq`; the raise sequence per Decisions "Stacking order" (`processEvent` bumps it on `SDL_EVENT_WINDOW_SHOWN` and `_FOCUS_GAINED`); `windowAt` per Decisions. `moveWindow`: `SDL_SetWindowPosition` with the rounded desktop point. `raiseWindow`: `SDL_RaiseWindow`. `globalPointerPos`: `SDL_GetGlobalMouseState`. `setPointerCapture`: `SDL_CaptureMouse(on)` (true only when that window has mouse focus; returns SDL's result). `displays`: `SDL_GetDisplays` with `SDL_GetDisplayUsableBounds`. Each SDL failure answers as unsupported.
- Produces (`wb::App`): a detached window's close request calls `Window::requestClose()` and destroys the window only when it returns false.

- [ ] **Step 1: Write the failing tests:**
  - test_platform.cpp (offscreen): "capabilities under the offscreen driver" (all but Wayland's set as above, per `SDL_GetCurrentVideoDriver()`); "createWindow honours desktopPos" (`SDL_SyncWindow`, then `SDL_GetWindowPosition` equals it); "moveWindow places the window at a desktop point"; "a preview window is borderless, always on top, a utility and not focusable" (`SDL_GetWindowFlags`); "windowAt prefers the most recently raised of overlapping windows and skips preview windows" (two overlapping windows, `raiseWindow` the lower one, then the other: `windowAt` follows; a Preview window on top is skipped); "displays answers the usable bounds of every display" (non-empty, each non-empty rect); "an unknown window id is ignored by every new call".
  - test_app.cpp: "closing a detached window with a close handler runs it instead of destroying the window" (push `SDL_EVENT_WINDOW_CLOSE_REQUESTED` for its SDL window, iterate: handler ran once, `ctx.windows()` still holds it); "without a handler it is destroyed as before".
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build-clang` (exit 0); the new cases fail (`capabilities()` all false).
- [ ] **Step 3: Implement** as specified.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build-clang` (exit 0), `ctest --test-dir build-clang -R sdl3 --output-on-failure`, the whole `ctest --test-dir build-clang`, `cmake --build build-asan-sdl3` (exit 0) and `ctest --test-dir build-asan-sdl3 -R sdl3`.
- [ ] **Step 5: Commit.** `feat(sdl3): platform capabilities, preview windows, stacking order for windowAt; App routes close requests`

---

### Task 3: The drag session outside windows: preview windows, pointer capture, sticky drags

**Files:**
- Modify: `include/widgetbox/drag_drop.hpp`, `src/core/drag_drop.cpp`, `include/widgetbox/context.hpp`, `src/core/context.cpp`, `src/core/input.cpp` (sticky Moves and the dropping Down), `src/core/focus.cpp` (sticky cancel keys), `src/core/themes_builtin.cpp`, `widgets.wbtheme`, `test_theme_file_examples.cpp`
- Test: `tests/core/test_drag_drop.cpp`

**Interfaces:**
- Consumes: Task 1 (capabilities, `WindowKind::Preview`, `moveWindow`, `setPointerCapture`), 2b-2's session (`dragLocate`, `dragMoveTo`, `dragShowPreview`, `endDrag`, `dropDragSilently`, `dragWindowGone`), 2c-1's `DragResult::cancelled`/`pos`.
- Produces (drag_drop.hpp): `DragOptions::previewSize` (`std::optional<Size>`); the header's Feedback and Between-windows paragraphs gain the outside-preview and capture rules, and a "Sticky drags" paragraph (Decisions).
- Produces (context.hpp): `bool Context::startStickyDrag(Widget& source, DragData data, DragOptions options)` (false while a drag runs or when the source is not in a window); `bool Context::dragSticky() const`.
- Built-in rule (and widgets.wbtheme, triple `{"DragPreview", "window", ""}`): `DragPreview.window {background alpha(surface, 0xE6), border primary, borderWidth 2, radius radiusMd}`.

- [ ] **Step 1: Write the failing tests** (test_drag_drop.cpp; FakePlatform with two windows at (0, 0) and (500, 0), 400x300 each, and `caps` set as each case says):
  - "a drag outside every window shows its preview in a preview window that follows the pointer": with `previewWindows` and `moveWindows`, a drag from window 1 to desktop (450, 100): a created window of kind Preview at (462, 116), sized to `previewSize`; the next Move records a `moveWindow`; back inside window 1 the preview window is destroyed and the overlay preview shows; Escape destroys any left.
  - "without preview windows a drag outside shows no OS preview".
  - "the session captures the pointer when the platform can and releases it at the end" (`captureCalls == {{1, true}, {1, false}}`).
  - "finished reports the desktop point for a release outside every window" (`window == nullptr`, `desktopPos == {450, 100}`, `!cancelled`).
  - "a sticky drag follows hover moves in any window and drops on the next press" (no window positions: `startStickyDrag` from window 1; a Move in window 2 over a target asks it with window 2's local position; a Down there drops (Move), and neither that Down nor its Up reaches any widget's `handleEvent`).
  - "Escape and a secondary press cancel a sticky drag" (each: `finished` with `cancelled`).
  - "a touch tap drops a sticky drag".
  - "a sticky drag ends when its window closes" and "destroying the source of a sticky drag ends it safely" (ASan; CHECK `!ctx.dragActive()`).
  - "~Context with a preview window open makes no platform call" (FakePlatform `destroyed` unchanged by the Context's destruction).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `Context::startStickyDrag`.
- [ ] **Step 3: Implement** as specified, plus the rule in all three places.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_drag_drop.cpp,*test_item_view_drag.cpp,*test_dock_drag.cpp,*test_input.cpp,*test_theme_file_examples.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_drag_drop.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): drag previews in OS preview windows outside every window, pointer capture, sticky drags`

---

### Task 4: Tearing panels off into OS windows

**Files:**
- Create: `tests/core/test_dock_os.cpp`
- Modify: `include/widgetbox/dock.hpp`, `src/core/dock_space.cpp`, `src/core/dock_drag.cpp`, `src/core/dock_frame.cpp`

**Interfaces:**
- Consumes: Tasks 1 and 3 (`Window::setCloseHandler`, `raiseWindow`, `DragOptions::previewSize`, `DragResult`), 2c-1 (`floatDockPanel(..., osWindow = true)` and `floatDockPanels` for whole stacks (2c-1 P12), `DragResult::pos` always set, in the origin window's units when `window` is null (2c-1 P22; the "nearest edge" frame case uses it), `DockArea::space()` as a stored pointer, so areas in OS windows belong to their DockSpace (2c-1 P18), `DockFloatState::desktopPos`, `DockArea`, `DockFrame::kGrabOffset`, `dockBack`, the reconcile), `Context::createWindow`/`destroyWindow`, `Widget::moveTo`.
- Produces (dock.hpp): `enum class FloatClose { ClosePanels, DockBack };` `DockSpace& setFloatCloseAction(FloatClose)` (default ClosePanels), `FloatClose floatCloseAction() const`; `std::vector<Window*> DockSpace::floatWindows() const`; `Window* DockArea::osWindow() const` (the detached window a floating area fills, else null); `floatPanel` and the release over no target follow Decisions "Where a panel floats"; dock drags set `DragOptions::previewSize` to the float size.

- [ ] **Step 1: Write the failing tests** (`test_dock_os.cpp`; FakePlatform `multi`, `caps` with positions, moves, previews and raise; main window at desktop (0, 0), 1000x700; inspector detachable, console not):
  - "a detachable panel released outside the window tears off into an OS window at the release point": released at desktop (1200, 300): the last `createdDescs` entry is detached, `desktopPos == {1180, 288}`, titled "Inspector"; `inspector.window()` is that window; `isFloating()`; the main area no longer holds it.
  - "a detachable panel released over no target inside the window also gets an OS window".
  - "a non-detachable panel released outside the window floats in a frame at the nearest edge".
  - "without multiple windows a detachable panel floats in a frame" (`multi = false`).
  - "tearing off keeps focus on the panel's focused widget in the new window and raises it" (`raised` holds its id; text input moved: FakePlatform `textInput` shows `(new, true)`).
  - "the OS window's title follows its current panel" (`titles` gets the new title on a tab switch).
  - "a dock drag outside every window shows a window-sized ghost" (the Preview window's size equals the float size).
  - "closing an OS float closes its panels, and with DockBack returns them" (`requestClose()`; ClosePanels: both `closed`, the window destroyed; DockBack: back at their docked places).
  - "a panel that refuses to close keeps its OS window open".
  - "removing the DockSpace destroys its OS windows" (FakePlatform `destroyed` holds them; no window left in `ctx.windows()` but the main one).
  - "without window positions a release outside the window still tears off and the platform places the window" (no `desktopPos`).
  - "closing the OS window from its own handler while a drag is over it is safe" (ASan; `finished` once, no preview window left).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `DockSpace::setFloatCloseAction`.
- [ ] **Step 3: Implement** as specified.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_dock_os.cpp,*test_dock_float.cpp,*test_dock_drag.cpp,*test_dock_space.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_dock_os.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): detachable panels tear off into OS windows with a window-sized ghost; float windows close or dock back`

---

### Task 5: Re-docking across windows, the pick mode and Wayland

**Files:**
- Modify: `include/widgetbox/dock.hpp`, `src/core/dock_space.cpp`, `src/core/dock_drag.cpp`
- Test: `tests/core/test_dock_os.cpp`

**Interfaces:**
- Consumes: Task 3 (`startStickyDrag`, cross-window targeting), Task 4 (OS floats), 2c-1 (`DockArea::dropSpotAt`, `DockDropOverlay`, the tab menu, `dockBack`).
- Produces (dock.hpp): `bool DockSpace::beginDockTo(DockPanel&)` (the pick mode: a sticky dock drag of that panel; false while a drag runs); `static constexpr double kDockRaiseDelay = 0.4;`; the tab menu appends "Dock To..." after "Dock Back"; per Decisions "Re-docking across windows" and "Tear-off on Wayland".

- [ ] **Step 1: Write the failing tests** (test_dock_os.cpp, the Task 4 setup with the inspector torn off to desktop (1200, 300)):
  - "a tab dragged from an OS float docks into the main window and the float window goes": events queued on the float window, moved to the main window's Scene stack centre: the overlay preview is in the main window; after the drop the inspector is tabbed there and the float window is destroyed.
  - "re-docking into the main window focuses the panel's widget there".
  - "a tab dragged between two OS floats docks into the other".
  - "a dock drag resting over a window raises it after the delay" (`update(0.5)` while over the lower of two overlapping floats: `raised` gets its id, and `windowAt` now answers it).
  - "Dock To docks the panel where the next click lands" (from the tab menu; a Move in the main window shows targets, a click on the Project stack's right zone splits it).
  - "Dock To is cancelled by Escape and a click on no target and changes nothing".
  - "without window positions a tab released outside its float enters the pick mode" (`caps` none, `multi`: the release does not create a window; a Move and click in the main window docks it).
  - "without window positions a tab released outside the main window tears off" (Task 4's case, kept passing here).
  - "Dock Back from an OS float returns the panel and closes the emptied window".
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `DockSpace::beginDockTo`.
- [ ] **Step 3: Implement** as specified.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_dock_os.cpp,*test_dock_drag.cpp,*test_drag_drop.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_dock_os.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): re-dock across OS windows, raise on hover, Dock To pick mode and the Wayland path`

---

### Task 6: Layouts with OS windows across displays

**Files:**
- Create: `tests/core/test_dock_os_persist.cpp`
- Modify: `src/core/dock_space.cpp`, `src/core/dock_layout.cpp` (only if the writer needs the `desktop` pair changed), `include/widgetbox/dock.hpp` (the persistence paragraph)

**Interfaces:**
- Consumes: Task 4 (OS floats), Task 1 (`displays()`, `moveWindow`, `WindowDesc::desktopPos`, `windowOrigin`, `windowScale`), 2c-1 (`saveLayout`, `restoreLayout`, `DockFloatState`).
- Produces: `saveLayout`/`restoreLayout` per Decisions "Persistence"; `static constexpr float DockSpace::kRestoreInset = 32;`.

- [ ] **Step 1: Write the failing tests** (`test_dock_os_persist.cpp`; FakePlatform with positions, moves and displays (0, 0, 1920, 1080) and (1920, 0, 2560, 1440)):
  - "saveLayout writes OS floats with their position, size and desktop point": a float at desktop (2100, 200), 400x500: `float x=2100 y=200 w=400 h=500 os desktop=2100,200` (main origin (0, 0), scale 1).
  - "restoreLayout re-creates OS floats at their desktop positions".
  - "a float saved on a display that is gone is moved onto the nearest display": only the first display left; the window is created at (32, 32) with its size clamped to 1920x1080.
  - "a float on a second display with another scale restores at its desktop position" (window scale 2 for the float: its `desktopPos` is the saved point, its size in logical units as saved).
  - "without moveWindows the platform places restored windows" (no `desktopPos`).
  - "without multiple windows OS floats restore as frames inside the window" (`multi = false`: a `DockFrame` at x, y clamped; the same text saves back with `os` kept).
  - "restoring the same layout again keeps the same OS windows" (no create or destroy calls).
  - "restoring a layout without a float closes that float's window and its panels follow the layout".
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); the OS cases fail (2c-1 restores every float as a frame).
- [ ] **Step 3: Implement** as specified.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_dock_os_persist.cpp,*test_dock_persist.cpp,*test_dock_os.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_dock_os_persist.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): dock layouts save and restore OS windows across displays and fall back to frames`

---

### Task 7: The editor shell tears off, the mobile smoke docks; docs, dispositions, CI

**Files:**
- Modify: `examples/editor_shell/main.cpp`, `tests/mobile/smoke_app.cpp`, `tools/mobile/android_smoke.sh`, `tools/mobile/ios_smoke.sh`, `README.md`, `docs/guides/embedding-sdl3.md`, `docs/guides/mobile.md`, `docs/guides/theming.md`, `docs/superpowers/notes/2026-10-21-layer1a-followups.md`

**Interfaces:**
- Consumes: everything above; no new library API (a missing one is a gap in an earlier task: fix it there).
- The example: Inspector, Console and Project become detachable; the Window menu gains "Dock To..." for the active panel. The smoke run (offscreen, so window positions are known) adds queued real input: drag the Inspector tab to a point outside the main window (a second Context window exists and holds it, the main area no longer does), queue a press on its tab in that window and Moves that map into the main window's Scene stack (the preview overlay is in the main window), release (re-docked; the second window gone); tear it off again, Save Layout, `requestClose()` on the float (ClosePanels: the inspector is closed), Load Layout (the OS window is back with the inspector), Dock To from the menu and a click on the Project stack docks it; Escape mid tear-off drag leaves one window.
- Mobile smoke: the app gains a two-panel DockSpace (A and B tabbed) and logs `WB_SMOKE dock-ready`; on Android, `android_smoke.sh` injects a long-press drag (an `input swipe` with a 1500 ms duration) from tab B's centre to the right edge zone of the stack and waits for `WB_SMOKE dock=split` (the app logs it from `layoutChanged` when B's stack sits right of A's); `ios_smoke.sh` waits only for `WB_SMOKE dock-ready`. The desktop mobile smoke (`run_desktop_smoke.cmake`) is unchanged.
- Manual Wayland checklist (for the user's machine, recorded in the notes, never run by an implementer): under a Wayland session, `widgetbox_editor_shell`: tear off Inspector (a compositor-placed window), drag its tab out of that window into the main one (the pick mode starts), click the Scene stack (docked), Dock Back and Dock To from the tab menu, close a float (its panels close), Save and Load Layout with a float.

- [ ] **Step 1: Extend the example and the mobile smoke with their checks.** `cmake --build build-clang` (exit 0); `ctest --test-dir build-clang -R example_editor_shell` fails until they pass.
- [ ] **Step 2: Implement** them.
- [ ] **Step 3: Update the docs and the notes.** README: the Layer 2c-2 features, capabilities and fallbacks per platform, and release notes (`PlatformBackend` gained `capabilities()` and six optional calls, all defaulted; `WindowDesc` gained `kind` and `desktopPos`; detached windows close through `Window::requestClose`). embedding-sdl3.md: what a host's platform adapter implements for full tear-off, and `requestClose`. mobile.md: docking on phones (frames, long press). theming.md: `DragPreview.window`. Notes: mark done in place the 2b-2 items (the borderless preview window; `windowAt` overlapping windows; re-dock on Wayland) and the 2a-2 "Native popup windows" row (ruled in 2c-1, unchanged by the capabilities); add a "From Layer 2c-2" section with the manual Wayland checklist, the Windows check of `SDL_GetGlobalMouseState`'s coordinate space (verify on the first MSVC run), and anything new. Duplicate no row.
- [ ] **Step 4: Verify.** Each after its `cmake --build` exits 0: `ctest --test-dir build --output-on-failure`, `ctest --test-dir build-clang`, `ctest --test-dir build-text-asan`, `ctest --test-dir build-asan-sdl3`, `cmake -DJOB=default -P tools/ci/run.cmake`, `cmake -DJOB=tsan -P tools/ci/run.cmake`, `cmake -DJOB=android -P tools/ci/run.cmake` (the mobile smoke with the dock step; the only device step).
- [ ] **Step 5: Commit.** `feat(examples): tear-off and re-dock in the editor shell, docking in the mobile smoke; docs and dispositions for Layer 2c`

---

## Disposition (2c-2 scope and notes items)

| Item | Where |
|---|---|
| Tear-off into OS windows where the platform allows; opt-in `setDetachable` (design §6, overall §6.3) | 2c-2 Task 4 |
| Re-docking across windows; drop targets across windows (design §6) | 2c-2 Task 5 |
| Platform capabilities: global cursor, cross-window capture, borderless always-on-top preview windows, raising, window under a point (design §6) | 2c-2 Tasks 1-3 |
| Fallback when a capability is missing (floating panels in the main window) | 2c-2 Tasks 4, 6 (and 2c-1 Task 8) |
| Tear-off on Wayland: native windows, re-dock by drag into another window or "Dock back" (design §6) | 2c-2 Task 5 (pick mode, Dock Back, Dock To); manual check Task 7 |
| Embedded mode (design §2, §7) | 2c-2 Tasks 1, 4 (capabilities default off; `requestClose`) |
| Android and iOS run (overall design) | 2c-2 Task 7 (mobile smoke) |
| Layouts with OS windows, multi-display restore | 2c-2 Task 6 |
| Borderless OS preview window outside every window (2b-2) | 2c-2 Task 3 |
| `windowAt` cannot read the stacking order (2b-2 accepted) | 2c-2 Task 2 (raise sequence) |
| Re-dock on Wayland needs the OS drag path or a dedicated mode (2b-2) | 2c-2 Task 5 (the pick mode) |
| Live window content during tear-off; native popup windows; WidgetBox-moved floats | Out of scope (Decisions) |

---

## Revision log

Preflight rulings (`.superpowers/sdd/2026-10-25-layer2c2-os-windows/preflight.md`) and final-review fixes are recorded here as they are applied, in the 2b plans' form ("P1: what changed (where)").

- 2c-1 P28 (hand-off, from `.superpowers/sdd/2026-10-25-layer2c-docking/preflight.md` row 32): float `x, y` are in the main window's layout units (Decisions "Persistence"); Task 4 consumes `floatDockPanels`, `DragResult::pos` and the stored `DockArea::space()`; 2c-1 keeps `os` and `desktop` through restore-as-frame and save (2c-1 P27), and its restore carries ids over by first panel (2c-1 P26), matching "an OS float whose first panel id matches is reused" (Task 6).
