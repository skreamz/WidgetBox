cmake_minimum_required(VERSION 3.30)
project(WidgetBox VERSION 0.1.0 LANGUAGES CXX)

if(PROJECT_IS_TOP_LEVEL)
  set(_wb_top ON)
else()
  set(_wb_top OFF)
endif()

option(WIDGETBOX_BUILD_TESTS "Build WidgetBox tests" ${_wb_top})
option(WIDGETBOX_BUILD_EXAMPLES "Build WidgetBox examples" ${_wb_top})
option(WIDGETBOX_BACKEND_SDL3 "Build the SDL3 backend" OFF)
option(WIDGETBOX_TEXT "Build widgetbox::text (FreeType + HarfBuzz + embedded Inter)" ON)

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
  src/core/mono_test_font.cpp
  src/core/text_layout.cpp
  src/core/widgets.cpp
  src/core/render.cpp
  src/core/input.cpp
  src/core/focus.cpp
  src/core/backend.cpp
)

add_library(widgetbox_core ${WIDGETBOX_CORE_SOURCES})
add_library(widgetbox::core ALIAS widgetbox_core)
target_include_directories(widgetbox_core PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_compile_features(widgetbox_core PUBLIC cxx_std_26)
wb_set_warnings(widgetbox_core)

if(WIDGETBOX_TEXT)
  include(WidgetBoxTextDeps)
  add_subdirectory(src/text)
endif()

if(WIDGETBOX_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
