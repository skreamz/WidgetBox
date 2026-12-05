# Checks a release .apk and .aab that a wb_add_app generated Gradle project built (the
# android-store job, tools/ci/run.cmake):
#
#   cmake -DAPK=<app.apk> -DAAB=<app.aab> -DSDK=<Android SDK> -DPACKAGE=<application id>
#         -DVERSION_CODE=<n> -DVERSION_NAME=<x.y.z> -DLABEL=<label> [-DCERT_CN=<cn>]
#         -DABIS=<abi,abi,...> -DICON=ON|OFF [-DASSET=<relative path>] [-DBUILD_TOOLS=36.0.0]
#         -P tools/android/check_package.cmake
#
# ABIS is separated by ',' or ';'. The tools are SDK/build-tools/BUILD_TOOLS's apksigner and
# aapt2, the JDK's jarsigner (JAVA_HOME's, else PATH's) and unzip.
# - apksigner verify --print-certs: the APK verifies, and with CERT_CN its signer's DN holds
#   CN=<CERT_CN> (so never the debug key's CN=Android Debug).
# - jarsigner -verify: the AAB reports "jar verified".
# - aapt2 dump badging: the package name, versionCode, versionName, application-label, minimum SDK
#   26, target SDK 36 and native-code with each ABI; with ICON, application-icon- lines.
# - aapt2 dump resources: mipmap/ic_launcher, and mipmap/ic_launcher_foreground in the 5 densities
#   (mdpi to xxxhdpi; ic_launcher itself is the anydpi adaptive icon, as minSdk is 26).
# - unzip -l: the AAB holds base/manifest/AndroidManifest.xml and base/lib/<abi>/lib<main>.so for
#   each ABI, <main> being the APK's wb_main_library string (the app target's name).
# - with ASSET (a wb_add_app ASSETS file): the APK lists assets/<ASSET> and the AAB
#   base/assets/<ASSET>.
cmake_minimum_required(VERSION 3.30)

foreach(_var IN ITEMS APK AAB SDK PACKAGE VERSION_CODE VERSION_NAME LABEL ABIS)
  if(NOT DEFINED ${_var} OR "${${_var}}" STREQUAL "")
    message(FATAL_ERROR "check_package: -D${_var}= is missing (see the top of ${CMAKE_CURRENT_LIST_FILE})")
  endif()
endforeach()
foreach(_file IN ITEMS "${APK}" "${AAB}")
  if(NOT EXISTS "${_file}")
    message(FATAL_ERROR "check_package: ${_file} does not exist")
  endif()
endforeach()
if(NOT BUILD_TOOLS)
  set(BUILD_TOOLS 36.0.0)
endif()
string(REPLACE "," ";" ABIS "${ABIS}")

set(_bt "${SDK}/build-tools/${BUILD_TOOLS}")
find_program(_apksigner NAMES apksigner apksigner.bat HINTS "${_bt}" NO_DEFAULT_PATH)
find_program(_aapt2 NAMES aapt2 HINTS "${_bt}" NO_DEFAULT_PATH)
if(NOT _apksigner OR NOT _aapt2)
  message(FATAL_ERROR "check_package: no apksigner or aapt2 in ${_bt}")
endif()
set(_jdk_hints "")
if(NOT "$ENV{JAVA_HOME}" STREQUAL "")
  set(_jdk_hints HINTS "$ENV{JAVA_HOME}/bin")
endif()
find_program(_jarsigner NAMES jarsigner ${_jdk_hints})
find_program(_unzip NAMES unzip)
if(NOT _jarsigner OR NOT _unzip)
  message(FATAL_ERROR "check_package: jarsigner (JDK) or unzip not found")
endif()

set(_failures "")
function(fail)
  string(JOIN "" _msg ${ARGN})
  set(_failures "${_failures}${_msg}\n" PARENT_SCOPE)
endfunction()

# Runs a tool; <out> gets stdout and stderr. A non-zero exit is a failure.
function(run out)
  execute_process(COMMAND ${ARGN} RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _err)
  if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "check_package: failed (${_rc}): ${ARGN}\n${_out}${_err}")
  endif()
  set(${out} "${_out}${_err}" PARENT_SCOPE)
endfunction()

# Fails unless <text> (named <what>) holds the literal <want>.
function(expect_in what text want)
  string(FIND "${text}" "${want}" _at)
  if(_at EQUAL -1)
    set(_failures "${_failures}${what} lacks '${want}'\n" PARENT_SCOPE)
  endif()
endfunction()

# 1. The APK's signature.
run(_certs "${_apksigner}" verify --verbose --print-certs "${APK}")
expect_in("apksigner verify" "${_certs}" "Verifies")
if(CERT_CN)
  if(NOT _certs MATCHES "certificate DN: [^\n]*CN=${CERT_CN}(,|\n)")
    fail("apksigner: the signer's DN does not hold CN=${CERT_CN}")
  endif()
  if(_certs MATCHES "CN=Android Debug")
    fail("apksigner: the APK is signed with the debug key (CN=Android Debug)")
  endif()
else()
  # No expected CN (a caller-supplied keystore): show whose key signed it.
  if(_certs MATCHES "certificate DN: ([^\n]*)")
    message(STATUS "check_package: ${APK} signer DN: ${CMAKE_MATCH_1}")
  else()
    fail("apksigner: no signer certificate DN in its output")
  endif()
endif()

# 2. The AAB's signature.
run(_jar "${_jarsigner}" -verify "${AAB}")
expect_in("jarsigner -verify" "${_jar}" "jar verified")

# 3. The manifest values.
run(_badging "${_aapt2}" dump badging "${APK}")
expect_in("aapt2 dump badging" "${_badging}"
  "package: name='${PACKAGE}' versionCode='${VERSION_CODE}' versionName='${VERSION_NAME}'")
expect_in("aapt2 dump badging" "${_badging}" "application-label:'${LABEL}'")
expect_in("aapt2 dump badging" "${_badging}" "targetSdkVersion:'36'")
# aapt2 36 prints minSdkVersion:, older ones sdkVersion:.
if(NOT _badging MATCHES "(^|\n)(sdkVersion|minSdkVersion):'26'")
  fail("aapt2 dump badging lacks sdkVersion:'26' (or minSdkVersion:'26')")
endif()
if(NOT _badging MATCHES "\nnative-code:([^\n]*)")
  fail("aapt2 dump badging has no native-code line")
endif()
set(_native "${CMAKE_MATCH_1}")
foreach(_abi IN LISTS ABIS)
  expect_in("native-code" "${_native}" "'${_abi}'")
endforeach()
if(ICON)
  expect_in("aapt2 dump badging" "${_badging}" "application-icon-")
endif()

# 4. The launcher icon resources.
run(_res "${_aapt2}" dump resources "${APK}")
if(ICON)
  expect_in("aapt2 dump resources" "${_res}" " mipmap/ic_launcher\n")
  string(FIND "${_res}" " mipmap/ic_launcher_foreground\n" _at)
  if(_at EQUAL -1)
    fail("aapt2 dump resources lacks mipmap/ic_launcher_foreground")
  else()
    # The entry's configs run to the next resource line.
    string(SUBSTRING "${_res}" ${_at} -1 _fg)
    string(REGEX REPLACE "^ mipmap/ic_launcher_foreground\n((      [^\n]*\n)*).*" "\\1" _fg "${_fg}")
    foreach(_density IN ITEMS mdpi hdpi xhdpi xxhdpi xxxhdpi)
      if(NOT _fg MATCHES "\\(${_density}\\) \\(file\\)")
        fail("mipmap/ic_launcher_foreground has no ${_density} config:\n${_fg}")
      endif()
    endforeach()
  endif()
endif()

# 5. The AAB's contents.
if(NOT _res MATCHES "string/wb_main_library\n *\\(\\) \"([^\"]+)\"")
  message(FATAL_ERROR "check_package: no wb_main_library string in ${APK}")
endif()
set(_main "${CMAKE_MATCH_1}")
run(_list "${_unzip}" -l "${AAB}")
expect_in("unzip -l ${AAB}" "${_list}" " base/manifest/AndroidManifest.xml\n")
foreach(_abi IN LISTS ABIS)
  expect_in("unzip -l ${AAB}" "${_list}" " base/lib/${_abi}/lib${_main}.so\n")
endforeach()

if(ASSET)
  run(_apk_list "${_unzip}" -l "${APK}")
  expect_in("unzip -l ${APK}" "${_apk_list}" " assets/${ASSET}\n")
  expect_in("unzip -l ${AAB}" "${_list}" " base/assets/${ASSET}\n")
endif()

if(_failures)
  message(FATAL_ERROR "check_package: ${APK} / ${AAB}:\n${_failures}")
endif()
message(STATUS "check_package: ${APK} and ${AAB} passed (${PACKAGE} ${VERSION_NAME} "
  "(${VERSION_CODE}), lib${_main}.so for ${ABIS})")
