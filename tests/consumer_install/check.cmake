# cmake -DBIN=... -DCONFIG=... -DSTAGE=... -DGENERATOR=... -DCXX_COMPILER=... [-DCXX_FLAGS=...]
#       -DSOURCE=... -P check.cmake
# Installs the WidgetBox build tree BIN into the prefix STAGE, then builds and runs the
# find_package consumer in SOURCE against it. Never downloads anything.
set(_build "${STAGE}-build")
file(REMOVE_RECURSE "${STAGE}" "${_build}")

function(wb_run what)
  execute_process(COMMAND ${ARGN} RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _err)
  message("${_out}${_err}")
  if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "${what} failed: ${_rc}")
  endif()
endfunction()

# Multi-config generators take the configuration at build and install time.
set(_config_args "")
if(CONFIG)
  set(_config_args --config "${CONFIG}")
endif()

# 1. Install.
wb_run("install" "${CMAKE_COMMAND}" --install "${BIN}" --prefix "${STAGE}" ${_config_args})

# 2. Configure and build the consumer against the prefix only.
set(_args -S "${SOURCE}" -B "${_build}" -G "${GENERATOR}"
  "-DCMAKE_PREFIX_PATH=${STAGE}" -DFETCHCONTENT_FULLY_DISCONNECTED=ON
  "-DCMAKE_BUILD_TYPE=${CONFIG}")
if(NOT GENERATOR MATCHES "Visual Studio|Xcode")  # these pick their own compiler
  list(APPEND _args "-DCMAKE_CXX_COMPILER=${CXX_COMPILER}")
endif()
if(CXX_FLAGS)
  list(APPEND _args "-DCMAKE_CXX_FLAGS=${CXX_FLAGS}")
endif()
wb_run("consumer configure" "${CMAKE_COMMAND}" ${_args} --no-warn-unused-cli)
wb_run("consumer build" "${CMAKE_COMMAND}" --build "${_build}" ${_config_args})

# 3. Run it.
# Script mode has no CMAKE_EXECUTABLE_SUFFIX. Multi-config generators add a ${CONFIG}/ subdir.
set(_exe_suffix "")
if(CMAKE_HOST_WIN32)
  set(_exe_suffix .exe)
endif()
file(GLOB_RECURSE _exe LIST_DIRECTORIES false "${_build}/consumer${_exe_suffix}")
list(LENGTH _exe _n)
if(NOT _n EQUAL 1)
  message(FATAL_ERROR "expected one consumer executable under ${_build}, found: ${_exe}")
endif()
wb_run("consumer run" "${CMAKE_COMMAND}" -E env SDL_VIDEODRIVER=offscreen "${_exe}")

# 4. A fetched SDL3 is installed with WidgetBox and resolves from the prefix.
file(GLOB _sdl3_config_dirs LIST_DIRECTORIES true "${STAGE}/lib*/cmake/SDL3")
if(_sdl3_config_dirs)
  file(STRINGS "${_build}/CMakeCache.txt" _sdl3_dir REGEX "^SDL3_DIR:")
  string(REGEX REPLACE "^SDL3_DIR:[A-Z]+=" "" _sdl3_dir "${_sdl3_dir}")
  string(FIND "${_sdl3_dir}" "${STAGE}" _at)
  if(NOT _at EQUAL 0)
    message(FATAL_ERROR "SDL3 is installed in ${STAGE}, but the consumer found it in '${_sdl3_dir}'")
  endif()
endif()

# 5. Fetched FreeType is exported as an internal archive in lib*/widgetbox/, never lib*/.
file(GLOB _targets_file "${STAGE}/lib*/cmake/WidgetBox/WidgetBoxTargets.cmake")
file(READ "${_targets_file}" _targets)
if(_targets MATCHES "widgetbox::wb_freetype")
  file(GLOB _ft_archive "${STAGE}/lib*/widgetbox/*freetype*")
  if(NOT _ft_archive)
    message(FATAL_ERROR "widgetbox::wb_freetype is exported, but ${STAGE}/lib*/widgetbox/ has no FreeType archive")
  endif()
endif()

# The test framework is not installed.
if(EXISTS "${STAGE}/include/doctest")
  message(FATAL_ERROR "doctest was installed into ${STAGE}/include/doctest")
endif()

# 6. A component that does not exist fails find_package with a clear message.
execute_process(COMMAND "${CMAKE_COMMAND}" ${_args} -DWB_CONSUMER_BOGUS=ON
  RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _err)
if(_rc EQUAL 0)
  message(FATAL_ERROR "configuring with COMPONENTS bogus succeeded:\n${_out}${_err}")
endif()
if(NOT "${_out}${_err}" MATCHES "WidgetBox component 'bogus' is not installed")
  message(FATAL_ERROR "COMPONENTS bogus failed without the expected message:\n${_out}${_err}")
endif()

file(REMOVE_RECURSE "${_build}")
