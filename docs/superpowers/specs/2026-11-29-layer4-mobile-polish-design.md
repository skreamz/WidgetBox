# WidgetBox Layer 4: Mobile Polish and Accessibility — Design

Status: draft for the user's review (2026-11-29; builder check done, iOS signing and CI cost answered). This extends the approved overall design (`docs/superpowers/specs/2026-10-21-widgetbox-design.md`, §7 "Layer 4"). That document still binds everything not changed here, and so do the Layer 1, 2 and 3 guarantees.

## 1. Intent

WidgetBox is a public library. On phones and tablets it will run GUI apps that other people build with it, and games. The user's editor and 3D online game are its first users, not its only ones. Layer 1 made WidgetBox *run* on Android and iOS. Layer 4 makes apps built on it feel finished there, good enough to ship to the stores. It also makes them usable with the system accessibility features people rely on, on every platform.

What the user decided:
- People will be "using gui apps built with the library, also games". So every feature is general-purpose, not tuned to one app.
- **Feel:** one WidgetBox feel, with native details. WidgetBox draws everything and the theme can restyle it, but behaviour defaults follow the platform: overscroll bounce on iOS and stretch on Android, the platform's long-press timing and selection-handle placement, and haptics where the platform offers them.
- **Packaging:** tooling, not just a guide. `wb_add_app` produces store-ready, signed builds.
- **System settings:** all of screen readers, system text size and following the system's dark or light mode are in this layer.
- **Screen readers on all five platforms:** Android, iOS, Windows, macOS and Linux.
- **Approach B:** WidgetBox writes its own bridge for each platform's accessibility API (§6). It does not depend on an external accessibility library.

## 2. Goals

1. **Touch feels right.**
   - Long press opens a widget's context menu, the same `Menu` that a secondary click opens.
   - Long press on text selects a word and shows drag handles plus a copy/cut/paste/select-all bar. This works in `TextField`, `TextEdit` and the code editor, including read-only text and the code gutter. Today touch never selects (Layer 1e, 2e).
   - Scrolling past the end bounces (iOS) or stretches (Android). The theme can turn it off or restyle it, and a desktop touchscreen follows its own platform's choice.
   - Multi-finger input is correct: a double tap counts per finger, so two fingers landing together are not a double tap (notes, 1d/1e). A second finger cancels a one-finger gesture cleanly.
2. **Gestures for app content.** App developers can use public recognisers for tap, double tap, long press, pan, swipe, pinch and two-finger rotate. Typical uses are a map, an image viewer or a game camera. The recognisers work inside WidgetBox's input routing and do not fight `ScrollArea`, the fling, drag and drop or the touch controls: one gesture wins and the rest are cancelled, by documented rules. The game example's camera uses pinch and pan.
3. **Haptics.** Short platform haptic feedback: a selection tick and a light, medium or heavy impact. It is used by default where native apps use it (long-press recognised, selection handle grabbed, a slider detent) and is available to apps. Devices without haptics do nothing. A setting turns it off.
4. **The keyboard never hides what you type.** When the on-screen keyboard opens or changes height, the focused field scrolls into view above it through the nearest `ScrollArea`, or the window content moves up when there is none. When the keyboard closes, everything goes back. The window and the app can read the keyboard's rectangle.
5. **Safe areas per widget.** A widget can extend its background under the notch, the rounded corners or the system bars while keeping its content inside the safe area. Headers, toolbars, full-screen images and game HUD backgrounds are the cases. This extends `respectSafeArea` and `safeInsets()` from Layer 1d.
6. **System settings are followed, live.**
   - **Text size:** iOS Dynamic Type and Android font scale (and the desktop text-scaling settings where the platform has one) scale text, and the layout reflows. It combines with `userScale` and the scale presets (3e). Apps can opt out or cap it, as games often do.
   - **Dark or light:** an app can follow the system appearance. WidgetBox switches between the app's dark and light themes (or the built-in Dark and Light) when the setting changes, with no restart.
   - **Reduced motion:** where the platform reports it, animations (3a) and overscroll respect it.
7. **Screen readers work on all five platforms.**
   - Every built-in widget exposes a role, a name, a value, its states and its actions. Examples: a button is pressable, a slider is adjustable, a checkbox is checked, a text field gives its text, caret and selection, a list or table gives its rows and columns, a tab bar its tabs, a dialog is modal.
   - Users can move with the screen reader's own navigation (swipe through elements on phones, the reader's keys on desktop), activate, adjust values, scroll, and read and edit text. Live regions (toasts, notifications) are announced.
   - Platforms: TalkBack on Android, VoiceOver on iOS and macOS, Narrator and NVDA (through UI Automation) on Windows, Orca (through AT-SPI) on Linux.
   - Custom widgets set the same properties through one small API. Virtualised views (lists, tables, trees, the code editor) expose their full size without creating every row.
   - Embedded hosts (their own window, their own loop) can attach a bridge to their own native window.
8. **Phones look after battery and memory.**
   - When nothing changes, the app stops redrawing and the display can idle, on iOS and Android, without missing an input or an animation start.
   - On `LowMemory`, WidgetBox frees what it can rebuild (glyph pages not in use, cached text layouts, decoded images it can reload, layer textures) and reports what it freed.
9. **Android activity re-creation no longer ends the app.** A configuration change that `configChanges` cannot cover (notes, 1d) keeps the app running. WidgetBox re-binds to the new activity's window and surface the way it already survives a lost surface.
10. **Files on phones.**
    - `FileSystem::showSystemPicker` gets real implementations: Android's Storage Access Framework and iOS's document picker. Opening and saving return readable and writable handles.
    - `places()` on phones includes the app's own storage (documents, cache).
    - The WidgetBox file dialog keeps working where an app prefers it.
11. **Store-ready packaging from CMake.**
    - `wb_add_app` takes an icon (one source image; every Android density, adaptive icon and iOS icon size is generated), a version and build number, orientations, a display name, permissions, and signing settings (keystore for Android; team and profile for iOS). An unsigned or debug-signed build needs no extra setup.
    - One target per platform builds the store artifact: a signed Android App Bundle (`.aab`, plus an `.apk` for testing) and an iOS archive (`.xcarchive`) that exports an `.ipa`.
    - Nobody hand-edits Gradle, the manifest, `Info.plist` or the Xcode project. A desktop app gets its icon too.
    - CI builds both store artifacts nightly: Android signed with a throwaway key, iOS unsigned until an Apple account exists (§6). Uploading to a store is not WidgetBox's job.
12. **Examples and guides.**
    - The existing apps get icons, store targets and screen-reader support: the hello app, the editor-kit demo and the game UI.
    - The game UI uses pinch and pan for the camera.
    - New guides: gestures, accessibility and packaging. `mobile.md` and the theming guide are updated.

## 3. Non-goals

- Store submission, store listings, review compliance checking, in-app purchases, push notifications and analytics.
- Speech synthesis or our own screen reader. WidgetBox talks to the platform's screen reader and never replaces it.
- Accessibility auditing tools such as contrast checkers or linting. A debug dump of the accessibility tree is in.
- Platform-native widgets. WidgetBox keeps drawing its own (Layer 1 design).
- Window managers' gestures, such as Android's back gesture and iOS's home indicator. Those stay the system's. WidgetBox handles the back action it already receives.
- Haptics on gamepads (SDL rumble already exists) and haptic patterns beyond the basic set.
- Braille display specifics beyond what the platform bridge gives for free.

## 4. Anti-goals: it fails if…

- Touch feels wrong in a way users notice:
  - a scroll that turns into a long press;
  - a pinch that also scrolls;
  - a tap that is lost because a recogniser was waiting;
  - handles that cover the text they select;
  - a bounce that fights the fling.
- A screen reader user meets a built-in widget with no name or role, can't reach part of a screen, or can't operate something a sighted user can. "Supported on all five platforms" is false if one platform is a stub.
- Following system text size breaks layouts. Text overflows fixed boxes, or a game HUD scales when the app opted out.
- Battery drains: the idle app keeps redrawing, or a recogniser polls.
- Packaging still needs hand edits, or a debug build needs signing setup.
- It breaks Layer 1, 2 or 3 guarantees:
  - lifetime safety (DispatchGuard, deferred removal, ScopedConnection);
  - embedded mode, and no user-written event loop;
  - desktop behaviour;
  - the editor kit's look;
  - the game kit's performance (a HUD frame stays within its 1 ms and allocates nothing; accessibility costs nothing while no screen reader is active).

## 5. Constraints

All earlier constraints still hold:
- C++26 (the subset all target compilers support), CMake, static libraries, MIT licence, ASCII public headers.
- The iOS 15 and Android NDK library bans: no `std::filesystem`, `std::format`, `std::regex`, float `from_chars`/`to_chars`, `atomic::wait`, `barrier`/`latch`, `std::expected`, no `std::span::at` (MSVC), and no C++23 library feature missing from NDK or Apple libc++.
- **The core takes no OS calls.** The accessibility tree, gesture recognisers, keyboard avoidance and overscroll live in the core, as data and logic. Everything that talks to an OS API lives in platform modules.
- **New platform-native code is allowed and expected.** It covers the accessibility bridges, haptics, the system text size, the file pickers and app storage, idle pacing, and activity re-creation. It is written in C++, Objective-C++ (Apple) and Java (Android, through JNI), and lives in a new platform module (§6), not in the core. SDL3 is used wherever it already covers something: the system theme, the keyboard rectangle, display events and the app's storage paths.
- **No new heavy dependency.** No Rust, no accessibility library, no GUI toolkit.
  - AT-SPI on Linux needs D-Bus. It is reached without making `libdbus` a build-time requirement: it is loaded at runtime, and when it is absent there is no screen reader and nothing else changes.
  - Windows UI Automation and the Apple and Android APIs come with the platform SDKs.
- Dependencies are still fetched as sources by CMake. Packaging uses only the platforms' own tools (Gradle and the Android build tools, Xcode's command-line tools). The icon generator is part of WidgetBox's CMake or a small C++ tool, not a Python or Node dependency.
- Bounds are counted, never wall-clock, in tests. Gesture timing (long-press delay, double-tap interval, fling) uses the frame clock and is injectable.
- Android testing runs only through `cmake -DJOB=android -P tools/ci/run.cmake` on the isolated test emulator. The user's emulators and phone are never touched.
- CI must stay green on the twelve existing jobs. New platform code must build in every job where its platform is built.

## 6. Decisions

These are my calls unless the user said otherwise (§1).

- **Staging.** Layer 4 ships in eight sub-plans, each usable on its own, ordered by dependency:
  - **4a — Gestures:** the recogniser framework and its arbitration with existing routing (scroll, fling, drag and drop, touch controls, world UI), the per-finger double tap, overscroll bounce and stretch, and haptics through a backend hook (stubbed until 4d supplies real haptics).
  - **4b — Long press and touch selection:** context menus on long press; word selection, handles, magnifier-free caret drag and the edit bar in `TextField`, `TextEdit` and the code editor.
  - **4c — Keyboard, safe areas and system settings:** keyboard avoidance, per-widget safe-area bleed, system text size, following dark or light, and reduced motion.
  - **4d — The platform module and phone housekeeping:** the new native module with real haptics, idle display pacing, `LowMemory` trimming, surviving Android activity re-creation, the system file pickers and app storage.
  - **4e — Accessibility core plus Android and iOS bridges:** the tree, roles and actions on every built-in widget, the custom-widget API, virtualised views, live regions, TalkBack and VoiceOver.
  - **4f — Desktop accessibility bridges:** Windows UI Automation, macOS NSAccessibility and Linux AT-SPI.
  - **4g — Packaging tooling:** icons, versions, orientations, permissions, signing, and the store targets for Android and iOS (plus desktop icons), built on CI with throwaway keys.
  - **4h — Examples and guides** (goal 12).
- **A new platform module.** Native platform code goes in a new module, for example `wb::native` (the name is the builder's call), beside `wb::sdl3` and `wb::vulkan`.
  - It takes native handles, not SDL objects: `HWND`, `NSView`/`UIView`, the Android activity or `jobject`, and the X11 window or Wayland surface. That way an embedded host with its own windowing uses it too.
  - `wb::sdl3::App` wires it in automatically. An embedded host attaches it with one call per window.
  - The core sees only abstract interfaces: an accessibility bridge, haptics, system settings and a file picker. A host without the module simply has none of these, and nothing breaks.
- **One accessibility tree, built lazily.**
  - Widgets describe themselves through virtual properties: role, name, description, value and range, states, and actions. A tree is built and kept up to date only while a bridge reports an active screen reader. With none active, the cost is zero: no tree, no allocation, no per-frame work.
  - Changes are pushed to the bridge as batched events at the end of a frame.
  - Actions from the screen reader (activate, increment, decrement, scroll, set text, set selection, focus) are routed through WidgetBox's normal input and command paths. Behaviour is identical to the same action done by hand, including `DispatchGuard` safety when an action destroys its widget.
  - The existing `accessibleName()` and the accessibility labels that some widgets already have (button prompts, colour picker swatches) become part of this model.
- **Virtualised views** expose their row and column counts and create accessibility nodes only for the rows the screen reader asks for, plus the visible rows. Scrolling to a requested row works through the existing `scrollIntoView` paths.
- **Gesture arbitration.**
  - Recognisers attach to widgets. Each touch sequence is offered to the recognisers on the path under the first finger, innermost first.
  - A recogniser can require another to fail before it wins. Double tap delays single tap only when both are attached.
  - Once one wins, the others are cancelled and the widgets that saw the early events get a `Cancel`, as Layer 1 already does for pointer cancels.
  - `ScrollArea` panning, the fling, drag and drop and the touch controls join this system as built-in recognisers rather than competing with it, keeping their current behaviour where nothing else is attached.
- **Platform behaviour defaults** come from the platform backend at startup and can be overridden in the theme or in code: the long-press delay, double-tap interval and slop, overscroll style, selection-handle placement, and the haptics setting. Desktop touchscreens get defaults that match their platform.
- **Text size and the existing scales.** The system text-size factor joins `ScalePreset::fontScale` (3e) as a separate multiplier, with a per-context cap and an opt-out. Layout already reflows on scale changes. Fixed-size boxes that cannot grow get a documented truncation or wrap rule rather than overflowing.
- **Following dark or light.** The app registers a dark and a light theme, or a `ThemeFile` pair. The context switches when the system setting changes, with the existing theme-change path and an optional transition. Apps that ignore the system keep today's behaviour by default.
- **Idle pacing.**
  - The App already redraws only on demand. Layer 4 makes sure nothing keeps it awake: animations, timers, blinking carets and flings end cleanly.
  - On iOS, the display link is paused while idle. On Android, frames are only requested when needed.
  - A test counts frames over an idle period.
- **Activity re-creation** is handled by letting SDL re-create the activity where supported, or by an equivalent the builder finds works on SDL 3.4. The `Context`, its widgets and its state survive, and only the window and surface are rebound. The builder verifies this on the test emulator with a forced re-creation (for example a display-size or density change).
- **Packaging defaults.**
  - Without signing settings, the store targets produce debug-signed (Android) or unsigned or ad-hoc (iOS) artifacts, so they build anywhere.
  - Signing secrets are read from the environment or a local properties file, never from `CMakeLists.txt`, and are never logged.
  - CI generates throwaway keys per run.
- **iOS signing on CI (user, 2026-11-29: no Apple developer account for now).**
  - CI builds an unsigned `.xcarchive` and an unsigned `.ipa`, packaged from the archive, and checks their contents: icons, plist fields and the app binary.
  - Real signing is supported by the tooling when a team, certificate and profile are given. It is verified by hand per release until an account exists.
  - Adding the account later must need only CI secrets, not a design change.
- **Android packaging direction (my call).**
  - `wb_add_app` generates a Gradle project per app from a template in WidgetBox. A CMake target runs Gradle for it, and that Gradle build still drives the native build through `externalNativeBuild`.
  - This works for an outside project that pulls WidgetBox in with FetchContent. The repository's own apps and the CI `android` job move to it.
  - Existing copies of `platform/android` with a hand-written `wbApps` map keep working. They are documented as the old way and are not broken.
  - My reason: goal 11 says nobody hand-edits Gradle, and only generation from `wb_add_app` gives that to outside projects.
- **System text size defaults (my call).** It is on by default on phones. On desktop it is off by default, opted into per context. Desktop apps and the editor kit therefore look the same until they choose otherwise (anti-goal: desktop behaviour and the editor kit's look).
- **Games and screen readers (my call).**
  - HUD and world-UI widgets are exposed like any other.
  - Values that change every frame (bars, counters, timers) are read on demand by the bridge. They are pushed as change events at most every 0.5 s per node.
  - A game can mark a subtree as hidden from screen readers, for example decorative damage numbers.
  - World-UI panels map their geometry through the same projection used for pointer injection (3f).
  - The 3g HUD budget (1 ms of CPU per frame, no steady-state allocation) is also measured with a screen reader active, using a bridge test double.
- **CI cost (user, 2026-11-29: take the recommendation).**
  - Cheap new checks go into the existing twelve jobs: the headless tree tests, the Windows UI Automation client test, the Linux AT-SPI check on a private D-Bus session, and the generated-icon and manifest checks.
  - Expensive ones run nightly or on manual dispatch, not on every push: the store builds (signed `.aab`, unsigned `.xcarchive` and `.ipa`), the idle-frame and activity re-creation tests on the emulator, and the macOS and iOS accessibility checks where a runner allows them.
  - A push should cost about what it costs today, roughly £3.
  - GitHub's macOS runners do not grant the Accessibility permission, so the macOS AX check may stay manual per release.
- **Testing accessibility.**
  - The tree, its events and the action routing are tested headlessly in the core for every built-in widget.
  - Each bridge has an automated check where CI can run one:
    - Android: `uiautomator` or an instrumentation test on the test emulator.
    - Windows: a UI Automation client test on the Windows runner.
    - Linux: an AT-SPI client against a private D-Bus session.
    - macOS and iOS: the AX and XCUITest APIs, where the runners allow it.
  - Where a runner cannot, the guide records a manual per-release check with the real screen reader.

## 7. Prior work this must respect

- **Layer 1:**
  - lifetime rules: DispatchGuard, deferred removal, ScopedConnection, and timers cancelled with their owner;
  - pointer cancel semantics and touch basics;
  - the safe insets: `safeInsets()`, `respectSafeArea`, `contentRect`;
  - the IME caret rectangle and inline composition;
  - lifecycle handling: suspend, resume, device and surface loss, and the counted lifecycle events;
  - `userScale`;
  - `sdl3::readFile`.
- **Layer 2:**
  - `ScrollArea` panning and the kinetic fling (2b-1: `kFlingMinSpeed`, the decay);
  - context menus through `Widget::setContextMenu`;
  - `TextField`, `TextEdit` and the code editor's selection model;
  - `FileSystem::showSystemPicker`;
  - virtualised list, table and tree views.
- **Layer 3:**
  - the animation engine and the frame clock (3a);
  - scale presets and `fontScale` (3e);
  - the touch controls and the input families (3e);
  - world-UI pointer injection (3f);
  - the game example (3g);
  - `wb_add_app` with `BUNDLE_ID`, `DISPLAY_NAME`, `VERSION` and `ASSETS` (3g extended it, and 4g extends it again without breaking existing calls).
- Open follow-ups this layer closes (see `docs/superpowers/notes/2026-10-21-layer1a-followups.md`):
  - touch long-press context menus and selection;
  - overscroll;
  - the per-finger double tap;
  - keyboard avoidance;
  - per-widget insets;
  - `LowMemory` trimming;
  - idle pacing;
  - activity re-creation;
  - the system picker and app storage;
  - icon, signing and store packaging.

## 8. Quality bar

The overall design's bar, plus:
- **Behaviour tests with an injected clock** for every recogniser and every arbitration rule:
  - a scroll versus a long press;
  - a pinch versus a scroll;
  - a double tap versus a tap;
  - a gesture inside a `ScrollArea` inside a touch-controls layer;
  - a second finger cancelling;
  - a destroyed widget mid-gesture.
- **Accessibility:**
  - every built-in widget has a test of its role, name, value, states and actions;
  - a test walks each example app's tree and fails on any focusable or interactive node with no name or role;
  - zero allocation and zero per-frame work with no screen reader active, measured as in 3g;
  - each bridge has the automated checks of §6 where CI allows, and a manual per-release checklist otherwise.
- **Keyboard avoidance and text size** have snapshot and layout tests at several keyboard heights and text-size factors, for the examples' screens.
- **An idle test:** a still app on the Android test emulator draws no frames over a counted idle period, and redraws on input.
- **Packaging:** the nightly or dispatched CI builds a signed `.aab` (throwaway key) and an unsigned `.xcarchive` and `.ipa`, and checks the generated icon sizes and manifest or plist fields (§6).
- Everything is checked under the address, undefined-behaviour and thread checkers, as in Layers 2 and 3. Main CI stays green on all jobs.

## 9. Left to the builder

- Exact class names, the recogniser API shape and the accessibility property API, consistent with Layer 1–3 naming.
- The platform module's name and internal structure, and how each bridge maps WidgetBox roles onto the platform's roles. Unmapped cases are documented.
- The default timing values and physics per platform (long-press delay, bounce curve, stretch shader or deformation), within the "follow the platform" rule.
- How the edit bar and handles are drawn and themed. They must be restyleable through the theme like other widgets.
- How the icon generator resizes: quality filtering, with the adaptive icon foreground and background from one source or two.
- Whether D-Bus is reached through runtime-loaded `libdbus` or `sd-bus`, within §5.
- How activity re-creation is achieved on SDL 3.4, within §6.
