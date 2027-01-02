# WidgetBox on phones (Android and iOS)

This guide covers building and running a WidgetBox app on Android and iOS: the entry point, the build, the app lifecycle, GPU device loss, safe areas, Back and the on-screen keyboard. The working examples are the hello world (`examples/hello_world/main.cpp`) and the smoke app the device tests drive (`tests/mobile/smoke_app.cpp`). The headers are the reference: `widgetbox/app.hpp` (App, `Lifecycle`), `widgetbox/sdl3.hpp` (Renderer, Platform) and `widgetbox/context.hpp` (Window).

Requirements:

- **Android:** an Android SDK with NDK `30.0.16248370` (r30, the only NDK verified), platform `android-36` and build-tools `36.0.0`, JDK 17, Ninja, CMake 3.28 or later on `PATH` (for `fetchSdl`), and CMake 3.30 or later as `cmake.dir` (for the native build). The app targets SDK 36 and Android 8.0 (API 26) and later, on devices with Vulkan 1.0.3.
- **iOS:** macOS with Xcode (CI uses the `macos-26` runner's Xcode) and CMake 3.30 or later. The app targets iOS 15.0 and later, on iPhone and iPad.

Android is verified on an API 33 emulator. iOS is built and run only by CI, which runs the apps headless (no renderer) because the runner's simulator has no GPU that SDL_GPU Metal accepts; Metal rendering on iOS is not verified by CI; the manual checklist (section 10) has not been run yet.

## 1. Entry point

Write an ordinary `int main(int argc, char* argv[])` and include `<widgetbox/main.hpp>` in that one source file:

```cpp
#include <widgetbox/app.hpp>
#include <widgetbox/main.hpp>  // SDL's entry point on Android and iOS; WinMain on Windows
#include <widgetbox/widgets.hpp>

int main(int, char**) {
    wb::App app{"My App"};
    app.window().root().add<wb::Button>("Tap me").onClick([] { /* ... */ });
    return app.run();
}
```

`main.hpp` only includes `<SDL3/SDL_main.h>`. On Android it turns `main` into the `SDL_main` that SDL's Java activity calls on its own thread; on iOS SDL renames it and runs it from `UIApplicationMain` (`SDL_RunApp`). On Windows it supplies the `WinMain` that `wb_add_app`'s GUI-subsystem executable starts from, so leaving it out is a link error there (MSVC: LNK2019 unresolved external symbol `WinMain`; MinGW: undefined reference to `WinMain`); see [packaging](packaging.md), section 5. On Linux and macOS the same `main` stays the entry point. Include it in exactly one source file, and give `main` the `(int, char**)` parameters: SDL renames it to `SDL_main(int, char**)`.

**Why not SDL's main callbacks** (`SDL_MAIN_USE_CALLBACKS`)? They were considered and not used:

- `SDL_AppEvent` takes every event away from the App's own drain, so the App would need a second, SDL-typed event entry point.
- On iOS the callbacks are driven by a display link that must not block, so the App's redraw-on-demand loop (an idle app sleeps in `SDL_WaitEventTimeout`) and its timer wake-ups would be lost.
- The existing blocking loop runs unchanged under a classic `main` on both platforms.

`App::iterate(false)` stays public, so a later layer can add a callbacks entry without changing App.

Phones have one OS window. `app.supportsMultipleWindows()` is false there, and detached windows float inside the main window. `app.mobile()` is true on Android and iOS. The hello world uses both to leave out "New window" and "Quit".

## 2. `wb_add_app` and the Gradle and Xcode projects

Build the app with `wb_add_app` instead of `add_executable`. It comes with WidgetBox's CMake (in-tree, or from `find_package(WidgetBox COMPONENTS sdl3)`):

```cmake
wb_add_app(my_app SOURCES main.cpp BUNDLE_ID com.example.myapp DISPLAY_NAME "My App" VERSION 1.2.0)
```

- **Desktop:** an executable.
- **Android:** a shared library `libmy_app.so`, linked with `-Wl,--no-undefined`, with SDL3 linked statically into it (the app has one `.so`).
- **iOS:** an app bundle with an `Info.plist` generated from `platform/ios/Info.plist.in` (all orientations unless `ORIENTATIONS` says otherwise, `UILaunchScreen`, Metal required) and, with `ICON`, an asset catalog app icon. It is unsigned for the simulator. For a device, pass `IOS_TEAM <team id>` (or configure with `-DWIDGETBOX_IOS_TEAM=<team id>`), plus `IOS_PROFILE <name>` for manual App Store signing. With the Xcode generator each app also gets `<app>_xcarchive` and `<app>_ipa`, which write `<build>/packages/<app>.xcarchive` and `<app>.ipa` (exported for the App Store with a team, an unsigned zip without one). The packaging guide (`docs/guides/packaging.md`) covers icons, signing and the store builds.
- `ASSETS <dir>`: the files under `<dir>` are reachable by relative path through `wb::sdl3::readFile` and `App::loadTheme`. On the desktop the whole directory is copied next to the executable by the target `<t>_assets`, which the app depends on and which runs again whenever a file under `<dir>` changes (an added or removed file is seen too: the file list is re-globbed at build time), and by a POST_BUILD step on each relink. Apps built into one output directory share that directory, so two of them with a same-named asset overwrite each other's copy (the last copy wins): give each app's assets distinct names or a subdirectory of their own. There is no install rule; an installed app's assets are yours to install beside it. `readFile` tries the working directory first and, for a relative path it does not find there, then the executable's directory (`SDL_GetBasePath`). On Android and iOS a relative path that SDL does not know as a file is tried as an APK asset or a bundle resource, so one `readFile("game_ui.wbtheme")` works on every platform. On iOS they are bundle resources keeping their relative paths. On Android they are APK assets: the generated Gradle project takes them from `ASSETS`, and a copied `platform/android` declares them in its `wbApps` map (the old way, below). A missing `<dir>` is a configure error.
- `BUNDLE_ID` must be valid both as an iOS bundle id and as an Android package (dot-separated parts, each a letter followed by letters and digits, no Java keywords). Without it the app is `org.widgetbox.<name>`, with a warning, for desktop, simulator and Android debug builds only (an iOS device build needs a team, which needs a `BUNDLE_ID`): signing and the store targets need your own `BUNDLE_ID` ([packaging](packaging.md), section 1). See `cmake/WidgetBoxApp.cmake` for every rule.

**Android: the generated project.** A desktop (host) configure of a project that includes WidgetBox's source tree (`add_subdirectory` or FetchContent) writes each app's Gradle project in `<build>/wb-android/<app>` and adds the targets `<app>_apk_debug`, `<app>_apk` and `<app>_aab`, which write `<build>/packages/<app>-debug.apk`, `<app>.apk` and `<app>.aab`:

```sh
cmake -S . -B build -G Ninja
cmake --build build --target widgetbox_hello_world_apk_debug
```

The project takes the app's id, label, version, build number, orientations, permissions, icon, soft-input mode, signing key and `ASSETS` from the `wb_add_app` call, so there is nothing to copy or edit. The repository's own apps (the hello world, the smoke apps and the game UI) and the `android` CI job use it. It needs the SDK, NDK, JDK 17 and CMake listed above (`WIDGETBOX_ANDROID_SDK` names the SDK). A `find_package(WidgetBox)` consumer has no Android targets, because an Android build needs WidgetBox's sources. Signing, icons, `WIDGETBOX_ANDROID_CMAKE_ARGS` and the rest are in the packaging guide (`docs/guides/packaging.md`), section 3.

**Android: the old way (a copied `platform/android`).** Before the generated projects, an app copied `platform/android` and edited its `wbApps` map. That project still builds, and the rest of this section describes it. `platform/android` is the Gradle project for the in-tree apps. It uses the Android Gradle Plugin 9.4.1 and the pinned Gradle 9.8.1 wrapper.

- `app/build.gradle` builds the repository's `CMakeLists.txt` through `externalNativeBuild`.
- One APK is built per run, chosen with `-Pwb.app=widgetbox_hello_world` (the default), `-Pwb.app=widgetbox_mobile_smoke` or `-Pwb.app=widgetbox_game_ui`.
- `-Pwb.abis=` sets the ABIs (default `arm64-v8a,x86_64`).
- `-Pwb.cmakeVersion=` must equal the version of the CMake that `cmake.dir` points at (default `4.4.4`).
- The activity is `org.widgetbox.app.WidgetBoxActivity`, a small subclass of SDL's `SDLActivity` that loads the library named by the `wb_main_library` string resource.
- In a debug build only, the intent extra `wb_args` (whitespace-separated) becomes `main`'s `argv` after the program name. The smoke script passes its flags this way. The activity is exported, because it is the launcher activity, so any app on the device could start it with extras. A release build therefore ignores `wb_args` (`BuildConfig.DEBUG`), and `main` gets no arguments.
- SDL's Java glue is not vendored. The Gradle task `fetchSdl` runs `cmake -P tools/mobile/fetch_sdl.cmake` before every build. It downloads the pinned SDL 3.4.22 tarball, checks its SHA256, and extracts it into `app/build/sdl/SDL3`. The CMake build takes SDL's C code from that same tree (`FETCHCONTENT_SOURCE_DIR_WIDGETBOX_SDL3`), so the C and Java halves always match. `SDLActivity` refuses a mismatch at run time. **`fetchSdl` runs the `cmake` on your `PATH`, which must be CMake 3.28 or later.** This is separate from `cmake.dir`, which runs the native build and must be CMake 3.30 or later.

**Your own Android app, the old way.** (A new app should use the generated project above.) On Android, WidgetBox must be added to your build as source (`add_subdirectory`, or FetchContent of the WidgetBox repository), not through `find_package`: the app's SDL C code must be built from the same fetched tree as SDL's Java glue, which only the source build can be pointed at. Then copy `platform/android` (including `app/src/main/java/org/widgetbox/app/WidgetBoxActivity.java`, the manifest and the resources) and edit `app/build.gradle`:

1. `wbApps`: your target, application id and label, and the `wb.app` default. For an app with `ASSETS`, add the same directory as `assets: '<dir>'` (relative to `repoRoot`, or absolute): Gradle merges assets before the native build runs, so CMake cannot feed it. The entry's `assets` directory becomes `sourceSets.main.assets.srcDirs` (`platform/android/app/build.gradle`), which puts its files at the APK's asset root, where `readFile` finds them by relative path. The `wbApps` map is the source of truth on Android; CMake only records the directory in the target property `WB_APP_ASSETS`. The game UI example is the model: its entry is `widgetbox_game_ui: [id: 'org.widgetbox.gameui', ..., assets: 'examples/game_ui/assets']`, and its `ASSETS` directory holds the theme and the compiled scene shaders.
2. `repoRoot`: the WidgetBox source tree (for example a submodule at `third_party/WidgetBox`), not `../..`. `fetchSdl` runs `<repoRoot>/tools/mobile/fetch_sdl.cmake`, which reads the SDL pin from `<repoRoot>/cmake/WidgetBoxSDL3Pin.cmake`; neither file exists in your repository.
3. `externalNativeBuild.cmake.path`: your `CMakeLists.txt`, which adds WidgetBox as source and calls `wb_add_app`.
4. The CMake arguments: keep `-DANDROID_STL=c++_static`, `-DCMAKE_DISABLE_FIND_PACKAGE_SDL3=ON` and `-DFETCHCONTENT_SOURCE_DIR_WIDGETBOX_SDL3=${sdlDir}`. Drop WidgetBox's own build options (`WIDGETBOX_BUILD_TESTS`, `WIDGETBOX_BUILD_MOBILE_SMOKE`, `WIDGETBOX_INSTALL`); they default to OFF when WidgetBox is not the top-level project.
5. `local.properties` (`sdk.dir`, `cmake.dir`) and `-Pwb.cmakeVersion`, as below.

`platform/android/local.properties` is git-ignored. It holds `sdk.dir` (the SDK) and `cmake.dir` (the directory that contains `bin/cmake`). Build an APK with:

```sh
platform/android/gradlew -p platform/android assembleDebug \
  -Pwb.app=widgetbox_hello_world -Pwb.abis=x86_64 -Pwb.cmakeVersion=4.4.4
```

The APK is `platform/android/app/build/outputs/apk/debug/app-debug.apk`. `cmake -DJOB=android -DSKIP_DEVICE=ON -P tools/ci/run.cmake` does all of this for the hello world, the smoke app, the Vulkan smoke app and the game UI example, as CI does. It writes `local.properties` when it is missing and copies the APKs to `build-ci-android/<app>.apk`.

**iOS (Xcode).** CMake's Xcode generator produces the project:

```sh
cmake -S . -B build-ios -G Xcode -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT=iphonesimulator \
  -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=15.0 \
  -DWIDGETBOX_BUILD_TESTS=OFF -DWIDGETBOX_INSTALL=OFF
cmake --build build-ios --config Debug --target widgetbox_hello_world -- -sdk iphonesimulator
```

The bundle lands at `build-ios/**/Debug-iphonesimulator/widgetbox_hello_world.app`. Open `build-ios/WidgetBox.xcodeproj` in Xcode to run it on a device, which needs `WIDGETBOX_IOS_TEAM`.

## 3. Lifecycle

A phone app is backgrounded, resumed and sometimes killed at the OS's discretion. SDL reports this through six lifecycle events, and `wb::App` handles them itself. SDL delivers them only to event watches, never to `SDL_PollEvent`, so the App handles them in its event watch, exactly once each:

| Event | What the App does |
|---|---|
| `DidEnterBackground` | `Context::suspend()`, pauses the renderer (no command buffer is acquired, recorded or submitted) and waits for the GPU to go idle, all before the watch returns. iOS kills an app that submits GPU work after this. |
| `WillEnterForeground` | Unpauses the renderer, then `Context::resume()`, which re-creates any textures that were evicted. |
| `DidEnterForeground` | Requests a redraw. |
| `Terminating` | `quit(0)`. |
| `LowMemory` | `Context::trimMemory()`, logged as `wb::App: low memory, freed ...`; `lastTrim()` holds the report. Rendering stays allowed. |
| `WillEnterBackground` (iOS: Control Centre, an incoming call) | Nothing: rendering stays allowed. |

Then your handler runs:

```cpp
app.setLifecycleHandler([&](wb::Lifecycle e) {
    if (e == wb::Lifecycle::DidEnterBackground)
        saveState();  // synchronously: the process may be killed at any time from now on
});
```

The rules:

- **Save your state in the lifecycle handler, on `DidEnterBackground`.** After that the OS may kill the process without another event. `Terminating` is not guaranteed to arrive. On Android the activity can also be destroyed and the app ended for configuration changes (below).
- The lifecycle handler (`setLifecycleHandler`, one per App: a second call replaces the first) runs on the UI thread. On the synchronous path (the event arrives while the App is idle on its UI thread, as on devices) it runs inside SDL's event watch, holding SDL's watch lock. That includes a deferred event: when a later UI-thread event arrives while the App is idle, the deferred ones are applied first, inside the watch. Only an event drained by `iterate()` runs from the loop. **In any case it must not block on a thread that calls `context().post()` or pushes SDL events.** That thread waits for the watch lock, so the two threads deadlock. Save synchronously, or hand the work off without waiting for it. For the same reason do not run `iterate()`, pump SDL events or call SDL's gamepad functions (`Context::rumble` too) in the handler: they take SDL's gamepad lock, and on Android gamepad input comes on another thread, which holds that lock while it waits for the watch lock.
- While suspended (`App::suspended()`), no frame is rendered or counted (`frameCount()`), the update handler (`setUpdateHandler`) is not called and that time is not in its next `dt`, and device-loss recovery waits for the foreground.
- `LowMemory` trims before your handler runs: `Context::trimMemory()` frees the text layouts, the glyph pages no window draws, the CPU copies of textures that have a reloader and the renderer's offscreen layer textures, and requests a redraw (unless suspended). `App::lastTrim()` returns what it freed. The next frame looks the same; it lays out text and renders its layers again.
- An event raised while the App is busy, or on another thread, is applied at the end of that `iterate()` or at the start of the next one. Only `DidEnterBackground` acts at once: it pauses the renderer before it is deferred, and on the UI thread (where phones raise it) the App also waits for the GPU before SDL's watch returns, unless a frame is being drawn (next point). App never calls the Context from another thread.
- **On phones, do not run the App's loop, or pump SDL events, from a scene's callback** (`prepare`, `record`, `deviceLost`), for instance as a loading loop. A background event that comes in there finds the frame around it open:
  - On iOS the watch returns while the GPU is not idle, and the frame is then submitted in the background. The system may end the app for that.
  - On Android SDL's pump stops inside the callback until the app is back. The frame stays open meanwhile, and on Vulkan the surfaces are not let go of.
  - The renderer is paused at once, but the event itself waits until the outer frame is over. So a callback that loops until `App::suspended()` never ends.

  Load on another thread instead, or a little in each call of the update handler (without pumping SDL events there, see the next point), and let the scene draw what is there.
- **On Android, do not pump SDL events in an update or event handler either** (`SDL_PumpEvents`, `SDL_PollEvent`, `SDL_WaitEvent`). When the app goes to the background in there, the GPU is idle, but SDL's pump stops inside your handler until the app is back. Until then your lifecycle handler has not run for `DidEnterBackground`, so state that it saves is lost if the system ends the process, and on Vulkan the surfaces are not let go of. (An `iterate()` in there applies the event at once.)
- Events are applied in the order they were raised. An event that arrives on the UI thread while the App is idle first applies any deferred ones.

**Android: configuration changes re-lay out the running activity.** The manifest's `configChanges` lists SDL's list (orientation, screen size, keyboard, locale, UI mode and others) plus `density`, `touchscreen`, `colorMode` and `assetsPaths` (resource overlays and the wallpaper's theme colours, which a freshly booted device applies about 25 s after boot). So a rotation, a display-size change, a fold, an overlay or a theme-colour change re-lays out the activity instead of re-creating it. `assetsPaths` needs compileSdk 36, which the generated project uses; older devices ignore it. Not listed: `mcc` and `mnc`, for which Android never re-creates the activity from targetSdk 26 (it handles a SIM change itself), and `resourcesUnused`; so in practice only `resourcesUnused` and a call of `Activity.recreate()` re-create it. To list more, use `wb_add_app(... ANDROID_CONFIG_CHANGES <name>...)`; the names are appended to WidgetBox's list, and an unknown or repeated name stops the configure ([Packaging](packaging.md)).

**The UI scale follows the display's density.** SDL 3.4.22 reads the display's density only at startup. The native module reports the density (`densityDpi / 160`, as SDL computes it) at start and on every configuration change, and `wb::App` makes it every window's display scale (`sdl3::Platform::setDisplayScaleOverride`). After a display-size change the layout, the text and the touch sizes follow at once, open dialogs and popups included. An embedded host passes `native::Platform::displayDensity()` to its backend after `poll()` (see `widgetbox/native.hpp`); with `widgetbox::sdl3`, `sdl3::NativeLink::poll()` does it (section 17).

**Android: activity re-creation keeps the app running.** Android can still re-create the activity: for a change that is not listed, or when something calls `Activity.recreate()`. SDL 3.4.22 alone would end the app (its `onDestroy` sends `SDL_EVENT_QUIT`, and the new `onCreate` calls `System.exit(0)`). With `wb::App` and `WidgetBoxActivity` the process, `main`, the `Context`, the widgets and their state all survive, however many re-creations come and however close together:

1. `wb::App` sets `SDL_HINT_ANDROID_ALLOW_RECREATE_ACTIVITY`, so the new `onCreate` does not exit.
2. The old activity's `onPause` (before SDL's) wakes the App's thread and waits, at most 2.5 s, until it is parked in the native module's `poll()`, outside SDL's event pump. The new `onCreate` replaces SDL's lifecycle semaphore, and a thread waiting on the old one would never wake. When SDL has not resumed the activity (it was re-created again before it got its surface, so the App waits in SDL's pause), `onPause` first sends SDL a resume, which wakes it; it parks before it draws. An activity that was already paused or stopped (HOME, a dialog, multi-window) is re-created without an `onPause`: then `onDestroy` parks the App instead, with the same resume first. The park belongs to the process, not to one attachment of the native module, so a re-creation that comes while the App is still re-attaching for the previous one parks it all the same.
3. `onDestroy` skips SDL's quit and removes what SDL registered for the old activity and would only undo by ending the process (its clipboard listener and the surface's sensor listener), so the destroyed activity is freed. SDL's clipboard listener sits on the application's `ClipboardManager` (`WidgetBoxActivity.getSystemService` answers `CLIPBOARD_SERVICE` with it): a manager made for an activity registers its own binder stub with the system, which can hold that activity for as long as the app runs even after the listener is gone. One exception, and its cost: SDL 3.4.22 runs your `main` inside `SDLActivity.main()`, an instance method it calls on the **first** activity on its thread, so that frame keeps the first activity (its views and resources, a few hundred KB) alive for the life of the process after it is re-created. Later activities are freed, so the cost does not grow with more re-creations. The new `onCreate` keeps SDL's thread (so SDL resumes this `main` instead of starting a second one), queues a pause for the new activity, and releases the App.
4. The App replaces its activity reference and re-attaches the native module, so the keyboard, settings and haptics listeners move to the new activity. It logs `wb::App: activity re-created`. The SDL window keeps its id. At its first frame on the new surface, `sdl3::Renderer` claims the window for the GPU device again (SDL_GPU would keep re-creating the swapchain on the old, abandoned surface). The App on Vulkan makes a new surface and swapchain there too.
5. The App then sees the change as HOME and back: `WillEnterBackground`, `DidEnterBackground`, then, once the new surface is ready, `WillEnterForeground` and `DidEnterForeground`. (Re-created from the background, it may first see a short `WillEnterForeground`/`DidEnterForeground` from that resume, and draws no frame in it.) When a resume reaches SDL's lifecycle queue before the App's next event pump after its release (the new surface's, or the next re-creation's in its `onPause`), it cancels the queued pause there and SDL sends neither pair; the App then applies the four events itself (logging `wb::App: the re-creation's pause was cancelled`), so the handler sees the same sequence in either order. When a second re-creation comes before that pump, only one pair follows, for the second. The smoke forces that order with the debug-only intent extra `wb_release_late_ms`, which holds the release until SDL has resumed the new activity.

If the App cannot be parked (it did not reach `poll()` in 2.5 s, or no native module is attached), the re-creation ends the app as SDL alone would: SDL's quit runs, and the new activity ends the process. Likewise, a new activity in a process whose SDL `main` already ran (it returned, and the process was kept cached) ends that process instead of starting a second `main`; the next start gets a fresh process. Both are SDL 3.4.22's own behaviour without the hint. `src/sdl3/app.cpp` asserts SDL 3.4.22: the scheme relies on its internals (listed there and in `WidgetBoxActivity`), so a new SDL version needs the extended Android smoke's re-creation step run again.

Limits:

- SDL's audio: the new `onCreate` replaces SDL's audio-device callback object, while the one registered for an open audio device stays registered. Hotplug still reports, but closing audio later unregisters the new object, not the old one. WidgetBox opens no audio. SDL's HID manager is released by the old `onDestroy` and acquired again by the new `onCreate`.
- `SDL_HINT_ANDROID_ALLOW_RECREATE_ACTIVITY` is set by `wb::App` and by `sdl3::NativeLink` (section 17; unless the host set it already: a host that sets `"0"` opts out of surviving re-creations), and `WidgetBoxActivity` keeps the host only when it is set. An embedded host without the link gets SDL's behaviour: the re-creation quits and ends the app. With the link it polls in its loop (in the background too), and when `poll()` reports `reattached` it draws no frame in that iteration, then re-applies what the new activity starts without and claims again any GPU window it claimed itself.

**Embedded hosts on phones** (your own loop, a borrowing `sdl3::Renderer`) do not get this from `wb::App`. `Platform`'s own watch only records the event and wakes the loop, and the deferred apply comes too late for iOS. Add your own watch with `SDL_AddEventWatch`:

- For `SDL_EVENT_DID_ENTER_BACKGROUND` on the thread that owns the Context and the device: call `ctx.suspend()`, stop acquiring command buffers, and call `SDL_WaitForGPUIdle(device)` before returning.
- For `SDL_EVENT_WILL_ENTER_FOREGROUND`: call `ctx.resume()`.
- From any other thread: record the event and wake the UI thread. Never call the Context there.

See "Lifecycle on phones" in `widgetbox/sdl3.hpp`.

**Vulkan hosts** (your own loop on `wb::vulkan` with a `Presenter`; `wb::App` on Vulkan does this itself) follow the same watch rule, and the steps are these:

- Entering the background: `presenter.setPaused(true)`, `ctx.suspend()`, `presenter.surfaceLost()` (it waits for its frames and destroys the swapchain), then `device.destroySurface(device.surface())`.
- Returning: `presenter.setSurface(device.createSurface())`, `presenter.setPaused(false)`, then `ctx.resume()`.

Textures, pipelines and the device survive; only the swapchain is rebuilt, and rotation is a `presenter.resize`. Android destroys the surface in its `surfaceDestroyed` callback, which under SDL3 does not wait for your watch. So a present just before the pause arrives may return `Presenter::Status::SurfaceLost`. That is expected: the Presenter skips until `setSurface`, and you keep following the steps above. See [The Vulkan renderer](vulkan.md), section 11.

**The cost of a rotation on Android.** A phone's panel keeps its natural orientation, mostly portrait. For an app in landscape somebody has to turn the picture: the system's compositor, in every frame, or the app, by drawing it turned (pre-rotation).

- **SDL's renderer leaves it to the compositor.** SDL 3.4.22 fixes the rotation itself: on Android it makes every swapchain with an IDENTITY `preTransform`, and offers no way to change that.
- **Vulkan avoids it.** `wb::App` on Vulkan and a `Presenter` of your own make a turned swapchain and draw into it turned. A scene, input and layout stay upright. `AppRendererOptions::preRotate` or `PresenterCreateInfo::preRotate` turns it off ([Vulkan guide](vulkan.md), section 9).
- **A Vulkan host with its own swapchain** asks for the surface's `currentTransform` as `preTransform`, makes the images with width and height exchanged after a quarter turn, turns its own scene, and passes the same value as `DrawTarget::transform`, so the UI is drawn turned too ([Vulkan guide](vulkan.md), section 3).

So a landscape game that needs the time on a phone runs on Vulkan. How much it saves has not been measured: no phone has run this yet (section 10).

## 4. GPU device loss

SDL_GPU reports no device loss. A lost Vulkan surface is re-created by SDL_GPU itself and is not a device loss. So WidgetBox detects a loss by counting failed frames.

**With `wb::App`** (an owning renderer):

- After 3 consecutive frames fail to acquire or submit a command buffer, the App calls `Context::deviceLost()`, then `Renderer::recreateDevice()`.
- On success it calls `Context::resume()`, which re-creates every texture, the font atlas included, and then calls the lifecycle handler with `Lifecycle::DeviceReset`.
- A scene that throws in every frame does not stop this: its exception leaves `iterate()`, and the device is made again all the same.
- A failed attempt is retried 1 s later, also while the UI is idle. After 5 attempts, `iterate()` throws `std::runtime_error("wb::App: the GPU device was lost and could not be re-created: ...")`.
- External textures (`setExternalTexture`) were created on the destroyed device. On `DeviceReset`, drop the old handles (never `SDL_ReleaseGPUTexture` them), create new textures on `renderer()->device()` and bind them again.

**Embedded hosts** own the device, so they detect and handle a loss themselves:

1. `ctx.deviceLost()`.
2. Create a new device and `Renderer::createBorrowing(newDevice)`.
3. `ctx.setRenderer(newRenderer)`.
4. `ctx.resume()`.
5. Destroy the old renderer and device.
6. Re-create and bind your external textures.

See "Device loss" in `widgetbox/sdl3.hpp` and [Embedding WidgetBox in an SDL3 host](embedding-sdl3.md).

`wb::App` on Vulkan does the same with the `Device`, but need not count: it makes the device again in the `iterate()` that finds it lost.

**Vulkan hosts** of your own get the loss from Vulkan itself (`VK_ERROR_DEVICE_LOST`, or `Presenter::Status::DeviceLost`) and recover with `Renderer::recreate`: see [The Vulkan renderer](vulkan.md), section 10.

## 5. Safe areas and orientation

With `targetSdk 36`, Android 15 and later draw the app edge to edge, under the status bar, the navigation bar and the display cutout. iOS does the same around the notch and the home indicator.

- `Window::safeInsets()` is the area to keep content out of, in platform logical units (the same units as `size()`). The SDL platform fills it from `SDL_GetWindowSafeArea` on every size or safe-area change.
- With `respectSafeArea()` (the default) the root is laid out in `contentRect()`, the window inset by `safeInsets / userScale`. The background clear still covers the whole window.
- Call `window.setRespectSafeArea(false)` to lay out under the bars yourself.
- **Bleed.** A header, toolbar or full-width image can keep its content inside the safe area and still paint its background under the notch or the bars: `widget.setSafeAreaBleed({.top = true})` (or `wb::SafeAreaBleed::all()`). Bleed lets the widget's shadow, fill or skin and border (`Widget::backgroundRect()`) reach the window's edge on each side that is on, but only when that side of the widget lies on the `contentRect()` edge (within half a layout unit; while the keyboard lifts the content, `rootRect()`'s); its content, children, hit testing and `bounds()` stay where layout put them. So a header at the top of a full-screen column bleeds up under the status bar, and the same header in the middle of the screen does not. Bleed is read from the current layout at paint time, so a rotation shows on the next paint. It is off by default, and it does nothing when the widget or an ancestor is transformed, or when an ancestor clips its children (a `ScrollArea` or a `Panel` clips its children, so a widget inside one does not bleed: make the root a `Column` or `Row`). `Panel`, `TabBar`, `TableHeader` and a `Dialog`'s scrim draw on `backgroundRect()` and so bleed; other built-ins paint their own box from `bounds()` and do not, so put a bleeding background on a `Panel` behind or around them. While the keyboard lifts the content (section 7), the edge that counts is `Window::rootRect()`'s, the content rect moved up with it, and a bleed only grows the box: a header lifted less than the top inset still reaches the window's top, so no gap opens under the status bar; one lifted past the window's top keeps its own box (nothing is stretched back down); a footer lifted off the bottom still reaches down, behind the keyboard, to the window's bottom.

```cpp
wb::Panel header;                       // a title bar at the top of a full-screen column
header.setSafeAreaBleed({.left = true, .top = true, .right = true});
```

Every orientation is allowed unless `wb_add_app(... ORIENTATIONS ...)` says otherwise, and `app.setOrientation(wb::ScreenOrientation::Landscape)` locks or frees it at run time. On Android the manifest sets no `screenOrientation`, and SDL's `configChanges` keep the activity alive. On iOS the `Info.plist` lists portrait and both landscapes, plus upside-down on iPad. A rotation arrives as a new pixel size and new safe insets, and the App re-lays out the window. Nothing in your code needs to handle it.

`Window::setFullscreen(true)` hides the system bars on Android and the status bar on iOS; `PlatformCapabilities::windowStates` is true on phones for that alone (maximise and minimise do nothing there, and size limits don't apply). The App asks again after an Android activity re-creation, which brings the bars back. See the [windows guide](windows.md).

## 6. Back

On Android the App sets `SDL_HINT_ANDROID_TRAP_BACK_BUTTON=1`, so the system Back (the button or the back gesture) arrives as `Key::Back`. The manifest sets `android:enableOnBackInvokedCallback="false"`. Without it, predictive back on `targetSdk 36` keeps the gesture from ever reaching the app.

- Back is routed like any key: the focused widget and its ancestors see it first.
- A Back that no widget handles emits `Window::backRequested`, and the App calls your Back handler (one per App: a second `setBackHandler` replaces the first):

```cpp
app.setBackHandler([&](wb::Window& from) {  // the window the Back came from
    if (&from == &app.window() && dialogOpen) { closeDialog(); return true; }  // handled: nothing else happens
    return false;                                    // the system action runs
});
```

With no handler, or one that returns false, the App runs the system action (`SDL_SendAndroidBackButton()`). It **finishes the activity or moves the task to the background**:

- If the activity finishes, `SDL_EVENT_QUIT` arrives and `run()` returns.
- If the task moves to the background (Android 12 and later, for the launcher's root activity), the lifecycle events arrive and the App stays alive.

Handle both. iOS has no Back, and on the desktop the system action does nothing.

## 7. Soft keyboard

A widget that takes text returns true from `Widget::acceptsTextInput()`. When focus moves to such a widget, the Context starts the platform's text input (`SDL_StartTextInput`), which shows the on-screen keyboard on a phone. When focus moves to a widget that does not take text, or the widget goes away, the Context stops it again.

- Text arrives as `TextInputEvent`s, possibly a few characters at a time.
- The user can close the keyboard while the field keeps focus (on Android, Back with the keyboard up). A tap on the focused field asks for text input again, which brings the keyboard back. A Back that closes the keyboard is normally taken by the keyboard itself. If one does reach the app, it first closes the topmost open dismissible popup (a Dropdown list, for example), if any, before the focused field sees it; otherwise the focused field sees it first.
- Return false for keys you do not use, so Back still reaches `backRequested`.
- `wb::TextField` is such a widget. It does not consume Back, so Back still reaches `backRequested` when the keyboard is closed.
- **Keyboard kind.** The focused widget's `Widget::textInputOptions()` (a `TextInputOptions`: `kind`, `autocorrect`, `capitalization` and `returnKey`) goes with `PlatformBackend::setTextInput`, and the SDL platform passes it to `SDL_StartTextInputWithProperties`.
  - The kinds are Text, Number, Password, Email, Url, Phone, Search and Name. A `TextField` sets them with `setInputKind`, `setCapitalization` (Default lets the kind decide, then Off, Sentences, Words, Characters) and `setAutocorrect`, and a `TextEdit` with the same calls; the [editing widgets guide](editing-widgets.md#keyboard-kinds-and-enter) has the details. Password wins over the kind: a password `TextField` asks for a password keyboard (no IME, autocorrect or suggestions). A `NumberField` whose minimum is 0 or more asks for a numeric keypad with a decimal point.
  - When focus moves between fields with other options, or a focused field's options change (`setPassword`, `setInputKind`, `setCapitalization`, `setReturnKey`, `NumberField::setRange`), the new options are sent at once. The SDL platform then stops and restarts text input, so the on-screen keyboard is shown again in the new kind (Android reads the kind only when it shows the keyboard).
  - A custom text widget overrides `textInputOptions()`, which must not throw (it runs during focus changes), and calls `refreshTextInput()` when its answer changes.
- **Keyboard kinds on Android.** Email and Name map to SDL's own text-input types. Url, Phone and Search have no SDL type, so the SDL platform sets Android's input type through `SDL_PROP_TEXTINPUT_ANDROID_INPUTTYPE_NUMBER` (elsewhere they are plain text). Once that property is set, SDL ignores its capitalisation and autocorrect properties, so for those kinds WidgetBox folds the capitalisation and autocorrect flags into the input type itself:
  - Url: a URI keyboard, with no capitals unless `setCapitalization` asks for them (on every platform);
  - Phone: the phone pad, with no text flags;
  - Search: a text keyboard, capitalising sentences by default, as SDL does for text.
- **The Return key.** `TextField::setReturnAction` works on every platform: `Next` moves focus to the next field and keeps the keyboard up, `Done` clears focus so the keyboard closes. The Return key's label (`setReturnKey`, or the label the action implies) is passed to the backend as a hint, but SDL3 has no way to set it, so the SDL3 backend ignores it on every platform and the keyboard shows its default label. There is no multiline hint yet either. In a `TextEdit` the Return key starts a new line, or sends the text after `setEnterSubmits(true)` ([TextEdit guide](text-edit.md), section 3). A `CodeEditor` turns autocorrect and capitals off on its `TextEdit`, unless the app set them before.
- **Caret rectangle.** After each layout while text input is active, the Context asks the focused widget (only that one) for `Widget::textInputArea()`: the content box and the caret's x, in layout units. It sends them, scaled to platform logical units, through `PlatformBackend::setTextInputArea`, which the SDL platform passes on as `SDL_SetTextInputArea` in window coordinates. The IME uses it to place its candidate list next to the caret, and the system to know where the text is. It is sent when text input starts and again whenever the rect or the caret moves by more than half a logical unit (typing, caret moves, scrolling, layout changes). A custom text widget returns its own area from `textInputArea()`; with none, nothing is sent.
- **Composition.** An input method's text in progress (the preedit, for example Japanese kana before conversion) arrives as `TextEditingEvent`s; the committed text still arrives as a `TextInputEvent`. TextField draws the preedit inline, underlined, and never puts it in `text()`. `wb::App` asks SDL for this (`SDL_HINT_IME_IMPLEMENTED_UI=composition`, so the OS draws only the candidate list); an embedded host sets that hint itself before `SDL_Init`, or the OS draws the composition. The App's `SDL_SetHint` replaces a value the host set earlier with `SDL_SetHint`; the `SDL_IME_IMPLEMENTED_UI` environment variable still wins. How much the hint does depends on the platform: Windows honours it fully, on X11 and Wayland it depends on the IME framework, and on Android and iOS the soft keyboard decides whether it reports a composition at all (many keyboards commit word by word instead). While composing, TextField leaves the keys to the input method, and moving focus away or pressing in the field drops the composition.
- **Keyboard avoidance.** On Android and iOS the native module (section 17) reports the keyboard's rectangle to the window: `Window::keyboardRect()` (platform logical units, empty while it is hidden, never set on the desktop), `keyboardLayoutRect()` (layout units) and the `keyboardChanged` signal. While text input is active and the keyboard covers the focused widget's `textInputArea()` plus `Window::kKeyboardMargin` (8 layout units), the Context first scrolls the nearest `ScrollArea` that can scroll vertically (the focused widget itself, or an ancestor) so the area lands above the keyboard, then lifts the root and the overlay by what is still covered, at most the keyboard's height (`Window::keyboardLift()`, `rootRect()` is `contentRect()` moved up by it). Hit testing, the IME rectangle, popups placed relative to an anchor and overlay children placed in canvas coordinates follow the lift; popups opened with `openAt` or `openNear` do not. It runs again only when the keyboard rectangle, the focused widget, the caret's place in it, the content rect or the layout changed, so a list the user scrolls afterwards stays where they put it. When the keyboard hides, the lift goes to zero and each scrolled `ScrollArea` gets its earlier offset back, unless the user scrolled it since. `Window::setKeyboardAvoidance(false)` turns it off (the rectangle is still reported), for an app that places its own fields. Moves are instant, not animated.
- **Limits.** A text field in a popup opened with `openAt` or `openNear` is not moved by the lift. A touch-selection handle or the edit bar can hang behind the keyboard (they keep an 8-unit margin only). A fixed-height `TextEdit` is the scroll candidate even when only an outer `ScrollArea` could clear it. The last field of a form can end a few units short of the margin, because the lift never exceeds the keyboard's height.
- **iOS's own view shift is off.** SDL moves the whole view up when a text field is covered. The sdl3 backend sends SDL a zero-height text input area on iOS, so SDL moves nothing and the Context's lift is the only one. The iPad's floating, undocked and split keyboards report no rectangle, so nothing lifts for them (the user can move the keyboard).
- **Android `windowSoftInputMode`.** It is per app, set in the Gradle `wbApps` map in `platform/android/app/build.gradle`: the default is `adjustResize` (the standard; it never hides a field), and `game_ui` uses `adjustPan`, so a game's swapchain is not re-created whenever a keyboard opens (its fields rely on the system pan on API 26 to 34). The keyboard rectangle is read in window coordinates from screen geometry, so it is right under either mode. On API 26 to 34 (the window is not edge to edge) `adjustResize` shrinks the window above the keyboard and the rectangle lies at its bottom edge, which is why a window the system already shrank lifts nothing more. `wb_add_app` exposes the choice as an option.

## 8. Docking on phones

A `DockSpace` works on phones as on the desktop, with two differences.

- **No OS windows.** Android and iOS report `supportsMultipleWindows()` false and no platform capabilities, so a panel floated by a tab drag released over no target, by `floatPanel` or by the tab menu's Float shows in a `DockFrame` inside the main window, even when it is `setDetachable(true)`. A layout saved on the desktop with OS windows (`float ... os desktop=...`) restores here as frames at their `x, y`, clamped into the window, and keeps `os` and `desktop`, so it saves back unchanged and opens as OS windows again on the desktop. "Dock Back" and "Dock To..." in the tab menu work as on the desktop (Dock To: tap the target).
- **Touch.** A tab drags after a long press: hold it `kLongPressSeconds` (0.5 s) without moving more than `kLongPressSlop` (8 units), then move. A quicker swipe scrolls the tab strip, and a tap selects the tab. While a touch drag runs, the drop markers are `DockSpace::kTouchMarkerSize` (44 units), and a frame's edges resize within `DockFrame::kTouchResizeZone` (12 units).

## 9. Running the smoke tests locally

Two scripts run the apps on a device the script owns and stop it afterwards. CI runs them through `tools/ci/run.cmake` (jobs `android` and `ios`).

**Android:**

```sh
cmake -DJOB=android -P tools/ci/run.cmake   # builds the four APKs, then runs the script on each; ends in "[ci:android] passed"
# or one APK at a time:
tools/mobile/android_smoke.sh build-ci-android/widgetbox_hello_world.apk org.widgetbox.hello hello
tools/mobile/android_smoke.sh build-ci-android/widgetbox_mobile_smoke.apk org.widgetbox.mobilesmoke smoke
tools/mobile/android_smoke.sh build-ci-android/widgetbox_vulkan_smoke.apk org.widgetbox.vulkansmoke vulkan
tools/mobile/android_smoke.sh build-ci-android/widgetbox_game_ui.apk org.widgetbox.gameui game "--tour --exit"          # on SDL's renderer
tools/mobile/android_smoke.sh build-ci-android/widgetbox_game_ui.apk org.widgetbox.gameui game "--tour --vulkan --exit"  # on Vulkan
```

- `hello` checks the first frame and that the process is still alive 5 s later. `WB_SMOKE_SCREENSHOT=<path>` also saves a screenshot.
- `smoke` first waits for the glow probe: from its third frame the app paints its window again, draws it offscreen on its own GPU device with a borrowing renderer and reads back a pixel inside the halo of a glowing box beside its title, logging `effect-glow ok pixel=...` when green is lit there but below full (`effect-glow fail ...` fails the run). A wobbling box sits beside it. The same readback reads the centre of a checked checkbox whose in-memory theme gives its indicator a `texture("probe/tick")` mark over a looping 4-frame `frames(...)` skin, named through an app-side resolver over generated textures, and logs `skin-mark ok pixel=...` when it is the tick's texel within 2 (`skin-mark fail ...` fails the run). Then it drives the smoke app through tap, a swipe over its 10 000-row list (`list-scrolled` once it passes one row), a long-press dock drag, keyboard (including Back to close it and a tap to bring it back), text, HOME and resume, rotation, and both Backs. For the dock drag the app logs `dock-ready <tabX> <tabY> <dropX> <dropY>` (tab B's centre and the right side zone of its stack, in screen pixels: on Android the app's surface starts below the status bar, so the app adds the surface's position on the screen); the script injects a long-press drag between them through its `adbx` helper with `input motionevent` (the press, a 1 s hold, the moves and the release) and waits for `dock=split`. Neither `input swipe` nor `input draganddrop` can do it: a swipe moves at once, so the tab strip scrolls instead, and `input draganddrop` holds only the system long-press timeout (400 ms by default, shorter than `kLongPressSeconds`), so it never docks on the API 33 image. After `dock-ready` it also waits for `textedit-ready`: the read-only `TextEdit` beside the dock space was laid out and painted (no input goes to it; it sits in the dock row, so no tap target moves). Then `code-ready`: a one-line read-only `TextEdit` of Lua under the editing widgets was painted with a `keyword` span from `widgetbox::code`'s highlighter (the [code module guide](code.md); an app built without the module logs it at its first frame).
  - After the system Back, two default steps cover activity re-creation (section 3). First, configuration changes that now re-lay out the running app: `wm density 320` gives its window the new scale (a size line with `dpi=2`), with the same pid, no re-creation and a tap that still counts; `wm density reset` brings the old dpi back; a resource overlay is enabled and disabled likewise. Then re-creation through `Activity.recreate()`: the app runs with `--wb-smoke-recreate=1`, `=2,0` (the second asked as soon as the new activity resumes) and `=3,150` (three, 150 ms apart). Each run must keep every re-creation with no `host parked: false`, draw a frame after the last, keep the pid and one `main-start`, and count a tap. After each run the app collects its garbage (the debug-only intent extra `wb_gc`) and `dumpsys meminfo` counts its live activities. After the first and the last run the count must settle at 2 or fewer within 90 s (the current activity and the first, see section 3), and the last may not exceed the first; otherwise the script dumps the app's heap, prints the shortest reference chain from a GC root to each `WidgetBoxActivity` (`tools/mobile/hprof_paths.py`, after the SDK's `hprof-conv`; the files go to `WB_SMOKE_DUMP_DIR`, by default the APK's directory) and fails.
- `vulkan` drives `widgetbox_vulkan_smoke` (`tests/mobile/vulkan_smoke_app.cpp`, `wb::vulkan` with a `Presenter`): the first frame with a pixel probe, a glow probe (`effect-glow ok`, read in the same `renderToImage`: a glowing and a wobbling box sit under the panel) and a skin probe (`skin-mark ok`: the tick mark of a skinned checkbox beside them, as in the SDL3 app; `skin-mark fail` fails the run at once), HOME and resume with no texture re-created, two activity re-creations through the debug-only intent extra `wb_recreate` (the same pid, `WB_VK activity re-created`, then a new surface and swapchain with the probe; the second with the release held until SDL has resumed the new activity, `wb_release_late_ms`, so the app applies the background and foreground itself: `WB_VK re-creation without lifecycle events`), rotation with no swapchain recreation storm, and Back.
- `game` drives `widgetbox_game_ui` (`examples/game_ui`, the [game UI guide](game-ui.md)) with the intent extra `wb_args` as its flags: `--tour --exit` for SDL's renderer and `--tour --vulkan --exit` for Vulkan (the script's optional 4th argument; the default is `--tour --exit`). The script sets the emulator's display to half its size and half its density (restored on exit) and the rotation to landscape, then waits, in the tour's order, for these app markers: `game-ui-ready renderer=<sdl3|vulkan>`, `game-tour hud anchors=7 live=<n>`; HOME at the HUD, then the app back (`game-ui suspended screen=hud`, `game-ui resumed screen=hud focus=...`, `game-tour lifecycle ok`, `game-ui frame-after-resume`); while the tour waits for that rotation, two activity re-creations through `wb_recreate` (the same pid, `wb::App: activity re-created`, `game-ui frame-after-resume`; the second with `wb_release_late_ms`, also `wb::App: the re-creation's pause was cancelled`); a rotation away from the size the app logs as `game-ui waiting-for-rotation pixels=<w>x<h>` (`game-tour resized ok`); then the rest of the tour (lobby sorted by ping, joined, fired, chat, pause blur, inventory, settings preset, controls rebound, terminal click, quit to menu) to `game-ui-exit code=0`. The run fails at once on `game-ui-check-failed`, a non-zero `game-ui-exit`, `game-ui no-gpu`, `game-ui no-vulkan`, a Vulkan validation message or a `.wbtheme` diagnostic, and a step after the rotation that draws fewer than half its frames fails it too, as does one that re-creates the swapchain on Vulkan. Waits are progress-based: a wait fails after `GAME_IDLE` seconds (default 120) with no new `game-tour` or `game-ui` line, or after `GAME_CAP` seconds (default 900) in all. The app logs a heartbeat every 30 frames and each step's time and frame count, because the emulator's software GPU draws a full-window backdrop blur (the pause menu) at about a frame a second.
  - On Vulkan the app logs `game-ui swapchain extent=<w>x<h> transform=<name>` when either changes (`Presenter::transform()`: `ROTATE_90`, `ROTATE_180` or `ROTATE_270` when the Presenter draws the picture turned, else `IDENTITY`), and the script ends by saying whether the app drew a picture turned. If it did not, the run did not test pre-rotation. In a run of the API 33 image the emulator turned the surface both ways, and the app drew for it; the script does not check the picture. `vulkan` mode reports the same from its `WB_VK swapchain-recreated` lines.
  - Two simplifications keep the run inside CI's budget, and they are costs: the display is half size and half density, so **native-resolution behaviour is not tested on CI** (the layout is density-scaled, so it is the same layout in units), and the app starts in landscape, because the lobby's fixed columns are wider than a portrait phone (the table pans, so portrait is degraded, not broken, and it is **untested on a device**).
- `ANDROID_SDK_ROOT` defaults to `$HOME/Android/Sdk` and must contain `platform-tools`, `emulator`, `cmdline-tools/latest` and the image `system-images;android-33;google_apis;x86_64`.

**Emulator isolation (a hard rule for anything you add here).** Developers usually have their own emulators and phones attached. The smoke runs must never touch them:

- The script uses only its own AVD, `widgetbox-test`. It creates the AVD when missing, never with `--force`.
- It uses only its own port, 5580, and addresses the device only as `adb -s emulator-5580`. It never runs a bare `adb` and never lists devices.
- It refuses to start if `emulator-5580` is already present, if port 5580 or 5581 is in use, or if another run holds its lock (`~/.android/avd/widgetbox-test.smoke.lock`).
- Before it changes anything on the device, and again before it kills it, it proves that `emulator-5580` is the `widgetbox-test` emulator it started (by PID).
- On exit it kills that emulator, and only that PID. It never kills by name.

After a run, `"$ANDROID_SDK_ROOT/platform-tools/adb" -s emulator-5580 get-state` reports the device as not found.

**Extended steps.** Some steps are slow or need a real picker, so a push and a pull request do not run them. `cmake -DJOB=android -DEXTENDED=ON -P tools/ci/run.cmake` (and `-DJOB=ios`) sets `WB_SMOKE_EXTENDED=1` for the smoke scripts. In CI the `workflow_dispatch` input `extended` (default false) turns it on for the `android` and `ios` jobs; every other trigger passes `OFF`. Without it the scripts print `extended steps skipped` and pass. What they add:

- **Android:** the idle frame count (below, section 18), activity re-creation with the app in use (section 3: seven re-creations asked with the intent extra `wb_recreate`, with the keyboard up, a held button's haptic, after HOME, the accessibility nodes after each, and one whose release is held until SDL has resumed the new activity (`wb_release_late_ms`, with a 3 s cap) so the App must apply the lifecycle events itself; then the live-activity count, as in the default steps), a second start in a warm process, the system file picker (a Save, a `writeFile`, an Open, a `readFile`, then a cancel), and a Save made across a density change (`wm density 320` while DocumentsUI shows: DocumentsUI is re-created, the app's activity is not, the answer still arrives in the same process and the app takes the new scale; the script removes `wb_smoke*.txt` from the test emulator's Download and Documents).
- **iOS:** the idle check (idle-rest plus 5 s with no frame; `simctl` cannot tap, so the input-wakes-a-frame half runs on Android only) and the picker presented, then cancelled by the app's test hook. The real pick is the manual check, section 10, item 10.

**iOS** (macOS only):

```sh
cmake -DJOB=ios -P tools/ci/run.cmake
# or one app at a time:
tools/mobile/ios_smoke.sh <path>/widgetbox_hello_world.app org.widgetbox.hello hello
tools/mobile/ios_smoke.sh <path>/widgetbox_mobile_smoke.app org.widgetbox.mobilesmoke smoke
tools/mobile/ios_smoke.sh <path>/widgetbox_game_ui.app org.widgetbox.gameui game
```

- The script creates its own simulator device `widgetbox-test` (the newest iOS runtime and the newest iPhone) and deletes that device, by UDID, on exit. It never shuts down, erases or deletes another simulator.
- `WB_IOS_SMOKE_HEADLESS=1` launches the apps with `WIDGETBOX_APP_HEADLESS=1` (the App's headless mode: window, layout, painting into draw data and the lifecycle, no renderer). The `ios` CI job sets it, because the runner's simulator fails with "Device does not meet the hardware requirements for SDL_GPU Metal". Without it the script runs the apps with GPU rendering. CI therefore proves the iOS build, bundle, install, launch, layout, the code module's painting, suspend and resume; Metal rendering on iOS is not verified by CI; the manual checklist (section 10) has not been run yet.
- `game` runs `widgetbox_game_ui` with `WB_GAME_UI_ARGS="--headless --tour --exit"` (`SIMCTL_CHILD_` passes it into the simulator; iOS launches apps without arguments, so `main` reads its flags from that variable). The script also sets `SDL_VIDEO_DRIVER=dummy`, because a headless App on a phone otherwise keeps the phone's own video driver and its portrait screen. The headless tour has no window, so it has no lifecycle or resize step; the script requires `game-ui-ready renderer=headless`, each `game-tour <step>` marker in order and `game-ui-exit code=0`. **Only the headless App runs on iOS in CI**, and the game is built without Vulkan there (`--vulkan` answers `game-ui no-vulkan`), so Vulkan on iOS (MoltenVK) is compile-only in CI (the `ios` job builds `widgetbox_vulkan`) and a manual check.
- `smoke` checks frames, the startup `settings text-scale=1.00 reduced-motion=0 appearance=...` line (the new device's Dynamic Type and reduced motion), `dock-ready`, `textedit-ready` and `code-ready`, then backgrounds the app by launching Settings (`lifecycle=DidEnterBackground suspended=1`), then relaunches it and checks the first frame after resume.

## 10. Manual device checklist (iOS and Android)

simctl cannot tap, type, rotate or swipe, so check these by hand on an iOS simulator or device before a release (the screen-reader checks below are for Android too). Run `widgetbox_mobile_smoke` from Xcode and watch the console for `WB_SMOKE` lines:

1. **Tap:** tap "Tap" and look for `WB_SMOKE tap`.
2. **Swipe:** swipe up over the list below the button. It scrolls, keeps scrolling briefly after a fast swipe (a fling), and `WB_SMOKE list-scrolled` appears. A tap on the list while it flings stops it without selecting a row.
3. **Keyboard:** tap the text field below the list. The keyboard appears (`keyboard=1`). Close it with the keyboard's own dismiss key, if it has one (`keyboard=0`), then tap the text field again (`keyboard=1`). Type `hello` (`text=hello`). Focus moves to the button and the keyboard closes (`keyboard=0`). **The probe stays above the keyboard:** each time the keyboard opens over that text field (the probe, 80% down the screen), `keyboard-rect=<x>,<y>,<w>,<h>` appears with the keyboard's strip at the bottom of the window, the content lifts so the field stays visible above the keyboard, and `probe-above-keyboard=1` follows. The view itself does not jump (SDL's own view shift is off). Closing the keyboard logs `keyboard-rect=none`, and the content goes back.
4. **Rotation:** rotate to landscape. The layout follows, and a `size=` line with width greater than height appears with new `safe=` insets. Rotate back.
5. **Docking:** long-press the "Panel B" tab at the top, then drag it into the right part of its stack and release. A drop preview shows the right half, and `WB_SMOKE dock=split` appears.
6. **Effects:** with GPU rendering, `WB_SMOKE effect-glow ok` appears after the first frames (the glow and wobble boxes beside the title run through Metal's effect passes); the box beside the title has a green halo and its neighbour wobbles. **Skins:** `WB_SMOKE skin-mark ok` follows; the checkbox after them shows a magenta diamond mark over an orange box that cycles through four shades.
7. **Home indicator and notch:** in both orientations, no content sits under the notch, the Dynamic Island or the home indicator (the `safe=` insets are non-zero there). Swipe up to go home (`lifecycle=DidEnterBackground suspended=1`), then reopen (`frame-after-resume`).
8. **Long press:** press and hold the "Tap" button for about half a second. `WB_SMOKE long-press` and `haptic=medium` appear (the smoke app's logging `HapticsBackend`) and, on a device, you feel a medium tap (iOS: `UIImpactFeedbackGenerator`; the simulator has no haptic engine, so only the log line shows there). Releasing logs no `WB_SMOKE tap`. A quick tap on it still logs `WB_SMOKE tap`. simctl cannot hold a touch, so CI does not run this on iOS; Android's smoke injects it.
9. **Touch selection:** in the smoke app's text field or editor, type a few words, then press and hold a word for about half a second. The word is selected, with a lollipop handle at each end (a stem with the knob above the start and below the end) and the edit bar over it. Drag both handles, check they never cross and the bar hides while you drag, then tap Copy, tap in the field to place the caret and tap Paste. simctl cannot hold a touch, so CI does not run this on iOS; Android's smoke injects it.
10. **Document picker, a real pick and write:** CI presents the picker and cancels it through a test hook, but nothing picks a file, and the smoke app has no UI for the other modes. Add this to any app you run on a device or simulator (a demo or gallery; `app` is the `wb::App`), once per mode, from a button's `onClick`:

```cpp
#include <widgetbox/app.hpp>
#include <widgetbox/file_dialog.hpp>
#include <widgetbox/sdl3.hpp>

void tryPicker(wb::App& app, wb::FileDialogMode mode) {
    wb::FileDialogOptions o;
    o.mode = mode;
    o.defaultName = "picker-check.txt";                    // Save: the file name; empty declines on iOS
    o.filters = {{"Text", {"*.txt"}}, {"All files", {"*"}}};
    wb::openFileDialog(app.window(), app.fileSystem(), o, [mode](const wb::FileDialogResult& r) {
        SDL_Log("picker accepted=%d paths=%d", r.accepted ? 1 : 0, static_cast<int>(r.paths.size()));
        if (!r.accepted || r.paths.empty()) return;
        for (const std::string& p : r.paths) SDL_Log("picker path=%s", p.c_str());
        if (mode == wb::FileDialogMode::Save) {
            const std::byte hello[] = {std::byte{'h'}, std::byte{'i'}};
            SDL_Log("picker write=%d", wb::sdl3::writeFile(r.paths.front(), hello) ? 1 : 0);
        } else if (mode != wb::FileDialogMode::SelectFolder) {
            const auto bytes = wb::sdl3::readFile(r.paths.front());
            SDL_Log("picker read=%d", bytes ? static_cast<int>(bytes->size()) : -1);
        }
    });
}
```

The log lines are in the Xcode console. Then check each mode. **Open:** the Files sheet lists the Text type (the second filter is not used on iOS); pick a file and see its bytes read. **OpenMultiple:** pick two, and `paths=2`. **SelectFolder:** pick a folder; list it or write a file in it with plain file I/O. **Save:** the sheet asks for a folder, the answer is `<folder>/<defaultName>`, `writeFile` creates it there (an existing file of that name is overwritten without a question), and with an empty `defaultName` no system sheet shows and the WidgetBox dialog opens instead. **Cancel and swipe:** Cancel gives `accepted=0` and no paths, a swipe down (iPhone) or a tap outside the sheet (iPad) does nothing, and a new request afterwards still shows the sheet. Run this before each release.

### A landscape game on Android

Not done yet: no phone has run this. On the emulator the app draws for a turned surface (section 9), but nobody has looked at the picture. On a real phone, install `widgetbox_game_ui` and start it once as it is and once with `--vulkan` (in a debug build, through the intent extra `wb_args`: section 2). Hold the phone in landscape, then turn it to the other landscape side:

1. **Upright:** the picture is upright both ways up, on both renderers, and fills the screen.
2. **Clicks land:** a menu button and the touch controls react where you touch them, both ways up.
3. **The log, with `--vulkan`:** the newest `game-ui swapchain` line says `transform=ROTATE_90` or `ROTATE_270`, and its `extent` is the landscape window's size with width and height exchanged, so taller than wide: the app draws turned. `transform=IDENTITY` in landscape means that it does not: the surface reports no turn, or none that the app can draw for, and any turn is the compositor's. The picture can still be right, so look at it, and note the phone.
4. **No stream of new swapchains:** the `game-ui swapchain` line comes only when the size or the transform changes, so it does not show one. Run once with `--tour`, which holds until you turn the phone. In every `game-ui frames` line after `step=resized`, `remade` must be 0: those are the swapchains made just like the one before, and the tour fails on one. A turn makes a new swapchain, rightly, so `swapchain-creations` counts each turn you make later in the tour; without one it is 0 as well. Outside the tour, turn the phone by a half: `transform` and the picture must follow, though the size stays.
5. **The time:** compare the frame time in landscape with a build whose `appRenderer` options have `preRotate = false` (`examples/game_ui/host/run.cpp`).
6. **Lifecycle:** HOME and back, in landscape, on both renderers: the game goes on where it was.

### Screen readers: TalkBack and VoiceOver

CI checks the trees (Android's `uiautomator` dump in the plain smoke run, iOS's `a11y-elements` marker in the extended run), but no screen reader runs there: these checks are by hand, before each release, on Android with TalkBack and on iOS with VoiceOver. Turn the reader on (Android: Settings, Accessibility, TalkBack; iOS: Settings, Accessibility, VoiceOver), run `widgetbox_mobile_smoke`, and check each line on both. The [accessibility guide](accessibility.md) explains what each one exercises.

1. **Swipe through the smoke app:** swiping right moves through every control in reading order, and each is spoken with a name and a role (the button "Tap", the slider "Smoke slider", the list "Rows", the text field "Tap here, then type"); nothing interactive is silent or spoken as "unlabelled".
2. **Activate Tap:** a double tap on "Tap" logs `WB_SMOKE tap`, once.
3. **Adjust the slider:** swipe up and down on "Smoke slider" (TalkBack: its adjust gestures); the new value is spoken after each step, not the old one.
4. **Edit a text field:** double tap the text field, type with the keyboard, and the typed text is read back; on Android also move by character with TalkBack's reading controls (iOS has no character navigation).
5. **Scroll a list:** with the list's rows focused, scroll with two (TalkBack) or three (VoiceOver) fingers; the list moves by a page, `WB_SMOKE list-scrolled` appears, and swiping reaches rows that were off screen.
6. **Hear a toast:** a toast is spoken when it shows, without moving the reader's cursor. The smoke app shows none yet: add the snippet below to an app you run.
7. **Open and dismiss a dialog:** a dialog's buttons are the only controls you can swipe to while it is open; TalkBack's back gesture or VoiceOver's two-finger scrub (Z) closes it, and the reader returns to the app.
8. **Open a list's context menu through VoiceOver's custom actions:** on a list row with a context menu, the rotor's Actions offer "Menu", or "<list name>: Menu" when the list has a name, as the smoke app's "Rows: Menu" (the list's own action, offered on its rows because the list is not an element; TalkBack: the list's actions menu, or a double tap and hold on the list); it opens the menu, whose items are spoken and activate.
9. **Launch with TalkBack already on:** close the app, turn TalkBack on, then launch it. The app is not empty: swiping reaches its controls at once (the window-root events name the host view, so TalkBack's cache follows the tree). On iOS, the same with VoiceOver on.

For items 6 to 8 the smoke app has no toast, dialog or context menu. Add these to an app you run (`app` is the `wb::App`, `list` a `ListView`), from a button's `onClick` for the first two:

```cpp
#include <widgetbox/dialog.hpp>
#include <widgetbox/menu.hpp>
#include <widgetbox/toast.hpp>

wb::notify(app.window(), "Saved");                                     // item 6
wb::showMessage(app.window(), "Delete", "Delete the file?",            // item 7
                {{"Delete", wb::Dialog::Accepted}, {"Cancel", wb::Dialog::Rejected}});
auto& menu = app.window().overlay().add<wb::Menu>();                   // item 8
menu.addAction("Copy", [] { SDL_Log("menu copy"); });
list.setContextMenu(&menu);
```

## 11. The code module on phones

`widgetbox::code` builds and runs on Android and iOS: the lexers, the highlighter, the editing plug-ins, host language services with their completion list, hover card and signature hint, and the embedded JetBrains Mono. The smoke app highlights a line of Lua (`code-ready`). The **LSP client is not built** there: phones cannot launch language servers, so `WIDGETBOX_CODE_LSP` is forced OFF (configure prints `WidgetBox: WIDGETBOX_CODE_LSP forced OFF`), `WB_CODE_HAS_LSP` is 0, and including `widgetbox/code/lsp_client.hpp` or `lsp_servers.hpp` is an `#error` naming the option. Guard LSP code with `#if WB_CODE_HAS_LSP`; `<widgetbox/code.hpp>` already does. JSON (`json.hpp`) and file URIs (`uri.hpp`) are still built, and `App::processLauncher()` exists but its `supported()` is false and `start` fails with a message. A phone app gets completion and diagnostics from a host service instead ([code module guide](code.md), sections 6 and 13).

## 12. Touch controls, presets and the Touch family

WidgetBox has what a touch game needs on top of the phone basics (the [game input guide](game-input.md) has the details), and gestures, overscroll and platform gesture defaults (the [gestures guide](gestures.md)):

- **The Touch start family.** `wb::App` calls `setInputFamily(InputFamily::Touch)` on mobile, so button prompts and `TouchControls` start in their touch look. A real gamepad button or a hardware key switches the family; a touch Down switches back.
- **Touch controls** (`<widgetbox/touch_controls.hpp>`): `VirtualStick` (Floating or Fixed, dead zone, optionally driving the virtual pad's left or right stick so it moves focus), `TouchButton` (several at once, hold and repeat, optionally a virtual gamepad button) and `TouchControls`, a canvas that places them by anchors inside `Window::safeRect()` and shows only in the Touch family.
- **Presets.** `ctx.setScalePreset(wb::presets::phone())` gives 48-unit minimum targets and an 8-unit safe margin; `handheld()` and `tv()` (with overscan) are there too. `Window::safeRect()` is the platform safe area plus overscan and margin, even when `setRespectSafeArea(false)` is set.
- **The smoke probes.** The smoke app logs `input-family=touch` on Android, injects a touch drag on a `VirtualStick` (`touch-stick ok value=<x>,<y>`) and checks a `ButtonPrompt`'s glyph is in the draw data (`prompt ok`); `android_smoke.sh` requires all three.

## 13. A game UI on phones

`widgetbox_game_ui` is the worked example of a phone game built on all of the above: `wb::App` with a 3D scene under the UI, on SDL's renderer or Vulkan, touch controls and the phone preset, and its theme and shaders shipped through `ASSETS`. The [game UI guide](game-ui.md), section 8, explains what the App does for it (lifecycle, rotation, surfaces), and section 7 how its assets reach each platform.

## 14. Touch selection

A long press on text selects it. `TextField`, `TextEdit` and `CodeEditor` take the hold ([gestures guide](gestures.md), section 9): the field takes focus, selects the word under the finger (a `TextEdit` with several selections keeps only that one) and shows two handles and the edit bar. On whitespace, past a line's end or in empty text the caret goes there instead, with no handles, and the bar shows Paste (editable fields only) and Select All; empty text shows only Paste. A password `TextField` selects everything and offers no Cut or Copy.

- **Drag after the hold** (same finger) extends the selection by words from the held word. A `TextEdit` auto-scrolls near its edge, a `TextField` scrolls to keep the moving end visible. The bar hides while dragging and returns at the lift.
- **Handles** follow the platform's `GestureSettings::selectionHandles`: **Teardrop** on Android and desktop (and a bare `Context`), a knob hanging below each end, plus a caret handle after a touch tap in a focused editable field (drag it to move the caret, tap it for Paste and Select All; it hides after a few seconds); **Lollipop** on iOS, a thin stem with the start knob above and the end knob below, and no caret handle (a hold on the caret drags it). Each handle is dragged by its own finger, snaps to caret stops and never crosses the other end. A handle whose end is scrolled out of view hides.
- **The edit bar** shows Cut, Copy, Paste, Select All and More, each only when it applies (Paste uses `PlatformBackend::hasClipboardText()`). It never takes focus. More opens the field's context menu. It sits above the first selected row, or below the selection when there is no room, and hides on typing, blur, Escape or Back, a tap elsewhere, and while a touch pan or fling scrolls the field or an enclosing `ScrollArea` (it returns when the scroll ends; wheel scrolling moves it instead). A touch Down outside the field whose pan scrolls an enclosing `ScrollArea` brings the selection back afterwards.
- **A mouse or pen press** anywhere hides the handles, the bar and the caret handle, and a press on a handle or the bar is consumed. Mouse selection is unchanged.
- **The code gutter:** a hold on the line numbers selects that line and does not emit `gutterPressed`; a hold on another gutter column emits `gutterPressed` with `button == 2`, so a host's gutter menu opens on touch.
- There is **no magnifier** by design. The handles and bar are themed as `SelectionHandle` and `EditBar` ([theming guide](theming.md), section 2, "Touch selection handles and the edit bar").

`PlatformBackend::hasClipboardText()` defaults to `!clipboardText().empty()`, and the SDL3 platform answers with `SDL_HasClipboardText`, so the bar's Paste check allocates nothing. A custom backend should override it when reading the clipboard is costly.

## 15. Mobile polish

WidgetBox runs correctly on phones. Mobile polish adds:

- long-press context menus and touch text selection (section 14)
- gestures ([gestures guide](gestures.md)): tap, long press, double tap, pan, swipe, pinch and rotate recognisers with arbitration, platform gesture defaults, overscroll bounce and stretch, a haptics hook, and the per-finger double-tap count.
- per-widget safe-area bleed (section 5)
- keyboard avoidance and inline composition (section 7); IME polish beyond the caret rectangle is not done
- following the system text size, dark or light and reduced motion (sections 16 and 17)
- a launcher icon, store signing and store-ready packaging ([packaging guide](packaging.md)): `wb_add_app` takes `ICON`, `BUILD_NUMBER`, `ORIENTATIONS`, `PERMISSIONS` and the signing keywords; Android gets a generated Gradle project with `_apk_debug`, `_apk` and `_aab` targets, iOS the `_xcarchive` and `_ipa` targets, desktop apps a window icon; a nightly CI workflow builds the store packages. Run-time permission requests are not provided.
- pausing the display while idle, and trimming caches on `LowMemory` (section 18)
- real haptics, activity re-creation, the Android and iOS system file pickers (sections 3, 18 and 19)
- screen readers ([accessibility guide](accessibility.md)): every widget describes itself, TalkBack through a node provider on the SDL surface, VoiceOver through accessibility elements on the SDL view, live regions and announcements, and the example tree walk (`WIDGETBOX_APP_A11Y_CHECK`); the manual checks are in section 10. Desktop screen readers are supported too.

## 16. System settings

Three settings the user changes in the system's own settings reach the Context through `systemSettingsChanged`:

- **Text size.** `Context::setSystemTextScale` takes the factor (Android's font scale, iOS's Dynamic Type; 1 where there is none). Following it is a choice: `Context::setTextScaleSettings({.followSystem = true, .maxScale = 3.0f})`. Android and iOS start with `followSystem` on (`PlatformBackend::textScaleDefaults()`); the desktop and a bare `Context` start with it off, so a game keeps its fonts until it opts in. A game that keeps its own text size for the whole UI opts out itself with `setTextScaleSettings({.followSystem = false})`. An app's own `setTextScaleSettings` is kept when a platform is installed later. `textScale()` is `followSystem ? clamp(systemTextScale(), 0.5, maxScale) : 1`, and `fontFactor()` is `clamp(scalePreset().fontScale * textScale(), 0.5, 4)`, the one factor every font size is multiplied by. A change re-resolves the styles and lays out once in the next update. To keep part of the UI fixed while the rest follows, call `Widget::setFixedTextSize(true)` on that subtree: inside it, sizes follow the scale preset's `fontScale` only (`Widget::fontFactor()`), ignoring the system and app text scale; it is inherited through parents (not through a popup's anchor), and `fixedTextSize()` gives the effective value. The `game_ui` example does this: its menus follow the system text size, while `HudScreen`, laid out for fixed glyphs, calls `setFixedTextSize(true)` on itself and on its in-world terminal's window root. Every change of `fontFactor()` emits `Context::fontFactorChanged` once in the next update and runs `Widget::themeChanged()` on every widget first, so a custom widget's font-dependent caches are told. Large text must still fit: the built-in widgets clip (or, where they elide, elide) what no longer fits their box, and the example screens are checked under 2x text.
- **Reduced motion.** `Context::reducedMotion()` is the app's `setReducedMotionOverride(std::optional<bool>)` if set, else the system's value (`setSystemReducedMotion`). Under it non-essential animations end at their final values in the next update (or, repeating forever, hold their first values), style state transitions snap, theme triggers and `ScreenStack` transitions follow the same rule, and `ScrollArea::overscrollStyle()` is `Off` (a fling still runs). An animation that conveys meaning, a progress indicator or a spinner, sets `Animator::StartOptions::essential = true` and runs normally; `AnimationBuilder` has no setter for it, so start it through `Animator::start` with the option. Time-driven effects and animated skins keep moving under reduced motion.
- **Dark or light.** `Context::systemAppearance()` is `Appearance::Light`, `Dark` or `Unknown`; `wb::App` sets it from `SDL_GetSystemTheme()` and keeps it current. To follow it, load a dark and a light theme file and call `app.followSystemAppearance(dark, light, 0.25f)`, or on a Context `ctx.followSystemAppearance({dark, light, seconds})` (the [theming guide](theming.md), section 4).

What each platform reports: Android and iOS the text size and reduced motion (observed); Windows both, re-read when a window gains focus and when the app returns to the foreground, so a setting changed while the app keeps focus shows at the next focus (Windows sends no notification the module can observe); macOS reduced motion only (it has no system text size, so the factor stays 1); Linux neither. The dark or light appearance comes from SDL on every platform that reports one. Connect to `systemSettingsChanged` to redraw anything the app computed from these values itself.

## 17. The native module

`widgetbox::native` (`<widgetbox/native.hpp>`) is what the operating system knows that SDL does not report: the text size and reduced motion above, and on phones the keyboard rectangle. It includes no OS header (window handles are `void*` plus a `HandleKind`) and is built by default (`WIDGETBOX_NATIVE`); on Linux it reports nothing. OS notifications may arrive on any thread; they are stored as pending values (the latest wins) and a wake callback tells the host to call `poll()` on its own thread, so nothing touches the Context from another thread and nothing polls on a timer.

`wb::App` creates a `native::Platform`, attaches each window and polls it in its loop; an app needs no code. On Android the module's natives belong to the Java class `org.widgetbox.app.WidgetBoxNative` (in `platform/android`, shipped with the Gradle project). **One `native::Platform`, so one `wb::App`, per process on Android.**

An **embedded host** (the [embedding guide](embedding-sdl3.md)) that wants the same does four things:

```cpp
wb::native::Platform native(ctx);                       // before the Context goes away
native.setWake([] { /* make the host loop run poll() soon; any thread, cheap */ });
native.attach(window, {wb::native::HandleKind::Win32, hwnd});   // once per OS window
native.refresh();                                       // at startup and when the host's toolkit reports a settings change
// each frame, after the host's events and before Context::update:
native.poll();                                          // with a NativeLink (below): link.poll() instead
// before destroying the OS window:
native.detach(window);
```

With `widgetbox::sdl3`, `sdl3::NativeLink` does the attaching, the refresh and the polling as `wb::App` does (wb::App uses it): it finds each SDL window's handles through the `sdl3::Platform`, `processEvent` re-reads the settings on the events that call for it, and `poll()` also re-attaches the windows after an Android activity re-creation (section 3) and, when the density changes, gives it to the `sdl3::Platform` as every window's scale. On Android its constructor sets `SDL_HINT_ANDROID_ALLOW_RECREATE_ACTIVITY` to `"1"`, unless the host set it already (`"0"` opts out of surviving re-creations). Destroying it detaches its windows. `tests/mobile/vulkan_smoke_app.cpp`, a host with its own loop, uses it, and the Android smoke re-creates its activity twice:

```cpp
wb::native::Platform native(ctx);
native.setWake(platform.wakeHook());
wb::sdl3::NativeLink link(ctx, platform, native);  // destroyed before `native`
link.attach(window);        // mapped in the sdl3::Platform
native.refresh();
link.poll();                // the first frame gets the density
// each SDL event:
link.processEvent(e);
// each loop iteration, after the events, also while the app is in the background:
const auto polled = link.poll();
if (polled.lifecycleMissed) { /* what you do on background, then on foreground */ }
if (polled.reattached) continue;       // Android: no frame in this iteration
```

On Android the host waits inside `poll()` while an activity re-creation replaces the activity, so it must keep polling in the background. After a re-creation (`poll().reattached`) it draws no frame in that iteration and does not block in an event wait before the next `poll()`; when that poll reports `lifecycleMissed` (a resume reached SDL's queue before the host's pump, so SDL sent no background or foreground for the re-creation), it does what it does on background and then foreground. `lifecycleMissed` and `reattached` never come in the same poll. It also re-applies what the new activity starts without (fullscreen, the screen saver flag, the orientation) and claims again a GPU window it claimed itself (the window has a new surface). The display-scale override is the link's on Android: a value the host sets lasts until the next density report. Declared where `widgetbox::sdl3` is built with the native module (`WB_SDL3_HAS_NATIVE`); link `widgetbox::native` too.

`attach(WindowId, ...)` and `detach(WindowId)` are for a host that learns of a window before the Context registers it. The `handle` is an `HWND` (Win32), an `NSView*` (Cocoa), a `UIView*` (UIKit), the activity's `jobject` with the `JavaVM*` as `context` (Android), or the X11 `Window` / a `wl_surface*` (nothing is reported there yet); `native::viewOfWindow(kind, window)` turns an `NSWindow*` or `UIWindow*` into the view. The pure conversions (`textScaleFromContentSizeCategory`, `textScaleFromWindowsPercent`, `keyboardRectFromScreen`, `keyboardRectInBounds`, `keyboardRectFromBottomInset`) are public so a host can test its own wiring.

Not run on a device: Android's API 35 and later (edge to edge) and API 26 to 29 paths. On API 26 to 29 a window at the top of a split screen can report a keyboard that is not there, which is harmless for avoidance. The iOS keyboard behaviour is a manual check for each release (section 10, item 3).

## 18. Haptics, idle pacing and memory

**Haptics.** `wb::App` creates the Context and installs `native::Platform::haptics()` as its `HapticsBackend`, so an app cannot set one before it; a later `ctx.setHaptics(yours)` replaces the native backend. The built-in ticks are the ones in the [gestures guide](gestures.md), section 8: Medium for a long press that opens a menu or selects text, for a recognised long press and for a touch drag start, and Selection for a stepped `Slider` dragged by touch across a step and for a touch selection handle (once when it is grabbed, then once for each caret stop it moves to, including a stop the auto-scroll moves it onto). The mouse never ticks. What the OS gets:

- **Android:** `View.performHapticFeedback` on the SDL surface's view, on the UI thread: Selection is `CLOCK_TICK`, Light `VIRTUAL_KEY`, Medium `LONG_PRESS`, Heavy `REJECT` from API 30 (`LONG_PRESS` before). `androidHapticConstant(f, sdkInt)` is the mapping. A debuggable build logs `WidgetBoxNative: haptic <constant> -> <result>`. The result can be false, for example when the user turned touch feedback off in the system settings.
- **iOS:** `UISelectionFeedbackGenerator` and `UIImpactFeedbackGenerator` (light, medium, heavy). The simulator has no haptic engine.
- **macOS:** `NSHapticFeedbackManager`, which a Mac without a Force Touch trackpad ignores. **Windows and Linux:** nothing.

The platform keeps at most one request per kind and sends them from `poll()` once per host iteration, in the order Selection, Light, Medium, Heavy, so a drag across many stops does not queue a burst. A request made while the Context is suspended, or before a window is attached, is dropped. To turn haptics off, set `GestureSettings::haptics = false` (`ctx.setGestureSettings`) or call `ctx.setHaptics(nullptr)`; to replace them, call `ctx.setHaptics(&yours)` once the App exists, and `ctx.setHaptics(nullptr)` before destroying your backend (the Context keeps a plain pointer). An app does not need `native::Platform` for this: any `HapticsBackend` works.

**Idle.** A still window costs no frames. `Context::needsRedraw()` is false and `Context::timeUntilNextTimer()` is `nullopt`, so `wb::App` blocks in `SDL_WaitEventTimeout` with no timeout (`waitTimeoutMs` gives -1) until an event arrives. A test (`tests/core/test_idle_rest.cpp`) drives about 45 built-in widgets, alone and together, through hover, press, fling, bounce, toast, tooltip and menu cases and requires each to reach rest. The documented exceptions are the only things that keep a window awake:

- the caret blink of a focused `TextField` or `TextEdit` (a timer, so the loop wakes at the blink interval, not every frame);
- a looping animated skin that is drawn;
- an indeterminate `ProgressBar`;
- an endless animation the app started (`repeat(-1)`), which stops asking for frames when it is stopped, paused or finished, and holds still under `reducedMotion()`;
- a time-driven effect (`Effects::timeDriven`, such as a `Wobble` deform) while it is drawn. It counts as an endless animation the app started: the app opts into it by drawing it, and it asks for frames for as long as it is drawn.

If a screen of yours burns frames at rest, look for one of these. iOS needs no display-link pause, because `wb::App` does not use SDL's animation callback. The extended smoke (section 9) checks it: on Android the smoke app, left alone, draws no frame for 5 s, then a tap draws again; on iOS it checks the 5 s with no frame only.

**Memory.** On `Lifecycle::LowMemory` (Android `onTrimMemory`, iOS memory warning) `wb::App` calls `Context::trimMemory()` before your handler, logs `wb::App: low memory, freed ...` and keeps the report in `App::lastTrim()` (a `MemoryTrimReport`: `textLayoutBytes`, `glyphPages`, `glyphBytes`, `imagePixelBytes`, `rendererBytes`, `total()`). It frees:

- the text layout cache (`textCache()`);
- the glyph atlas pages that the last painted frame of no window draws from (`FontProvider::trimMemory(std::span<const TextureId> inUse)`; pages in use stay, so the last frame can be drawn again unchanged);
- the CPU copy of every texture that has a reloader (below);
- the renderer's offscreen layer and pool textures (`RendererBackend::trimMemory()`; the SDL3 and Vulkan renderers implement it, a custom one frees nothing by default).

SDL 3.4.22 turns every Android `onTrimMemory` into `LowMemory`, whatever its level, including the `TRIM_MEMORY_UI_HIDDEN` that comes each time the app goes to the background (HOME), so an Android app trims on every backgrounding, not only under memory pressure. It never renders and never reloads. It requests a redraw (unless suspended), and the next frame looks the same: it lays out text and renders its layers again. A second trim with nothing in between frees 0. It must run on the host thread between frames, never inside paint or layout; `wb::App` calls it from its lifecycle path, which is outside both.

An app that keeps decoded images on the CPU can let the trim drop them. Register a reloader that gives the pixels back:

```cpp
ctx.setTextureReloader(id, [path]() -> std::optional<std::vector<std::byte>> {
    return decodeToRgba(path);  // the texture's full pixels, the same size and format as createTexture got
});
```

The reloader runs on the host thread whenever something needs the pixels again (`resume()` after a device loss, `resume()` replaying a change made while suspended, `setRenderer`, and an `updateTexture` that does not cover the whole texture). It must not create, update or destroy textures. If it returns `nullopt`, the wrong number of bytes, or throws, the texture becomes fully transparent at the same size, and `Context::textureReloadFailed` (`Signal<TextureId>`) is emitted once for that texture, in the next `update()` (a failure while the window is idle waits for the next update, and is emitted even if the texture was destroyed by then); `wb::App` logs it as a warning (`wb::App: texture <id> could not be reloaded; it is blank`). A later trim may drop the copy again, and a later reload tries again, but the signal fires only for the first failure. Unknown ids, external textures and the built-in white texture (`TextureId{1}`) are ignored. An empty function removes the reloader.

An embedded host (the [embedding guide](embedding-sdl3.md)) calls `ctx.trimMemory()` itself on its own low-memory signal; `wb::App` does it only for SDL's `LowMemory`.

The GPU's own idle eviction (`GpuCore::evict`, which releases layer textures that are old enough) runs while frames are drawn. A window at rest draws none, so while idle the only trim is `LowMemory`.

## 19. Files on phones

**App storage.** On Android and iOS `FileSystem::places()` starts with the app's own storage, from `phonePlaces()`: Android `Documents` (SDL's internal storage path) and `Cache` (SDL's cache path); iOS `Documents` (the sandbox's) and `Cache` (`Library/Caches`). What SDL then reports follows, without a user folder already listed (so iOS's Documents does not appear twice). That is often only `/`, which an app cannot list.

**System pickers.** `openFileDialog` asks `FileSystem::showSystemPicker` first. On the desktop it returns false and the WidgetBox dialog opens, as before. On Android and iOS `wb::App` wires the platform's picker in, one request at a time (a second request while one is open is declined), and `done` runs on the host thread (the one that runs the Context), through `Context::post`. If the Context is gone by then the answer is dropped.

| Mode | Android (Storage Access Framework, through SDL's file dialog) | iOS (`UIDocumentPickerViewController`) |
|---|---|---|
| `Open` | `ACTION_OPEN_DOCUMENT`; every filter's extensions, as MIME types (see below) | the picker for the selected filter's types (`UTType` of each extension) |
| `OpenMultiple` | the same, with multiple selection | the same, `allowsMultipleSelection` |
| `Save` | DocumentsUI with `defaultName` filled in as the file name; DocumentsUI handles a name that already exists | the picker for a folder (it has no name field); the answer is `<folder>/<name>`, see below |
| `SelectFolder` | declined (it needs a tree-URI file system) | the picker for one folder |

**iOS Save.** `name` is `defaultName` when no file or folder of that name is in the picked folder. With `FileDialogOptions::confirmOverwrite` (the default) a taken name is never overwritten: the answer is the first free `<stem> (1)<ext>`, `<stem> (2)<ext>`, ... (the extension starts at the last dot, unless the name starts with it: `notes.txt` gives `notes (1).txt`, `.profile` gives `.profile (1)`), as DocumentsUI does. With `confirmOverwrite = false` the answer is `<folder>/<defaultName>` and replaces an existing file. A `defaultName` that is not a plain file name (empty or blank, `.`, `..`, or containing `/` or `\`) is declined, so it can never leave the picked folder.

"Declined" means `showSystemPicker` returns false and the WidgetBox dialog opens. The Android picker also declines when SDL reports an error while starting it (no activity to pick with, such as during an activity re-creation, or another SDL dialog open). An error after the picker is showing, and a cancel, give `accepted = false` with no paths. **Filters.** On iOS only the selected filter counts (`FileDialogOptions::filterIndex`): its extensions (`*.png` becomes `png`) become `UTType`s, and a filter with `*` or no patterns allows any type. On Android the picker offers the union of every filter, not the selected one: SDL passes all of them to the activity, which merges their MIME types. Android filters by MIME type, so an extension Android does not know (such as `*.scene`) is dropped, and when none is known, or one filter is `*` or has no patterns (an "All files" entry, say), the picker shows every file. Check the extension of what you get back.

**What the paths are.** On Android a picked file's path is a `content://` URI, not a file path. Open it with `sdl3::readFile` or `sdl3::writeFile`, never with `<filesystem>`, `fopen` or path arithmetic (do not join, split or strip it). `sdl3::writeFile(path, bytes)` writes the whole file through `SDL_IOFromFile(path, "wb")`, so it takes a plain path or a `content://` URI. It replaces the contents, creates no folder, is not atomic (a failure can leave a partial file) and returns false on failure. On iOS the picker answers real file paths. Each picked URL gets `startAccessingSecurityScopedResource` and the access is never stopped, so plain file I/O on that path, and inside a picked folder, works until the process exits. Do not keep the paths across launches: the access is not remembered.

The iOS picker is modal in presentation: a swipe down or a tap outside the sheet does not dismiss it, so it closes only through its Cancel button (not accepted, no paths) or a pick. Without this a swipe could leave the request unanswered and every later one declined. A `FileSystem` made outside `wb::App` has no Context to post to and declines everything.

**Minifying with R8.** `WidgetBoxActivity.setNextDocumentTitle` (in `platform/android`) is called by name from native code to pass the default file name to SDL, which does not pass it itself. An app that minifies with R8 must keep it, the native entry points of `WidgetBoxNative`, and the accessibility classes `WidgetBoxSurface` and `WidgetBoxAccessibility` too: add `-keep class org.widgetbox.app.** { *; }` to its ProGuard rules, which covers all four until the project ships a consumer rule (without it a Save opens with no suggested name, or the native module fails to bind). SDL's own Java needs its own keep rules: SDL ships them as `android-project/app/proguard-rules.pro`, which `platform/android` does not use, because its build does not minify. Copy them too.

`done` and what it captures can be destroyed on the picker's own thread (Android's UI thread, iOS's main thread) if the answer arrives after the Context is gone. Do not capture something that must be destroyed on the host thread.

See also: [gestures guide](gestures.md), [accessibility guide](accessibility.md), [theming guide](theming.md) and [packaging guide](packaging.md).
