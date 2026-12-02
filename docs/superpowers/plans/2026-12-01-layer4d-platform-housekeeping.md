# WidgetBox Layer 4d: The Platform Module and Phone Housekeeping Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:**
- **Real haptics.** The 4a `HapticsBackend` hook gets real implementations on Android, iOS and macOS. `wb::App` installs them, and dragging a selection handle ticks once per caret stop.
- **Idle means idle.** A still app draws no frames on a phone. It wakes for input and for every animation start. A device test counts the frames.
- **`LowMemory` frees what can be rebuilt:** text layouts, glyph pages not in use, the CPU copies of images that can be reloaded, and the renderers' layer and pool textures. It reports what it freed.
- **Android activity re-creation no longer ends the app.** The `Context`, its widgets and its state survive, and the window, the surface and the native module re-bind to the new activity.
- **Files on phones:**
  - `showSystemPicker` works on Android (the Storage Access Framework, through SDL's dialog) and on iOS (`UIDocumentPickerViewController`, in the native module);
  - picked files are read and written through `sdl3::readFile` and the new `sdl3::writeFile`;
  - `places()` lists the app's own storage on phones.

(Layer 4 design §2 goals 3, 8, 9 and 10; §6 "4d", "A new platform module", "Idle pacing", "Activity re-creation", "CI cost"; §8 "An idle test".)

**Architecture:**
- **Everything that calls the OS lives in `widgetbox::native`** (`src/native`). The exception is what SDL already covers, which stays in `src/sdl3`: the Android file dialog, the content-URI I/O and the storage paths.
- **The core gains values and hooks only:**
  - `Context::trimMemory()`;
  - texture reloaders;
  - `RendererBackend::trimMemory()`;
  - `FontProvider::trimMemory()`;
  - the per-stop handle haptic.
- **`native::Platform` gains a `HapticsBackend`.** `wb::App` installs it with `ctx.setHaptics`, unless the app installed its own first.
- **`wb::App` reacts to these events:**
  - **`Lifecycle::LowMemory`:** it calls `trimMemory()` before the app's `onLifecycle` handler.
  - **A new Android activity:** it re-attaches the native module.
- **Activity re-creation** is handled in `WidgetBoxActivity` (Java). SDL's `onDestroy` normally ends `main`. When `isChangingConfigurations()` is true, the activity stops SDL from doing that, and when the new activity is created it keeps SDL's main thread running. Task 6 verifies this on the test emulator before building on it.

**Tech Stack:** As 4c: the C++26 common subset, CMake 4.4, Ninja and doctest 2.4.12; SDL 3.4.18 (lavapipe builds against Ubuntu's 3.4.2); NDK r30 and Gradle (`platform/android`, minSdk 26, targetSdk 36); Xcode (iOS 15 simulator). New native code is in Java (JNI `RegisterNatives`), Objective-C++ (`.mm`, ARC) and C++. No new dependency.

**Spec:** `docs/superpowers/specs/2026-11-29-layer4-mobile-polish-design.md` (approved 2026-11-29). The overall design and the 4a–4c guarantees still bind, including `include/widgetbox/gesture.hpp` rules 1–8 and the 4c native-module rules in `include/widgetbox/native.hpp`.

**Depends on** `main` at 3170104 (4c merged, CI green). The branch is `layer4d`.

## Global Constraints

- **Language and libraries:**
  - C++26, the subset all target compilers support.
  - The iOS 15 and NDK bans: no `std::filesystem`, `std::format`, `std::regex`, float `from_chars`/`to_chars`, `atomic::wait`, `barrier`/`latch`, `std::expected` or `std::span::at`, and no C++23 library feature missing from the NDK's or Apple's libc++.
  - MIT; ASCII-only public headers; `-Werror`. Every new target calls `wb_set_warnings`.
  - doctest test names contain no `;`. No enumerator is named `None` (X11).
  - Public headers of `widgetbox::native` include no OS header.
- **The core takes no OS calls** (spec §5).
- **No new heavy dependency.**
  - iOS uses UIKit plus `UniformTypeIdentifiers` (iOS 14+), a system framework.
  - Android uses only the platform SDK and SDL's Java.
  - **SDL's sources are never patched.** Every change to SDL's behaviour goes in WidgetBox's own Java or C++. `platform/android`'s copy of SDL's Java is SDL's, unchanged.
- **Timing:**
  - Bounds are counted, never wall-clock, in tests.
  - Nothing polls.
  - A still window with nothing focused has `needsRedraw() == false` and `timeUntilNextTimer() == nullopt`.
- **Traps CI has already caught:**
  - No range-for over a member or `.at()` of a temporary (clang-20 `-Wdangling-gsl`).
  - No `int += bool` (MSVC).
  - No `%zu` in `SDL_Log` (MinGW).
  - Zero-allocation tests warm up by running the whole measured script once (MSVC vectors grow 1.5x).
  - GCC `-Wshadow` ≈ MSVC C4458: never name a local after a member, inherited or of an enclosing class.
  - No implicit narrowing.
  - No SDL symbol newer than 3.4.2 without `SDL_VERSION_ATLEAST(3, 4, 3)`. `SDL_ShowFileDialogWithProperties`, `SDL_GetAndroidInternalStoragePath` and `SDL_GetAndroidCachePath` are 3.2 symbols.
  - Objective-C++ builds with `-fobjc-arc` and `OBJCXX_STANDARD 26`.
  - A smoke test that asserts animations run sets `ctx.setReducedMotionOverride(false)` right after creating the App, before any animation starts. CI's Windows and macOS runners report Reduce Motion on.
- **Android:**
  - Android testing runs only through `cmake -DJOB=android -P tools/ci/run.cmake`, on the isolated `widgetbox-test` emulator (port 5580).
  - Never run a bare adb. Never touch emulator-5554, emulator-5556 or device 3B15AB00E3K00000. Never move, rename or delete an AVD.
  - The smoke script changes the emulator's settings (`wm density`, `font_scale`, `animator_duration_scale`, night mode) only through `adbx`. It restores each one before the next step that depends on the defaults, and again in the EXIT `trap`.
  - Smoke holds are one device shell with a 2 s hold.
- **CI cost** (spec §6):
  - **On every push:** the cheap new checks run in the existing jobs.
    - the core, sdl3 and native tests;
    - the haptic marker, the trim-memory marker and the `places()` marker in the existing smoke run.
  - **Only on dispatch:** the device steps for idle frames, activity re-creation and the file pickers. They run only when the workflow input `extended` is `true`, which sets `-DEXTENDED=ON` for `run.cmake`, and `run.cmake` sets `WB_SMOKE_EXTENDED=1` for the scripts.
  - **No nightly schedule** is added in 4d (the user's cost rule). 4g decides it together with the store builds.
- **Local test jobs:**
  - `cmake -DJOB=<default|tsan|libcxx|lavapipe|nocode|android> -P tools/ci/run.cmake`, with `-DEXTENDED=ON` for the extended Android steps.
  - Iterate in `build-ci-default`. The suites are `widgetbox_core_tests`, `widgetbox_alloc_tests`, `widgetbox_sdl3_tests`, `widgetbox_native_tests` and `widgetbox_vulkan_tests` (the GPU harness), each run as `-sf="*<file>.cpp"`.
  - Never push or trigger a workflow from a task.
  - Windows, macOS and iOS code is verified by CI only. Keep those files small, and keep their logic in shared pure functions tested on Linux.
- **Verification:**
  - Confirm that `cmake --build` exited 0 before trusting ctest. Use `--no-tests=error`.
  - Check the sanitizer logs: `grep -c "runtime error"` for UBSan and `grep -c "WARNING: ThreadSanitizer"` for TSan.
  - Report anything not run as **not run**.
- **Existing behaviour is the default.** Every existing test passes unchanged. These are the intended changes, each pinned by its own test:
  1. With the native module present, `wb::App` installs real haptics (Task 2). An app that set its own `HapticsBackend` before the App's first iteration keeps it.
  2. `Lifecycle::LowMemory` now trims before the app's `onLifecycle` handler runs (Task 3).
  3. On Android and iOS, `sdl3::FileSystem::showSystemPicker` returns true for Open, OpenMultiple and Save, and on iOS for SelectFolder too (Tasks 7 and 8). Desktop is unchanged: it returns false, so the WidgetBox dialog opens.
  4. On Android and iOS, `places()` starts with "Documents" and "Cache" (Task 5).
- **Lifetime:**
  - Every new signal emits inside a `Context::DispatchGuard`.
  - A picker's `done` runs once, on the host thread, through `Context::post`. If the `Context` is gone it does not run.
  - The haptics backend is detached (`ctx.setHaptics(nullptr)`) before the native `Platform` is destroyed.
  - A texture reloader is dropped with its texture.

## Review Focus

1. **Trimming while things are live.**
   - Cases:
     - `trimMemory()` during a running animation, mid-fling, or with a layer effect on screen;
     - trimming twice in a row;
     - trimming while suspended (backgrounded, which is when Android sends it);
     - a device loss right after a trim.
   - Expected:
     - The next frame renders the same pixels as before the trim.
     - The second trim frees 0 bytes.
     - A suspended trim does not render.
     - A dropped CPU copy is reloaded before any upload needs it: resume, device loss or `updateTexture`.
     - A reloader that returns `nullopt` leaves that texture blank rather than crashing, and logs once.
   - Tests:
     - Task 1: "a trimmed context renders the same frame", "a second trim frees nothing" and "device loss after a trim reloads dropped pixels".
     - Task 3: "a trim between frames keeps the GPU frame identical" (SDL GPU and Vulkan).
2. **Haptics from odd threads and states.**
   - Cases:
     - a haptic during suspend;
     - a haptic after the window detaches;
     - many haptics in one frame;
     - the system's touch-feedback setting turned off.
   - Expected:
     - Nothing is called while suspended. The call drops silently after a detach.
     - At most one haptic per kind reaches the OS per frame, so a handle dragged across 30 stops in one frame ticks once.
     - Android's `performHapticFeedback` obeys the system setting by itself. Don't pass `FLAG_IGNORE_GLOBAL_SETTING`.
   - Test (Task 2): "haptics coalesce to one per kind per frame and drop while suspended".
3. **Pickers and lifetime.**
   - Cases:
     - the app's window is destroyed while the picker is open;
     - the activity is re-created while SAF is showing;
     - a second `showSystemPicker` while one is open;
     - the user cancels.
   - Expected:
     - `done` runs at most once, on the host thread, or never if the `Context` is gone.
     - A second request while one is open returns false, so the WidgetBox dialog takes it.
     - A cancel gives `accepted == false` with no paths.
   - Tests:
     - Task 5: "a second picker request while one is open returns false" and "done never runs after the FileSystem's Context is destroyed".
     - Tasks 7 and 8: the cancel paths on the device.
4. **Re-creation in the middle of something.**
   - Cases:
     - re-creation with the keyboard up, during a long press, during an animation, or with a popup open;
     - two re-creations in a row;
     - a re-creation followed by HOME and resume.
   - Expected:
     - The `Context`, its widgets, focus and timers survive. Tracked gestures cancel, as they do on suspend.
     - The keyboard rectangle and the safe insets refresh from the new activity.
     - The native module's Java callbacks are bound to the new activity, and the old ones are removed.
     - The process id stays the same, and the smoke counter keeps counting.
   - Test (Task 6): the smoke step re-creates twice, with the keyboard up the first time, and expects the same pid and counter.
5. **Idle with things that like to stay awake.**
   - Cases:
     - a focused `TextField`, whose caret blinks;
     - an animated skin on screen;
     - a finished fling with an overscroll spring;
     - a `Toast` that expired;
     - a hover that left;
     - a tooltip that closed;
     - a `ProgressBar` in indeterminate mode.
   - Expected:
     - Only the caret blink, the animated skin and the indeterminate bar ask for frames, and they are documented as doing so.
     - Every other case goes to rest within a bounded number of updates.
   - Test (Task 4): "every built-in widget goes to rest" (the gallery sweep).

---

### Task 1: Core memory trimming

**Files:**
- Modify:
  - `include/widgetbox/context.hpp` and `src/core/backend.cpp`, where the texture registry and `resume` live;
  - `include/widgetbox/backend.hpp` (`RendererBackend::trimMemory`);
  - `include/widgetbox/font.hpp`, `include/widgetbox/text.hpp` and `src/text/*` (`FontSystem` and `GlyphCache`);
  - `include/widgetbox/text_cache.hpp`;
  - `src/core/theme_file.cpp`, where theme images are decoded from files, to register reloaders.
- Test: `tests/core/test_memory_trim.cpp`; in `tests/alloc/`, a trim-free steady frame (extend the nearest existing alloc file).

**Interfaces:**
- Produces (`context.hpp`):
  ```cpp
  struct MemoryTrimReport {
      std::size_t textLayoutBytes = 0;   // TextCache bytes freed
      std::size_t glyphPages = 0;        // glyph atlas pages dropped
      std::size_t glyphBytes = 0;        // their CPU bytes
      std::size_t imagePixelBytes = 0;   // CPU copies of reloadable textures dropped
      std::size_t rendererBytes = 0;     // RendererBackend::trimMemory()
      std::size_t total() const;
  };
  // Context:
  MemoryTrimReport trimMemory();  // host thread; never renders; requests a redraw if not suspended
  // A reloader returns the texture's full pixels (as passed to createTexture) or nullopt on failure.
  using TextureReloader = std::function<std::optional<std::vector<std::byte>>()>;
  void setTextureReloader(TextureId id, TextureReloader reload);  // unknown id: ignored
  ```
- Produces (`backend.hpp`): `virtual std::size_t trimMemory() { return 0; }` on `RendererBackend`. It returns the bytes freed; Task 3 implements it.
- Produces (`font.hpp`): `struct FontTrim { std::size_t pages = 0, bytes = 0; };` and `virtual FontTrim trimMemory() { return {}; }` on `FontProvider`. `FontSystem` implements it by dropping the glyph pages that no glyph drawn in the last painted frame uses, and then bumps `atlasGeneration()`.
  - If telling which pages are in use needs per-glyph bookkeeping on the draw path that a frame would pay for, drop every page instead (the visible text re-rasterises once). Record that as a ruling, and say which in the report.
- **Texture CPU copies:**
  - A texture with a reloader may have its `pixels` dropped by `trimMemory()`.
  - Every path that needs the pixels reloads them first: `resume` after a device loss, `uploadAllTextures`, `setRenderer` and a partial `updateTexture`.
  - A reload that returns `nullopt` gives a fully transparent texture of the same size, and logs once per texture through the context's warning path.
  - `ThemeFile`'s file images register a reloader that re-reads and decodes the same path with the same read callback.
- `trimMemory()` calls `textCache().clear()`, the font provider's `trimMemory()`, the texture drop and `renderer_->trimMemory()` (when a renderer is usable), and returns the sum.

- [ ] **Step 1: Write the failing tests** in `tests/core/test_memory_trim.cpp`, using the core fake renderer and the real `FontSystem`:
  - "trimMemory frees text layouts and reports them": lay out three `Label`s, trim, and expect `textLayoutBytes > 0` and `textCache().bytes() == 0`.
  - "glyph pages no glyph in the last frame uses are dropped": draw text in two fonts, then draw only one. Trim, and expect `glyphPages >= 1` and `atlasGeneration()` changed.
  - "a reloadable texture's CPU copy is dropped and reloaded on device loss": counting reloader. Trim, `deviceLost()`, `resume()`, and expect one reload and the fake renderer receiving identical bytes.
  - "a partial updateTexture reloads a dropped copy first".
  - "a reloader returning nullopt gives a transparent texture and one warning".
  - "a trimmed context renders the same frame": the fake renderer's draw list after the trim equals the one before, except the texture ids that were re-created.
  - "a second trim frees nothing".
  - "a suspended trim does not render".
  - "a texture without a reloader keeps its pixels".
- [ ] **Step 2: Run** `build-ci-default/tests/widgetbox_core_tests -sf="*test_memory_trim.cpp"`. Expected: FAIL to compile (no `trimMemory`).
- [ ] **Step 3: Implement** the interfaces above.
- [ ] **Step 4: Run** the file, the core and alloc suites, and the `libcxx` and gcc-15 jobs. Expected: PASS. The steady frame with no trim allocates nothing, as before.
- [ ] **Step 5: Commit** `feat(core): trimMemory frees text layouts, unused glyph pages and reloadable image copies`.

### Task 2: Real haptics

**Files:**
- Create: `src/native/haptics.cpp` (pure mapping functions and the coalescing front), `src/native/haptics_apple.mm`, `tests/native/test_haptics.cpp`.
- Modify:
  - `include/widgetbox/native.hpp`, `src/native/native.cpp`, `src/native/native_detail.hpp` and `src/native/CMakeLists.txt`;
  - `src/native/android.cpp` and `platform/android/app/src/main/java/org/widgetbox/app/WidgetBoxNative.java`;
  - `src/sdl3/app.cpp`;
  - `src/core/touch_selection.cpp` (the per-stop tick), with its test in `tests/core/test_touch_selection.cpp`;
  - `tests/mobile/smoke_app.cpp` and `tools/mobile/android_smoke.sh`.

**Interfaces:**
- Produces (`native.hpp`):
  ```cpp
  // Platform:
  HapticsBackend& haptics();   // lives as long as the Platform; a no-op where the OS has none
  // Pure, tested everywhere:
  int androidHapticConstant(HapticFeedback f, int sdkInt);
  // Selection -> CLOCK_TICK (4); Light -> VIRTUAL_KEY (1); Medium -> LONG_PRESS (0);
  // Heavy -> sdkInt >= 30 ? REJECT (17) : LONG_PRESS (0)
  enum class AppleHaptic : std::uint8_t { Selection, ImpactLight, ImpactMedium, ImpactHeavy };
  AppleHaptic appleHaptic(HapticFeedback f);
  ```
- **The front (`haptics.cpp`):**
  - `perform` records at most one pending request per kind.
  - `poll()` sends the pending requests to the OS, in the order Selection, Light, Medium, Heavy. So the OS sees at most one request per kind per host iteration.
  - Nothing is sent while the `Context` is suspended: pending requests are cleared on suspend.
  - With no window attached, requests are dropped.
- **Android:** `WidgetBoxNative.haptic(int constant)` runs `performHapticFeedback(constant)` on the UI thread, on the SDL surface's view (`SDLActivity.getContentView()`), with no flags.
  - A debug build logs `WidgetBoxNative: haptic <constant> -> <result>`. A release build logs nothing.
- **iOS** (`haptics_apple.mm`):
  - `UISelectionFeedbackGenerator` for Selection, and `UIImpactFeedbackGenerator` with the light, medium and heavy styles for the impacts.
  - The generators are created lazily and kept, and `prepare` is called after each use.
- **macOS:** `NSHapticFeedbackManager.defaultPerformer`.
  - Selection uses `NSHapticFeedbackPatternAlignment`, and the impacts use `NSHapticFeedbackPatternGeneric`, at `NSHapticFeedbackPerformanceTimeNow`.
  - Mac hardware with no Force Touch trackpad ignores it, by design.
- **Windows and Linux:** no-op.
- **`wb::App`:**
  - Installs `nativePlatform->haptics()` with `ctx->setHaptics` in `initNative()`, unless `ctx->haptics()` is already non-null.
  - Clears it (only if it is still the installed one) before destroying the `native::Platform`.
  - Because the App constructor runs first, "an app that set its own" means an app that calls `setHaptics` after the App exists. That replaces the App's backend, and the App leaves it alone at teardown.
- **The per-stop tick (core):** while a selection handle is dragged, `Context::haptic(HapticFeedback::Selection)` fires each time the dragged end moves to a different caret stop (4b follow-up). The existing grab tick stays.
- **Smoke:** the smoke app's `LogHaptics` wraps whatever `ctx.haptics()` was (the native backend) and forwards each call after logging. On Android, the script then also waits for `WidgetBoxNative: haptic 0 -> true` after the dock long press. The emulator has a vibrator HAL, so the call returns true. If it returns false there, record the evidence and accept `-> (true|false)`, which proves the path anyway.

- [ ] **Step 1: Write the failing tests:**
  - In `tests/native/test_haptics.cpp`:
    - "androidHapticConstant maps every kind at API 26 and 30";
    - "appleHaptic maps every kind";
    - "haptics coalesce to one per kind per frame and drop while suspended", using a test-only sink in `native_detail.hpp`;
    - "the App installs native haptics unless the app replaced them", in `tests/sdl3/test_app.cpp`, with the offscreen driver.
  - In `tests/core/test_touch_selection.cpp`: "dragging a handle ticks once per caret stop crossed".
- [ ] **Step 2: Run** the native, sdl3 and core files. Expected: FAIL to compile.
- [ ] **Step 3: Implement**, then add the smoke wait to `android_smoke.sh`.
- [ ] **Step 4: Run** the native, sdl3, core and alloc suites, the `tsan` job, and `cmake -DJOB=android -P tools/ci/run.cmake`. Expected: PASS. Quote the haptic log line in the report. Apple code compiles in CI only: **not run**.
- [ ] **Step 5: Commit** `feat(native): real haptics on Android, iOS and macOS, a tick per caret stop`.

### Task 3: Renderer trimming and LowMemory in the App

**Files:**
- Modify:
  - `src/sdl3/gpu_core.hpp`, `src/sdl3/gpu_core.cpp`, `src/sdl3/effects.cpp` and `src/sdl3/renderer.cpp` (`trimMemory`);
  - `src/vulkan/effects.cpp` and `src/vulkan/renderer.cpp` (`trimMemory`);
  - `src/sdl3/app.cpp` (`applyLifecycle`);
  - `tests/mobile/smoke_app.cpp` and `tools/mobile/android_smoke.sh`;
  - `docs/guides/mobile.md`, the "`LowMemory` is only forwarded" sentence.
- Test: `tests/sdl3/test_gpu_trim.cpp` (GPU tests, which skip without a device the way the existing ones do), `tests/vulkan/test_trim.cpp`, and `tests/sdl3/test_app.cpp`.

**Interfaces:**
- Consumes: Task 1's `RendererBackend::trimMemory()` and `Context::trimMemory()`.
- **What the renderers' `trimMemory()` frees:** both renderers destroy every layer-cache and pool texture that no draw of the current frame holds, whatever its age, and return their bytes. This is the eviction `evict()` does after 120 idle frames, done now. It never runs inside a frame: the call comes from the host thread between frames.
- **`wb::App`, on `Lifecycle::LowMemory`:**
  - It calls `ctx->trimMemory()` first, then logs `wb::App: low memory, freed %llu bytes (text %llu, glyphs %llu, images %llu, renderer %llu)`, then calls the app's `onLifecycle`.
  - The test "TERMINATING quits and wakes, LOW_MEMORY only notifies" keeps its assertions unchanged, and a new test checks the trim.
- **Smoke:**
  - The smoke app logs `WB_SMOKE low-memory freed=%llu` from its `onLifecycle(LowMemory)`, reading the App's last report through a new `MemoryTrimReport App::lastTrim() const`.
  - The script runs `adbx shell am send-trim-memory <package> RUNNING_LOW` after the HOME/resume step, expects a `low-memory freed=[1-9]` line, and then expects the next frame marker that is already in the script (the app still draws).

- [ ] **Step 1: Write the failing tests:**
  - "the SDL GPU renderer's trimMemory frees idle layer textures and keeps the frame identical": render a layer effect, trim between frames, render again, and compare the readback with the first.
  - The same for Vulkan in `tests/vulkan/test_trim.cpp`.
  - "LowMemory trims before onLifecycle", in `test_app.cpp`: push `SDL_EVENT_LOW_MEMORY`, and in the handler `app.lastTrim().textLayoutBytes > 0` already holds.
- [ ] **Step 2: Run** them. Expected: FAIL to compile.
- [ ] **Step 3: Implement**, add the smoke step, and update the `mobile.md` sentence.
- [ ] **Step 4: Run** the sdl3, vulkan, core and alloc suites, the `lavapipe` job, and the android job. Expected: PASS. Quote the `low-memory freed=` line.
- [ ] **Step 5: Commit** `feat: renderers trim idle GPU textures, wb::App trims on LowMemory`.

### Task 4: Idle pacing

**Files:**
- Create: `tests/core/test_idle_rest.cpp`.
- Modify:
  - only the widgets the sweep finds awake;
  - `tests/sdl3/test_app.cpp`;
  - `tests/mobile/smoke_app.cpp`, `tools/mobile/android_smoke.sh`, `tools/mobile/ios_smoke.sh`, `tools/ci/run.cmake` (`EXTENDED`) and `.github/workflows/ci.yml` (the `extended` input).

**Interfaces:**
- **The rest rule:** after the last input and the last animation start, a window goes to rest within 600 updates of 1/60 s (10 s of frame clock). At rest, `needsRedraw()` is false and `timeUntilNextTimer()` is `nullopt`. These are the only exceptions, and each is documented on its widget:
  - a focused text widget's caret blink, a timer;
  - an animated skin on screen;
  - an indeterminate `ProgressBar`;
  - an endless animation the app started.
- **`ci.yml`:**
  - A `workflow_dispatch` input, `extended: { type: boolean, default: false }`.
  - The android job passes `-DEXTENDED=ON` when it is true, and so does the ios job.
  - Pushes never set it.
- **`run.cmake`:** `EXTENDED` sets the environment variable `WB_SMOKE_EXTENDED=1` for the smoke scripts. It is ignored by the other jobs.
- **Smoke idle mode:**
  - The flag `--wb-smoke-idle` runs the smoke app without `--wb-smoke-continuous`. Nothing is focused, and no endless animation runs.
  - **Rest marker:** when the App's loop next blocks, with `needsRedraw()` false and `timeUntilNextTimer()` nullopt, it logs `WB_SMOKE idle-rest frames=%llu`, using `App::frameCount()`.
  - **Input marker:** on the next pointer input it logs `WB_SMOKE idle-input frames-before=%llu`, which is the frame count at that moment, before drawing.
  - **Redraw marker:** after the frame that input causes, it logs `WB_SMOKE idle-redrawn frames=%llu`.
- **Android extended step:**
  1. Launch with `--wb-smoke-idle` and wait for `idle-rest frames=N`.
  2. Hold for 5 s on the host. This is the idle period: the bound is the count, not the time.
  3. Tap the centre (one `adbx shell input tap`).
  4. Expect `idle-input frames-before=N` with the same N, and then `idle-redrawn` with a count greater than N.
- **iOS extended step:** the same three markers on the simulator, with the tap through `xcrun simctl io`. `ios_smoke.sh` may already have an input injector; if the simulator can't inject one, the step checks `idle-rest` plus a 5 s gap with no frame log, and the report says which. iOS runs no `CADisplayLink`, because WidgetBox does not use SDL's animation callback (`mobile.md` §1). State that in the report as the reason iOS needs no display-link pause.

- [ ] **Step 1: Write the failing tests:**
  - **The sweep**, "every built-in widget goes to rest", in `tests/core/test_idle_rest.cpp`: a gallery of every built-in widget, with the ones behind the Review Focus 5 cases driven into each case (hover then leave, fling then release, toast shown then expired, tooltip shown then hidden). After at most 600 updates of 1/60 s, assert rest, apart from the documented exceptions, which are each checked to be the only thing awake.
  - "a still App renders no frames over 200 iterations", in `test_app.cpp`: the offscreen driver, a still window, `iterate(false)` 200 times, and `frameCount()` unchanged after the first frames.
- [ ] **Step 2: Run** them. Expected: the sweep fails on at least one widget, or passes. If it passes, say so: it is a guard.
- [ ] **Step 3: Fix** each widget the sweep finds awake, in its own code, and list them. Add the smoke mode, the scripts' extended steps, `EXTENDED` and the workflow input.
- [ ] **Step 4: Run** the core, sdl3 and alloc suites, the android job with `-DEXTENDED=ON`, and the android job without it, which must not run the idle step. Expected: PASS. Quote the three idle lines. iOS: **not run** (CI only).
- [ ] **Step 5: Commit** `feat: every built-in widget goes to rest, idle frame counts on device`.

### Task 5: App storage, writeFile and the picker plumbing

**Files:**
- Modify:
  - `include/widgetbox/sdl3.hpp`, `src/sdl3/platform.cpp` (`writeFile`) and `src/sdl3/file_system.cpp` (`places()`, the picker scaffold);
  - `include/widgetbox/file_system.hpp`, comment only: the paths a system picker returns may be `content://` URIs on Android.
- Test: `tests/sdl3/test_file_system.cpp` (extend it), and a new `tests/sdl3/test_write_file.cpp`.

**Interfaces:**
- Produces (`sdl3.hpp`):
  ```cpp
  // Writes the whole file through SDL_IOFromFile(path, "wb"): plain paths and, on Android, content:// URIs.
  // Not atomic. Returns false on any failure (SDL_GetError has the reason).
  bool writeFile(const std::string& path, std::span<const std::byte> data);
  // Pure, tested everywhere: the phone places, first in places().
  std::vector<FilePlace> phonePlaces(const char* documentsDir, const char* cacheDir);
  // -> {"Documents", documentsDir}, {"Cache", cacheDir}, skipping null or empty, trailing '/' removed
  ```
- **`sdl3::FileSystem::places()`:**
  - **Android:** `phonePlaces(SDL_GetAndroidInternalStoragePath(), SDL_GetAndroidCachePath())` first, then today's list.
  - **iOS:** `phonePlaces(SDL_GetUserFolder(SDL_FOLDER_DOCUMENTS), <the app's Caches directory>)` first. Get the Caches directory from `SDL_GetPrefPath`'s `Library` parent plus `/Caches`, or from the native module if it is simpler. Record which.
  - **Desktop:** unchanged.
- **The picker scaffold** in `sdl3::FileSystem`:
  - `bool showSystemPicker(const FileDialogOptions&, std::function<void(const FileDialogResult&)>) override`.
  - It returns false on desktop.
  - It returns false when a picker is already open: one request at a time, tracked by an `open_` flag.
  - On phones it forwards to a `PickerImpl` (Android: Task 7; iOS: Task 8).
  - `done` is delivered through `Context::post`. The FileSystem gets its `Context` from `App` at construction, through a new internal setter. A result that arrives after the `Context` is gone is dropped, tracked by a weak token.
  - Until Tasks 7 and 8 land, the phone `PickerImpl` returns false, so behaviour is unchanged.
- **Pure helpers** in `src/sdl3/file_picker.cpp`:
  - `std::vector<std::string> pickerExtensions(const std::vector<FileFilter>& filters, std::size_t index)`: the selected filter's patterns as bare lowercase extensions (`"*.png"` → `"png"`). `"*"` or `"*.*"` gives an empty list, which means any type.
  - `std::string sdlFilterPattern(const FileFilter&)`: SDL's `"png;jpg"` form.
- **Smoke (every push, cheap):** the smoke app logs `WB_SMOKE places=%s`, the labels joined by `,`. On Android the script expects `places=Documents,Cache`, followed by anything.

- [ ] **Step 1: Write the failing tests:**
  - "phonePlaces lists Documents and Cache and skips missing ones";
  - "pickerExtensions takes the selected filter's extensions";
  - "sdlFilterPattern joins the patterns";
  - "writeFile then readFile round-trips bytes" (a temp dir);
  - "writeFile fails on a missing directory";
  - "the desktop FileSystem declines the system picker";
  - "a second picker request while one is open returns false", through the scaffold with a test `PickerImpl` that holds the request;
  - "done never runs after the FileSystem's Context is destroyed".
- [ ] **Step 2: Run.** Expected: FAIL to compile.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the sdl3 suite, the `nocode` job and the android job (the places marker). Expected: PASS.
- [ ] **Step 5: Commit** `feat(sdl3): app storage places on phones, writeFile, the system picker scaffold`.

### Task 6: Android activity re-creation

**Files:**
- Modify:
  - `platform/android/app/src/main/java/org/widgetbox/app/WidgetBoxActivity.java` and `WidgetBoxNative.java`;
  - `src/native/android.cpp`;
  - `src/sdl3/app.cpp` (set the hint, re-bind the activity);
  - `platform/android/app/src/main/AndroidManifest.xml`, comment only, unless step 2 shows `density` is needed;
  - `tests/mobile/smoke_app.cpp` and `tools/mobile/android_smoke.sh`;
  - `docs/guides/mobile.md` §3, which says re-creation ends the app.

**Interfaces and the approach to verify first:**
- **Why SDL ends the app** (SDL 3.4.18, `SDLActivity.java`):
  - `onDestroy` sends the quit and calls `nativeQuit()`, unless `mBrokenLibraries` is true.
  - The new `onCreate` calls `System.exit(0)` unless `SDL_HINT_ANDROID_ALLOW_RECREATE_ACTIVITY` is true.
  - `SDL.initialize()` sets `mSDLThread = null`, so the resume starts a second `main`.
- **The approach:**
  1. `wb::App` sets `SDL_SetHint(SDL_HINT_ANDROID_ALLOW_RECREATE_ACTIVITY, "1")` at startup, on Android.
  2. `WidgetBoxActivity.onDestroy`: if `isChangingConfigurations()`, it sets the public static `mBrokenLibraries = true` around `super.onDestroy()`, so SDL skips its quit, and restores it afterwards. It records `sRecreating = true`.
  3. `WidgetBoxActivity.onCreate`: if `sRecreating`, it saves SDL's `mSDLThread` before `super.onCreate` and restores it afterwards. `mSDLThread` is protected static, which the subclass can reach. So SDL's state machine calls `nativeResume()` instead of starting a second `main`. Then it calls `WidgetBoxNative.activityRecreated(this)`.
  4. `WidgetBoxNative.activityRecreated` posts to native (`onActivity(long ptr, Activity a)` → `android.cpp`).
  5. `poll()` makes the App replace its `androidActivity` global ref and re-attach the native module, so the IME, settings and haptic listeners move to the new activity and the old ones are removed. The SDL window keeps its id. SDL re-binds its `ANativeWindow` on the new surface, as it already does after HOME.
- **Verify the approach first (step 2), and stop if it fails.**
  - Force a re-creation on the test emulator with `adbx shell wm density 320` (the AVD's default is 420; read it first with `adbx shell wm density`), then `adbx shell wm density reset`. `density` is not in `configChanges`, so the activity re-creates.
  - Evidence that it works:
    - the same pid (`adbx shell pidof <package>`) before and after;
    - one `main` (the smoke app logs `WB_SMOKE main-start` once);
    - a frame after the re-creation.
  - If this approach, plus at most two variants of it, does not give all three, stop. Report BLOCKED with the logcat excerpts and what each variant did. Do not patch SDL, and do not add `density` to `configChanges` as the fix.
- **Smoke step (extended only):**
  1. Focus the probe so the keyboard is up.
  2. Record the pid and `WB_SMOKE counter=%d`, an int the smoke app increments on every tap.
  3. Change the density, wait for `WB_SMOKE activity-rebound`, which the App logs through a new `Lifecycle`-adjacent log line `wb::App: activity re-created` and the smoke app echoes.
  4. Expect a frame, the same pid, and a tap giving `counter=` the old value + 1.
  5. Run `wm density reset`, and expect a second `activity-rebound`, with the same checks.
  6. The `trap` also resets the density.

- [ ] **Step 1: Write the failing smoke expectations** (the extended step above), and the desktop regex for `main-start`.
- [ ] **Step 2: Run** `cmake -DJOB=android -DEXTENDED=ON -P tools/ci/run.cmake`. Expected: FAIL at the re-creation step, with the process gone. Then implement the approach, and verify it with the three pieces of evidence. Stop here if it does not hold.
- [ ] **Step 3: Implement** the native re-bind (`onActivity`, App re-attach) and the log lines, and update `mobile.md` §3.
- [ ] **Step 4: Run** the android job with and without `EXTENDED`, and the sdl3 suite. Expected: PASS. Quote the pid lines, the `activity-rebound` lines and the counter lines.
- [ ] **Step 5: Commit** `feat(android): activity re-creation keeps the app running and re-binds the activity`.

### Task 7: Android system picker

**Files:**
- Create: `src/sdl3/file_picker_android.cpp`.
- Modify: `src/sdl3/file_system.cpp`, `src/sdl3/CMakeLists.txt`, `tests/mobile/smoke_app.cpp` and `tools/mobile/android_smoke.sh`.

**Interfaces:**
- Consumes: Task 5's scaffold, `pickerExtensions`, `sdlFilterPattern` and `writeFile`.
- **The `PickerImpl` for Android:** `SDL_ShowFileDialogWithProperties`.
  - The modes map like this: Open → `SDL_FILEDIALOG_OPENFILE`; OpenMultiple → the same, with `SDL_PROP_FILE_DIALOG_MANY_BOOLEAN`; Save → `SDL_FILEDIALOG_SAVEFILE`, with `SDL_PROP_FILE_DIALOG_LOCATION_STRING` set to `defaultName`.
  - SelectFolder returns false: SDL 3.4 has no folder picker on Android, so the WidgetBox dialog takes it.
  - Filters come from `sdlFilterPattern`.
  - Results:
    - SDL's file list → `paths`, as the `content://` URIs it gives.
    - An empty list → `accepted = false`.
    - An error → `accepted = false`, with `SDL_GetError` logged once.
  - The callback may come on any thread, so it is posted.
- **Smoke (extended only):**
  1. `--wb-smoke-picker` opens a Save picker with `defaultName = "wb_smoke.txt"`.
  2. The script dumps the UI (`adbx shell uiautomator dump /sdcard/wb_ui.xml` then `adbx shell cat /sdcard/wb_ui.xml`), finds the node with text `SAVE` (case-insensitive) and taps its bounds' centre.
  3. The app writes `wb-smoke-picker` with `writeFile` and logs `WB_SMOKE picker-saved=1 uri=content://...`.
  4. The app opens an Open picker. The script finds `wb_smoke.txt` in the dump and taps it.
  5. The app reads the file with `readFile`, and logs `WB_SMOKE picker-read=wb-smoke-picker`.
  6. A third request is cancelled with `adbx shell input keyevent BACK`, and gives `WB_SMOKE picker-cancelled=1`.
  - If DocumentsUI's layout on the API 33 image needs a first-run step, such as choosing a root, the script handles it from the dump the same way. Record the dump node it keys on.
  - Each UI tap waits for its marker, using the script's existing timeout.

- [ ] **Step 1: Write the failing smoke expectations.**
- [ ] **Step 2: Run** the android job with `EXTENDED`. Expected: FAIL at `picker-saved`.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the android job with and without `EXTENDED`, three times with it. Expected: PASS all three. If one of the three flakes, find the cause and fix it before committing. Quote the three picker lines.
- [ ] **Step 5: Commit** `feat(sdl3): Android system file picker through the Storage Access Framework`.

### Task 8: iOS document picker

**Files:**
- Create: `src/native/picker_ios.mm`, and `include/widgetbox/native.hpp` additions.
- Modify: `src/native/CMakeLists.txt` (link `UniformTypeIdentifiers` on iOS), `src/sdl3/file_system.cpp`, `tests/mobile/smoke_app.cpp` and `tools/mobile/ios_smoke.sh`.

**Interfaces:**
- Produces (`native.hpp`; it compiles everywhere, and returns false off iOS):
  ```cpp
  struct PickerRequest {
      FileDialogMode mode;
      std::vector<std::string> extensions;  // pickerExtensions(); empty = any
      bool many = false;
  };
  // Presents from the view's window's root view controller. done(accepted, paths) runs on the main
  // thread exactly once. False when it cannot present (not iOS, no view, one already showing).
  bool showDocumentPicker(void* uiView, const PickerRequest& r,
                          std::function<void(bool accepted, std::vector<std::string> paths)> done);
  ```
- **The iOS behaviour:**
  - **Open and OpenMultiple:** `initForOpeningContentTypes:asCopy:NO`. The types come from `[UTType typeWithFilenameExtension:]` for each extension, falling back to `UTTypeItem`. `allowsMultipleSelection` is set for OpenMultiple.
  - **Save:** a folder picker (`UTTypeFolder`). The path is `<folder>/<defaultName>`, which the sdl3 side builds.
  - **SelectFolder:** the same folder picker.
  - Each picked URL gets `startAccessingSecurityScopedResource`, and the URL is kept in a process-lifetime list, so plain `readFile`/`writeFile` work on its path. Document this. Paths are `url.path`.
  - Cancel gives `accepted = false`.
- **The sdl3 side:** the iOS `PickerImpl` calls `native::showDocumentPicker` with the main window's `UIView` and posts `done`. On iOS, SDL's main thread is the UI thread, so the post is still used for uniformity.
- **Smoke (extended only):**
  - `--wb-smoke-picker` presents an Open picker and logs `WB_SMOKE picker-presented=1`.
  - After 1 s, the app cancels it through a test hook in `native_detail.hpp` (`detail::cancelDocumentPickerForTesting()`), which dismisses the picker and calls the same cancel path as the user's Cancel. It then expects `picker-cancelled=1`.
  - The real pick-and-write check is a manual per-release step, listed in `mobile.md` in Task 9.

- [ ] **Step 1: Write the failing expectations** in `ios_smoke.sh`, and a Linux test, "showDocumentPicker returns false off iOS".
- [ ] **Step 2: Run** the native suite. Expected: FAIL to compile.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the native and sdl3 suites, and `nocode`. Expected: PASS. iOS: **not run** (CI only). State that the dispatched `ios` job with `extended` must show `picker-presented` and `picker-cancelled`.
- [ ] **Step 5: Commit** `feat(native): iOS document picker for open, save and folders`.

### Task 9: Guides and notes

**Files:**
- Modify:
  - **`docs/guides/mobile.md`:**
    - haptics: what fires them, the off switch, the platforms;
    - idle: the rest rule and its exceptions;
    - `LowMemory`: what is trimmed, the report and texture reloaders;
    - activity re-creation: what survives, and how it works;
    - pickers: modes per platform, `content://`, security scope, `writeFile`;
    - app storage places;
    - the manual iOS picker check;
    - the extended CI input.
  - **`docs/guides/embedding-sdl3.md`:** an embedded host calls `ctx.trimMemory()` on its own low-memory signal, and installs `native::Platform::haptics()`.
  - **`docs/superpowers/notes/2026-10-21-layer1a-followups.md`:** a "From Layer 4d" section, with what shipped, the rulings, and the open items:
    - Android SelectFolder needs a tree-URI file system;
    - desktop system pickers are not used;
    - the iOS picker is manual per release;
    - the nightly schedule is deferred to 4g;
    - the GPU idle eviction doesn't run while idle (now covered only by `LowMemory`).
  - **`README.md`:** one line per feature.

- [ ] **Step 1: Write the docs.** Every API named exists, with the signature used.
- [ ] **Step 2: Check** every code sample against the headers, and check that no doc still says "Layer 4" for something that now exists (`grep -n "Layer 4" docs/guides`).
- [ ] **Step 3: Commit** `docs: haptics, idle pacing, memory trimming, activity re-creation and phone files [skip ci]`.
