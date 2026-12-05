# CI job driver: every CI job's exact configure, build and test commands, runnable locally.
#
#   cmake -DJOB=<job> [-DCC=<c>] [-DCXX=<c++>] [-DBUILD_DIR=<dir>] [-DSKIP_DEVICE=ON] [-DEXTENDED=ON]
#         -P tools/ci/run.cmake
#
# JOB is one of default, shaders, lavapipe, tsan, nocode, docs, msvc, macos, libcxx, android, ios, ios-store,
# android-store, wine (see .github/workflows/ci.yml for which runner uses which; libcxx and wine
# are local only). BUILD_DIR defaults to build-ci-<JOB>; a relative BUILD_DIR resolves against the
# repository root. CC/CXX select the compilers for the Ninja jobs. Every command is echoed before
# it runs, and the first non-zero exit stops the job.
# libcxx is the local stand-in for the macos job: the default build with clang and libc++
# (CC/CXX default to clang/clang++).
# Non-GPU ctest runs on Linux unset DISPLAY and WAYLAND_DISPLAY, as on the runners, and every
# ctest run on Linux unsets DBUS_SESSION_BUS_ADDRESS and AT_SPI_BUS_ADDRESS, so no test reaches
# the real session or accessibility bus (the tests' own ENVIRONMENT_MODIFICATION does too).
#
# The nocode job builds the toolkit twice without parts of it: -DWIDGETBOX_CODE=OFF with SDL3 and
# the examples (so the WB_HAVE_CODE=0 paths of the examples and the mobile smoke app compile, and
# every core, text and SDL test passes without widgetbox::code; its consumer-install check asserts
# the install has neither the code component nor its headers), into BUILD_DIR; and
# -DWIDGETBOX_TEXT=OFF with widgetbox::code on (the module without its embedded font), into
# BUILD_DIR-notext, whose tests include the consumer-install check of that configuration.
#
# The docs job builds the API reference alone (no backends, no examples, no text or code module)
# with whatever doxygen is on PATH (it prints the version; CI puts the pinned release first), then
# runs widgetbox_docs_check (the build plus the undocumented-entry baseline gate) and the
# widgetbox_docs ctest tests (site, links, build, gate).
#
# The phone jobs build both mobile apps (the hello world and widgetbox_mobile_smoke) and the game
# UI example, and then run them on a device the job starts and stops itself; -DSKIP_DEVICE=ON
# builds only.
#   android  NDK r30 library build (arm64-v8a, widgetbox_vulkan included), then the APKs (x86_64)
#            of both apps, of widgetbox_vulkan_smoke and of widgetbox_game_ui with the Gradle
#            wrapper, copied to BUILD_DIR/<app>.apk, then tools/mobile/android_smoke.sh on its own
#            emulator (AVD widgetbox-test, emulator-5580; see the script), the Vulkan app in mode
#            vulkan, the game UI in mode game twice (its SDL3 host, then its Vulkan host). Needs
#            ANDROID_SDK_ROOT (default $HOME/Android/Sdk) with NDK 30.0.16248370, JAVA_HOME
#            (JDK 17), Ninja, and ANDROID_NDK_ROOT if the NDK lives elsewhere.
#   ios      (macOS with Xcode) Xcode-generator build for the iOS simulator (widgetbox_vulkan is
#            compiled too, never run), then tools/mobile/ios_smoke.sh on its own simulator device,
#            the game UI in mode game (its headless tour; no Vulkan host on iOS).
#   ios-store (macOS with Xcode only) Xcode-generator build for devices (iphoneos, arm64): builds
#            widgetbox_hello_world_ipa and widgetbox_game_ui_ipa (an unsigned archive,
#            packages/<app>.xcarchive, and its .ipa; tools/ios/archive.cmake) and checks each pair
#            with tools/ios/check_archive.cmake (the game UI also its theme asset, game_ui.wbtheme).
#            No device.
#   android-store (no device; runs locally too) the hello world's and the game UI's signed release
#            .aab and .apk (arm64-v8a and x86_64) through the host build's generated Gradle
#            projects, checked by tools/android/check_package.cmake (the game UI also its theme
#            asset, game_ui.wbtheme), then the packaging fixture (tests/packaging/consumer,
#            an app outside this project) builds consumer_one_apk_debug. When WB_ANDROID_KEYSTORE is
#            unset it signs with a throwaway key, BUILD_DIR/throwaway.jks (alias wb, 2-day validity,
#            CN=WidgetBox CI, a random password), passed to Gradle in the environment
#            (WB_ANDROID_KEYSTORE, WB_ANDROID_KEY_ALIAS, WB_ANDROID_KEYSTORE_PASSWORD,
#            WB_ANDROID_KEY_PASSWORD) and never printed; otherwise the caller's signing variables
#            are used as they are. Needs the android job's SDK (build-tools 36.0.0 too), JAVA_HOME
#            (JDK 17; keytool and jarsigner) and Ninja. WB_GRADLE_ARGS defaults to --no-daemon, so no
#            Gradle daemon outlives the job holding the passwords in its environment.
# The wine job (local only) cross-builds widgetbox_native_tests with MinGW-w64
# (tools/ci/mingw-w64.cmake, -static, without SDL3, Vulkan, the examples, code and the install) and
# runs it under Wine in a private prefix, BUILD_DIR/wineprefix (never ~/.wine). CI's msvc and
# MinGW jobs run the same tests on real Windows.
# -DEXTENDED=ON (the phone jobs only; the other jobs ignore it) adds the extended device steps,
# which CI runs only on a workflow_dispatch with the input `extended`: it sets the environment
# variable WB_SMOKE_EXTENDED=1 for the smoke scripts (the idle frame count, then the later 4d
# steps). Without it the variable is unset for them, whatever the caller's environment holds.

cmake_minimum_required(VERSION 3.30)

get_filename_component(_repo "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)

if(NOT JOB)
  message(FATAL_ERROR "usage: cmake -DJOB=<job> [-DCC=<c>] [-DCXX=<c++>] [-DBUILD_DIR=<dir>] [-DSKIP_DEVICE=ON] [-DEXTENDED=ON] -P tools/ci/run.cmake")
endif()
if(NOT BUILD_DIR)
  set(BUILD_DIR "build-ci-${JOB}")
endif()
get_filename_component(BUILD_DIR "${BUILD_DIR}" ABSOLUTE BASE_DIR "${_repo}")

get_filename_component(_cmake_bin_dir "${CMAKE_COMMAND}" DIRECTORY)
find_program(_ctest NAMES ctest HINTS "${_cmake_bin_dir}" NO_DEFAULT_PATH)
if(NOT _ctest)
  find_program(_ctest NAMES ctest REQUIRED)
endif()

# Echoes the command, runs it in the repository root, and stops the job if it fails.
function(wb_ci_run)
  set(_shown "")
  foreach(_arg IN LISTS ARGN)
    if(_arg MATCHES "[ |\"]")
      string(APPEND _shown " \"${_arg}\"")
    else()
      string(APPEND _shown " ${_arg}")
    endif()
  endforeach()
  message(STATUS "+${_shown}")
  execute_process(COMMAND ${ARGN} WORKING_DIRECTORY "${_repo}" RESULT_VARIABLE _rc)
  if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "[ci:${JOB}] command failed (${_rc}):${_shown}")
  endif()
endfunction()

set(_compilers "")
if(CC)
  list(APPEND _compilers "-DCMAKE_C_COMPILER=${CC}")
endif()
if(CXX)
  list(APPEND _compilers "-DCMAKE_CXX_COMPILER=${CXX}")
endif()

set(_release -G Ninja -DCMAKE_BUILD_TYPE=Release)
set(_ctest_env "")
set(_ctest_unset "")
set(_ctest_unset_dbus "")
if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
  # No display, and no real session or accessibility bus: the sdl3 tests' and example smokes' wb::App would
  # otherwise register on them (widgetbox_native_dbus brings its own private session).
  set(_ctest_unset --unset=DISPLAY --unset=WAYLAND_DISPLAY --unset=DBUS_SESSION_BUS_ADDRESS
    --unset=AT_SPI_BUS_ADDRESS)
  set(_ctest_env "${CMAKE_COMMAND}" -E env ${_ctest_unset})
  # The GPU run keeps the display but not the buses.
  set(_ctest_unset_dbus --unset=DBUS_SESSION_BUS_ADDRESS --unset=AT_SPI_BUS_ADDRESS)
endif()
# --no-tests=error: a label filter that matches nothing fails the job instead of passing it.
set(_ctest_default -LE gpu --output-on-failure --no-tests=error -j 4)

if(JOB STREQUAL "default" OR JOB STREQUAL "macos")
  set(_configure ${_release} ${_compilers})
elseif(JOB STREQUAL "libcxx")
  if(NOT CC)
    set(CC clang)
  endif()
  if(NOT CXX)
    set(CXX clang++)
  endif()
  set(_configure ${_release} -DCMAKE_C_COMPILER=${CC} -DCMAKE_CXX_COMPILER=${CXX}
    -DCMAKE_CXX_FLAGS=-stdlib=libc++ -DCMAKE_EXE_LINKER_FLAGS=-stdlib=libc++)
elseif(JOB STREQUAL "shaders")
  set(_configure ${_release} -DWIDGETBOX_CHECK_SHADERS=ON ${_compilers})
elseif(JOB STREQUAL "lavapipe")
  set(_configure -G Ninja -DCMAKE_BUILD_TYPE=Debug -DWIDGETBOX_USE_SYSTEM_DEPS=ON ${_compilers})
elseif(JOB STREQUAL "nocode")
  set(_configure ${_release} -DWIDGETBOX_CODE=OFF ${_compilers})
elseif(JOB STREQUAL "docs")
  find_program(_doxygen doxygen REQUIRED)
  wb_ci_run("${_doxygen}" --version)
  set(_configure ${_release} -DWIDGETBOX_BUILD_DOCS=ON -DWIDGETBOX_BUILD_TESTS=ON
    -DWIDGETBOX_BUILD_EXAMPLES=OFF -DWIDGETBOX_BACKEND_SDL3=OFF -DWIDGETBOX_BACKEND_VULKAN=OFF
    -DWIDGETBOX_TEXT=OFF -DWIDGETBOX_CODE=OFF -DWIDGETBOX_NATIVE=OFF ${_compilers})
elseif(JOB STREQUAL "tsan")
  set(_configure -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
    -DCMAKE_C_FLAGS=-fsanitize=thread -DCMAKE_CXX_FLAGS=-fsanitize=thread
    -DCMAKE_EXE_LINKER_FLAGS=-fsanitize=thread
    -DWIDGETBOX_BUILD_EXAMPLES=OFF -DWIDGETBOX_INSTALL=OFF ${_compilers})
elseif(JOB STREQUAL "msvc")
  if(CC OR CXX)
    message(FATAL_ERROR "[ci:msvc] CC/CXX are not used by the Visual Studio generator")
  endif()
  set(_configure -G "Visual Studio 18 2026" -A x64)
elseif(JOB STREQUAL "wine")
  if(CC OR CXX)
    message(FATAL_ERROR "[ci:wine] CC/CXX are not used: the wine job uses tools/ci/mingw-w64.cmake")
  endif()
  # A private Wine prefix in the build directory (created by the first run), never ~/.wine; no
  # debug output and no display. The toolchain file gives doctest's test discovery the same
  # (its CMAKE_CROSSCOMPILING_EMULATOR, with the prefix in the build directory). No Mono or Gecko
  # install and no debugger on a crash: WINEDLLOVERRIDES, set in the environment every command
  # below inherits (its ';' does not survive a command list).
  set(ENV{WINEDLLOVERRIDES} "mscoree,mshtml=;winedbg.exe=d")
  set(_wine_env WINEPREFIX=${BUILD_DIR}/wineprefix WINEDEBUG=-all)
  # -static: the executables need no MinGW runtime DLLs on Wine's path.
  set(_configure ${_release} "-DCMAKE_TOOLCHAIN_FILE=${_repo}/tools/ci/mingw-w64.cmake"
    -DCMAKE_EXE_LINKER_FLAGS=-static
    -DWIDGETBOX_BACKEND_SDL3=OFF -DWIDGETBOX_BACKEND_VULKAN=OFF -DWIDGETBOX_BUILD_EXAMPLES=OFF
    -DWIDGETBOX_CODE=OFF -DWIDGETBOX_INSTALL=OFF)
elseif(JOB STREQUAL "android" OR JOB STREQUAL "ios")
  if(CC OR CXX)
    message(FATAL_ERROR "[ci:${JOB}] CC/CXX are not used: the ${JOB} job uses the platform toolchain")
  endif()
  # The smoke scripts' extended device steps (see the top of the file); execute_process passes
  # the environment on.
  if(EXTENDED)
    set(ENV{WB_SMOKE_EXTENDED} 1)
    message(STATUS "[ci:${JOB}] extended device steps on (WB_SMOKE_EXTENDED=1)")
  else()
    unset(ENV{WB_SMOKE_EXTENDED})
  endif()
elseif(JOB STREQUAL "android-store")
  if(CC OR CXX)
    message(FATAL_ERROR "[ci:android-store] CC/CXX are not used: Gradle drives the NDK build")
  endif()
elseif(JOB STREQUAL "ios-store")
  if(NOT CMAKE_HOST_APPLE)
    message(FATAL_ERROR "[ci:ios-store] needs macOS with Xcode (xcodebuild archive)")
  endif()
  if(CC OR CXX)
    message(FATAL_ERROR "[ci:ios-store] CC/CXX are not used: the ios-store job uses the platform toolchain")
  endif()
else()
  message(FATAL_ERROR "unknown JOB '${JOB}' (default, shaders, lavapipe, tsan, nocode, docs, msvc, macos, libcxx, android, ios, ios-store, android-store, wine)")
endif()

set(_mobile_apps widgetbox_hello_world widgetbox_mobile_smoke)

# The project's version (project(WidgetBox VERSION x.y.z)): the store jobs' apps give no VERSION.
function(wb_ci_project_version out)
  file(STRINGS "${_repo}/CMakeLists.txt" _project_line REGEX "^project\\(WidgetBox VERSION ")
  if(NOT _project_line MATCHES "VERSION ([0-9]+\\.[0-9]+\\.[0-9]+)")
    message(FATAL_ERROR "[ci:${JOB}] no project(WidgetBox VERSION x.y.z) in CMakeLists.txt")
  endif()
  set(${out} "${CMAKE_MATCH_1}" PARENT_SCOPE)
endfunction()

if(JOB STREQUAL "android" OR JOB STREQUAL "android-store")
  if(DEFINED ENV{ANDROID_SDK_ROOT} AND NOT "$ENV{ANDROID_SDK_ROOT}" STREQUAL "")
    set(_sdk "$ENV{ANDROID_SDK_ROOT}")
  else()
    set(_sdk "$ENV{HOME}/Android/Sdk")
  endif()
endif()

if(JOB STREQUAL "android-store")
  # 1. Signing: the caller's keystore, else a throwaway one. keytool reads the passwords from the
  #    environment (-storepass:env), so they are on no command line either.
  set(_cert_cn "")
  if("$ENV{WB_ANDROID_KEYSTORE}" STREQUAL "")
    set(_keystore "${BUILD_DIR}/throwaway.jks")
    file(MAKE_DIRECTORY "${BUILD_DIR}")
    file(REMOVE "${_keystore}")
    string(RANDOM LENGTH 32 ALPHABET 0123456789abcdef _password)
    set(ENV{WB_ANDROID_KEYSTORE} "${_keystore}")
    set(ENV{WB_ANDROID_KEY_ALIAS} wb)
    set(ENV{WB_ANDROID_KEYSTORE_PASSWORD} "${_password}")
    set(ENV{WB_ANDROID_KEY_PASSWORD} "${_password}")
    unset(_password)
    set(_jdk_hints "")
    if(NOT "$ENV{JAVA_HOME}" STREQUAL "")
      set(_jdk_hints HINTS "$ENV{JAVA_HOME}/bin")
    endif()
    find_program(_keytool NAMES keytool ${_jdk_hints} REQUIRED)
    set(_cert_cn "WidgetBox CI")
    wb_ci_run("${_keytool}" -genkeypair -keystore "${_keystore}" -storetype PKCS12 -alias wb
      -keyalg RSA -keysize 2048 -validity 2 "-dname" "CN=${_cert_cn}"
      -storepass:env WB_ANDROID_KEYSTORE_PASSWORD -keypass:env WB_ANDROID_KEY_PASSWORD -noprompt)
    message(STATUS "[ci:${JOB}] signing with the throwaway key ${_keystore} (alias wb)")
  else()
    message(STATUS "[ci:${JOB}] signing with WB_ANDROID_KEYSTORE (its certificate's CN is not checked)")
  endif()
  if("$ENV{WB_GRADLE_ARGS}" STREQUAL "")
    set(ENV{WB_GRADLE_ARGS} --no-daemon)
  endif()

  # 2. The host build (Task 7's android job's options, both store ABIs), and the hello world's and
  #    the game UI's signed release bundles and APKs.
  wb_ci_run("${CMAKE_COMMAND}" -S . -B "${BUILD_DIR}/host" -G Ninja -DWIDGETBOX_BUILD_TESTS=OFF
    -DWIDGETBOX_BUILD_MOBILE_SMOKE=ON -DWIDGETBOX_INSTALL=OFF -DSDL_UNIX_CONSOLE_BUILD=ON
    "-DWIDGETBOX_ANDROID_SDK=${_sdk}" "-DWIDGETBOX_ANDROID_ABIS=arm64-v8a\\;x86_64")
  foreach(_target IN ITEMS widgetbox_hello_world_aab widgetbox_hello_world_apk
                           widgetbox_game_ui_aab widgetbox_game_ui_apk)
    wb_ci_run("${CMAKE_COMMAND}" --build "${BUILD_DIR}/host" --target ${_target})
  endforeach()

  # 3. Both packages' signatures, manifest values, icons and native libraries.
  wb_ci_project_version(_version)
  wb_ci_run("${CMAKE_COMMAND}"
    "-DAPK=${BUILD_DIR}/host/packages/widgetbox_hello_world.apk"
    "-DAAB=${BUILD_DIR}/host/packages/widgetbox_hello_world.aab"
    "-DSDK=${_sdk}" -DPACKAGE=org.widgetbox.hello -DVERSION_CODE=1 "-DVERSION_NAME=${_version}"
    "-DLABEL=WidgetBox Hello" "-DCERT_CN=${_cert_cn}" "-DABIS=arm64-v8a,x86_64" -DICON=ON
    -P tools/android/check_package.cmake)
  # The game UI: ASSETS copies the contents of examples/game_ui/assets, so the theme is a root
  # asset (assets/game_ui.wbtheme in the APK, base/assets/ in the AAB).
  wb_ci_run("${CMAKE_COMMAND}"
    "-DAPK=${BUILD_DIR}/host/packages/widgetbox_game_ui.apk"
    "-DAAB=${BUILD_DIR}/host/packages/widgetbox_game_ui.aab"
    "-DSDK=${_sdk}" -DPACKAGE=org.widgetbox.gameui -DVERSION_CODE=1 "-DVERSION_NAME=${_version}"
    "-DLABEL=WidgetBox Game UI" "-DCERT_CN=${_cert_cn}" "-DABIS=arm64-v8a,x86_64" -DICON=ON
    -DASSET=game_ui.wbtheme
    -P tools/android/check_package.cmake)

  # 4. An app outside this project: the packaging fixture, which adds WidgetBox with
  #    add_subdirectory. Its host configure compiles no app (an empty SDL3::SDL3); the native
  #    configure Gradle runs needs WIDGETBOX_SOURCE too (WIDGETBOX_ANDROID_CMAKE_ARGS), and builds
  #    against the real SDL that Gradle fetches.
  wb_ci_run("${CMAKE_COMMAND}" -S tests/packaging/consumer -B "${BUILD_DIR}/consumer" -G Ninja
    "-DWIDGETBOX_SOURCE=${_repo}" -DWB_FIXTURE_FAKE_SDL3=ON -DWIDGETBOX_TEXT=OFF
    -DWIDGETBOX_BACKEND_VULKAN=OFF "-DWIDGETBOX_ANDROID_SDK=${_sdk}" -DWIDGETBOX_ANDROID_ABIS=x86_64
    "-DWIDGETBOX_ANDROID_CMAKE_ARGS=-DWIDGETBOX_SOURCE=${_repo}")
  wb_ci_run("${CMAKE_COMMAND}" --build "${BUILD_DIR}/consumer" --target consumer_one_apk_debug)
  if(NOT EXISTS "${BUILD_DIR}/consumer/packages/consumer_one-debug.apk")
    message(FATAL_ERROR "[ci:${JOB}] no ${BUILD_DIR}/consumer/packages/consumer_one-debug.apk")
  endif()

  message(STATUS "[ci:${JOB}] passed")
  return()
endif()

if(JOB STREQUAL "android")
  if(DEFINED ENV{ANDROID_NDK_ROOT} AND NOT "$ENV{ANDROID_NDK_ROOT}" STREQUAL "")
    set(_ndk "$ENV{ANDROID_NDK_ROOT}")
  else()
    set(_ndk "${_sdk}/ndk/30.0.16248370")
  endif()
  set(_toolchain "${_ndk}/build/cmake/android.toolchain.cmake")
  if(NOT EXISTS "${_toolchain}")
    message(FATAL_ERROR "[ci:android] no NDK toolchain file: ${_toolchain}")
  endif()
  # NDK r30 is the only NDK verified (README); never test whatever ANDROID_NDK_ROOT points at.
  file(STRINGS "${_ndk}/source.properties" _ndk_rev REGEX "^Pkg\\.Revision")
  if(NOT _ndk_rev MATCHES "= *30\\.0\\.16248370$")
    message(FATAL_ERROR "[ci:android] ${_ndk} is not NDK 30.0.16248370 (${_ndk_rev})")
  endif()

  # 1. The library (widgetbox_vulkan too) and the app .so files with NDK Clang and every warning
  #    flag (-Werror).
  wb_ci_run("${CMAKE_COMMAND}" -S . -B "${BUILD_DIR}/ndk" -G Ninja
    "-DCMAKE_TOOLCHAIN_FILE=${_toolchain}" -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-26
    -DANDROID_STL=c++_static -DWIDGETBOX_BUILD_TESTS=OFF -DWIDGETBOX_BUILD_MOBILE_SMOKE=ON
    -DWIDGETBOX_INSTALL=OFF
    # CMake 4.5 finds the host's libstdc++.modules.json for the NDK compiler and scans std.cc;
    # the library uses no C++ modules.
    -DCMAKE_CXX_SCAN_FOR_MODULES=OFF)
  wb_ci_run("${CMAKE_COMMAND}" --build "${BUILD_DIR}/ndk")

  # 2. Gradle's CMake is the one running this script (wb.cmakeVersion below must match it). Only
  #    the legacy check (step 4) reads platform/android/local.properties.
  set(_local_properties "${_repo}/platform/android/local.properties")
  if(NOT EXISTS "${_local_properties}")
    get_filename_component(_cmake_dir "${_cmake_bin_dir}" DIRECTORY)
    message(STATUS "writing ${_local_properties} (sdk.dir=${_sdk}, cmake.dir=${_cmake_dir})")
    file(WRITE "${_local_properties}" "sdk.dir=${_sdk}\ncmake.dir=${_cmake_dir}\n")
  else()
    # An existing file must name this CMake too, or Gradle runs another one under this version.
    file(STRINGS "${_local_properties}" _cmake_dir_line REGEX "^cmake\\.dir=")
    string(REGEX REPLACE "^cmake\\.dir=" "" _cmake_dir "${_cmake_dir_line}")
    string(STRIP "${_cmake_dir}" _cmake_dir)
    file(REAL_PATH "${CMAKE_COMMAND}" _this_cmake)
    set(_their_cmake "")
    if(NOT _cmake_dir STREQUAL "" AND EXISTS "${_cmake_dir}/bin/cmake")
      file(REAL_PATH "${_cmake_dir}/bin/cmake" _their_cmake)
    endif()
    if(NOT _their_cmake STREQUAL _this_cmake)
      message(FATAL_ERROR "[ci:android] ${_local_properties} has cmake.dir='${_cmake_dir}', but "
        "this job runs ${CMAKE_COMMAND} (${CMAKE_VERSION}), which Gradle is told to use "
        "(-Pwb.cmakeVersion). Set cmake.dir to the directory that holds this CMake's bin/, or "
        "delete the file to have it written.")
    endif()
  endif()

  # 3. The host configure generates one Gradle project per app (<host>/wb-android/<app>/). The host
  #    build compiles no SDL (the targets below run the icon tool and Gradle), so the runner's lack
  #    of X11 and Wayland headers does not matter: SDL_UNIX_CONSOLE_BUILD says so. Each app's APK
  #    is built by its <app>_apk_debug target and copied out, so the device step finds it as before.
  wb_ci_run("${CMAKE_COMMAND}" -S . -B "${BUILD_DIR}/host" -G Ninja -DWIDGETBOX_BUILD_TESTS=OFF
    -DWIDGETBOX_BUILD_MOBILE_SMOKE=ON -DWIDGETBOX_INSTALL=OFF -DSDL_UNIX_CONSOLE_BUILD=ON
    "-DWIDGETBOX_ANDROID_SDK=${_sdk}" -DWIDGETBOX_ANDROID_ABIS=x86_64)
  foreach(_app IN LISTS _mobile_apps ITEMS widgetbox_vulkan_smoke widgetbox_game_ui)
    wb_ci_run("${CMAKE_COMMAND}" -E env WB_GRADLE_ARGS=--no-daemon
      "${CMAKE_COMMAND}" --build "${BUILD_DIR}/host" --target ${_app}_apk_debug)
    file(COPY_FILE "${BUILD_DIR}/host/packages/${_app}-debug.apk" "${BUILD_DIR}/${_app}.apk")
  endforeach()

  # 4. The legacy platform/android project (a wbApps map) still builds: build only, no device run.
  wb_ci_run("${_repo}/platform/android/gradlew" -p platform/android --no-daemon assembleDebug
    -Pwb.app=widgetbox_hello_world -Pwb.abis=x86_64 "-Pwb.cmakeVersion=${CMAKE_VERSION}")

  # 5. Each app on the script's own emulator, which it starts and kills again.
  if(NOT SKIP_DEVICE)
    wb_ci_run(tools/mobile/android_smoke.sh "${BUILD_DIR}/widgetbox_hello_world.apk"
      org.widgetbox.hello hello)
    wb_ci_run(tools/mobile/android_smoke.sh "${BUILD_DIR}/widgetbox_mobile_smoke.apk"
      org.widgetbox.mobilesmoke smoke)
    wb_ci_run(tools/mobile/android_smoke.sh "${BUILD_DIR}/widgetbox_vulkan_smoke.apk"
      org.widgetbox.vulkansmoke vulkan)
    # The game UI's tour on each host (the script's 4th argument is the app's wb_args; --exit
    # ends the app with the tour, so the run ends in "game-ui-exit code=0").
    wb_ci_run(tools/mobile/android_smoke.sh "${BUILD_DIR}/widgetbox_game_ui.apk"
      org.widgetbox.gameui game "--tour --exit")
    wb_ci_run(tools/mobile/android_smoke.sh "${BUILD_DIR}/widgetbox_game_ui.apk"
      org.widgetbox.gameui game "--tour --vulkan --exit")
  endif()

  message(STATUS "[ci:${JOB}] passed")
  return()
endif()

if(JOB STREQUAL "ios")
  # 1. The Xcode project for the simulator (arm64), and the app bundles (both mobile apps and the
  #    game UI). widgetbox_vulkan is only compiled (a target to build, not an app: the bundle loop
  #    below never looks for it).
  wb_ci_run("${CMAKE_COMMAND}" -S . -B "${BUILD_DIR}" -G Xcode -DCMAKE_SYSTEM_NAME=iOS
    -DCMAKE_OSX_SYSROOT=iphonesimulator -DCMAKE_OSX_ARCHITECTURES=arm64
    -DCMAKE_OSX_DEPLOYMENT_TARGET=15.0 -DWIDGETBOX_BUILD_TESTS=OFF
    -DWIDGETBOX_BUILD_MOBILE_SMOKE=ON -DWIDGETBOX_INSTALL=OFF)
  wb_ci_run("${CMAKE_COMMAND}" --build "${BUILD_DIR}" --config Debug
    --target ${_mobile_apps} widgetbox_game_ui widgetbox_vulkan -- -sdk iphonesimulator)

  # The bundles land at BUILD_DIR/**/Debug-iphonesimulator/<app>.app.
  file(GLOB_RECURSE _bundles LIST_DIRECTORIES true "${BUILD_DIR}/*.app")
  foreach(_app IN LISTS _mobile_apps ITEMS widgetbox_game_ui)
    set(_app_${_app} "")
    foreach(_b IN LISTS _bundles)
      if(IS_DIRECTORY "${_b}" AND _b MATCHES "/Debug-iphonesimulator/${_app}\\.app$")
        list(APPEND _app_${_app} "${_b}")
      endif()
    endforeach()
    list(LENGTH _app_${_app} _n)
    if(NOT _n EQUAL 1)
      message(FATAL_ERROR "[ci:ios] expected one Debug-iphonesimulator/${_app}.app under "
        "${BUILD_DIR}, found ${_n}: ${_app_${_app}}")
    endif()
    message(STATUS "${_app}: ${_app_${_app}}")
  endforeach()

  # 2. Each app on the script's own simulator device, which it creates and deletes again.
  if(NOT SKIP_DEVICE)
    wb_ci_run(tools/mobile/ios_smoke.sh "${_app_widgetbox_hello_world}" org.widgetbox.hello hello)
    wb_ci_run(tools/mobile/ios_smoke.sh "${_app_widgetbox_mobile_smoke}"
      org.widgetbox.mobilesmoke smoke)
    # The game UI's headless tour (the script passes WB_GAME_UI_ARGS="--headless --tour --exit").
    wb_ci_run(tools/mobile/ios_smoke.sh "${_app_widgetbox_game_ui}" org.widgetbox.gameui game)
  endif()

  message(STATUS "[ci:${JOB}] passed")
  return()
endif()

if(JOB STREQUAL "ios-store")
  # 1. The Xcode project for devices: the ios job's options, iphoneos instead of the simulator.
  wb_ci_run("${CMAKE_COMMAND}" -S . -B "${BUILD_DIR}" -G Xcode -DCMAKE_SYSTEM_NAME=iOS
    -DCMAKE_OSX_SYSROOT=iphoneos -DCMAKE_OSX_ARCHITECTURES=arm64
    -DCMAKE_OSX_DEPLOYMENT_TARGET=15.0 -DWIDGETBOX_BUILD_TESTS=OFF
    -DWIDGETBOX_BUILD_MOBILE_SMOKE=ON -DWIDGETBOX_INSTALL=OFF)
  # 2. The hello world's archive and .ipa (unsigned: no team), then their contents.
  wb_ci_run("${CMAKE_COMMAND}" --build "${BUILD_DIR}" --config Release
    --target widgetbox_hello_world_ipa)
  wb_ci_run("${CMAKE_COMMAND}" --build "${BUILD_DIR}" --config Release
    --target widgetbox_game_ui_ipa)
  # The app's version is the project's (examples/CMakeLists.txt gives no VERSION or
  # BUILD_NUMBER, so CFBundleVersion is the version too), its name the DISPLAY_NAME, both
  # orientations and the AppIcon icon.
  wb_ci_project_version(_version)
  wb_ci_run("${CMAKE_COMMAND}"
    "-DARCHIVE=${BUILD_DIR}/packages/widgetbox_hello_world.xcarchive"
    "-DIPA=${BUILD_DIR}/packages/widgetbox_hello_world.ipa"
    -DBUNDLE_ID=org.widgetbox.hello "-DVERSION=${_version}" "-DBUILD=${_version}"
    "-DNAME=WidgetBox Hello" -DORIENTATIONS= -DICON=ON
    "-DXCASSETS=${BUILD_DIR}/examples/wb-app/widgetbox_hello_world/Assets.xcassets"
    -P tools/ios/check_archive.cmake)
  # The game UI: its theme is a root asset (iOS has no Resources directory in the bundle).
  wb_ci_run("${CMAKE_COMMAND}"
    "-DARCHIVE=${BUILD_DIR}/packages/widgetbox_game_ui.xcarchive"
    "-DIPA=${BUILD_DIR}/packages/widgetbox_game_ui.ipa"
    -DBUNDLE_ID=org.widgetbox.gameui "-DVERSION=${_version}" "-DBUILD=${_version}"
    "-DNAME=WidgetBox Game UI" -DORIENTATIONS= -DICON=ON -DASSET=game_ui.wbtheme
    "-DXCASSETS=${BUILD_DIR}/examples/wb-app/widgetbox_game_ui/Assets.xcassets"
    -P tools/ios/check_archive.cmake)
  message(STATUS "[ci:${JOB}] passed")
  return()
endif()

# --no-warn-unused-cli: a system-deps build compiles no C, so CMAKE_C_COMPILER can go unused.
wb_ci_run("${CMAKE_COMMAND}" -S . -B "${BUILD_DIR}" --no-warn-unused-cli ${_configure})

if(JOB STREQUAL "wine")
  wb_ci_run("${CMAKE_COMMAND}" --build "${BUILD_DIR}" --target widgetbox_native_tests)
  # No display: Wine's null graphics driver gives the tests their (hidden) HWNDs. The prefix's
  # wineserver is restarted so the setting applies.
  set(_wine_run "${CMAKE_COMMAND}" -E env --unset=DISPLAY --unset=WAYLAND_DISPLAY ${_wine_env})
  wb_ci_run(${_wine_run} wine reg add "HKCU\\Software\\Wine\\Drivers" /v Graphics /d null /f)
  # -k fails when no server runs: not checked.
  execute_process(COMMAND ${_wine_run} wineserver -k)
  wb_ci_run(${_wine_run} wineserver -w)
  wb_ci_run(${_wine_run} wine "${BUILD_DIR}/tests/widgetbox_native_tests.exe")
elseif(JOB STREQUAL "msvc")
  wb_ci_run("${CMAKE_COMMAND}" --build "${BUILD_DIR}" --config Release)
  wb_ci_run(${_ctest_env} "${_ctest}" --test-dir "${BUILD_DIR}" -C Release ${_ctest_default})
elseif(JOB STREQUAL "lavapipe")
  wb_ci_run("${CMAKE_COMMAND}" --build "${BUILD_DIR}")
  # WB_REQUIRE_VALIDATION: the Vulkan GPU tests fail without VK_LAYER_KHRONOS_validation.
  wb_ci_run("${CMAKE_COMMAND}" -E env ${_ctest_unset_dbus} WB_REQUIRE_GPU=1 WB_REQUIRE_VALIDATION=1
    "${_ctest}" --test-dir "${BUILD_DIR}" -L gpu --output-on-failure --no-tests=error)
  wb_ci_run(${_ctest_env} "${_ctest}" --test-dir "${BUILD_DIR}" ${_ctest_default})
elseif(JOB STREQUAL "tsan")
  wb_ci_run("${CMAKE_COMMAND}" --build "${BUILD_DIR}")
  wb_ci_run("${CMAKE_COMMAND}" -E env ${_ctest_unset} TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1
    "${_ctest}" --test-dir "${BUILD_DIR}" -LE "gpu|consumer" --output-on-failure --no-tests=error -j 4)
elseif(JOB STREQUAL "docs")
  wb_ci_run("${CMAKE_COMMAND}" --build "${BUILD_DIR}" --target widgetbox_docs_check)
  wb_ci_run(${_ctest_env} "${_ctest}" --test-dir "${BUILD_DIR}" -R widgetbox_docs --output-on-failure
    --no-tests=error)
elseif(JOB STREQUAL "nocode")
  # 1. Without widgetbox::code: everything else, the examples and the mobile smoke app included.
  wb_ci_run("${CMAKE_COMMAND}" --build "${BUILD_DIR}")
  wb_ci_run(${_ctest_env} "${_ctest}" --test-dir "${BUILD_DIR}" -LE "gpu|consumer" --output-on-failure --no-tests=error -j 4)
  # The install of that build omits the code component and its headers (check.cmake 5b).
  wb_ci_run(${_ctest_env} "${_ctest}" --test-dir "${BUILD_DIR}" -R "^widgetbox_consumer_find_package$" --output-on-failure
    --no-tests=error)
  # 2. widgetbox::code without widgetbox::text (no embedded font): its tests and the
  # consumer-install check of that install (check.cmake 5b's text-off branch).
  wb_ci_run("${CMAKE_COMMAND}" -S . -B "${BUILD_DIR}-notext" --no-warn-unused-cli ${_release}
    -DWIDGETBOX_TEXT=OFF -DWIDGETBOX_BUILD_EXAMPLES=OFF ${_compilers})
  wb_ci_run("${CMAKE_COMMAND}" --build "${BUILD_DIR}-notext")
  wb_ci_run(${_ctest_env} "${_ctest}" --test-dir "${BUILD_DIR}-notext" ${_ctest_default})
else()
  wb_ci_run("${CMAKE_COMMAND}" --build "${BUILD_DIR}")
  wb_ci_run(${_ctest_env} "${_ctest}" --test-dir "${BUILD_DIR}" ${_ctest_default})
endif()

if(JOB STREQUAL "default")
  # The reference HUD's frame time against the 1 ms budget, for the log only: it fails the job if
  # it cannot run, never on time (bounds in tests are counted).
  wb_ci_run("${BUILD_DIR}/tests/widgetbox_hud_bench")
endif()

if(JOB STREQUAL "macos")
  # Compile the committed Metal shaders, as SDL_GPU would at runtime. Xcode 26 ships the Metal
  # toolchain as a separate component.
  execute_process(COMMAND xcrun -sdk macosx metal --version
    RESULT_VARIABLE _metal_rc OUTPUT_QUIET ERROR_QUIET)
  if(NOT _metal_rc EQUAL 0)
    wb_ci_run(xcodebuild -downloadComponent MetalToolchain)
  endif()
  # The built-in shaders, the test custom shaders (WB_TEST_SHADERS) and the example's alike.
  file(GLOB _msl RELATIVE "${_repo}" "${_repo}/src/shaders/compiled/*.msl"
    "${_repo}/tests/shaders/compiled/*.msl" "${_repo}/examples/game_ui/assets/shaders/*.msl")
  if(NOT _msl)
    message(FATAL_ERROR "[ci:macos] no .msl files under src/shaders/compiled or tests/shaders/compiled")
  endif()
  foreach(_s IN LISTS _msl)
    get_filename_component(_name "${_s}" NAME_WLE)
    wb_ci_run(xcrun -sdk macosx metal -x metal -c "${_s}" -o "${BUILD_DIR}/${_name}.air")
  endforeach()
endif()

message(STATUS "[ci:${JOB}] passed")
