# Checks wb_add_app's BUNDLE_ID derivation and validation and its VERSION handling, without
# configuring a project: cmake -DMODULE=<WidgetBoxApp.cmake> -P check_bundle_id.cmake
# A case that must be a FATAL_ERROR runs in a child cmake -P (this file with -DCHILD_ID=<id>).
cmake_minimum_required(VERSION 3.30)
if(NOT MODULE)
  message(FATAL_ERROR "usage: cmake -DMODULE=<WidgetBoxApp.cmake> -P check_bundle_id.cmake")
endif()
include("${MODULE}")

if(DEFINED CHILD_ASSETS)
  _wb_app_check_assets(child_app "${CHILD_ASSETS}")
  return()
endif()

if(DEFINED CHILD_ID)
  _wb_app_check_bundle_id(child "${CHILD_ID}")
  return()
endif()

# An app without BUNDLE_ID in one setting: "<keystore>|<team>|<global team>|<system>|<android>|
# <android project>" (empty fields unset).
if(DEFINED CHILD_DEFAULT)
  string(REPLACE "|" ";" _wb_fields "${CHILD_DEFAULT}")
  list(GET _wb_fields 0 _wb_ANDROID_KEYSTORE)
  list(GET _wb_fields 1 _wb_IOS_TEAM)
  list(GET _wb_fields 2 WIDGETBOX_IOS_TEAM)
  list(GET _wb_fields 3 CMAKE_SYSTEM_NAME)
  list(GET _wb_fields 4 ANDROID)
  list(GET _wb_fields 5 _wb_project)
  if(_wb_project STREQUAL "")
    set(_wb_project FALSE)
  endif()
  _wb_app_check_default_bundle_id(child org.widgetbox.child ${_wb_project})
  message(STATUS "child-done")
  return()
endif()

set(_wb_errors "")

# Default ids: target -> expected.
foreach(_wb_case IN ITEMS
    "widgetbox_mobile_smoke|org.widgetbox.mobilesmoke"
    "widgetbox_hello_world|org.widgetbox.helloworld"
    "my-app|org.widgetbox.myapp"
    "My_App2|org.widgetbox.myapp2"
    "2048game|org.widgetbox.app2048game"
    "new|org.widgetbox.appnew"
    "class|org.widgetbox.appclass"
    "widgetbox_|org.widgetbox.app"
    "widgetbox_int|org.widgetbox.appint"
    "---|org.widgetbox.app")
  string(REPLACE "|" ";" _wb_case "${_wb_case}")
  list(GET _wb_case 0 _wb_target)
  list(GET _wb_case 1 _wb_expected)
  _wb_app_default_bundle_id(_wb_id "${_wb_target}")
  if(NOT _wb_id STREQUAL _wb_expected)
    list(APPEND _wb_errors "default for '${_wb_target}' is '${_wb_id}', expected '${_wb_expected}'")
  endif()
  # Every default must also pass validation.
  _wb_app_check_bundle_id("${_wb_target}" "${_wb_id}")
endforeach()

# Explicit ids: valid ones pass in this process; invalid ones must fail in a child.
foreach(_wb_id IN ITEMS org.widgetbox.hello com.Example.App2 a.b)
  _wb_app_check_bundle_id(valid "${_wb_id}")
endforeach()
foreach(_wb_id IN ITEMS org.widgetbox.my-app org.widgetbox.my_app org.widgetbox.2048 widgetbox
    org.widgetbox. .org.widgetbox org..widgetbox org.widgetbox.new class.example.app "")
  execute_process(COMMAND "${CMAKE_COMMAND}" -DMODULE=${MODULE} "-DCHILD_ID=${_wb_id}"
    -P "${CMAKE_CURRENT_LIST_FILE}"
    RESULT_VARIABLE _wb_rc OUTPUT_VARIABLE _wb_out ERROR_VARIABLE _wb_out)
  # message() wraps long text, so compare with whitespace collapsed.
  string(REGEX REPLACE "[ \t\r\n]+" " " _wb_out "${_wb_out}")
  if(_wb_rc EQUAL 0)
    list(APPEND _wb_errors "invalid BUNDLE_ID '${_wb_id}' was accepted")
  elseif(NOT _wb_out MATCHES "BUNDLE_ID '[^']*' is not valid as both an iOS bundle id and an Android package")
    list(APPEND _wb_errors "invalid BUNDLE_ID '${_wb_id}' failed without the message:\n${_wb_out}")
  endif()
endforeach()

# CFBundleShortVersionString: at most three numeric parts.
foreach(_wb_case IN ITEMS "0|0" "1.0|1.0" "0.1.0|0.1.0" "1.2.3.4|1.2.3" "1.2.3.4.5|1.2.3")
  string(REPLACE "|" ";" _wb_case "${_wb_case}")
  list(GET _wb_case 0 _wb_version)
  list(GET _wb_case 1 _wb_expected)
  _wb_app_short_version(_wb_short app "${_wb_version}")
  if(NOT _wb_short STREQUAL _wb_expected)
    list(APPEND _wb_errors "short version of '${_wb_version}' is '${_wb_short}', expected '${_wb_expected}'")
  endif()
endforeach()

# Default VERSION: PROJECT_VERSION when set, else 1.0 (undefined or empty).
unset(PROJECT_VERSION)
_wb_app_default_version(_wb_version)
if(NOT _wb_version STREQUAL "1.0")
  list(APPEND _wb_errors "default version with PROJECT_VERSION undefined is '${_wb_version}', expected '1.0'")
endif()
set(PROJECT_VERSION "")
_wb_app_default_version(_wb_version)
if(NOT _wb_version STREQUAL "1.0")
  list(APPEND _wb_errors "default version with PROJECT_VERSION empty is '${_wb_version}', expected '1.0'")
endif()
set(PROJECT_VERSION 0.1.0)
_wb_app_default_version(_wb_version)
if(NOT _wb_version STREQUAL "0.1.0")
  list(APPEND _wb_errors "default version with PROJECT_VERSION 0.1.0 is '${_wb_version}', expected '0.1.0'")
endif()
unset(PROJECT_VERSION)

# ASSETS: an existing directory passes; a missing one is a configure error naming the target.
_wb_app_check_assets(valid "${CMAKE_CURRENT_LIST_DIR}")
execute_process(COMMAND "${CMAKE_COMMAND}" -DMODULE=${MODULE}
  "-DCHILD_ASSETS=${CMAKE_CURRENT_LIST_DIR}/no_such_assets_dir" -P "${CMAKE_CURRENT_LIST_FILE}"
  RESULT_VARIABLE _wb_rc OUTPUT_VARIABLE _wb_out ERROR_VARIABLE _wb_out)
string(REGEX REPLACE "[ \t\r\n]+" " " _wb_out "${_wb_out}")
if(_wb_rc EQUAL 0)
  list(APPEND _wb_errors "a missing ASSETS directory was accepted")
elseif(NOT _wb_out MATCHES "wb_add_app\\(child_app\\): ASSETS '[^']*no_such_assets_dir' is not an existing directory")
  list(APPEND _wb_errors "a missing ASSETS directory failed without the message:\n${_wb_out}")
endif()

# No BUNDLE_ID: signing for a store is a FATAL_ERROR naming the signing input; otherwise a
# WARNING where the default becomes the app's identity, and nothing on a plain desktop build.
# "<case>#<FATAL|WARNING|NONE>#<text the message must contain>".
foreach(_wb_case IN ITEMS
    "k.jks|||Linux||#FATAL#ANDROID_KEYSTORE signs the app for a store"
    "|ABCDE12345||Linux||#FATAL#IOS_TEAM signs the app for a store"
    "||ABCDE12345|iOS||#FATAL#WIDGETBOX_IOS_TEAM signs the app for a store"
    "k.jks|||Android|1|#FATAL#ANDROID_KEYSTORE signs the app for a store"
    "||ABCDE12345|Linux|||#NONE#"
    "|||iOS||#WARNING#are org.widgetbox.child"
    "|||Android|1|#WARNING#are org.widgetbox.child"
    "|||Linux||TRUE#WARNING#are org.widgetbox.child"
    "|||Windows|||#NONE#")
  string(REPLACE "#" ";" _wb_case "${_wb_case}")
  list(GET _wb_case 0 _wb_setting)
  list(GET _wb_case 1 _wb_want)
  list(GET _wb_case 2 _wb_text)
  execute_process(COMMAND "${CMAKE_COMMAND}" -DMODULE=${MODULE} "-DCHILD_DEFAULT=${_wb_setting}"
    -P "${CMAKE_CURRENT_LIST_FILE}"
    RESULT_VARIABLE _wb_rc OUTPUT_VARIABLE _wb_out ERROR_VARIABLE _wb_out)
  string(REGEX REPLACE "[ \t\r\n]+" " " _wb_out "${_wb_out}")
  string(FIND "${_wb_out}" "${_wb_text}" _wb_at)
  if(_wb_want STREQUAL "FATAL")
    if(_wb_rc EQUAL 0)
      list(APPEND _wb_errors "no BUNDLE_ID with '${_wb_setting}' was accepted")
    elseif(_wb_at EQUAL -1 OR NOT _wb_out MATCHES "needs an explicit BUNDLE_ID")
      list(APPEND _wb_errors "no BUNDLE_ID with '${_wb_setting}' failed without the message:\n${_wb_out}")
    endif()
  elseif(NOT _wb_rc EQUAL 0 OR NOT _wb_out MATCHES "child-done")
    list(APPEND _wb_errors "no BUNDLE_ID with '${_wb_setting}' failed:\n${_wb_out}")
  elseif(_wb_want STREQUAL "WARNING" AND (_wb_at EQUAL -1 OR NOT _wb_out MATCHES "CMake Warning"))
    list(APPEND _wb_errors "no BUNDLE_ID with '${_wb_setting}' did not warn:\n${_wb_out}")
  elseif(_wb_want STREQUAL "NONE" AND _wb_out MATCHES "CMake Warning")
    list(APPEND _wb_errors "no BUNDLE_ID with '${_wb_setting}' warned:\n${_wb_out}")
  endif()
endforeach()

if(_wb_errors)
  list(JOIN _wb_errors "\n  " _wb_text)
  message(FATAL_ERROR "wb_add_app bundle id / version checks failed:\n  ${_wb_text}")
endif()
message(STATUS "wb_add_app bundle id and version checks passed")
