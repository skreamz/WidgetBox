# cmake -DWIDGETBOX_SOURCE_DIR=... -DBUILD_DIR=... -DGENERATOR=... -DCXX_COMPILER=...
#       [-DOVERRIDE=ON] -P check.cmake
# Configures tests/consumer_sdl3 from scratch in BUILD_DIR. Never downloads anything.
file(REMOVE_RECURSE "${BUILD_DIR}")
set(_args -S "${CMAKE_CURRENT_LIST_DIR}" -B "${BUILD_DIR}" -G "${GENERATOR}"
  "-DWIDGETBOX_SOURCE_DIR=${WIDGETBOX_SOURCE_DIR}"
  -DWIDGETBOX_TEXT=OFF -DWIDGETBOX_BUILD_TESTS=OFF -DWIDGETBOX_BUILD_EXAMPLES=OFF
  "-DFETCHCONTENT_FULLY_DISCONNECTED=ON")
if(NOT GENERATOR MATCHES "Visual Studio|Xcode")  # these pick their own compiler
  list(APPEND _args "-DCMAKE_CXX_COMPILER=${CXX_COMPILER}")
endif()
if(OVERRIDE)
  list(APPEND _args -DWB_CONSUMER_OVERRIDE=ON -DWIDGETBOX_SDL3_TARGET=my_sdl)
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" ${_args} RESULT_VARIABLE _rc)
file(REMOVE_RECURSE "${BUILD_DIR}")
if(NOT _rc EQUAL 0)
  message(FATAL_ERROR "consumer configure failed: ${_rc}")
endif()
