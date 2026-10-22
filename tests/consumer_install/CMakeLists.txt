# A project that uses an installed WidgetBox through find_package. Built and run by
# tests/consumer_install/check.cmake against a staged install prefix. With WB_CONSUMER_BOGUS it
# requests a component that does not exist, and configuring must fail.
cmake_minimum_required(VERSION 3.30)
project(WidgetBoxInstallConsumer LANGUAGES CXX)

if(WB_CONSUMER_BOGUS)
  find_package(WidgetBox 0.1 CONFIG REQUIRED COMPONENTS bogus)
else()
  find_package(WidgetBox 0.1 CONFIG REQUIRED COMPONENTS sdl3 OPTIONAL_COMPONENTS text)
endif()

add_executable(consumer main.cpp)
target_link_libraries(consumer PRIVATE widgetbox::sdl3)
target_compile_definitions(consumer PRIVATE WB_CONSUMER_TEXT=$<BOOL:${WidgetBox_text_FOUND}>)
