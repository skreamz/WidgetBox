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
