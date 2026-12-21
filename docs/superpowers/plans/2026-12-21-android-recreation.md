# Android re-creation fixes: implementation plan

> **For agentic workers:** do the tasks in order, test-first. Steps use checkbox (`- [ ]`) syntax.

**Goal:** fewer activity re-creations on Android, density that follows the display, and any number
of re-creations, however close together, survived.

**Architecture:** manifest and CMake changes; the park state moves from the per-attach `Block` to
the process-wide `Shared` in `src/native/android.cpp`; a resume-first step in
`WidgetBoxActivity.onPause`; the density travels with the settings report into the App's window
scale factor.

**Spec:** `docs/superpowers/specs/2026-12-21-android-recreation-design.md` (approved).

## Global Constraints

- SDL is not changed. Everything stays in WidgetBox's Java, `src/native`, `src/sdl3` and `cmake/`.
- The added `configChanges` are exactly `density|touchscreen|colorMode|assetsPaths`; compileSdk
  stays 36.
- `wb_add_app` keyword: `ANDROID_CONFIG_CHANGES <names>...`, appended to the template's list; an
  unknown or duplicate name is a configure-time FATAL_ERROR, like ORIENTATIONS.
- `SDL_HINT_ANDROID_BLOCK_ON_PAUSE` keeps SDL's default.
- Implementer agents never run adb, emulators or the Android job. Claude runs
  `cmake -DJOB=android -DEXTENDED=ON -P tools/ci/run.cmake` afterwards, on the project disk.

## Review Focus

1. A re-creation that arrives while the previous re-attach is still queued on the UI thread: the
   host parks.
2. A re-creation before the new activity has its surface (the host inside SDL's pause): the host
   wakes, parks and survives.
3. A re-creation while the app is in the background (HOME, then a configuration change): the
   existing onDestroy path still parks.
4. A density change while a dialog or popup is open: everything re-lays out at the new scale, and
   touches land where they're drawn.
5. Embedded hosts (no wb::App) that attach `native::Platform`: the same park and density behaviour.

---

### Task 1: Manifest and ANDROID_CONFIG_CHANGES

**Files:** `platform/android/template/app/AndroidManifest.xml.in`, `cmake/WidgetBoxApp.cmake`,
`cmake/WidgetBoxAppPackage.cmake` (validation), `cmake/WidgetBoxAppAndroid.cmake` (substitution),
the CMake configure tests that already cover ORIENTATIONS.

- [ ] Tests first: a valid list appears in the generated manifest after the template's, and an
      unknown name or a duplicate fails configure.
- [ ] Add the four names to the template, and the keyword with its validation against Android's
      configChanges names.
- [ ] Commit `feat(android): list density, touchscreen, colorMode and assetsPaths; ANDROID_CONFIG_CHANGES`.

### Task 2: Survive re-creations close together

**Files:** `src/native/android.cpp`, `src/native/native_detail.hpp` (Shared),
`platform/android/app/src/main/java/org/widgetbox/app/{WidgetBoxNative,WidgetBoxActivity}.java`,
host-side tests under `tests/native/`.

- [ ] Bug 1: move `parkRequested`, `parked`, the condition variable and the release from `Block`
      into `Shared`, which lives for the process. `requestPark`, `awaitPark` and `onActivity` take
      a process handle that stays valid across `stop()` and a re-attach. `parkForRecreation` reads
      `Shared`. Listeners, posts and accessibility keep following the Block.
- [ ] Bug 2: `WidgetBoxActivity.onPause` passes `resumeSdl = true` to `recreationStarting` when
      the host may be inside SDL's pause. That is the case after a kept re-creation, until the new
      activity's `onResume` (or its surface) has come. Keep `sPausePending` and `onCreate`'s
      semaphore accounting consistent with that resume. Write the reasoning next to the existing
      comment block.
- [ ] Host-side tests of the park state machine where it can be built without JNI (factor the
      state into a plain class if needed): a park requested after a stop and before a new attach
      succeeds; a release wakes it; the timeout still works; a request with nothing attached in the
      process returns false.
- [ ] `javac` type-check of the Java files against android-36 and SDL's sources, as the previous
      batch did; a host syntax check of android.cpp.
- [ ] Commit `fix(android): survive activity re-creations close together`.

### Task 3: Density follows the display

**Files:** `WidgetBoxNative.java` (the settings report), `src/native/android.cpp` (`onSettings`),
`include/widgetbox/native.hpp` and the place native settings reach the Context, `src/sdl3/app.cpp`,
tests.

- [ ] The settings report carries the display's `densityDpi / 160`, as SDL computes it, read on
      every configuration change.
- [ ] The App (and an embedded host, through `native::Platform`) applies a changed density as the
      main window's scale factor in place of SDL's stale content scale. Work out where the factor
      comes from today and change only that source on Android.
- [ ] Tests: a reported density changes the window's factor, and layout and pointer mapping follow
      it (a host-side test with a fake report); a repeated or unchanged density does nothing.
- [ ] Commit `feat(android): the UI scale follows a density change`.

### Task 4: Smoke, docs and release notes

**Files:** `tests/mobile/smoke_app.cpp`, `tools/mobile/android_smoke.sh`, `WidgetBoxNative.java` or
the smoke app's own JNI, `docs/guides/mobile.md`, `docs/superpowers/notes/2026-12-20-v1-gap-audit.md`.

- [ ] A test-only smoke flag `--wb-smoke-recreate=<n>[,<gap ms>]` that calls `Activity.recreate()`
      on the UI thread n times, `<gap ms>` apart (0: back to back). It is test code, not library
      API.
- [ ] The smoke script, default steps (CI runs them):
  - `wm density 320` and a `cmd overlay` toggle no longer re-create (the pid stays, no
    "activity re-created" line), and the app logs its new scale;
  - re-creation through the flag: one, then two back to back, then one right after the start
    before the surface exists. Each time: the same pid, one "main-start", and a tap that still
    counts.
- [ ] Move the existing re-creation checks that used `wm density` to the flag.
- [ ] Every new adb step stays inside the script's own emulator rules (one device-side shell for
      holds, settings restored in the EXIT trap).
- [ ] Docs: mobile.md as the spec says (what is listed, what still re-creates,
      ANDROID_CONFIG_CHANGES, density following the display, no SIM line); the release-notes items.
- [ ] `bash -n` on the script; full build, full ctest, the g++-15 and clang checks, and the docs
      gate.
- [ ] Commit `test(android): re-creation through recreate(), back to back; docs`.
