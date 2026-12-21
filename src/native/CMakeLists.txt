# widgetbox::native: the platform module. One shared core (native.cpp: the pending values, poll
# and the wake) plus one file per platform area: the system settings, and on Android (android.cpp)
# the settings, the keyboard and the haptics together; on iOS keyboard_ios.mm adds the keyboard, and
# on Apple platforms haptics_apple.mm the haptics (haptics.cpp: their shared front); on iOS
# orientation_ios.mm the orientation and picker_ios.mm the document picker (native.cpp: the
# declining one elsewhere); on iOS access_ios.mm and on macOS access_mac.mm VoiceOver's elements.
# android_park.cpp (Android's park across an activity re-creation) builds everywhere, for the
# white-box tests. It links core only, and never SDL.
if(WIN32)
  # With the UI Automation bridge (access_win32.cpp: makeWin32AccessOut).
  set(_wb_native_platform settings_win32.cpp access_win32.cpp)
elseif(APPLE)
  set(_wb_native_platform settings_apple.mm)
elseif(ANDROID)
  # With the Java class org.widgetbox.app.WidgetBoxNative (platform/android).
  set(_wb_native_platform android.cpp)
else()
  # Linux and others: reports nothing.
  set(_wb_native_platform settings_none.cpp)
endif()

# access_map.cpp, access_snapshot.cpp and access_source.cpp: the accessibility mappings, the Android
# snapshot and the accessibility source, pure and compiled everywhere (tested on Linux).
add_library(widgetbox_native STATIC native.cpp haptics.cpp android_park.cpp access_map.cpp access_map_desktop.cpp access_text.cpp access_snapshot.cpp access_source.cpp
  ${_wb_native_platform})
add_library(widgetbox::native ALIAS widgetbox_native)
set_target_properties(widgetbox_native PROPERTIES POSITION_INDEPENDENT_CODE ON EXPORT_NAME native)
target_link_libraries(widgetbox_native PUBLIC widgetbox::core)
target_include_directories(widgetbox_native PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
if(WIN32)
  # RegGetValueW and SystemParametersInfoW; UI Automation, its BSTRs and SAFEARRAYs, and
  # SetWindowSubclass.
  target_link_libraries(widgetbox_native PRIVATE advapi32 user32 uiautomationcore ole32 oleaut32 comctl32)
elseif(ANDROID)
  # __android_log_print (the re-creation park's timeout).
  target_link_libraries(widgetbox_native PRIVATE log)
elseif(APPLE)
  # Haptics (Platform::Platform adds the source on Apple platforms).
  target_sources(widgetbox_native PRIVATE haptics_apple.mm)
  if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    # The keyboard rectangle (Platform::Platform adds the source under WB_NATIVE_IOS_KEYBOARD).
    target_sources(widgetbox_native PRIVATE keyboard_ios.mm)
    target_compile_definitions(widgetbox_native PRIVATE WB_NATIVE_IOS_KEYBOARD=1)
    # Platform::setOrientation (Platform::Platform adds the source under WB_NATIVE_IOS_ORIENTATION).
    target_sources(widgetbox_native PRIVATE orientation_ios.mm)
    target_compile_definitions(widgetbox_native PRIVATE WB_NATIVE_IOS_ORIENTATION=1)
    # The document picker (showDocumentPicker; native.cpp leaves out its declining one).
    target_sources(widgetbox_native PRIVATE picker_ios.mm)
    target_compile_definitions(widgetbox_native PRIVATE WB_NATIVE_IOS_PICKER=1)
    # The accessibility source (makeAccessSource) with VoiceOver's elements on SDL's view
    # (access_ios.mm: makeIosAccessOut). WB_NATIVE_IOS_ACCESS_ELEMENTS is target-wide, not in the
    # .mm: access_source.cpp and native.cpp leave out their stand-ins under it.
    target_sources(widgetbox_native PRIVATE access_ios.mm)
    target_compile_definitions(widgetbox_native PRIVATE WB_NATIVE_IOS_ACCESS=1 WB_NATIVE_IOS_ACCESS_ELEMENTS=1)
  else()
    # The accessibility source (makeAccessSource) with VoiceOver's NSAccessibilityElements on each
    # attached NSView (access_mac.mm: makeMacAccessOut). WB_NATIVE_MAC_ACCESS is target-wide:
    # access_source.cpp picks the source under it and native.cpp leaves out its stand-in of
    # accessElementsForTesting.
    target_sources(widgetbox_native PRIVATE access_mac.mm)
    target_compile_definitions(widgetbox_native PRIVATE WB_NATIVE_MAC_ACCESS=1)
  endif()
  set_source_files_properties(settings_apple.mm keyboard_ios.mm haptics_apple.mm orientation_ios.mm picker_ios.mm
    access_ios.mm access_mac.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
  # CMake does not carry core's cxx_std_26 over to Objective-C++ sources (they build as gnu++20,
  # also with the OBJCXX flags the root CMakeLists.txt fills in), so the standard is set here.
  # settings_apple.mm, keyboard_ios.mm, haptics_apple.mm, orientation_ios.mm, picker_ios.mm,
  # access_ios.mm and access_mac.mm static_assert it.
  set_target_properties(widgetbox_native PROPERTIES OBJCXX_STANDARD 26 OBJCXX_STANDARD_REQUIRED ON)
  if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    # UniformTypeIdentifiers (iOS 14+): the document picker's content types.
    target_link_libraries(widgetbox_native PRIVATE "-framework Foundation" "-framework UIKit"
      "-framework UniformTypeIdentifiers")
  else()
    target_link_libraries(widgetbox_native PRIVATE "-framework Foundation" "-framework AppKit")
  endif()
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  # The AT-SPI bridge (access_atspi.cpp: makeAtspiAccessOut; access_atspi_text.cpp: its Text and
  # EditableText) and the runtime-loaded libdbus (dbus_loader.cpp) it talks through: dlopen of
  # libdbus-1.so.3, no D-Bus header and no link to it.
  target_sources(widgetbox_native PRIVATE dbus_loader.cpp access_atspi.cpp access_atspi_text.cpp)
  target_link_libraries(widgetbox_native PRIVATE ${CMAKE_DL_LIBS})
endif()
target_compile_options(widgetbox_native PUBLIC $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
wb_set_warnings(widgetbox_native)
