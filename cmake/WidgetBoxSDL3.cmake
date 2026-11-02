# SDL3 for widgetbox::sdl3. Sets WB_SDL3_TARGET.
#
# First match wins:
#   1. WIDGETBOX_SDL3_TARGET: that existing target, nothing fetched.
#   2. A SDL3::SDL3 target the consumer already defined before add_subdirectory(WidgetBox).
#   3. find_package(SDL3 3.2.0 CONFIG): REQUIRED with WIDGETBOX_USE_SYSTEM_DEPS, QUIET otherwise.
#   4. The pinned release tarball (version, URL and hash in WidgetBoxSDL3Pin.cmake), via
#      FetchContent (name widgetbox_sdl3, so FETCHCONTENT_SOURCE_DIR_WIDGETBOX_SDL3 points it at
#      a local copy for offline builds), built static and position-independent. With
#      WIDGETBOX_INSTALL it is part of the default build and installed by SDL's own rules, and
#      WB_SDL3_FETCHED is ON.
include(FetchContent)
include(WidgetBoxDeps)
include(WidgetBoxSDL3Pin)

set(WIDGETBOX_SDL3_TARGET "" CACHE STRING
  "Existing SDL3 target to link instead of finding or fetching SDL3 (empty: auto)")

set(WB_SDL3_FETCHED OFF)

wb_existing_target(WB_SDL3_TARGET "${WIDGETBOX_SDL3_TARGET}" SDL3::SDL3)
set(_wb_sdl3_source "target ${WB_SDL3_TARGET}")

if(NOT WB_SDL3_TARGET)
  if(WIDGETBOX_USE_SYSTEM_DEPS)
    find_package(SDL3 3.2.0 CONFIG REQUIRED)
  else()
    find_package(SDL3 3.2.0 CONFIG QUIET)
  endif()
  if(TARGET SDL3::SDL3)
    set(WB_SDL3_TARGET SDL3::SDL3)
    set(_wb_sdl3_source "package ${SDL3_VERSION}")
  endif()
endif()

if(NOT WB_SDL3_TARGET)
  block(PROPAGATE WB_SDL3_TARGET WB_SDL3_FETCHED)
    set(SDL_SHARED OFF)
    set(SDL_STATIC ON)
    set(SDL_TEST_LIBRARY OFF)
    set(SDL_TESTS OFF)
    set(SDL_EXAMPLES OFF)
    if(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
      # With GLES on, SDL's offscreen driver gets an EGL GL_CreateContext and every window that
      # names no graphics flag is created SDL_WINDOW_OPENGL, which fails on macOS (no libEGL):
      # "Could not initialize OpenGL / GLES library". WidgetBox renders through SDL_GPU; Cocoa
      # keeps CGL. iOS has CMAKE_SYSTEM_NAME iOS, so it is untouched.
      set(SDL_OPENGLES OFF)
    endif()
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    # Installing needs SDL3 in the default build and installed next to WidgetBox, so it is
    # excluded from the build only when nothing is installed.
    if(WIDGETBOX_INSTALL)
      set(SDL_INSTALL ON)
      set(_wb_exclude "")
    else()
      set(SDL_INSTALL OFF)
      set(_wb_exclude EXCLUDE_FROM_ALL)
    endif()
    FetchContent_Declare(widgetbox_sdl3
      URL "${WB_SDL3_URL}"
      URL_HASH SHA256=${WB_SDL3_SHA256}
      DOWNLOAD_EXTRACT_TIMESTAMP TRUE
      SYSTEM
      ${_wb_exclude})
    FetchContent_MakeAvailable(widgetbox_sdl3)
    set(WB_SDL3_TARGET SDL3::SDL3)
    set(WB_SDL3_FETCHED ON)
  endblock()
  set(_wb_sdl3_source "fetched ${WB_SDL3_VERSION}")
endif()

message(STATUS "WidgetBox: SDL3 from ${_wb_sdl3_source}")
