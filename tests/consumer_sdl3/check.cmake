# cmake -DWIDGETBOX_SOURCE_DIR=... -DBUILD_DIR=... -DGENERATOR=... -DCXX_COMPILER=...
#       [-DOVERRIDE=ON] [-DVULKAN_HEADERS_SRC=<dir>] -P check.cmake
# Configures tests/consumer_sdl3 from scratch in BUILD_DIR. Never downloads anything.
cmake_minimum_required(VERSION 3.30)
file(REMOVE_RECURSE "${BUILD_DIR}")
set(_args -S "${CMAKE_CURRENT_LIST_DIR}" -B "${BUILD_DIR}" -G "${GENERATOR}"
  "-DWIDGETBOX_SOURCE_DIR=${WIDGETBOX_SOURCE_DIR}"
  -DWIDGETBOX_TEXT=OFF -DWIDGETBOX_BUILD_TESTS=OFF -DWIDGETBOX_BUILD_EXAMPLES=OFF
  "-DFETCHCONTENT_FULLY_DISCONNECTED=ON")
if(NOT GENERATOR MATCHES "Visual Studio|Xcode")  # these pick their own compiler
  list(APPEND _args "-DCMAKE_CXX_COMPILER=${CXX_COMPILER}")
endif()
if(VULKAN_HEADERS_SRC)  # the parent fetched Vulkan-Headers: use that copy, not whatever the host has
  list(APPEND _args "-DFETCHCONTENT_SOURCE_DIR_WIDGETBOX_VULKAN_HEADERS=${VULKAN_HEADERS_SRC}"
    -DCMAKE_DISABLE_FIND_PACKAGE_Vulkan=ON -DCMAKE_DISABLE_FIND_PACKAGE_VulkanHeaders=ON)
endif()
if(OVERRIDE)
  list(APPEND _args -DWB_CONSUMER_OVERRIDE=ON -DWIDGETBOX_SDL3_TARGET=my_sdl)
endif()
if(SHARED)
  list(APPEND _args -DBUILD_SHARED_LIBS=ON -DWB_CONSUMER_EXPECT_STATIC=ON)
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" ${_args} RESULT_VARIABLE _rc
  OUTPUT_VARIABLE _out ERROR_VARIABLE _err)
file(REMOVE_RECURSE "${BUILD_DIR}")
if(NOT _rc EQUAL 0)
  message(FATAL_ERROR "consumer configure failed: ${_rc}\n${_out}${_err}")
endif()
if(SHARED AND NOT "${_out}${_err}" MATCHES "WidgetBox libraries are always static")
  message(FATAL_ERROR "configure did not print the always-static status line\n${_out}${_err}")
endif()
