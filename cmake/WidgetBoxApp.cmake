# wb_add_app: one call that builds a WidgetBox app for the desktop, Android or iOS.
#
#   wb_add_app(<target> SOURCES <src>... [BUNDLE_ID <id>] [DISPLAY_NAME <name>] [VERSION <x.y.z>]
#              [ASSETS <dir>] [CONSOLE] [packaging keywords, below])
#
# The source that defines `int main(int argc, char* argv[])` includes <widgetbox/main.hpp>.
#   - Desktop: an executable. On Windows it is a GUI-subsystem executable (WIN32_EXECUTABLE: no
#     console window opens beside it; <widgetbox/main.hpp> supplies SDL's WinMain, which calls
#     main). Its stdout and stderr still reach a pipe or file it is started with, and SDL_Log
#     writes to stderr when the process that started it has a console (a terminal, ctest); from
#     Explorer the log goes to the debugger only. CONSOLE makes a console-subsystem executable
#     instead (a command-line tool, or an app that logs to the console it opens). CONSOLE has no
#     effect elsewhere.
#   - Android: a SHARED library lib<target>.so, linked with -Wl,--no-undefined, for an
#     SDLActivity whose getLibraries() returns {"<target>"}. SDL3 is linked statically into it.
#   - iOS: a MACOSX_BUNDLE app with the Info.plist from Info.plist.in, for iPhone and iPad
#     (TARGETED_DEVICE_FAMILY 1,2), iOS 15.0 and later. With IOS_TEAM (default
#     WIDGETBOX_IOS_TEAM) it is signed by that development team, automatically, or with
#     IOS_PROFILE manually for Release (Apple Distribution); otherwise it is not signed
#     (simulator builds). With ICON it has an asset catalog app icon. With the Xcode generator
#     it also gets the targets <target>_xcarchive and <target>_ipa (not built by ALL), which
#     write <build>/packages/<target>.xcarchive and .ipa (tools/ios/archive.cmake): exported
#     for the App Store with a team, an unsigned Payload zip without one.
#   - Desktop host build of WidgetBox's source tree (WIDGETBOX_ANDROID_PACKAGING, default ON when
#     not cross-compiling): also the app's Android Gradle project in <build>/wb-android/<target>
#     and the targets <target>_apk_debug, <target>_apk and <target>_aab (not built by ALL), which
#     write <build>/packages/<target>-debug.apk, .apk and .aab (see WidgetBoxAppAndroid.cmake).
# Packaging keywords (validated here on every platform; see the module WidgetBoxAppPackage.cmake):
#   ICON <png|svg> [ICON_BACKGROUND <#RRGGBB|image>]   BUILD_NUMBER <1..2100000000>
#   ORIENTATIONS <portrait|landscape>...   PERMISSIONS <name[:reason]>...
#   ANDROID_SOFT_INPUT <resize|pan>   ANDROID_KEYSTORE <path> ANDROID_KEY_ALIAS <alias>
#   ANDROID_CONFIG_CHANGES <name>...: more android:configChanges names for the activity, appended
#   to WidgetBox's list, which has all but mcc, mnc and resourcesUnused (a name it has is accepted
#   and not repeated). From targetSdk 26 Android never re-creates for mcc or mnc, so in practice
#   only resourcesUnused changes anything. An unknown or repeated name is a FATAL_ERROR.
#   IOS_TEAM <id> [IOS_PROFILE <name>]
#   DESKTOP_ONLY: a desktop app only: no generated Android project on a host build; an Android or
#   iOS build of it is a FATAL_ERROR (guard the call to skip the app on phones).
# ICON also gives desktop apps their window icon (a 256 px PNG embedded in the executable and set
# with SDL_SetWindowIcon, which on macOS is the Dock icon while the app runs) and, on Windows, the
# executable's icon resource. There is no macOS .app bundle or .icns for desktop apps and no
# Linux .desktop file. The icons are made by the host tool widgetbox_icon (see
# WidgetBoxAppIcon.cmake); set WIDGETBOX_ICON_TOOL to use a prebuilt one.
# Image paths are relative to the calling directory. A PERMISSIONS reason must not contain ';',
# '[' or ']' (CMake lists cannot carry them).
# Details, signing, the store targets and the known limits: docs/guides/packaging.md.
# It links widgetbox::sdl3 and adds no compile flags of its own.
#
# ASSETS <dir>: the files under <dir> are reachable by relative path through wb::sdl3::readFile
# on every platform (next to the executable, bundle resources, APK assets); see
# docs/guides/mobile.md, section 2.
#
# BUNDLE_ID must be valid both as an iOS bundle id and as an Android package: two or more
# dot-separated parts, each a letter followed by letters and digits (no '-', no '_'), and no part
# a Java keyword (new, class, int, ...). Anything else is a FATAL_ERROR. It is the app's store
# identity, so a store build needs your own: with ANDROID_KEYSTORE, IOS_TEAM, or (in an iOS build)
# WIDGETBOX_IOS_TEAM but no BUNDLE_ID, configuring is a FATAL_ERROR, and the store targets
# (<target>_apk, <target>_aab, <target>_xcarchive, <target>_ipa) of an app without one fail when
# built, naming the missing BUNDLE_ID. Without BUNDLE_ID the desktop and debug phone builds use
# org.widgetbox.<name>, with a WARNING in Android and iOS builds and in a host build that
# generates the app's Android project. <name> is the target without a leading "widgetbox_",
# lowercased, with every character other than a-z and 0-9 removed, prefixed with "app" when it
# then starts with a digit, is empty or is a Java keyword (my-app -> myapp,
# 2048game -> app2048game, new -> appnew).
# DISPLAY_NAME defaults to <target>. VERSION defaults to ${PROJECT_VERSION}, or 1.0 when that is
# empty. Its first three numeric parts are both CFBundleVersion and CFBundleShortVersionString,
# which allow at most three (a longer version is truncated, with a warning).
#
# Included by WidgetBox's own build and by the installed WidgetBoxConfig.cmake (with the sdl3
# component), so consumers get it from find_package(WidgetBox).

# wb_add_app and its helpers keep WidgetBox's policies whatever the including project's
# cmake_minimum_required (include() scopes this; functions record the policies they are defined
# under). Among them CMP0112: without it, the assets target's $<TARGET_FILE_DIR:app> would make
# it depend on the app, which depends on it, a cycle.
cmake_policy(VERSION 3.20...3.30)

include("${CMAKE_CURRENT_LIST_DIR}/WidgetBoxAppPackage.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/WidgetBoxAppIcon.cmake")
# The generated Android Gradle projects of a host build: from WidgetBox's source tree only (the module
# and the templates it reads are not installed; see WidgetBoxAppAndroid.cmake).
if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/WidgetBoxAppAndroid.cmake"
    AND EXISTS "${CMAKE_CURRENT_LIST_DIR}/../platform/android/template/app/build.gradle.in")
  include("${CMAKE_CURRENT_LIST_DIR}/WidgetBoxAppAndroid.cmake")
endif()

# The Windows icon is a resource (app_icon.rc): the RC language must be enabled at file scope, not
# inside wb_add_app (enable_language cannot run in a function). An include of this module, also
# from the installed package config, runs here. Not in script mode (cmake -P, as the bundle id and
# packaging tests include this module), where enable_language is an error even on a WIN32 host.
if(WIN32 AND NOT CMAKE_SCRIPT_MODE_FILE)
  enable_language(RC)
endif()

# A file wb_add_app needs at configure or build time: <in-tree> relative to the repository root,
# <installed> relative to this module's directory (WidgetBoxInstall.cmake puts it there).
# <what> names it in the error when neither exists.
function(_wb_app_support_file out what in_tree installed)
  set(_wb_candidates
    "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../${in_tree}"
    "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/${installed}")
  foreach(_wb_candidate IN LISTS _wb_candidates)
    if(EXISTS "${_wb_candidate}")
      cmake_path(NORMAL_PATH _wb_candidate)
      set(${out} "${_wb_candidate}" PARENT_SCOPE)
      return()
    endif()
  endforeach()
  list(JOIN _wb_candidates " or " _wb_text)
  message(FATAL_ERROR "wb_add_app: ${what} is missing (looked for ${_wb_text})")
endfunction()

# The Info.plist template: in-tree in platform/ios, installed next to this module.
function(_wb_app_plist_template out)
  _wb_app_support_file(_wb_file "the iOS Info.plist template" platform/ios/Info.plist.in
    Info.plist.in)
  set(${out} "${_wb_file}" PARENT_SCOPE)
endfunction()

# Archives built from the Xcode project install every target that does not skip installation,
# and an archive holding anything besides the app is a generic one that cannot be exported. So
# the project-level SKIP_INSTALL is YES (a CMAKE_XCODE_ATTRIBUTE_* variable is read from the
# top-level directory when the project is generated) and each app sets its own back to NO. A
# macro deferred to the end of the top-level directory sets it there, unless the project already
# chose a value.
macro(_wb_app_ios_skip_install_default)
  if(NOT DEFINED CMAKE_XCODE_ATTRIBUTE_SKIP_INSTALL)
    set(CMAKE_XCODE_ATTRIBUTE_SKIP_INSTALL YES)
  endif()
endmacro()

# The iOS store targets of <target> (R-ios-archive, R-ios-signing), for the Xcode generator:
# <target>_xcarchive (packages/<target>.xcarchive) and <target>_ipa (packages/<target>.ipa,
# after the archive), neither built by ALL. Both run tools/ios/archive.cmake; with a team the
# .ipa is exported with wb-app/<target>/ExportOptions.plist.
function(_wb_app_ios_archive_targets target team profile bundle_id)
  _wb_app_support_file(_wb_script "the iOS archive script" tools/ios/archive.cmake
    ios/archive.cmake)
  set(_wb_options "")
  if(NOT team STREQUAL "")
    _wb_app_support_file(_wb_template "the iOS ExportOptions.plist template"
      platform/ios/ExportOptions.plist.in ExportOptions.plist.in)
    set(_wb_options "${CMAKE_CURRENT_BINARY_DIR}/wb-app/${target}/ExportOptions.plist")
    _wb_ios_export_options("${_wb_options}" "${_wb_template}" "${team}" "${profile}"
      "${bundle_id}")
  endif()
  set(_wb_args
    "-DPROJECT=${CMAKE_BINARY_DIR}/${CMAKE_PROJECT_NAME}.xcodeproj"
    "-DSCHEME=${target}"
    "-DARCHIVE=${CMAKE_BINARY_DIR}/packages/${target}.xcarchive"
    "-DIPA=${CMAKE_BINARY_DIR}/packages/${target}.ipa"
    "-DWORK=${CMAKE_BINARY_DIR}/wb-ios-archive/${target}"
    "-DTEAM=${team}" "-DPROFILE=${profile}" "-DBUNDLE_ID=${bundle_id}"
    "-DEXPORT_OPTIONS=${_wb_options}")
  add_custom_target(${target}_xcarchive
    COMMAND "${CMAKE_COMMAND}" -DMODE=archive ${_wb_args} -P "${_wb_script}"
    COMMENT "Archiving ${target} (packages/${target}.xcarchive)"
    VERBATIM)
  add_custom_target(${target}_ipa
    COMMAND "${CMAKE_COMMAND}" -DMODE=ipa ${_wb_args} -P "${_wb_script}"
    COMMENT "Packaging ${target} (packages/${target}.ipa)"
    VERBATIM)
  add_dependencies(${target}_ipa ${target}_xcarchive)

  get_property(_wb_deferred GLOBAL PROPERTY _WB_APP_IOS_SKIP_INSTALL_DEFERRED)
  if(NOT _wb_deferred)
    set_property(GLOBAL PROPERTY _WB_APP_IOS_SKIP_INSTALL_DEFERRED TRUE)
    cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL _wb_app_ios_skip_install_default)
  endif()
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

# An app without BUNDLE_ID (<id> is the default): signing it for a store (ANDROID_KEYSTORE,
# IOS_TEAM, or WIDGETBOX_IOS_TEAM in an iOS build) is a FATAL_ERROR; otherwise a WARNING where
# the default becomes the app's identity: an Android or iOS build, or a host build that generates
# the app's Android project (<android_project> TRUE). Reads _wb_ANDROID_KEYSTORE and _wb_IOS_TEAM
# from the caller (wb_add_app's parsed arguments).
function(_wb_app_check_default_bundle_id target id android_project)
  set(_wb_signing "")
  if(DEFINED _wb_ANDROID_KEYSTORE AND NOT _wb_ANDROID_KEYSTORE STREQUAL "")
    set(_wb_signing ANDROID_KEYSTORE)
  elseif(DEFINED _wb_IOS_TEAM AND NOT _wb_IOS_TEAM STREQUAL "")
    set(_wb_signing IOS_TEAM)
  elseif(CMAKE_SYSTEM_NAME STREQUAL "iOS" AND DEFINED WIDGETBOX_IOS_TEAM
      AND NOT WIDGETBOX_IOS_TEAM STREQUAL "")
    set(_wb_signing WIDGETBOX_IOS_TEAM)
  endif()
  if(NOT _wb_signing STREQUAL "")
    message(FATAL_ERROR "wb_add_app(${target}): ${_wb_signing} signs the app for a store, which "
                        "needs an explicit BUNDLE_ID (your own reverse domain, such as "
                        "com.example.app); the default ${id} is WidgetBox's namespace")
  endif()
  if(ANDROID OR CMAKE_SYSTEM_NAME STREQUAL "iOS" OR android_project)
    message(WARNING "wb_add_app(${target}): no BUNDLE_ID, so the app's Android package and iOS "
                    "bundle id are ${id}; give BUNDLE_ID <your reverse domain>.<app> before it is "
                    "published (the store targets need one)")
  endif()
endfunction()

# The store target <name> of an app without BUNDLE_ID: building it fails, naming what is missing.
function(_wb_app_store_target_needs_bundle_id name target)
  add_custom_target(${name}
    COMMAND "${CMAKE_COMMAND}" -E echo
      "wb_add_app(${target}): ${name} packages the app for a store, which needs an explicit BUNDLE_ID (your own reverse domain, such as com.example.app)"
    COMMAND "${CMAKE_COMMAND}" -E false
    VERBATIM)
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

# An ASSETS directory must exist: a typo is a configure error naming the target, not an app that
# silently ships without its files.
function(_wb_app_check_assets target dir)
  if(NOT IS_DIRECTORY "${dir}")
    message(FATAL_ERROR "wb_add_app(${target}): ASSETS '${dir}' is not an existing directory")
  endif()
endfunction()

function(wb_add_app target)
  # _WB_INTERNAL_WARNINGS (WidgetBox's own targets only, undocumented): apply wb_set_warnings.
  cmake_parse_arguments(PARSE_ARGV 1 _wb "_WB_INTERNAL_WARNINGS;DESKTOP_ONLY;CONSOLE" "BUNDLE_ID;DISPLAY_NAME;VERSION;ASSETS;ICON;ICON_BACKGROUND;BUILD_NUMBER;ANDROID_SOFT_INPUT;ANDROID_KEYSTORE;ANDROID_KEY_ALIAS;IOS_TEAM;IOS_PROFILE"
    "SOURCES;ORIENTATIONS;PERMISSIONS;ANDROID_CONFIG_CHANGES")
  if(_wb_UNPARSED_ARGUMENTS)
    message(FATAL_ERROR "wb_add_app(${target}): unexpected arguments: ${_wb_UNPARSED_ARGUMENTS}")
  endif()
  if(NOT _wb_SOURCES)
    message(FATAL_ERROR "wb_add_app(${target}): SOURCES is required")
  endif()
  # Read by the store targets (here and in _wb_app_android_project).
  set(_wb_default_bundle_id FALSE)
  if(NOT DEFINED _wb_BUNDLE_ID OR _wb_BUNDLE_ID STREQUAL "")
    _wb_app_default_bundle_id(_wb_BUNDLE_ID "${target}")
    set(_wb_default_bundle_id TRUE)
  endif()
  _wb_app_check_bundle_id("${target}" "${_wb_BUNDLE_ID}")
  if(NOT DEFINED _wb_DISPLAY_NAME OR _wb_DISPLAY_NAME STREQUAL "")
    set(_wb_DISPLAY_NAME "${target}")
  endif()
  if(NOT DEFINED _wb_VERSION OR _wb_VERSION STREQUAL "")
    _wb_app_default_version(_wb_VERSION)
  endif()
  _wb_app_short_version(_wb_short_version "${target}" "${_wb_VERSION}")
  if(DEFINED _wb_ASSETS)
    get_filename_component(_wb_ASSETS "${_wb_ASSETS}" ABSOLUTE)
    _wb_app_check_assets("${target}" "${_wb_ASSETS}")
  endif()
  # Image paths are relative to the calling directory, like ASSETS. A '#RRGGBB' background stays.
  if(DEFINED _wb_ICON)
    get_filename_component(_wb_ICON "${_wb_ICON}" ABSOLUTE)
  endif()
  if(DEFINED _wb_ICON_BACKGROUND AND NOT _wb_ICON_BACKGROUND MATCHES "^#")
    get_filename_component(_wb_ICON_BACKGROUND "${_wb_ICON_BACKGROUND}" ABSOLUTE)
  endif()
  _wb_app_check_package_args("${target}")
  # A desktop-only app has no phone build: stop before any target exists.
  if(_wb_DESKTOP_ONLY)
    if(ANDROID)
      message(FATAL_ERROR "wb_add_app(${target}): DESKTOP_ONLY app in an Android build; guard the call with if(NOT ANDROID AND NOT CMAKE_SYSTEM_NAME STREQUAL \"iOS\")")
    elseif(CMAKE_SYSTEM_NAME STREQUAL "iOS")
      message(FATAL_ERROR "wb_add_app(${target}): DESKTOP_ONLY app in an iOS build; guard the call with if(NOT ANDROID AND NOT CMAKE_SYSTEM_NAME STREQUAL \"iOS\")")
    endif()
  endif()
  if(_wb_default_bundle_id)
    set(_wb_android_project FALSE)
    if(NOT ANDROID AND NOT CMAKE_SYSTEM_NAME STREQUAL "iOS" AND WIDGETBOX_ANDROID_PACKAGING
        AND NOT _wb_DESKTOP_ONLY AND COMMAND _wb_app_android_project)
      set(_wb_android_project TRUE)
    endif()
    _wb_app_check_default_bundle_id("${target}" "${_wb_BUNDLE_ID}" ${_wb_android_project})
  endif()
  # Resolved on every platform, so a broken install fails everywhere, not only on iOS.
  _wb_app_plist_template(_wb_plist)

  if(ANDROID)
    add_library(${target} SHARED ${_wb_SOURCES})
    # Informational: Gradle merges assets before the native build runs, so the directory is read by
    # the Gradle project: the one the host build generates (WidgetBoxAppAndroid.cmake) or, for the
    # legacy platform/android project, its wbApps map (see docs/mobile.md).
    if(DEFINED _wb_ASSETS)
      set_target_properties(${target} PROPERTIES WB_APP_ASSETS "${_wb_ASSETS}")
    endif()
    target_link_options(${target} PRIVATE -Wl,--no-undefined)
  elseif(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    add_executable(${target} MACOSX_BUNDLE ${_wb_SOURCES})
    # Each asset keeps its relative directory inside the bundle's Resources.
    set(_wb_asset_files "")
    if(DEFINED _wb_ASSETS)
      file(GLOB_RECURSE _wb_asset_files LIST_DIRECTORIES false RELATIVE "${_wb_ASSETS}"
        CONFIGURE_DEPENDS "${_wb_ASSETS}/*")
    endif()
    foreach(_wb_rel IN LISTS _wb_asset_files)
      get_filename_component(_wb_rel_dir "${_wb_rel}" DIRECTORY)
      # No trailing slash: a top-level asset's location is exactly "Resources".
      set(_wb_location Resources)
      if(NOT _wb_rel_dir STREQUAL "")
        string(APPEND _wb_location "/${_wb_rel_dir}")
      endif()
      set_source_files_properties("${_wb_ASSETS}/${_wb_rel}" PROPERTIES
        MACOSX_PACKAGE_LOCATION "${_wb_location}")
      target_sources(${target} PRIVATE "${_wb_ASSETS}/${_wb_rel}")
    endforeach()
    # The orientation, usage and full-screen placeholders are filled here (@ONLY leaves the
    # ${MACOSX_BUNDLE_*} ones for CMake's own pass over the bundle's plist).
    _wb_app_plist_fragments(_wb_pl "${_wb_ORIENTATIONS}" "${_wb_PERMISSIONS}")
    set(WB_PLIST_ORIENTATIONS_IPHONE "${_wb_pl_IPHONE}")
    set(WB_PLIST_ORIENTATIONS_IPAD "${_wb_pl_IPAD}")
    set(WB_PLIST_USAGE "${_wb_pl_USAGE}")
    set(WB_PLIST_FULLSCREEN "${_wb_pl_FULLSCREEN}")
    set(_wb_target_plist "${CMAKE_CURRENT_BINARY_DIR}/wb-app/${target}/Info.plist.in")
    configure_file("${_wb_plist}" "${_wb_target_plist}" @ONLY)
    # CFBundleVersion is the build number when given, else the short version (as before).
    set(_wb_bundle_version "${_wb_short_version}")
    if(DEFINED _wb_BUILD_NUMBER)
      set(_wb_bundle_version "${_wb_BUILD_NUMBER}")
    endif()
    # The plist's second pass would expand ${x} and @x@ and writes the name as XML text.
    _wb_plist_escape(_wb_plist_name "${_wb_DISPLAY_NAME}")
    set_target_properties(${target} PROPERTIES
      MACOSX_BUNDLE_INFO_PLIST "${_wb_target_plist}"
      MACOSX_BUNDLE_GUI_IDENTIFIER "${_wb_BUNDLE_ID}"
      MACOSX_BUNDLE_BUNDLE_NAME "${_wb_plist_name}"
      MACOSX_BUNDLE_SHORT_VERSION_STRING "${_wb_short_version}"
      MACOSX_BUNDLE_BUNDLE_VERSION "${_wb_bundle_version}"
      XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "${_wb_BUNDLE_ID}"
      XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY "1,2"
      XCODE_ATTRIBUTE_IPHONEOS_DEPLOYMENT_TARGET 15.0
      # An archive (<target>_xcarchive) needs a scheme, and the app installed in
      # Products/Applications: CMake leaves INSTALL_PATH empty, and the project-level SKIP_INSTALL
      # is YES (see _wb_app_ios_skip_install_default).
      XCODE_GENERATE_SCHEME ON
      XCODE_ATTRIBUTE_INSTALL_PATH "$(LOCAL_APPS_DIR)"
      XCODE_ATTRIBUTE_SKIP_INSTALL NO)
    # The app icon: an asset catalog that widgetbox_icon fills at build time (<target>_icons_ios,
    # which the app depends on, so it is complete before the app's resources phase runs actool).
    # The Xcode generator must see the .xcassets directory when it generates the project: a
    # source that is an existing directory named *.xcassets becomes a folder reference of type
    # folder.assetcatalog, and MACOSX_PACKAGE_LOCATION Resources puts it in the resources phase,
    # which compiles it with actool into Assets.car (and AppIcon*.png) and merges CFBundleIcons
    # into the Info.plist. So the directory is created, empty, here. The stamp file lies beside
    # it, never inside (actool reads everything in the catalog).
    if(DEFINED _wb_ICON)
      set(_wb_xcassets "${CMAKE_CURRENT_BINARY_DIR}/wb-app/${target}/Assets.xcassets")
      file(MAKE_DIRECTORY "${_wb_xcassets}")
      _wb_app_icons(${target} ios "${_wb_xcassets}")
      set_source_files_properties("${_wb_xcassets}" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
      target_sources(${target} PRIVATE "${_wb_xcassets}")
      set_target_properties(${target} PROPERTIES
        XCODE_ATTRIBUTE_ASSETCATALOG_COMPILER_APPICON_NAME AppIcon)
    endif()
    # Signing (R-ios-signing). The team is IOS_TEAM, else WIDGETBOX_IOS_TEAM. Without one the
    # app is not signed (simulator builds; the archive passes CODE_SIGNING_ALLOWED=NO). With a
    # team and no IOS_PROFILE, Xcode signs automatically. With a profile, Release (the archive's
    # configuration) signs manually with that profile and the Apple Distribution identity, and
    # the other configurations keep automatic development signing (a distribution profile cannot
    # sign them).
    set(_wb_team "${WIDGETBOX_IOS_TEAM}")
    if(DEFINED _wb_IOS_TEAM AND NOT _wb_IOS_TEAM STREQUAL "")
      set(_wb_team "${_wb_IOS_TEAM}")
    endif()
    set(_wb_profile "")
    if(DEFINED _wb_IOS_PROFILE)
      set(_wb_profile "${_wb_IOS_PROFILE}")
    endif()
    if(NOT _wb_team STREQUAL "")
      set_target_properties(${target} PROPERTIES XCODE_ATTRIBUTE_DEVELOPMENT_TEAM "${_wb_team}")
      if(_wb_profile STREQUAL "")
        set_target_properties(${target} PROPERTIES XCODE_ATTRIBUTE_CODE_SIGN_STYLE Automatic)
      else()
        # One value per configuration, so no plain and [variant=] pair competes for a setting.
        foreach(_wb_config IN LISTS CMAKE_CONFIGURATION_TYPES)
          if(_wb_config STREQUAL "Release")
            set_target_properties(${target} PROPERTIES
              "XCODE_ATTRIBUTE_CODE_SIGN_STYLE[variant=Release]" Manual
              "XCODE_ATTRIBUTE_PROVISIONING_PROFILE_SPECIFIER[variant=Release]" "${_wb_profile}"
              "XCODE_ATTRIBUTE_CODE_SIGN_IDENTITY[variant=Release]" "Apple Distribution")
          else()
            set_target_properties(${target} PROPERTIES
              "XCODE_ATTRIBUTE_CODE_SIGN_STYLE[variant=${_wb_config}]" Automatic)
          endif()
        endforeach()
      endif()
    else()
      set_target_properties(${target} PROPERTIES
        XCODE_ATTRIBUTE_CODE_SIGN_IDENTITY "-"
        XCODE_ATTRIBUTE_CODE_SIGNING_REQUIRED NO)
    endif()
    # The store targets need the Xcode project (the iOS builds this repository supports), and an
    # explicit BUNDLE_ID: without one they only fail, saying so.
    if(CMAKE_GENERATOR STREQUAL "Xcode")
      if(_wb_default_bundle_id)
        _wb_app_store_target_needs_bundle_id(${target}_xcarchive ${target})
        _wb_app_store_target_needs_bundle_id(${target}_ipa ${target})
      else()
        _wb_app_ios_archive_targets(${target} "${_wb_team}" "${_wb_profile}" "${_wb_BUNDLE_ID}")
      endif()
    endif()
  else()
    add_executable(${target} ${_wb_SOURCES})
    # Windows: a GUI-subsystem executable (no console window) unless CONSOLE; <widgetbox/main.hpp>
    # supplies SDL's WinMain, which calls main.
    if(WIN32 AND NOT _wb_CONSOLE)
      set_target_properties(${target} PROPERTIES WIN32_EXECUTABLE ON)
    endif()
    # Next to the executable, where sdl3::readFile's base-path fallback looks. <target>_assets
    # copies the directory whenever an asset changes (the stamp depends on every file, and the
    # glob re-runs when files are added or removed); the POST_BUILD copy also refreshes it on each
    # relink, so a configuration built for the first time gets its own copy. One stamp per
    # configuration, since each has its own executable directory. The stamp's directory is
    # made here: the Makefile generator does not create an output's directory.
    if(DEFINED _wb_ASSETS)
      file(GLOB_RECURSE _wb_asset_files LIST_DIRECTORIES false CONFIGURE_DEPENDS "${_wb_ASSETS}/*")
      file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/wb-app/${target}")
      set(_wb_assets_stamp "${CMAKE_CURRENT_BINARY_DIR}/wb-app/${target}/assets-$<CONFIG>.stamp")
      add_custom_command(OUTPUT "${_wb_assets_stamp}"
        COMMAND "${CMAKE_COMMAND}" -E copy_directory "${_wb_ASSETS}" "$<TARGET_FILE_DIR:${target}>"
        COMMAND "${CMAKE_COMMAND}" -E touch "${_wb_assets_stamp}"
        DEPENDS ${_wb_asset_files}
        COMMENT "Copying the assets of ${target}"
        VERBATIM)
      add_custom_target(${target}_assets DEPENDS "${_wb_assets_stamp}")
      add_dependencies(${target} ${target}_assets)
      add_custom_command(TARGET ${target} POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_directory "${_wb_ASSETS}" "$<TARGET_FILE_DIR:${target}>"
        VERBATIM)
    endif()
    # A host build also generates the app's Android Gradle project and store targets
    # (WidgetBoxAppAndroid.cmake, source builds only).
    if(WIDGETBOX_ANDROID_PACKAGING AND NOT _wb_DESKTOP_ONLY AND COMMAND _wb_app_android_project)
      _wb_app_android_project(${target})
    endif()
  endif()

  # Desktop: the window icon (embedded PNG) and, on Windows, the executable's icon resource.
  if(DEFINED _wb_ICON AND NOT ANDROID AND NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
    _wb_app_desktop_icon(${target})
  endif()

  target_link_libraries(${target} PRIVATE widgetbox::sdl3)
  if(_wb__WB_INTERNAL_WARNINGS)
    wb_set_warnings(${target})
  endif()
endfunction()
