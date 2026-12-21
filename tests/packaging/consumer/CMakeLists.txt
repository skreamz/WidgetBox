# A consumer of WidgetBox's source tree (add_subdirectory) with three apps, for
# tests/packaging/check_android_project.cmake: the generated Android Gradle projects of the first
# two are checked (configure only, plus consumer_one's icons); consumer_desk is DESKTOP_ONLY and
# must get none. WIDGETBOX_SOURCE is the repository.
# WB_FIXTURE_FAKE_SDL3 supplies an empty SDL3::SDL3 so the configure fetches nothing (the apps are
# never compiled). CONSUMER_BUILD_NUMBER is consumer_one's BUILD_NUMBER.
cmake_minimum_required(VERSION 3.30)
project(WidgetBoxPackagingConsumer LANGUAGES CXX)

if(WB_FIXTURE_FAKE_SDL3)
  add_library(fake_sdl3 INTERFACE)
  add_library(SDL3::SDL3 ALIAS fake_sdl3)
endif()

add_subdirectory("${WIDGETBOX_SOURCE}" widgetbox)

set(CONSUMER_BUILD_NUMBER 42 CACHE STRING "consumer_one's BUILD_NUMBER")

# An icon path with a space.
configure_file(icon.svg "${CMAKE_CURRENT_BINARY_DIR}/my icon.svg" COPYONLY)

wb_add_app(consumer_one SOURCES main.cpp BUNDLE_ID org.widgetbox.consumerone
  ICON "${CMAKE_CURRENT_BINARY_DIR}/my icon.svg" ICON_BACKGROUND "#102030"
  VERSION 2.3.4 BUILD_NUMBER ${CONSUMER_BUILD_NUMBER}
  ORIENTATIONS landscape
  PERMISSIONS internet "camera:Takes photos"
  ANDROID_SOFT_INPUT pan
  ANDROID_CONFIG_CHANGES mnc density mcc
  ANDROID_KEYSTORE ks.jks ANDROID_KEY_ALIAS upload
  DISPLAY_NAME "Tom & Jerry's  %d %s")

# No BUNDLE_ID: the default org.widgetbox.consumertwo with a WARNING, and its store targets
# (_apk, _aab) fail when built.
wb_add_app(consumer_two SOURCES main.cpp)

# A desktop-only app in the same tree: no Android project, no apk/aab targets. A phone build of
# the tree (the native configure Gradle runs for consumer_one) must not see it: DESKTOP_ONLY
# there is an error.
# CONSOLE: a console-subsystem executable on Windows (the others are GUI ones); the check reads
# each desktop app's WIN32_EXECUTABLE from win32_executable.txt.
if(NOT ANDROID AND NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
  wb_add_app(consumer_desk SOURCES main.cpp DESKTOP_ONLY CONSOLE
    ICON "${CMAKE_CURRENT_BINARY_DIR}/my icon.svg")
  file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/win32_executable.txt" CONTENT
    "consumer_one=$<TARGET_PROPERTY:consumer_one,WIN32_EXECUTABLE>\nconsumer_desk=$<TARGET_PROPERTY:consumer_desk,WIN32_EXECUTABLE>\n")
endif()
