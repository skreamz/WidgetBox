# Checks the iOS ExportOptions.plist that wb_add_app writes for xcodebuild -exportArchive
# (_wb_ios_export_options), without configuring a project:
#   cmake -DMODULE=<WidgetBoxAppPackage.cmake> -DTEMPLATE=<ExportOptions.plist.in> -DOUT_DIR=<dir>
#         -P check_export_options.cmake
cmake_minimum_required(VERSION 3.30)
if(NOT MODULE OR NOT TEMPLATE OR NOT OUT_DIR)
  message(FATAL_ERROR "usage: cmake -DMODULE=<WidgetBoxAppPackage.cmake> "
                      "-DTEMPLATE=<ExportOptions.plist.in> -DOUT_DIR=<dir> -P check_export_options.cmake")
endif()
include("${MODULE}")

function(_expect_match what text regex)
  if(NOT text MATCHES "${regex}")
    message(FATAL_ERROR "${what}: no match for '${regex}' in:\n${text}")
  endif()
endfunction()
function(_expect_no_match what text regex)
  if(text MATCHES "${regex}")
    message(FATAL_ERROR "${what}: unexpected match for '${regex}' in:\n${text}")
  endif()
endfunction()
# <key>k</key> followed by <string>v</string> (whitespace between them only).
function(_kv out key value)
  set(${out} "<key>${key}</key>[ \t\r\n]*<string>${value}</string>" PARENT_SCOPE)
endfunction()

# 1. A team and a profile: manual signing, and the profile mapped to the bundle id.
set(_manual "${OUT_DIR}/manual/ExportOptions.plist")
_wb_ios_export_options("${_manual}" "${TEMPLATE}" ABCDE12345 "WidgetBox Store" org.widgetbox.hello)
file(READ "${_manual}" _text)
_expect_match(manual "${_text}" "^<\\?xml version=\"1.0\" encoding=\"UTF-8\"\\?>")
_expect_match(manual "${_text}" "</dict>[ \t\r\n]*</plist>[ \t\r\n]*$")
_kv(_re method app-store-connect)
_expect_match(manual "${_text}" "${_re}")
_kv(_re teamID ABCDE12345)
_expect_match(manual "${_text}" "${_re}")
_kv(_re signingStyle manual)
_expect_match(manual "${_text}" "${_re}")
_expect_match(manual "${_text}"
  "<key>provisioningProfiles</key>[ \t\r\n]*<dict>[ \t\r\n]*<key>org\\.widgetbox\\.hello</key>[ \t\r\n]*<string>WidgetBox Store</string>[ \t\r\n]*</dict>")
_expect_no_match(manual "${_text}" "@[A-Z_]+@")

# 2. A team without a profile: automatic signing and no provisioningProfiles.
set(_auto "${OUT_DIR}/automatic/ExportOptions.plist")
_wb_ios_export_options("${_auto}" "${TEMPLATE}" ABCDE12345 "" org.widgetbox.hello)
file(READ "${_auto}" _text)
_kv(_re method app-store-connect)
_expect_match(automatic "${_text}" "${_re}")
_kv(_re teamID ABCDE12345)
_expect_match(automatic "${_text}" "${_re}")
_kv(_re signingStyle automatic)
_expect_match(automatic "${_text}" "${_re}")
_expect_no_match(automatic "${_text}" "provisioningProfiles")
_expect_no_match(automatic "${_text}" "@[A-Z_]+@")

# 3. The profile name is XML text: & < > " ' are escaped, nothing else changes.
set(_escaped "${OUT_DIR}/escaped/ExportOptions.plist")
_wb_ios_export_options("${_escaped}" "${TEMPLATE}" ABCDE12345 "A&B <\"x\"> 'y' $z @w@" org.widgetbox.hello)
file(READ "${_escaped}" _text)
_expect_match(escaped "${_text}"
  "<string>A&amp;B &lt;&quot;x&quot;&gt; &apos;y&apos; \\$z @w@</string>")

message(STATUS "ExportOptions.plist checks passed")
