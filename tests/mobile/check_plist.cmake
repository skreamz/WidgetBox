# Generates an Info.plist from the iOS template the way CMake does for a MACOSX_BUNDLE target and
# checks the text. Runs on any host: cmake -DTEMPLATE=<Info.plist.in> -DOUT=<file> -P check_plist.cmake
cmake_minimum_required(VERSION 3.30)
if(NOT TEMPLATE OR NOT OUT)
  message(FATAL_ERROR "usage: cmake -DTEMPLATE=<Info.plist.in> -DOUT=<file> -P check_plist.cmake")
endif()
if(NOT EXISTS "${TEMPLATE}")
  message(FATAL_ERROR "template not found: ${TEMPLATE}")
endif()

# The five MACOSX_BUNDLE_* variables CMake sets from the target's properties (see wb_add_app).
set(MACOSX_BUNDLE_GUI_IDENTIFIER org.widgetbox.mobilesmoke)
set(MACOSX_BUNDLE_EXECUTABLE_NAME widgetbox_mobile_smoke)
set(MACOSX_BUNDLE_BUNDLE_NAME widgetbox_mobile_smoke)
set(MACOSX_BUNDLE_SHORT_VERSION_STRING 0.1.0)
set(MACOSX_BUNDLE_BUNDLE_VERSION 0.1.0)
configure_file("${TEMPLATE}" "${OUT}")
file(READ "${OUT}" _wb_plist)

set(_wb_errors "")
if(NOT _wb_plist MATCHES "^<\\?xml")
  list(APPEND _wb_errors "does not start with <?xml")
endif()
string(FIND "${_wb_plist}" "\${" _wb_pos)
if(NOT _wb_pos EQUAL -1)
  list(APPEND _wb_errors "an unexpanded \${ remains")
endif()
string(FIND "${_wb_plist}" "@" _wb_pos)
if(NOT _wb_pos EQUAL -1)
  list(APPEND _wb_errors "an @ remains")
endif()

foreach(_wb_key IN ITEMS
    CFBundleIdentifier CFBundleExecutable CFBundleName CFBundleDisplayName
    CFBundleShortVersionString CFBundleVersion CFBundleInfoDictionaryVersion CFBundlePackageType CFBundleDevelopmentRegion
    LSRequiresIPhoneOS MinimumOSVersion UILaunchScreen UIRequiredDeviceCapabilities
    UISupportedInterfaceOrientations UISupportedInterfaceOrientations~ipad
    UIApplicationSupportsIndirectInputEvents)
  string(FIND "${_wb_plist}" "<key>${_wb_key}</key>" _wb_pos)
  if(_wb_pos EQUAL -1)
    list(APPEND _wb_errors "missing key ${_wb_key}")
  endif()
endforeach()

# The values the template fills in, next to their keys.
foreach(_wb_pair IN ITEMS
    "CFBundleIdentifier|org.widgetbox.mobilesmoke"
    "CFBundleExecutable|widgetbox_mobile_smoke"
    "CFBundleDisplayName|widgetbox_mobile_smoke"
    "CFBundleShortVersionString|0.1.0"
    "CFBundleVersion|0.1.0"
    "CFBundleInfoDictionaryVersion|6.0"
    "MinimumOSVersion|15.0")
  string(REPLACE "|" ";" _wb_pair "${_wb_pair}")
  list(GET _wb_pair 0 _wb_key)
  list(GET _wb_pair 1 _wb_value)
  string(REPLACE "." "\\." _wb_value_re "${_wb_value}")
  if(NOT _wb_plist MATCHES "<key>${_wb_key}</key>[ \t\r\n]*<string>${_wb_value_re}</string>")
    list(APPEND _wb_errors "${_wb_key} is not <string>${_wb_value}</string>")
  endif()
endforeach()

# Exactly [metal]: arm64 is not listed.
if(NOT _wb_plist MATCHES "<key>UIRequiredDeviceCapabilities</key>[ \t\r\n]*<array>[ \t\r\n]*<string>metal</string>[ \t\r\n]*</array>")
  list(APPEND _wb_errors "UIRequiredDeviceCapabilities is not exactly [metal]")
endif()

string(REGEX MATCHALL "<dict>" _wb_open "${_wb_plist}")
string(REGEX MATCHALL "</dict>" _wb_close "${_wb_plist}")
list(LENGTH _wb_open _wb_open_n)
list(LENGTH _wb_close _wb_close_n)
if(NOT _wb_open_n EQUAL _wb_close_n)
  list(APPEND _wb_errors "${_wb_open_n} <dict> but ${_wb_close_n} </dict>")
endif()

if(_wb_errors)
  list(JOIN _wb_errors "\n  " _wb_text)
  message(FATAL_ERROR "${OUT}:\n  ${_wb_text}\n--- generated plist ---\n${_wb_plist}")
endif()
message(STATUS "Info.plist template OK: ${OUT}")
