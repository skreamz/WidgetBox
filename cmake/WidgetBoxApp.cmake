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
# It links widgetbox::sdl3 and adds no compile flags of its own.
#
# BUNDLE_ID must be valid both as an iOS bundle id and as an Android package: two or more
# dot-separated parts, each a letter followed by letters and digits (no '-', no '_'), and no part
# a Java keyword (new, class, int, ...). Anything else is a FATAL_ERROR. The default is
# org.widgetbox.<name>, where <name> is the target without a leading "widgetbox_", lowercased,
# with every character other than a-z and 0-9 removed, prefixed with "app" when it then starts
# with a digit, is empty or is a Java keyword (my-app -> myapp, 2048game -> app2048game,
# new -> appnew).
# DISPLAY_NAME defaults to <target>. VERSION defaults to ${PROJECT_VERSION}, or 1.0 when that is
# empty. Its first three numeric parts are both CFBundleVersion and CFBundleShortVersionString,
# which allow at most three (a longer version is truncated, with a warning).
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

# <out> is TRUE when <word> is a Java keyword or literal, which Android rejects as a package
# name part. A function, not a variable: wb_add_app may be called from any directory.
function(_wb_app_is_java_keyword out word)
  set(_wb_keywords
    abstract assert boolean break byte case catch char class const continue default do double
    else enum extends false final finally float for goto if implements import instanceof int
    interface long native new null package private protected public return short static
    strictfp super switch synchronized this throw throws transient true try void volatile while)
  if(word IN_LIST _wb_keywords)
    set(${out} TRUE PARENT_SCOPE)
  else()
    set(${out} FALSE PARENT_SCOPE)
  endif()
endfunction()

# The default bundle id for <target> (see the header).
function(_wb_app_default_bundle_id out target)
  string(REGEX REPLACE "^widgetbox_" "" _wb_name "${target}")
  string(TOLOWER "${_wb_name}" _wb_name)
  string(REGEX REPLACE "[^a-z0-9]" "" _wb_name "${_wb_name}")
  _wb_app_is_java_keyword(_wb_keyword "${_wb_name}")
  if(_wb_name STREQUAL "" OR _wb_name MATCHES "^[0-9]" OR _wb_keyword)
    set(_wb_name "app${_wb_name}")
  endif()
  set(${out} "org.widgetbox.${_wb_name}" PARENT_SCOPE)
endfunction()

# FATAL_ERROR unless <id> is valid as both an iOS bundle id and an Android package.
function(_wb_app_check_bundle_id target id)
  set(_wb_why "")
  if(NOT id MATCHES "^[A-Za-z][A-Za-z0-9]*(\\.[A-Za-z][A-Za-z0-9]*)+$")
    string(CONCAT _wb_why "it needs two or more dot-separated parts, each a letter followed by "
                          "letters and digits (no '-', '_' or other characters)")
  else()
    string(REPLACE "." ";" _wb_parts "${id}")
    foreach(_wb_part IN LISTS _wb_parts)
      _wb_app_is_java_keyword(_wb_keyword "${_wb_part}")
      if(_wb_keyword)
        set(_wb_why "its part '${_wb_part}' is a Java keyword, which Android rejects")
        break()
      endif()
    endforeach()
  endif()
  if(NOT _wb_why STREQUAL "")
    message(FATAL_ERROR "wb_add_app(${target}): BUNDLE_ID '${id}' is not valid as both an iOS "
                        "bundle id and an Android package: ${_wb_why}")
  endif()
endfunction()

# CFBundleVersion and CFBundleShortVersionString: the first three numeric parts of <version>,
# with a warning when more are dropped.
function(_wb_app_short_version out target version)
  set(_wb_short "${version}")
  if(version MATCHES "^([0-9]+\\.[0-9]+\\.[0-9]+)\\.[0-9]+(\\.[0-9]+)*$")
    set(_wb_short "${CMAKE_MATCH_1}")
    message(WARNING "wb_add_app(${target}): VERSION ${version} has more than 3 parts; "
                    "CFBundleVersion and CFBundleShortVersionString use ${_wb_short}")
  endif()
  set(${out} "${_wb_short}" PARENT_SCOPE)
endfunction()

# The default VERSION: the calling project's PROJECT_VERSION, or 1.0 when it is undefined (a
# project() without VERSION) or empty. DEFINED first: if() would otherwise compare an undefined
# variable's name.
function(_wb_app_default_version out)
  if(DEFINED PROJECT_VERSION AND NOT PROJECT_VERSION STREQUAL "")
    set(${out} "${PROJECT_VERSION}" PARENT_SCOPE)
  else()
    set(${out} 1.0 PARENT_SCOPE)
  endif()
endfunction()

function(wb_add_app target)
  # _WB_INTERNAL_WARNINGS (WidgetBox's own targets only, undocumented): apply wb_set_warnings.
  cmake_parse_arguments(PARSE_ARGV 1 _wb "_WB_INTERNAL_WARNINGS" "BUNDLE_ID;DISPLAY_NAME;VERSION"
    "SOURCES")
  if(_wb_UNPARSED_ARGUMENTS)
    message(FATAL_ERROR "wb_add_app(${target}): unexpected arguments: ${_wb_UNPARSED_ARGUMENTS}")
  endif()
  if(NOT _wb_SOURCES)
    message(FATAL_ERROR "wb_add_app(${target}): SOURCES is required")
  endif()
  if(NOT DEFINED _wb_BUNDLE_ID OR _wb_BUNDLE_ID STREQUAL "")
    _wb_app_default_bundle_id(_wb_BUNDLE_ID "${target}")
  endif()
  _wb_app_check_bundle_id("${target}" "${_wb_BUNDLE_ID}")
  if(NOT DEFINED _wb_DISPLAY_NAME OR _wb_DISPLAY_NAME STREQUAL "")
    set(_wb_DISPLAY_NAME "${target}")
  endif()
  if(NOT DEFINED _wb_VERSION OR _wb_VERSION STREQUAL "")
    _wb_app_default_version(_wb_VERSION)
  endif()
  _wb_app_short_version(_wb_short_version "${target}" "${_wb_VERSION}")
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
      MACOSX_BUNDLE_SHORT_VERSION_STRING "${_wb_short_version}"
      MACOSX_BUNDLE_BUNDLE_VERSION "${_wb_short_version}"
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
  if(_wb__WB_INTERNAL_WARNINGS)
    wb_set_warnings(${target})
  endif()
endfunction()
