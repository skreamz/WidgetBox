# The mobile smoke app: one app for the Android (Task 7) and iOS (Task 8) smoke scripts, which wait
# for its "WB_SMOKE ..." log lines. On the desktop it runs headless as a ctest. Needs no doctest.
wb_add_app(widgetbox_mobile_smoke SOURCES smoke_app.cpp ASSETS ${CMAKE_CURRENT_SOURCE_DIR}/assets
  BUNDLE_ID org.widgetbox.mobilesmoke DISPLAY_NAME "WidgetBox Smoke" _WB_INTERNAL_WARNINGS)
# The touch-selection probe finds the edit bar in the overlay, as the core tests do.
target_include_directories(widgetbox_mobile_smoke PRIVATE "${PROJECT_SOURCE_DIR}/src/core")
# Its highlighted TextEdit uses widgetbox::code when it is built (WB_HAVE_CODE=1); without it the
# app logs "code-ready" at once (0).
if(TARGET widgetbox_code)
  target_link_libraries(widgetbox_mobile_smoke PRIVATE widgetbox::code)
  target_compile_definitions(widgetbox_mobile_smoke PRIVATE WB_HAVE_CODE=1)
else()
  target_compile_definitions(widgetbox_mobile_smoke PRIVATE WB_HAVE_CODE=0)
endif()

# On iOS the picker steps cancel the document picker through widgetbox::native's test hook
# (native_detail.hpp: cancelDocumentPickerForTesting), WB_SMOKE_IOS_PICKER_HOOK=1, and
# --wb-smoke-a11y forces the screen reader through the App's native Platform (app_detail.hpp:
# wb::detail::AppAccess) and reads SDL's view's accessibility elements back
# (accessElementsForTesting), WB_SMOKE_IOS_A11Y_HOOK=1.
if(CMAKE_SYSTEM_NAME STREQUAL "iOS" AND TARGET widgetbox_native)
  target_link_libraries(widgetbox_mobile_smoke PRIVATE widgetbox::native)
  target_include_directories(widgetbox_mobile_smoke PRIVATE "${PROJECT_SOURCE_DIR}/src/native"
    "${PROJECT_SOURCE_DIR}/src/sdl3")
  target_compile_definitions(widgetbox_mobile_smoke PRIVATE WB_SMOKE_IOS_PICKER_HOOK=1 WB_SMOKE_IOS_A11Y_HOOK=1)
else()
  target_compile_definitions(widgetbox_mobile_smoke PRIVATE WB_SMOKE_IOS_PICKER_HOOK=0 WB_SMOKE_IOS_A11Y_HOOK=0)
endif()

# The Vulkan smoke app (tests/mobile/vulkan_smoke_app.cpp): wb::vulkan on an SDL Vulkan surface,
# for the Android script's mode `vulkan` and, headless, the desktop ctest below. Not on iOS, where
# the SDL3 renderer is the tested path (the ios job only compiles widgetbox_vulkan).
if(TARGET widgetbox_vulkan AND NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
  wb_add_app(widgetbox_vulkan_smoke SOURCES vulkan_smoke_app.cpp BUNDLE_ID org.widgetbox.vulkansmoke
    DISPLAY_NAME "WidgetBox Vulkan Smoke" _WB_INTERNAL_WARNINGS)
  target_link_libraries(widgetbox_vulkan_smoke PRIVATE widgetbox::vulkan)
  # It attaches the native module (sdl3::NativeLink) where widgetbox::sdl3 has it.
  if(TARGET widgetbox_native)
    target_link_libraries(widgetbox_vulkan_smoke PRIVATE widgetbox::native)
  endif()
endif()

if(WIDGETBOX_BUILD_TESTS)
  # Linux-runnable check of the iOS Info.plist template text.
  add_test(NAME widgetbox_ios_plist_template
    COMMAND ${CMAKE_COMMAND} -DTEMPLATE=${PROJECT_SOURCE_DIR}/platform/ios/Info.plist.in
      -DOUT=${CMAKE_CURRENT_BINARY_DIR}/Info.plist
      -DPACKAGE_MODULE=${PROJECT_SOURCE_DIR}/cmake/WidgetBoxAppPackage.cmake
      -P ${CMAKE_CURRENT_SOURCE_DIR}/check_plist.cmake)

  # wb_add_app's BUNDLE_ID derivation and validation and its short version, in script mode.
  add_test(NAME widgetbox_app_bundle_id
    COMMAND ${CMAKE_COMMAND} -DMODULE=${PROJECT_SOURCE_DIR}/cmake/WidgetBoxApp.cmake
      -P ${CMAKE_CURRENT_SOURCE_DIR}/check_bundle_id.cmake)

  if(NOT ANDROID AND NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
    add_test(NAME mobile_smoke_desktop
      COMMAND ${CMAKE_COMMAND} -DAPP=$<TARGET_FILE:widgetbox_mobile_smoke>
        -P ${CMAKE_CURRENT_SOURCE_DIR}/run_desktop_smoke.cmake
      WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/cwd)
    # A fresh empty working directory: only the base-path fallback can find the app's asset.
    file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/cwd)
    set_tests_properties(mobile_smoke_desktop PROPERTIES TIMEOUT 60 ${_wb_sdl3_tsan_env})

    # Host tools for the two tests below, looked up so that a machine without them skips the
    # tests instead of failing them: Python 3 through FindPython3 (which runs the interpreter, so a
    # launcher stub such as Windows' python3.exe alias does not count), and a JDK through FindJava,
    # whose java and javac must also answer -version (macOS's /usr/bin/java stub does not when no
    # JDK is installed).
    find_package(Python3 COMPONENTS Interpreter QUIET)
    find_package(Java COMPONENTS Runtime Development QUIET)
    set(_wb_jdk_ok FALSE)
    if(Java_FOUND AND Java_JAVA_EXECUTABLE AND Java_JAVAC_EXECUTABLE)
      execute_process(COMMAND "${Java_JAVA_EXECUTABLE}" -version RESULT_VARIABLE _wb_java_rc
        OUTPUT_QUIET ERROR_QUIET TIMEOUT 30)
      execute_process(COMMAND "${Java_JAVAC_EXECUTABLE}" -version RESULT_VARIABLE _wb_javac_rc
        OUTPUT_QUIET ERROR_QUIET TIMEOUT 30)
      if(_wb_java_rc EQUAL 0 AND _wb_javac_rc EQUAL 0)
        set(_wb_jdk_ok TRUE)
      endif()
    endif()

    # tools/mobile/hprof_paths.py (the Android smoke's heap analyser when a re-created activity
    # stays alive): a HotSpot heap from tests/mobile/hprof/LeakFixture.java and an ART-style heap
    # the test writes. Needs Python 3 and a JDK; without them the test is not added.
    if(Python3_Interpreter_FOUND AND _wb_jdk_ok)
      add_test(NAME widgetbox_hprof_paths
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/hprof/test_hprof_paths.py
          ${PROJECT_SOURCE_DIR}/tools/mobile/hprof_paths.py ${CMAKE_CURRENT_SOURCE_DIR}/hprof
          ${CMAKE_CURRENT_BINARY_DIR}/hprof_work ${Java_JAVAC_EXECUTABLE} ${Java_JAVA_EXECUTABLE})
      set_tests_properties(widgetbox_hprof_paths PROPERTIES TIMEOUT 300)
    endif()
    # WidgetBoxActivity's lifecycle decisions (RecreationLogic.java) against a model of SDL's
    # lifecycle queue and the host thread. Needs a JDK.
    if(_wb_jdk_ok)
      add_test(NAME widgetbox_recreation_model
        COMMAND ${CMAKE_COMMAND} -DJAVAC=${Java_JAVAC_EXECUTABLE} -DJAVA=${Java_JAVA_EXECUTABLE}
          -DSOURCE=${PROJECT_SOURCE_DIR} -DWORK=${CMAKE_CURRENT_BINARY_DIR}/recreation_model
          -P ${CMAKE_CURRENT_SOURCE_DIR}/run_recreation_model.cmake)
      set_tests_properties(widgetbox_recreation_model PROPERTIES TIMEOUT 120)
    endif()

    # The whole Vulkan sequence (first frame, background, foreground, a swapped window size) on
    # SDL's offscreen driver, which needs VK_EXT_headless_surface: without a device that presents
    # to one (the NVIDIA proprietary driver) the app prints why and exits with 77, "Not Run".
    if(TARGET widgetbox_vulkan_smoke)
      add_test(NAME widgetbox_vulkan_smoke_desktop
        COMMAND widgetbox_vulkan_smoke --wb-vk-selftest)
      set_tests_properties(widgetbox_vulkan_smoke_desktop PROPERTIES
        LABELS gpu TIMEOUT 60 SKIP_RETURN_CODE 77 ENVIRONMENT "SDL_VIDEODRIVER=offscreen")
    endif()
  endif()
endif()

# The desktop smokes construct wb::App: off the developer's real D-Bus (cmake/WidgetBoxTestEnv.cmake).
wb_no_real_dbus_directory()
