# A project that uses an installed WidgetBox through find_package. Built and run by
# tests/consumer_install/check.cmake against a staged install prefix. With WB_CONSUMER_BOGUS it
# requests a component that does not exist, and configuring must fail. With WB_CONSUMER_CORE_ONLY
# it requests and links only core, which must work without SDL3 or the text dependencies, and
# does not get wb_add_app. Otherwise it also builds consumer_app with the installed wb_add_app
# (its module and Info.plist template).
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
else()
  find_package(WidgetBox 0.1 CONFIG REQUIRED COMPONENTS sdl3 OPTIONAL_COMPONENTS text)
endif()

add_executable(consumer main.cpp)
target_link_libraries(consumer PRIVATE widgetbox::sdl3)
target_compile_definitions(consumer PRIVATE WB_CONSUMER_TEXT=$<BOOL:${WidgetBox_text_FOUND}>)

wb_add_app(consumer_app SOURCES main.cpp)
target_compile_definitions(consumer_app PRIVATE WB_CONSUMER_TEXT=$<BOOL:${WidgetBox_text_FOUND}>)
