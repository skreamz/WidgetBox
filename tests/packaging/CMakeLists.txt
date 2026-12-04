# wb_add_app's packaging arguments and text fragments, in script mode (no project configured).
add_test(NAME widgetbox_app_package_args
  COMMAND ${CMAKE_COMMAND} -DMODULE=${PROJECT_SOURCE_DIR}/cmake/WidgetBoxAppPackage.cmake
    -DFIXTURE_DIR=${CMAKE_CURRENT_BINARY_DIR}/fixture
    -P ${CMAKE_CURRENT_SOURCE_DIR}/check_package_args.cmake)

# _wb_app_icon_tool's nested build: a fixture project configured as a cross build must build the
# host widgetbox_icon at configure time (tools/icon as a project of its own) and reuse it.
add_test(NAME widgetbox_icon_nested_build
  COMMAND ${CMAKE_COMMAND}
    -DMODULE_DIR=${PROJECT_SOURCE_DIR}/cmake
    -DFIXTURE=${CMAKE_CURRENT_SOURCE_DIR}/nested_tool
    -DWORK=${CMAKE_CURRENT_BINARY_DIR}/nested_tool_build
    -DGENERATOR=${CMAKE_GENERATOR}
    -P ${CMAKE_CURRENT_SOURCE_DIR}/check_nested_tool.cmake)
set_tests_properties(widgetbox_icon_nested_build PROPERTIES LABELS packaging RUN_SERIAL TRUE TIMEOUT 600)
wb_no_real_dbus_directory()

# The iOS ExportOptions.plist (R-ios-signing), in script mode.
add_test(NAME widgetbox_ios_export_options
  COMMAND ${CMAKE_COMMAND} -DMODULE=${PROJECT_SOURCE_DIR}/cmake/WidgetBoxAppPackage.cmake
    -DTEMPLATE=${PROJECT_SOURCE_DIR}/platform/ios/ExportOptions.plist.in
    -DOUT_DIR=${CMAKE_CURRENT_BINARY_DIR}/export_options
    -P ${CMAKE_CURRENT_SOURCE_DIR}/check_export_options.cmake)

# tools/ios/archive.cmake's xcodebuild command lines and .ipa, and tools/ios/check_archive.cmake,
# with fake xcodebuild, plutil and lipo (shell scripts, so not on Windows) and the real unzip.
find_program(WB_UNZIP unzip)
if(CMAKE_HOST_UNIX AND WB_UNZIP)
  add_test(NAME widgetbox_ios_archive_script
    COMMAND ${CMAKE_COMMAND} -DARCHIVE_SCRIPT=${PROJECT_SOURCE_DIR}/tools/ios/archive.cmake
      -DCHECK_SCRIPT=${PROJECT_SOURCE_DIR}/tools/ios/check_archive.cmake
      -DWORK=${CMAKE_CURRENT_BINARY_DIR}/ios_archive
      -P ${CMAKE_CURRENT_SOURCE_DIR}/check_ios_archive.cmake)
  set_tests_properties(widgetbox_ios_archive_script PROPERTIES LABELS packaging)
endif()
