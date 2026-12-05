# Checks tools/ios/archive.cmake and tools/ios/check_archive.cmake on a host without Xcode: fake
# xcodebuild, plutil and lipo (shell scripts) stand in for Apple's tools.
#   cmake -DARCHIVE_SCRIPT=<archive.cmake> -DCHECK_SCRIPT=<check_archive.cmake> -DWORK=<dir>
#         -P check_ios_archive.cmake
# The fake xcodebuild logs its arguments, one "[arg]" each, and the environment it got, then
# writes what the real one would: an .xcarchive with the app (archive) or an .ipa (-exportArchive).
# The fake plutil reads "<keypath>=<value>" lines (the fake Info.plist files); the fake lipo prints
# the file. unzip is the real one.
cmake_minimum_required(VERSION 3.30)
if(NOT ARCHIVE_SCRIPT OR NOT CHECK_SCRIPT OR NOT WORK)
  message(FATAL_ERROR "usage: cmake -DARCHIVE_SCRIPT=<archive.cmake> -DCHECK_SCRIPT=<check_archive.cmake> "
                      "-DWORK=<dir> -P check_ios_archive.cmake")
endif()

file(REMOVE_RECURSE "${WORK}")
set(_bin "${WORK}/fakebin")
file(MAKE_DIRECTORY "${_bin}")

# The app's Info.plist, as the fake plutil reads it (keypath=value).
set(_app_values [=[
CFBundleIdentifier=org.widgetbox.hello
CFBundleExecutable=widgetbox_hello_world
CFBundleShortVersionString=1.2.3
CFBundleVersion=42
CFBundleDisplayName=WidgetBox Hello
UISupportedInterfaceOrientations=["UIInterfaceOrientationPortrait"]
UISupportedInterfaceOrientations~ipad=["UIInterfaceOrientationPortrait","UIInterfaceOrientationPortraitUpsideDown"]
CFBundleIcons.CFBundlePrimaryIcon.CFBundleIconName=AppIcon
]=])
file(WRITE "${_bin}/app.values" "${_app_values}")

file(WRITE "${_bin}/xcodebuild" [=[#!/bin/sh
here=$(cd "$(dirname "$0")" && pwd)
{ printf 'CALL'; for a in "$@"; do printf ' [%s]' "$a"; done; printf '\n'; } >> "$here/xcodebuild.log"
env | sort > "$here/xcodebuild.env"
mode="$1"
archive=""; scheme=""; export_path=""; derived=""
while [ $# -gt 0 ]; do
  case "$1" in
    -archivePath) archive="$2"; shift ;;
    -scheme) scheme="$2"; shift ;;
    -exportPath) export_path="$2"; shift ;;
    -derivedDataPath) derived="$2"; shift ;;
  esac
  shift
done
if [ "$mode" = archive ]; then
  if [ -f "$here/fail-archive" ]; then
    # What the real one leaves behind: a dangling BuildProductsPath link.
    mkdir -p "$derived/ArchiveIntermediates/$scheme" || exit 1
    ln -sfn "$derived/sym/Missing-iphoneos" "$derived/ArchiveIntermediates/$scheme/BuildProductsPath"
    exit 65
  fi
  app="$archive/Products/Applications/$scheme.app"
  mkdir -p "$app" || exit 1
  cp "$here/app.values" "$app/Info.plist"
  printf 'arm64' > "$app/$scheme"
  printf 'car' > "$app/Assets.car"
  printf 'png' > "$app/AppIcon60x60@2x.png"
  printf 'theme' > "$app/game_ui.wbtheme"
  printf 'ApplicationProperties.ApplicationPath=Applications/%s.app\n' "$scheme" > "$archive/Info.plist"
elif [ "$mode" = -exportArchive ]; then
  app=$(ls "$archive/Products/Applications")
  name=${app%.app}
  stage="$here/export-stage"
  rm -rf "$stage"; mkdir -p "$stage/Payload" "$export_path" || exit 1
  cp -R "$archive/Products/Applications/$app" "$stage/Payload/" || exit 1
  (cd "$stage" && "@CMAKE_COMMAND@" -E tar cf "$export_path/$name.ipa" --format=zip Payload) || exit 1
  printf 'exported\n' > "$export_path/DistributionSummary.plist"
else
  echo "fake xcodebuild: unexpected mode $mode" >&2; exit 64
fi
]=])
file(READ "${_bin}/xcodebuild" _text)
string(REPLACE "@CMAKE_COMMAND@" "${CMAKE_COMMAND}" _text "${_text}")
file(WRITE "${_bin}/xcodebuild" "${_text}")

# plutil -extract <keypath> <raw|json> -o - <file>
file(WRITE "${_bin}/plutil" [=[#!/bin/sh
[ "$1" = -extract ] && [ "$4" = -o ] && [ "$5" = - ] || { echo "fake plutil: bad arguments $*" >&2; exit 64; }
awk -v k="$2" 'index($0, k "=") == 1 { print substr($0, length(k) + 2); found = 1; exit }
  END { exit !found }' "$6" || { echo "No value at that key path or invalid key path: $2" >&2; exit 1; }
]=])
# lipo -archs <file>
file(WRITE "${_bin}/lipo" [=[#!/bin/sh
[ "$1" = -archs ] || { echo "fake lipo: bad arguments $*" >&2; exit 64; }
cat "$2"; echo
]=])
foreach(_tool IN ITEMS xcodebuild plutil lipo)
  file(CHMOD "${_bin}/${_tool}" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ
    GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
endforeach()

# Runs <args> with the fake bin directory first on PATH and a canary variable that the
# xcodebuild call must not see. <rc_var> gets the exit code, <out_var> the output.
function(_run rc_var out_var)
  execute_process(COMMAND "${CMAKE_COMMAND}" -E env "PATH=${_bin}:$ENV{PATH}" WB_FAKE_CANARY=leaked
      ${ARGN}
    RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _out)
  set(${rc_var} "${_rc}" PARENT_SCOPE)
  set(${out_var} "${_out}" PARENT_SCOPE)
endfunction()
function(_must_pass what)
  _run(_rc _out ${ARGN})
  if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "${what}: failed (${_rc}):\n${_out}")
  endif()
  set(_last_output "${_out}" PARENT_SCOPE)
endfunction()
function(_must_fail what expected)
  _run(_rc _out ${ARGN})
  if(_rc EQUAL 0)
    message(FATAL_ERROR "${what}: passed, but must fail:\n${_out}")
  endif()
  string(FIND "${_out}" "${expected}" _at)
  if(_at EQUAL -1)
    message(FATAL_ERROR "${what}: the error does not say '${expected}':\n${_out}")
  endif()
endfunction()
# The xcodebuild calls logged since the last _take_log, then clears the log.
function(_take_log out)
  set(_log "${_bin}/xcodebuild.log")
  set(_text "")
  if(EXISTS "${_log}")
    file(READ "${_log}" _text)
    file(REMOVE "${_log}")
  endif()
  string(STRIP "${_text}" _text)
  set(${out} "${_text}" PARENT_SCOPE)
endfunction()
function(_expect_equal what actual expected)
  if(NOT actual STREQUAL expected)
    message(FATAL_ERROR "${what}:\n  got      '${actual}'\n  expected '${expected}'")
  endif()
endfunction()

set(_build "${WORK}/build")
set(_project "${_build}/WidgetBox.xcodeproj")
set(_scheme widgetbox_hello_world)
set(_archive "${_build}/packages/${_scheme}.xcarchive")
set(_ipa "${_build}/packages/${_scheme}.ipa")
set(_dd "${_build}/wb-ios-archive/${_scheme}")
set(_common -DPROJECT=${_project} -DSCHEME=${_scheme} -DARCHIVE=${_archive} -DIPA=${_ipa}
  -DWORK=${_dd} -DBUNDLE_ID=org.widgetbox.hello)
set(_archive_line "CALL [archive] [-project] [${_project}] [-scheme] [${_scheme}] [-configuration] [Release] [-destination] [generic/platform=iOS] [-archivePath] [${_archive}] [-derivedDataPath] [${_dd}]")
set(_check_args -DARCHIVE=${_archive} -DIPA=${_ipa} -DBUNDLE_ID=org.widgetbox.hello -DVERSION=1.2.3
  -DBUILD=42 "-DNAME=WidgetBox Hello" -DORIENTATIONS=portrait)

# 1. No team: an unsigned archive (CODE_SIGNING_ALLOWED=NO), and the .ipa zipped from it with no
#    xcodebuild call.
file(MAKE_DIRECTORY "${_archive}/stale")  # an old archive is replaced, not merged into
_must_pass("unsigned archive" "${CMAKE_COMMAND}" -DMODE=archive ${_common} -DTEAM= -DPROFILE=
  -P "${ARCHIVE_SCRIPT}")
_take_log(_log)
_expect_equal("unsigned archive command" "${_log}" "${_archive_line} [CODE_SIGNING_ALLOWED=NO]")
if(EXISTS "${_archive}/stale")
  message(FATAL_ERROR "archive: the old archive was not removed first")
endif()
# archive must not override OBJROOT or SYMROOT: xcodebuild archive places its own under
# -derivedDataPath, and an override stops it making BuildProductsPath.
if(_log MATCHES "OBJROOT|SYMROOT")
  message(FATAL_ERROR "archive: the command overrides OBJROOT or SYMROOT: ${_log}")
endif()
# The archive's xcodebuild runs in a clean environment: neither the caller's variables nor an
# outer Xcode build's settings reach it. PATH and HOME do.
file(READ "${_bin}/xcodebuild.env" _env)
if(_env MATCHES "WB_FAKE_CANARY")
  message(FATAL_ERROR "archive: xcodebuild got the caller's environment:\n${_env}")
endif()
if(NOT _env MATCHES "(^|\n)PATH=" OR NOT _env MATCHES "(^|\n)HOME=")
  message(FATAL_ERROR "archive: xcodebuild got no PATH or HOME:\n${_env}")
endif()
string(FIND "${_last_output}" "archive -project ${_project} -scheme ${_scheme}" _at)
if(_at EQUAL -1)
  message(FATAL_ERROR "archive: the xcodebuild command line is not printed:\n${_last_output}")
endif()

file(WRITE "${_ipa}" "stale")
_must_pass("unsigned ipa" "${CMAKE_COMMAND}" -DMODE=ipa ${_common} -DTEAM= -DPROFILE=
  -P "${ARCHIVE_SCRIPT}")
_take_log(_log)
_expect_equal("unsigned ipa: xcodebuild calls" "${_log}" "")
execute_process(COMMAND "${CMAKE_COMMAND}" -E tar tf "${_ipa}" OUTPUT_VARIABLE _list RESULT_VARIABLE _rc)
if(NOT _rc EQUAL 0 OR NOT _list MATCHES "(^|\n)Payload/${_scheme}\\.app/${_scheme}\n")
  message(FATAL_ERROR "unsigned ipa: no Payload/${_scheme}.app/${_scheme} in:\n${_list}")
endif()

# 2. check_archive.cmake on that archive and .ipa: it passes, with and without ICON.
_must_pass("check_archive" "${CMAKE_COMMAND}" ${_check_args} -DICON=ON -P "${CHECK_SCRIPT}")
_must_pass("check_archive (no ICON)" "${CMAKE_COMMAND}" ${_check_args} -DICON=OFF -P "${CHECK_SCRIPT}")
# ... and fails on each wrong value, naming it.
_must_fail("check_archive (bundle id)" "CFBundleIdentifier" "${CMAKE_COMMAND}" ${_check_args}
  -DBUNDLE_ID=org.widgetbox.other -DICON=ON -P "${CHECK_SCRIPT}")
_must_fail("check_archive (version)" "CFBundleShortVersionString" "${CMAKE_COMMAND}" ${_check_args}
  -DVERSION=1.2.4 -P "${CHECK_SCRIPT}")
_must_fail("check_archive (build)" "CFBundleVersion" "${CMAKE_COMMAND}" ${_check_args}
  -DBUILD=43 -P "${CHECK_SCRIPT}")
_must_fail("check_archive (name)" "CFBundleDisplayName" "${CMAKE_COMMAND}" ${_check_args}
  -DNAME=Other -P "${CHECK_SCRIPT}")
_must_fail("check_archive (orientations)" "UISupportedInterfaceOrientations" "${CMAKE_COMMAND}"
  ${_check_args} "-DORIENTATIONS=portrait,landscape" -P "${CHECK_SCRIPT}")
set(_app "${_archive}/Products/Applications/${_scheme}.app")
file(RENAME "${_app}/Assets.car" "${WORK}/Assets.car")
_must_fail("check_archive (Assets.car)" "Assets.car" "${CMAKE_COMMAND}" ${_check_args} -DICON=ON
  -P "${CHECK_SCRIPT}")
_must_pass("check_archive (no ICON, no Assets.car)" "${CMAKE_COMMAND}" ${_check_args} -DICON=OFF
  -P "${CHECK_SCRIPT}")
file(RENAME "${WORK}/Assets.car" "${_app}/Assets.car")
# ASSET: a file at that path in the app (Resources is the bundle root on iOS) and in the .ipa.
_must_pass("check_archive (ASSET)" "${CMAKE_COMMAND}" ${_check_args} -DICON=ON
  -DASSET=game_ui.wbtheme -P "${CHECK_SCRIPT}")
_must_fail("check_archive (missing ASSET)" "missing.wbtheme" "${CMAKE_COMMAND}"
  ${_check_args} -DASSET=missing.wbtheme -P "${CHECK_SCRIPT}")
file(RENAME "${_app}/game_ui.wbtheme" "${WORK}/game_ui.wbtheme")
_must_fail("check_archive (no ASSET in the app)" "game_ui.wbtheme" "${CMAKE_COMMAND}" ${_check_args}
  -DASSET=game_ui.wbtheme -P "${CHECK_SCRIPT}")
file(RENAME "${WORK}/game_ui.wbtheme" "${_app}/game_ui.wbtheme")
# The .ipa lacks it (the app has it): the .ipa listing is checked too.
file(WRITE "${_app}/only-in-app.txt" "x")
_must_fail("check_archive (ASSET only in the app)" "Payload/${_scheme}.app/only-in-app.txt"
  "${CMAKE_COMMAND}" ${_check_args} -DASSET=only-in-app.txt -P "${CHECK_SCRIPT}")
file(REMOVE "${_app}/only-in-app.txt")
# XCASSETS: every PNG of AppIcon.appiconset must be RGB (IHDR colour type, byte 25, 2). The check
# reads only that byte, so a fake PNG is 25 filler bytes and the colour type (no NUL to write).
function(_fake_png path type)
  string(ASCII ${type} _byte)
  file(WRITE "${path}" "fake-png-head-0123456789-${_byte}")
endfunction()
set(_xcassets "${WORK}/Assets.xcassets")
file(MAKE_DIRECTORY "${_xcassets}/AppIcon.appiconset")
_fake_png("${_xcassets}/AppIcon.appiconset/icon-60@2x.png" 2)
_fake_png("${_xcassets}/AppIcon.appiconset/icon-1024@1x.png" 2)
_must_pass("check_archive (RGB catalog)" "${CMAKE_COMMAND}" ${_check_args} -DICON=ON
  "-DXCASSETS=${_xcassets}" -P "${CHECK_SCRIPT}")
_fake_png("${_xcassets}/AppIcon.appiconset/icon-1024@1x.png" 6)
_must_fail("check_archive (RGBA catalog)" "icon-1024@1x.png in" "${CMAKE_COMMAND}" ${_check_args}
  -DICON=ON "-DXCASSETS=${_xcassets}" -P "${CHECK_SCRIPT}")
file(REMOVE "${_xcassets}/AppIcon.appiconset/icon-60@2x.png"
  "${_xcassets}/AppIcon.appiconset/icon-1024@1x.png")
_must_fail("check_archive (empty catalog)" "has no PNG" "${CMAKE_COMMAND}" ${_check_args}
  -DICON=ON "-DXCASSETS=${_xcassets}" -P "${CHECK_SCRIPT}")
file(WRITE "${_app}/${_scheme}" "arm64 x86_64")
_must_fail("check_archive (archs)" "arm64" "${CMAKE_COMMAND}" ${_check_args} -P "${CHECK_SCRIPT}")
file(WRITE "${_app}/${_scheme}" "arm64")
file(WRITE "${_archive}/Info.plist" "ApplicationProperties.ApplicationPath=Applications/x.app\n")
_must_fail("check_archive (generic archive)" "ApplicationPath" "${CMAKE_COMMAND}" ${_check_args}
  -P "${CHECK_SCRIPT}")

# 3. A team and a profile: a signed archive (no CODE_SIGNING_ALLOWED), then -exportArchive with
#    the export options, the .ipa copied out of the export directory.
set(_options "${WORK}/ExportOptions.plist")
file(WRITE "${_options}" "<plist/>")
_must_pass("manual archive" "${CMAKE_COMMAND}" -DMODE=archive ${_common} -DTEAM=ABCDE12345
  "-DPROFILE=WidgetBox Store" -DEXPORT_OPTIONS=${_options} -P "${ARCHIVE_SCRIPT}")
_take_log(_log)
_expect_equal("manual archive command" "${_log}" "${_archive_line}")
file(REMOVE "${_ipa}")
_must_pass("manual ipa" "${CMAKE_COMMAND}" -DMODE=ipa ${_common} -DTEAM=ABCDE12345
  "-DPROFILE=WidgetBox Store" -DEXPORT_OPTIONS=${_options} -P "${ARCHIVE_SCRIPT}")
_take_log(_log)
_expect_equal("manual export command" "${_log}"
  "CALL [-exportArchive] [-archivePath] [${_archive}] [-exportPath] [${_dd}/export] [-exportOptionsPlist] [${_options}]")
_must_pass("check_archive (exported ipa)" "${CMAKE_COMMAND}" ${_check_args} -DICON=ON -P "${CHECK_SCRIPT}")

# 4. A team without a profile: automatic signing may fetch profiles (-allowProvisioningUpdates).
_must_pass("automatic archive" "${CMAKE_COMMAND}" -DMODE=archive ${_common} -DTEAM=ABCDE12345
  -DPROFILE= -DEXPORT_OPTIONS=${_options} -P "${ARCHIVE_SCRIPT}")
_take_log(_log)
_expect_equal("automatic archive command" "${_log}" "${_archive_line} [-allowProvisioningUpdates]")
_must_pass("automatic ipa" "${CMAKE_COMMAND}" -DMODE=ipa ${_common} -DTEAM=ABCDE12345 -DPROFILE=
  -DEXPORT_OPTIONS=${_options} -P "${ARCHIVE_SCRIPT}")
_take_log(_log)
_expect_equal("automatic export command" "${_log}"
  "CALL [-exportArchive] [-archivePath] [${_archive}] [-exportPath] [${_dd}/export] [-exportOptionsPlist] [${_options}] [-allowProvisioningUpdates]")

# 5. Failures: an xcodebuild failure fails the script; a team without export options and an
#    unknown MODE are errors.
file(WRITE "${_bin}/fail-archive" "")
file(REMOVE_RECURSE "${_dd}")
_must_fail("failing xcodebuild" "xcodebuild failed" "${CMAKE_COMMAND}" -DMODE=archive ${_common}
  -DTEAM= -P "${ARCHIVE_SCRIPT}")
# ... and lists ArchiveIntermediates/<scheme> (two levels, links shown, not followed).
_run(_rc _out "${CMAKE_COMMAND}" -DMODE=archive ${_common} -DTEAM= -P "${ARCHIVE_SCRIPT}")
foreach(_expected IN ITEMS "ArchiveIntermediates/${_scheme} after the failure"
                           "BuildProductsPath -> ${_dd}/sym/Missing-iphoneos")
  string(FIND "${_out}" "${_expected}" _at)
  if(_at EQUAL -1)
    message(FATAL_ERROR "failing xcodebuild: the output does not show '${_expected}':\n${_out}")
  endif()
endforeach()
file(REMOVE "${_bin}/fail-archive")
_take_log(_log)
_must_fail("team without export options" "EXPORT_OPTIONS" "${CMAKE_COMMAND}" -DMODE=ipa ${_common}
  -DTEAM=ABCDE12345 -P "${ARCHIVE_SCRIPT}")
_must_fail("unknown mode" "MODE" "${CMAKE_COMMAND}" -DMODE=build ${_common} -P "${ARCHIVE_SCRIPT}")

message(STATUS "iOS archive script checks passed")
