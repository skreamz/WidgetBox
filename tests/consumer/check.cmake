# cmake -DWIDGETBOX_SOURCE_DIR=... -DBUILD_DIR=... -DGENERATOR=... -DCXX_COMPILER=...
#       [-DHAS_HARFBUZZ=ON] [-DHARFBUZZ_SRC=<dir>] -P check.cmake
# Configures tests/consumer from scratch in BUILD_DIR. Never downloads anything: either the
# consumer has a HarfBuzz target too, or HARFBUZZ_SRC is an already-fetched HarfBuzz source tree.
cmake_minimum_required(VERSION 3.30)
file(REMOVE_RECURSE "${BUILD_DIR}")
set(_args -S "${CMAKE_CURRENT_LIST_DIR}" -B "${BUILD_DIR}" -G "${GENERATOR}"
  "-DWIDGETBOX_SOURCE_DIR=${WIDGETBOX_SOURCE_DIR}"
  -DWIDGETBOX_BACKEND_SDL3=OFF
  "-DFETCHCONTENT_FULLY_DISCONNECTED=ON")
if(NOT GENERATOR MATCHES "Visual Studio|Xcode")  # these pick their own compiler
  list(APPEND _args "-DCMAKE_CXX_COMPILER=${CXX_COMPILER}")
endif()
if(HAS_HARFBUZZ)
  list(APPEND _args -DWB_CONSUMER_HAS_HARFBUZZ=ON)
else()
  list(APPEND _args "-DFETCHCONTENT_SOURCE_DIR_WIDGETBOX_HARFBUZZ_SRC=${HARFBUZZ_SRC}")
endif()
# The configure output is printed only on failure.
execute_process(COMMAND "${CMAKE_COMMAND}" ${_args} RESULT_VARIABLE _rc
  OUTPUT_VARIABLE _out ERROR_VARIABLE _err)
file(REMOVE_RECURSE "${BUILD_DIR}")
if(NOT _rc EQUAL 0)
  message(FATAL_ERROR "consumer configure failed: ${_rc}\n${_out}${_err}")
endif()
