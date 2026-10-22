# wb_add_app: one call that builds a WidgetBox app for the desktop, Android or iOS.
#
#   wb_add_app(<target> SOURCES <src>... [BUNDLE_ID <id>] [DISPLAY_NAME <name>] [VERSION <x.y.z>])
#
# The source that defines `int main(int argc, char* argv[])` includes <widgetbox/main.hpp>.
#   - Desktop: an executable.
#   - Android: a SHARED library lib<target>.so, linked with -Wl,--no-undefined, for an
#     SDLActivity whose getLibraries() returns {"<target>"}. SDL3 is linked statically into it.
#   - iOS: a MACOSX_BUNDLE app with the Info.plist from Info.plist.in, for iPhone and iPad
#     (TARGETED_DEVICE_FAMILY 1,2), iOS 15.0 and later. With WIDGETBOX_IOS_TEAM set it is signed
#     by that development team; otherwise it is not signed (simulator builds).
# Defaults: BUNDLE_ID org.widgetbox.<target without "widgetbox_" and without "_"> (valid both as
# an iOS bundle id and an Android package), DISPLAY_NAME <target>, VERSION ${PROJECT_VERSION},
# or 1.0 when the project has no version.
#
# Included by WidgetBox's own build and by the installed WidgetBoxConfig.cmake (with the sdl3
# component), so consumers get it from find_package(WidgetBox).

# The Info.plist template: in-tree next to cmake/, installed next to this module.
function(_wb_app_plist_template out)
  set(_wb_candidates
    "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../platform/ios/Info.plist.in"
    "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/Info.plist.in")
  foreach(_wb_candidate IN LISTS _wb_candidates)
    if(EXISTS "${_wb_candidate}")
      cmake_path(NORMAL_PATH _wb_candidate)
      set(${out} "${_wb_candidate}" PARENT_SCOPE)
      return()
    endif()
  endforeach()
  list(JOIN _wb_candidates " or " _wb_text)
  message(FATAL_ERROR "wb_add_app: the iOS Info.plist template is missing (looked for ${_wb_text})")
endfunction()

function(wb_add_app target)
  cmake_parse_arguments(PARSE_ARGV 1 _wb "" "BUNDLE_ID;DISPLAY_NAME;VERSION" "SOURCES")
  if(_wb_UNPARSED_ARGUMENTS)
    message(FATAL_ERROR "wb_add_app(${target}): unexpected arguments: ${_wb_UNPARSED_ARGUMENTS}")
  endif()
  if(NOT _wb_SOURCES)
    message(FATAL_ERROR "wb_add_app(${target}): SOURCES is required")
  endif()
  if(NOT _wb_BUNDLE_ID)
    string(REGEX REPLACE "^widgetbox_" "" _wb_short "${target}")
    string(REPLACE "_" "" _wb_short "${_wb_short}")
    set(_wb_BUNDLE_ID "org.widgetbox.${_wb_short}")
  endif()
  if(NOT _wb_DISPLAY_NAME)
    set(_wb_DISPLAY_NAME "${target}")
  endif()
  if(NOT _wb_VERSION)
    if(PROJECT_VERSION)
      set(_wb_VERSION "${PROJECT_VERSION}")
    else()
      set(_wb_VERSION 1.0)
    endif()
  endif()
  # Resolved on every platform, so a broken install fails everywhere, not only on iOS.
  _wb_app_plist_template(_wb_plist)

  if(ANDROID)
    add_library(${target} SHARED ${_wb_SOURCES})
    target_link_options(${target} PRIVATE -Wl,--no-undefined)
  elseif(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    add_executable(${target} MACOSX_BUNDLE ${_wb_SOURCES})
    set_target_properties(${target} PROPERTIES
      MACOSX_BUNDLE_INFO_PLIST "${_wb_plist}"
      MACOSX_BUNDLE_GUI_IDENTIFIER "${_wb_BUNDLE_ID}"
      MACOSX_BUNDLE_BUNDLE_NAME "${_wb_DISPLAY_NAME}"
      MACOSX_BUNDLE_SHORT_VERSION_STRING "${_wb_VERSION}"
      MACOSX_BUNDLE_BUNDLE_VERSION "${_wb_VERSION}"
      XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "${_wb_BUNDLE_ID}"
      XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY "1,2"
      XCODE_ATTRIBUTE_IPHONEOS_DEPLOYMENT_TARGET 15.0)
    if(WIDGETBOX_IOS_TEAM)
      set_target_properties(${target} PROPERTIES
        XCODE_ATTRIBUTE_DEVELOPMENT_TEAM "${WIDGETBOX_IOS_TEAM}")
    else()
      set_target_properties(${target} PROPERTIES
        XCODE_ATTRIBUTE_CODE_SIGN_IDENTITY "-"
        XCODE_ATTRIBUTE_CODE_SIGNING_REQUIRED NO)
    endif()
  else()
    add_executable(${target} ${_wb_SOURCES})
  endif()

  target_link_libraries(${target} PRIVATE widgetbox::sdl3)
  if(COMMAND wb_set_warnings)
    wb_set_warnings(${target})
  endif()
endfunction()
