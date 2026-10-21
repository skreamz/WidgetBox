include(FetchContent)
FetchContent_Declare(doctest
  GIT_REPOSITORY https://github.com/doctest/doctest.git
  GIT_TAG v2.4.12
  SYSTEM)
set(CMAKE_POLICY_VERSION_MINIMUM 3.10)
FetchContent_MakeAvailable(doctest)
include("${doctest_SOURCE_DIR}/scripts/cmake/doctest.cmake")

file(GLOB WB_CORE_TEST_SOURCES CONFIGURE_DEPENDS core/*.cpp)
add_executable(widgetbox_core_tests ${WB_CORE_TEST_SOURCES})
target_link_libraries(widgetbox_core_tests PRIVATE widgetbox::core doctest::doctest)
wb_set_warnings(widgetbox_core_tests)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  # doctest 2.4.12 includes <ciso646>, which libstdc++ flags with #warning.
  target_compile_options(widgetbox_core_tests PRIVATE "-Wno-#warnings")
endif()
doctest_discover_tests(widgetbox_core_tests)
