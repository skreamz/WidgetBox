# wb_add_app's packaging arguments and text fragments, in script mode (no project configured).
add_test(NAME widgetbox_app_package_args
  COMMAND ${CMAKE_COMMAND} -DMODULE=${PROJECT_SOURCE_DIR}/cmake/WidgetBoxAppPackage.cmake
    -DFIXTURE_DIR=${CMAKE_CURRENT_BINARY_DIR}/fixture
    -P ${CMAKE_CURRENT_SOURCE_DIR}/check_package_args.cmake)
