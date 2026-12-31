# A project that uses an installed WidgetBox through find_package. Built and run by
# tests/consumer_install/check.cmake against a staged install prefix. With WB_CONSUMER_BOGUS it
# requests a component that does not exist, and configuring must fail. With WB_CONSUMER_CORE_ONLY
# it requests and links only core, which must work without SDL3 or the text dependencies, and
# does not get wb_add_app. Otherwise it also builds consumer_app with the installed wb_add_app
# (its module and Info.plist template), and links widgetbox::code when that is installed. With
# WB_CONSUMER_VULKAN (an install that has vulkan) it also asks for vulkan, which resolves with this
# machine's Vulkan headers, and builds consumer_vulkan, which must not reference the Vulkan loader.
# A machine without Vulkan headers (CI runners that install none) skips consumer_vulkan, but only
# after checking that the headers really cannot be found, so the package never hides headers it
# should have found. WB_CONSUMER_VULKAN_HEADERS_INCLUDE (a directory the parent fetched Vulkan-Headers
# into) defines Vulkan::Headers before find_package, as a host with its own headers would.
# WB_CONSUMER_VULKAN_BUILT (cache) tells check.cmake which happened. It also builds
# consumer_app_vulkan with app_vulkan, which is there whenever vulkan is. With WB_CONSUMER_REQUIRED
# it only requires that component: vulkan and app_vulkan must fail without headers.
cmake_minimum_required(VERSION 3.30)
project(WidgetBoxInstallConsumer LANGUAGES CXX)

if(WB_CONSUMER_VULKAN_HEADERS_INCLUDE AND NOT TARGET Vulkan::Headers)
  add_library(Vulkan::Headers INTERFACE IMPORTED)
  set_target_properties(Vulkan::Headers PROPERTIES
    INTERFACE_INCLUDE_DIRECTORIES "${WB_CONSUMER_VULKAN_HEADERS_INCLUDE}")
endif()

if(WB_CONSUMER_BOGUS)
  find_package(WidgetBox 0.1 CONFIG REQUIRED COMPONENTS bogus)
elseif(WB_CONSUMER_CORE_ONLY)
  find_package(WidgetBox 0.1 CONFIG REQUIRED COMPONENTS core)
  if(COMMAND wb_add_app)
    message(FATAL_ERROR "a core-only find_package(WidgetBox) defined wb_add_app")
  endif()
  add_executable(consumer_core core_main.cpp)
  target_link_libraries(consumer_core PRIVATE widgetbox::core)
  return()
elseif(WB_CONSUMER_REQUIRED)
  find_package(WidgetBox 0.1 CONFIG REQUIRED COMPONENTS ${WB_CONSUMER_REQUIRED})
  return()
elseif(WB_CONSUMER_VULKAN)
  find_package(WidgetBox 0.1 CONFIG REQUIRED COMPONENTS sdl3 OPTIONAL_COMPONENTS text code vulkan app_vulkan)
  if(NOT "${WidgetBox_app_vulkan_FOUND}" STREQUAL "${WidgetBox_vulkan_FOUND}")
    message(FATAL_ERROR "find_package(WidgetBox): vulkan found: ${WidgetBox_vulkan_FOUND}, but app_vulkan: "
                        "${WidgetBox_app_vulkan_FOUND}")
  endif()
  if(WidgetBox_vulkan_FOUND)
    if(NOT TARGET Vulkan::Headers)
      message(FATAL_ERROR "find_package(WidgetBox COMPONENTS vulkan) did not provide Vulkan::Headers")
    endif()
    add_executable(consumer_vulkan vulkan_main.cpp)
    target_link_libraries(consumer_vulkan PRIVATE widgetbox::vulkan)
    add_executable(consumer_app_vulkan app_vulkan_main.cpp)
    target_link_libraries(consumer_app_vulkan PRIVATE widgetbox::app_vulkan)
  else()
    # The package's own two-step lookup, repeated: if it finds headers, the package missed them.
    find_package(VulkanHeaders CONFIG QUIET)
    if(NOT TARGET Vulkan::Headers)
      find_package(Vulkan QUIET)
    endif()
    if(TARGET Vulkan::Headers)
      message(FATAL_ERROR "Vulkan::Headers is findable here, but find_package(WidgetBox) reported vulkan not found")
    endif()
    message(STATUS "consumer: no Vulkan headers on this machine, consumer_vulkan is not built")
  endif()
  set(WB_CONSUMER_VULKAN_BUILT ${WidgetBox_vulkan_FOUND} CACHE BOOL "consumer_vulkan was built" FORCE)
else()
  find_package(WidgetBox 0.1 CONFIG REQUIRED COMPONENTS sdl3 OPTIONAL_COMPONENTS text code)
endif()

add_executable(consumer main.cpp)
target_link_libraries(consumer PRIVATE widgetbox::sdl3)
# ICON: the installed wb_add_app builds the host icon tool from the installed sources (a nested
# build), generates the icon files and embeds the window icon.
wb_add_app(consumer_app SOURCES main.cpp ICON icon.svg)
foreach(_target IN ITEMS consumer consumer_app)
  target_compile_definitions(${_target} PRIVATE WB_CONSUMER_TEXT=$<BOOL:${WidgetBox_text_FOUND}>
    WB_CONSUMER_CODE=$<BOOL:${WidgetBox_code_FOUND}>)
  if(WidgetBox_code_FOUND)
    target_link_libraries(${_target} PRIVATE widgetbox::code)
  endif()
endforeach()
