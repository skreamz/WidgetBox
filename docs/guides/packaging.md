# Packaging an app: icons, signing and store builds

`wb_add_app` (`cmake/WidgetBoxApp.cmake`) turns one call into a desktop executable, an Android app and an iOS app. It has keywords and targets that make the result ready for a store: an icon, a build number, orientations, permissions, signing, and the packages themselves (`.apk`, `.aab`, `.xcarchive`, `.ipa`). This guide is the reference for them. [Mobile](mobile.md) covers the entry point, the build and the lifecycle; this guide starts where the app runs.

```cmake
wb_add_app(my_app SOURCES main.cpp
  BUNDLE_ID com.example.myapp DISPLAY_NAME "My App" VERSION 1.2.0 BUILD_NUMBER 7
  ICON assets/icon.svg ICON_BACKGROUND "#102030"
  ORIENTATIONS portrait
  PERMISSIONS internet "camera:Scans the code"
  ANDROID_KEYSTORE /secure/upload.jks ANDROID_KEY_ALIAS upload
  IOS_TEAM ABCDE12345)
```

Every keyword but `SOURCES` is optional, and without `ICON` no icon tool is built or needed. A store build needs `BUNDLE_ID` (section 1).

## 1. What `wb_add_app` produces per platform

| Platform | Result |
|---|---|
| Desktop | An executable; on Windows a GUI-subsystem one (`WIN32_EXECUTABLE`) unless `CONSOLE` (section 5). With `ICON`: a window icon, and on Windows the executable's icon resource. On a host build of WidgetBox's source tree it also generates the app's Android Gradle project and the targets below (section 3). |
| Android (cross build) | A shared library `lib<target>.so` that the Gradle project's native build compiles. |
| iOS | A `MACOSX_BUNDLE` app for iPhone and iPad (iOS 15.0 and later). With the Xcode generator also `<target>_xcarchive` and `<target>_ipa`. |

The keywords, with the platforms they affect:

| Keyword | Platforms | Default | Rule |
|---|---|---|---|
| `SOURCES` | all | required | The sources. The one that defines `main` includes `<widgetbox/main.hpp>`. |
| `BUNDLE_ID` | iOS, Android | `org.widgetbox.<name>`, with a warning | Must be valid as an iOS bundle id and an Android package: two or more dot-separated parts, each a letter followed by letters and digits, no Java keyword. Anything else is a configure error. It is the app's store identity, so store builds need your own (below). |
| `DISPLAY_NAME` | iOS, Android | the target name | The name under the icon, kept exactly (spaces, quotes, `@`, `%` and the like are escaped for the Info.plist and the Android string resource). |
| `VERSION` | iOS, Android | `PROJECT_VERSION`, else `1.0` | Android `versionName` is the whole string. iOS `CFBundleShortVersionString` uses the first three numeric parts (a longer version is truncated, with a warning). |
| `BUILD_NUMBER` | iOS, Android | 1 on Android; on iOS the short version | An integer from 1 to 2100000000 (Play's limit). Android `versionCode`; iOS `CFBundleVersion` when given. Raise it for every upload. |
| `ASSETS <dir>` | all | none | Files reachable through `wb::sdl3::readFile`. See [mobile](mobile.md), section 2. |
| `ICON <png\|svg>` | all | none | The app icon (section 2). The path is relative to the calling directory. |
| `ICON_BACKGROUND <#RRGGBB\|image>` | all with `ICON` | `#FFFFFF` | A colour or a second image (section 2). |
| `ORIENTATIONS <portrait\|landscape>...` | iOS, Android | both | `portrait`, `landscape` or both. Each may appear once. |
| `PERMISSIONS <name[:reason]>...` | iOS, Android | none | Section 6. |
| `ANDROID_SOFT_INPUT <resize\|pan>` | Android | `resize` | The activity's `windowSoftInputMode`: `adjustResize` or `adjustPan`. A game that pans instead of shrinking its window uses `pan`. |
| `ANDROID_CONFIG_CHANGES <name>...` | Android | none | More `android:configChanges` names for the activity, appended to WidgetBox's list. WidgetBox already lists everything but `mcc`, `mnc` and `resourcesUnused` (a name it lists is accepted and not repeated). From targetSdk 26 Android never re-creates the activity for `mcc` or `mnc`, so listing them changes nothing; in practice only `resourcesUnused` and a call of `Activity.recreate()` re-create it, which the app survives ([Mobile guide](mobile.md), section 3). An unknown or repeated name stops the configure. |
| `ANDROID_KEYSTORE <path>` and `ANDROID_KEY_ALIAS <alias>` | Android | none | The release signing key (section 3). Each needs the other. |
| `IOS_TEAM <id>` and `IOS_PROFILE <name>` | iOS | `WIDGETBOX_IOS_TEAM`, none | The development team, and a provisioning profile for manual signing (section 4). `IOS_PROFILE` needs a team. |
| `CONSOLE` | Windows | off | A console-subsystem executable instead of a GUI one (section 5). No effect elsewhere. |
| `DESKTOP_ONLY` | desktop | off | A desktop tool built in the same tree as phone apps (an editor, a converter). It is the same executable and icon as without it, but a host build generates no Android project and no `<target>_apk_debug`, `<target>_apk` or `<target>_aab`, and an Android or iOS build of it is a `FATAL_ERROR`: guard the call (`if(NOT ANDROID AND NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")`) to skip the app on phones. |

**`BUNDLE_ID` and the stores.** An Android package name and an iOS bundle id are global identities: an update with another id is another app, and the default `org.widgetbox.<name>` is WidgetBox's namespace (two developers with a target called `game` would both get `org.widgetbox.game`). So without `BUNDLE_ID`:

- signing for a store is a configure error: `ANDROID_KEYSTORE`, `IOS_TEAM`, or `WIDGETBOX_IOS_TEAM` in an iOS build;
- the store targets `<target>_apk`, `<target>_aab`, `<target>_xcarchive` and `<target>_ipa` exist but fail when built, naming the missing `BUNDLE_ID`;
- the desktop executable, `<target>_apk_debug` and phone debug builds use the default, and Android and iOS builds (and a host build that generates the app's Android project) print a warning.

The default is `org.widgetbox.<name>`: the target without a leading `widgetbox_`, lowercased, with every character but `a`-`z` and `0`-`9` removed, prefixed with `app` when it then starts with a digit, is empty or is a Java keyword.

Orientation: on Android the manifest gets `sensorPortrait` or `sensorLandscape` (and the app tells SDL the same), on iOS the `Info.plist` arrays. When not every orientation is allowed the iOS app is `UIRequiresFullScreen`, because iPad multitasking demands all four.

## 2. Icons

`ICON` is one source image, the full artwork:

- **Square.** A source that is not square is an error.
- **PNG or SVG.** Use a PNG of 1024 px or more, or an SVG. The largest icon made is 1024 px (iOS), so a smaller PNG is upscaled and the tool warns.
- **The background.** `ICON_BACKGROUND` is a `#RRGGBB` colour (default `#FFFFFF`) or a second image that fills the layer.

What each platform gets:

| Platform | Result |
|---|---|
| iOS | The artwork full-bleed, flattened onto the background and written as RGB PNGs without an alpha channel (the App Store rejects one, ITMS-90717, even when every pixel is opaque), as an `AppIcon` asset catalog for every iPhone, iPad and marketing size. |
| Android | An adaptive icon: the background layer, the artwork as the foreground, and the foreground again as the monochrome layer (themed icons). With `minSdk` 26 every launcher reads adaptive icons, so no legacy PNG icons are made. |
| Windows | `icon.ico` (16 to 256 px) as the executable's icon resource. |
| Every desktop | A 256 px PNG embedded in the executable and set with `wb::sdl3::setAppIcon` (`SDL_SetWindowIcon`) before `main`. On macOS that is the Dock icon while the app runs. |

**The safe zone.** An Android launcher masks the 108 dp adaptive layers to a circle, a squircle or another shape, so the foreground is scaled to 66/108 of the layer and centred; the rest is cropped by some masks. Keep the artwork's important content inside the middle of the source, and give it a transparent border if it should not be cropped. On iOS and desktop the artwork fills the icon.

**The tool.** The icons are made by `widgetbox_icon` (`tools/icon`), a host program run at build time. Which one runs, in order:

1. `WIDGETBOX_ICON_TOOL`, a cache entry or variable naming a prebuilt executable.
2. In a native (not cross-compiled) build of WidgetBox's own tree, the `widgetbox_icon` target.
3. Otherwise a nested build, made at configure time in `<build>/_wb_icon_host` with no toolchain file, so it runs on the build machine. This is the path of every cross build (Android, iOS) and of every consumer of an installed WidgetBox. Under the Xcode generator the nested build uses Unix Makefiles. If it fails the configure stops and names `WIDGETBOX_ICON_TOOL`.

`ICON` on iOS needs the Xcode generator: the asset catalog has to exist when the project is generated.

**The targets.** Each set is the target `<t>_icons_<set>` (`desktop`, `ios` or `android`), and `<t>_icons` builds every set of the app. The app depends only on its own build's set, `desktop` or `ios`; the Android set belongs to the generated Gradle project, and only its store targets (section 3) depend on it, so a desktop build never makes Android icons. In WidgetBox's own tree `widgetbox_icon` is built by `ALL` only with the tests (`WIDGETBOX_BUILD_TESTS`); otherwise it is built when an icon rule needs it.

## 3. Android

### The generated project and its targets

A native (not cross-compiled) configure of a project that includes WidgetBox's source tree (`add_subdirectory` or FetchContent) writes, for each app `<t>`, a complete Gradle project in `<build>/wb-android/<t>` and these targets (none is built by `ALL`):

| Target | Writes | Gradle task |
|---|---|---|
| `<t>_apk_debug` | `<build>/packages/<t>-debug.apk` | `assembleDebug` |
| `<t>_apk` | `<build>/packages/<t>.apk` | `assembleRelease` |
| `<t>_aab` | `<build>/packages/<t>.aab` | `bundleRelease` |

```sh
cmake -S . -B build -G Ninja
cmake --build build --target my_app_aab
```

Each target runs `platform/android/gradlew` on the generated project (`tools/android/gradle.cmake`). Extra Gradle arguments go in the environment variable `WB_GRADLE_ARGS`; CI sets `--no-daemon`. The targets use the terminal, so a Ninja build runs one Gradle build at a time. The project is regenerated by every configure: do not edit it.

The project exists only for a source build. A `find_package(WidgetBox)` consumer gets no Android targets, because an Android build needs WidgetBox's sources (see [mobile](mobile.md), section 2). The generation can be turned off with the cache option `WIDGETBOX_ANDROID_PACKAGING` (default ON when not cross-compiling).

### Requirements and cache variables

- The Android SDK with NDK `30.0.16248370`, platform `android-36` and build-tools `36.0.0`; JDK 17 (`JAVA_HOME`, or `java` on `PATH`); Ninja. The configuring CMake, which must be 3.30 or later, is the only CMake used: the generated project names it by its absolute path, both as the native build's CMake (`local.properties` `cmake.dir`) and for fetching SDL, so no CMake on `PATH` is needed.
- `WIDGETBOX_ANDROID_SDK`: the SDK (`local.properties` `sdk.dir`). Default: `$ANDROID_SDK_ROOT`, else `$ANDROID_HOME`, else `$HOME/Android/Sdk` (on Windows `%LOCALAPPDATA%\Android\Sdk`, Android Studio's default). The store target fails with a clear message when it does not exist.
- `WIDGETBOX_ANDROID_ABIS`: the ABIs built. Default `arm64-v8a;x86_64`. Play wants `arm64-v8a`; add `armeabi-v7a` only if you support 32-bit devices.
- `WIDGETBOX_ANDROID_CMAKE_ARGS`: extra arguments of the native configure (below).
- `WIDGETBOX_ANDROID_PACKAGING`: see above.

SDL's Java glue and C code come from one pinned tarball, fetched once per build into `<build>/wb-android/_sdl`.

### `WIDGETBOX_ANDROID_CMAKE_ARGS`

Gradle configures your `CMakeLists.txt` again, for Android. WidgetBox always passes `-DANDROID_STL=c++_static`, `-DCMAKE_CXX_SCAN_FOR_MODULES=OFF`, `-DCMAKE_DISABLE_FIND_PACKAGE_SDL3=ON` and the fetched SDL's directory, for a FetchContent consumer the WidgetBox source directory (see "Your own app (FetchContent)" below), then `WIDGETBOX_ANDROID_CMAKE_ARGS`.

- When WidgetBox is the top-level project, the default is `-DWIDGETBOX_BUILD_TESTS=OFF;-DWIDGETBOX_INSTALL=OFF;-DWIDGETBOX_BUILD_MOBILE_SMOKE=<value of WIDGETBOX_BUILD_MOBILE_SMOKE>`. The cache keeps the value from the first configure: changing `WIDGETBOX_BUILD_MOBILE_SMOKE` later does not change it, so set `WIDGETBOX_ANDROID_CMAKE_ARGS` too.
- **When your project adds WidgetBox (it is not top-level), the default is empty.** Put your own `-D` options for the native build in it, for example `-DMY_OPTION=ON`. They are passed to the native configure only.

### Your own app (FetchContent)

```cmake
cmake_minimum_required(VERSION 3.30)
project(MyGame VERSION 1.2.0 LANGUAGES CXX)
include(FetchContent)
FetchContent_Declare(WidgetBox GIT_REPOSITORY <url> GIT_TAG <tag>)
FetchContent_MakeAvailable(WidgetBox)
wb_add_app(my_game SOURCES main.cpp ICON icon.svg BUILD_NUMBER 7
  ANDROID_KEYSTORE /secure/upload.jks ANDROID_KEY_ALIAS upload)
```

Configure on a desktop and build `my_game_aab`. The native build is the project's own top-level `CMakeLists.txt`, so the app is compiled again for Android with the options above.

That configure runs your `FetchContent_Declare` again, once per ABI and variant. So that it does not clone WidgetBox again (inside Gradle, needing the network, and maybe at another revision than the one that generated the project), the generated project points it at the WidgetBox sources this configure used. When WidgetBox's source directory is in FetchContent's default layout, `<FETCHCONTENT_BASE_DIR>/<name>-src` (`<build>/_deps/widgetbox-src` for the declaration above), the native configure gets `-DFETCHCONTENT_SOURCE_DIR_<NAME>=<that directory>` automatically, `<NAME>` being the declared name in upper case (`FETCHCONTENT_SOURCE_DIR_WIDGETBOX`). In any other layout (a `SOURCE_DIR` of your own, say), pass it yourself:

```sh
cmake -S . -B build -G Ninja \
  "-DWIDGETBOX_ANDROID_CMAKE_ARGS=-DFETCHCONTENT_SOURCE_DIR_WIDGETBOX=/path/to/widgetbox"
```

`WIDGETBOX_ANDROID_CMAKE_ARGS` comes last, so it also overrides the automatic one.

CI checks the closest case it has: the `android-store` job builds `tests/packaging/consumer`, an app outside this project that adds WidgetBox with `add_subdirectory` (its `WIDGETBOX_SOURCE` reaches the native configure through `WIDGETBOX_ANDROID_CMAKE_ARGS`, passed by `tools/ci/run.cmake`), into a debug APK. No CI job builds a FetchContent consumer; the automatic argument is covered by a script-mode test (`widgetbox_android_fetchcontent_arg`).

### Signing

A debug build (`<t>_apk_debug`) needs no signing settings. A release build (`_apk`, `_aab`) needs an explicit `BUNDLE_ID` (section 1) and is signed like this:

- With no keystore at all, it is signed with the debug key. It builds and installs, and is not accepted by Google Play.
- With a keystore, all of it must be set, or Gradle fails naming what is missing (never a value).

The key and the passwords:

| Setting | Source |
|---|---|
| Keystore file | the environment variable `WB_ANDROID_KEYSTORE`, else the `wb_add_app` keyword `ANDROID_KEYSTORE` |
| Key alias | the environment variable `WB_ANDROID_KEY_ALIAS`, else the `wb_add_app` keyword `ANDROID_KEY_ALIAS` |
| Keystore password | `WB_ANDROID_KEYSTORE_PASSWORD`, else `storePassword` in the properties file |
| Key password | `WB_ANDROID_KEY_PASSWORD`, else `keyPassword` in the properties file |

The properties file is the one named by `WB_ANDROID_SIGNING_PROPERTIES`, in `java.util.Properties` format:

```
storePassword=...
keyPassword=...
```

The passwords are read by Gradle only. They are never in `CMakeLists.txt`, the CMake cache, the generated files or a log. Keep the properties file out of the repository.

A relative `WB_ANDROID_KEYSTORE` is resolved against `<build>/wb-android/<t>/app`, because Gradle reads it from there. Use an absolute path. (A relative `ANDROID_KEYSTORE` in `CMakeLists.txt` is resolved against the calling directory at configure time.)

Generate an upload key once, and keep it safe:

```sh
keytool -genkeypair -keystore upload.jks -storetype PKCS12 -alias upload \
  -keyalg RSA -keysize 2048 -validity 10000
```

**Play App Signing.** With Play App Signing (the default for new apps) Google holds the app signing key that signs what users install, and you sign your uploads with an upload key. The upload key is the one above: if you lose it, you ask Play to reset it, and users are not affected. The app signing key is never on your machine. Upload the `.aab`; the `.apk` is for side-loading and testing.

### The old way

The legacy `platform/android` project, with its `wbApps` map (`mobile.md`, section 2), still builds, and the repository's own device tests do not use it any more. A new app should use the generated project.

## 4. iOS

### Configure and targets

Configure with the Xcode generator for a device:

```sh
cmake -S . -B build-ios -G Xcode -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT=iphoneos \
  -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=15.0 \
  -DWIDGETBOX_BUILD_TESTS=OFF -DWIDGETBOX_INSTALL=OFF
cmake --build build-ios --config Release --target my_app_ipa
```

With the Xcode generator each app gets two targets (not built by `ALL`), which run `tools/ios/archive.cmake`:

| Target | Writes |
|---|---|
| `<t>_xcarchive` | `<build>/packages/<t>.xcarchive` (`xcodebuild archive`, Release, for generic iOS devices) |
| `<t>_ipa` | `<build>/packages/<t>.ipa`, after the archive |

Notes:

- `wb_add_app` sets the project-wide `CMAKE_XCODE_ATTRIBUTE_SKIP_INSTALL=YES` (deferred to the end of the top-level directory), unless your project set it, and each app sets its own back to NO: an archive that holds anything but the app is a generic archive that cannot be exported. **A project that archives its own plain `MACOSX_BUNDLE` target, not made by `wb_add_app`, must set `CMAKE_XCODE_ATTRIBUTE_SKIP_INSTALL` itself.**
- The nested `xcodebuild archive` writes its products into the outer build tree (`<build>/wb-ios-archive/<t>`). **Do not run two `_xcarchive` targets in parallel.**
- Other generators (Makefiles, Ninja) can build the app, but get no `_xcarchive` and `_ipa`.
- An app without `BUNDLE_ID` gets both targets, but they fail when built (section 1).

### Unsigned and signed

- **Unsigned** (no team): the archive is built with `CODE_SIGNING_ALLOWED=NO` and the `.ipa` is a zip of `Payload/<t>.app`. It runs on nothing and cannot go to the store. It proves that the app builds for devices, and is what CI builds.
- **Signed** (`IOS_TEAM <id>`, or `-DWIDGETBOX_IOS_TEAM=<id>`): Xcode signs the app and the `.ipa` is exported with `xcodebuild -exportArchive` and a generated `ExportOptions.plist` (method `app-store-connect`; it holds no secret).
  - **Automatic signing** (a team, no profile): Xcode picks the certificate and profile. The script passes `-allowProvisioningUpdates`, which needs an Xcode account signed in, or, on a headless runner, an App Store Connect API key set up for `xcodebuild`. Without either, the build fails when Xcode needs to create a profile.
  - **Manual signing** (`IOS_PROFILE <name>` too): Release signs with that provisioning profile and the `Apple Distribution` identity; the other configurations keep automatic development signing. The certificate and its private key must be in the keychain, and the profile installed. `IOS_PROFILE` has an effect on Release only, which is the archive's configuration.

### Adding the Apple account later needs only CI secrets

The `ios-store` job builds unsigned. When there is an Apple Developer account, signing needs no change to `CMakeLists.txt`: a CI step would read these four secrets, import the certificate into a temporary keychain, install the profile, and configure with `-DWIDGETBOX_IOS_TEAM=$WB_IOS_TEAM` (and pass `IOS_PROFILE` or let automatic signing pick):

- `WB_IOS_TEAM`: the team id.
- `WB_IOS_PROFILE`: the provisioning profile's name.
- `WB_IOS_CERT_P12_BASE64`: the distribution certificate with its private key, as a base64-encoded `.p12`.
- `WB_IOS_CERT_PASSWORD`: that file's password.

No such step exists yet (see the known limits).

### The manual per-release check

CI never signs. Before each release, on a Mac with the account: build `<t>_ipa` with the team and profile, check that `codesign -dvv` of the app inside the archive shows the right team and `Apple Distribution`, that `xcodebuild -exportArchive` produced an `.ipa`, and upload it with Transporter or `xcrun altool` to App Store Connect, then install the TestFlight build on a device. The device checklist ([mobile](mobile.md), section 10) applies to that build.

## 5. Desktop

**Windows: a GUI app by default.** `wb_add_app` sets `WIN32_EXECUTABLE`, so starting the app opens no console window of its own. `<widgetbox/main.hpp>` (which exactly one source, the one that defines `main(int, char**)`, includes) supplies SDL's `WinMain`, which calls your `main(argc, argv)`; without it the link fails (MSVC: LNK2019 unresolved external symbol `WinMain`; MinGW: undefined reference to `WinMain`). Output still works where it is captured:

- `printf` and `std::cout`/`std::cerr` reach a pipe or file the app was started with (a script's redirection, `ctest`, CI); from Explorer or a shortcut they go nowhere.
- `SDL_Log` (and the App's own log lines) always goes to the debugger (`OutputDebugString`), and to stderr when the process that started the app has a console: a terminal, or `ctest` or `cmake -P` running in one. A launcher without a console gets nothing on stderr from `SDL_Log`.

**Console child processes.** A console program the app starts (a language server such as clangd through `ProcessLauncher` and `LspClient`) opens a console window of its own when the app has no console, which is the case when a GUI-subsystem app is started from Explorer or a shortcut (started from a terminal, the child shares that terminal's console). This is a known limit for 1.0. To avoid it, build the app with `CONSOLE` (then the app and its children share one console window), or start a child that is not a console program.

Pass `CONSOLE` for a console-subsystem executable: a command-line tool, or an app that should log to a console of its own (Windows opens one when it is started from Explorer). `CONSOLE` has no effect on other platforms.

```cmake
wb_add_app(my_converter SOURCES main.cpp DESKTOP_ONLY CONSOLE)
```

`ICON` also gives the desktop app an icon:

- Every desktop: a 256 px PNG, embedded in the executable, is set as the window icon with `wb::sdl3::setAppIcon` (`<widgetbox/sdl3.hpp>`) before `main`. An app can call `setAppIcon` itself to use a different image.
- Windows: `icon.ico` as the executable's first icon resource, so Explorer shows it.

Limits: **there is no macOS `.app` bundle or `.icns` for desktop apps, and no Linux `.desktop` file.** On macOS the icon is the Dock icon while the app runs; on Linux it is the window's icon only. Making a bundle or a launcher entry is the application's installer's job.

## 6. Permissions

`PERMISSIONS` takes portable names, each written `name` or `name:reason`. The reason is the text iOS shows in the permission dialog.

| Name | Android permissions | iOS `Info.plist` key | Reason |
|---|---|---|---|
| `internet` | `INTERNET` | none | no |
| `camera` | `CAMERA` | `NSCameraUsageDescription` | required |
| `microphone` | `RECORD_AUDIO` | `NSMicrophoneUsageDescription` | required |
| `location` | `ACCESS_FINE_LOCATION`, `ACCESS_COARSE_LOCATION` | `NSLocationWhenInUseUsageDescription` | required |
| `bluetooth` | `BLUETOOTH_CONNECT`, `BLUETOOTH_SCAN` | `NSBluetoothAlwaysUsageDescription` | required |
| `vibrate` | `VIBRATE` | none | no |

A name that contains a `.` is a raw Android permission (`android.permission.WAKE_LOCK`): it is passed through on Android and ignored on iOS. It must be dot-separated parts of ASCII letters, digits and `_`, none starting with a digit (`^[A-Za-z_][A-Za-z0-9_]*(\.[A-Za-z_][A-Za-z0-9_]*)*$`); anything else is a configure error. A reason must not contain `;`, `[` or `]` (CMake lists cannot carry them); a `;` makes the rest look like another permission and fails with a hint.

**Requesting a permission at run time is the app's job.** The manifest and the `Info.plist` only declare it. Android 6 and later ask the user while the app runs, and iOS asks on first use; WidgetBox has no API for either yet.

## 7. CI

Pushes to `main` run the twelve jobs of CI and cost the usual CI minutes. The store builds are separate:

- **`nightly.yml`** runs every night at 03:17 UTC, and does nothing when `main` has not changed since the last completed nightly run, whatever that run's conclusion (the `gate` job). It calls `ci.yml` with `jobs: android,ios,android-store,ios-store` and the extended device steps on. **A failed nightly is not retried automatically** (that would repeat it every night on the same commit). Dispatch it by hand: `gh workflow run nightly.yml --ref main`. A dispatch always runs.
- **Dispatching the store jobs by name.** `ci.yml`'s `workflow_dispatch` takes a `jobs` input, a comma-separated list of job ids with no spaces. The store jobs run only when named, never for `all`:

  ```sh
  gh workflow run ci.yml --ref main -f jobs=android-store,ios-store
  ```

- **`android-store`** (`cmake -DJOB=android-store -P tools/ci/run.cmake`, also runnable locally; no device) builds the release `.aab` and `.apk` of the hello world and of the game UI (`arm64-v8a` and `x86_64`) through the generated project. Without a `WB_ANDROID_KEYSTORE` it signs with a throwaway key it generates (`CN=WidgetBox CI`, alias `wb`, 2-day validity, a random password that is never printed). `tools/android/check_package.cmake` then checks: the `.apk` verifies with `apksigner` and its signer is the throwaway key (not the debug key); the `.aab` verifies with `jarsigner`; `aapt2` reports the package name, `versionCode`, `versionName`, label, minimum SDK 26, target SDK 36, the native libraries per ABI and the icons; the `.aab` holds the manifest and each ABI's library. The job also builds the packaging fixture's debug APK (an app outside the repository's project, which adds WidgetBox with `add_subdirectory`).
- **`ios-store`** (macOS with Xcode only) configures for `iphoneos`, builds the unsigned `.xcarchive` and `.ipa` of the hello world and of the game UI, and `tools/ios/check_archive.cmake` checks their contents: the bundle id, versions, name, orientations, the icon (and that every PNG of the generated `AppIcon.appiconset` is RGB, without an alpha channel), the `arm64` executable and the `.ipa`'s payload.
- **The artifacts** (`android-store-packages` and `ios-store-packages`, kept 7 days) are for inspection only. **The Android ones are signed with the 2-day throwaway key and the iOS ones are unsigned: do not upload either to a store.**

To sign real releases in CI, set the `WB_ANDROID_*` variables from secrets; `android-store` then uses them as they are (and does not check the certificate's name).

## 8. The examples

- `widgetbox_hello_world` and `widgetbox_game_ui` are the mobile-ready examples: each has an icon, a bundle id and a generated Android project, and the nightly `android-store` and `ios-store` jobs package both (the game UI's `game_ui.wbtheme` is checked inside the package: `assets/` in the APK, `base/assets/` in the AAB, the `.app` root on iOS).
- `widgetbox_editor_shell` has an icon too but is `DESKTOP_ONLY`: a desktop tool, with no phone build and no store targets. An Android or iOS build of it is an error, so a project that also builds for phones guards the call.

- **On Vulkan.** An app that runs `wb::App` on Vulkan links `widgetbox::app_vulkan` too, a component of its own: `find_package(WidgetBox CONFIG REQUIRED COMPONENTS app_vulkan)`, or the target of that name in a source build. It brings `sdl3` and `vulkan`, needs Vulkan's headers to build and no loader, and is installed when both backends were built. `examples/CMakeLists.txt` links it to the game UI where the target exists. See the [Vulkan guide](vulkan.md), section 9.

## 9. Known limits

- There is no macOS `.app` bundle or `.icns` for desktop apps, and no Linux `.desktop` file.
- The icon tool built in a nested build is not rebuilt when its sources change. Delete `<build>/_wb_icon_host` (and re-run the configure) to rebuild it.
- A permission reason must not contain `;`, `[` or `]`.
- The signed iOS path (team, profile, `-exportArchive`) is not verified on CI; only the unsigned archive is.
- The generated Android project exists only in a source build of WidgetBox on a native host, not for `find_package` consumers and not in a cross build.
- The nested `xcodebuild archive` shares the outer build tree: do not run two `_xcarchive` targets in parallel.
- The store artifacts CI uploads are throwaway-signed (Android) or unsigned (iOS).
- Run-time permission requests are not provided.
- On Windows, a console child process (a language server) of a GUI-subsystem app started from Explorer opens its own console window (section 5).
- The `BUNDLE_ID` guard is on the CMake store targets: running `gradlew bundleRelease` on a generated project by hand still builds a release under the default id (unsigned for a store, since a keystore without `BUNDLE_ID` is a configure error).

See also: [phones guide](mobile.md), [gestures guide](gestures.md), [accessibility guide](accessibility.md) and [theming guide](theming.md).
