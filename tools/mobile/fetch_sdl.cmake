# Download, verify and extract the pinned SDL3 release tarball (cmake/WidgetBoxSDL3Pin.cmake), so
# the Android build takes SDL's C code (FETCHCONTENT_SOURCE_DIR_WIDGETBOX_SDL3) and its Java glue
# (android-project/app/src/main/java) from one download.
#
#   cmake -DDEST=<dir> -P tools/mobile/fetch_sdl.cmake
#
# Produces DEST/SDL3-<sha256>.tar.gz (named by the pinned hash, so a pin bump downloads the new
# tarball; the tarballs of earlier pins are removed) and the version-free DEST/SDL3/ (the tarball's
# top directory, renamed). DEST/.stamp holds the pinned SHA256: a second run with the same pin
# does nothing. A hash mismatch is a fatal error.
cmake_minimum_required(VERSION 3.28)

if(NOT DEFINED DEST OR DEST STREQUAL "")
  message(FATAL_ERROR "usage: cmake -DDEST=<dir> -P tools/mobile/fetch_sdl.cmake")
endif()
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/WidgetBoxSDL3Pin.cmake")
get_filename_component(DEST "${DEST}" ABSOLUTE)

set(_stamp "${DEST}/.stamp")
set(_tarball "${DEST}/SDL3-${WB_SDL3_SHA256}.tar.gz")
set(_tree "${DEST}/SDL3")

if(EXISTS "${_stamp}" AND IS_DIRECTORY "${_tree}")
  file(READ "${_stamp}" _have)
  string(STRIP "${_have}" _have)
  if(_have STREQUAL WB_SDL3_SHA256)
    message(STATUS "SDL ${WB_SDL3_VERSION} in ${_tree} is up to date")
    return()
  endif()
endif()

file(MAKE_DIRECTORY "${DEST}")
file(REMOVE "${_stamp}")

# Reuse a tarball already there when its hash matches; otherwise download (EXPECTED_HASH checks it).
set(_need_download TRUE)
if(EXISTS "${_tarball}")
  file(SHA256 "${_tarball}" _have)
  if(_have STREQUAL WB_SDL3_SHA256)
    set(_need_download FALSE)
  else()
    message(FATAL_ERROR "SDL tarball ${_tarball} has SHA256 ${_have}, expected ${WB_SDL3_SHA256}. "
      "Delete it to download again.")
  endif()
endif()
if(_need_download)
  message(STATUS "Downloading ${WB_SDL3_URL}")
  file(DOWNLOAD "${WB_SDL3_URL}" "${_tarball}.part"
    EXPECTED_HASH SHA256=${WB_SDL3_SHA256}
    STATUS _status TLS_VERIFY ON)
  list(GET _status 0 _code)
  if(NOT _code EQUAL 0)
    file(REMOVE "${_tarball}.part")
    list(GET _status 1 _msg)
    message(FATAL_ERROR "Downloading ${WB_SDL3_URL} failed: ${_msg}")
  endif()
  file(RENAME "${_tarball}.part" "${_tarball}")
endif()

# Extract into a scratch directory, then rename the single top-level directory to DEST/SDL3.
set(_scratch "${DEST}/extract.tmp")
file(REMOVE_RECURSE "${_scratch}" "${_tree}")
file(ARCHIVE_EXTRACT INPUT "${_tarball}" DESTINATION "${_scratch}")
file(GLOB _top LIST_DIRECTORIES true "${_scratch}/*")
list(LENGTH _top _count)
if(NOT _count EQUAL 1 OR NOT IS_DIRECTORY "${_top}")
  message(FATAL_ERROR "SDL tarball ${_tarball}: expected one top-level directory, found: ${_top}")
endif()
file(RENAME "${_top}" "${_tree}")
file(REMOVE_RECURSE "${_scratch}")
if(NOT EXISTS "${_tree}/android-project/app/src/main/java/org/libsdl/app/SDLActivity.java")
  message(FATAL_ERROR "SDL tarball ${_tarball} has no android-project Java glue")
endif()

# Tarballs of earlier pins (and partial downloads of them) are no longer needed.
file(GLOB _stale "${DEST}/SDL3-*.tar.gz" "${DEST}/SDL3-*.tar.gz.part")
list(REMOVE_ITEM _stale "${_tarball}")
if(_stale)
  message(STATUS "Removing earlier SDL tarballs: ${_stale}")
  file(REMOVE ${_stale})
endif()

file(WRITE "${_stamp}" "${WB_SDL3_SHA256}\n")
message(STATUS "SDL ${WB_SDL3_VERSION} extracted to ${_tree}")
