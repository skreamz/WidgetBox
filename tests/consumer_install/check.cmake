# cmake -DBIN=... -DCONFIG=... -DSTAGE=... -DGENERATOR=... -DCXX_COMPILER=... [-DCXX_FLAGS=...]
#       [-DEXE_LINKER_FLAGS=...] -DSOURCE=... -P check.cmake
# Installs the WidgetBox build tree BIN into the prefix STAGE, then builds and runs the
# find_package consumer in SOURCE against it. Never downloads anything.
set(_build "${STAGE}-build")
set(_core_build "${STAGE}-build-core")
file(REMOVE_RECURSE "${STAGE}" "${_build}" "${_core_build}")

function(wb_run what)
  execute_process(COMMAND ${ARGN} RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _err)
  if(NOT _rc EQUAL 0)  # the output is printed only on failure
    message(FATAL_ERROR "${what} failed: ${_rc}\n${_out}${_err}")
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
if(EXE_LINKER_FLAGS)
  list(APPEND _args "-DCMAKE_EXE_LINKER_FLAGS=${EXE_LINKER_FLAGS}")
endif()
# The consumer does not use FETCHCONTENT_FULLY_DISCONNECTED. CMake 4.4 deprecates the old flag.
if(CMAKE_VERSION VERSION_LESS 4.4)
  set(_no_warn_unused --no-warn-unused-cli)
else()
  set(_no_warn_unused -Wno-unused-cli)
endif()
wb_run("consumer configure" "${CMAKE_COMMAND}" ${_args} ${_no_warn_unused})
wb_run("consumer build" "${CMAKE_COMMAND}" --build "${_build}" ${_config_args})

# 3. Run it.
# Script mode has no CMAKE_EXECUTABLE_SUFFIX. Multi-config generators add a ${CONFIG}/ subdir.
function(wb_find_exe out dir name)
  set(_suffix "")
  if(CMAKE_HOST_WIN32)
    set(_suffix .exe)
  endif()
  file(GLOB_RECURSE _found LIST_DIRECTORIES false "${dir}/${name}${_suffix}")
  list(LENGTH _found _n)
  if(NOT _n EQUAL 1)
    message(FATAL_ERROR "expected one ${name} executable under ${dir}, found: ${_found}")
  endif()
  set(${out} "${_found}" PARENT_SCOPE)
endfunction()
wb_find_exe(_exe "${_build}" consumer)
wb_run("consumer run" "${CMAKE_COMMAND}" -E env SDL_VIDEODRIVER=offscreen "${_exe}")
wb_find_exe(_app_exe "${_build}" consumer_app)  # built by the installed wb_add_app
wb_run("consumer_app run" "${CMAKE_COMMAND}" -E env SDL_VIDEODRIVER=offscreen "${_app_exe}")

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
list(LENGTH _targets_file _n)
if(NOT _n EQUAL 1)
  message(FATAL_ERROR "expected one ${STAGE}/lib*/cmake/WidgetBox/WidgetBoxTargets.cmake, found: '${_targets_file}'")
endif()
file(READ "${_targets_file}" _targets)
if(_targets MATCHES "widgetbox::wb_freetype")
  file(GLOB _ft_archive "${STAGE}/lib*/widgetbox/*freetype*")
  if(NOT _ft_archive)
    message(FATAL_ERROR "widgetbox::wb_freetype is exported, but ${STAGE}/lib*/widgetbox/ has no FreeType archive")
  endif()
endif()

# 5b. widgetbox::code is installed whenever it is built (the consumer finds it as an optional
# component, so this is what catches a lost install), with JetBrains Mono's licence when it
# embeds the font (whenever text is built). Its headers are installed exactly when it is: a
# -DWIDGETBOX_CODE=OFF install (the nocode CI job) has no widgetbox/code.hpp or widgetbox/code/.
file(STRINGS "${BIN}/CMakeCache.txt" _code_option REGEX "^WIDGETBOX_CODE:BOOL=")
file(STRINGS "${BIN}/CMakeCache.txt" _text_option REGEX "^WIDGETBOX_TEXT:BOOL=")
if(_code_option MATCHES "=ON$")
  if(NOT _targets MATCHES "widgetbox::code")
    message(FATAL_ERROR "WIDGETBOX_CODE is ON in ${BIN}, but widgetbox::code is not installed")
  endif()
  file(GLOB _mono_licence "${STAGE}/share/doc/WidgetBox/JetBrainsMono-OFL.txt")
  if(_text_option MATCHES "=ON$" AND NOT _mono_licence)
    message(FATAL_ERROR "widgetbox::code embeds JetBrains Mono, but ${STAGE}/share/doc/WidgetBox/JetBrainsMono-OFL.txt is missing")
  endif()
endif()
if(_targets MATCHES "widgetbox::code")
  if(NOT EXISTS "${STAGE}/include/widgetbox/code.hpp" OR NOT EXISTS "${STAGE}/include/widgetbox/code/code_editor.hpp")
    message(FATAL_ERROR "widgetbox::code is installed, but its headers are not in ${STAGE}/include/widgetbox")
  endif()
else()
  if(_targets MATCHES "widgetbox_code" OR EXISTS "${STAGE}/include/widgetbox/code.hpp"
     OR EXISTS "${STAGE}/include/widgetbox/code")
    message(FATAL_ERROR "widgetbox::code is not installed, but ${STAGE} has its target or headers "
                        "(include/widgetbox/code.hpp, include/widgetbox/code/)")
  endif()
endif()

# The test framework is not installed.
if(EXISTS "${STAGE}/include/doctest")
  message(FATAL_ERROR "doctest was installed into ${STAGE}/include/doctest")
endif()

# A core-only consumer needs neither SDL3 nor the text dependencies: they are hidden here, and
# find_package(WidgetBox COMPONENTS core) must still succeed and the consumer must build and run.
# A fetched SDL3 lives in STAGE and is always found (the package needs it, see WidgetBoxConfig).
set(_core_args ${_args})
# _build is a path, not a regex: escape the characters CMake's regex treats as special.
string(REGEX REPLACE "([][+.*?()^$|\\\\])" "\\\\\\1" _build_re "${_build}")
list(TRANSFORM _core_args REPLACE "^${_build_re}$" "${_core_build}")
if(NOT _sdl3_config_dirs)
  list(APPEND _core_args -DCMAKE_DISABLE_FIND_PACKAGE_SDL3=ON)
endif()
wb_run("core-only consumer configure" "${CMAKE_COMMAND}" ${_core_args} ${_no_warn_unused}
  -DWB_CONSUMER_CORE_ONLY=ON -DCMAKE_DISABLE_FIND_PACKAGE_Freetype=ON -DCMAKE_DISABLE_FIND_PACKAGE_harfbuzz=ON
  -DCMAKE_DISABLE_FIND_PACKAGE_PkgConfig=ON -DCMAKE_DISABLE_FIND_PACKAGE_Threads=ON)
wb_run("core-only consumer build" "${CMAKE_COMMAND}" --build "${_core_build}" ${_config_args})
wb_find_exe(_core_exe "${_core_build}" consumer_core)
wb_run("core-only consumer run" "${_core_exe}")
file(REMOVE_RECURSE "${_core_build}")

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
