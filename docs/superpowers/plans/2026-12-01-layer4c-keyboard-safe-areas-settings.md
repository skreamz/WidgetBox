# WidgetBox Layer 4c: Keyboard, Safe Areas and System Settings Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:**
- **The keyboard never hides what you type.** When the on-screen keyboard opens or changes height, the focused field scrolls above it through the nearest `ScrollArea`, or the window content lifts when there is none (or the `ScrollArea` cannot scroll far enough). When the keyboard closes, everything goes back. The window and the app can read the keyboard's rectangle.
- **Safe areas per widget.** A widget can extend its background under the notch, rounded corners or system bars while its content stays inside the safe area.
- **System settings are followed, live:**
  - text size (Android font scale, iOS Dynamic Type, Windows "Make text bigger"), with an opt-out and a cap;
  - dark or light, switching the app's registered themes, or the built-in Dark and Light, with an optional transition;
  - reduced motion, for animations, style transitions, theme transitions and overscroll.
- **The platform module starts here** (user, 2026-12-01: option A). `widgetbox::native` gets its first parts: the keyboard rectangle on Android and iOS, the system text size and reduced motion on Android, iOS, Windows and macOS. 4d adds haptics, idle pacing, the file pickers and activity re-creation to the same module.

(Layer 4 design §2 goals 4, 5 and 6; §6 "4c", "A new platform module", "Text size and the existing scales", "Following dark or light", "System text size defaults"; §8 "Keyboard avoidance and text size have snapshot and layout tests".)

**Architecture:**
- **The core takes values, not OS calls.** New setters, in the style of `Window::setSafeInsets`:
  - `Context::setSystemAppearance`, `setSystemTextScale` and `setSystemReducedMotion`;
  - `Window::setKeyboardRect`.

  Whoever knows the value calls the setter: `wb::sdl3::App` for the appearance (SDL covers it), the native module for the rest. A host with neither sees today's behaviour.
- **Keyboard avoidance is core logic** (`src/core/keyboard_avoidance.cpp`):
  - It runs after layout in `Context::update`, before `sendTextInputArea`.
  - It reveals the focused widget's `textInputArea()` above the keyboard through the nearest `ScrollArea`, then lifts the window's root and overlay by whatever is still covered.
  - The lift is a layout offset (the root and the overlay are arranged at `contentRect()` moved up), so hit testing, popups and the IME rectangle follow with no extra code.
- **The native module** (`src/native`, `include/widgetbox/native.hpp`, target `widgetbox::native`):
  - It takes native handles (an `HWND`, `NSView*`/`UIView*`, the Android activity `jobject` plus `JavaVM*`), not SDL objects.
  - OS callbacks, which arrive on any thread, are stored as pending values. `poll()`, called on the host's thread, applies them to the `Context`.
  - A wake callback tells the host to poll, so nothing polls on a timer.
  - `wb::sdl3::App` creates and wires it automatically. An embedded host attaches it with one call per window.
- **iOS:** SDL's own view shift (it moves the whole view up to uncover its text-input rectangle) is turned off. The sdl3 backend sends SDL a zero-height area, so `SDL_uikitviewcontroller.m`'s `updateKeyboard` never offsets, and WidgetBox's avoidance does the job instead.

**Tech Stack:** As 4b: the C++26 common subset, CMake 4.4, Ninja, doctest 2.4.12; SDL 3.4.18 (lavapipe builds against Ubuntu's 3.4.2); NDK r30, Gradle (`platform/android`, minSdk 26, targetSdk 36), Xcode (iOS 15 simulator). New native code: Java (Android, through JNI `RegisterNatives`), Objective-C++ (Apple, `.mm`), Win32. No new dependency.

**Spec:** `docs/superpowers/specs/2026-11-29-layer4-mobile-polish-design.md` (approved 2026-11-29). The overall design and 4a/4b's guarantees still bind (`include/widgetbox/gesture.hpp` rules 1–8, `docs/guides/gestures.md`).

**Depends on** `main` at 0746e39 (4b merged, CI green on all twelve jobs). The branch is `layer4c`.

## Global Constraints

- **Language and libraries:**
  - C++26, the subset all target compilers support.
  - The iOS 15 and NDK bans: no `std::filesystem`, `std::format`, `std::regex`, float `from_chars`/`to_chars`, `atomic::wait`, `barrier`/`latch`, `std::expected` or `std::span::at`, and no C++23 library feature missing from the NDK's or Apple's libc++.
  - MIT; ASCII-only public headers; `-Werror`. Every new target calls `wb_set_warnings`.
  - doctest test names contain no `;`. No enumerator is named `None` (X11).
  - Public headers of `widgetbox::native` include no OS header: handles are `void*` (plus a kind), so the header compiles everywhere.
- **The core takes no OS calls** (spec §5). Everything that calls an OS API lives in `src/native` (or, for what SDL already covers, `src/sdl3`).
- **No new heavy dependency** (§5). Linux text size and reduced motion need D-Bus (the settings portal); they arrive with 4f's runtime-loaded D-Bus, so on Linux 4c reports nothing, and that is documented. macOS has no system text size: the factor stays 1, documented.
- **Timing:**
  - Bounds are counted, never wall-clock, in tests.
  - Nothing polls. A window at rest, keyboard shown or not, following settings or not, has `timeUntilNextTimer() == nullopt` (caret blink aside: measure with nothing focused).
  - OS change notifications wake the host. They never become a timer.
- **Traps CI has already caught:**
  - No range-for over a member or `.at()` of a temporary (clang-20 `-Wdangling-gsl`).
  - No `int += bool` (MSVC).
  - No `%zu` in `SDL_Log` (MinGW).
  - Zero-allocation tests warm up by running the whole measured script once (MSVC vectors grow 1.5x).
  - GCC `-Wshadow` ≈ MSVC C4458: never name a local after a member, inherited or of an enclosing class. For `Window` that includes `keyboardChanged`, and for `Context` `systemSettingsChanged`.
  - No implicit narrowing.
  - No SDL symbol newer than 3.4.2 without `SDL_VERSION_ATLEAST(3, 4, 3)`.
  - Objective-C++ files compile with `-fobjc-arc`. Windows code includes `<windows.h>` with `WIN32_LEAN_AND_MEAN` and `NOMINMAX`.
- **Android:**
  - Android testing runs only through `cmake -DJOB=android -P tools/ci/run.cmake`, on the isolated `widgetbox-test` emulator (port 5580).
  - Never run a bare adb. Never touch emulator-5554, emulator-5556 or device 3B15AB00E3K00000. Never move, rename or delete an AVD.
  - The smoke script changes the test emulator's settings (`font_scale`, `animator_duration_scale`, night mode) only through `adbx`, and restores the defaults before it ends, on success and on failure (a `trap`).
  - Smoke holds and long presses are one device shell (`adbx shell "input motionevent DOWN ...; sleep 2; input motionevent UP ..."`), never two adb calls around a host sleep.
- **Local test jobs:**
  - `cmake -DJOB=<default|tsan|libcxx|lavapipe|nocode|android> -P tools/ci/run.cmake`; the gcc-15 proxy adds `-DCC=gcc-15 -DCXX=g++-15 -DBUILD_DIR=build-ci-gcc15`.
  - Iterate in `build-ci-default`. Single files: `build-ci-default/tests/widgetbox_core_tests -sf="*<file>.cpp"`, and likewise `widgetbox_alloc_tests` and `widgetbox_sdl3_tests`; the native tests are `widgetbox_native_tests` (new, Task 6).
  - Never push or trigger a workflow from a task.
  - Windows, macOS and iOS code is verified by CI only (no local toolchain). Keep those files small, and keep their logic in shared, Linux-tested pure functions.
- **Verification:**
  - Confirm `cmake --build <dir>` exited 0 before trusting ctest (stale binaries pass). Use `--no-tests=error`.
  - UBSan reports do not fail tests: `grep -c "runtime error"`. For TSan, `grep -c "WARNING: ThreadSanitizer"`.
  - Report anything not run as **not run**.
- **Existing behaviour is the default.** Desktop apps and the editor kit look and behave exactly as before unless they opt in. Every existing test passes unchanged, with no edits to its assertions. The intended changes, each pinned by a test of its own:
  1. A window whose keyboard rectangle covers the focused text widget's input area moves it above (Task 5). Without a keyboard rectangle nothing changes, and on desktop there never is one.
  2. On a platform whose backend says so (Android and iOS), the system text size scales fonts (Task 1). On desktop it is off until the app opts in.
  3. With reduced motion reported, animations, style transitions and overscroll reduce (Task 2). With it not reported (the default), nothing changes.
  4. On iOS the sdl3 backend sends SDL a zero-height text-input area (Task 8).
  - If an existing test breaks, the cause is a bug in the new code, not the test.
- **Lifetime:**
  - Every new signal emits inside a `Context::DispatchGuard`.
  - The avoidance keeps no raw pointer across updates except through `WeakRef`/removal-checked paths: the focused widget or its `ScrollArea` can be removed between updates.
  - The native module's OS registrations (observers, listeners, the Java callback object) are removed in `detach` and in its destructor. A callback arriving after `detach` does nothing.

## Review Focus

1. **The keyboard and the tree changing under each other.**
   - Cases: the focused field is removed while the keyboard is up; focus moves to a field in another `ScrollArea`; the `ScrollArea` the avoidance scrolled is removed before the keyboard hides; a modal opens over the field.
   - Expected: no stale pointer is dereferenced (ASan clean). The lift is recomputed from zero for the new focus. A removed `ScrollArea` has nothing to restore. The lift goes to 0 when no focused text widget remains.
   - Test (Task 5): "removing the focused field while the keyboard is up drops the lift and restores nothing stale".
2. **Large text in boxes that cannot grow.**
   - Cases: text scale 2 (and 3) in a fixed-width `Button`, a `TabBar` tab, a closed `ComboBox`, a `NumberField`, a HUD counter; a game that opted out.
   - Expected: nothing paints outside its widget's content rect. Single-line text elides with an ellipsis (the `Label::setElide` rule). The HUD is unchanged when the context opted out.
   - Test (Task 1): "at text scale 2 no built-in fixed-size widget paints glyphs outside its bounds".
3. **Settings flipping mid-motion.**
   - Cases: reduced motion turns on during a running animation, a theme transition, a fling with overscroll, a screen-stack slide; the appearance flips twice inside one transition.
   - Expected: running non-essential animations jump to their end in the next update (finish callbacks fire once). The overscroll springs back at once, with no bounce. The second appearance flip retargets from the current blended look, without a snap back.
   - Tests (Task 2): "reduced motion turning on finishes running animations once"; (Task 3): "a second flip during a theme transition retargets it".
4. **Scale combinations.**
   - Cases: `userScale` 2 with a keyboard rectangle in platform logical units; text scale with a `ScalePreset` whose `fontScale` is 1.5; a system scale below 1 (Android "small", 0.85); NaN or negative from a broken OS value.
   - Expected: the keyboard rectangle converts by `userScale` like `safeInsets`. Font factors multiply and clamp into [0.5, 4]. NaN and non-positive values become 1.
   - Tests (Task 1): "text scale multiplies with fontScale and clamps"; (Task 5): "the keyboard rectangle is in platform logical units".
5. **Threads in the native module.**
   - Cases: the Android IME callback (UI thread) races `poll()` (SDL thread); `detach` while a callback is in flight; several changes before one poll.
   - Expected: the latest value wins. Nothing touches the `Context` off the host's thread. TSan is clean. A callback after `detach` is dropped.
   - Test (Task 6): "values posted from another thread are applied by poll on the host thread" (run under TSan).

---

### Task 1: System text scale

**Files:**
- Modify: `include/widgetbox/context.hpp`, `src/core/context.cpp`, `include/widgetbox/backend.hpp`, `src/core/backend.cpp` (setPlatform defaults), `src/core/widget.cpp:736-764` (`resolveSlot`), `src/core/item_view.cpp:361`, `src/core/transients.cpp:371`, and the direct `th.resolve` font users `src/core/text_edit_spans.cpp:131,135`, `text_edit_decorations.cpp:28`, `text_edit_gutter.cpp:165` (they apply the full font factor too, so a `TextEdit`'s spans, decorations and gutter grow with its text)
- Modify, only where the sweep test finds overflow: built-in single-line text widgets, which then elide
- Test: `tests/core/test_text_scale.cpp`

**Interfaces:**
- Produces (in `include/widgetbox/context.hpp`):
  ```cpp
  struct TextScaleSettings {
      bool followSystem = false;  // use the system text size at all
      float maxScale = 3.0f;      // cap on the system factor (>= 1)
      friend bool operator==(const TextScaleSettings&, const TextScaleSettings&) = default;
  };
  // Context:
  void setSystemTextScale(float factor);          // the platform's value; NaN or <= 0 -> 1
  float systemTextScale() const;
  void setTextScaleSettings(TextScaleSettings s); // the app's choice; marks it set
  const TextScaleSettings& textScaleSettings() const;
  float textScale() const;   // followSystem ? clamp(systemTextScale(), 0.5f, maxScale) : 1
  float fontFactor() const;  // clamp(scalePreset().fontScale * textScale(), 0.5f, 4.0f)
  Signal<> systemSettingsChanged;  // any of the system values changed (Tasks 1-3 emit it)
  ```
- Produces (in `backend.hpp`): `virtual std::optional<TextScaleSettings> textScaleDefaults() const { return std::nullopt; }`. It is applied in `setPlatform` exactly as `gestureDefaults` is (`backend.cpp:56-68`), until the app calls `setTextScaleSettings`. `sdl3::Platform` returns `{.followSystem = true}` on Android and iOS, and `nullopt` elsewhere (spec §6 "System text size defaults").
- Every place that multiplies by `scalePreset().fontScale` today uses `fontFactor()` instead.
- A change of `textScale()` re-resolves styles without animating and bumps every window's layout epoch, the path `setScalePreset` takes (`context.cpp:637-656`). An unchanged value is a no-op.

- [ ] **Step 1: Write the failing tests** in `tests/core/test_text_scale.cpp`:
  - "system text scale is ignored until followSystem": set 1.5 → a `Label`'s resolved `fontSize` is unchanged; `setTextScaleSettings({.followSystem = true})` → it is ×1.5.
  - "text scale multiplies with fontScale and clamps": preset fontScale 1.5 and system 2 → factor 3; system 5 with maxScale 3 → 3 × 1.5 = 4.5, clamped to 4; system 0.85 → 0.85; NaN, 0 and -1 → 1.
  - "a text scale change relayouts once, fires systemSettingsChanged once and does not animate" (mirror `test_scale_presets.cpp:237`).
  - "platform textScaleDefaults apply until the app sets its own" (a `FakePlatform` subclass, as `test_gesture_settings.cpp:39`).
  - "a TextEdit's spans and gutter scale with its text".
  - "ItemView row height follows the text scale".
  - "at text scale 2 no built-in fixed-size widget paints glyphs outside its bounds": a gallery of `Button` (fixed preferred width 80), `TabBar` (fixed width), `ComboBox`, `NumberField`, `CheckBox` and a `Label` without wrap in a fixed box. Paint, then check that every glyph quad's vertices lie inside its widget's bounds (outset 0.5).
- [ ] **Step 2: Run** `build-ci-default/tests/widgetbox_core_tests -sf="*test_text_scale.cpp"`. Expected: FAIL to compile (no `setSystemTextScale`).
- [ ] **Step 3: Implement** the interfaces above. For the sweep: a single-line text widget whose box cannot grow elides its text (the `Label::setElide` rule) instead of overflowing. Note each widget you change in the report.
- [ ] **Step 4: Run** the file, then the whole core and alloc suites. Expected: PASS, with every existing test unchanged.
- [ ] **Step 5: Commit** `feat(core): system text scale with an opt-in, a cap and the font factor`.

### Task 2: Reduced motion

**Files:**
- Modify: `include/widgetbox/context.hpp`, `src/core/context.cpp`, `include/widgetbox/animation.hpp` (`Animator::StartOptions`), `src/core/animation*.cpp`, `src/core/widget.cpp:905-933` (style transitions), `src/core/scroll_area.cpp:99-103` (`overscrollStyle`), `src/core/screen_stack.cpp` if it bypasses the Animator
- Test: `tests/core/test_reduced_motion.cpp`

**Interfaces:**
- Produces:
  ```cpp
  // Context:
  void setSystemReducedMotion(bool on);              // the platform's value
  bool systemReducedMotion() const;
  void setReducedMotionOverride(std::optional<bool> v); // the app's choice; nullopt follows the system
  bool reducedMotion() const;                        // override.value_or(systemReducedMotion())
  // Animator::StartOptions gains:
  bool essential = false;  // runs normally under reduced motion (it conveys meaning)
  ```
- **Under `reducedMotion()`:**
  - **A non-essential animation that ends** (finite repeat) applies its final values at once and completes in that update's callback phase (`onFinish` gets `Completed`).
  - **A non-essential animation that repeats forever** applies its first values and stays there. It reports as running (handle valid), never redraws, and stops normally.
  - **Style state transitions** snap.
  - **`ScrollArea`** overscroll is `Off` whatever the style says. A fling still runs (it is the user's own motion), and an overscroll already showing springs back to rest in one step.
  - **Theme-trigger animations** (appear, disappear, enter, leave) and `ScreenStack` transitions follow the Animator rule.
- **Turning it on** finishes or freezes running non-essential animations in the next update. **Turning it off** affects only animations started afterwards.
- Changing `reducedMotion()` emits `systemSettingsChanged` (from `setSystemReducedMotion`) and requests a redraw.
- This supersedes notes line 765's "a `GestureSettings` field for it": the context-wide flag covers overscroll. Record that in the report.

- [ ] **Step 1: Write the failing tests:**
  - "reduced motion finishes a finite animation at once": a 1 s opacity animation reads its end value after `update(0)`; `onFinish(Completed)` runs exactly once.
  - "an essential animation runs normally": after `update(0.5)` it reads the halfway value.
  - "a repeating animation holds its first frame and asks for no redraws": `timeUntilNextTimer()` is nullopt and redraw is not requested.
  - "reduced motion turning on finishes running animations once".
  - "style transitions snap under reduced motion".
  - "overscroll is off under reduced motion and a showing overscroll settles in one step".
  - "a ScreenStack push is instant under reduced motion".
  - "the override beats the system value both ways".
- [ ] **Step 2: Run** the file. Expected: FAIL to compile.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the file, then the core, alloc and game_ui suites (`build-ci-default/tests/widgetbox_game_ui_tests`, or the name in `tests/examples/game_ui/CMakeLists.txt`). Expected: PASS.
- [ ] **Step 5: Commit** `feat(core): reduced motion for animations, style transitions and overscroll`.

### Task 3: Following the system appearance

**Files:**
- Modify: `include/widgetbox/context.hpp`, `src/core/context.cpp`, the style resolution in `src/core/widget.cpp`, `include/widgetbox/app.hpp` and `src/sdl3/app.cpp` (the `ThemeFile` pair helper)
- Test: `tests/core/test_appearance.cpp`

**Interfaces:**
- Produces:
  ```cpp
  enum class Appearance : std::uint8_t { Unknown, Light, Dark };
  struct AppearanceThemes {
      std::shared_ptr<const Theme> dark;   // null: themes::dark()
      std::shared_ptr<const Theme> light;  // null: themes::light()
      float transitionSeconds = 0.25f;     // 0: snap. Reduced motion snaps too.
  };
  // Context:
  void setSystemAppearance(Appearance a);
  Appearance systemAppearance() const;
  void followSystemAppearance(AppearanceThemes t = {});
  void stopFollowingSystemAppearance();     // keeps the current theme
  bool followsSystemAppearance() const;
  void setTheme(std::shared_ptr<const Theme> t, float transitionSeconds); // new overload
  // App (sdl3):
  void followSystemAppearance(ThemeFile& dark, ThemeFile& light, float transitionSeconds = 0.25f);
  ```
- **Following:**
  - It applies the matching theme at once, with no transition, when called.
  - On every change of `systemAppearance()` it calls `setTheme(theme, transitionSeconds)`.
  - With the appearance `Unknown`, it keeps the current theme.
  - An explicit one-argument `setTheme` from the app stops following.
- **`setTheme(t, seconds)` with seconds > 0 and no reduced motion:**
  - Every widget's resolved style (and part styles) blends from its current resolved values to the new theme's over `seconds`, with the existing style-transition interpolation (`widget.cpp:905-933`, OutCubic), regardless of the styles' own `transitionSeconds`.
  - Layout-affecting values (font size, padding) snap at the start. Only paint values blend.
  - A second `setTheme` during the blend retargets from the current blended values.
- The `ThemeFile` pair helper passes `dark.theme()` and `light.theme()`. Hot reload keeps the objects' identity (`theme.hpp` `assign`), so a reloaded file stays followed.
- Changing `systemAppearance()` emits `systemSettingsChanged`.

- [ ] **Step 1: Write the failing tests:**
  - "following applies the matching theme at once".
  - "an appearance change switches the theme with a transition": a `Panel`'s background is halfway between after `update(0.125)` and at the light value after 0.25 s.
  - "Unknown keeps the current theme".
  - "an explicit setTheme stops following".
  - "a second flip during a theme transition retargets it": no frame shows the old colour again.
  - "reduced motion makes the theme switch instant".
  - "layout values snap at the start of a theme transition".
  - "a reloaded ThemeFile pair stays followed" (core-level, with two `Theme` objects and `assign`).
  - "not following, an appearance change does nothing" (the default).
- [ ] **Step 2: Run.** Expected: FAIL to compile.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the file, then the core and alloc suites. Expected: PASS.
- [ ] **Step 5: Commit** `feat(core): follow the system dark or light appearance with an optional theme transition`.

### Task 4: Safe-area bleed per widget

**Files:**
- Modify: `include/widgetbox/widget.hpp`, `src/core/render.cpp:72-80` (`Widget::paint`) and `inkBounds`, plus built-in widgets that paint their own box from `bounds()` (find them with `grep -n "paintSkinOrFill" src/core`)
- Test: `tests/core/test_safe_area_bleed.cpp`

**Interfaces:**
- Produces (in `widget.hpp`):
  ```cpp
  struct SafeAreaBleed {
      bool left = false, top = false, right = false, bottom = false;
      static constexpr SafeAreaBleed all() { return {true, true, true, true}; }
      friend bool operator==(const SafeAreaBleed&, const SafeAreaBleed&) = default;
  };
  Widget& setSafeAreaBleed(SafeAreaBleed b);
  SafeAreaBleed safeAreaBleed() const;
  Rect backgroundRect() const;  // bounds(), each bleeding edge moved out to the window's edge
  ```
- **`backgroundRect()`:**
  - On each bleeding side whose edge lies on the window's `contentRect()` edge (within 0.5 layout units, in window coordinates, untransformed widgets only), the edge moves to the window's layout edge (0 or `layoutSize()`). Other edges stay.
  - It is computed at paint time from the current layout. It is `bounds()` when nothing bleeds, the widget is transformed, or it is not in a window.
- `Widget::paint` draws the shadow, the fill or skin and the border on `backgroundRect()`. Content, children, hit testing and `contentRect` are unchanged. `inkBounds` includes `backgroundRect()`, so the bleed is not culled.
- A bleed is clipped by any ancestor that clips its children. That is documented in the header: bleed works for widgets whose ancestors up to the root do not clip.

- [ ] **Step 1: Write the failing tests:**
  - "a header bleeding at the top paints its background to the window's top edge": a 400×800 window, safe insets top 44, a `Panel` header at the root's top with `{.top = true}`. The fill's vertices reach y = 0, and its children and `bounds()` are unchanged.
  - "a widget not touching the safe edge does not bleed".
  - "bleed does not change hit testing": a press at y = 10 does not hit the header.
  - "bleed follows a safe-inset change on the next paint".
  - "respectSafeArea false makes bleed a no-op" (contentRect is the whole window).
  - "a bleeding widget is not culled".
- [ ] **Step 2: Run.** Expected: FAIL to compile.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the file, then the core suite. Expected: PASS.
- [ ] **Step 5: Commit** `feat(core): per-widget safe-area bleed for backgrounds`.

### Task 5: The keyboard rectangle and keyboard avoidance

**Files:**
- Create: `src/core/keyboard_avoidance.cpp`
- Modify: `include/widgetbox/context.hpp` (Window), `src/core/context.cpp` (`layoutWindows` arranges the root and overlay at the lifted rect; `update` runs avoidance after layout and before `sendTextInputArea`), `include/widgetbox/scroll_area.hpp` (a friend or detail accessor for `reveal`/`revealOffset`)
- Test: `tests/core/test_keyboard_avoidance.cpp`

**Interfaces:**
- Produces (Window):
  ```cpp
  void setKeyboardRect(std::optional<Rect> platformLogical); // set by the platform; empty or height <= 0 means hidden
  std::optional<Rect> keyboardRect() const;                  // platform logical units, like safeInsets()
  std::optional<Rect> keyboardLayoutRect() const;            // layout units (divided by userScale)
  Signal<> keyboardChanged;
  void setKeyboardAvoidance(bool on);   // default true
  bool keyboardAvoidance() const;
  float keyboardLift() const;           // the content's current upward shift, layout units
  static constexpr float kKeyboardMargin = 8;  // layout units kept between the input area and the keyboard
  ```
- **The algorithm:** it runs in `update` after layout. It does work only when the keyboard rectangle, the focused widget, its `textInputArea()` or the layout epoch changed since the last run.
  1. **Target.** Take the focused widget while text input is active (`textInputActive_`) and its `textInputArea()` mapped to window layout coordinates (as `sendTextInputArea` maps it, `focus.cpp:157-179`), computed with the lift at 0. With no target or no keyboard, the lift goes to 0 and saved scroll offsets are restored (below). Stop.
  2. **Visible bottom.** `kbTop` is the keyboard's top in layout units. If `area.bottom + kKeyboardMargin <= kbTop`, the lift is 0. Stop.
  3. **Scroll first.** Take the nearest ancestor `ScrollArea` that can scroll vertically. Let `covered` be how much of its viewport lies below `kbTop`. Reveal `area` grown downwards by `covered + kKeyboardMargin`, through its `reveal` (so the area lands above the keyboard). The first time this `ScrollArea` is scrolled for the current keyboard session, save its prior offset, and the offset avoidance set.
  4. **Lift the rest.** Re-run layout once (at most one extra layout pass per update). Then `lift = clamp(area.bottom + kKeyboardMargin - kbTop, 0, keyboard height)`. The root and the overlay are arranged at `contentRect()` moved up by `lift`.
  5. **Going back.** When the keyboard hides or the target goes, the lift returns to 0. Each saved `ScrollArea` whose current offset still equals the offset avoidance set (the user has not scrolled it since) gets its prior offset back; a removed one is skipped.
- `keyboardChanged` emits when `keyboardRect()` changes. A no-op set emits nothing. Setting it requests an update and a redraw.
- `setKeyboardAvoidance(false)` keeps the lift at 0 and scrolls nothing. The rectangle is still readable.
- Moves are instant in 4c (no animation). Animating the lift is left to a follow-up in the notes.

- [ ] **Step 1: Write the failing tests** (a 400×800 window, a `TextField` at y 700 unless said otherwise; the keyboard `{0, 500, 400, 300}`):
  - "a field above the keyboard moves nothing".
  - "a focused field under the keyboard scrolls above it through its ScrollArea": the field sits in a tall `ScrollArea`. After `setKeyboardRect` and `update(0)`, the area's bottom is ≤ 500 - 8, `keyboardLift()` is 0 and the scroll offset changed.
  - "with no ScrollArea the content lifts by the overlap and returns when the keyboard hides": the lift is 700 + field height + 8 - 500; after `setKeyboardRect(nullopt)` the lift is 0.
  - "a ScrollArea at its end scrolls what it can and the rest lifts".
  - "the scroll offset goes back when the keyboard hides unless the user scrolled".
  - "a keyboard height change re-avoids".
  - "focus moving to another field re-avoids from zero".
  - "a caret dropping under the keyboard while typing scrolls again" (a `TextEdit` gaining lines).
  - "hit testing follows the lift": a press at the field's lifted position focuses it.
  - "popups move with the lift".
  - "keyboard avoidance off leaves layout alone".
  - "the keyboard rectangle is in platform logical units" (userScale 2: a platform rect `{0, 1000, 800, 600}` is layout `{0, 500, 400, 300}`).
  - "removing the focused field while the keyboard is up drops the lift and restores nothing stale" (run under ASan in the default job).
  - "keyboardChanged fires once per change".
  - "a window at rest with the keyboard shown has no timer and asks for no redraw" (nothing focused, so no caret blink).
- [ ] **Step 2: Run.** Expected: FAIL to compile.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the file, then the core and alloc suites. Expected: PASS.
- [ ] **Step 5: Commit** `feat(core): the keyboard rectangle and keyboard avoidance`.

### Task 6: The native module, desktop settings and the sdl3 wiring

**Files:**
- Create: `include/widgetbox/native.hpp`, `src/native/CMakeLists.txt`, `src/native/native.cpp` (shared: the pending values, `poll`, the wake), `src/native/native_detail.hpp`, `src/native/settings_win32.cpp`, `src/native/settings_apple.mm` (macOS and iOS settings; iOS keyboard comes in Task 8), `src/native/settings_none.cpp` (Linux and others: reports nothing), `tests/native/test_native.cpp`
- Modify: root `CMakeLists.txt` (option `WIDGETBOX_NATIVE`, default ON; `add_subdirectory(src/native)` before `src/sdl3`; `enable_language(OBJCXX)` on Apple), `src/sdl3/CMakeLists.txt` (link `widgetbox::native` when it is built: `WB_SDL3_HAS_NATIVE`), `src/sdl3/app.cpp`, `src/sdl3/platform.cpp`, `include/widgetbox/sdl3.hpp`, `tests/CMakeLists.txt`, the install/export rules beside `widgetbox::sdl3`'s, `tests/consumer*` if they list the targets
- Test: `tests/native/test_native.cpp`, `tests/sdl3/test_platform_settings.cpp`

**Interfaces:**
- Produces (`include/widgetbox/native.hpp`, no OS headers):
  ```cpp
  namespace wb::native {
  enum class HandleKind : std::uint8_t { Win32, Cocoa, UIKit, Android, X11, Wayland };
  struct NativeWindow {
      HandleKind kind;
      void* handle = nullptr;   // HWND, NSView*, UIView*, Android activity jobject (global ref), X11 Window (cast), wl_surface*
      void* context = nullptr;  // JavaVM* on Android, Display*/wl_display* on Linux, else null
  };
  class Platform {
  public:
      explicit Platform(Context& ctx);
      ~Platform();
      Platform(const Platform&) = delete;
      Platform& operator=(const Platform&) = delete;
      void attach(Window& w, const NativeWindow& nw);
      void detach(Window& w);
      void refresh();   // re-read the settings now (host thread); posts what changed
      bool poll();      // host thread: applies pending values to the Context and Windows; true if any
      void setWake(std::function<void()> wake); // called from any thread when poll() has work
  };
  // Pure, tested on every platform:
  float textScaleFromWindowsPercent(unsigned long percent);    // 100..225 -> 1..2.25, else 1
  float textScaleFromContentSizeCategory(std::string_view c);  // UIKit category name -> factor (table below)
  std::optional<Rect> keyboardRectFromBottomInset(float windowW, float windowH, float insetBottom); // <= 0 -> nullopt
  }
  ```
- **Pending values:** the text scale, reduced motion, and the keyboard rectangle per window, under one mutex. The latest value wins. `poll` applies them through `setSystemTextScale`, `setSystemReducedMotion` and `Window::setKeyboardRect`, and nothing else touches the `Context`.
- **Windows** (`settings_win32.cpp`):
  - The text scale comes from `HKCU\Software\Microsoft\Accessibility` `TextScaleFactor` (DWORD percent; absent means 100).
  - Reduced motion is `SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION)` returning FALSE.
  - Both are re-read on `refresh()`.
- **macOS** (`settings_apple.mm`):
  - Reduced motion is `NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion`, observed through `NSWorkspaceAccessibilityDisplayOptionsDidChangeNotification` on the workspace's notification centre.
  - The text scale stays 1.
- **iOS settings** (`settings_apple.mm`):
  - Reduced motion is `UIAccessibilityIsReduceMotionEnabled()` plus `UIAccessibilityReduceMotionStatusDidChangeNotification`.
  - The text scale is `textScaleFromContentSizeCategory(UIApplication.sharedApplication.preferredContentSizeCategory)` plus `UIContentSizeCategoryDidChangeNotification`.
  - Table (body 17 pt): XS 14, S 15, M 16, L 17, XL 19, XXL 21, XXXL 23, AccessibilityM 28, AccessibilityL 33, AccessibilityXL 40, AccessibilityXXL 47, AccessibilityXXXL 53; the factor is the value / 17. Unknown names give 1.
- **sdl3 wiring** (`wb::App`, when `WB_SDL3_HAS_NATIVE`):
  - The App owns a `native::Platform`. It attaches each window it creates, with handles from `SDL_GetWindowProperties`:
    - `SDL_PROP_WINDOW_WIN32_HWND_POINTER`
    - `SDL_PROP_WINDOW_COCOA_WINDOW_POINTER` → its `contentView`
    - `SDL_PROP_WINDOW_UIKIT_WINDOW_POINTER` → its `rootViewController.view`
    - `SDL_GetAndroidActivity()` plus the `JavaVM*` from `SDL_GetAndroidJNIEnv()`
  - It detaches each window before destroying it.
  - `setWake` pushes an SDL user event registered once with `SDL_RegisterEvents` (`SDL_PushEvent` is thread-safe). The App calls `poll()` each iteration, after events and before `update`.
  - `refresh()` runs at startup and on `SDL_EVENT_SYSTEM_THEME_CHANGED`, `SDL_EVENT_DID_ENTER_FOREGROUND`, `SDL_EVENT_WINDOW_FOCUS_GAINED` and `SDL_EVENT_DISPLAY_CONTENT_SCALE_CHANGED`. On Windows it also runs on `WM_SETTINGCHANGE`, through `SDL_SetWindowsMessageHook`, chaining any previous hook.
- **The appearance comes from SDL, in `src/sdl3/platform.cpp`:** a pure `Appearance appearanceFromSdl(SDL_SystemTheme)` (`LIGHT`→Light, `DARK`→Dark, else Unknown), applied at startup and on `SDL_EVENT_SYSTEM_THEME_CHANGED` through `ctx.setSystemAppearance`. It is in sdl3 because SDL covers it on every platform, with or without the native module.
- **Embedded hosts** construct `native::Platform`, call `attach` per window, call `poll()` in their loop and `refresh()` on their own settings notifications. Document this in `native.hpp`.

- [ ] **Step 1: Write the failing tests:**
  - `tests/native/test_native.cpp` (a new `widgetbox_native_tests`, prefix "native: "):
    - "textScaleFromWindowsPercent maps 100..225 and rejects the rest"
    - "textScaleFromContentSizeCategory maps every UIKit category" (each name to the table's value / 17)
    - "keyboardRectFromBottomInset gives the bottom strip or nothing"
    - "a Platform on a host without native settings polls nothing and keeps the Context's defaults" (on Linux)
    - "values posted from another thread are applied by poll on the host thread" (through a test-only `detail::post` in `native_detail.hpp`; run under TSan)
    - "the latest posted value wins"
    - "a value posted for a detached window is dropped"
    - "the wake runs once per batch of posts until poll" (no wake storm)
  - `tests/sdl3/test_platform_settings.cpp`:
    - "appearanceFromSdl maps the three themes"
    - "the App applies the system appearance at startup" (the offscreen driver reports UNKNOWN, so the result is Unknown and the theme is unchanged)
- [ ] **Step 2: Run.** Expected: FAIL to configure or compile.
- [ ] **Step 3: Implement.** The Linux file reports nothing: it compiles everywhere SDL does, and Linux text size and reduced motion come with 4f's D-Bus loader (note it in `native.hpp`).
- [ ] **Step 4: Run** the native, sdl3, core and alloc suites in `build-ci-default`, the `tsan` job (the threading test), and `nocode`. Expected: PASS. Windows and macOS compile only in CI: say so in the report as **not run**.
- [ ] **Step 5: Commit** `feat(native): the platform module with system text size and reduced motion, wired into wb::App`.

### Task 7: Android: the keyboard rectangle, font scale and reduced motion

**Files:**
- Create: `platform/android/app/src/main/java/org/widgetbox/app/WidgetBoxNative.java`, `src/native/android.cpp`
- Modify: `platform/android/app/src/main/java/org/widgetbox/app/WidgetBoxActivity.java` (`onConfigurationChanged` → `WidgetBoxNative.settingsChanged()`), `platform/android/app/src/main/AndroidManifest.xml` (`android:windowSoftInputMode`, see below), `tests/mobile/smoke_app.cpp`, `tools/mobile/android_smoke.sh`, the smoke marker list in the smoke app's header comment and `tests/mobile/run_desktop_smoke.cmake` (desktop prints the settings line too)

**Interfaces:**
- **`WidgetBoxNative.java`:**
  - `static void start(Activity a, long nativePtr)` installs:
    - **API 30+:** a `WindowInsetsAnimation.Callback` (`setWindowInsetsAnimationCallback`) on the SDL surface's parent view, which does not replace SDL's `OnApplyWindowInsetsListener`, reporting `insets.getInsets(WindowInsets.Type.ime()).bottom` at `onEnd`;
    - **API 26–29:** an `OnGlobalLayoutListener` comparing `getWindowVisibleDisplayFrame` with the view height;
    - a `ContentObserver` on `Settings.Global.ANIMATOR_DURATION_SCALE`.
  - `static void stop()` removes them all.
  - The native callbacks are `static native void onImeInset(long ptr, int bottomPx)` and `static native void onSettings(long ptr, float fontScale, boolean reducedMotion)`, with `fontScale` from `getResources().getConfiguration().fontScale` and `reducedMotion` = `animator_duration_scale == 0`.
  - `settingsChanged()` re-reads and calls `onSettings`. Every call goes through `runOnUiThread`.
- **`android.cpp`:**
  - It registers the natives with `RegisterNatives` on `attach`, so no symbol is stripped from the static library.
  - It converts the IME inset from pixels with the window's pixel and logical sizes (`keyboardRectFromBottomInset`, in platform logical units), and posts.
  - `nativePtr` addresses a heap block shared with `detach`. After `detach` the block is marked dead and callbacks drop.
- **`windowSoftInputMode`:** choose `adjustNothing` or `adjustResize`, whichever on the API 33 test emulator (edge-to-edge, targetSdk 36) both leaves the SDL surface's size unchanged when the keyboard opens and still delivers the IME insets. Record the evidence: the size marker unchanged, and the keyboard marker with a height. Without the attribute the system may pan the window itself, which would fight the avoidance.
- **Smoke markers** (exact text):
  - At startup and on change: `WB_SMOKE settings text-scale=%.2f reduced-motion=%d appearance=%s` (`unknown|light|dark`).
  - On a keyboard rectangle change: `WB_SMOKE keyboard-rect=%.0f,%.0f,%.0f,%.0f` (layout units; `none` when hidden).
  - After avoidance settles with the probe focused: `WB_SMOKE probe-above-keyboard=%d` (1 when the probe's bottom is ≤ the keyboard's top - 8, in layout units).
  - The probe stays where step 3 taps it (80% down the screen), so the keyboard covers it without avoidance.
- **Smoke script steps:**
  - After step 3's `keyboard=1`: wait for `keyboard-rect=[0-9]` with a height > 0, then `probe-above-keyboard=1`.
  - After `keyboard=0`: `keyboard-rect=none`.
  - New step 6b, before the final Back steps:
    1. `adbx shell settings put system font_scale 1.3` → `settings text-scale=1.30`;
    2. `adbx shell settings put global animator_duration_scale 0` → `reduced-motion=1`;
    3. `adbx shell cmd uimode night yes` → `appearance=dark`.
  - A `trap` restores `font_scale 1.0`, `animator_duration_scale 1` and `night no` on every exit.

- [ ] **Step 1: Write the failing smoke expectations:** add the markers to the script and the desktop regex list (desktop: `settings text-scale=1.00 reduced-motion=0 appearance=` only).
- [ ] **Step 2: Run** `cmake -DJOB=android -P tools/ci/run.cmake`. Expected: FAIL at the first new marker.
- [ ] **Step 3: Implement** the Java, the JNI, the manifest attribute and the smoke app markers.
- [ ] **Step 4: Run** the android job, then the default job (desktop smoke). Expected: PASS. Quote the `keyboard-rect`, `probe-above-keyboard` and `settings` lines in the report.
- [ ] **Step 5: Commit** `feat(native): Android keyboard rectangle, font scale and reduced motion`.

### Task 8: iOS: the keyboard rectangle and SDL's view shift

**Files:**
- Create: `src/native/keyboard_ios.mm`
- Modify: `src/native/CMakeLists.txt`, `src/sdl3/platform.cpp` (`setTextInputArea`), `tools/mobile/ios_smoke.sh`, `tests/mobile/smoke_app.cpp` if a marker differs
- Test: `tests/sdl3/test_platform_settings.cpp`

**Interfaces:**
- **`keyboard_ios.mm`:**
  - On `attach` with `HandleKind::UIKit` it observes `UIKeyboardWillChangeFrameNotification` and `UIKeyboardWillHideNotification`. It takes `UIKeyboardFrameEndUserInfoKey`, converts it to the view (`[view convertRect:fromCoordinateSpace:view.window.screen.coordinateSpace]`), intersects it with the view's bounds, and posts the result: points are platform logical units on iOS, and an empty intersection means none.
  - `detach` removes the observers.
- **sdl3:** a pure `SDL_Rect sdlTextInputArea(Rect areaLogical, bool zeroHeight)` is used by `setTextInputArea`, with `zeroHeight` true on iOS (`SDL_PLATFORM_IOS`). This keeps the IME's horizontal position and stops SDL's `updateKeyboard` view offset (it offsets only when `textInputRect.h` is non-zero, `SDL_uikitviewcontroller.m:622`).
- **iOS smoke:** the startup `settings text-scale=… reduced-motion=… appearance=…` line is required. Its keyboard steps stay manual, as today (`mobile.md`): add "the probe stays above the keyboard" to the manual list.

- [ ] **Step 1: Write the failing test** "sdlTextInputArea keeps x, y and width and zeroes the height when asked" in `tests/sdl3/test_platform_settings.cpp`. Add the settings marker to `ios_smoke.sh`.
- [ ] **Step 2: Run** the sdl3 file. Expected: FAIL to compile.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the sdl3 suite and the default job. Expected: PASS. iOS itself is CI only: **not run** locally.
- [ ] **Step 5: Commit** `feat(native): iOS keyboard rectangle in place of SDL's view shift`.

### Task 9: The examples' screens under the keyboard and large text, and allocation

**Files:**
- Create: `tests/examples/game_ui/test_keyboard_text_scale.cpp`, `tests/alloc/test_alloc_keyboard_settings.cpp`, `tests/core/test_form_keyboard_text_scale.cpp`
- Modify: `examples/game_ui` only if a test finds a real overflow; record the fix
- Test: as created

**Interfaces:**
- Consumes: Tasks 1, 4 and 5.
- **The game UI's chat and lobby screens** (the screens with text fields), built with the game fixture (`tests/examples/game_ui/game_fixture.hpp`):
  - for keyboard heights 0, 260 and 400 (layout units, on a 411×842 window, the phone size the smoke run reports), the focused field's input area is above the keyboard minus `kKeyboardMargin`, and nothing else moves when the field is already clear;
  - for text scales 1, 1.3 and 2 with `followSystem` on, no text-bearing widget paints glyphs outside its bounds;
  - with `followSystem` off, the HUD's layout is identical to text scale 1 (the game opt-out).
- **A form built in the test** (a `ScrollArea` with twelve labelled `TextField`s, the shape of the editor kit's property and dialog forms), checked like the game UI's chat and lobby screens: the same keyboard heights, then a text scale of 2.
- **Allocation:** with a keyboard rectangle set, a focused field avoided, and following the appearance and text scale, a steady-state frame allocates nothing (warm up by running the script once). An appearance flip and a keyboard height change, after their first occurrence, allocate nothing either.

- [ ] **Step 1: Write the tests.**
- [ ] **Step 2: Run them.** Expected: they pass if Tasks 1–5 are right. Any failure is a real bug: fix it in the owning code, not the test.
- [ ] **Step 3: Run** the core, alloc and game_ui suites, and the `tsan`, `libcxx`, `nocode` and gcc-15 jobs. Expected: PASS.
- [ ] **Step 4: Commit** `test: example screens under the keyboard and large text, steady-state allocation`.

### Task 10: Guides and notes

**Files:**
- Modify: `docs/guides/mobile.md` (keyboard avoidance and the rectangle; per-widget bleed, replacing ":175" and ":210"'s "Layer 4" lines; system settings; the native module and embedded attach; iOS's view shift turned off; the manual iOS keyboard check), `docs/guides/theming.md` (following the appearance, `setTheme` with a transition, reduced motion), `docs/superpowers/notes/2026-10-21-layer1a-followups.md` (a "From Layer 4c" section: what shipped, the rulings, and Open items: Linux settings → 4f, macOS has no text size, the lift is not animated, no per-subtree text-scale opt-out, the 4d module parts), `README.md` (one line per feature, as 4b did)

- [ ] **Step 1: Write the docs.** Every API named exists, with the signature used.
- [ ] **Step 2: Check** that every code sample compiles, the way the guides' samples are checked today (if there is no such check, read them against the headers), and that no doc says "Layer 4" for something that now exists.
- [ ] **Step 3: Commit** `docs: keyboard avoidance, safe-area bleed, system settings and the native module [skip ci]`.
