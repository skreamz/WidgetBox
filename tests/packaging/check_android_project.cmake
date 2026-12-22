# cmake -DWIDGETBOX_SOURCE=<repo> -DFIXTURE=<consumer/> -DWORK=<dir> -DGENERATOR=<name>
#       [-DCXX_COMPILER=<c++>] -P check_android_project.cmake
# wb_add_app's generated Android Gradle projects (Task 6): the fixture consumer (two apps and a
# DESKTOP_ONLY one) is
# copied to "<WORK>/android project/consumer src" and configured into ".../build", so the source
# dir, the build dir and consumer_one's icon all have a space. It checks the generated files, that
# a signing password in the configure's environment lands nowhere, that a re-configure with a new
# BUILD_NUMBER regenerates versionCode, that the desktop app depends on its desktop icons and its
# store targets on the Android ones, and builds consumer_one's icons. Downloads nothing.
cmake_minimum_required(VERSION 3.30)

set(_root "${WORK}/android project")
set(_src "${_root}/consumer src")
set(_bin "${_root}/build")
set(_sentinel "sentinel-7f3a")
file(REMOVE_RECURSE "${_root}")
file(MAKE_DIRECTORY "${_src}")
file(COPY "${FIXTURE}/" DESTINATION "${_src}")

function(fail)
  string(JOIN "" _msg ${ARGN})
  message(FATAL_ERROR "${_msg}")
endfunction()

# Configures the fixture with the sentinel password in the environment; <out> gets the output.
function(configure out build_number)
  set(_args -S "${_src}" -B "${_bin}" -G "${GENERATOR}"
    "-DWIDGETBOX_SOURCE=${WIDGETBOX_SOURCE}"
    "-DWIDGETBOX_ANDROID_SDK=/nonexistent sdk"
    "-DCONSUMER_BUILD_NUMBER=${build_number}"
    -DWB_FIXTURE_FAKE_SDL3=ON -DWIDGETBOX_TEXT=OFF -DWIDGETBOX_BACKEND_VULKAN=OFF
    -DWIDGETBOX_BUILD_TESTS=OFF -DWIDGETBOX_BUILD_EXAMPLES=OFF
    -DFETCHCONTENT_FULLY_DISCONNECTED=ON)
  if(CXX_COMPILER AND NOT GENERATOR MATCHES "Visual Studio|Xcode")
    list(APPEND _args "-DCMAKE_CXX_COMPILER=${CXX_COMPILER}")
  endif()
  execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env "WB_ANDROID_KEYSTORE_PASSWORD=${_sentinel}"
      "${CMAKE_COMMAND}" ${_args}
    RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _err)
  if(NOT _rc EQUAL 0)
    fail("configure (BUILD_NUMBER ${build_number}) failed (${_rc}):\n${_out}${_err}")
  endif()
  set(${out} "${_out}${_err}" PARENT_SCOPE)
endfunction()

# FATAL_ERROR unless <file> contains each of the literal strings in ARGN.
function(expect_contains file)
  if(NOT EXISTS "${file}")
    fail("${file} was not generated")
  endif()
  file(READ "${file}" _text)
  foreach(_want IN LISTS ARGN)
    string(FIND "${_text}" "${_want}" _at)
    if(_at EQUAL -1)
      fail("${file} lacks '${_want}':\n${_text}")
    endif()
  endforeach()
endfunction()

function(expect_lacks file)
  file(READ "${file}" _text)
  foreach(_bad IN LISTS ARGN)
    string(FIND "${_text}" "${_bad}" _at)
    if(NOT _at EQUAL -1)
      fail("${file} has '${_bad}':\n${_text}")
    endif()
  endforeach()
endfunction()

# FATAL_ERROR unless <file> matches the regex <re>.
function(expect_matches file re)
  file(READ "${file}" _text)
  if(NOT _text MATCHES "${re}")
    fail("${file} does not match '${re}':\n${_text}")
  endif()
endfunction()

configure(_log1 42)

set(_one "${_bin}/wb-android/consumer_one")
set(_two "${_bin}/wb-android/consumer_two")
foreach(_p IN ITEMS "${_one}" "${_two}")
  foreach(_f IN ITEMS settings.gradle build.gradle gradle.properties local.properties
      app/build.gradle app/AndroidManifest.xml app/res/values/wb_app.xml)
    if(NOT EXISTS "${_p}/${_f}")
      fail("${_p}/${_f} was not generated")
    endif()
    # LF on every host (the checks below match "\n"; the files are the same everywhere).
    file(READ "${_p}/${_f}" _text)
    string(FIND "${_text}" "\r" _at)
    if(NOT _at EQUAL -1)
      fail("${_p}/${_f} has CR line endings")
    endif()
  endforeach()
endforeach()

# Two apps, two projects: their own root name, staging dir and outputs.
expect_contains("${_one}/settings.gradle" "rootProject.name = 'consumer_one'" "include ':app'"
  "google()" "mavenCentral()")
expect_contains("${_two}/settings.gradle" "rootProject.name = 'consumer_two'")
expect_contains("${_one}/build.gradle" "'com.android.application' version '9.4.1' apply false")
expect_contains("${_one}/gradle.properties" "org.gradle.jvmargs=-Xmx2048m")
expect_contains("${_one}/local.properties" "sdk.dir=/nonexistent sdk\n" "cmake.dir=")

set(_g1 "${_one}/app/build.gradle")
set(_g2 "${_two}/app/build.gradle")
# consumer_one's explicit BUNDLE_ID and consumer_two's default (consumer_two -> consumertwo), the
# build number and the full version.
expect_matches("${_g1}" "applicationId =? *'org\\.widgetbox\\.consumerone'")
expect_matches("${_g1}" "versionCode =? *42\n")
expect_matches("${_g1}" "versionName =? *'2\\.3\\.4'")
expect_matches("${_g2}" "applicationId =? *'org\\.widgetbox\\.consumertwo'")
expect_matches("${_g2}" "versionCode =? *1\n")
# The native build is the fixture's own top-level CMakeLists.txt, its path (with a space) quoted.
expect_contains("${_g1}" "'${_src}/CMakeLists.txt'" "targets 'consumer_one'"
  "namespace = 'org.widgetbox.app'" "ndkVersion = '30.0.16248370'" "compileSdk = 36"
  "minSdk = 26" "targetSdk = 36" "buildConfig = true" "'.cxx'" "'${_one}/app/AndroidManifest.xml'"
  "'${_one}/app/res'" "WB_ANDROID_KEYSTORE_PASSWORD" "'${_src}/ks.jks'" "'upload'")
expect_contains("${_g2}" "targets 'consumer_two'" "'${_src}/CMakeLists.txt'")
expect_lacks("${_g2}" "ks.jks")

set(_m1 "${_one}/app/AndroidManifest.xml")
set(_m2 "${_two}/app/AndroidManifest.xml")
expect_contains("${_m1}" "android:screenOrientation=\"sensorLandscape\""
  "android:windowSoftInputMode=\"adjustPan\"" "android.permission.INTERNET"
  "android.permission.CAMERA" "android:icon=\"@mipmap/ic_launcher\""
  "android:roundIcon=\"@mipmap/ic_launcher_round\"")
expect_contains("${_m2}" "android:windowSoftInputMode=\"adjustResize\"")
# configChanges: the template's list (density, touchscreen, colorMode and assetsPaths among it),
# then consumer_one's ANDROID_CONFIG_CHANGES names it lacks, in their order (density is listed).
set(_cc "layoutDirection|locale|grammaticalGender|fontScale|fontWeightAdjustment|orientation|uiMode|screenLayout|screenSize|smallestScreenSize|keyboard|keyboardHidden|navigation|density|touchscreen|colorMode|assetsPaths")
expect_contains("${_m1}" "android:configChanges=\"${_cc}|mnc|mcc\"")
expect_contains("${_m2}" "android:configChanges=\"${_cc}\"")
expect_lacks("${_m2}" "android:icon" "android:roundIcon" "screenOrientation" "uses-permission")

set(_s1 "${_one}/app/res/values/wb_app.xml")
set(_s2 "${_two}/app/res/values/wb_app.xml")
# The label is quoted (aapt2 keeps its whitespace runs) and not a format string (aapt2 rejects
# "%d %s" in a formatted one).
expect_contains("${_s1}" "<string name=\"app_name\" formatted=\"false\">\"Tom &amp; Jerry\\'s  %d %s\"</string>"
  "<string name=\"wb_main_library\">consumer_one</string>"
  "<string name=\"wb_orientations\">LandscapeLeft LandscapeRight</string>")
expect_contains("${_s2}" "<string name=\"app_name\" formatted=\"false\">\"consumer_two\"</string>"
  "<string name=\"wb_orientations\"></string>")

# The store targets exist in the build (not built here).
if(GENERATOR STREQUAL "Ninja" OR GENERATOR STREQUAL "Ninja Multi-Config")
  expect_contains("${_bin}/build.ninja" "consumer_one_apk_debug" "consumer_one_apk:"
    "consumer_one_aab" "consumer_two_apk_debug")
  # consumer_desk is DESKTOP_ONLY: it is a desktop target, with no Android targets or project.
  expect_contains("${_bin}/build.ninja" "build consumer_desk:")
  expect_lacks("${_bin}/build.ninja" "consumer_desk_apk_debug" "consumer_desk_apk:"
    "consumer_desk_aab")
endif()
if(EXISTS "${_bin}/wb-android/consumer_desk")
  fail("${_bin}/wb-android/consumer_desk exists: a DESKTOP_ONLY app got an Android project")
endif()

# consumer_two has no BUNDLE_ID: the configure warns about it (and not about consumer_one), and its
# store targets fail when built, naming the missing keyword.
string(REGEX REPLACE "[ \t\r\n]+" " " _log1_flat "${_log1}")
if(NOT _log1_flat MATCHES "wb_add_app\\(consumer_two\\): no BUNDLE_ID, so the app's Android package and iOS bundle id are org\\.widgetbox\\.consumertwo")
  fail("the configure did not warn that consumer_two has no BUNDLE_ID:\n${_log1}")
endif()
if(_log1_flat MATCHES "wb_add_app\\(consumer_one\\): no BUNDLE_ID")
  fail("the configure warned about consumer_one, which has a BUNDLE_ID:\n${_log1}")
endif()
foreach(_target IN ITEMS consumer_two_aab consumer_two_apk)
  execute_process(COMMAND "${CMAKE_COMMAND}" --build "${_bin}" --target ${_target}
    RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _err)
  string(REGEX REPLACE "[ \t\r\n]+" " " _flat "${_out}${_err}")
  if(_rc EQUAL 0)
    fail("${_target} built although consumer_two has no BUNDLE_ID:\n${_out}${_err}")
  elseif(NOT _flat MATCHES "wb_add_app\\(consumer_two\\): ${_target} packages the app for a store, which needs an explicit BUNDLE_ID")
    fail("${_target} failed without naming the missing BUNDLE_ID:\n${_out}${_err}")
  endif()
endforeach()

# Windows: wb_add_app makes GUI-subsystem executables, CONSOLE (consumer_desk) a console one.
# Elsewhere neither sets WIN32_EXECUTABLE.
set(_want_gui "")
if(CMAKE_HOST_WIN32)
  set(_want_gui ON)
endif()
expect_contains("${_bin}/win32_executable.txt" "consumer_one=${_want_gui}\n" "consumer_desk=\n")

# The secret lands nowhere: not in the configure output, not in any file of the tree (the cache
# included). Files over 1 MB are binaries the configure did not write.
function(expect_no_sentinel)
  file(GLOB_RECURSE _files LIST_DIRECTORIES false "${_root}/*")
  foreach(_f IN LISTS _files)
    file(SIZE "${_f}" _size)
    if(_size GREATER 1048576)
      continue()
    endif()
    file(STRINGS "${_f}" _hits REGEX "${_sentinel}")
    if(_hits)
      fail("the signing password from the environment is in ${_f}")
    endif()
  endforeach()
endfunction()
string(FIND "${_log1}" "${_sentinel}" _at)
if(NOT _at EQUAL -1)
  fail("the signing password from the environment is in the configure output:\n${_log1}")
endif()
expect_no_sentinel()

# A re-configure with a new build number regenerates the project.
configure(_log2 43)
string(FIND "${_log2}" "${_sentinel}" _at)
if(NOT _at EQUAL -1)
  fail("the signing password from the environment is in the second configure's output")
endif()
expect_matches("${_g1}" "versionCode =? *43\n")

# The dependency shape (Ninja's command list for a target, which needs no build and no
# regeneration): the desktop app consumer_one runs the icon tool for its desktop set only, and its
# store targets for the Android set.
if(GENERATOR STREQUAL "Ninja")
  file(STRINGS "${_bin}/CMakeCache.txt" _ninja REGEX "^CMAKE_MAKE_PROGRAM:")
  string(REGEX REPLACE "^[^=]*=" "" _ninja "${_ninja}")
  foreach(_case IN ITEMS "consumer_one|desktop|android" "consumer_one_apk_debug|android|desktop")
    string(REPLACE "|" ";" _case "${_case}")
    list(GET _case 0 _target)
    list(GET _case 1 _want)
    list(GET _case 2 _not)
    execute_process(COMMAND "${_ninja}" -C "${_bin}" -t commands ${_target}
      RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _err)
    if(NOT _rc EQUAL 0)
      fail("ninja -t commands ${_target} failed (${_rc}):\n${_out}${_err}")
    endif()
    string(FIND "${_out}" "--set ${_want} " _at)
    if(_at EQUAL -1)
      fail("building ${_target} would not generate the ${_want} icons:\n${_out}")
    endif()
    string(FIND "${_out}" "--set ${_not} " _at)
    if(NOT _at EQUAL -1)
      fail("building ${_target} would generate the ${_not} icons:\n${_out}")
    endif()
  endforeach()
endif()

# consumer_one's icons (the host icon tool only), into the generated res/: consumer_one_icons
# covers every set, consumer_one_icons_android the store targets' one.
execute_process(COMMAND "${CMAKE_COMMAND}" --build "${_bin}" --target consumer_one_icons
  RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _err)
if(NOT _rc EQUAL 0)
  fail("building consumer_one_icons failed (${_rc}):\n${_out}${_err}")
endif()
foreach(_d IN ITEMS mdpi hdpi xhdpi xxhdpi xxxhdpi)
  if(NOT EXISTS "${_one}/app/res/mipmap-${_d}/ic_launcher_foreground.png")
    fail("${_one}/app/res/mipmap-${_d}/ic_launcher_foreground.png was not generated")
  endif()
endforeach()
expect_no_sentinel()

message(STATUS "widgetbox_android_project: both Gradle projects are as expected")
