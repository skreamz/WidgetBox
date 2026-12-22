# Packaging helpers for wb_add_app (WidgetBoxApp.cmake includes this module): argument validation
# and the text fragments (Android manifest and strings.xml, iOS Info.plist). Pure functions that
# define no targets, so they run in script mode (cmake -P) too.
#
# Installed next to WidgetBoxApp.cmake.

# Portable permission names (R-permissions): name -> Android permissions, and the iOS usage key
# for the ones that need a reason. A macro, called by each function that reads them: a variable set
# here would be visible only in the directory that included this module, and wb_add_app may be
# called from a consumer directory above it (WidgetBox added with add_subdirectory).
macro(_wb_permission_tables)
  set(_WB_PERMISSION_NAMES internet camera microphone location bluetooth vibrate)
  set(_WB_PERMISSION_ANDROID_internet INTERNET)
  set(_WB_PERMISSION_ANDROID_camera CAMERA)
  set(_WB_PERMISSION_ANDROID_microphone RECORD_AUDIO)
  set(_WB_PERMISSION_ANDROID_location ACCESS_FINE_LOCATION ACCESS_COARSE_LOCATION)
  set(_WB_PERMISSION_ANDROID_bluetooth BLUETOOTH_CONNECT BLUETOOTH_SCAN)
  set(_WB_PERMISSION_ANDROID_vibrate VIBRATE)
  set(_WB_PERMISSION_IOS_camera NSCameraUsageDescription)
  set(_WB_PERMISSION_IOS_microphone NSMicrophoneUsageDescription)
  set(_WB_PERMISSION_IOS_location NSLocationWhenInUseUsageDescription)
  set(_WB_PERMISSION_IOS_bluetooth NSBluetoothAlwaysUsageDescription)
endmacro()

# XML text: & < > " ' -> entities (the plist, XML attributes).
function(_wb_xml_escape out text)
  string(REPLACE "&" "&amp;" text "${text}")
  string(REPLACE "<" "&lt;" text "${text}")
  string(REPLACE ">" "&gt;" text "${text}")
  string(REPLACE "\"" "&quot;" text "${text}")
  string(REPLACE "'" "&apos;" text "${text}")
  set(${out} "${text}" PARENT_SCOPE)
endfunction()

# Text for the Info.plist: XML-escaped, and with '$' and '@' as character references too, so that
# CMake's own pass over the bundle's plist (which expands ${x}, $ENV{x} and @x@) leaves it alone.
function(_wb_plist_escape out text)
  _wb_xml_escape(text "${text}")
  string(REPLACE "$" "&#36;" text "${text}")
  string(REPLACE "@" "&#64;" text "${text}")
  set(${out} "${text}" PARENT_SCOPE)
endfunction()

# A strings.xml value that is well-formed XML and that aapt2 reads back as <text>: a backslash,
# ' and " get a backslash (aapt2's escape), & < > become entities, a leading @ or ? is escaped
# (it would otherwise be a resource reference or a theme attribute), and the whole is wrapped in
# double quotes, inside which aapt2 keeps whitespace runs and leading and trailing spaces. A %
# is left as is: the template marks the string formatted="false".
function(_wb_android_string_escape out text)
  string(REPLACE "\\" "\\\\" text "${text}")
  string(REPLACE "&" "&amp;" text "${text}")
  string(REPLACE "<" "&lt;" text "${text}")
  string(REPLACE ">" "&gt;" text "${text}")
  string(REPLACE "'" "\\'" text "${text}")
  string(REPLACE "\"" "\\\"" text "${text}")
  if(text MATCHES "^[@?]")
    string(PREPEND text "\\")
  endif()
  set(${out} "\"${text}\"" PARENT_SCOPE)
endfunction()

# <out> is TRUE when <path> names an existing PNG or SVG file.
function(_wb_app_is_icon_image out path)
  set(${out} FALSE PARENT_SCOPE)
  if(EXISTS "${path}" AND NOT IS_DIRECTORY "${path}" AND path MATCHES "\\.([Pp][Nn][Gg]|[Ss][Vv][Gg])$")
    set(${out} TRUE PARENT_SCOPE)
  endif()
endfunction()

# FATAL_ERROR on any rule broken by the packaging arguments. Reads _wb_ICON, _wb_ICON_BACKGROUND,
# _wb_BUILD_NUMBER, _wb_ORIENTATIONS, _wb_PERMISSIONS, _wb_ANDROID_SOFT_INPUT,
# _wb_ANDROID_CONFIG_CHANGES, _wb_ANDROID_KEYSTORE,
# _wb_ANDROID_KEY_ALIAS, _wb_IOS_TEAM, _wb_IOS_PROFILE and _wb_KEYWORDS_MISSING_VALUES from the
# caller's scope (cmake_parse_arguments' names). Image paths must already be resolved (absolute
# or relative to the current directory); none of the arguments is required.
function(_wb_app_check_package_args target)
  _wb_permission_tables()
  set(_wb_p "wb_add_app(${target}):")
  if(DEFINED _wb_ICON)
    _wb_app_is_icon_image(_wb_ok "${_wb_ICON}")
    if(NOT _wb_ok)
      message(FATAL_ERROR "${_wb_p} ICON '${_wb_ICON}' is not an existing .png or .svg file")
    endif()
  endif()
  if(DEFINED _wb_ICON_BACKGROUND)
    if(NOT _wb_ICON_BACKGROUND MATCHES "^#[0-9A-Fa-f][0-9A-Fa-f][0-9A-Fa-f][0-9A-Fa-f][0-9A-Fa-f][0-9A-Fa-f]$")
      _wb_app_is_icon_image(_wb_ok "${_wb_ICON_BACKGROUND}")
      if(NOT _wb_ok)
        message(FATAL_ERROR "${_wb_p} ICON_BACKGROUND '${_wb_ICON_BACKGROUND}' is neither #RRGGBB "
                            "nor an existing .png or .svg file")
      endif()
    endif()
  endif()
  if(DEFINED _wb_BUILD_NUMBER)
    if(NOT _wb_BUILD_NUMBER MATCHES "^[1-9][0-9]*$" OR _wb_BUILD_NUMBER GREATER 2100000000
        OR _wb_BUILD_NUMBER MATCHES "^[0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9]")
      message(FATAL_ERROR "${_wb_p} BUILD_NUMBER '${_wb_BUILD_NUMBER}' is not an integer from 1 to 2100000000")
    endif()
  endif()
  if("ORIENTATIONS" IN_LIST _wb_KEYWORDS_MISSING_VALUES)
    message(FATAL_ERROR "${_wb_p} ORIENTATIONS needs at least one of portrait, landscape")
  endif()
  set(_wb_seen "")
  foreach(_wb_o IN LISTS _wb_ORIENTATIONS)
    if(NOT _wb_o STREQUAL "portrait" AND NOT _wb_o STREQUAL "landscape")
      message(FATAL_ERROR "${_wb_p} ORIENTATIONS '${_wb_o}' is not portrait or landscape")
    endif()
    if(_wb_o IN_LIST _wb_seen)
      message(FATAL_ERROR "${_wb_p} ORIENTATIONS lists '${_wb_o}' twice")
    endif()
    list(APPEND _wb_seen "${_wb_o}")
  endforeach()
  if("ANDROID_CONFIG_CHANGES" IN_LIST _wb_KEYWORDS_MISSING_VALUES)
    message(FATAL_ERROR "${_wb_p} ANDROID_CONFIG_CHANGES needs at least one name")
  endif()
  _wb_android_config_change_names(_wb_cc_names)
  set(_wb_seen "")
  foreach(_wb_c IN LISTS _wb_ANDROID_CONFIG_CHANGES)
    if(NOT _wb_c IN_LIST _wb_cc_names)
      list(JOIN _wb_cc_names ", " _wb_cc_text)
      message(FATAL_ERROR "${_wb_p} ANDROID_CONFIG_CHANGES '${_wb_c}' is not one of Android's "
                          "configChanges names (${_wb_cc_text})")
    endif()
    if(_wb_c IN_LIST _wb_seen)
      message(FATAL_ERROR "${_wb_p} ANDROID_CONFIG_CHANGES lists '${_wb_c}' twice")
    endif()
    list(APPEND _wb_seen "${_wb_c}")
  endforeach()
  if("${_wb_PERMISSIONS}" MATCHES "[][]")
    message(FATAL_ERROR "${_wb_p} PERMISSIONS must not contain '[' or ']' (CMake cannot carry "
                        "them in a reason)")
  endif()
  set(_wb_after_reason FALSE)
  foreach(_wb_perm IN LISTS _wb_PERMISSIONS)
    _wb_app_split_permission(_wb_name _wb_reason "${_wb_perm}")
    if(_wb_name MATCHES "\\.")
      # A raw Android permission: passed through, any reason ignored. It goes into the manifest
      # as an attribute, so only a dotted Java-style name is accepted.
      if(NOT _wb_name MATCHES "^[A-Za-z_][A-Za-z0-9_]*(\\.[A-Za-z_][A-Za-z0-9_]*)*$")
        message(FATAL_ERROR "${_wb_p} PERMISSIONS '${_wb_name}' is not a valid Android permission "
                            "name (dot-separated parts of letters, digits and '_', none starting "
                            "with a digit)")
      endif()
      continue()
    endif()
    if(NOT _wb_name IN_LIST _WB_PERMISSION_NAMES)
      set(_wb_hint "")
      if(_wb_after_reason)
        set(_wb_hint " (a ';' inside a reason splits it into separate permissions: a reason must not contain ';')")
      endif()
      message(FATAL_ERROR "${_wb_p} PERMISSIONS '${_wb_name}' is not one of ${_WB_PERMISSION_NAMES} "
                          "or a raw Android permission (it contains a '.')${_wb_hint}")
    endif()
    if(NOT _wb_reason STREQUAL "")
      set(_wb_after_reason TRUE)
    endif()
    if(DEFINED _WB_PERMISSION_IOS_${_wb_name} AND _wb_reason STREQUAL "")
      message(FATAL_ERROR "${_wb_p} PERMISSIONS '${_wb_name}' needs a reason, written "
                          "${_wb_name}:<reason> (it is the iOS usage string)")
    endif()
  endforeach()
  if(DEFINED _wb_ANDROID_SOFT_INPUT AND NOT _wb_ANDROID_SOFT_INPUT STREQUAL "resize"
      AND NOT _wb_ANDROID_SOFT_INPUT STREQUAL "pan")
    message(FATAL_ERROR "${_wb_p} ANDROID_SOFT_INPUT '${_wb_ANDROID_SOFT_INPUT}' is not resize or pan")
  endif()
  # Given means defined and non-empty: a value CMake reads as false (0, OFF, NO) is still given.
  set(_wb_keystore FALSE)
  set(_wb_alias FALSE)
  set(_wb_profile FALSE)
  set(_wb_team FALSE)
  if(DEFINED _wb_ANDROID_KEYSTORE AND NOT _wb_ANDROID_KEYSTORE STREQUAL "")
    set(_wb_keystore TRUE)
  endif()
  if(DEFINED _wb_ANDROID_KEY_ALIAS AND NOT _wb_ANDROID_KEY_ALIAS STREQUAL "")
    set(_wb_alias TRUE)
  endif()
  if(DEFINED _wb_IOS_PROFILE AND NOT _wb_IOS_PROFILE STREQUAL "")
    set(_wb_profile TRUE)
  endif()
  if((DEFINED _wb_IOS_TEAM AND NOT _wb_IOS_TEAM STREQUAL "")
      OR (DEFINED WIDGETBOX_IOS_TEAM AND NOT WIDGETBOX_IOS_TEAM STREQUAL ""))
    set(_wb_team TRUE)
  endif()
  if(_wb_keystore AND NOT _wb_alias)
    message(FATAL_ERROR "${_wb_p} ANDROID_KEYSTORE needs ANDROID_KEY_ALIAS")
  endif()
  if(_wb_alias AND NOT _wb_keystore)
    message(FATAL_ERROR "${_wb_p} ANDROID_KEY_ALIAS needs ANDROID_KEYSTORE")
  endif()
  if(_wb_profile AND NOT _wb_team)
    message(FATAL_ERROR "${_wb_p} IOS_PROFILE needs IOS_TEAM (or WIDGETBOX_IOS_TEAM)")
  endif()
endfunction()

# "name:reason" -> name and reason (split at the first ':'; the reason may be empty).
function(_wb_app_split_permission out_name out_reason item)
  string(FIND "${item}" ":" _wb_pos)
  if(_wb_pos EQUAL -1)
    set(${out_name} "${item}" PARENT_SCOPE)
    set(${out_reason} "" PARENT_SCOPE)
  else()
    string(SUBSTRING "${item}" 0 ${_wb_pos} _wb_name)
    math(EXPR _wb_pos "${_wb_pos} + 1")
    string(SUBSTRING "${item}" ${_wb_pos} -1 _wb_reason)
    set(${out_name} "${_wb_name}" PARENT_SCOPE)
    set(${out_reason} "${_wb_reason}" PARENT_SCOPE)
  endif()
endfunction()

# The <uses-permission .../> lines (newline-separated, sorted, unique; empty for none) for
# <permissions>, a list of validated "name" or "name:reason" items.
function(_wb_app_android_permissions out permissions)
  _wb_permission_tables()
  set(_wb_names "")
  foreach(_wb_perm IN LISTS permissions)
    _wb_app_split_permission(_wb_name _wb_reason "${_wb_perm}")
    if(_wb_name MATCHES "\\.")
      list(APPEND _wb_names "${_wb_name}")
    else()
      foreach(_wb_android IN LISTS _WB_PERMISSION_ANDROID_${_wb_name})
        list(APPEND _wb_names "android.permission.${_wb_android}")
      endforeach()
    endif()
  endforeach()
  list(REMOVE_DUPLICATES _wb_names)
  list(SORT _wb_names)
  set(_wb_lines "")
  foreach(_wb_name IN LISTS _wb_names)
    list(APPEND _wb_lines "<uses-permission android:name=\"${_wb_name}\"/>")
  endforeach()
  list(JOIN _wb_lines "\n" _wb_text)
  set(${out} "${_wb_text}" PARENT_SCOPE)
endfunction()

# <out>: the names android:configChanges takes (android-36's attrs_manifest.xml, case as written).
function(_wb_android_config_change_names out)
  set(${out} mcc mnc locale touchscreen keyboard keyboardHidden navigation orientation screenLayout
    uiMode screenSize smallestScreenSize density layoutDirection colorMode grammaticalGender fontScale
    fontWeightAdjustment assetsPaths resourcesUnused PARENT_SCOPE)
endfunction()

# <out>: the activity's android:configChanges value, the template's '|'-separated <template_list>
# followed by each name of the validated list <extra> that it does not hold yet, in order.
function(_wb_app_android_config_changes out template_list extra)
  string(REPLACE "|" ";" _wb_have "${template_list}")
  set(_wb_value "${template_list}")
  foreach(_wb_c IN LISTS extra)
    if(NOT _wb_c IN_LIST _wb_have)
      list(APPEND _wb_have "${_wb_c}")
      string(APPEND _wb_value "|${_wb_c}")
    endif()
  endforeach()
  set(${out} "${_wb_value}" PARENT_SCOPE)
endfunction()

# Which of portrait and landscape <orientations> allows: sets <out_portrait> and <out_landscape>
# to TRUE or FALSE. An empty list is both.
function(_wb_app_orientation_flags out_portrait out_landscape orientations)
  set(_wb_portrait FALSE)
  set(_wb_landscape FALSE)
  if("${orientations}" STREQUAL "")
    set(_wb_portrait TRUE)
    set(_wb_landscape TRUE)
  endif()
  if("portrait" IN_LIST orientations)
    set(_wb_portrait TRUE)
  endif()
  if("landscape" IN_LIST orientations)
    set(_wb_landscape TRUE)
  endif()
  set(${out_portrait} ${_wb_portrait} PARENT_SCOPE)
  set(${out_landscape} ${_wb_landscape} PARENT_SCOPE)
endfunction()

# The manifest's screenOrientation (<out_attr>) and SDL's orientation hint (<out_hint>) for
# <orientations>; both are empty when both orientations are allowed.
function(_wb_app_android_orientation out_attr out_hint orientations)
  _wb_app_orientation_flags(_wb_portrait _wb_landscape "${orientations}")
  set(_wb_attr "")
  set(_wb_hint "")
  if(_wb_portrait AND NOT _wb_landscape)
    set(_wb_attr sensorPortrait)
    set(_wb_hint "Portrait PortraitUpsideDown")
  elseif(_wb_landscape AND NOT _wb_portrait)
    set(_wb_attr sensorLandscape)
    set(_wb_hint "LandscapeLeft LandscapeRight")
  endif()
  set(${out_attr} "${_wb_attr}" PARENT_SCOPE)
  set(${out_hint} "${_wb_hint}" PARENT_SCOPE)
endfunction()

# The Info.plist fragments. Sets <prefix>_IPHONE and <prefix>_IPAD (the <string> lines of the
# two orientation arrays), <prefix>_USAGE (a leading newline, then the <key>/<string> pairs,
# sorted by key, reasons escaped; empty for none) and <prefix>_FULLSCREEN (<true/> unless every
# orientation is allowed: iPad multitasking demands all four).
function(_wb_app_plist_fragments prefix orientations permissions)
  _wb_permission_tables()
  _wb_app_orientation_flags(_wb_portrait _wb_landscape "${orientations}")
  set(_wb_iphone "")
  set(_wb_ipad "")
  if(_wb_portrait)
    list(APPEND _wb_iphone Portrait)
    list(APPEND _wb_ipad Portrait PortraitUpsideDown)
  endif()
  if(_wb_landscape)
    list(APPEND _wb_iphone LandscapeLeft LandscapeRight)
    list(APPEND _wb_ipad LandscapeLeft LandscapeRight)
  endif()
  foreach(_wb_device IN ITEMS iphone ipad)
    set(_wb_lines "")
    foreach(_wb_o IN LISTS _wb_${_wb_device})
      list(APPEND _wb_lines "\t\t<string>UIInterfaceOrientation${_wb_o}</string>")
    endforeach()
    list(JOIN _wb_lines "\n" _wb_${_wb_device}_text)
  endforeach()

  set(_wb_keys "")
  foreach(_wb_perm IN LISTS permissions)
    _wb_app_split_permission(_wb_name _wb_reason "${_wb_perm}")
    if(DEFINED _WB_PERMISSION_IOS_${_wb_name} AND NOT _wb_name IN_LIST _wb_keys)
      list(APPEND _wb_keys "${_wb_name}")
      _wb_plist_escape(_wb_reason_${_wb_name} "${_wb_reason}")
    endif()
  endforeach()
  list(SORT _wb_keys)
  set(_wb_usage "")
  foreach(_wb_name IN LISTS _wb_keys)
    string(APPEND _wb_usage "\n\t<key>${_WB_PERMISSION_IOS_${_wb_name}}</key>"
      "\n\t<string>${_wb_reason_${_wb_name}}</string>")
  endforeach()

  if(_wb_portrait AND _wb_landscape)
    set(_wb_fullscreen "<false/>")
  else()
    set(_wb_fullscreen "<true/>")
  endif()
  set(${prefix}_IPHONE "${_wb_iphone_text}" PARENT_SCOPE)
  set(${prefix}_IPAD "${_wb_ipad_text}" PARENT_SCOPE)
  set(${prefix}_USAGE "${_wb_usage}" PARENT_SCOPE)
  set(${prefix}_FULLSCREEN "${_wb_fullscreen}" PARENT_SCOPE)
endfunction()

# Writes <out-file>, the ExportOptions.plist for `xcodebuild -exportArchive` (R-ios-signing), from
# <template> (platform/ios/ExportOptions.plist.in): method app-store-connect for <team>; with a
# <profile>, signingStyle manual and provisioningProfiles mapping <bundle-id> to it, otherwise
# signingStyle automatic. The values are XML-escaped. It holds no secret (certificates live in the
# keychain).
function(_wb_ios_export_options out_file template team profile bundle_id)
  _wb_xml_escape(WB_EXPORT_TEAM "${team}")
  set(WB_EXPORT_PROFILES "")
  if(profile STREQUAL "")
    set(WB_EXPORT_SIGNING_STYLE automatic)
  else()
    set(WB_EXPORT_SIGNING_STYLE manual)
    _wb_xml_escape(_wb_profile "${profile}")
    _wb_xml_escape(_wb_id "${bundle_id}")
    string(CONCAT WB_EXPORT_PROFILES "\n\t<key>provisioningProfiles</key>\n\t<dict>\n"
      "\t\t<key>${_wb_id}</key>\n\t\t<string>${_wb_profile}</string>\n\t</dict>")
  endif()
  configure_file("${template}" "${out_file}" @ONLY)
endfunction()
