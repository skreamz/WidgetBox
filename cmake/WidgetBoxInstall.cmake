# Install rules and the WidgetBox CMake package: find_package(WidgetBox CONFIG COMPONENTS ...)
# with the components core, native, text, sdl3, code, vulkan and app_vulkan as widgetbox::core,
# widgetbox::native, widgetbox::text, widgetbox::sdl3, widgetbox::code, widgetbox::vulkan and
# widgetbox::app_vulkan.
# Included at the end of the root CMakeLists.txt when WIDGETBOX_INSTALL is ON.
#
# A dependency can be exported only if the installed package can provide it again:
#   - fetched FreeType and HarfBuzz are installed as internal archives in lib/widgetbox/
#     (widgetbox::wb_freetype, widgetbox::wb_harfbuzz), so they never clash with system copies;
#   - a fetched SDL3 is installed by SDL's own rules (SDL_INSTALL ON in WidgetBoxSDL3.cmake);
#   - an imported package target is found again by WidgetBoxConfig.cmake;
#   - the Vulkan headers (fetched or not) are named Vulkan::Headers in the export
#     ($<INSTALL_INTERFACE:Vulkan::Headers>, src/vulkan/CMakeLists.txt), and WidgetBoxConfig.cmake
#     finds the consumer's own.
# A component whose dependency is neither (a plain target the consumer defined before
# add_subdirectory) is not installed, and a status line says why.
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

set(_wb_cmake_dir "${CMAKE_INSTALL_LIBDIR}/cmake/WidgetBox")
set(_wb_doc_dir "${CMAKE_INSTALL_DATADIR}/doc/WidgetBox")

# <out> is TRUE when <target> (or the target it aliases) is an imported target.
function(wb_is_imported out target)
  set(${out} FALSE PARENT_SCOPE)
  if(NOT TARGET "${target}")
    return()
  endif()
  get_target_property(_wb_aliased "${target}" ALIASED_TARGET)
  if(_wb_aliased)
    set(target "${_wb_aliased}")
  endif()
  get_target_property(_wb_imported "${target}" IMPORTED)
  if(_wb_imported)
    set(${out} TRUE PARENT_SCOPE)
  endif()
endfunction()

set(WB_INSTALLED_COMPONENTS core)
set(WB_TEXT_DEPS "")
set(WB_HARFBUZZ_KIND "")
set(WB_HARFBUZZ_RASTER_PKGCONFIG OFF)
set(_wb_install_targets widgetbox_core)

# text: FreeType and HarfBuzz both fetched, or both imported packages the config finds again.
if(TARGET widgetbox_text)
  wb_is_imported(_wb_ft_imported "${WB_FREETYPE_TARGET}")
  wb_is_imported(_wb_hb_imported "${WB_HARFBUZZ_TARGET}")
  # Every reason is reported, joined by " and ".
  set(_wb_skip "")
  macro(_wb_add_skip)
    string(JOIN "" _wb_reason ${ARGN})
    if(_wb_skip)
      string(APPEND _wb_skip " and ")
    endif()
    string(APPEND _wb_skip "${_wb_reason}")
  endmacro()
  if(WB_FREETYPE_FETCHED AND WB_HARFBUZZ_FETCHED)
    set(WB_TEXT_DEPS fetched)
  elseif(_wb_ft_imported AND _wb_hb_imported)
    set(WB_TEXT_DEPS system)
    # The installed config recreates these names with find_dependency.
    if(NOT WB_FREETYPE_TARGET STREQUAL "Freetype::Freetype")
      _wb_add_skip("FreeType target ${WB_FREETYPE_TARGET} is not Freetype::Freetype")
    endif()
    if(WB_HARFBUZZ_TARGET STREQUAL "harfbuzz::harfbuzz")
      set(WB_HARFBUZZ_KIND config)
    elseif(WB_HARFBUZZ_TARGET STREQUAL "PkgConfig::wb_hb")
      set(WB_HARFBUZZ_KIND pkgconfig)
    else()
      _wb_add_skip("HarfBuzz target ${WB_HARFBUZZ_TARGET} is not harfbuzz::harfbuzz or PkgConfig::wb_hb")
    endif()
    if(WB_HARFBUZZ_RASTER_TARGET STREQUAL "PkgConfig::wb_hb_raster")
      set(WB_HARFBUZZ_RASTER_PKGCONFIG ON)
    elseif(WB_HARFBUZZ_RASTER_TARGET AND NOT (WB_HARFBUZZ_KIND STREQUAL "config"
           AND WB_HARFBUZZ_RASTER_TARGET STREQUAL "harfbuzz::harfbuzz-raster"))
      # find_dependency(harfbuzz CONFIG) brings that one back.
      _wb_add_skip("HarfBuzz raster target ${WB_HARFBUZZ_RASTER_TARGET} is not PkgConfig::wb_hb_raster or harfbuzz::harfbuzz-raster")
    endif()
    if(_wb_skip)
      string(APPEND _wb_skip ", so the installed package cannot find it again")
    endif()
  elseif((WB_FREETYPE_FETCHED OR _wb_ft_imported) AND (WB_HARFBUZZ_FETCHED OR _wb_hb_imported))
    _wb_add_skip("FreeType (${WB_FREETYPE_TARGET}) and HarfBuzz (${WB_HARFBUZZ_TARGET}) must be both "
                 "fetched or both installed packages")
  else()
    if(NOT (WB_FREETYPE_FETCHED OR _wb_ft_imported))
      _wb_add_skip("FreeType target ${WB_FREETYPE_TARGET} is neither fetched nor an imported package")
    endif()
    if(NOT (WB_HARFBUZZ_FETCHED OR _wb_hb_imported))
      _wb_add_skip("HarfBuzz target ${WB_HARFBUZZ_TARGET} is neither fetched nor an imported package")
    endif()
  endif()

  if(_wb_skip)
    message(STATUS "WidgetBox: not installing text: ${_wb_skip}")
  else()
    list(APPEND WB_INSTALLED_COMPONENTS text)
    list(APPEND _wb_install_targets widgetbox_text)
  endif()

  if(WB_TEXT_DEPS STREQUAL "fetched" AND "text" IN_LIST WB_INSTALLED_COMPONENTS)
    # Link-only internals of widgetbox::text: archives without headers, in their own directory.
    set_target_properties(freetype PROPERTIES EXPORT_NAME wb_freetype)
    set_target_properties(wb_harfbuzz PROPERTIES EXPORT_NAME wb_harfbuzz)
    # FreeType's own INSTALL_INTERFACE names include/freetype2, which is not installed.
    get_target_property(_wb_ft_includes freetype INTERFACE_INCLUDE_DIRECTORIES)
    list(FILTER _wb_ft_includes EXCLUDE REGEX "INSTALL_INTERFACE")
    set_target_properties(freetype PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "${_wb_ft_includes}")
    install(TARGETS freetype wb_harfbuzz EXPORT WidgetBoxTargets
      ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}/widgetbox")
    install(FILES "${PROJECT_SOURCE_DIR}/third_party/harfbuzz/COPYING"
      DESTINATION "${_wb_doc_dir}" RENAME HarfBuzz-COPYING)
    FetchContent_GetProperties(widgetbox_freetype SOURCE_DIR _wb_ft_src)
    install(FILES "${_wb_ft_src}/LICENSE.TXT"
      DESTINATION "${_wb_doc_dir}" RENAME FreeType-LICENSE.TXT)
    install(FILES "${_wb_ft_src}/docs/FTL.TXT"
      DESTINATION "${_wb_doc_dir}" RENAME FreeType-FTL.TXT)
  endif()
endif()

# native: links core and OS libraries only (system frameworks on Apple, advapi32 and user32 on
# Windows), which every consumer has, so it is installed whenever it is built. widgetbox::sdl3
# links it when it is built (wb::App wires it).
if(TARGET widgetbox_native)
  list(APPEND WB_INSTALLED_COMPONENTS native)
  list(APPEND _wb_install_targets widgetbox_native)
endif()

# sdl3: SDL3 fetched (and installed by SDL) or an imported SDL3 package target, and text installed
# whenever it is built, because widgetbox::sdl3 links it publicly.
# The export resolves aliases: a system SDL3::SDL3 is written as the variant it aliases
# (SDL3::SDL3-shared when the package has a shared library), which the consumer must also have.
if(TARGET widgetbox_sdl3)
  wb_is_imported(_wb_sdl3_imported "${WB_SDL3_TARGET}")
  if(TARGET widgetbox_text AND NOT "text" IN_LIST WB_INSTALLED_COMPONENTS)
    message(STATUS "WidgetBox: not installing sdl3: it links widgetbox::text, which is not installed")
  elseif(NOT (WB_SDL3_FETCHED OR _wb_sdl3_imported))
    message(STATUS "WidgetBox: not installing sdl3: SDL3 target ${WB_SDL3_TARGET} is neither fetched "
                   "nor an imported package")
  elseif(NOT WB_SDL3_FETCHED AND NOT WB_SDL3_TARGET MATCHES "^SDL3::")
    message(STATUS "WidgetBox: not installing sdl3: SDL3 target ${WB_SDL3_TARGET} is not an SDL3:: "
                   "target, so the installed package cannot find it again")
  else()
    list(APPEND WB_INSTALLED_COMPONENTS sdl3)
    list(APPEND _wb_install_targets widgetbox_sdl3)
  endif()
endif()

# code: links core, plus text (for the embedded code font) when text is built, so it is installed
# only when text is installed whenever text is built. WB_CODE_LINKS_TEXT tells the config to find
# text's dependencies for a code consumer.
set(WB_CODE_LINKS_TEXT OFF)
# WB_CODE_LINKS_THREADS: code built with its LSP client links Threads::Threads.
set(WB_CODE_LINKS_THREADS OFF)
if(TARGET widgetbox_code)
  if(TARGET widgetbox_text AND NOT "text" IN_LIST WB_INSTALLED_COMPONENTS)
    message(STATUS "WidgetBox: not installing code: it links widgetbox::text, which is not installed")
  else()
    list(APPEND WB_INSTALLED_COMPONENTS code)
    list(APPEND _wb_install_targets widgetbox_code)
    if(TARGET widgetbox_text)
      set(WB_CODE_LINKS_TEXT ON)
    endif()
    if(WIDGETBOX_CODE_LSP)
      set(WB_CODE_LINKS_THREADS ON)
    endif()
  endif()
endif()

# vulkan: links core and the Vulkan headers only, which the installed package finds again, so it is
# installed whenever it is built, unless this build has its own Vulkan::Headers target (the
# consumer's add_subdirectory of Vulkan-Headers): the export's Vulkan::Headers would name it.
if(TARGET widgetbox_vulkan)
  wb_is_imported(_wb_vk_imported Vulkan::Headers)
  if(TARGET Vulkan::Headers AND NOT _wb_vk_imported)
    message(STATUS "WidgetBox: not installing vulkan: Vulkan::Headers is a target of this build, not an "
                   "imported package, so the installed package cannot name the consumer's own")
  else()
    list(APPEND WB_INSTALLED_COMPONENTS vulkan)
    list(APPEND _wb_install_targets widgetbox_vulkan)
  endif()
endif()

# app_vulkan: links sdl3 and vulkan, so it is installed whenever both are.
if(TARGET widgetbox_app_vulkan)
  set(_wb_missing sdl3 vulkan)
  list(REMOVE_ITEM _wb_missing ${WB_INSTALLED_COMPONENTS})
  if(_wb_missing)
    list(JOIN _wb_missing " and " _wb_missing)
    message(STATUS "WidgetBox: not installing app_vulkan: it needs ${_wb_missing}, which is not installed")
  else()
    list(APPEND WB_INSTALLED_COMPONENTS app_vulkan)
    list(APPEND _wb_install_targets widgetbox_app_vulkan)
  endif()
endif()

install(TARGETS ${_wb_install_targets} EXPORT WidgetBoxTargets
  ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}")
# The code, vulkan and app_vulkan modules' headers go only with their libraries (-DWIDGETBOX_CODE=OFF,
# code skipped above, -DWIDGETBOX_BACKEND_VULKAN=OFF), so a consumer never includes
# <widgetbox/code.hpp> or <widgetbox/vulkan.hpp> only to fail at link time.
set(_wb_header_excludes "")
if(NOT "code" IN_LIST WB_INSTALLED_COMPONENTS)
  list(APPEND _wb_header_excludes PATTERN "code" EXCLUDE PATTERN "code.hpp" EXCLUDE)
endif()
if(NOT "vulkan" IN_LIST WB_INSTALLED_COMPONENTS)
  list(APPEND _wb_header_excludes PATTERN "vulkan.hpp" EXCLUDE)
endif()
if(NOT "app_vulkan" IN_LIST WB_INSTALLED_COMPONENTS)
  list(APPEND _wb_header_excludes PATTERN "app_vulkan.hpp" EXCLUDE)
endif()
if(NOT "native" IN_LIST WB_INSTALLED_COMPONENTS)
  list(APPEND _wb_header_excludes PATTERN "native.hpp" EXCLUDE)
endif()
# The whole tree, so include/widgetbox/shaders/custom_effect.glsl (the custom-shader ABI, 3c)
# installs with the headers: an application compiles its effect shaders against it.
install(DIRECTORY "${PROJECT_SOURCE_DIR}/include/widgetbox"
  DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}" ${_wb_header_excludes})
install(EXPORT WidgetBoxTargets NAMESPACE widgetbox:: DESTINATION "${_wb_cmake_dir}")

configure_package_config_file("${CMAKE_CURRENT_LIST_DIR}/WidgetBoxConfig.cmake.in"
  "${PROJECT_BINARY_DIR}/WidgetBoxConfig.cmake"
  INSTALL_DESTINATION "${_wb_cmake_dir}")
# 0.x: a minor version may break compatibility.
write_basic_package_version_file("${PROJECT_BINARY_DIR}/WidgetBoxConfigVersion.cmake"
  COMPATIBILITY SameMinorVersion)
install(FILES "${PROJECT_BINARY_DIR}/WidgetBoxConfig.cmake"
  "${PROJECT_BINARY_DIR}/WidgetBoxConfigVersion.cmake"
  DESTINATION "${_wb_cmake_dir}")

# wb_add_app, its packaging helpers and its iOS Info.plist and ExportOptions.plist templates, next
# to each other (see WidgetBoxApp.cmake); the config includes the module when sdl3 is installed.
if("sdl3" IN_LIST WB_INSTALLED_COMPONENTS)
  install(FILES "${PROJECT_SOURCE_DIR}/cmake/WidgetBoxApp.cmake"
    "${PROJECT_SOURCE_DIR}/cmake/WidgetBoxAppPackage.cmake"
    "${PROJECT_SOURCE_DIR}/cmake/WidgetBoxAppIcon.cmake"
    "${PROJECT_SOURCE_DIR}/cmake/WidgetBoxAppIconSource.cmake"
    "${PROJECT_SOURCE_DIR}/platform/ios/Info.plist.in"
    "${PROJECT_SOURCE_DIR}/platform/ios/ExportOptions.plist.in"
    DESTINATION "${_wb_cmake_dir}")
  # Nothing for Android: WidgetBoxAppAndroid.cmake, platform/android/template and
  # tools/android/gradle.cmake are not installed. The generated Gradle project's native build
  # compiles WidgetBox from its sources (an Android build is a source build, docs/guides/mobile.md
  # section 2), so a find_package consumer gets no Android projects or targets.
  # The iOS store targets' script (<app>_xcarchive, <app>_ipa).
  install(FILES "${PROJECT_SOURCE_DIR}/tools/ios/archive.cmake" DESTINATION "${_wb_cmake_dir}/ios")
  # The icon tool's sources: wb_add_app(ICON) builds widgetbox_icon from them at configure time
  # (a nested build on the build machine; see _wb_app_icon_tool). tools/icon/CMakeLists.txt finds
  # its vendored headers (stb_image, stb_image_write and the two nanosvg headers) in third_party/
  # next to it.
  install(DIRECTORY "${PROJECT_SOURCE_DIR}/tools/icon/"
    DESTINATION "${_wb_cmake_dir}/icon"
    FILES_MATCHING PATTERN "CMakeLists.txt" PATTERN "*.cpp" PATTERN "*.hpp")
  install(FILES "${PROJECT_SOURCE_DIR}/third_party/stb/stb_image.h"
    "${PROJECT_SOURCE_DIR}/third_party/stb/stb_image_write.h"
    DESTINATION "${_wb_cmake_dir}/icon/third_party/stb")
  install(FILES "${PROJECT_SOURCE_DIR}/third_party/nanosvg/nanosvg.h"
    "${PROJECT_SOURCE_DIR}/third_party/nanosvg/nanosvgrast.h"
    "${PROJECT_SOURCE_DIR}/third_party/nanosvg/LICENSE.txt"
    DESTINATION "${_wb_cmake_dir}/icon/third_party/nanosvg")
endif()

install(FILES "${PROJECT_SOURCE_DIR}/LICENSE" "${PROJECT_SOURCE_DIR}/third_party/inter/OFL.txt"
  DESTINATION "${_wb_doc_dir}")
# JetBrains Mono (SIL OFL 1.1) is compiled into widgetbox::code when it links text.
if(WB_CODE_LINKS_TEXT)
  install(FILES "${PROJECT_SOURCE_DIR}/third_party/jetbrains-mono/OFL.txt"
    DESTINATION "${_wb_doc_dir}" RENAME JetBrainsMono-OFL.txt)
endif()
# nanosvg is compiled into widgetbox::core (zlib licence). stb_image, also compiled in, is used
# under its public-domain alternative and needs no notice. stb_image_write is the same family,
# used under the same alternative: its source is installed with the icon tool's sources (above,
# icon/third_party/stb) and compiled only into the host-only widgetbox_icon, whose binary is not
# installed, so it needs no notice either.
install(FILES "${PROJECT_SOURCE_DIR}/third_party/nanosvg/LICENSE.txt"
  DESTINATION "${_wb_doc_dir}" RENAME nanosvg-LICENSE.txt)
# The tables in src/core/unicode_tables.cpp are made from Unicode's data, whose licence asks for its
# notice with every copy.
install(FILES "${PROJECT_SOURCE_DIR}/third_party/unicode/LICENSE.txt"
  DESTINATION "${_wb_doc_dir}" RENAME Unicode-LICENSE.txt)
