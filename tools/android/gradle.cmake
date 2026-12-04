# Runs one Gradle task of a project wb_add_app generated (WidgetBoxAppAndroid.cmake), then copies
# its output into packages/. The targets <app>_apk_debug, <app>_apk and <app>_aab run it:
#
#   cmake -DPROJECT_DIR=<wb-android/app> -DTASK=<assembleDebug|assembleRelease|bundleRelease>
#         -DOUTPUT=<Gradle's output file> -DCOPY_TO=<packages/file> -DGRADLEW=<gradlew>
#         -P tools/android/gradle.cmake
#
# The Gradle wrapper runs as `<GRADLEW> -p <PROJECT_DIR> $ENV{WB_GRADLE_ARGS} <TASK>` (CI sets
# WB_GRADLE_ARGS to --no-daemon). It fails first, with a clear message, when local.properties'
# sdk.dir does not exist or when no Java is found (JAVA_HOME unset and no java on PATH).
# It never prints the environment: the signing passwords reach Gradle through it.
cmake_minimum_required(VERSION 3.30)

foreach(_var IN ITEMS PROJECT_DIR TASK OUTPUT COPY_TO GRADLEW)
  if(NOT DEFINED ${_var} OR "${${_var}}" STREQUAL "")
    message(FATAL_ERROR "usage: cmake -DPROJECT_DIR=<dir> -DTASK=<task> -DOUTPUT=<file> "
                        "-DCOPY_TO=<file> -DGRADLEW=<gradlew> -P gradle.cmake (${_var} is missing)")
  endif()
endforeach()

# sdk.dir, read back from local.properties (Java properties escapes undone).
set(_props "${PROJECT_DIR}/local.properties")
if(NOT EXISTS "${_props}")
  message(FATAL_ERROR "${_props} is missing: re-run the CMake configure that generated ${PROJECT_DIR}")
endif()
file(STRINGS "${_props}" _line REGEX "^sdk\\.dir=")
string(REGEX REPLACE "^sdk\\.dir=" "" _sdk "${_line}")
string(REGEX REPLACE "\\\\(.)" "\\1" _sdk "${_sdk}")
if(_sdk STREQUAL "" OR NOT IS_DIRECTORY "${_sdk}")
  message(FATAL_ERROR "The Android SDK '${_sdk}' (sdk.dir in ${_props}) does not exist. Set the "
                      "CMake cache variable WIDGETBOX_ANDROID_SDK to the SDK and configure again.")
endif()

if("$ENV{JAVA_HOME}" STREQUAL "")
  find_program(_java java)
  if(NOT _java)
    message(FATAL_ERROR "Gradle needs a JDK (17 or later): JAVA_HOME is unset and java is not on PATH.")
  endif()
endif()

if(NOT EXISTS "${GRADLEW}")
  message(FATAL_ERROR "The Gradle wrapper ${GRADLEW} is missing")
endif()

separate_arguments(_extra NATIVE_COMMAND "$ENV{WB_GRADLE_ARGS}")
# A stale output must not be copied when Gradle fails to write a new one.
file(REMOVE "${OUTPUT}")
message(STATUS "Gradle ${TASK} in ${PROJECT_DIR}")
execute_process(COMMAND "${GRADLEW}" -p "${PROJECT_DIR}" ${_extra} ${TASK}
  RESULT_VARIABLE _rc)
if(NOT _rc EQUAL 0)
  message(FATAL_ERROR "Gradle ${TASK} failed (${_rc}) in ${PROJECT_DIR}")
endif()
if(NOT EXISTS "${OUTPUT}")
  message(FATAL_ERROR "Gradle ${TASK} succeeded but wrote no ${OUTPUT}")
endif()
get_filename_component(_dir "${COPY_TO}" DIRECTORY)
file(MAKE_DIRECTORY "${_dir}")
file(COPY_FILE "${OUTPUT}" "${COPY_TO}")
message(STATUS "Wrote ${COPY_TO}")
