# Cross-compiles for 64-bit Windows with MinGW-w64 (the wine job of tools/ci/run.cmake). Programs
# (the build tools) come from the host; libraries, headers and packages only from the MinGW root,
# so the host's Linux .pc files and libraries are never found.
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

set(_wb_mingw x86_64-w64-mingw32)
set(CMAKE_C_COMPILER ${_wb_mingw}-gcc)
set(CMAKE_CXX_COMPILER ${_wb_mingw}-g++)
set(CMAKE_RC_COMPILER ${_wb_mingw}-windres)

set(CMAKE_FIND_ROOT_PATH /usr/${_wb_mingw})
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# Running a built program (doctest_discover_tests runs the test executable after each build): Wine,
# in a private prefix inside the build directory, never the user's ~/.wine, with no debug noise and
# no display (the developer's desktop is never touched). tools/ci/run.cmake runs the tests the same
# way, and sets WINEDLLOVERRIDES in the environment (no Mono or Gecko install, no debugger).
if(NOT DEFINED CMAKE_CROSSCOMPILING_EMULATOR)
  set(CMAKE_CROSSCOMPILING_EMULATOR /usr/bin/env -u DISPLAY -u WAYLAND_DISPLAY
    "WINEPREFIX=${CMAKE_BINARY_DIR}/wineprefix" WINEDEBUG=-all wine)
endif()
