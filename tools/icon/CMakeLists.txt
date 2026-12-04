# widgetbox_icon: host-only icon tooling. widgetbox_icon_lib is the image core and the icon sets
# (static, not installed, not public); widgetbox_icon is the command line over them.
#
# This file also works on its own, as the project's top level: wb_add_app builds it that way
# (cmake -S <this directory>) when the tool cannot come from the main build, namely when
# cross-compiling (see _wb_app_icon_tool in cmake/WidgetBoxAppIcon.cmake). Its third_party
# directory is next to it when installed (<prefix>/lib/cmake/WidgetBox/icon/third_party) and two
# levels up in the source tree.
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
  cmake_minimum_required(VERSION 3.30)
  project(WidgetBoxIconTool LANGUAGES CXX)
  if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
  endif()
  if(NOT COMMAND wb_set_warnings)  # the tool needs no warning flags to build
    function(wb_set_warnings)
    endfunction()
  endif()
  if(NOT WB_CXX_STANDARD_FEATURE)
    if("cxx_std_26" IN_LIST CMAKE_CXX_COMPILE_FEATURES)
      set(WB_CXX_STANDARD_FEATURE cxx_std_26)
    else()
      set(WB_CXX_STANDARD_FEATURE cxx_std_23)
    endif()
  endif()
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/stb/stb_image.h")
  set(_wb_icon_third_party "${CMAKE_CURRENT_SOURCE_DIR}/third_party")
else()
  set(_wb_icon_third_party "${CMAKE_CURRENT_SOURCE_DIR}/../../third_party")
endif()

add_library(widgetbox_icon_lib STATIC icon_image.cpp icon_sets.cpp)
target_include_directories(widgetbox_icon_lib PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
# The vendored single-header libraries: SYSTEM silences warnings in their implementation code.
target_include_directories(widgetbox_icon_lib SYSTEM PRIVATE
  "${_wb_icon_third_party}/stb"
  "${_wb_icon_third_party}/nanosvg")
target_compile_features(widgetbox_icon_lib PUBLIC ${WB_CXX_STANDARD_FEATURE})
wb_set_warnings(widgetbox_icon_lib)

add_executable(widgetbox_icon main.cpp)
target_link_libraries(widgetbox_icon PRIVATE widgetbox_icon_lib)
wb_set_warnings(widgetbox_icon)
