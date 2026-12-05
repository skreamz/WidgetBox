cmake_minimum_required(VERSION 3.30)
# Regression guard for the undocumented-entry gate (spec section 6.4): runs Doxygen with the
# generated Doxyfile's settings (cmake -DDOXYGEN=<exe> -DDOXYFILE=<generated Doxyfile>
# -DFIXTURE=<header> -DWORK=<scratch dir> -P) on a fixture holding one undocumented class, and
# fails unless the warning log says so. A setting such as HIDE_UNDOC_CLASSES = YES would silence
# that warning, and the gate would then never see an undocumented class.
foreach(_v DOXYGEN DOXYFILE FIXTURE WORK)
  if(NOT ${_v})
    message(FATAL_ERROR "check_gate_sees_class: -D${_v}= is missing")
  endif()
endforeach()
file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")
file(READ "${DOXYFILE}" _cfg)
# A later assignment overrides an earlier one in a Doxyfile.
string(APPEND _cfg "
INPUT = ${FIXTURE}
USE_MDFILE_AS_MAINPAGE =
EXCLUDE =
OUTPUT_DIRECTORY = ${WORK}
WARN_LOGFILE = ${WORK}/warnings.txt
GENERATE_HTML = NO
GENERATE_XML = NO
")
file(WRITE "${WORK}/Doxyfile" "${_cfg}")
execute_process(COMMAND "${DOXYGEN}" "${WORK}/Doxyfile" RESULT_VARIABLE _rc
  OUTPUT_VARIABLE _out ERROR_VARIABLE _err)
if(NOT _rc EQUAL 0)
  message(FATAL_ERROR "doxygen failed (${_rc}): ${_out}${_err}")
endif()
file(READ "${WORK}/warnings.txt" _log)
if(NOT _log MATCHES "Compound wb::FixtureUndocumentedClass is not documented")
  message(FATAL_ERROR "the gate cannot see an undocumented class: the Doxygen settings hide it "
    "(no 'Compound wb::FixtureUndocumentedClass is not documented' in the warning log):\n${_log}")
endif()
message(STATUS "the warning log reports the undocumented fixture class")
