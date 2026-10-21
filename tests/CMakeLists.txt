include(FetchContent)
FetchContent_Declare(doctest
  GIT_REPOSITORY https://github.com/doctest/doctest.git
  GIT_TAG v2.4.12
  SYSTEM)
set(CMAKE_POLICY_VERSION_MINIMUM 3.10)
FetchContent_MakeAvailable(doctest)
include("${doctest_SOURCE_DIR}/scripts/cmake/doctest.cmake")

file(GLOB WB_CORE_TEST_SOURCES CONFIGURE_DEPENDS core/*.cpp)

# doctest_discover_tests splits test names at ';' (a CMake list separator), so such a case
# would silently never run under ctest. Reject them at configure time.
foreach(_wb_src IN LISTS WB_CORE_TEST_SOURCES)
  file(STRINGS "${_wb_src}" _wb_bad REGEX "TEST_CASE\\(\"[^\"]*;")
  if(_wb_bad)
    message(FATAL_ERROR "${_wb_src}: TEST_CASE names must not contain ';' (use ','):\n${_wb_bad}")
  endif()
endforeach()

add_executable(widgetbox_core_tests ${WB_CORE_TEST_SOURCES})
target_link_libraries(widgetbox_core_tests PRIVATE widgetbox::core doctest::doctest)
wb_set_warnings(widgetbox_core_tests)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  # doctest 2.4.12 includes <ciso646>, which libstdc++ flags with #warning.
  target_compile_options(widgetbox_core_tests PRIVATE "-Wno-#warnings")
endif()
doctest_discover_tests(widgetbox_core_tests)
# Backstop: the whole suite as one ctest entry, so a case discovery misses still runs.
add_test(NAME widgetbox_core_all COMMAND widgetbox_core_tests)
