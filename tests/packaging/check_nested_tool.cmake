# cmake -DMODULE_DIR=<cmake/> -DFIXTURE=<nested_tool/> -DWORK=<dir> -DGENERATOR=<name> -P check_nested_tool.cmake
# Configures the fixture as a cross build and checks that _wb_app_icon_tool built a host
# widgetbox_icon that runs. A second configure reuses it.
cmake_minimum_required(VERSION 3.30)
file(REMOVE_RECURSE "${WORK}")
foreach(_pass IN ITEMS first second)
  execute_process(COMMAND "${CMAKE_COMMAND}" -S "${FIXTURE}" -B "${WORK}" -G "${GENERATOR}"
      "-DWB_MODULE_DIR=${MODULE_DIR}" -DWB_TEST_FORCE_NESTED_ICON_TOOL=ON
    RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _err)
  if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "${_pass} configure failed (${_rc}):\n${_out}${_err}")
  endif()
  file(READ "${WORK}/tool_path.txt" _tool)
  if(NOT EXISTS "${_tool}")
    message(FATAL_ERROR "the reported tool '${_tool}' does not exist")
  endif()
  if(_pass STREQUAL "second" AND _out MATCHES "building the host icon tool")
    message(FATAL_ERROR "the second configure built the tool again:\n${_out}")
  endif()
endforeach()
string(FIND "${_tool}" "${WORK}" _at)
if(NOT _at EQUAL 0)
  message(FATAL_ERROR "the tool '${_tool}' is not inside the build directory ${WORK}")
endif()
execute_process(COMMAND "${_tool}" --help RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _err)
if(NOT _rc EQUAL 0 OR NOT _out MATCHES "usage: widgetbox_icon")
  message(FATAL_ERROR "'${_tool} --help' exited ${_rc}:\n${_out}${_err}")
endif()
