# widgetbox::native: the platform module. One shared core (native.cpp: the pending values, poll
# and the wake) plus one file per platform area: the system settings, and on Android (android.cpp)
# the settings and the keyboard together; iOS's keyboard next. It links core only, and never SDL.
if(WIN32)
  set(_wb_native_platform settings_win32.cpp)
elseif(APPLE)
  set(_wb_native_platform settings_apple.mm)
elseif(ANDROID)
  # With the Java class org.widgetbox.app.WidgetBoxNative (platform/android).
  set(_wb_native_platform android.cpp)
else()
  # Linux and others: reports nothing.
  set(_wb_native_platform settings_none.cpp)
endif()

add_library(widgetbox_native STATIC native.cpp ${_wb_native_platform})
add_library(widgetbox::native ALIAS widgetbox_native)
set_target_properties(widgetbox_native PROPERTIES POSITION_INDEPENDENT_CODE ON EXPORT_NAME native)
target_link_libraries(widgetbox_native PUBLIC widgetbox::core)
target_include_directories(widgetbox_native PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
if(WIN32)
  # RegGetValueW and SystemParametersInfoW.
  target_link_libraries(widgetbox_native PRIVATE advapi32 user32)
elseif(APPLE)
  set_source_files_properties(settings_apple.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
  # CMake does not carry core's cxx_std_26 over to Objective-C++ sources (they build as gnu++20,
  # also with the OBJCXX flags the root CMakeLists.txt fills in), so the standard is set here.
  # settings_apple.mm static_asserts it.
  set_target_properties(widgetbox_native PROPERTIES OBJCXX_STANDARD 26 OBJCXX_STANDARD_REQUIRED ON)
  if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    target_link_libraries(widgetbox_native PRIVATE "-framework Foundation" "-framework UIKit")
  else()
    target_link_libraries(widgetbox_native PRIVATE "-framework Foundation" "-framework AppKit")
  endif()
endif()
target_compile_options(widgetbox_native PUBLIC $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
wb_set_warnings(widgetbox_native)
