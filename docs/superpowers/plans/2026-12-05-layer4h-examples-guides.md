# Layer 4h: Examples and Guides Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Close goal 12 of Layer 4. The hello app, the game UI and the editor-kit demo get icons, the mobile apps' store artifacts are built and checked nightly, and the guides, README and notes describe Layer 4 as finished.

**Architecture:** Most of goal 12 already shipped inside 4a to 4g:
- the game UI's pinch and pan camera (4a);
- the screen-reader tree walk of every example (4e, 4f);
- the gestures, accessibility and packaging guides (4a, 4e, 4g);
- `mobile.md` and theming updates (4b to 4g);
- the hello app's icon and store targets (4g).

This plan fills the gaps. `wb_add_app` gets a `DESKTOP_ONLY` option, so a desktop app can have an icon without the host build generating an Android project for it. The game UI and the editor shell get original SVG icons. The nightly store jobs also package and check the game UI. A final docs task closes Layer 4.

**Tech Stack:** CMake 3.30+ (script-mode tests), C++26 examples, SVG icons rendered by `widgetbox_icon` (nanosvg subset), GitHub Actions (nightly store jobs).

**Spec:** `docs/superpowers/specs/2026-11-29-layer4-mobile-polish-design.md` (goal 12; §6 staging "4h — Examples and guides").

## Global Constraints

- **Editor demo scope (user, 2026-12-05):** the editor shell gets a desktop icon and stays desktop-only. It gets no phone build and no store targets. The spec's "store targets" for the examples is met by the hello app and the game UI.
- **`wb_add_app` compatibility:** existing calls (`BUNDLE_ID`, `DISPLAY_NAME`, `VERSION`, `ASSETS` and every 4g keyword) behave exactly as before (spec §7, Layer 3).
- **Packaging tools:** only the platforms' own tools (Gradle and the Android build tools, Xcode's command-line tools); icons come from WidgetBox's `widgetbox_icon`, with no Python or Node.
- **Signing secrets:** never logged and never written to generated files; CMake never reads `WB_ANDROID_*_PASSWORD`.
- **CI cost:** a push costs about what it does today (~£3). Store builds run nightly or on dispatch only (`android-store` and `ios-store` stay named-only jobs).
- **Android testing:** only through `cmake -DJOB=android[-store] -P tools/ci/run.cmake`, on the isolated port-5580 emulator. The user's emulators and phone are never touched.
- **Icons:** original artwork drawn for this repository (no third-party marks), square `viewBox="0 0 1024 1024"`, made only of shapes nanosvg renders (`rect` with `rx`, `circle`, `path`, `polygon`, solid fills).
- C++26, ASCII sources, MIT licence; examples keep `wb_set_warnings` (`_WB_INTERNAL_WARNINGS` for `wb_add_app` targets).
- The twelve push CI jobs stay green.

## Review Focus

1. **A `DESKTOP_ONLY` app in a mobile build** (an outside project's `CMakeLists.txt` built for Android or iOS). A reasonable person expects a clear configure error naming the target, not a half-made app or a link failure. Task 1 tests it in script mode.
2. **A host build with a `DESKTOP_ONLY` app next to normal apps.** No `wb-android/<t>` folder and no `<t>_apk*`/`<t>_aab` targets for that app, while its neighbours keep theirs. Task 1's fixture check.
3. **The editor shell's existing behaviour after the move to `wb_add_app`.** The `WB_HAVE_CODE` and LSP definitions, the smoke and LSP smoke tests and the a11y walk must all still apply. Task 2 runs both smokes.
4. **The game UI store package.** Its `ASSETS` (the `.wbtheme` and shaders) must be inside the `.aab`/`.apk` and the `.app`. Without them the game starts unstyled. Task 3 checks for an asset path in each package.
5. **Icons at small sizes.** A design that reads at 1024 px but turns to mush at Android's 48 px mdpi or the 16 px Windows ICO entry. Task 2 views the generated 48 px PNG.

---

### Task 1: `wb_add_app DESKTOP_ONLY`

**Files:**
- Modify: `cmake/WidgetBoxApp.cmake` (header comment, `cmake_parse_arguments` options, the Android/iOS branches, the host-build Android project call)
- Modify: `tests/packaging/consumer/CMakeLists.txt` (a third app, `consumer_desk`)
- Modify: `tests/packaging/check_android_project.cmake` (assertions for `consumer_desk`)
- Create: `tests/packaging/desktop_only_mobile/CMakeLists.txt` (fixture: one `DESKTOP_ONLY` app, configured as an Android cross build)
- Modify: `tests/packaging/CMakeLists.txt` (test `widgetbox_app_desktop_only_mobile`)
- Modify: `docs/guides/packaging.md` (keyword table / text)

**Interfaces:**
- Produces: `wb_add_app(<t> SOURCES ... DESKTOP_ONLY [ICON ...] ...)`. `DESKTOP_ONLY` is a boolean option.
  - **Desktop:** the same executable and desktop icon as without the option.
  - **Host build:** `_wb_app_android_project` is not called for `<t>`, so `<build>/wb-android/<t>` and the targets `<t>_apk_debug`, `<t>_apk` and `<t>_aab` do not exist.
  - **Android or iOS:** `message(FATAL_ERROR "wb_add_app(<t>): DESKTOP_ONLY app in an Android build")`, or `"... in an iOS build"`. The error is raised before any target is created. A project that wants to skip the app on phones guards the call itself.
- Mobile-only keywords given with `DESKTOP_ONLY` (`ANDROID_*`, `IOS_*`, `ORIENTATIONS`, `PERMISSIONS`, `BUILD_NUMBER`) are still validated, and are otherwise ignored on the desktop, as they are today.

- [ ] **Step 1: Extend the fixture.**
  - Add to `tests/packaging/consumer/CMakeLists.txt`: `wb_add_app(consumer_desk SOURCES main.cpp DESKTOP_ONLY ICON "${CMAKE_CURRENT_BINARY_DIR}/my icon.svg")`.
  - Update the comment at the top ("two apps" becomes three).
  - In `check_android_project.cmake`, assert:
    - `${WORK}/build/wb-android/consumer_desk` does not exist;
    - `consumer_one` and `consumer_two` are unchanged, keeping their existing checks;
    - the configured project has no `consumer_desk_apk_debug` target. Check with `cmake --build <dir> --target help` (Ninja), or by grepping the generated `build.ninja` or Makefile for `consumer_desk_apk_debug`, whichever the script's generator allows. The test must fail with a message naming the target.
- [ ] **Step 2: Write the mobile-error fixture and test.**
  - `tests/packaging/desktop_only_mobile/CMakeLists.txt`: `project(... LANGUAGES CXX)`, the fake SDL3 as in the consumer fixture, `add_subdirectory(${WIDGETBOX_SOURCE} widgetbox)`, then `wb_add_app(desk SOURCES main.cpp DESKTOP_ONLY)`. Reuse `../consumer/main.cpp`.
  - The test configures it with `-DCMAKE_SYSTEM_NAME=Android -DCMAKE_ANDROID_NDK=<none>`. If an Android configure without an NDK cannot get as far as `wb_add_app`, set `ANDROID` through a fixture variable instead: add `-DWB_FIXTURE_PRETEND_ANDROID=ON` and have the fixture `set(ANDROID ON)` before the call. Record which way works in the report.
  - The test passes when the configure fails *and* its output contains `wb_add_app(desk): DESKTOP_ONLY app in an Android build`. Register it as `widgetbox_app_desktop_only_mobile`, label `packaging`, in `tests/packaging/CMakeLists.txt`. Use `WILL_FAIL` only if the script can't check the text; prefer a driver script (`check_desktop_only.cmake`, `execute_process` with output captured).
- [ ] **Step 3: Run** `ctest --test-dir build -L packaging --output-on-failure`. Expected: the new test and `widgetbox_android_project` FAIL (unknown argument `DESKTOP_ONLY`).
- [ ] **Step 4: Implement it in `cmake/WidgetBoxApp.cmake`.**
  - Add `DESKTOP_ONLY` to the option list.
  - Place the FATAL_ERROR right after argument parsing and validation, before `add_library` or `add_executable`.
  - Guard the `_wb_app_android_project` call with `NOT _wb_DESKTOP_ONLY`.
  - Document the keyword in the header comment ("DESKTOP_ONLY: a desktop app only: no generated Android project on a host build; an Android or iOS build of it is a FATAL_ERROR").
  - Add it to `docs/guides/packaging.md` beside the other keywords, with one sentence on when to use it: a desktop tool built in the same tree as phone apps.
- [ ] **Step 5: Run** `ctest --test-dir build -L packaging --output-on-failure` and `ctest --test-dir build -R widgetbox_app_package_args`. Expected: all pass. Check the build output for errors first.
- [ ] **Step 6: Commit** `feat(cmake): wb_add_app DESKTOP_ONLY for desktop apps in a tree with phone apps`.

### Task 2: Icons for the game UI and the editor shell

**Files:**
- Create: `examples/game_ui/icon.svg`, `examples/editor_shell/icon.svg`
- Modify: `examples/CMakeLists.txt` (the `widgetbox_game_ui` call; `widgetbox_editor_shell` moves from `add_executable` to `wb_add_app`; the comment at the top)

**Interfaces:**
- Consumes: Task 1's `DESKTOP_ONLY`.
- Produces:
  - `widgetbox_game_ui` gets `ICON game_ui/icon.svg ICON_BACKGROUND "#14161C"`.
  - `widgetbox_editor_shell` is `wb_add_app(widgetbox_editor_shell SOURCES editor_shell/main.cpp DESKTOP_ONLY BUNDLE_ID org.widgetbox.editorshell DISPLAY_NAME "WidgetBox Editor Shell" ICON editor_shell/icon.svg _WB_INTERNAL_WARNINGS)`. It has no `ICON_BACKGROUND`: the desktop set uses the source's own transparent background.
  - Task 3 relies on these target names and the `org.widgetbox.gameui` id; the game UI's id is unchanged.

- [ ] **Step 1: Draw the icons.**
  - **Game UI:** a game-pad or crosshair-and-HUD motif. Bold shapes in at most 3 colours on the dark background. Keep the important shapes inside the central 66% (Android's adaptive safe zone).
  - **Editor shell:** a window with a docked side panel and a code-bracket mark. A rounded square plate is drawn in the SVG itself, because there is no background colour.
  - Follow `examples/hello_world/icon.svg`'s style and the Global Constraints' SVG subset.
- [ ] **Step 2: Wire them in `examples/CMakeLists.txt`.**
  - Replace the editor shell's `add_executable`, `target_link_libraries(... widgetbox::sdl3)` and `wb_set_warnings` with the `wb_add_app` call above. `wb_add_app` links `widgetbox::sdl3` and sets the warnings.
  - Leave the `WB_HAVE_CODE` foreach and the LSP root definition as they are.
  - `editor_shell/main.cpp` must include `<widgetbox/main.hpp>` (the `wb_add_app` contract); add the include if it is missing.
  - The editor shell call stays after the `if(ANDROID OR ... iOS) return()`, as today.
  - Update the comment at the top of the file: the hello world and the game UI are mobile-ready; the editor shell is a desktop `wb_add_app` with an icon; the rest are desktop executables.
- [ ] **Step 3: Build and run.**
  - `cmake --build build -j16 2>&1 | grep -E "error|warning: " ; echo rc` (expect no errors).
  - `ctest --test-dir build -R "example_editor_shell|example_hello|game_ui" -j8 --output-on-failure` (expect all to pass, including `example_editor_shell_lsp_smoke` when present).
  - `ls build/wb-android` must not list `widgetbox_editor_shell`. It must list `widgetbox_game_ui` and `widgetbox_hello_world`.
- [ ] **Step 4: View the small sizes.** Look at these files with the Read tool:
  - `build/examples/wb-app/widgetbox_game_ui/icon-256.png`;
  - the Android mdpi foreground of the game UI under `build/wb-android/widgetbox_game_ui/` (find `mipmap-mdpi`);
  - `build/examples/wb-app/widgetbox_editor_shell/icon-256.png`.

  Each must be recognisable. Simplify the SVG if the 48 px one is mush. Note in the report what you saw.
- [ ] **Step 5: Run** `cmake -DJOB=android -P tools/ci/run.cmake` (the isolated emulator; read `/tmp/wb-android-smoke.*/emulator.log` first if a boot hangs). Expected: `[ci:android] passed`. The game UI APK now carries its icon.
- [ ] **Step 6: Commit** `feat(examples): icons for the game UI and the editor shell (desktop-only wb_add_app)`.

### Task 3: The game UI in the nightly store jobs

**Files:**
- Modify: `tools/ci/run.cmake` (the `android-store` and `ios-store` jobs and their header comments)
- Modify: `tools/android/check_package.cmake` and `tools/ios/check_archive.cmake`: an optional `ASSET=<relative path>` check
- Modify: `tests/packaging/check_ios_archive.cmake` (the fake-tool test of `check_archive.cmake`: one `ASSET` pass case and one missing-asset fail case)
- Modify: `docs/guides/ci.md` (the store jobs' description)

**Interfaces:**
- Consumes: Task 2's game UI icon; `org.widgetbox.gameui`; `DISPLAY_NAME "WidgetBox Game UI"`.
- Produces:
  - `check_package.cmake -DASSET=<path>`: fails unless `<path>` is an entry of the APK under `assets/` and of the AAB under `base/assets/`. Read the listings with `unzip -Z1`, or `cmake -E tar tf` if unzip is absent; this follows the script's existing tool choice.
  - `check_archive.cmake -DASSET=<path>`: fails unless `<archive>/Products/Applications/<app>.app/<path>` exists and the `.ipa` lists `Payload/<app>.app/<path>`.
  - With no `ASSET`, both scripts behave exactly as now.

- [ ] **Step 1: Write the failing test.** In `tests/packaging/check_ios_archive.cmake`, add one case where the fake archive has `game_ui.wbtheme` and `-DASSET=game_ui.wbtheme` passes, and one where it is absent and fails with a message containing `game_ui.wbtheme`.
  - The Android script has no fake-tool test. Cover it with Step 5's real run, and add no new harness for it.
- [ ] **Step 2: Run** `ctest --test-dir build -R widgetbox_ios_archive_script --output-on-failure`. Expected: FAIL (ASSET is ignored).
- [ ] **Step 3: Implement `ASSET` in both check scripts.**
- [ ] **Step 4: Extend the jobs in `tools/ci/run.cmake`.**
  - **`android-store`:** build `widgetbox_game_ui_aab` and `widgetbox_game_ui_apk` beside the hello world's. Run `check_package.cmake` for them with:
    - `-DPACKAGE=org.widgetbox.gameui`
    - `"-DLABEL=WidgetBox Game UI"`
    - `-DICON=ON`
    - `-DASSET=game_ui.wbtheme`
    - the same version, cert and ABI arguments as the hello world.
  - **`ios-store`:** build `widgetbox_game_ui_ipa` too. Run `check_archive.cmake` with:
    - `-DBUNDLE_ID=org.widgetbox.gameui`
    - `"-DNAME=WidgetBox Game UI"`
    - `-DORIENTATIONS=`
    - `-DICON=ON`
    - `-DASSET=game_ui.wbtheme`
    - `-DXCASSETS=${BUILD_DIR}/examples/wb-app/widgetbox_game_ui/Assets.xcassets`
  - Check the ASSETS layout first: `ASSETS` copies the *contents* of `game_ui/assets`, so the theme sits at the root. Confirm that in the built APK and use the real relative path.
  - Update both jobs' header comments.
- [ ] **Step 5: Run** `cmake -DJOB=android-store -P tools/ci/run.cmake`. Expected: `[ci:android-store] passed`, with both apps checked. Also run `grep -c PASSWORD` on its log and on `build-ci-android-store/host/wb-android/*/gradle.properties` (or whatever files Gradle generated): no password value may appear (0 hits).
- [ ] **Step 6: Run** `ctest --test-dir build -L packaging --output-on-failure`. Expected: all pass.
- [ ] **Step 7: Commit** `ci: the nightly store jobs also package and check the game UI`.

### Task 4: Guides, README and closing Layer 4

**Files:**
- Modify: `README.md` (the examples list or table: which examples are mobile and which have icons; Layer 4 as complete in the roadmap or status section, if the README has one)
- Modify: `docs/guides/packaging.md` (a "The examples" section: the three apps, `DESKTOP_ONLY`, the nightly store jobs packaging both mobile apps)
- Modify: `docs/guides/mobile.md`, `docs/guides/gestures.md`, `docs/guides/accessibility.md`, `docs/guides/theming.md`. Only cross-links and statements made stale by Tasks 1 to 3. Each guide's "see also" names the other three Layer 4 guides plus `packaging.md`. Fix any remaining "4h will…"/"later in Layer 4" wording.
- Modify: `docs/superpowers/notes/2026-10-21-layer1a-followups.md` (a `## From Layer 4h` section: Done, Rulings in force, Open. Plus a one-paragraph "Layer 4 closed" summary that points to each stage's section)
- Modify: `docs/superpowers/specs/2026-11-29-layer4-mobile-polish-design.md`: only the Status line, adding "Implemented (4a–4h, completed 2026-12-05)".

**Interfaces:**
- Consumes: everything above (names, keywords and job contents exactly as committed).

- [ ] **Step 1: Find the stale wording.** `grep -rnE "4h|later in Layer 4|not yet|TODO" README.md docs/guides` and list each hit in the report. Each one is either fixed or kept with a reason.
- [ ] **Step 2: Make the edits above.** Keep them short. The guides already hold the detail; this task links them and corrects facts.
- [ ] **Step 3: Check every relative link** in the touched Markdown files: extract `](...)` targets that are not `http` and confirm each file and `#anchor` heading exists. Put the check, with its output, in the report.
- [ ] **Step 4: Run the full suite one last time:** `cmake --build build -j16` (no errors), then `ctest --test-dir build -j16`. Expected: 100% pass.
- [ ] **Step 5: Commit** `docs: Layer 4 examples and guides, and Layer 4 closed`.
