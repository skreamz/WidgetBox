# The Doxygen API reference site (WIDGETBOX_BUILD_DOCS). Tests that need no Doxygen go outside the guard.

if(WIDGETBOX_BUILD_DOCS)
  # Builds the site; the checks below depend on it through the widgetbox_docs_built fixture.
  add_test(NAME widgetbox_docs_build
    COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --target widgetbox_docs)
  set_tests_properties(widgetbox_docs_build PROPERTIES
    FIXTURES_SETUP widgetbox_docs_built LABELS docs RUN_SERIAL TRUE TIMEOUT 600)

  # EXPECT lists the pages the site must have (later stages extend it).
  set(_wb_docs_expect classwb_1_1Button.html classwb_1_1Panel.html namespacewb_1_1sdl3.html
    namespacewb_1_1vulkan.html namespacewb_1_1code.html)
  add_test(NAME widgetbox_docs_site
    COMMAND ${CMAKE_COMMAND} -DHTML=${CMAKE_BINARY_DIR}/docs/html "-DEXPECT=${_wb_docs_expect}"
      -P ${CMAKE_CURRENT_SOURCE_DIR}/check_site.cmake)
  set_tests_properties(widgetbox_docs_site PROPERTIES
    FIXTURES_REQUIRED widgetbox_docs_built LABELS docs)

  # Every relative link on the site resolves: guide and README links included.
  add_test(NAME widgetbox_docs_links
    COMMAND ${CMAKE_COMMAND} -DHTML=${CMAKE_BINARY_DIR}/docs/html -P ${CMAKE_CURRENT_SOURCE_DIR}/check_links.cmake)
  set_tests_properties(widgetbox_docs_links PROPERTIES
    FIXTURES_REQUIRED widgetbox_docs_built LABELS docs)

  # The gate must be able to see an undocumented class (HIDE_UNDOC_CLASSES = YES would hide it).
  add_test(NAME widgetbox_docs_gate_sees_undocumented_class
    COMMAND ${CMAKE_COMMAND} -DDOXYGEN=${DOXYGEN_EXECUTABLE} -DDOXYFILE=${CMAKE_BINARY_DIR}/docs/Doxyfile
      -DFIXTURE=${CMAKE_CURRENT_SOURCE_DIR}/fixture/undocumented_class.hpp
      -DWORK=${CMAKE_CURRENT_BINARY_DIR}/gate_fixture -P ${CMAKE_CURRENT_SOURCE_DIR}/check_gate_sees_class.cmake)
  set_tests_properties(widgetbox_docs_gate_sees_undocumented_class PROPERTIES
    FIXTURES_REQUIRED widgetbox_docs_built LABELS docs)
endif()

# The undocumented-entry gate (cmake/docs/check_undocumented.cmake), on hand-written logs; no
# Doxygen needed, so these run in every configuration. Each RED case must fail naming the offence.
set(_wb_gate ${PROJECT_SOURCE_DIR}/cmake/docs/check_undocumented.cmake)
set(_wb_undoc ${CMAKE_CURRENT_SOURCE_DIR}/undoc)
function(_wb_gate_test name log baseline)
  add_test(NAME widgetbox_docs_gate_${name}
    COMMAND ${CMAKE_COMMAND} -DLOG=${_wb_undoc}/${log} -DBASELINE=${_wb_undoc}/${baseline}
      -P ${_wb_gate})
  set_tests_properties(widgetbox_docs_gate_${name} PROPERTIES LABELS docs)
endfunction()
_wb_gate_test(clean base.log baseline.txt)
_wb_gate_test(moved moved.log baseline.txt)
_wb_gate_test(wrapped wrapped.log baseline.txt)

# WILL_FAIL cannot be combined with PASS_REGULAR_EXPRESSION (the regex alone decides), so the RED
# cases use the regex: the script's own error output must name the offence.
function(_wb_gate_red name log baseline regex)
  add_test(NAME widgetbox_docs_gate_${name}
    COMMAND ${CMAKE_COMMAND} -DLOG=${_wb_undoc}/${log} -DBASELINE=${_wb_undoc}/${baseline}
      -P ${_wb_gate})
  set_tests_properties(widgetbox_docs_gate_${name} PROPERTIES LABELS docs
    PASS_REGULAR_EXPRESSION "${regex}")
endfunction()
_wb_gate_red(new new.log baseline.txt "new undocumented: Compound wb::Button is not documented")
_wb_gate_red(stale stale.log baseline.txt "stale baseline: Member apply")
_wb_gate_red(other other.log baseline.txt "other warning: unable to resolve reference")
_wb_gate_red(wrapped_other wrapped_other.log baseline.txt
  "other warning: The following parameter of wb::Button::Button\\(int a\\) is not documented: parameter 'a'")

# UPDATE writes the log's sorted keys; the result is byte-compared with the expected baseline.
add_test(NAME widgetbox_docs_gate_update
  COMMAND ${CMAKE_COMMAND} -DGATE=${_wb_gate} -DLOG=${_wb_undoc}/wrapped.log
    -DEXPECTED=${_wb_undoc}/update_expected.txt
    -DOUT=${CMAKE_CURRENT_BINARY_DIR}/undoc_updated.txt
    -P ${CMAKE_CURRENT_SOURCE_DIR}/check_undocumented_tests.cmake)
set_tests_properties(widgetbox_docs_gate_update PROPERTIES LABELS docs)

# A key holding @VAR@ and ${VAR} (names the gate itself defines) must come out literally: the
# baseline write is a configure step, which must not substitute into the keys.
add_test(NAME widgetbox_docs_gate_update_literal
  COMMAND ${CMAKE_COMMAND} -DGATE=${_wb_gate} -DLOG=${_wb_undoc}/subst.log
    -DEXPECTED=${_wb_undoc}/subst_expected.txt
    -DOUT=${CMAKE_CURRENT_BINARY_DIR}/undoc_updated_literal.txt
    -P ${CMAKE_CURRENT_SOURCE_DIR}/check_undocumented_tests.cmake)
set_tests_properties(widgetbox_docs_gate_update_literal PROPERTIES LABELS docs)
