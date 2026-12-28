# cmake -DWIDGETBOX_SOURCE_DIR=... -DBUILD_DIR=... -DGENERATOR=... -DCXX_COMPILER=...
#       [-DHAS_HARFBUZZ=ON] [-DRASTER_VERSION=<version>] [-DSYSTEM_RASTER_VERSION=<version>]
#       [-DHARFBUZZ_SRC=<dir>] [-DVULKAN_HEADERS_SRC=<dir>] -P check.cmake
# Configures tests/consumer from scratch in BUILD_DIR. Never downloads anything: either the
# consumer has a HarfBuzz target too (RASTER_VERSION: a package of that version with its raster library;
# with SYSTEM_RASTER_VERSION also WIDGETBOX_USE_SYSTEM_DEPS and a pkg-config raster library of that one),
# or HARFBUZZ_SRC is an already-fetched HarfBuzz source tree.
cmake_minimum_required(VERSION 3.30)
file(REMOVE_RECURSE "${BUILD_DIR}")
set(_args -S "${CMAKE_CURRENT_LIST_DIR}" -B "${BUILD_DIR}" -G "${GENERATOR}"
  "-DWIDGETBOX_SOURCE_DIR=${WIDGETBOX_SOURCE_DIR}"
  -DWIDGETBOX_BACKEND_SDL3=OFF
  "-DFETCHCONTENT_FULLY_DISCONNECTED=ON")
if(NOT GENERATOR MATCHES "Visual Studio|Xcode")  # these pick their own compiler
  list(APPEND _args "-DCMAKE_CXX_COMPILER=${CXX_COMPILER}")
endif()
if(VULKAN_HEADERS_SRC)  # the parent fetched Vulkan-Headers: use that copy, not whatever the host has
  list(APPEND _args "-DFETCHCONTENT_SOURCE_DIR_WIDGETBOX_VULKAN_HEADERS=${VULKAN_HEADERS_SRC}"
    -DCMAKE_DISABLE_FIND_PACKAGE_Vulkan=ON -DCMAKE_DISABLE_FIND_PACKAGE_VulkanHeaders=ON)
endif()
if(RASTER_VERSION)
  list(APPEND _args "-DWB_CONSUMER_RASTER_VERSION=${RASTER_VERSION}" -DWIDGETBOX_INSTALL=ON)
  if(SYSTEM_RASTER_VERSION)
    list(APPEND _args "-DWB_CONSUMER_SYSTEM_RASTER_VERSION=${SYSTEM_RASTER_VERSION}" -DWIDGETBOX_USE_SYSTEM_DEPS=ON
      -DWIDGETBOX_BACKEND_VULKAN=OFF)
  endif()
elseif(HAS_HARFBUZZ)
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
