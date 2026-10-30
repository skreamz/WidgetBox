# The mobile smoke app: one app for the Android (Task 7) and iOS (Task 8) smoke scripts, which wait
# for its "WB_SMOKE ..." log lines. On the desktop it runs headless as a ctest. Needs no doctest.
wb_add_app(widgetbox_mobile_smoke SOURCES smoke_app.cpp _WB_INTERNAL_WARNINGS)
# Its highlighted TextEdit uses widgetbox::code when it is built (WB_HAVE_CODE=1); without it the
# app logs "code-ready" at once (0).
if(TARGET widgetbox_code)
  target_link_libraries(widgetbox_mobile_smoke PRIVATE widgetbox::code)
  target_compile_definitions(widgetbox_mobile_smoke PRIVATE WB_HAVE_CODE=1)
else()
  target_compile_definitions(widgetbox_mobile_smoke PRIVATE WB_HAVE_CODE=0)
endif()

if(WIDGETBOX_BUILD_TESTS)
  # Linux-runnable check of the iOS Info.plist template text.
  add_test(NAME widgetbox_ios_plist_template
    COMMAND ${CMAKE_COMMAND} -DTEMPLATE=${PROJECT_SOURCE_DIR}/platform/ios/Info.plist.in
      -DOUT=${CMAKE_CURRENT_BINARY_DIR}/Info.plist
      -P ${CMAKE_CURRENT_SOURCE_DIR}/check_plist.cmake)

  # wb_add_app's BUNDLE_ID derivation and validation and its short version, in script mode.
  add_test(NAME widgetbox_app_bundle_id
    COMMAND ${CMAKE_COMMAND} -DMODULE=${PROJECT_SOURCE_DIR}/cmake/WidgetBoxApp.cmake
      -P ${CMAKE_CURRENT_SOURCE_DIR}/check_bundle_id.cmake)

  if(NOT ANDROID AND NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
    add_test(NAME mobile_smoke_desktop
      COMMAND ${CMAKE_COMMAND} -DAPP=$<TARGET_FILE:widgetbox_mobile_smoke>
        -P ${CMAKE_CURRENT_SOURCE_DIR}/run_desktop_smoke.cmake)
    set_tests_properties(mobile_smoke_desktop PROPERTIES TIMEOUT 60 ${_wb_sdl3_tsan_env})
  endif()
endif()
