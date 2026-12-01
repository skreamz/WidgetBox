# widgetbox::native: the platform module. One shared core (native.cpp: the pending values, poll
# and the wake) plus one file per platform area: the system settings now, the keyboard on
# Android and iOS next. It links core only, and never SDL.
if(WIN32)
  set(_wb_native_platform settings_win32.cpp)
elseif(APPLE)
  set(_wb_native_platform settings_apple.mm)
else()
  # Linux and others (Android until its settings arrive): reports nothing.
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
  if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    target_link_libraries(widgetbox_native PRIVATE "-framework Foundation" "-framework UIKit")
  else()
    target_link_libraries(widgetbox_native PRIVATE "-framework Foundation" "-framework AppKit")
  endif()
endif()
target_compile_options(widgetbox_native PUBLIC $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
wb_set_warnings(widgetbox_native)
