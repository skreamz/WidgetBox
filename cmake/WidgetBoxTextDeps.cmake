# FreeType and HarfBuzz for widgetbox::text. Sets WB_FREETYPE_TARGET and WB_HARFBUZZ_TARGET.
#
# Each library is resolved on its own, first match wins:
#   1. WIDGETBOX_FREETYPE_TARGET / WIDGETBOX_HARFBUZZ_TARGET: that existing target, nothing fetched.
#   2. A target the consumer already defined before add_subdirectory(WidgetBox):
#      FreeType: freetype, Freetype::Freetype. HarfBuzz: harfbuzz::harfbuzz, harfbuzz.
#   3. WIDGETBOX_USE_SYSTEM_DEPS: the installed package.
#   4. The pinned release tarball, via FetchContent (names widgetbox_freetype and
#      widgetbox_harfbuzz_src, so FETCHCONTENT_SOURCE_DIR_WIDGETBOX_FREETYPE and
#      FETCHCONTENT_SOURCE_DIR_WIDGETBOX_HARFBUZZ_SRC point them at local copies for offline builds).
#
# Also sets WB_FREETYPE_FETCHED and WB_HARFBUZZ_FETCHED (ON when step 4 built that library), which
# WidgetBoxInstall uses to export the fetched libraries as internals.
#
# WB_HARFBUZZ_RASTER says whether COLR glyphs can be drawn: it takes HarfBuzz's raster library, 14.5
# or later, which is part of the fetched build. With another HarfBuzz it is, first match wins, the
# target harfbuzz::harfbuzz-raster or harfbuzz-raster, or pkg-config's harfbuzz-raster
# (WIDGETBOX_USE_SYSTEM_DEPS). WB_HARFBUZZ_RASTER_TARGET is that library's target, empty when there is
# none of its own.
include(FetchContent)
include(WidgetBoxDeps)

set(WIDGETBOX_FREETYPE_TARGET "" CACHE STRING
  "Existing FreeType target to link instead of fetching FreeType (empty: auto)")
set(WIDGETBOX_HARFBUZZ_TARGET "" CACHE STRING
  "Existing HarfBuzz target to link instead of fetching HarfBuzz (empty: auto)")

# Sets <out> to the version in hb-version.h in the include directories of the given targets, or to "".
function(wb_harfbuzz_version out)
  set(${out} "" PARENT_SCOPE)
  foreach(_target IN LISTS ARGN)
    get_target_property(_dirs ${_target} INTERFACE_INCLUDE_DIRECTORIES)
    foreach(_dir IN LISTS _dirs)
      string(REGEX REPLACE "^\\$<BUILD_INTERFACE:(.*)>$" "\\1" _dir "${_dir}")
      foreach(_header "${_dir}/hb-version.h" "${_dir}/harfbuzz/hb-version.h")
        if(EXISTS "${_header}")
          file(STRINGS "${_header}" _line REGEX "define HB_VERSION_STRING")
          if(_line MATCHES "\"([0-9.]+)\"")
            set(${out} "${CMAKE_MATCH_1}" PARENT_SCOPE)
            return()
          endif()
        endif()
      endforeach()
    endforeach()
  endforeach()
endfunction()

set(WB_FREETYPE_FETCHED OFF)
set(WB_HARFBUZZ_FETCHED OFF)
set(WB_HARFBUZZ_RASTER OFF)
set(WB_HARFBUZZ_RASTER_TARGET "")
# Installing needs the fetched libraries in the default build, so they are excluded from it only
# when nothing is installed.
set(_wb_fetch_exclude EXCLUDE_FROM_ALL)
if(WIDGETBOX_INSTALL)
  set(_wb_fetch_exclude "")
endif()

wb_existing_target(WB_FREETYPE_TARGET "${WIDGETBOX_FREETYPE_TARGET}" freetype Freetype::Freetype)
wb_existing_target(WB_HARFBUZZ_TARGET "${WIDGETBOX_HARFBUZZ_TARGET}" harfbuzz::harfbuzz harfbuzz)

if(WIDGETBOX_USE_SYSTEM_DEPS)
  if(NOT WB_FREETYPE_TARGET)
    find_package(Freetype REQUIRED)
    set(WB_FREETYPE_TARGET Freetype::Freetype)
  endif()
  if(NOT WB_HARFBUZZ_TARGET)
    find_package(harfbuzz CONFIG QUIET)
    if(TARGET harfbuzz::harfbuzz)
      set(WB_HARFBUZZ_TARGET harfbuzz::harfbuzz)
    else()
      find_package(PkgConfig REQUIRED)
      pkg_check_modules(wb_hb REQUIRED IMPORTED_TARGET harfbuzz)
      set(WB_HARFBUZZ_TARGET PkgConfig::wb_hb)
    endif()
  endif()
endif()

if(WB_HARFBUZZ_TARGET)
  wb_existing_target(WB_HARFBUZZ_RASTER_TARGET "" harfbuzz::harfbuzz-raster harfbuzz-raster)
  if(WB_HARFBUZZ_RASTER_TARGET)
    # Its headers tell the version; without them color_glyph.cpp checks it.
    wb_harfbuzz_version(_wb_hb_version ${WB_HARFBUZZ_RASTER_TARGET} ${WB_HARFBUZZ_TARGET})
    if(_wb_hb_version AND _wb_hb_version VERSION_LESS 14.5)
      set(WB_HARFBUZZ_RASTER_TARGET "")
    endif()
  endif()
  if(NOT WB_HARFBUZZ_RASTER_TARGET AND WIDGETBOX_USE_SYSTEM_DEPS)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
      pkg_check_modules(wb_hb_raster QUIET IMPORTED_TARGET harfbuzz-raster>=14.5)
    endif()
    # The raster library uses the HarfBuzz of its own release. An app's own target has no version but in
    # its headers.
    wb_harfbuzz_version(_wb_hb_version ${WB_HARFBUZZ_TARGET})
    if(NOT _wb_hb_version AND WB_HARFBUZZ_TARGET STREQUAL "PkgConfig::wb_hb")
      set(_wb_hb_version "${wb_hb_VERSION}")
    elseif(NOT _wb_hb_version)
      set(_wb_hb_version "${harfbuzz_VERSION}")
    endif()
    if(TARGET PkgConfig::wb_hb_raster AND _wb_hb_version AND _wb_hb_version VERSION_EQUAL wb_hb_raster_VERSION)
      set(WB_HARFBUZZ_RASTER_TARGET PkgConfig::wb_hb_raster)
    endif()
  endif()
  if(WB_HARFBUZZ_RASTER_TARGET)
    set(WB_HARFBUZZ_RASTER ON)
  else()
    message(STATUS "WidgetBox: no HarfBuzz raster library 14.5 or later of the release of ${WB_HARFBUZZ_TARGET}: "
                   "COLR colour glyphs are not drawn")
  endif()
endif()

if(NOT WB_FREETYPE_TARGET)
  if(WB_HARFBUZZ_TARGET)
    message(STATUS "WidgetBox: reusing HarfBuzz (${WB_HARFBUZZ_TARGET}) but fetching FreeType; if that HarfBuzz links "
                   "its own FreeType, set WIDGETBOX_FREETYPE_TARGET to it to avoid two copies")
  endif()
  block(PROPAGATE WB_FREETYPE_TARGET WB_FREETYPE_FETCHED)
    set(FT_DISABLE_ZLIB ON)
    set(FT_DISABLE_BZIP2 ON)
    set(FT_DISABLE_PNG ON)
    set(FT_DISABLE_HARFBUZZ ON)
    set(FT_DISABLE_BROTLI ON)
    # FreeType installs nothing of its own: WidgetBoxInstall installs only its archive.
    set(SKIP_INSTALL_ALL ON)
    set(BUILD_SHARED_LIBS OFF)
    set(CMAKE_POLICY_VERSION_MINIMUM 3.10)
    FetchContent_Declare(widgetbox_freetype
      URL https://download.savannah.gnu.org/releases/freetype/freetype-2.14.3.tar.xz
          https://downloads.sourceforge.net/project/freetype/freetype2/2.14.3/freetype-2.14.3.tar.xz
      URL_HASH SHA256=36bc4f1cc413335368ee656c42afca65c5a3987e8768cc28cf11ba775e785a5f
      DOWNLOAD_EXTRACT_TIMESTAMP TRUE
      SYSTEM
      ${_wb_fetch_exclude})
    FetchContent_MakeAvailable(widgetbox_freetype)
    # Position-independent like every WidgetBox target, so all of them can go into a shared library.
    set_target_properties(freetype PROPERTIES POSITION_INDEPENDENT_CODE ON)
    set(WB_FREETYPE_TARGET freetype)
    set(WB_FREETYPE_FETCHED ON)
  endblock()
endif()

if(NOT WB_HARFBUZZ_TARGET)
  # SOURCE_SUBDIR names a directory without a CMakeLists.txt: populate only, no add_subdirectory.
  FetchContent_Declare(widgetbox_harfbuzz_src
    URL https://github.com/harfbuzz/harfbuzz/releases/download/14.6.0/harfbuzz-14.6.0.tar.xz
    URL_HASH SHA256=d07a007327277708a2a73ae437887cdbaf282937f6d03ca5467723e9099af586
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR wb-no-cmake)
  FetchContent_MakeAvailable(widgetbox_harfbuzz_src)

  # HarfBuzz's amalgamated source, built without our warning flags and without FreeType glue.
  find_package(Threads REQUIRED)
  # Its raster library, for COLR glyphs, is not part of that source.
  add_library(wb_harfbuzz STATIC "${widgetbox_harfbuzz_src_SOURCE_DIR}/src/harfbuzz.cc"
    "${widgetbox_harfbuzz_src_SOURCE_DIR}/src/hb-raster-draw.cc"
    "${widgetbox_harfbuzz_src_SOURCE_DIR}/src/hb-raster-image.cc"
    "${widgetbox_harfbuzz_src_SOURCE_DIR}/src/hb-raster-paint.cc")
  # Build tree only: the installed wb_harfbuzz is a link-only internal with no headers.
  target_include_directories(wb_harfbuzz SYSTEM PUBLIC
    "$<BUILD_INTERFACE:${widgetbox_harfbuzz_src_SOURCE_DIR}/src>")
  target_link_libraries(wb_harfbuzz PUBLIC Threads::Threads)
  set_target_properties(wb_harfbuzz PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    POSITION_INDEPENDENT_CODE ON)
  # The amalgamated harfbuzz.cc exceeds the default COFF section limit.
  target_compile_options(wb_harfbuzz PRIVATE
    $<$<CXX_COMPILER_ID:MSVC>:/bigobj /utf-8>
    $<$<AND:$<BOOL:${MINGW}>,$<CXX_COMPILER_ID:GNU>>:-Wa,-mbig-obj>)
  set(WB_HARFBUZZ_TARGET wb_harfbuzz)
  set(WB_HARFBUZZ_FETCHED ON)
  set(WB_HARFBUZZ_RASTER ON)
endif()
