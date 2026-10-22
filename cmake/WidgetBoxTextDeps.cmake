# FreeType and HarfBuzz for widgetbox::text. Sets WB_FREETYPE_TARGET and WB_HARFBUZZ_TARGET.
include(FetchContent)

option(WIDGETBOX_USE_SYSTEM_DEPS "Use installed FreeType and HarfBuzz instead of fetching them" OFF)

if(WIDGETBOX_USE_SYSTEM_DEPS)
  find_package(Freetype REQUIRED)
  set(WB_FREETYPE_TARGET Freetype::Freetype)
  find_package(harfbuzz CONFIG QUIET)
  if(TARGET harfbuzz::harfbuzz)
    set(WB_HARFBUZZ_TARGET harfbuzz::harfbuzz)
  else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(wb_hb REQUIRED IMPORTED_TARGET harfbuzz)
    set(WB_HARFBUZZ_TARGET PkgConfig::wb_hb)
  endif()
else()
  block(PROPAGATE WB_FREETYPE_TARGET WB_HARFBUZZ_TARGET)
    set(FT_DISABLE_ZLIB ON)
    set(FT_DISABLE_BZIP2 ON)
    set(FT_DISABLE_PNG ON)
    set(FT_DISABLE_HARFBUZZ ON)
    set(FT_DISABLE_BROTLI ON)
    set(SKIP_INSTALL_ALL ON)
    set(BUILD_SHARED_LIBS OFF)
    set(CMAKE_POLICY_VERSION_MINIMUM 3.10)

    FetchContent_Declare(freetype
      GIT_REPOSITORY https://github.com/freetype/freetype.git
      GIT_TAG VER-2-14-3
      GIT_SHALLOW TRUE
      SYSTEM
      EXCLUDE_FROM_ALL)
    # SOURCE_SUBDIR names a directory without a CMakeLists.txt: populate only, no add_subdirectory.
    FetchContent_Declare(harfbuzz
      GIT_REPOSITORY https://github.com/harfbuzz/harfbuzz.git
      GIT_TAG 14.6.0
      GIT_SHALLOW TRUE
      SOURCE_SUBDIR wb-no-cmake)
    FetchContent_MakeAvailable(freetype harfbuzz)

    # HarfBuzz's amalgamated source, built without our warning flags and without FreeType glue.
    find_package(Threads REQUIRED)
    add_library(wb_harfbuzz STATIC "${harfbuzz_SOURCE_DIR}/src/harfbuzz.cc")
    target_include_directories(wb_harfbuzz SYSTEM PUBLIC "${harfbuzz_SOURCE_DIR}/src")
    target_link_libraries(wb_harfbuzz PUBLIC Threads::Threads)
    set_target_properties(wb_harfbuzz PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
      POSITION_INDEPENDENT_CODE ON)
    # The amalgamated harfbuzz.cc exceeds the default COFF section limit.
    target_compile_options(wb_harfbuzz PRIVATE
      $<$<CXX_COMPILER_ID:MSVC>:/bigobj /utf-8>
      $<$<AND:$<BOOL:${MINGW}>,$<CXX_COMPILER_ID:GNU>>:-Wa,-mbig-obj>)

    set(WB_FREETYPE_TARGET freetype)
    set(WB_HARFBUZZ_TARGET wb_harfbuzz)
  endblock()
endif()
