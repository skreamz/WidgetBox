cmake_minimum_required(VERSION 3.30)
# Lint: every .cmake script under tests/ and tools/ is run with -P and must set its policies, so a
# newer or older CMake reads it the same way (CMake 3.31 read IN_LIST as OLD without CMP0057).
#   -DROOT=<source dir>
# The first line that is neither blank nor a comment must be cmake_minimum_required(VERSION 3.n),
# n >= 28 (tools/mobile/fetch_sdl.cmake keeps its deliberate 3.28). Toolchain files are exempt:
# project() reads them inside the project's own policy scope, never -P (tools/ci/mingw-w64.cmake).
if(NOT ROOT OR NOT IS_DIRECTORY "${ROOT}")
  message(FATAL_ERROR "check_script_policies: -DROOT=<source dir> missing or not a directory: '${ROOT}'")
endif()

file(GLOB_RECURSE _scripts "${ROOT}/tests/*.cmake" "${ROOT}/tools/*.cmake")
if(NOT _scripts)
  message(FATAL_ERROR "check_script_policies: no scripts found under ${ROOT}/tests or ${ROOT}/tools")
endif()

set(_offenders "")
list(REMOVE_ITEM _scripts "${ROOT}/tools/ci/mingw-w64.cmake")
foreach(_script IN LISTS _scripts)
  file(STRINGS "${_script}" _lines)
  set(_first "")
  foreach(_line IN LISTS _lines)
    if(_line MATCHES "^[ \t]*$" OR _line MATCHES "^[ \t]*#")
      continue()
    endif()
    set(_first "${_line}")
    break()
  endforeach()
  if(NOT _first MATCHES "^cmake_minimum_required\\(VERSION 3\\.(2[89]|[3-9][0-9])")
    file(RELATIVE_PATH _rel "${ROOT}" "${_script}")
    string(APPEND _offenders "  ${_rel}\n")
  endif()
endforeach()

if(_offenders)
  message(FATAL_ERROR "check_script_policies: scripts that do not start with cmake_minimum_required(VERSION 3.<n>), n >= 28:\n${_offenders}")
endif()
