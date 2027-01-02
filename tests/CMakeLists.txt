include(FetchContent)
FetchContent_Declare(doctest
  GIT_REPOSITORY https://github.com/doctest/doctest.git
  GIT_TAG v2.4.12
  SYSTEM)
block()
  # doctest 2.4.12 declares cmake_minimum_required(VERSION 3.0), which CMake 4 rejects. The
  # override stays inside this block so it does not leak into later fetches.
  set(CMAKE_POLICY_VERSION_MINIMUM 3.10)
  # Installing WidgetBox must not install the test framework.
  set(DOCTEST_NO_INSTALL ON)
  FetchContent_MakeAvailable(doctest)
endblock()
include("${doctest_SOURCE_DIR}/scripts/cmake/doctest.cmake")
# doctest otherwise forward-declares std::ostream; libstdc++ and libc++ headers pull in <ostream>
# anyway, MSVC's do not, so stringifying a string_view or a pointer in a CHECK fails there.
target_compile_definitions(doctest INTERFACE DOCTEST_CONFIG_USE_STD_HEADERS)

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
# Image decoding fixtures (tests/assets), read with std::ifstream; the examples directory holds
# the theme switcher's golden .wbtheme files.
target_compile_definitions(widgetbox_core_tests PRIVATE WB_TEST_ASSETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets"
  WB_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/tmp" WB_EXAMPLES_DIR="${PROJECT_SOURCE_DIR}/examples")
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/tmp")
# The languages guide's code on fonts and emoji, the only part of this suite that needs widgetbox::text.
if(TARGET widgetbox_text)
  target_link_libraries(widgetbox_core_tests PRIVATE widgetbox::text)
  set_property(SOURCE core/test_languages_guide.cpp APPEND PROPERTY COMPILE_DEFINITIONS
    WB_GUIDE_HAS_TEXT=1 WB_TEST_FONTS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fonts")
else()
  set_property(SOURCE core/test_languages_guide.cpp APPEND PROPERTY COMPILE_DEFINITIONS WB_GUIDE_HAS_TEXT=0)
endif()
# Unicode's own tests of the rules in detail/unicode_text.hpp, not shipped: downloaded once, checked by
# hash. Offline, FETCHCONTENT_SOURCE_DIR_<NAME> names a folder that holds the file.
foreach(_wb_file IN ITEMS
    "BidiTest.txt=888bdfc8090652272d1f859cdb00ae659e2dc6c26740be61ef1d03998a687620"
    "BidiCharacterTest.txt=a3e6e905ab5afbe318a96df5401d0372a04cd73ef139ab5e3cf0ae241c255488"
    "auxiliary/LineBreakTest.txt=e69884e0dde6a8724873f885d68c52dc14518abf9ae4ca9e2283b8773db3b752"
    "auxiliary/GraphemeBreakTest.txt=e2d134d2c52919bace503ebb6a551c1855fe1a1faec18478c78fff254a1793ec")
  string(REPLACE "=" ";" _wb_file "${_wb_file}")
  list(GET _wb_file 0 _wb_path)
  list(GET _wb_file 1 _wb_hash)
  get_filename_component(_wb_name "${_wb_path}" NAME_WE)
  string(TOLOWER "wb_unicode_${_wb_name}" _wb_fetch)
  FetchContent_Declare(${_wb_fetch}
    URL https://www.unicode.org/Public/17.0.0/ucd/${_wb_path}
    URL_HASH SHA256=${_wb_hash}
    DOWNLOAD_NO_EXTRACT TRUE)
  FetchContent_MakeAvailable(${_wb_fetch})
  string(REGEX REPLACE "([a-z])([A-Z])" "\\1_\\2" _wb_macro "${_wb_name}")
  string(TOUPPER "WB_${_wb_macro}" _wb_macro)
  target_compile_definitions(widgetbox_core_tests PRIVATE
    ${_wb_macro}="${${_wb_fetch}_SOURCE_DIR}/${_wb_name}.txt")
endforeach()
# The headers, which name every widget class.
set_property(SOURCE core/test_marked_language.cpp core/test_mirror.cpp APPEND PROPERTY COMPILE_DEFINITIONS
  WB_INCLUDE_DIR="${PROJECT_SOURCE_DIR}/include/widgetbox")
# The internal headers (src/core/*_detail.hpp) are reachable for white-box tests.
target_include_directories(widgetbox_core_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/common"
  "${PROJECT_SOURCE_DIR}/src/core")
wb_set_warnings(widgetbox_core_tests)
if(MSVC)
  # The random tests read WB_ORDER_SEEDS with std::getenv (C4996 under /W4 /WX).
  target_compile_definitions(widgetbox_core_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  # doctest 2.4.12 includes <ciso646>, which libstdc++ flags with #warning.
  target_compile_options(widgetbox_core_tests PRIVATE "-Wno-#warnings")
endif()
doctest_discover_tests(widgetbox_core_tests)
# Backstop: the whole suite as one ctest entry, so a case discovery misses still runs.
add_test(NAME widgetbox_core_all COMMAND widgetbox_core_tests)
# Lint: ci.yml's filtered triggers (every push job carries the push filter, every store job the
# named-only filter; workflow_dispatch and workflow_call both default jobs to all).
add_test(NAME widgetbox_ci_workflow_filter COMMAND ${CMAKE_COMMAND}
  -DWORKFLOW=${PROJECT_SOURCE_DIR}/.github/workflows/ci.yml
  -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_ci_filter.cmake)
# GREEN case of the lint: a store job with the named-only filter alone.
add_test(NAME widgetbox_ci_workflow_filter_accepts_store_ok COMMAND ${CMAKE_COMMAND}
  -DWORKFLOW=${CMAKE_CURRENT_SOURCE_DIR}/tools/ci_filter_fixtures/store_ok.yml -DEXPECT_ALL_JOBS=OFF
  -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_ci_filter.cmake)
# tools/ci/main_status.cmake against recorded gh output (exit codes and verdicts; no network).
add_test(NAME widgetbox_ci_main_status COMMAND ${CMAKE_COMMAND}
  -DSCRIPT=${PROJECT_SOURCE_DIR}/tools/ci/main_status.cmake
  -DFIXTURES=${CMAKE_CURRENT_SOURCE_DIR}/tools/ci_status
  -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_main_status.cmake)
# Lint: every .cmake script under tests/ and tools/ pins its policies (cmake_minimum_required first).
add_test(NAME widgetbox_cmake_scripts_pin_policies COMMAND ${CMAKE_COMMAND}
  -DROOT=${PROJECT_SOURCE_DIR} -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_script_policies.cmake)
# RED cases of the lint: each fixture must be rejected, naming the offender (PASS_REGULAR_EXPRESSION
# replaces the exit-code check, so these pass only when the message matches).
foreach(_wb_case IN ITEMS
    "wrong_id|job linux-tsan: 0 push filter if: lines naming ',linux-tsan,'"
    "no_filter|job linux-tsan: 0 push filter if: lines naming ',linux-tsan,'"
    "unclassified|cannot classify line under jobs:.*Odd.Job"
    "old_filter|job linux-tsan: 0 push filter if: lines naming ',linux-tsan,'"
    "store_push_filter|store job android-store carries the push filter"
    "no_workflow_call|on: has no workflow_call:")
  string(REPLACE "|" ";" _wb_parts "${_wb_case}")
  list(GET _wb_parts 0 _wb_name)
  list(GET _wb_parts 1 _wb_re)
  add_test(NAME widgetbox_ci_workflow_filter_rejects_${_wb_name} COMMAND ${CMAKE_COMMAND}
    -DWORKFLOW=${CMAKE_CURRENT_SOURCE_DIR}/tools/ci_filter_fixtures/${_wb_name}.yml -DEXPECT_ALL_JOBS=OFF
    -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_ci_filter.cmake)
  set_tests_properties(widgetbox_ci_workflow_filter_rejects_${_wb_name} PROPERTIES
    PASS_REGULAR_EXPRESSION "${_wb_re}")
endforeach()
# Lint: a text that a user reads or hears comes from Strings, not from a literal in the sources.
add_test(NAME widgetbox_no_hard_coded_texts COMMAND ${CMAKE_COMMAND}
  -DROOT=${PROJECT_SOURCE_DIR} -DALLOW=${CMAKE_CURRENT_SOURCE_DIR}/tools/check_strings_allow.txt
  -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_strings.cmake)
add_test(NAME widgetbox_no_hard_coded_texts_accepts_ok COMMAND ${CMAKE_COMMAND}
  -DROOT=${CMAKE_CURRENT_SOURCE_DIR}/tools/strings_fixtures
  -DALLOW=${CMAKE_CURRENT_SOURCE_DIR}/tools/strings_fixtures/ok.txt
  -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_strings.cmake)
# RED cases of the lint, as above.
foreach(_wb_case IN ITEMS
    "hard_coded|src/core/sample.cpp:10: \"Name\""
    "capitals|src/core/sample.cpp:11: \"OK\""
    "after_throw|src/core/sample.cpp:12: \"After a throw\""
    "header|include/widgetbox/detail/sample.hpp:3: \"Untitled\""
    "unused|allow list, line 2: allows nothing, take it out: text . core/sample.cpp . Gone"
    "no_reason|allow list, line 2: expected ")
  string(REPLACE "|" ";" _wb_case "${_wb_case}")
  list(GET _wb_case 0 _wb_name)
  list(GET _wb_case 1 _wb_re)
  add_test(NAME widgetbox_no_hard_coded_texts_rejects_${_wb_name} COMMAND ${CMAKE_COMMAND}
    -DROOT=${CMAKE_CURRENT_SOURCE_DIR}/tools/strings_fixtures
    -DALLOW=${CMAKE_CURRENT_SOURCE_DIR}/tools/strings_fixtures/${_wb_name}.txt
    -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_strings.cmake)
  set_tests_properties(widgetbox_no_hard_coded_texts_rejects_${_wb_name} PROPERTIES
    PASS_REGULAR_EXPRESSION "${_wb_re}")
endforeach()

# Allocation counting: alloc_counter.cpp replaces the global operator new/delete for this
# executable only, so each case can prove a steady-state frame allocates nothing.
# Not under ThreadSanitizer: Clang links its runtime's operator new/delete with
# --whole-archive, so a replacement cannot link (multiple definitions); TSan trees check threads,
# not allocation counts.
if(NOT "${CMAKE_CXX_FLAGS} ${CMAKE_EXE_LINKER_FLAGS}" MATCHES "-fsanitize=[^ ]*thread")
file(GLOB WB_ALLOC_TEST_SOURCES CONFIGURE_DEPENDS alloc/*.cpp)
wb_reject_semicolon_test_names(${WB_ALLOC_TEST_SOURCES})

add_executable(widgetbox_alloc_tests ${WB_ALLOC_TEST_SOURCES})
target_link_libraries(widgetbox_alloc_tests PRIVATE widgetbox::core doctest::doctest)
# src/core: the touch-selection case finds the overlay widgets (touch_selection.hpp), as the core
# tests do.
target_include_directories(widgetbox_alloc_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/common"
  "${CMAKE_CURRENT_SOURCE_DIR}/core" "${PROJECT_SOURCE_DIR}/src/core")
wb_set_warnings(widgetbox_alloc_tests)
if(TARGET widgetbox_sdl3)
  # The SDL3 halves of test_alloc_app.cpp, test_alloc_effects.cpp and test_alloc_scene.cpp: a renderer on a device of its own (skipped without one).
  target_link_libraries(widgetbox_alloc_tests PRIVATE widgetbox::sdl3)
  target_include_directories(widgetbox_alloc_tests PRIVATE "${PROJECT_SOURCE_DIR}/src/sdl3")  # renderer_access.hpp
  target_compile_definitions(widgetbox_alloc_tests PRIVATE WB_HAS_SDL3_GPU=1)
endif()
if(MSVC)
  # test_alloc_effects.cpp reads WB_REQUIRE_GPU with std::getenv (C4996 under /W4 /WX).
  target_compile_definitions(widgetbox_alloc_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  # doctest 2.4.12 includes <ciso646>, which libstdc++ flags with #warning.
  target_compile_options(widgetbox_alloc_tests PRIVATE "-Wno-#warnings")
endif()
# WB_ALLOC_SKIP_EXITS: a case that cannot run here exits 77, so ctest reports it Not Run; a run of
# the whole binary keeps going.
doctest_discover_tests(widgetbox_alloc_tests TEST_PREFIX "alloc: "
  PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT WB_ALLOC_SKIP_EXITS=1)
add_test(NAME widgetbox_alloc_all COMMAND widgetbox_alloc_tests)
endif()

# The reference HUD's per-frame time against the 1 ms budget (bench/hud_bench.cpp). Built with the
# tests but not a ctest: the default CI job (tools/ci/run.cmake) runs it and echoes its line.
add_executable(widgetbox_hud_bench bench/hud_bench.cpp)
target_link_libraries(widgetbox_hud_bench PRIVATE widgetbox::core)
target_include_directories(widgetbox_hud_bench PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/common"
  "${CMAKE_CURRENT_SOURCE_DIR}/core")
wb_set_warnings(widgetbox_hud_bench)

if(TARGET widgetbox_code)
  file(GLOB WB_CODE_TEST_SOURCES CONFIGURE_DEPENDS code/*.cpp)
  # Without the LSP client, its tests and the fake server (fake_lsp_server.cpp) go too.
  if(NOT WIDGETBOX_CODE_LSP)
    list(FILTER WB_CODE_TEST_SOURCES EXCLUDE REGEX "/(fake_lsp_|test_lsp_)[^/]*$")
  endif()
  wb_reject_semicolon_test_names(${WB_CODE_TEST_SOURCES})

  add_executable(widgetbox_code_tests ${WB_CODE_TEST_SOURCES})
  target_link_libraries(widgetbox_code_tests PRIVATE widgetbox::code doctest::doctest)
  # test_support.hpp (FakePlatform, MonoTestFont) and the scratch helpers; src/code only for the
  # white-box LSP tests (lsp_rpc.hpp), never src/core.
  target_include_directories(widgetbox_code_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/common"
    "${CMAKE_CURRENT_SOURCE_DIR}/core" "${PROJECT_SOURCE_DIR}/src/code")
  wb_set_warnings(widgetbox_code_tests)
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    # doctest 2.4.12 includes <ciso646>, which libstdc++ flags with #warning.
    target_compile_options(widgetbox_code_tests PRIVATE "-Wno-#warnings")
  endif()
  # The LSP cases run threads: a deadlock fails at the TIMEOUT instead of hanging the run.
  doctest_discover_tests(widgetbox_code_tests TEST_PREFIX "code: " PROPERTIES TIMEOUT 120)
  add_test(NAME widgetbox_code_all COMMAND widgetbox_code_tests)
  set_tests_properties(widgetbox_code_all PROPERTIES TIMEOUT 600)
endif()

if(TARGET widgetbox_native)
  # The platform module's shared core (pending values, poll, the wake) and its pure conversions,
  # on every platform; the threading case is what the tsan job is for.
  file(GLOB WB_NATIVE_TEST_SOURCES CONFIGURE_DEPENDS native/*.cpp)
  if(APPLE AND NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
    # The in-process AppKit tests (test_access_mac.mm: the NSAccessibility bridge on a real,
    # never-shown NSWindow), Objective-C++ with ARC.
    file(GLOB WB_NATIVE_TEST_MM CONFIGURE_DEPENDS native/*.mm)
    set_source_files_properties(${WB_NATIVE_TEST_MM} PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    list(APPEND WB_NATIVE_TEST_SOURCES ${WB_NATIVE_TEST_MM})
  endif()
  wb_reject_semicolon_test_names(${WB_NATIVE_TEST_SOURCES})
  find_package(Threads REQUIRED)
  add_executable(widgetbox_native_tests ${WB_NATIVE_TEST_SOURCES})
  target_link_libraries(widgetbox_native_tests PRIVATE widgetbox::native doctest::doctest Threads::Threads)
  # White-box: native_detail.hpp (detail::post).
  target_include_directories(widgetbox_native_tests PRIVATE "${PROJECT_SOURCE_DIR}/src/native")
  wb_set_warnings(widgetbox_native_tests)
  if(WB_NATIVE_TEST_MM)
    # As in src/native: CMake does not carry cxx_std_26 over to Objective-C++ (the .mm
    # static_asserts it).
    set_target_properties(widgetbox_native_tests PROPERTIES OBJCXX_STANDARD 26 OBJCXX_STANDARD_REQUIRED ON)
    target_link_libraries(widgetbox_native_tests PRIVATE "-framework Foundation" "-framework AppKit")
  endif()
  # at-spi2-core's constants (and the glib.h they include), when installed: the AT-SPI test checks
  # access_map_desktop's numbers against them. Linux only: a cross build (the wine job's MinGW) must
  # not find the host's .pc files.
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    pkg_check_modules(WB_ATSPI QUIET IMPORTED_TARGET atspi-2)
  endif()
  if(TARGET PkgConfig::WB_ATSPI)
    include(CheckIncludeFileCXX)
    set(CMAKE_REQUIRED_LIBRARIES PkgConfig::WB_ATSPI)
    check_include_file_cxx(atspi/atspi-constants.h WB_HAVE_ATSPI_HEADER)
    unset(CMAKE_REQUIRED_LIBRARIES)
    if(WB_HAVE_ATSPI_HEADER)
      target_link_libraries(widgetbox_native_tests PRIVATE PkgConfig::WB_ATSPI)
      target_compile_definitions(widgetbox_native_tests PRIVATE WB_HAVE_ATSPI_CONSTANTS=1)
    endif()
  endif()
  # libdbus's header, when installed: test_dbus_loader.cpp checks dbus_loader's declarations (the
  # iterator and DBusError sizes, the constants) against it. Include directories only: nothing links
  # libdbus, which dbus_loader.cpp loads at run time.
  if(PkgConfig_FOUND AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    pkg_check_modules(WB_DBUS QUIET dbus-1)
  endif()
  if(WB_DBUS_FOUND)
    include(CheckIncludeFileCXX)
    set(CMAKE_REQUIRED_INCLUDES ${WB_DBUS_INCLUDE_DIRS})
    check_include_file_cxx(dbus/dbus.h WB_HAVE_DBUS_HEADER)
    unset(CMAKE_REQUIRED_INCLUDES)
    if(WB_HAVE_DBUS_HEADER)
      target_include_directories(widgetbox_native_tests SYSTEM PRIVATE ${WB_DBUS_INCLUDE_DIRS})
      target_compile_definitions(widgetbox_native_tests PRIVATE WB_HAVE_DBUS_H=1)
    endif()
  endif()
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    # doctest 2.4.12 includes <ciso646>, which libstdc++ flags with #warning.
    target_compile_options(widgetbox_native_tests PRIVATE "-Wno-#warnings")
  endif()
  # TIMEOUT: a deadlock in the threading case fails it instead of hanging the suite.
  doctest_discover_tests(widgetbox_native_tests TEST_PREFIX "native: " PROPERTIES TIMEOUT 120)
  add_test(NAME widgetbox_native_all COMMAND widgetbox_native_tests)
  set_tests_properties(widgetbox_native_all PROPERTIES TIMEOUT 600)
  # The `dbus` suite on a private session bus of its own (dbus-test-session.conf: no service can be
  # auto-started). Everywhere else test_main.cpp unsets DBUS_SESSION_BUS_ADDRESS and
  # AT_SPI_BUS_ADDRESS, so no test reaches the developer's real session or accessibility bus;
  # WB_DBUS_TEST_SESSION=1 tells it this session is the private one. AT_SPI_BUS_ADDRESS is unset
  # here too: dbus-run-session replaces only the session address.
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_program(WB_DBUS_RUN_SESSION dbus-run-session)
  endif()
  # CI must run the AT-SPI test: a missing `dbus` package fails the job instead of skipping it.
  if(DEFINED ENV{CI} AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT WB_DBUS_RUN_SESSION)
    message(FATAL_ERROR "dbus-run-session not found: install the `dbus` package so CI runs the "
      "AT-SPI test (widgetbox_native_dbus)")
  endif()
  if(WB_DBUS_RUN_SESSION)
    add_test(NAME widgetbox_native_dbus COMMAND "${CMAKE_COMMAND}" -E env --unset=AT_SPI_BUS_ADDRESS
      WB_DBUS_TEST_SESSION=1 "${WB_DBUS_RUN_SESSION}"
      "--config-file=${CMAKE_CURRENT_SOURCE_DIR}/native/dbus-test-session.conf" --
      $<TARGET_FILE:widgetbox_native_tests> -ts=dbus)
    set_tests_properties(widgetbox_native_dbus PROPERTIES TIMEOUT 120)
  endif()
endif()

if(TARGET widgetbox_vulkan)
  # GPU-free cases of widgetbox::vulkan (dispatch, SPIR-V layout, ...): no loader, no device.
  file(GLOB WB_VULKAN_TEST_SOURCES CONFIGURE_DEPENDS vulkan/*.cpp)
  wb_reject_semicolon_test_names(${WB_VULKAN_TEST_SOURCES})

  # The test custom shader's SPIR-V (tests/shaders/compiled, committed; regenerated by
  # tools/compile_shaders.cmake from WB_TEST_SHADERS): the custom-shader ABI layout case.
  include(WidgetBoxEmbed)
  set(_wb_tint_spv "${CMAKE_CURRENT_SOURCE_DIR}/shaders/compiled/custom_tint.frag.spv")
  set(_wb_tint_cpp "${CMAKE_CURRENT_BINARY_DIR}/generated/custom_tint_frag_spv.cpp")
  wb_embed_file(INPUT "${_wb_tint_spv}" SYMBOL custom_tint_frag_spv OUTPUT "${_wb_tint_cpp}"
    NAMESPACE wb::vulkan::test)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_wb_tint_spv}")
  add_executable(widgetbox_vulkan_tests ${WB_VULKAN_TEST_SOURCES} "${_wb_tint_cpp}")
  target_link_libraries(widgetbox_vulkan_tests PRIVATE widgetbox::vulkan doctest::doctest)
  # White-box: the module's internal headers. VK_NO_PROTOTYPES as in the library, so a test can
  # never reference a loader symbol.
  target_include_directories(widgetbox_vulkan_tests PRIVATE "${PROJECT_SOURCE_DIR}/src/vulkan")
  target_compile_definitions(widgetbox_vulkan_tests PRIVATE VK_NO_PROTOTYPES)
  wb_set_warnings(widgetbox_vulkan_tests)
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    # doctest 2.4.12 includes <ciso646>, which libstdc++ flags with #warning.
    target_compile_options(widgetbox_vulkan_tests PRIVATE "-Wno-#warnings")
  endif()
  doctest_discover_tests(widgetbox_vulkan_tests TEST_PREFIX "vk: ")
  add_test(NAME widgetbox_vulkan_all COMMAND widgetbox_vulkan_tests)
endif()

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

  # Test-only Arabic font, whose letters join, not shipped.
  FetchContent_Declare(wb_noto_arabic
    URL https://github.com/notofonts/arabic/releases/download/NotoNaskhArabic-v2.021/NotoNaskhArabic-v2.021.zip
    URL_HASH SHA256=6c050ab9bd087d69b733c505a7576e60c528c2f33cd7b91005a5bd7da4514032
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
  FetchContent_MakeAvailable(wb_noto_arabic)
  set(WB_TEST_ARABIC_FONT_PATH
    "${wb_noto_arabic_SOURCE_DIR}/NotoNaskhArabic/unhinted/ttf/NotoNaskhArabic-Regular.ttf")
  file(SHA256 "${WB_TEST_ARABIC_FONT_PATH}" _wb_h)
  if(NOT _wb_h STREQUAL "c34fdbd98af4dbc45ca192a23d2eeb77032add83086f5fe32957d23b3f36b221")
    message(FATAL_ERROR "NotoNaskhArabic-Regular.ttf SHA256 mismatch: ${_wb_h}")
  endif()

  file(GLOB WB_TEXT_TEST_SOURCES CONFIGURE_DEPENDS text/*.cpp)
  wb_reject_semicolon_test_names(${WB_TEXT_TEST_SOURCES})

  add_executable(widgetbox_text_tests ${WB_TEXT_TEST_SOURCES})
  target_link_libraries(widgetbox_text_tests PRIVATE widgetbox::text doctest::doctest)
 # layout tests call the private layoutText directly, which needs the FreeType/HarfBuzz headers
  target_link_libraries(widgetbox_text_tests PRIVATE ${WB_FREETYPE_TARGET} ${WB_HARFBUZZ_TARGET})
  target_include_directories(widgetbox_text_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/common"
    "${CMAKE_CURRENT_SOURCE_DIR}/core" "${PROJECT_SOURCE_DIR}/src/text" "${PROJECT_SOURCE_DIR}/src/core")
  target_compile_definitions(widgetbox_text_tests PRIVATE
    WB_HARFBUZZ_RASTER=$<BOOL:${WB_HARFBUZZ_RASTER}> WB_TEST_FONTS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fonts"
    WB_TEST_HEBREW_FONT="${WB_TEST_HEBREW_FONT_PATH}"
    WB_TEST_ARABIC_FONT="${WB_TEST_ARABIC_FONT_PATH}")
  if(TARGET widgetbox_code)
    # The code editor's cards with real fonts (code_fixture.hpp, and src/code for code_detail.hpp).
    wb_reject_semicolon_test_names(code_text/test_code_text_shaping.cpp)
    target_sources(widgetbox_text_tests PRIVATE code_text/test_code_text_shaping.cpp)
    target_link_libraries(widgetbox_text_tests PRIVATE widgetbox::code)
    target_include_directories(widgetbox_text_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/code"
      "${CMAKE_CURRENT_SOURCE_DIR}/text" "${PROJECT_SOURCE_DIR}/src/code")
  endif()
  wb_set_warnings(widgetbox_text_tests)
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    # doctest 2.4.12 includes <ciso646>, which libstdc++ flags with #warning.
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
  if(WB_VULKAN_HEADERS_FETCHED)  # offline consumers resolve the headers the way this build did
    list(APPEND _wb_consumer_args -DVULKAN_HEADERS_SRC=${widgetbox_vulkan_headers_SOURCE_DIR})
  endif()
  add_test(NAME widgetbox_consumer_reuses_freetype_and_harfbuzz
    COMMAND ${CMAKE_COMMAND} ${_wb_consumer_args} -DHAS_HARFBUZZ=ON
      -DBUILD_DIR=${CMAKE_CURRENT_BINARY_DIR}/consumer-both -P ${CMAKE_CURRENT_SOURCE_DIR}/consumer/check.cmake)
  if(TARGET wb_harfbuzz)
    add_test(NAME widgetbox_consumer_reuses_freetype_builds_harfbuzz
      COMMAND ${CMAKE_COMMAND} ${_wb_consumer_args} -DHARFBUZZ_SRC=${widgetbox_harfbuzz_src_SOURCE_DIR}
        -DBUILD_DIR=${CMAKE_CURRENT_BINARY_DIR}/consumer-freetype -P ${CMAKE_CURRENT_SOURCE_DIR}/consumer/check.cmake)
    set_tests_properties(widgetbox_consumer_reuses_freetype_builds_harfbuzz PROPERTIES LABELS consumer)
  endif()
  set_tests_properties(widgetbox_consumer_reuses_freetype_and_harfbuzz PROPERTIES LABELS consumer)
  # A HarfBuzz package with a raster target: used from 14.5 on, and text is installed either way.
  foreach(_version 14.4.0 14.6.0)
    add_test(NAME widgetbox_consumer_harfbuzz_raster_${_version}
      COMMAND ${CMAKE_COMMAND} ${_wb_consumer_args} -DRASTER_VERSION=${_version}
        -DBUILD_DIR=${CMAKE_CURRENT_BINARY_DIR}/consumer-raster-${_version}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/consumer/check.cmake)
    set_tests_properties(widgetbox_consumer_harfbuzz_raster_${_version} PROPERTIES LABELS consumer)
  endforeach()
  # The system's raster library beside an app's own HarfBuzz: only that of the same release.
  foreach(_version 14.4.0 15.2.0)
    add_test(NAME widgetbox_consumer_harfbuzz_raster_${_version}_system
      COMMAND ${CMAKE_COMMAND} ${_wb_consumer_args} -DRASTER_VERSION=${_version} -DSYSTEM_RASTER_VERSION=15.2.0
        -DBUILD_DIR=${CMAKE_CURRENT_BINARY_DIR}/consumer-raster-system-${_version}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/consumer/check.cmake)
    set_tests_properties(widgetbox_consumer_harfbuzz_raster_${_version}_system PROPERTIES LABELS consumer)
  endforeach()
endif()

if(TARGET widgetbox_sdl3)
  # _wb_sdl3_tsan_env (the TSan suppressions, empty otherwise) is set by the top-level CMakeLists.
  # TIMEOUT: a deadlock (the live-resize watch, say) fails the case instead of hanging the suite.
  set(_wb_sdl3_test_props PROPERTIES TIMEOUT 120 ${_wb_sdl3_tsan_env})

  file(GLOB WB_SDL3_TEST_SOURCES CONFIGURE_DEPENDS sdl3/*.cpp)
  wb_reject_semicolon_test_names(${WB_SDL3_TEST_SOURCES})

  add_executable(widgetbox_sdl3_tests ${WB_SDL3_TEST_SOURCES})
  target_link_libraries(widgetbox_sdl3_tests PRIVATE widgetbox::sdl3 doctest::doctest)
  # Scratch files the tests write (App::loadTheme reads real files), created at configure time.
  file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/tmp")
  target_compile_definitions(widgetbox_sdl3_tests PRIVATE WB_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/tmp"
    WB_TEST_INTER_FONT="${PROJECT_SOURCE_DIR}/third_party/inter/Inter-Regular.ttf")
  target_include_directories(widgetbox_sdl3_tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/sdl3" "${CMAKE_CURRENT_SOURCE_DIR}/common" "${PROJECT_SOURCE_DIR}/src/sdl3")
  if(TARGET widgetbox_native)
    # White-box: native_detail.hpp (forceScreenReaderForTesting through detail::AppAccess).
    target_include_directories(widgetbox_sdl3_tests PRIVATE "${PROJECT_SOURCE_DIR}/src/native")
  endif()
  wb_set_warnings(widgetbox_sdl3_tests)
  # The child the process-launcher tests start. Its main is under tests/tools, which no glob picks
  # up (the sdl3 tests already have a main).
  add_executable(widgetbox_test_child tools/test_child_main.cpp)
  target_include_directories(widgetbox_test_child PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/common")
  wb_set_warnings(widgetbox_test_child)
  if(MSVC)
    # test_child.hpp uses std::getenv (C4996 under /W4 /WX). widgetbox_fake_lsp, which calls
    # runChildMode, has the same definition.
    target_compile_definitions(widgetbox_test_child PRIVATE _CRT_SECURE_NO_WARNINGS)
  endif()
  add_dependencies(widgetbox_sdl3_tests widgetbox_test_child)
  target_compile_definitions(widgetbox_sdl3_tests PRIVATE WB_TEST_CHILD="$<TARGET_FILE:widgetbox_test_child>")
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    # doctest 2.4.12 includes <ciso646>, which libstdc++ flags with #warning.
    target_compile_options(widgetbox_sdl3_tests PRIVATE "-Wno-#warnings")
  endif()
  doctest_discover_tests(widgetbox_sdl3_tests TEST_PREFIX "sdl3: " ${_wb_sdl3_test_props})
  # A program that includes app.hpp only.
  add_executable(widgetbox_app_only_test sdl3/app_only/main.cpp)
  target_link_libraries(widgetbox_app_only_test PRIVATE widgetbox::sdl3)
  wb_set_warnings(widgetbox_app_only_test)
  add_test(NAME app_header_alone COMMAND widgetbox_app_only_test)
  set_tests_properties(app_header_alone PROPERTIES TIMEOUT 120 ENVIRONMENT SDL_VIDEO_DRIVER=offscreen
    ${_wb_sdl3_tsan_env})
  add_test(NAME widgetbox_sdl3_all COMMAND widgetbox_sdl3_tests)
  # The whole suite under TSan can exceed the per-case 120 s.
  set_tests_properties(widgetbox_sdl3_all PROPERTIES TIMEOUT 600 ${_wb_sdl3_tsan_env})

  # The LSP client over real child processes (widgetbox::code with widgetbox::sdl3), against the
  # fake LSP server executable and widgetbox_test_child.
  if(TARGET widgetbox_code AND WIDGETBOX_CODE_LSP)
    # FakeLspServer over stdio. Its main is under tests/tools, which no glob picks up; it calls
    # runChildMode (tests/common/test_child.hpp) first.
    add_executable(widgetbox_fake_lsp tools/fake_lsp_main.cpp code/fake_lsp_server.cpp)
    target_link_libraries(widgetbox_fake_lsp PRIVATE widgetbox::code)
    target_include_directories(widgetbox_fake_lsp PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/common"
      "${CMAKE_CURRENT_SOURCE_DIR}/code")
    wb_set_warnings(widgetbox_fake_lsp)
    if(MSVC)
      # test_child.hpp uses std::getenv (C4996 under /W4 /WX).
      target_compile_definitions(widgetbox_fake_lsp PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()

    file(GLOB WB_CODE_SDL3_TEST_SOURCES CONFIGURE_DEPENDS code_sdl3/*.cpp)
    wb_reject_semicolon_test_names(${WB_CODE_SDL3_TEST_SOURCES})
    add_executable(widgetbox_code_sdl3_tests ${WB_CODE_SDL3_TEST_SOURCES})
    target_link_libraries(widgetbox_code_sdl3_tests PRIVATE widgetbox::code widgetbox::sdl3 doctest::doctest)
    target_compile_definitions(widgetbox_code_sdl3_tests PRIVATE WB_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/tmp"
      WB_TEST_CHILD="$<TARGET_FILE:widgetbox_test_child>" WB_FAKE_LSP="$<TARGET_FILE:widgetbox_fake_lsp>")
    # FakePlatform (tests/core), lsp_fixture.hpp (tests/code) and the white-box lsp_rpc.hpp.
    target_include_directories(widgetbox_code_sdl3_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/common"
      "${CMAKE_CURRENT_SOURCE_DIR}/core" "${CMAKE_CURRENT_SOURCE_DIR}/code" "${PROJECT_SOURCE_DIR}/src/code")
    wb_set_warnings(widgetbox_code_sdl3_tests)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
      # doctest 2.4.12 includes <ciso646>, which libstdc++ flags with #warning.
      target_compile_options(widgetbox_code_sdl3_tests PRIVATE "-Wno-#warnings")
    endif()
    add_dependencies(widgetbox_code_sdl3_tests widgetbox_test_child widgetbox_fake_lsp)
    # The fake's sanitizer reports go to files in tests/tmp (the cases set its log_path): a setup
    # removes old ones, and a check run after every code-sdl3 case fails when there are any.
    doctest_discover_tests(widgetbox_code_sdl3_tests TEST_PREFIX "code-sdl3: " ${_wb_sdl3_test_props}
      FIXTURES_REQUIRED wb_fake_lsp_san)
    add_test(NAME widgetbox_code_sdl3_all COMMAND widgetbox_code_sdl3_tests)
    set_tests_properties(widgetbox_code_sdl3_all PROPERTIES TIMEOUT 600 ${_wb_sdl3_tsan_env}
      FIXTURES_REQUIRED wb_fake_lsp_san)
    add_test(NAME code-sdl3-fake-sanitizer-logs-clear COMMAND ${CMAKE_COMMAND}
      -DDIR=${CMAKE_CURRENT_BINARY_DIR}/tmp -DMODE=clear -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_sanitizer_logs.cmake)
    add_test(NAME code-sdl3-fake-sanitizer-logs COMMAND ${CMAKE_COMMAND}
      -DDIR=${CMAKE_CURRENT_BINARY_DIR}/tmp -DMODE=check -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_sanitizer_logs.cmake)
    set_tests_properties(code-sdl3-fake-sanitizer-logs-clear PROPERTIES FIXTURES_SETUP wb_fake_lsp_san)
    set_tests_properties(code-sdl3-fake-sanitizer-logs PROPERTIES FIXTURES_CLEANUP wb_fake_lsp_san)
  endif()

  # GPU pixel tests: a separate executable that exits 77 (skipped) without an SDL_GPU device,
  # or fails when WB_REQUIRE_GPU is set. Listing its tests needs no GPU.
  file(GLOB WB_SDL3_GPU_TEST_SOURCES CONFIGURE_DEPENDS sdl3/gpu/*.cpp)
  wb_reject_semicolon_test_names(${WB_SDL3_GPU_TEST_SOURCES})

  # The test-only stages (tests/shaders/compiled, committed; regenerated by
  # tools/compile_shaders.cmake from WB_TEST_SHADERS) in every format: hashNoise for the GPU
  # hashNoise case, custom_tint for the custom-shader cases.
  include(WidgetBoxEmbed)
  set(_wb_noise_sources "")
  foreach(_wb_stem IN ITEMS hash_noise custom_tint)
    foreach(_wb_fmt IN ITEMS spv dxil msl)
      set(_wb_in "${CMAKE_CURRENT_SOURCE_DIR}/shaders/compiled/${_wb_stem}.frag.${_wb_fmt}")
      set(_wb_out "${CMAKE_CURRENT_BINARY_DIR}/generated/sdl3_${_wb_stem}_frag_${_wb_fmt}.cpp")
      if(_wb_fmt STREQUAL "msl")
        set(_wb_nul NUL_TERMINATE)
      else()
        set(_wb_nul "")
      endif()
      wb_embed_file(INPUT "${_wb_in}" SYMBOL ${_wb_stem}_frag_${_wb_fmt} OUTPUT "${_wb_out}"
        NAMESPACE wb::sdl3::test ${_wb_nul})
      set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_wb_in}")
      list(APPEND _wb_noise_sources "${_wb_out}")
    endforeach()
  endforeach()

  add_executable(widgetbox_sdl3_gpu_tests ${WB_SDL3_GPU_TEST_SOURCES} ${_wb_noise_sources})
  target_link_libraries(widgetbox_sdl3_gpu_tests PRIVATE widgetbox::sdl3 doctest::doctest)
  target_compile_definitions(widgetbox_sdl3_gpu_tests PRIVATE
    WB_TEST_ASSETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets" WB_TEST_FONTS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fonts")
  target_include_directories(widgetbox_sdl3_gpu_tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/sdl3/gpu" "${PROJECT_SOURCE_DIR}/src/sdl3" "${CMAKE_CURRENT_SOURCE_DIR}/common")
  wb_set_warnings(widgetbox_sdl3_gpu_tests)
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    # doctest 2.4.12 includes <ciso646>, which libstdc++ flags with #warning.
    target_compile_options(widgetbox_sdl3_gpu_tests PRIVATE "-Wno-#warnings")
  endif()
  # RESOURCE_LOCK: GPU cases never run concurrently under ctest -j. There is no whole-suite
  # backstop entry: it would double GPU contention, and the configure-time ';' check already
  # guarantees discovery sees every case.
  # WB_GPU_SKIP_EXITS: a case that cannot run here exits 77, so ctest reports it Not Run; direct
  # runs of the binary keep going.
  # TIMEOUT: a hung driver fails the case instead of holding the gpu lock for ctest's 1500 s.
  doctest_discover_tests(widgetbox_sdl3_gpu_tests TEST_PREFIX "gpu: "
    PROPERTIES SKIP_RETURN_CODE 77 LABELS gpu RESOURCE_LOCK gpu TIMEOUT 120 ENVIRONMENT WB_GPU_SKIP_EXITS=1)
  # The no-device gate: no backend skips (77), unless WB_REQUIRE_GPU turns it into a failure (1).
  add_test(NAME widgetbox_sdl3_gpu_gate_skips_without_backend
    COMMAND ${CMAKE_COMMAND} -DEXE=$<TARGET_FILE:widgetbox_sdl3_gpu_tests> -DEXPECT=77 -DREQUIRE=OFF
      -P ${CMAKE_CURRENT_SOURCE_DIR}/sdl3/gpu/expect_gate_exit.cmake)
  add_test(NAME widgetbox_sdl3_gpu_gate_fails_when_required
    COMMAND ${CMAKE_COMMAND} -DEXE=$<TARGET_FILE:widgetbox_sdl3_gpu_tests> -DEXPECT=1 -DREQUIRE=ON
      -P ${CMAKE_CURRENT_SOURCE_DIR}/sdl3/gpu/expect_gate_exit.cmake)
  set_tests_properties(widgetbox_sdl3_gpu_gate_skips_without_backend
    widgetbox_sdl3_gpu_gate_fails_when_required PROPERTIES LABELS gpu TIMEOUT 120)

  # Vulkan GPU tests: wb::vulkan on a real device, the loader from SDL, validation as an
  # assertion. Exits 77 (skipped) without a loader or a physical device, or fails when
  # WB_REQUIRE_GPU is set; fails a run without the validation layer when WB_REQUIRE_VALIDATION is
  # set. It links the allocation counter (alloc_counter.cpp replaces operator new), which cannot
  # link under ThreadSanitizer (see widgetbox_alloc_tests), and gpu is never run under TSan.
  if(TARGET widgetbox_vulkan AND NOT "${CMAKE_CXX_FLAGS} ${CMAKE_EXE_LINKER_FLAGS}" MATCHES "-fsanitize=[^ ]*thread")
    file(GLOB WB_VULKAN_GPU_TEST_SOURCES CONFIGURE_DEPENDS vulkan/gpu/*.cpp)
    wb_reject_semicolon_test_names(${WB_VULKAN_GPU_TEST_SOURCES})

    # The test-only stages' SPIR-V (as for widgetbox_sdl3_gpu_tests): the GPU hashNoise case and
    # the custom-shader cases.
    include(WidgetBoxEmbed)
    set(_wb_vk_stage_sources "")
    foreach(_wb_stem IN ITEMS custom_position hash_noise custom_tint)
      set(_wb_vk_in "${CMAKE_CURRENT_SOURCE_DIR}/shaders/compiled/${_wb_stem}.frag.spv")
      set(_wb_vk_out "${CMAKE_CURRENT_BINARY_DIR}/generated/vk_${_wb_stem}_frag_spv.cpp")
      wb_embed_file(INPUT "${_wb_vk_in}" SYMBOL ${_wb_stem}_frag_spv OUTPUT "${_wb_vk_out}"
        NAMESPACE wb::vulkan::test)
      set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_wb_vk_in}")
      list(APPEND _wb_vk_stage_sources "${_wb_vk_out}")
    endforeach()

    add_executable(widgetbox_vulkan_gpu_tests ${WB_VULKAN_GPU_TEST_SOURCES} alloc/alloc_counter.cpp
      ${_wb_vk_stage_sources})
    target_link_libraries(widgetbox_vulkan_gpu_tests PRIVATE widgetbox::vulkan widgetbox::sdl3 doctest::doctest)
    target_include_directories(widgetbox_vulkan_gpu_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/vulkan/gpu"
      "${CMAKE_CURRENT_SOURCE_DIR}/alloc" "${CMAKE_CURRENT_SOURCE_DIR}/core" "${PROJECT_SOURCE_DIR}/src/vulkan"
      "${PROJECT_SOURCE_DIR}/src/sdl3" "${CMAKE_CURRENT_SOURCE_DIR}/common")
    target_compile_definitions(widgetbox_vulkan_gpu_tests PRIVATE VK_NO_PROTOTYPES)
    if(TARGET widgetbox_text)
      # The parity window's text goes through wb::text when it is built.
      target_link_libraries(widgetbox_vulkan_gpu_tests PRIVATE widgetbox::text)
      target_compile_definitions(widgetbox_vulkan_gpu_tests PRIVATE WB_VK_HAS_TEXT=1
        WB_TEST_FONTS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fonts")
    endif()
    # Failed parity cases dump their images there (created by the sdl3 tests above).
    target_compile_definitions(widgetbox_vulkan_gpu_tests PRIVATE WB_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/tmp")
    wb_set_warnings(widgetbox_vulkan_gpu_tests)
    if(MSVC)
      # vk_main.cpp writes its PNG dumps with std::fopen (C4996 under /W4 /WX).
      target_compile_definitions(widgetbox_vulkan_gpu_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
      # doctest 2.4.12 includes <ciso646>, which libstdc++ flags with #warning.
      target_compile_options(widgetbox_vulkan_gpu_tests PRIVATE "-Wno-#warnings")
    endif()
    # As widgetbox_sdl3_gpu_tests: no backstop entry, one GPU case at a time, a hung driver fails.
    # WB_VK_SKIP_EXITS: a case that cannot run here (parity with only the NVIDIA proprietary
    # driver) exits 77, so ctest reports it Not Run; direct runs of the binary keep going.
    doctest_discover_tests(widgetbox_vulkan_gpu_tests TEST_PREFIX "vkgpu: "
      PROPERTIES SKIP_RETURN_CODE 77 LABELS gpu RESOURCE_LOCK gpu TIMEOUT 120 ENVIRONMENT WB_VK_SKIP_EXITS=1)
    # The no-device gate: a loader without drivers skips (77), unless WB_REQUIRE_GPU turns it into a
    # failure (1).
    add_test(NAME widgetbox_vulkan_gpu_gate_skips_without_device
      COMMAND ${CMAKE_COMMAND} -DEXE=$<TARGET_FILE:widgetbox_vulkan_gpu_tests> -DEXPECT=77 -DREQUIRE=OFF
        -P ${CMAKE_CURRENT_SOURCE_DIR}/vulkan/gpu/expect_vk_gate_exit.cmake)
    add_test(NAME widgetbox_vulkan_gpu_gate_fails_when_required
      COMMAND ${CMAKE_COMMAND} -DEXE=$<TARGET_FILE:widgetbox_vulkan_gpu_tests> -DEXPECT=1 -DREQUIRE=ON
        -P ${CMAKE_CURRENT_SOURCE_DIR}/vulkan/gpu/expect_vk_gate_exit.cmake)
    set_tests_properties(widgetbox_vulkan_gpu_gate_skips_without_device
      widgetbox_vulkan_gpu_gate_fails_when_required PROPERTIES LABELS gpu TIMEOUT 120)
  endif()

  # wb::App on wb::vulkan, on SDL's offscreen driver, with validation as an assertion. Exits 77
  # (skipped) without a loader or a physical device, or fails when WB_REQUIRE_GPU is set. A case that
  # needs a window exits 77 where the device presents to no headless surface (NVIDIA's driver).
  # sdl3/test_app.cpp is built a second time in it (test_app_on_vulkan.cpp). The allocation counter:
  # as for widgetbox_vulkan_gpu_tests.
  if(TARGET widgetbox_app_vulkan AND NOT "${CMAKE_CXX_FLAGS} ${CMAKE_EXE_LINKER_FLAGS}" MATCHES "-fsanitize=[^ ]*thread")
    file(GLOB WB_APP_VULKAN_TEST_SOURCES CONFIGURE_DEPENDS app_vulkan/*.cpp)
    wb_reject_semicolon_test_names(${WB_APP_VULKAN_TEST_SOURCES})
    add_executable(widgetbox_app_vulkan_tests ${WB_APP_VULKAN_TEST_SOURCES} alloc/alloc_counter.cpp)
    target_link_libraries(widgetbox_app_vulkan_tests PRIVATE widgetbox::app_vulkan doctest::doctest)
    target_include_directories(widgetbox_app_vulkan_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/app_vulkan"
      "${CMAKE_CURRENT_SOURCE_DIR}/alloc" "${CMAKE_CURRENT_SOURCE_DIR}/sdl3" "${PROJECT_SOURCE_DIR}/src/sdl3"
      "${PROJECT_SOURCE_DIR}/src/vulkan" "${PROJECT_SOURCE_DIR}/src/app_vulkan" "${CMAKE_CURRENT_SOURCE_DIR}/common")
    target_compile_definitions(widgetbox_app_vulkan_tests PRIVATE VK_NO_PROTOTYPES)
    if(TARGET widgetbox_native)  # test_app.cpp, as widgetbox_sdl3_tests
      target_link_libraries(widgetbox_app_vulkan_tests PRIVATE widgetbox::native)
      target_include_directories(widgetbox_app_vulkan_tests PRIVATE "${PROJECT_SOURCE_DIR}/src/native")
    endif()
    wb_set_warnings(widgetbox_app_vulkan_tests)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
      # doctest 2.4.12 includes <ciso646>, which libstdc++ flags with #warning.
      target_compile_options(widgetbox_app_vulkan_tests PRIVATE "-Wno-#warnings")
    endif()
    doctest_discover_tests(widgetbox_app_vulkan_tests TEST_PREFIX "appvk: "
      PROPERTIES SKIP_RETURN_CODE 77 LABELS gpu RESOURCE_LOCK gpu TIMEOUT 120)
    add_test(NAME widgetbox_app_vulkan_gate_skips_without_device
      COMMAND ${CMAKE_COMMAND} -DEXE=$<TARGET_FILE:widgetbox_app_vulkan_tests> -DEXPECT=77 -DREQUIRE=OFF
        -P ${CMAKE_CURRENT_SOURCE_DIR}/vulkan/gpu/expect_vk_gate_exit.cmake)
    add_test(NAME widgetbox_app_vulkan_gate_fails_when_required
      COMMAND ${CMAKE_COMMAND} -DEXE=$<TARGET_FILE:widgetbox_app_vulkan_tests> -DEXPECT=1 -DREQUIRE=ON
        -P ${CMAKE_CURRENT_SOURCE_DIR}/vulkan/gpu/expect_vk_gate_exit.cmake)
    set_tests_properties(widgetbox_app_vulkan_gate_skips_without_device
      widgetbox_app_vulkan_gate_fails_when_required PROPERTIES LABELS gpu TIMEOUT 120)
  endif()

  # Maintainer/CI check that the committed shader bytecode matches the GLSL sources. It builds
  # the pinned shader tools (network, several minutes on first run), so it is opt-in.
  option(WIDGETBOX_CHECK_SHADERS "Add a test that the committed shader bytecode is up to date" OFF)
  if(WIDGETBOX_CHECK_SHADERS)
    add_test(NAME widgetbox_shaders_up_to_date
      COMMAND ${CMAKE_COMMAND} -DCHECK=ON -DTOOLS_DIR=${CMAKE_BINARY_DIR}/shadertools
      -P ${PROJECT_SOURCE_DIR}/tools/compile_shaders.cmake)
    # Below the linux-clang23 job's 60-minute limit, so ctest reports the timeout first.
    set_tests_properties(widgetbox_shaders_up_to_date PROPERTIES TIMEOUT 2400)
  endif()

  # Configure-only: a consumer that already has an SDL3 target gets it reused, or named
  # through WIDGETBOX_SDL3_TARGET. Nothing is downloaded.
  set(_wb_sdl3_consumer_args
    -DWIDGETBOX_SOURCE_DIR=${PROJECT_SOURCE_DIR}
    -DGENERATOR=${CMAKE_GENERATOR}
    -DCXX_COMPILER=${CMAKE_CXX_COMPILER})
  if(WB_VULKAN_HEADERS_FETCHED)  # offline consumers resolve the headers the way this build did
    list(APPEND _wb_sdl3_consumer_args -DVULKAN_HEADERS_SRC=${widgetbox_vulkan_headers_SOURCE_DIR})
  endif()
  add_test(NAME widgetbox_consumer_reuses_sdl3
    COMMAND ${CMAKE_COMMAND} ${_wb_sdl3_consumer_args}
      -DBUILD_DIR=${CMAKE_CURRENT_BINARY_DIR}/consumer-sdl3 -P ${CMAKE_CURRENT_SOURCE_DIR}/consumer_sdl3/check.cmake)
  add_test(NAME widgetbox_consumer_overrides_sdl3
    COMMAND ${CMAKE_COMMAND} ${_wb_sdl3_consumer_args} -DOVERRIDE=ON
      -DBUILD_DIR=${CMAKE_CURRENT_BINARY_DIR}/consumer-sdl3-override -P ${CMAKE_CURRENT_SOURCE_DIR}/consumer_sdl3/check.cmake)
  add_test(NAME widgetbox_consumer_shared_libs_stay_static
    COMMAND ${CMAKE_COMMAND} ${_wb_sdl3_consumer_args} -DSHARED=ON
      -DBUILD_DIR=${CMAKE_CURRENT_BINARY_DIR}/consumer-sdl3-shared -P ${CMAKE_CURRENT_SOURCE_DIR}/consumer_sdl3/check.cmake)
  set_tests_properties(widgetbox_consumer_reuses_sdl3 widgetbox_consumer_overrides_sdl3
    widgetbox_consumer_shared_libs_stay_static PROPERTIES LABELS consumer)
endif()

if(WIDGETBOX_INSTALL AND TARGET widgetbox_sdl3)
  # Installs this build tree into a staged prefix, then builds and runs a find_package consumer
  # against it. Nothing is downloaded. TIMEOUT: the consumer build is a full C++ compile and link.
  # CXX_FLAGS, EXE_LINKER_FLAGS: the consumer is built like the libraries it links (sanitizer builds).
  set(_wb_install_vulkan_args "")
  if(WB_VULKAN_HEADERS_FETCHED)  # the consumer gets the headers this build fetched (none on the host)
    set(_wb_install_vulkan_args -DVULKAN_HEADERS_INCLUDE=${widgetbox_vulkan_headers_SOURCE_DIR}/include)
  endif()
  add_test(NAME widgetbox_consumer_find_package
    COMMAND ${CMAKE_COMMAND} -DBIN=${CMAKE_BINARY_DIR} -DCONFIG=$<CONFIG>
      -DSTAGE=${CMAKE_CURRENT_BINARY_DIR}/install-stage
      -DGENERATOR=${CMAKE_GENERATOR} -DCXX_COMPILER=${CMAKE_CXX_COMPILER}
      "-DCXX_FLAGS=${CMAKE_CXX_FLAGS}" "-DEXE_LINKER_FLAGS=${CMAKE_EXE_LINKER_FLAGS}"
      ${_wb_install_vulkan_args}
      -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/consumer_install
      -P ${CMAKE_CURRENT_SOURCE_DIR}/consumer_install/check.cmake)
  set_tests_properties(widgetbox_consumer_find_package PROPERTIES LABELS consumer TIMEOUT 1800
    ${_wb_sdl3_tsan_env})
endif()

# No test here reaches the developer's real session or accessibility bus (cmake/WidgetBoxTestEnv.cmake):
# every discovered and every add_test test runs with the D-Bus addresses unset, except
# widgetbox_native_dbus on its private bus.
foreach(_wb_target IN ITEMS widgetbox_core_tests widgetbox_alloc_tests widgetbox_code_tests widgetbox_native_tests
    widgetbox_vulkan_tests widgetbox_text_tests widgetbox_sdl3_tests widgetbox_code_sdl3_tests
    widgetbox_sdl3_gpu_tests widgetbox_vulkan_gpu_tests widgetbox_app_vulkan_tests)
  if(TARGET ${_wb_target})
    wb_no_real_dbus_discovered(${_wb_target})
  endif()
endforeach()
wb_no_real_dbus_directory()

# The API reference site tests (the Doxygen ones only with WIDGETBOX_BUILD_DOCS).
add_subdirectory(docs)
