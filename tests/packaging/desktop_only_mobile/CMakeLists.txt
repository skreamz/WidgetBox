# A DESKTOP_ONLY app configured as a mobile build, for tests/packaging/check_desktop_only.cmake:
# wb_add_app must stop with a FATAL_ERROR before it creates any target. WIDGETBOX_SOURCE is the
# repository. WB_FIXTURE_PRETEND_ANDROID sets ANDROID (a real Android configure needs an NDK);
# wb_add_app's own ANDROID check is what the test exercises.
cmake_minimum_required(VERSION 3.30)
project(WidgetBoxDesktopOnlyMobile LANGUAGES CXX)

if(WB_FIXTURE_PRETEND_ANDROID)
  set(ANDROID ON)
endif()

add_library(fake_sdl3 INTERFACE)
add_library(SDL3::SDL3 ALIAS fake_sdl3)

add_subdirectory("${WIDGETBOX_SOURCE}" widgetbox)

wb_add_app(desk SOURCES ../consumer/main.cpp DESKTOP_ONLY)
