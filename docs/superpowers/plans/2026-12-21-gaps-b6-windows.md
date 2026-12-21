# Gap batch 6 (windows and native file dialogs) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Gaps 4 and 31: window state, size limits, frame pacing, keep-awake, phone orientation, and the system's own file dialogs.

**Architecture:** Window methods forward to new optional PlatformBackend virtuals, and the platform reports real changes back to the Window. Pacing, keep-awake and orientation live on App. Native dialogs reuse the existing `SdlPicker` behind `sdl3::FileSystem`, with a new window-aware hook.

**Tech Stack:** C++23, SDL 3.4, doctest, CMake/ninja.

**Spec:** docs/superpowers/specs/2026-12-21-gaps-b6-windows-design.md

## Global Constraints

- Additive, with one change of behaviour: an app lets the display sleep unless `keepAwake` is set. Existing tests pass unchanged unless they pin that.
- New PlatformBackend virtuals have defaults that do nothing, so custom backends still compile. New struct fields and enum values are appended at the end.
- Public sizes are platform logical units, as `Window::size()`.
- `state()` is what the platform reported, never what was asked for.
- No test opens a real system dialog, or reaches the session bus or the real display. Use the offscreen or dummy video driver, pushed SDL events, and fake hooks.
- Avoid X11 macro names (None, Bool, Status, Success, Always) in public headers.
- UI thread only, except where a comment says otherwise. Slots may destroy the window or widget that emitted.

## Review Focus

1. Fullscreen switched on and off before the system has applied the first request: the last request wins, and `state()` settles on the truth.
2. A `stateChanged` slot that destroys the window, or calls setFullscreen again: no use after free, no endless loop.
3. A frame limit with a running animation: the loop sleeps between frames (no busy loop), and a post, a key press or a sooner timer still wakes it at once.
4. A native dialog's answer that arrives after its window, the FileSystem or the App is gone: dropped quietly, and the window never stays blocked.
5. Limits on a window that an embedded host attached, or on a display with a scale of 1.5: converted with that window's own factor, both now and after a change.

---

### Task 1: Window state

**Files:** `include/widgetbox/{backend,context,sdl3}.hpp`, `src/core/context.cpp`, `src/sdl3/platform.cpp`, `src/sdl3/platform_math.hpp`; tests `tests/core/test_window_state.cpp` (new), `tests/sdl3/test_window_state.cpp` (new).

**Produces:**
- `enum class WindowState : std::uint8_t { Normal, Maximized, Minimized, Fullscreen }` in backend.hpp.
- PlatformCapabilities: `bool windowStates = false; bool windowLimits = false;`.
- PlatformBackend: `virtual bool setWindowState(WindowId, WindowState) { return false; }`. Leaving fullscreen is a separate request, so that the state before it returns: `virtual bool setWindowFullscreen(WindowId, bool) { return false; }`.
- Window: `void setFullscreen(bool)`, `void maximize()`, `void minimize()`, `void restore()`, `WindowState state() const`, `bool isFullscreen() const`, `Signal<WindowState> stateChanged`, and `void applyState(WindowState)`, which the platform or an embedded host calls with the real state.
- A pure `WindowState stateFromFlags(SDL_WindowFlags)`: Minimized wins over Fullscreen, which wins over Maximized.

- [ ] Tests first:
  - Core with a fake platform: each method forwards; `state()` changes only through applyState; one signal per real change; no platform, and a platform without the capability, do nothing.
  - SDL: pushed MAXIMIZED, MINIMIZED, RESTORED, ENTER_FULLSCREEN and LEAVE_FULLSCREEN events, for owned and attached windows. Fullscreen from maximised and back. A request before the first show (pending windows) is applied at the show.
  - Phones report `windowStates` only for fullscreen: maximise and minimise do nothing there.
  - Review Focus 1 and 2.
- [ ] Commit `feat(window): fullscreen, maximise, minimise and restore`.

### Task 2: Size and limits

**Files:** as Task 1; tests `tests/core/test_window_limits.cpp`, `tests/sdl3/test_window_limits.cpp` (new).

**Produces:**
- `struct WindowLimits { Size min{}; Size max{}; bool resizable = true; }` in backend.hpp; a zero axis means no limit.
- PlatformBackend: `virtual void setWindowLimits(WindowId, const WindowLimits&) {}` and `virtual bool setWindowSize(WindowId, Size) { return false; }`.
- Window: `void setMinSize(Size)`, `void setMaxSize(Size)`, `void setResizable(bool)`, `Size minSize() const`, `Size maxSize() const`, `bool resizable() const`, `void setWindowSize(Size)`.
- WindowDesc gains `WindowLimits limits{}` at the end, so a detached window can start with them.

- [ ] Tests first: zero axes; a maximum below the minimum is raised; NaN, infinite and negative values count as no limit; a limit the size breaks resizes the window; setWindowSize on a non-resizable window works; `size()` follows the platform; Review Focus 5 with factors 1, 1.5 and 0.5; Preview windows ignore limits.
- [ ] Commit `feat(window): size limits, resizable and setWindowSize`.

### Task 3: Frame pacing and keep-awake

**Files:** `include/widgetbox/{app,sdl3}.hpp`, `src/sdl3/{app,renderer}.cpp`, `src/sdl3/app_detail.hpp`; tests `tests/sdl3/test_frame_pacing.cpp` (new), `tests/sdl3/gpu/test_gpu_owning.cpp`, `tests/sdl3/test_app.cpp`.

**Produces:**
- App: `void setVsync(bool)`, `bool vsync() const`, `void setFrameLimit(double fps)`, `double frameLimit() const`, `void setKeepAwake(bool)`, `bool keepAwake() const`.
- `bool sdl3::Renderer::setVsync(bool)` and `bool vsync() const`. Off picks MAILBOX, else IMMEDIATE, else stays on VSYNC. Every place that sets swapchain parameters (claim, re-creation, a moved Android surface) goes through one function.
- A pure `FramePacer` in app_detail.hpp, with the time passed in: when the next frame is due, and the wait's timeout given the redraw flag, visibility, the next timer and the limit.
- AppOptions, appended in this order: `minSize`, `maxSize`, `resizable`, `windowState`, `vsync`, `frameLimit`, `keepAwake`.

- [ ] Tests first:
  - FramePacer: no limit is today's timeouts exactly; 30 and 144 fps; a late frame doesn't cause a burst; a non-finite or negative limit counts as none; Review Focus 3.
  - App: with a limit, events are processed between frames; `iterate(false)` before the next frame is due renders nothing and keeps the redraw request; live-resize frames ignore the limit; smoke iterations still end.
  - The screen saver is allowed after the App starts, unless keepAwake is set or the host set the hint; setKeepAwake switches it.
  - GPU: vsync off survives recreateDevice and applies to a window claimed later.
- [ ] Commit `feat(app): vsync, a frame limit and keep-awake`.

### Task 4: Orientation

**Files:** `include/widgetbox/{app,native}.hpp`, `src/sdl3/app.cpp`, `src/native/{android.cpp,native.cpp}`, an iOS `.mm`, `platform/android/.../WidgetBoxActivity.java` if a method is needed there; tests in `tests/sdl3/test_app.cpp` and the mobile smoke app.

**Produces:** `enum class ScreenOrientation : std::uint8_t { Any, Portrait, Landscape }`, `void App::setOrientation(ScreenOrientation)`, and a pure function from ScreenOrientation to SDL's hint text.

- [ ] Android: the activity's requested orientation (sensorPortrait, sensorLandscape, or unspecified for Any), on the activity's UI thread, applied again after the activity is re-created. iOS: the hint, then `setNeedsUpdateOfSupportedInterfaceOrientations` where it exists. Desktop: nothing.
- [ ] Tests: the hint text; the desktop does nothing. Add a rotation check to the Android smoke script if its emulator can rotate reliably. The agent does NOT run any Android job; say so in the report.
- [ ] Commit `feat(app): lock the orientation at run time`.

### Task 5: Native file dialogs

**Files:** `include/widgetbox/{file_system,sdl3,app}.hpp`, `src/core/file_dialog.cpp`, `src/sdl3/{file_picker,file_system,app}.cpp`, `src/sdl3/file_picker.hpp`; tests `tests/sdl3/test_sdl_picker.cpp`, `tests/sdl3/test_native_dialogs.cpp` (new), `tests/core/test_file_dialog.cpp`.

**Produces:**
- wb::FileSystem: `virtual bool showSystemPickerFor(Window&, const FileDialogOptions&, std::function<void(const FileDialogResult&)> done)`, which calls showSystemPicker by default. openFileDialog calls the new one.
- `void sdl3::FileSystem::setNativeDialogs(bool)`, `bool nativeDialogs() const`, and `AppOptions::nativeFileDialogs = false` (appended last). A headless App never enables them. On phones they have no effect: today's pickers stay.
- SdlPicker on the desktop: SelectFolder through SDL_FILEDIALOG_OPENFOLDER; the title; the start folder joined with the default name as the location (a folder ends in a separator); the parent window.

- [ ] Rules to build and test, all with fake hooks:
  - Each mode's SDL type and properties, with and without a start folder and a name.
  - A cancel answers not accepted. An error inside `show` declines. An error after `show` returned opens the WidgetBox dialog with the same options and the same `done`, which still runs once.
  - The parent window takes no pointer, key or gamepad input while the dialog is open, and is released on every way out: an answer, an error, the window destroyed, the App gone.
  - A second request while one is open answers not accepted, and opens nothing.
  - `directory` in the result is the picked file's folder, and paths are normalised in the file system's style.
  - Save: the default extension is added as the WidgetBox dialog adds it. If it was added and the file exists, WidgetBox's Replace question comes first, when confirmOverwrite is set; Cancel answers not accepted.
  - Review Focus 4, with answers from another thread.
- [ ] Commit `feat(files): the system's own file dialogs on the desktop`.

### Task 6: Examples and docs

- [ ] game_ui, both hosts: `Window::setFullscreen`, and the checkbox follows `stateChanged` without emitting back.
- [ ] A minimum size for code_ide, dashboard, media_player and inventory: the smallest size their layouts are designed for.
- [ ] media_player: F11 toggles fullscreen and Escape leaves it; keep-awake only while fullscreen.
- [ ] scene_editor: `nativeFileDialogs`, off in smoke runs. dashboard, media_player and inventory smoke code uses `platform().windowOrigin()`.
- [ ] Grep every example for raw SDL window calls that the new API replaces. Hosts that show embedding still create their own SDL window.
- [ ] Docs: a new `docs/guides/windows.md`, linked from the README; mobile.md (orientation, fullscreen); embedding-sdl3.md (which calls work on attached windows, and applyState); the display-sleep change stated in app.hpp.
- [ ] Audit note: mark gaps 4 and 31 done. Release notes: the display may now sleep by default; the new Window members. Add a "Hardware checklist" section: native dialogs on Windows and macOS, rotation on an iPhone, fullscreen on each desktop.
- [ ] Full build, full ctest, g++-15 and clang -Werror on the changed files, docs check.
- [ ] Commit `refactor(examples): batch 6 windows; docs`.
