cmake_minimum_required(VERSION 3.28)
# widgetbox_docs_gate_update: UPDATE=ON writes the sorted keys, and the check then passes on them.
# Inputs: GATE (the script), LOG, EXPECTED (the baseline it must write), OUT (scratch file).
file(REMOVE "${OUT}")
execute_process(COMMAND ${CMAKE_COMMAND} -DLOG=${LOG} -DBASELINE=${OUT} -DUPDATE=ON -P ${GATE}
  RESULT_VARIABLE _rc OUTPUT_VARIABLE _o ERROR_VARIABLE _o)
if(NOT _rc EQUAL 0)
  message(FATAL_ERROR "UPDATE failed (${_rc}): ${_o}")
endif()
execute_process(COMMAND ${CMAKE_COMMAND} -E compare_files "${OUT}" "${EXPECTED}" RESULT_VARIABLE _rc)
if(NOT _rc EQUAL 0)
  file(READ "${OUT}" _got)
  message(FATAL_ERROR "UPDATE wrote a different baseline:\n${_got}")
endif()
execute_process(COMMAND ${CMAKE_COMMAND} -DLOG=${LOG} -DBASELINE=${OUT} -P ${GATE}
  RESULT_VARIABLE _rc OUTPUT_VARIABLE _o ERROR_VARIABLE _o)
if(NOT _rc EQUAL 0)
  message(FATAL_ERROR "the check fails on the baseline UPDATE just wrote: ${_o}")
endif()
