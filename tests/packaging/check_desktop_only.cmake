# cmake -DWIDGETBOX_SOURCE=<repo> -DFIXTURE=<desktop_only_mobile/> -DWORK=<dir> -DGENERATOR=<name>
#       [-DCXX_COMPILER=<c++>] -P check_desktop_only.cmake
# wb_add_app(... DESKTOP_ONLY) in a mobile build is a FATAL_ERROR naming the target and the
# platform, raised before any target exists. The fixture is configured with ANDROID set through
# WB_FIXTURE_PRETEND_ANDROID (a real Android configure needs an NDK); the configure must fail and
# say so.
cmake_minimum_required(VERSION 3.30)

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")

set(_args -S "${FIXTURE}" -B "${WORK}/build" -G "${GENERATOR}"
  "-DWIDGETBOX_SOURCE=${WIDGETBOX_SOURCE}" -DWB_FIXTURE_PRETEND_ANDROID=ON
  -DWIDGETBOX_TEXT=OFF -DWIDGETBOX_BACKEND_VULKAN=OFF
  -DWIDGETBOX_BUILD_TESTS=OFF -DWIDGETBOX_BUILD_EXAMPLES=OFF
  -DFETCHCONTENT_FULLY_DISCONNECTED=ON)
if(CXX_COMPILER AND NOT GENERATOR MATCHES "Visual Studio|Xcode")
  list(APPEND _args "-DCMAKE_CXX_COMPILER=${CXX_COMPILER}")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" ${_args}
  RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _err)
set(_log "${_out}${_err}")

if(_rc EQUAL 0)
  message(FATAL_ERROR "a DESKTOP_ONLY app in an Android build configured without an error:\n${_log}")
endif()
set(_want "wb_add_app(desk): DESKTOP_ONLY app in an Android build")
string(FIND "${_log}" "${_want}" _at)
if(_at EQUAL -1)
  message(FATAL_ERROR "the configure failed (${_rc}) but not with '${_want}':\n${_log}")
endif()
message(STATUS "widgetbox_app_desktop_only_mobile: the Android build of a DESKTOP_ONLY app fails as expected")
