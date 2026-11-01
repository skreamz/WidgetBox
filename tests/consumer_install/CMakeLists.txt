# A project that uses an installed WidgetBox through find_package. Built and run by
# tests/consumer_install/check.cmake against a staged install prefix. With WB_CONSUMER_BOGUS it
# requests a component that does not exist, and configuring must fail. With WB_CONSUMER_CORE_ONLY
# it requests and links only core, which must work without SDL3 or the text dependencies, and
# does not get wb_add_app. Otherwise it also builds consumer_app with the installed wb_add_app
# (its module and Info.plist template), and links widgetbox::code when that is installed. With
# WB_CONSUMER_VULKAN it also requires vulkan, resolved with the system Vulkan headers, and builds
# consumer_vulkan, which must not reference the Vulkan loader.
cmake_minimum_required(VERSION 3.30)
project(WidgetBoxInstallConsumer LANGUAGES CXX)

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
elseif(WB_CONSUMER_VULKAN)
  find_package(WidgetBox 0.1 CONFIG REQUIRED COMPONENTS sdl3 vulkan OPTIONAL_COMPONENTS text code)
  if(NOT TARGET Vulkan::Headers)
    message(FATAL_ERROR "find_package(WidgetBox COMPONENTS vulkan) did not provide Vulkan::Headers")
  endif()
  add_executable(consumer_vulkan vulkan_main.cpp)
  target_link_libraries(consumer_vulkan PRIVATE widgetbox::vulkan)
else()
  find_package(WidgetBox 0.1 CONFIG REQUIRED COMPONENTS sdl3 OPTIONAL_COMPONENTS text code)
endif()

add_executable(consumer main.cpp)
target_link_libraries(consumer PRIVATE widgetbox::sdl3)
wb_add_app(consumer_app SOURCES main.cpp)
foreach(_target IN ITEMS consumer consumer_app)
  target_compile_definitions(${_target} PRIVATE WB_CONSUMER_TEXT=$<BOOL:${WidgetBox_text_FOUND}>
    WB_CONSUMER_CODE=$<BOOL:${WidgetBox_code_FOUND}>)
  if(WidgetBox_code_FOUND)
    target_link_libraries(${_target} PRIVATE widgetbox::code)
  endif()
endforeach()
