# Windows, frame pacing and file dialogs

This guide covers what an app controls about its windows from code: the state (fullscreen,
maximised, minimised), size limits, vsync, a frame limit and a game's loop, keeping the screen awake, the
orientation on phones, and the system's own file dialogs on the desktop. Everything here goes
through `wb::Window` and `wb::App`; no app needs `platform().sdlWindow()` for it.

Sizes are platform logical units, the units of `Window::size()`. They are converted again when a
window moves to a display with another scale, so a minimum of 640 stays 640.

## 1. Window state

```cpp
wb::Window& w = app.window();
w.setFullscreen(true);     // the whole display, at the desktop's size
w.maximize();
w.minimize();
w.restore();               // back from minimised or maximised (not from fullscreen)
w.stateChanged.connect([](wb::WindowState s) { /* Normal, Maximized, Minimized, Fullscreen */ });
```

- **`state()` is what the platform reported**, never what was asked for. Some systems apply a
  change later, some refuse it, and the user can press the window's own buttons. `stateChanged`
  fires once per real change, whoever made it. A settings checkbox follows `stateChanged` (with
  `setChecked`, which emits nothing back) rather than trusting its own click.
- Leaving fullscreen returns to the state before it: a maximised window stays maximised.
- A call made before the window is first shown takes effect when it is shown, with no visible
  jump. `AppOptions::windowState` opens the main window in a state.
- The last request wins, also when several are made before the system has applied the first.
- On Android fullscreen hides the system bars, on iOS the status bar. Maximise and minimise do
  nothing on phones.
- `PlatformCapabilities::windowStates` tells whether the calls work at all (false without a
  platform, for example headless hosts), so an app can hide a Fullscreen setting where it can't.

## 2. Size limits and resizing

```cpp
w.setMinSize({800, 560});   // a zero width or height is no limit on that axis
w.setMaxSize({0, 0});
w.setResizable(false);      // the user can't resize it; code still can
w.setWindowSize({1280, 800});  // resizes without moving the window
```

- A maximum below the minimum is raised to the minimum. Setting a limit that the current size
  breaks resizes the window. `size()` follows what the platform reports after `setWindowSize`.
- `AppOptions::minSize`, `maxSize` and `resizable` set them for the main window, and
  `WindowDesc::limits` for a detached window, from the start.
- They need `PlatformCapabilities::windowLimits`, which phones don't have.

## 3. Frame pacing

- `App::setVsync(bool)` (default on). Off uses the lowest-latency way to present that the device
  supports and stays on vsync where there is none; `vsync()` reports what is in use. It survives a
  GPU device loss and applies to every window. Hosts that use `sdl3::Renderer` without `App` call
  `Renderer::setVsync`.
- `App::setFrameLimit(double fps)`, 0 for none (the default). The loop sleeps until the next frame
  is due, but handles input, posts and timers at once. An idle app still renders nothing.
- After a frame that no window could show (no swapchain image, a failed frame) the loop waits up to
  16 ms before the next, since vsync does not hold such frames back. Events still end the wait.

### The loop of a game

An App draws when the UI asks for it. A game wants a frame all the time, its own step before each,
and first look at the input:

```cpp
app.setContinuous(true);
app.setUpdateHandler([&](double dt) { world.update(std::min(dt, 0.1)); });
app.setEventFilter([&](const SDL_Event& e) {
    // true keeps the event from the UI
    return e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && world.click(e.button.x, e.button.y);
});
```

- **`setContinuous(true)`** draws a frame in every step of the loop, held back by vsync and the frame
  limit. It draws nothing, and the loop sleeps, while no window is visible or the app is suspended.
  A minimised game stands still; one that must go on, as an online game, does that work in a `Context`
  timer or on a thread. In the background of a phone nothing of the App runs, timers included, and the
  system may stop or end the whole process: save in the lifecycle handler, at `DidEnterBackground`, and
  catch up after the return ([mobile guide](mobile.md), section 3).
- **`setUpdateHandler`** runs before every `Context::update`, also in a step that draws nothing and
  while the user drags a window's edge. `dt` is real seconds, 0 at first. Time in the background of a
  phone is left out, but time spent minimised is not: **clamp `dt`**. An animation it starts plays from
  its beginning, and a timer or a toast has its whole time, however long the app rested before ([animation guide](animation.md), section 3).
- **`setEventFilter`** sees each SDL event first. It can keep presses, motion, the wheel and text. It
  can't keep releases, so that nothing in the UI stays pressed, nor window events. A kept key still types
  its text unless `SDL_EVENT_TEXT_INPUT` is kept too. Stick and trigger values below 0.35 always reach
  the UI, since it lets go of them there.
- **Kept input still sets the input family**, so a `ButtonPrompt` in the HUD shows the pad's buttons
  while the game keeps the pad's input. A host with its own loop calls `Platform::noteKeptInput` with
  what it keeps.
- **Let motion through**, also over the game's own area, and keep only the press: the UI needs it to
  end a hover. Keep motion only while the game has the mouse to itself (relative mouse mode).
- `App::suspended()` is true between `DidEnterBackground` and `WillEnterForeground`.
- An exception from any of them, or from a scene's callbacks, comes out of `iterate()` (or `run()`).
  The loop can go on after it; while every step throws, it waits up to 16 ms between them. When the
  app is not continuous and a scene threw, request the next frame yourself
  (`Context::requestRedraw`). On Vulkan the App also asks by itself after a scene's `prepare` threw,
  since no window got that frame, so a `prepare` that keeps throwing throws again, less and less often.

The [game UI guide](game-ui.md), section 3, has a whole game with its scene, on each renderer.

## 4. Keeping the screen awake

`App::setKeepAwake(true)` keeps the display on and the screen saver away, for a film or a game
played with a gamepad. The default is false: **an App lets the display sleep**. Earlier versions
kept every WidgetBox app's display on, because SDL does that by default. A host that sets
`SDL_HINT_VIDEO_ALLOW_SCREENSAVER` itself keeps its value until it calls `setKeepAwake`.

The media player example keeps the screen on only while it is fullscreen:

```cpp
app.window().stateChanged.connect([&app](wb::WindowState s) {
    app.setKeepAwake(s == wb::WindowState::Fullscreen);
});
```

## 5. Orientation on phones

`App::setOrientation(wb::ScreenOrientation::Landscape)` locks the app to landscape (either way
up); `Portrait` likewise, `Any` frees it. Until it is called, the package's own setting
(`wb_add_app(... ORIENTATIONS ...)`) applies. It does nothing on the desktop. iOS allows only the
orientations the package lists; iPads in multitasking and large-screen Android devices may ignore
the request. See [WidgetBox on phones](mobile.md), section 5.

## 6. The system's own file dialogs

`wb::openFileDialog` draws the WidgetBox file dialog by default: a game or a themed app wants it to
match. A desktop tool can show the system's dialog instead, with its bookmarks and recent folders:

```cpp
wb::App app{wb::AppOptions{.title = "Editor", .nativeFileDialogs = true}};
// or: std::static_pointer_cast<wb::sdl3::FileSystem>(app.fileSystem())->setNativeDialogs(true);
wb::openFileDialog(app.window(), app.fileSystem(), {.title = "Open Scene", .filters = {{"Scenes", {"*.scene"}}}},
                   [](const wb::FileDialogResult& r) { /* as with the WidgetBox dialog */ });
```

- All four modes, with the title, the filters, the start folder and the default name. The answer
  has the same form as the WidgetBox dialog's.
- The dialog belongs to the window it was opened from. That window takes no pointer, key or
  gamepad input until the answer; releases still arrive, so nothing stays held.
- **No system dialog** (Linux without a desktop portal or zenity), or an error, even one reported
  after the dialog showed: the WidgetBox dialog opens with the same request. An error is never
  answered as a cancel.
- One request at a time: another while one is open answers not accepted. On Linux closing the
  parent window does not close a portal or zenity dialog; until such a dialog answers (its answer
  is then dropped), a new request opens the WidgetBox dialog rather than a second system dialog.
- **Escape gives up.** Escape pressed in the blocked window abandons the request: `done` gets not
  accepted, the window takes input again, and the dialog's later answer is dropped. Until that
  dialog answers, a new request opens the WidgetBox dialog rather than a second system dialog (if
  it never answers, they all do). This is the way out of a dialog that never answers, such as a
  desktop portal that crashed. On Windows and macOS the parent gets no keys while the dialog is
  open, so nothing changes there.
- **Language:** the system's dialog is in the system's language, whatever `Context::setStrings` was
  given. The WidgetBox dialog, and WidgetBox's own question below, follow the app's
  ([languages guide](languages.md)).
- **Saving:** the system asks before replacing a file, so `confirmOverwrite = false` can't turn
  that off. When WidgetBox adds the missing `defaultExtension` and that names an existing file,
  WidgetBox asks before answering.
- Limits: `showHidden` and the icons don't apply; on macOS the dialog is a sheet of its window,
  which has no title bar, so the title doesn't show; Linux portals and macOS don't report which filter
  was used, so `filterIndex` is then the one asked for; on Linux an Open dialog starts in the
  folder without the default name.
- A headless App never shows one, and nor does a video driver without windows (offscreen, dummy):
  tests get the WidgetBox dialog.
- Phones keep their own pickers ([WidgetBox on phones](mobile.md), section 19).

A custom `FileSystem` with a picker of its own that needs the parent window overrides
`showSystemPickerFor(Window&, options, done)`; its default calls `showSystemPicker`.

## 7. Embedded hosts

A host that owns its SDL window and gives it to `sdl3::Platform::attachWindow` gets all of
sections 1, 2 and 6 for it; see the [embedding guide](embedding-sdl3.md), section 1. Frame pacing,
the game loop, keep-awake and orientation are the host's own: its loop and its SDL calls decide them.
