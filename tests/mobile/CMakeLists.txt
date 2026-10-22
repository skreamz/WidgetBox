# The mobile smoke app: one app for the Android (Task 7) and iOS (Task 8) smoke scripts, which wait
# for its "WB_SMOKE ..." log lines. On the desktop it runs headless as a ctest. Needs no doctest.
wb_add_app(widgetbox_mobile_smoke SOURCES smoke_app.cpp)

if(WIDGETBOX_BUILD_TESTS)
  # Linux-runnable check of the iOS Info.plist template text.
  add_test(NAME widgetbox_ios_plist_template
    COMMAND ${CMAKE_COMMAND} -DTEMPLATE=${PROJECT_SOURCE_DIR}/platform/ios/Info.plist.in
      -DOUT=${CMAKE_CURRENT_BINARY_DIR}/Info.plist
      -P ${CMAKE_CURRENT_SOURCE_DIR}/check_plist.cmake)

  if(NOT ANDROID AND NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
    add_test(NAME mobile_smoke_desktop
      COMMAND ${CMAKE_COMMAND} -DAPP=$<TARGET_FILE:widgetbox_mobile_smoke>
        -P ${CMAKE_CURRENT_SOURCE_DIR}/run_desktop_smoke.cmake)
    set_tests_properties(mobile_smoke_desktop PROPERTIES TIMEOUT 60)
  endif()
endif()
