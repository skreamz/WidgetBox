# Checks wb_add_app's packaging arguments and text fragments without configuring a project:
#   cmake -DMODULE=<WidgetBoxAppPackage.cmake> -DFIXTURE_DIR=<dir> -P check_package_args.cmake
# A case that must be a FATAL_ERROR runs in a child cmake -P (this file with -DCHILD_CASE=<n>).
cmake_minimum_required(VERSION 3.30)
if(NOT MODULE OR NOT FIXTURE_DIR)
  message(FATAL_ERROR "usage: cmake -DMODULE=<WidgetBoxAppPackage.cmake> -DFIXTURE_DIR=<dir> -P check_package_args.cmake")
endif()
include("${MODULE}")

# Fixture images (contents are never read, only the names and existence).
file(MAKE_DIRECTORY "${FIXTURE_DIR}")
file(WRITE "${FIXTURE_DIR}/icon.png" "x")
file(WRITE "${FIXTURE_DIR}/icon.svg" "x")
file(WRITE "${FIXTURE_DIR}/x.jpg" "x")

# Each case: "<keyword>|<value list with , separators>"; the keyword names the _wb_ variable.
# ICON paths are relative to the fixture directory.
function(_apply_case spec)
  foreach(_kw IN ITEMS ORIENTATIONS ANDROID_CONFIG_CHANGES)
    if(spec STREQUAL "${_kw}|")
      set(_wb_KEYWORDS_MISSING_VALUES ${_kw} PARENT_SCOPE)
      return()
    endif()
  endforeach()
  string(REPLACE "|" ";" _parts "${spec}")
  list(LENGTH _parts _n)
  set(_i 0)
  while(_i LESS _n)
    list(GET _parts ${_i} _key)
    math(EXPR _i "${_i} + 1")
    list(GET _parts ${_i} _value)
    math(EXPR _i "${_i} + 1")
    string(REPLACE "," ";" _value "${_value}")
    if(_key MATCHES "^ICON" AND NOT _value MATCHES "^#")
      set(_value "${FIXTURE_DIR}/${_value}")
    endif()
    if(_key STREQUAL "ORIENTATIONS" AND _value STREQUAL "${FIXTURE_DIR}/")
      set(_wb_KEYWORDS_MISSING_VALUES ORIENTATIONS PARENT_SCOPE)
    else()
      set(_wb_${_key} "${_value}" PARENT_SCOPE)
    endif()
  endwhile()
endfunction()

if(DEFINED CHILD_PERMS)
  set(_wb_PERMISSIONS "${CHILD_PERMS}")
  _wb_app_check_package_args(child_app)
  return()
endif()

if(DEFINED CHILD_CASE)
  _apply_case("${CHILD_CASE}")
  _wb_app_check_package_args(child_app)
  return()
endif()

set(_wb_errors "")

# Accepted.
foreach(_case IN ITEMS
    "ICON|icon.png" "ICON|icon.svg" "BUILD_NUMBER|1" "BUILD_NUMBER|2100000000"
    "ORIENTATIONS|portrait" "ORIENTATIONS|landscape" "ORIENTATIONS|portrait,landscape"
    "PERMISSIONS|internet,camera:Scans codes,android.permission.WAKE_LOCK"
    "PERMISSIONS|android.permission.WAKE_LOCK:ignored reason"
    "PERMISSIONS|com.example_2.app.MY_PERMISSION"
    "ICON|icon.png|ICON_BACKGROUND|#0A0B0C" "ICON_BACKGROUND|icon.png" "ANDROID_SOFT_INPUT|pan"
    "ANDROID_SOFT_INPUT|resize"
    # Names the template already lists are accepted (and not repeated in the manifest).
    "ANDROID_CONFIG_CHANGES|mcc,mnc" "ANDROID_CONFIG_CHANGES|resourcesUnused"
    "ANDROID_CONFIG_CHANGES|density,mcc"
    "ANDROID_KEYSTORE|k.jks|ANDROID_KEY_ALIAS|key" "IOS_TEAM|ABCDE12345|IOS_PROFILE|p"
    # Values CMake reads as false are still given values (defined and non-empty).
    "ANDROID_KEYSTORE|k.jks|ANDROID_KEY_ALIAS|0" "ANDROID_KEYSTORE|NO|ANDROID_KEY_ALIAS|key"
    "IOS_TEAM|OFF|IOS_PROFILE|p")
  execute_process(COMMAND "${CMAKE_COMMAND}" -DMODULE=${MODULE} -DFIXTURE_DIR=${FIXTURE_DIR}
    "-DCHILD_CASE=${_case}" -P "${CMAKE_CURRENT_LIST_FILE}"
    RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _out)
  if(NOT _rc EQUAL 0)
    list(APPEND _wb_errors "valid case '${_case}' was rejected:\n${_out}")
  endif()
endforeach()
# No arguments at all.
_wb_app_check_package_args(plain)

# Rejected: "<case>#<keyword that the message must name>".
foreach(_entry IN ITEMS
    "BUILD_NUMBER|0#BUILD_NUMBER" "BUILD_NUMBER|2100000001#BUILD_NUMBER"
    "BUILD_NUMBER|1.2#BUILD_NUMBER" "BUILD_NUMBER|abc#BUILD_NUMBER"
    "BUILD_NUMBER|99999999999999999999#BUILD_NUMBER"
    "ORIENTATIONS|sideways#ORIENTATIONS" "ORIENTATIONS|portrait,portrait#ORIENTATIONS"
    "ORIENTATIONS|#ORIENTATIONS"
    "PERMISSIONS|camera#PERMISSIONS" "PERMISSIONS|camera:#PERMISSIONS"
    "PERMISSIONS|telepathy#PERMISSIONS" "PERMISSIONS|bluetooth#PERMISSIONS"
    "PERMISSIONS|android.permission.X\"y#PERMISSIONS" "PERMISSIONS|com.example.<x>#PERMISSIONS"
    "PERMISSIONS|a..b#PERMISSIONS" "PERMISSIONS|.a.b#PERMISSIONS" "PERMISSIONS|a.b.#PERMISSIONS"
    "PERMISSIONS|a.1b#PERMISSIONS" "PERMISSIONS|a.b c#PERMISSIONS"
    "ICON|missing.png#ICON" "ICON|x.jpg#ICON" "ICON_BACKGROUND|red#ICON_BACKGROUND"
    "ICON_BACKGROUND|#12345#ICON_BACKGROUND"
    "ANDROID_SOFT_INPUT|float#ANDROID_SOFT_INPUT"
    "ANDROID_CONFIG_CHANGES|sim#ANDROID_CONFIG_CHANGES" "ANDROID_CONFIG_CHANGES|MCC#ANDROID_CONFIG_CHANGES"
    "ANDROID_CONFIG_CHANGES|mcc,mcc#ANDROID_CONFIG_CHANGES" "ANDROID_CONFIG_CHANGES|#ANDROID_CONFIG_CHANGES"
    "ANDROID_KEYSTORE|k.jks#ANDROID_KEY_ALIAS" "ANDROID_KEY_ALIAS|a#ANDROID_KEYSTORE"
    "ANDROID_KEYSTORE|OFF#ANDROID_KEY_ALIAS" "ANDROID_KEY_ALIAS|0#ANDROID_KEYSTORE"
    "IOS_PROFILE|p#IOS_TEAM" "IOS_PROFILE|NO#IOS_TEAM")
  string(REGEX REPLACE "#([A-Z_]+)$" ";\\1" _split "${_entry}")
  list(GET _split 0 _case)
  list(GET _split 1 _keyword)
  execute_process(COMMAND "${CMAKE_COMMAND}" -DMODULE=${MODULE} -DFIXTURE_DIR=${FIXTURE_DIR}
    "-DCHILD_CASE=${_case}" -P "${CMAKE_CURRENT_LIST_FILE}"
    RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _out)
  string(REGEX REPLACE "[ \t\r\n]+" " " _out "${_out}")
  if(_rc EQUAL 0)
    list(APPEND _wb_errors "invalid case '${_case}' was accepted")
  elseif(NOT _out MATCHES "wb_add_app\\(child_app\\):.*${_keyword}")
    list(APPEND _wb_errors "invalid case '${_case}' failed without naming ${_keyword}:\n${_out}")
  endif()
endforeach()

# A ';' in a reason splits the list: the error hints at it. Brackets are rejected.
# "<permissions>#<regex>": @@ stands for ';'.
foreach(_entry IN ITEMS "camera:Scan@@ go#inside a reason" "camera:a[b#must not contain" "camera:a]b#must not contain")
  string(FIND "${_entry}" "#" _hash)
  string(SUBSTRING "${_entry}" 0 ${_hash} _perms)
  math(EXPR _hash "${_hash} + 1")
  string(SUBSTRING "${_entry}" ${_hash} -1 _re)
  string(REPLACE "@@" ";" _perms "${_perms}")
  execute_process(COMMAND "${CMAKE_COMMAND}" -DMODULE=${MODULE} -DFIXTURE_DIR=${FIXTURE_DIR} "-DCHILD_PERMS=${_perms}"
    -P "${CMAKE_CURRENT_LIST_FILE}" RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _out)
  string(REGEX REPLACE "[ \t\r\n]+" " " _out "${_out}")
  if(_rc EQUAL 0 OR NOT _out MATCHES "wb_add_app\\(child_app\\): PERMISSIONS.*${_re}")
    list(APPEND _wb_errors "permissions '${_perms}' did not fail with /${_re}/:\n${_out}")
  endif()
endforeach()

# Compares <actual> with <expected> and records a mismatch.
function(_expect what actual expected)
  if(NOT "${actual}" STREQUAL "${expected}")
    list(APPEND _wb_errors "${what}:\n    got      '${actual}'\n    expected '${expected}'")
    set(_wb_errors "${_wb_errors}" PARENT_SCOPE)
  endif()
endfunction()

# Android permissions: sorted, unique, mapped.
_wb_app_android_permissions(_perms "location;vibrate:x;internet")
_expect("android permissions" "${_perms}" [[<uses-permission android:name="android.permission.ACCESS_COARSE_LOCATION"/>
<uses-permission android:name="android.permission.ACCESS_FINE_LOCATION"/>
<uses-permission android:name="android.permission.INTERNET"/>
<uses-permission android:name="android.permission.VIBRATE"/>]])
_wb_app_android_permissions(_perms "internet;internet;android.permission.WAKE_LOCK:r")
_expect("android permissions (dedupe, raw)" "${_perms}" [[<uses-permission android:name="android.permission.INTERNET"/>
<uses-permission android:name="android.permission.WAKE_LOCK"/>]])
_wb_app_android_permissions(_perms "")
_expect("android permissions (none)" "${_perms}" "")

# Orientation: the three pairs.
_wb_app_android_orientation(_attr _hint "portrait")
_expect("portrait attr" "${_attr}" "sensorPortrait")
_expect("portrait hint" "${_hint}" "Portrait PortraitUpsideDown")
_wb_app_android_orientation(_attr _hint "landscape")
_expect("landscape attr" "${_attr}" "sensorLandscape")
_expect("landscape hint" "${_hint}" "LandscapeLeft LandscapeRight")
foreach(_both IN ITEMS "" "portrait;landscape")
  _wb_app_android_orientation(_attr _hint "${_both}")
  _expect("both attr ('${_both}')" "${_attr}" "")
  _expect("both hint ('${_both}')" "${_hint}" "")
endforeach()

# configChanges: the template's list, then the names it lacks, in the order given, once each.
_wb_app_android_config_changes(_cc "orientation|density" "")
_expect("config changes (template only)" "${_cc}" "orientation|density")
_wb_app_android_config_changes(_cc "orientation|density" "mnc;density;mcc")
_expect("config changes (appended)" "${_cc}" "orientation|density|mnc|mcc")

# Plist fragments.
_wb_app_plist_fragments(P "portrait" "camera:Scan & <go>")
_expect("plist iphone" "${P_IPHONE}" "\t\t<string>UIInterfaceOrientationPortrait</string>")
_expect("plist ipad" "${P_IPAD}"
  "\t\t<string>UIInterfaceOrientationPortrait</string>\n\t\t<string>UIInterfaceOrientationPortraitUpsideDown</string>")
_expect("plist fullscreen" "${P_FULLSCREEN}" "<true/>")
_expect("plist usage" "${P_USAGE}"
  "\n\t<key>NSCameraUsageDescription</key>\n\t<string>Scan &amp; &lt;go&gt;</string>")
_wb_app_plist_fragments(P "" "internet;vibrate")
_expect("default fullscreen" "${P_FULLSCREEN}" "<false/>")
_expect("default usage" "${P_USAGE}" "")
string(REGEX MATCHALL "<string>" _m "${P_IPHONE}")
list(LENGTH _m _n)
_expect("default iphone count" "${_n}" "3")
string(REGEX MATCHALL "<string>" _m "${P_IPAD}")
list(LENGTH _m _n)
_expect("default ipad count" "${_n}" "4")
_wb_app_plist_fragments(P "landscape" "location:Maps;microphone:Voice;bluetooth:Pair")
_expect("landscape iphone" "${P_IPHONE}"
  "\t\t<string>UIInterfaceOrientationLandscapeLeft</string>\n\t\t<string>UIInterfaceOrientationLandscapeRight</string>")
_expect("landscape ipad" "${P_IPAD}" "${P_IPHONE}")
foreach(_key IN ITEMS NSLocationWhenInUseUsageDescription NSMicrophoneUsageDescription
    NSBluetoothAlwaysUsageDescription)
  if(NOT P_USAGE MATCHES "<key>${_key}</key>")
    list(APPEND _wb_errors "plist usage lacks ${_key}")
  endif()
endforeach()

# Plist text survives CMake's second pass: $ and @ become character references.
_wb_app_plist_fragments(P "" "camera:Costs \${x} \$ENV{HOME} @V@")
_expect("plist dollar and at" "${P_USAGE}"
  "\n\t<key>NSCameraUsageDescription</key>\n\t<string>Costs &#36;{x} &#36;ENV{HOME} &#64;V&#64;</string>")
_wb_plist_escape(_x "A & <B> '\${y}'")
_expect("plist escape" "${_x}" "A &amp; &lt;B&gt; &apos;&#36;{y}&apos;")

# XML escapes.
_wb_xml_escape(_x "a&b<c>d\"e'f")
_expect("xml escape" "${_x}" "a&amp;b&lt;c&gt;d&quot;e&apos;f")
# aapt2 needs \' and \"; XML needs the entities; a leading @ or ? is a reference.
_wb_android_string_escape(_x "It's \"@home\" & <b>")
_expect("android string escape" "${_x}" "\"It\\'s \\\"@home\\\" &amp; &lt;b&gt;\"")
_wb_android_string_escape(_x "@x")
_expect("leading @" "${_x}" "\"\\@x\"")
_wb_android_string_escape(_x "?attr")
_expect("leading ?" "${_x}" "\"\\?attr\"")
_wb_android_string_escape(_x "a@b?c")
_expect("inner @ and ?" "${_x}" "\"a@b?c\"")
_wb_android_string_escape(_x "a\\b")
_expect("backslash" "${_x}" "\"a\\\\b\"")
# Quoted, so aapt2 keeps runs of whitespace and leading and trailing spaces; % is left as is
# (the template marks the string formatted="false").
_wb_android_string_escape(_x " a  100% ")
_expect("whitespace and %" "${_x}" "\" a  100% \"")

if(_wb_errors)
  list(JOIN _wb_errors "\n  " _text)
  message(FATAL_ERROR "wb_add_app packaging checks failed:\n  ${_text}")
endif()
message(STATUS "wb_add_app packaging argument and fragment checks passed")
