# The API reference site: target widgetbox_docs runs Doxygen over include/widgetbox, README.md, the
# guides (docs/guides) and the group and namespace pages (docs/api.dox), and writes
# ${CMAKE_BINARY_DIR}/docs/html, with the warnings in ${CMAKE_BINARY_DIR}/docs/doxygen-warnings.txt.
# Doxygen parses the headers on its own, so no backend dependency is fetched; the only fetch is the
# pinned doxygen-awesome-css theme.
include(FetchContent)

find_package(Doxygen 1.10 QUIET)
if(NOT DOXYGEN_FOUND)
  if(DOXYGEN_VERSION)
    set(_wb_doxygen_found "${DOXYGEN_VERSION}")
  else()
    set(_wb_doxygen_found "none")
  endif()
  message(FATAL_ERROR
    "WIDGETBOX_BUILD_DOCS needs Doxygen 1.10 or newer (found: ${_wb_doxygen_found}). Install it, "
    "or point DOXYGEN_EXECUTABLE at one.")
endif()

# doxygen-awesome-css v2.5.0 (published 2026-09-12). Names the fetch widgetbox_doxygen_awesome, so
# FETCHCONTENT_SOURCE_DIR_WIDGETBOX_DOXYGEN_AWESOME points it at a local copy for offline builds.
FetchContent_Declare(widgetbox_doxygen_awesome
  URL https://github.com/jothepro/doxygen-awesome-css/archive/refs/tags/v2.5.0.tar.gz
  URL_HASH SHA256=959b6e9369a0f5c7c0a9beba34b18a02bc5e788e68f6733975908f133a784dd5
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(widgetbox_doxygen_awesome)

set(WB_DOCS_AWESOME_DIR "${widgetbox_doxygen_awesome_SOURCE_DIR}")
set(WB_DOCS_SOURCE_DIR "${PROJECT_SOURCE_DIR}")
set(WB_DOCS_OUTPUT_DIR "${CMAKE_BINARY_DIR}/docs")
set(WB_DOCS_WARN_LOG "${WB_DOCS_OUTPUT_DIR}/doxygen-warnings.txt")
set(WB_DOCS_INPUT "${PROJECT_SOURCE_DIR}/README.md ${PROJECT_SOURCE_DIR}/docs/guides ${PROJECT_SOURCE_DIR}/docs/api.dox ${PROJECT_SOURCE_DIR}/include/widgetbox")

file(MAKE_DIRECTORY "${WB_DOCS_OUTPUT_DIR}")
configure_file("${PROJECT_SOURCE_DIR}/docs/Doxyfile.in" "${WB_DOCS_OUTPUT_DIR}/Doxyfile" @ONLY)

file(GLOB_RECURSE _wb_docs_headers CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/include/widgetbox/*.hpp")
file(GLOB _wb_docs_guides CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/docs/guides/*.md")
add_custom_target(widgetbox_docs
  COMMAND ${CMAKE_COMMAND} -E remove_directory "${WB_DOCS_OUTPUT_DIR}/html"
  COMMAND ${CMAKE_COMMAND} -E remove -f "${WB_DOCS_WARN_LOG}"
  COMMAND ${DOXYGEN_EXECUTABLE} "${WB_DOCS_OUTPUT_DIR}/Doxyfile"
  WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
  DEPENDS "${PROJECT_SOURCE_DIR}/docs/Doxyfile.in" "${PROJECT_SOURCE_DIR}/docs/header.html"
    "${PROJECT_SOURCE_DIR}/docs/DoxygenLayout.xml" "${PROJECT_SOURCE_DIR}/docs/api.dox"
    "${PROJECT_SOURCE_DIR}/README.md" ${_wb_docs_guides} ${_wb_docs_headers}
  COMMENT "Generating the API reference (Doxygen ${DOXYGEN_VERSION})"
  VERBATIM)

# The undocumented-entry gate (cmake/docs/check_undocumented.cmake): the log's undocumented entries
# must equal docs/undocumented.txt, and any other warning fails. widgetbox_docs_baseline rewrites
# the baseline for a deliberate change; commit the result.
set(WB_DOCS_BASELINE "${PROJECT_SOURCE_DIR}/docs/undocumented.txt")
add_custom_target(widgetbox_docs_check
  COMMAND ${CMAKE_COMMAND} -DLOG=${WB_DOCS_WARN_LOG} -DBASELINE=${WB_DOCS_BASELINE}
    -P "${PROJECT_SOURCE_DIR}/cmake/docs/check_undocumented.cmake"
  DEPENDS widgetbox_docs
  COMMENT "Checking the undocumented entries against docs/undocumented.txt"
  VERBATIM)
add_custom_target(widgetbox_docs_baseline
  COMMAND ${CMAKE_COMMAND} -DLOG=${WB_DOCS_WARN_LOG} -DBASELINE=${WB_DOCS_BASELINE} -DUPDATE=ON
    -P "${PROJECT_SOURCE_DIR}/cmake/docs/check_undocumented.cmake"
  DEPENDS widgetbox_docs
  COMMENT "Rewriting docs/undocumented.txt from the Doxygen warnings"
  VERBATIM)
