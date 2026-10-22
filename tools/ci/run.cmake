# CI job driver: every CI job's exact configure, build and test commands, runnable locally.
#
#   cmake -DJOB=<job> [-DCC=<c>] [-DCXX=<c++>] [-DBUILD_DIR=<dir>] -P tools/ci/run.cmake
#
# JOB is one of default, shaders, lavapipe, tsan, msvc, macos (see .github/workflows/ci.yml for
# which runner uses which). BUILD_DIR defaults to build-ci-<JOB>; a relative BUILD_DIR resolves
# against the repository root. CC/CXX select the compilers for the Ninja jobs. Every command is
# echoed before it runs, and the first non-zero exit stops the job.

cmake_minimum_required(VERSION 3.30)

get_filename_component(_repo "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)

if(NOT JOB)
  message(FATAL_ERROR "usage: cmake -DJOB=<job> [-DCC=<c>] [-DCXX=<c++>] [-DBUILD_DIR=<dir>] -P tools/ci/run.cmake")
endif()
if(NOT BUILD_DIR)
  set(BUILD_DIR "build-ci-${JOB}")
endif()
get_filename_component(BUILD_DIR "${BUILD_DIR}" ABSOLUTE BASE_DIR "${_repo}")

get_filename_component(_cmake_bin_dir "${CMAKE_COMMAND}" DIRECTORY)
find_program(_ctest NAMES ctest HINTS "${_cmake_bin_dir}" NO_DEFAULT_PATH)
if(NOT _ctest)
  find_program(_ctest NAMES ctest REQUIRED)
endif()

# Echoes the command, runs it in the repository root, and stops the job if it fails.
function(wb_ci_run)
  set(_shown "")
  foreach(_arg IN LISTS ARGN)
    if(_arg MATCHES "[ |\"]")
      string(APPEND _shown " \"${_arg}\"")
    else()
      string(APPEND _shown " ${_arg}")
    endif()
  endforeach()
  message(STATUS "+${_shown}")
  execute_process(COMMAND ${ARGN} WORKING_DIRECTORY "${_repo}" RESULT_VARIABLE _rc)
  if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "[ci:${JOB}] command failed (${_rc}):${_shown}")
  endif()
endfunction()

set(_compilers "")
if(CC)
  list(APPEND _compilers "-DCMAKE_C_COMPILER=${CC}")
endif()
if(CXX)
  list(APPEND _compilers "-DCMAKE_CXX_COMPILER=${CXX}")
endif()

set(_release -G Ninja -DCMAKE_BUILD_TYPE=Release)
# --no-tests=error: a label filter that matches nothing fails the job instead of passing it.
set(_ctest_default -LE gpu --output-on-failure --no-tests=error -j 4)

if(JOB STREQUAL "default" OR JOB STREQUAL "macos")
  set(_configure ${_release} ${_compilers})
elseif(JOB STREQUAL "shaders")
  set(_configure ${_release} -DWIDGETBOX_CHECK_SHADERS=ON ${_compilers})
elseif(JOB STREQUAL "lavapipe")
  set(_configure -G Ninja -DCMAKE_BUILD_TYPE=Debug -DWIDGETBOX_USE_SYSTEM_DEPS=ON ${_compilers})
elseif(JOB STREQUAL "tsan")
  set(_configure -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
    -DCMAKE_C_FLAGS=-fsanitize=thread -DCMAKE_CXX_FLAGS=-fsanitize=thread
    -DCMAKE_EXE_LINKER_FLAGS=-fsanitize=thread
    -DWIDGETBOX_BUILD_EXAMPLES=OFF -DWIDGETBOX_INSTALL=OFF ${_compilers})
elseif(JOB STREQUAL "msvc")
  if(CC OR CXX)
    message(FATAL_ERROR "[ci:msvc] CC/CXX are not used by the Visual Studio generator")
  endif()
  set(_configure -G "Visual Studio 18 2026" -A x64)
else()
  message(FATAL_ERROR "unknown JOB '${JOB}' (default, shaders, lavapipe, tsan, msvc, macos)")
endif()

# --no-warn-unused-cli: a system-deps build compiles no C, so CMAKE_C_COMPILER can go unused.
wb_ci_run("${CMAKE_COMMAND}" -S . -B "${BUILD_DIR}" --no-warn-unused-cli ${_configure})

if(JOB STREQUAL "msvc")
  wb_ci_run("${CMAKE_COMMAND}" --build "${BUILD_DIR}" --config Release)
  wb_ci_run("${_ctest}" --test-dir "${BUILD_DIR}" -C Release ${_ctest_default})
elseif(JOB STREQUAL "lavapipe")
  wb_ci_run("${CMAKE_COMMAND}" --build "${BUILD_DIR}")
  wb_ci_run("${CMAKE_COMMAND}" -E env WB_REQUIRE_GPU=1
    "${_ctest}" --test-dir "${BUILD_DIR}" -L gpu --output-on-failure --no-tests=error)
  wb_ci_run("${_ctest}" --test-dir "${BUILD_DIR}" ${_ctest_default})
elseif(JOB STREQUAL "tsan")
  wb_ci_run("${CMAKE_COMMAND}" --build "${BUILD_DIR}")
  wb_ci_run("${CMAKE_COMMAND}" -E env TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1
    "${_ctest}" --test-dir "${BUILD_DIR}" -LE "gpu|consumer" --output-on-failure --no-tests=error -j 4)
else()
  wb_ci_run("${CMAKE_COMMAND}" --build "${BUILD_DIR}")
  wb_ci_run("${_ctest}" --test-dir "${BUILD_DIR}" ${_ctest_default})
endif()

if(JOB STREQUAL "macos")
  # Compile the committed Metal shaders, as SDL_GPU would at runtime. Xcode 26 ships the Metal
  # toolchain as a separate component.
  execute_process(COMMAND xcrun -sdk macosx metal --version
    RESULT_VARIABLE _metal_rc OUTPUT_QUIET ERROR_QUIET)
  if(NOT _metal_rc EQUAL 0)
    wb_ci_run(xcodebuild -downloadComponent MetalToolchain)
  endif()
  file(GLOB _msl RELATIVE "${_repo}" "${_repo}/src/sdl3/shaders/compiled/*.msl")
  if(NOT _msl)
    message(FATAL_ERROR "[ci:macos] no .msl files under src/sdl3/shaders/compiled")
  endif()
  foreach(_s IN LISTS _msl)
    get_filename_component(_name "${_s}" NAME_WLE)
    wb_ci_run(xcrun -sdk macosx metal -x metal -c "${_s}" -o "${BUILD_DIR}/${_name}.air")
  endforeach()
endif()

message(STATUS "[ci:${JOB}] passed")
