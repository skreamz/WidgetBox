# Gap batch 6: windows and native file dialogs — design

Gaps 4 and 31 of `docs/superpowers/notes/2026-12-20-v1-gap-audit.md`. Additive API, with one
deliberate change of behaviour: an app no longer keeps the display awake unless it asks to
(section 4).

## Why

An app can set its window's title and size, and nothing else. Fullscreen, a smallest size,
maximising, a frame limit, keeping the screen on and locking a phone's orientation all need raw
SDL calls through `platform().sdlWindow()`. Desktop apps also can't show the system's own file
dialog, which users expect because it has their bookmarks and recent folders.

## Goals, non-goals, anti-goals

- Goals: control a window's state and size limits from code, through the Window, for the main
  window, detached windows and windows an embedded host attached; choose vsync and a frame limit;
  keep the screen awake; lock the orientation at run time; native open, save and folder dialogs
  on Windows, macOS and Linux.
- Non-goals: exclusive fullscreen with a display mode of its own (fullscreen is the desktop's
  size, as current games and apps do); borderless and always-on-top windows; a fixed aspect
  ratio; saving the window's place between runs; a lower frame rate while unfocused.
- Anti-goals: a state the app reads that differs from what the user sees (the user can press the
  window's own buttons); a missing system dialog that looks as if the user pressed Cancel; a test
  that opens a real system dialog or talks to the real session bus.

## Approaches considered

1. **On Window, through new optional PlatformBackend calls** (chosen). `window.setFullscreen(true)`
   works the same in wb::App and in an embedded host, custom backends still compile, and widgets
   can reach it. Frame pacing, keep-awake and orientation belong to the app, so they go on App.
2. Everything on App. Smaller, but embedded hosts and detached windows get nothing.
3. Thin public wrappers over SDL calls in `sdl3::Platform`. Least code, but UI code would depend
   on the backend, and nothing would report a change the user made.

## Design

### 1. Window state

- `enum class WindowState { Normal, Maximized, Minimized, Fullscreen }`.
- `Window::setFullscreen(bool)`, `maximize()`, `minimize()`, `restore()`; `state()` and
  `isFullscreen()`; `Signal<WindowState> stateChanged`.
- **What `state()` reports is what the platform reported**, never what was asked for. Some
  systems apply a change later, and some refuse it. `stateChanged` fires once per real change,
  including those made with the window's own buttons.
- Leaving fullscreen returns to the state before it (maximised stays maximised).
- A call made before the window is first shown takes effect when it is shown.
- On Android, fullscreen hides the system bars. Maximise and minimise do nothing on phones.
- `PlatformCapabilities` gains `windowStates` and `windowLimits`, so an app can hide a
  Fullscreen setting where it can't work. Without them the calls do nothing.

### 2. Window size and limits

- `Window::setMinSize(Size)`, `setMaxSize(Size)` (a zero width or height means no limit on that
  axis), `setResizable(bool)`, with getters.
- `Window::setWindowSize(Size)` resizes the OS window without moving it. Today setScreenRect
  needs a position too. The Window's `size()` follows what the platform reports.
- All sizes are platform logical units, as `Window::size()`. They are converted again when the
  window moves to a display with another scale, so a minimum of 640 stays 640.
- A maximum below the minimum is raised to the minimum. Setting a limit that the current size
  breaks resizes the window.
- A non-resizable window can still be resized by code.

### 3. Frame pacing (App)

- `App::setVsync(bool)` (default on, as today) and `App::vsync()`. Off uses the renderer's
  lowest-latency mode the device supports, and stays on vsync if there is none; `vsync()` reports
  what is in use. It survives a device loss, and applies to every window.
- `App::setFrameLimit(double fps)`, 0 for none (the default). The loop waits instead of
  rendering early, but handles input as soon as it arrives. An idle app still renders nothing.
- `sdl3::Renderer::setVsync(bool)` for hosts that use the owning renderer without App. Hosts with
  their own frame loop already control both.

### 4. Keeping the screen awake (App)

- `App::setKeepAwake(bool)` and `keepAwake()`, default **false**.
- **Change of behaviour:** SDL stops the screen saver and display sleep for every app by
  default, and WidgetBox never undid that. So every WidgetBox app, editors included, keeps the
  display on today. With this batch only an app that asks does. Listed in the release notes.
- If the host set `SDL_HINT_VIDEO_ALLOW_SCREENSAVER` itself, that value is kept until
  setKeepAwake is called.
- Embedded hosts own SDL, so nothing changes for them.

### 5. Orientation on phones (App)

- `enum class ScreenOrientation { Any, Portrait, Landscape }` (`wb::Orientation` is already the Horizontal/Vertical enum); `App::setOrientation(ScreenOrientation)`.
  Portrait and Landscape allow both ways up. Until it is called, the package's own setting
  (`wb_add_app(ORIENTATIONS)`) applies. On the desktop it does nothing.
- SDL reads its orientation hint only when a window is created, so the change is applied by
  WidgetBox: the activity's requested orientation on Android, and on iOS the hint plus a request
  to UIKit to read it again.
- Documented limits, which are the systems' own: iOS allows only orientations the package lists;
  iPads in multitasking and large-screen Android devices may ignore the request.

### 6. AppOptions

New fields appended at the end: `minSize`, `maxSize`, `resizable = true`,
`windowState = WindowState::Normal`, `vsync = true`, `frameLimit = 0`, `keepAwake = false`. The
window opens in the right state, with no visible jump.

### 7. Native file dialogs

- `AppOptions::nativeFileDialogs = false`, and `sdl3::FileSystem::setNativeDialogs(bool)`. When
  on, `wb::openFileDialog` shows the system's dialog on Windows, macOS and Linux, for all four
  modes, with the title, filters, start folder and default name. The result has the same form as
  today. Off stays the default, because a game or a themed app wants the WidgetBox dialog.
- The dialog belongs to the window it was opened from, and that window takes no input while the
  dialog is open. FileSystem gains a `showSystemPickerFor(Window&, ...)` hook, which calls
  today's `showSystemPicker` by default, so existing file systems keep working.
- **If the system has no dialog** (Linux without a desktop portal or zenity), or it reports an
  error, even later, the WidgetBox dialog opens instead. An error is never reported as a cancel.
- **Saving:** the system asks before replacing a file, so `confirmOverwrite = false` can't turn
  that off; documented. When WidgetBox adds the missing `defaultExtension` and the resulting file
  exists, the system has not asked about it, so WidgetBox asks before answering.
- Documented limits: `showHidden` and the icons don't apply, and Linux portals don't report
  which filter was used, so `filterIndex` is then the one asked for.
- A headless app never opens a system dialog.

### Examples

- **game_ui (both hosts):** the Fullscreen setting uses `Window::setFullscreen` instead of SDL,
  and follows `stateChanged`, so the checkbox is right when the system changes the state.
- **code_ide, dashboard, media_player, inventory:** a minimum size each.
- **media_player:** a fullscreen shortcut, and the screen kept on only while it is fullscreen.
- **scene_editor:** native file dialogs, off in its smoke runs. editor_shell keeps the
  WidgetBox dialog, so both stay shown.
- **The smoke code** in dashboard, media_player and inventory that reads the window's position
  through SDL uses `platform().windowOrigin()`.

## Left to the builder

- **Where the parts live:** the pure decisions (when the next frame is due, limits in another
  scale, state from window flags, the save name and its overwrite question) as functions tested
  without a window.
- **Tests, including:**
  - the user maximising, then the app reading `state()`;
  - fullscreen from maximised and back, and a request made before the first frame;
  - limits after a change of display scale, and a maximum below the minimum;
  - a frame limit with input arriving between frames, and with a timer due sooner;
  - vsync off kept after a device is re-created;
  - the display allowed to sleep by default, and kept awake on request;
  - the native dialog through the existing fake hooks only: cancel, an error inside the call, an
    error afterwards, a second request while one is open, the window or the app closing while it
    is open, and an added extension that names an existing file.
- **Can't be proven here:** the native dialogs on Windows and macOS, and rotation on a real
  iPhone. CI builds them; they go on the pre-release hardware checklist.
