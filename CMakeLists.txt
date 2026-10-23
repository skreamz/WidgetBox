cmake_minimum_required(VERSION 3.30)
project(WidgetBox VERSION 0.1.0 LANGUAGES CXX)

if(BUILD_SHARED_LIBS)
  message(STATUS "WidgetBox: BUILD_SHARED_LIBS is ON, but WidgetBox libraries are always static (DLL exports are not supported yet)")
endif()

if(PROJECT_IS_TOP_LEVEL)
  set(_wb_top ON)
else()
  set(_wb_top OFF)
endif()

option(WIDGETBOX_BUILD_TESTS "Build WidgetBox tests" ${_wb_top})
option(WIDGETBOX_BUILD_EXAMPLES "Build WidgetBox examples" ${_wb_top})
option(WIDGETBOX_BACKEND_SDL3 "Build the SDL3 backend and wb::App" ON)
option(WIDGETBOX_TEXT "Build widgetbox::text (FreeType + HarfBuzz + embedded Inter)" ON)
option(WIDGETBOX_INSTALL "Generate install rules and the WidgetBox CMake package" ${_wb_top})
option(WIDGETBOX_BUILD_MOBILE_SMOKE "Build the mobile smoke app" ${WIDGETBOX_BUILD_TESTS})

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(WidgetBoxWarnings)

# Add new core sources to this list.
set(WIDGETBOX_CORE_SOURCES
  src/core/color.cpp
  src/core/painter.cpp
  src/core/widget.cpp
  src/core/context.cpp
  src/core/layout.cpp
  src/core/theme.cpp
  src/core/themes_builtin.cpp
  src/core/theme_parse.cpp
  src/core/mono_test_font.cpp
  src/core/text_layout.cpp
  src/core/toggles.cpp
  src/core/range_widgets.cpp
  src/core/scroll_area.cpp
  src/core/text_field.cpp
  src/core/widgets.cpp
  src/core/widget_text.cpp
  src/core/render.cpp
  src/core/input.cpp
  src/core/focus.cpp
  src/core/popup.cpp
  src/core/dropdown.cpp
  src/core/backend.cpp
)

add_library(widgetbox_core STATIC ${WIDGETBOX_CORE_SOURCES})
add_library(widgetbox::core ALIAS widgetbox_core)
include(GNUInstallDirs)
target_include_directories(widgetbox_core PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_compile_features(widgetbox_core PUBLIC cxx_std_26)
set_target_properties(widgetbox_core PROPERTIES POSITION_INDEPENDENT_CODE ON EXPORT_NAME core)
# Consumers' MSVC must read our sources and headers as UTF-8, not the active code page.
target_compile_options(widgetbox_core PUBLIC $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
wb_set_warnings(widgetbox_core)

# Public headers must be pure ASCII, so they compile under any source encoding.
file(GLOB_RECURSE _wb_public_headers CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/include/*.hpp" "${CMAKE_CURRENT_SOURCE_DIR}/include/*.h")
foreach(_wb_header IN LISTS _wb_public_headers)
  file(READ "${_wb_header}" _wb_hex HEX)
  string(REGEX REPLACE "([0-9a-f][0-9a-f])" " \\1" _wb_hex "${_wb_hex}")
  if(_wb_hex MATCHES " [89a-f][0-9a-f]")
    message(FATAL_ERROR "${_wb_header}: public headers must be pure ASCII (found a byte >= 0x80)")
  endif()
endforeach()

if(WIDGETBOX_TEXT)
  include(WidgetBoxTextDeps)
  add_subdirectory(src/text)
endif()

if(WIDGETBOX_BACKEND_SDL3)
  include(WidgetBoxSDL3)
  add_subdirectory(src/sdl3)
  # wb_add_app, for the examples and the mobile smoke app.
  include(WidgetBoxApp)
endif()

if(WIDGETBOX_BUILD_TESTS)
  enable_testing()
  # TSan builds: every test that initialises SDL (tests/, tests/mobile, examples/) appends this to
  # its properties, which suppresses the libdbus-internal report from SDL_Init/SDL_Quit (see the
  # file). string_append keeps a developer's own TSAN_OPTIONS. Empty otherwise.
  set(_wb_sdl3_tsan_env "")
  if("${CMAKE_CXX_FLAGS} ${CMAKE_EXE_LINKER_FLAGS}" MATCHES "-fsanitize=[^ ]*thread")
    set(_wb_sdl3_tsan_env ENVIRONMENT_MODIFICATION
      "TSAN_OPTIONS=string_append::suppressions=${PROJECT_SOURCE_DIR}/tests/sanitizers/tsan.supp")
  endif()
  add_subdirectory(tests)
endif()

# After enable_testing(), so its ctests register.
if(WIDGETBOX_BUILD_MOBILE_SMOKE AND TARGET widgetbox_sdl3)
  add_subdirectory(tests/mobile)
endif()

if(WIDGETBOX_BUILD_EXAMPLES AND TARGET widgetbox_sdl3)
  add_subdirectory(examples)
endif()

if(WIDGETBOX_INSTALL)
  include(WidgetBoxInstall)
endif()
