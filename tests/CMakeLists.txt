include(FetchContent)
FetchContent_Declare(doctest
  GIT_REPOSITORY https://github.com/doctest/doctest.git
  GIT_TAG v2.4.12
  SYSTEM)
set(CMAKE_POLICY_VERSION_MINIMUM 3.10)
FetchContent_MakeAvailable(doctest)
include("${doctest_SOURCE_DIR}/scripts/cmake/doctest.cmake")

# doctest_discover_tests splits test names at ';' (a CMake list separator), so such a case
# would silently never run under ctest. Reject them at configure time.
function(wb_reject_semicolon_test_names)
  foreach(_wb_src IN LISTS ARGN)
    file(STRINGS "${_wb_src}" _wb_bad REGEX "TEST_CASE\\(\"[^\"]*;")
    if(_wb_bad)
      message(FATAL_ERROR "${_wb_src}: TEST_CASE names must not contain ';' (use ','):\n${_wb_bad}")
    endif()
  endforeach()
endfunction()

file(GLOB WB_CORE_TEST_SOURCES CONFIGURE_DEPENDS core/*.cpp)
wb_reject_semicolon_test_names(${WB_CORE_TEST_SOURCES})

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

if(TARGET widgetbox_text)
  # Test-only fallback font (Hebrew), not shipped.
  FetchContent_Declare(wb_noto_hebrew
    URL https://github.com/notofonts/hebrew/releases/download/NotoSansHebrew-v3.001/NotoSansHebrew-v3.001.zip
    URL_HASH SHA256=df0a71814b4e63644cf40fcc4529111b61266b7a2dafbe95068b29a7520cc3cb
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
  FetchContent_MakeAvailable(wb_noto_hebrew)
  set(WB_TEST_HEBREW_FONT_PATH
    "${wb_noto_hebrew_SOURCE_DIR}/NotoSansHebrew/unhinted/ttf/NotoSansHebrew-Regular.ttf")
  file(SHA256 "${WB_TEST_HEBREW_FONT_PATH}" _wb_h)
  if(NOT _wb_h STREQUAL "04272f5600d0ec816d31d0df73b23aa8d3501ea359ebe820da31c11ffcf00853")
    message(FATAL_ERROR "NotoSansHebrew-Regular.ttf SHA256 mismatch: ${_wb_h}")
  endif()

  file(GLOB WB_TEXT_TEST_SOURCES CONFIGURE_DEPENDS text/*.cpp)
  wb_reject_semicolon_test_names(${WB_TEXT_TEST_SOURCES})

  add_executable(widgetbox_text_tests ${WB_TEXT_TEST_SOURCES})
  target_link_libraries(widgetbox_text_tests PRIVATE widgetbox::text doctest::doctest)
 # layout tests call the private layoutText directly, which needs the FreeType/HarfBuzz headers
  target_link_libraries(widgetbox_text_tests PRIVATE ${WB_FREETYPE_TARGET} ${WB_HARFBUZZ_TARGET})
  target_include_directories(widgetbox_text_tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/core" "${PROJECT_SOURCE_DIR}/src/text")
  target_compile_definitions(widgetbox_text_tests PRIVATE
    WB_TEST_HEBREW_FONT="${WB_TEST_HEBREW_FONT_PATH}")
  wb_set_warnings(widgetbox_text_tests)
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(widgetbox_text_tests PRIVATE "-Wno-#warnings")
  endif()
  doctest_discover_tests(widgetbox_text_tests TEST_PREFIX "text: ")
  add_test(NAME widgetbox_text_all COMMAND widgetbox_text_tests)
endif()

if(TARGET widgetbox_text)
  # Configure-only: a consumer that already has FreeType (and HarfBuzz) targets can add WidgetBox,
  # which reuses them and fetches only what is missing. Nothing is downloaded.
  set(_wb_consumer_args
    -DWIDGETBOX_SOURCE_DIR=${PROJECT_SOURCE_DIR}
    -DGENERATOR=${CMAKE_GENERATOR}
    -DCXX_COMPILER=${CMAKE_CXX_COMPILER})
  add_test(NAME widgetbox_consumer_reuses_freetype_and_harfbuzz
    COMMAND ${CMAKE_COMMAND} ${_wb_consumer_args} -DHAS_HARFBUZZ=ON
      -DBUILD_DIR=${CMAKE_CURRENT_BINARY_DIR}/consumer-both -P ${CMAKE_CURRENT_SOURCE_DIR}/consumer/check.cmake)
  if(TARGET wb_harfbuzz)
    add_test(NAME widgetbox_consumer_reuses_freetype_builds_harfbuzz
      COMMAND ${CMAKE_COMMAND} ${_wb_consumer_args} -DHARFBUZZ_SRC=${widgetbox_harfbuzz_src_SOURCE_DIR}
        -DBUILD_DIR=${CMAKE_CURRENT_BINARY_DIR}/consumer-freetype -P ${CMAKE_CURRENT_SOURCE_DIR}/consumer/check.cmake)
  endif()
endif()
