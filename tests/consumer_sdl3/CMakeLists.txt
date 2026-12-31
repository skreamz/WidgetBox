# A consumer that already has an SDL3 target adds WidgetBox. Configure-only: run by
# tests/consumer_sdl3/check.cmake. With WB_CONSUMER_OVERRIDE the target is called my_sdl and
# WIDGETBOX_SDL3_TARGET names it.
cmake_minimum_required(VERSION 3.30)
project(WidgetBoxSDL3Consumer LANGUAGES CXX)

if(WB_CONSUMER_OVERRIDE)
  add_library(my_sdl INTERFACE)
  set(_expected my_sdl)
else()
  add_library(fake_sdl3 INTERFACE)
  add_library(SDL3::SDL3 ALIAS fake_sdl3)
  set(_expected SDL3::SDL3)
endif()

add_subdirectory("${WIDGETBOX_SOURCE_DIR}" widgetbox)

if(NOT TARGET widgetbox::sdl3)
  message(FATAL_ERROR "widgetbox::sdl3 was not created")
endif()
FetchContent_GetProperties(widgetbox_sdl3)
if(widgetbox_sdl3_POPULATED)
  message(FATAL_ERROR "WidgetBox fetched SDL3 although the consumer supplied a target")
endif()
get_target_property(_links widgetbox_sdl3 LINK_LIBRARIES)
if(NOT "${_expected}" IN_LIST _links)
  message(FATAL_ERROR "widgetbox_sdl3 does not link the consumer's ${_expected}: ${_links}")
endif()
message(STATUS "WidgetBox consumer: widgetbox_sdl3 links ${_links}")

# WidgetBox builds with its Vulkan module by default, and then the App on Vulkan too.
if(NOT TARGET widgetbox::app_vulkan)
  message(FATAL_ERROR "widgetbox::app_vulkan was not created")
endif()

if(WB_CONSUMER_EXPECT_STATIC)
  foreach(_name widgetbox_core widgetbox_sdl3 widgetbox_app_vulkan)
    get_target_property(_t ${_name} TYPE)
    if(NOT _t STREQUAL "STATIC_LIBRARY")
      message(FATAL_ERROR "${_name} is ${_t}, expected STATIC_LIBRARY")
    endif()
  endforeach()
endif()
