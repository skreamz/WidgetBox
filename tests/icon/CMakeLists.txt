file(GLOB WB_ICON_TEST_SOURCES CONFIGURE_DEPENDS *.cpp)
wb_reject_semicolon_test_names(${WB_ICON_TEST_SOURCES})
add_executable(widgetbox_icon_tests ${WB_ICON_TEST_SOURCES})
target_link_libraries(widgetbox_icon_tests PRIVATE widgetbox_icon_lib doctest::doctest)
target_compile_definitions(widgetbox_icon_tests PRIVATE
  WB_ICON_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/tmp")
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/tmp")
# stb_image is used only to check the encoders round-trip; it is private to the test target.
target_include_directories(widgetbox_icon_tests SYSTEM PRIVATE "${PROJECT_SOURCE_DIR}/third_party/stb")
wb_set_warnings(widgetbox_icon_tests)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  target_compile_options(widgetbox_icon_tests PRIVATE "-Wno-#warnings")
endif()
doctest_discover_tests(widgetbox_icon_tests)
# One entry for the whole binary (the name the plan runs).
add_test(NAME widgetbox_icon_tests COMMAND widgetbox_icon_tests)
