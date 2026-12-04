# Generates an Info.plist from the iOS template the way CMake does for a MACOSX_BUNDLE target and
# checks the text. Runs on any host: cmake -DTEMPLATE=<Info.plist.in> -DOUT=<file> -P check_plist.cmake
cmake_minimum_required(VERSION 3.30)
if(NOT TEMPLATE OR NOT OUT OR NOT PACKAGE_MODULE)
  message(FATAL_ERROR "usage: cmake -DTEMPLATE=<Info.plist.in> -DOUT=<file> "
                      "-DPACKAGE_MODULE=<WidgetBoxAppPackage.cmake> -P check_plist.cmake")
endif()
include("${PACKAGE_MODULE}")
if(NOT EXISTS "${TEMPLATE}")
  message(FATAL_ERROR "template not found: ${TEMPLATE}")
endif()

# The five MACOSX_BUNDLE_* variables CMake sets from the target's properties (see wb_add_app).
set(MACOSX_BUNDLE_GUI_IDENTIFIER org.widgetbox.mobilesmoke)
set(MACOSX_BUNDLE_EXECUTABLE_NAME widgetbox_mobile_smoke)
set(MACOSX_BUNDLE_BUNDLE_NAME widgetbox_mobile_smoke)
set(MACOSX_BUNDLE_SHORT_VERSION_STRING 0.1.0)
set(MACOSX_BUNDLE_BUNDLE_VERSION 0.1.0)

# wb_add_app first fills the WB_PLIST_* placeholders (@ONLY), then CMake fills the rest. The
# first pass is done here with the same fragments, in a file next to OUT.
function(_wb_generate out orientations permissions)
  _wb_app_plist_fragments(_wb_pl "${orientations}" "${permissions}")
  set(WB_PLIST_ORIENTATIONS_IPHONE "${_wb_pl_IPHONE}")
  set(WB_PLIST_ORIENTATIONS_IPAD "${_wb_pl_IPAD}")
  set(WB_PLIST_USAGE "${_wb_pl_USAGE}")
  set(WB_PLIST_FULLSCREEN "${_wb_pl_FULLSCREEN}")
  configure_file("${TEMPLATE}" "${out}.in" @ONLY)
  configure_file("${out}.in" "${out}")
endfunction()

_wb_generate("${OUT}" "" "")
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

# The defaults are today's plist: all three iPhone and four iPad orientations, plus the key.
set(_wb_default_orientations "")
foreach(_wb_o IN ITEMS Portrait LandscapeLeft LandscapeRight)
  string(APPEND _wb_default_orientations "\t\t<string>UIInterfaceOrientation${_wb_o}</string>\n")
endforeach()
if(NOT _wb_plist MATCHES "<key>UISupportedInterfaceOrientations</key>[ \t\r\n]*<array>\n${_wb_default_orientations}\t</array>")
  list(APPEND _wb_errors "the default iPhone orientations are not Portrait, LandscapeLeft, LandscapeRight")
endif()
if(NOT _wb_plist MATCHES "<key>UISupportedInterfaceOrientations~ipad</key>[ \t\r\n]*<array>[ \t\r\n]*<string>UIInterfaceOrientationPortrait</string>[ \t\r\n]*<string>UIInterfaceOrientationPortraitUpsideDown</string>[ \t\r\n]*<string>UIInterfaceOrientationLandscapeLeft</string>[ \t\r\n]*<string>UIInterfaceOrientationLandscapeRight</string>[ \t\r\n]*</array>")
  list(APPEND _wb_errors "the default iPad orientations are not all four")
endif()
if(NOT _wb_plist MATCHES "<key>UIRequiresFullScreen</key><false/>")
  list(APPEND _wb_errors "the default UIRequiresFullScreen is not <false/>")
endif()

# A landscape-only app lists only the landscape orientations and requires full screen.
_wb_generate("${OUT}.landscape" "landscape" "camera:Scan & <go>")
file(READ "${OUT}.landscape" _wb_land)
if(_wb_land MATCHES "OrientationPortrait")
  list(APPEND _wb_errors "a landscape-only plist lists a portrait orientation")
endif()
string(REGEX MATCHALL "UIInterfaceOrientationLandscape(Left|Right)" _wb_hits "${_wb_land}")
list(LENGTH _wb_hits _wb_n)
if(NOT _wb_n EQUAL 4)
  list(APPEND _wb_errors "a landscape-only plist has ${_wb_n} landscape entries, expected 4 (2 per device)")
endif()
if(NOT _wb_land MATCHES "<key>UIRequiresFullScreen</key><true/>")
  list(APPEND _wb_errors "a landscape-only plist is not <true/> for UIRequiresFullScreen")
endif()
if(NOT _wb_land MATCHES "<key>NSCameraUsageDescription</key>[ \t\r\n]*<string>Scan &amp; &lt;go&gt;</string>")
  list(APPEND _wb_errors "the camera usage string is missing or not escaped")
endif()
# A DISPLAY_NAME and a reason with XML and CMake-special text, through both passes.
set(_wb_orig_name "${MACOSX_BUNDLE_BUNDLE_NAME}")
_wb_plist_escape(MACOSX_BUNDLE_BUNDLE_NAME "A & <B> \${x}")
_wb_generate("${OUT}.special" "" "camera:Costs \${x} @y@")
file(READ "${OUT}.special" _wb_special)
set(MACOSX_BUNDLE_BUNDLE_NAME "${_wb_orig_name}")
if(NOT _wb_special MATCHES "<key>CFBundleName</key>[ \t\r\n]*<string>A &amp; &lt;B&gt; &#36;{x}</string>")
  list(APPEND _wb_errors "the special DISPLAY_NAME is not escaped through both passes")
endif()
if(NOT _wb_special MATCHES "<string>Costs &#36;{x} &#64;y&#64;</string>")
  list(APPEND _wb_errors "the special usage reason is not escaped through both passes")
endif()

string(FIND "${_wb_land}" "@" _wb_pos)
if(NOT _wb_pos EQUAL -1)
  list(APPEND _wb_errors "an @ remains in the landscape plist")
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
