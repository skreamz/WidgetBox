# Checks an iOS store build of a wb_add_app app (the ios-store CI job runs it on macOS):
#
#   cmake -DARCHIVE=<t>.xcarchive -DIPA=<t>.ipa -DBUNDLE_ID=<id> -DVERSION=<x.y.z> -DBUILD=<n>
#         -DNAME=<display name> [-DORIENTATIONS=portrait,landscape] [-DICON=ON|OFF]
#         [-DXCASSETS=<the app's generated Assets.xcassets>] [-DASSET=<relative path>]
#         -P check_archive.cmake
#
# With plutil -extract, lipo -archs and unzip -l (PLUTIL, LIPO and UNZIP override the tools):
#   - the archive is an iOS App Archive: its Info.plist's ApplicationProperties.ApplicationPath is
#     Applications/<t>.app (a generic archive cannot be exported);
#   - Products/Applications/<t>.app/Info.plist has CFBundleIdentifier BUNDLE_ID,
#     CFBundleShortVersionString VERSION, CFBundleVersion BUILD, CFBundleDisplayName NAME, and the
#     iPhone and iPad orientation arrays of ORIENTATIONS (a list, ',' or ';' separated; empty is
#     both), in wb_add_app's order;
#   - with ICON: CFBundleIcons.CFBundlePrimaryIcon.CFBundleIconName is AppIcon, and the bundle has
#     Assets.car and AppIcon60x60@2x.png (actool's output);
#   - with XCASSETS: every PNG of its AppIcon.appiconset (widgetbox_icon's output, which actool
#     compiles) is RGB, IHDR colour type 2, with no alpha channel (App Store Connect rejects the
#     1024 marketing icon in Assets.car with one: ITMS-90717). The bundle's loose PNGs are not
#     checked for alpha: actool writes them in Apple's CgBI form, 8-bit RGBA whatever the source;
#   - with ASSET (a wb_add_app ASSETS file; Resources is the bundle root on iOS, so a top-level
#     asset is <t>.app/<ASSET>): <t>.app/<ASSET> exists and the .ipa lists Payload/<t>.app/<ASSET>;
#   - the executable's architectures are exactly arm64;
#   - the .ipa lists Payload/<t>.app/<t>.
# <t> is the archive's only app. Every failure is collected and reported together.
cmake_minimum_required(VERSION 3.30)

foreach(_var IN ITEMS ARCHIVE IPA BUNDLE_ID VERSION BUILD NAME)
  if(NOT DEFINED ${_var} OR "${${_var}}" STREQUAL "")
    message(FATAL_ERROR "usage: cmake -DARCHIVE=<.xcarchive> -DIPA=<.ipa> -DBUNDLE_ID=<id> "
      "-DVERSION=<x.y.z> -DBUILD=<n> -DNAME=<name> [-DORIENTATIONS=portrait,landscape] "
      "[-DICON=ON|OFF] -P check_archive.cmake (${_var} is missing)")
  endif()
endforeach()
foreach(_tool IN ITEMS plutil lipo unzip)
  string(TOUPPER "${_tool}" _var)
  if(NOT ${_var})
    find_program(${_var} ${_tool})
    if(NOT ${_var})
      message(FATAL_ERROR "check_archive: ${_tool} was not found")
    endif()
  endif()
endforeach()

set(_failures "")
macro(_fail)
  string(JOIN "" _text ${ARGN})
  list(APPEND _failures "${_text}")
  message(STATUS "FAIL: ${_text}")
endmacro()

# <out> is the value at <keypath> in <plist> in format <fmt> (raw or json), or the marker
# <missing> when there is none.
function(_plist out plist keypath fmt)
  execute_process(COMMAND "${PLUTIL}" -extract "${keypath}" ${fmt} -o - "${plist}"
    RESULT_VARIABLE _rc OUTPUT_VARIABLE _value ERROR_QUIET OUTPUT_STRIP_TRAILING_WHITESPACE)
  if(NOT _rc EQUAL 0)
    set(_value "<missing>")
  endif()
  set(${out} "${_value}" PARENT_SCOPE)
endfunction()
macro(_expect_key plist keypath expected)
  _plist(_value "${plist}" "${keypath}" raw)
  if(NOT _value STREQUAL "${expected}")
    _fail("${keypath} is '${_value}', expected '${expected}' (${plist})")
  endif()
endmacro()

# The app.
file(GLOB _apps LIST_DIRECTORIES true "${ARCHIVE}/Products/Applications/*.app")
list(LENGTH _apps _n)
if(NOT _n EQUAL 1)
  message(FATAL_ERROR "check_archive: expected one app in ${ARCHIVE}/Products/Applications, "
                      "found ${_n}: ${_apps}")
endif()
get_filename_component(_t "${_apps}" NAME_WLE)
set(_app "${_apps}")
set(_info "${_app}/Info.plist")
message(STATUS "check_archive: ${_app}")

_expect_key("${ARCHIVE}/Info.plist" ApplicationProperties.ApplicationPath "Applications/${_t}.app")
_expect_key("${_info}" CFBundleIdentifier "${BUNDLE_ID}")
_expect_key("${_info}" CFBundleShortVersionString "${VERSION}")
_expect_key("${_info}" CFBundleVersion "${BUILD}")
_expect_key("${_info}" CFBundleDisplayName "${NAME}")

# The orientation arrays, as wb_add_app writes them (_wb_app_plist_fragments).
string(REPLACE "," ";" _orientations "${ORIENTATIONS}")
set(_portrait FALSE)
set(_landscape FALSE)
if(_orientations STREQUAL "" OR "portrait" IN_LIST _orientations)
  set(_portrait TRUE)
endif()
if(_orientations STREQUAL "" OR "landscape" IN_LIST _orientations)
  set(_landscape TRUE)
endif()
set(_iphone "")
set(_ipad "")
if(_portrait)
  list(APPEND _iphone Portrait)
  list(APPEND _ipad Portrait PortraitUpsideDown)
endif()
if(_landscape)
  list(APPEND _iphone LandscapeLeft LandscapeRight)
  list(APPEND _ipad LandscapeLeft LandscapeRight)
endif()
foreach(_key_device IN ITEMS "UISupportedInterfaceOrientations|iphone"
                             "UISupportedInterfaceOrientations~ipad|ipad")
  string(REPLACE "|" ";" _pair "${_key_device}")
  list(GET _pair 0 _key)
  list(GET _pair 1 _device)
  set(_expected "")
  foreach(_o IN LISTS _${_device})
    list(APPEND _expected "UIInterfaceOrientation${_o}")
  endforeach()
  _plist(_json "${_info}" "${_key}" json)
  set(_actual "")
  if(NOT _json STREQUAL "<missing>")
    string(JSON _len ERROR_VARIABLE _err LENGTH "${_json}")
    if(_err)
      set(_actual "<not an array: ${_json}>")
    else()
      math(EXPR _last "${_len} - 1")
      if(_len GREATER 0)
        foreach(_i RANGE ${_last})
          string(JSON _item GET "${_json}" ${_i})
          list(APPEND _actual "${_item}")
        endforeach()
      endif()
    endif()
  else()
    set(_actual "<missing>")
  endif()
  if(NOT "${_actual}" STREQUAL "${_expected}")
    list(JOIN _actual ", " _actual)
    list(JOIN _expected ", " _expected)
    _fail("${_key} is '${_actual}', expected '${_expected}'")
  endif()
endforeach()

if(ICON)
  _expect_key("${_info}" CFBundleIcons.CFBundlePrimaryIcon.CFBundleIconName AppIcon)
  foreach(_file IN ITEMS Assets.car AppIcon60x60@2x.png)
    if(NOT EXISTS "${_app}/${_file}")
      _fail("${_t}.app has no ${_file}")
    endif()
  endforeach()
endif()

# The icon catalog's PNGs: RGB (IHDR colour type, byte 25, is 2). Read as hex, so on any host.
if(DEFINED XCASSETS AND NOT "${XCASSETS}" STREQUAL "")
  set(_set "${XCASSETS}/AppIcon.appiconset")
  file(GLOB _pngs "${_set}/*.png")
  if(NOT _pngs)
    _fail("${_set} has no PNG")
  endif()
  foreach(_png IN LISTS _pngs)
    file(READ "${_png}" _type OFFSET 25 LIMIT 1 HEX)
    if(NOT _type STREQUAL "02")
      get_filename_component(_name "${_png}" NAME)
      _fail("${_name} in ${_set} has PNG colour type '${_type}', expected 02 (RGB, no alpha)")
    endif()
  endforeach()
endif()

# An asset: in the app, and (below, with the .ipa's listing) in the .ipa.
if(DEFINED ASSET AND NOT "${ASSET}" STREQUAL "" AND NOT EXISTS "${_app}/${ASSET}")
  _fail("${_t}.app has no ${ASSET}")
endif()

# The executable: arm64 only.
_plist(_exe "${_info}" CFBundleExecutable raw)
if(_exe STREQUAL "<missing>")
  set(_exe "${_t}")
endif()
execute_process(COMMAND "${LIPO}" -archs "${_app}/${_exe}" RESULT_VARIABLE _rc
  OUTPUT_VARIABLE _archs ERROR_VARIABLE _archs OUTPUT_STRIP_TRAILING_WHITESPACE)
string(STRIP "${_archs}" _archs)
if(NOT _rc EQUAL 0 OR NOT _archs STREQUAL "arm64")
  _fail("the executable ${_exe}'s architectures are '${_archs}', expected exactly arm64")
endif()

# The .ipa.
execute_process(COMMAND "${UNZIP}" -l "${IPA}" RESULT_VARIABLE _rc OUTPUT_VARIABLE _list
  ERROR_VARIABLE _list)
string(REPLACE "\r\n" "\n" _list "${_list}")
string(FIND "${_list}" " Payload/${_t}.app/${_exe}\n" _at)
if(NOT _rc EQUAL 0 OR _at EQUAL -1)
  _fail("${IPA} does not list Payload/${_t}.app/${_exe}:\n${_list}")
endif()

if(DEFINED ASSET AND NOT "${ASSET}" STREQUAL "")
  string(FIND "${_list}" " Payload/${_t}.app/${ASSET}\n" _at)
  if(_at EQUAL -1)
    _fail("${IPA} does not list Payload/${_t}.app/${ASSET}")
  endif()
endif()

if(_failures)
  list(LENGTH _failures _n)
  list(JOIN _failures "\n  " _text)
  message(FATAL_ERROR "check_archive: ${_n} check(s) failed:\n  ${_text}")
endif()
message(STATUS "check_archive: passed (${_t}: ${BUNDLE_ID} ${VERSION} (${BUILD}), ICON=${ICON})")
