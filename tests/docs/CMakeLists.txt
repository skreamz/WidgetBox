# The Doxygen API reference site (WIDGETBOX_BUILD_DOCS). Tests that need no Doxygen go outside the guard.

if(WIDGETBOX_BUILD_DOCS)
  # Builds the site; the checks below depend on it through the widgetbox_docs_built fixture.
  add_test(NAME widgetbox_docs_build
    COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --target widgetbox_docs)
  set_tests_properties(widgetbox_docs_build PROPERTIES
    FIXTURES_SETUP widgetbox_docs_built LABELS docs RUN_SERIAL TRUE TIMEOUT 600)

  # EXPECT lists the pages the site must have (later stages extend it).
  add_test(NAME widgetbox_docs_site
    COMMAND ${CMAKE_COMMAND} -DHTML=${CMAKE_BINARY_DIR}/docs/html "-DEXPECT=classwb_1_1Button.html;classwb_1_1Panel.html"
      -P ${CMAKE_CURRENT_SOURCE_DIR}/check_site.cmake)
  set_tests_properties(widgetbox_docs_site PROPERTIES
    FIXTURES_REQUIRED widgetbox_docs_built LABELS docs)
endif()
