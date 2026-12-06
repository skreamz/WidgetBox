# The undocumented-entry gate. Compares Doxygen's warning log with the checked-in baseline.
#
#   cmake -DLOG=<doxygen-warnings.txt> -DBASELINE=<undocumented.txt> [-DUPDATE=ON]
#     -P check_undocumented.cmake
#
# Every "<path>:<line>: warning: ... is not documented." entry becomes a key: the text after
# "warning: ", without the path and line, so moving code or building on another machine changes
# nothing. A line that does not start with "<path>:<line>: warning:" continues the previous warning
# (Doxygen wraps some). Without UPDATE the script fails on a key missing from the baseline ("new
# undocumented:"), on a baseline key missing from the log ("stale baseline:"), and on any other
# warning ("other warning:"). With UPDATE=ON it writes the log's sorted, unique keys to BASELINE.
cmake_minimum_required(VERSION 3.28)

foreach(_var LOG BASELINE)
  if(NOT DEFINED ${_var})
    message(FATAL_ERROR "check_undocumented.cmake: -D${_var}=<file> is required")
  endif()
endforeach()
if(NOT EXISTS "${LOG}")
  message(FATAL_ERROR "check_undocumented.cmake: the warning log ${LOG} does not exist")
endif()

# List-safe text: ';' and brackets inside warnings (operator[], templates) would split or merge
# list elements, so they travel as placeholders and are restored on output.
function(_wb_protect var)
  string(REPLACE ";" "<WB_SEMI>" _t "${${var}}")
  string(REPLACE "[" "<WB_LB>" _t "${_t}")
  string(REPLACE "]" "<WB_RB>" _t "${_t}")
  set(${var} "${_t}" PARENT_SCOPE)
endfunction()
function(_wb_restore var)
  string(REPLACE "<WB_SEMI>" ";" _t "${${var}}")
  string(REPLACE "<WB_LB>" "[" _t "${_t}")
  string(REPLACE "<WB_RB>" "]" _t "${_t}")
  set(${var} "${_t}" PARENT_SCOPE)
endfunction()

file(READ "${LOG}" _log)
string(REPLACE "\r" "" _log "${_log}")
_wb_protect(_log)
string(REGEX MATCHALL "[^\n]+" _lines "${_log}")

# Join wrapped warnings: a line without the prefix continues the previous one.
set(_warnings "")
set(_current "")
foreach(_line IN LISTS _lines)
  string(STRIP "${_line}" _line)
  if(_line STREQUAL "")
    continue()
  endif()
  if(_line MATCHES "^.+:[0-9]+: (warning|error): (.*)$")
    if(NOT _current STREQUAL "")
      list(APPEND _warnings "${_current}")
    endif()
    set(_current "${CMAKE_MATCH_2}")
  elseif(_current STREQUAL "")
    set(_current "${_line}")
  else()
    string(APPEND _current " ${_line}")
  endif()
endforeach()
if(NOT _current STREQUAL "")
  list(APPEND _warnings "${_current}")
endif()

set(_keys "")
set(_other "")
foreach(_w IN LISTS _warnings)
  if(_w MATCHES " is not documented\\.$")
    list(APPEND _keys "${_w}")
  else()
    list(APPEND _other "${_w}")
  endif()
endforeach()
list(SORT _keys)
list(REMOVE_DUPLICATES _keys)

if(UPDATE)
  # The baseline is LF on every platform. file(WRITE) opens the file in text mode, so on Windows it
  # turns each \n into \r\n. file(CONFIGURE ... NEWLINE_STYLE UNIX) opens the file binary and writes
  # a fixed "\n", so use it. The content is the single bracket-argument token @_text@ (nothing for
  # CMake to expand); @ONLY and the one-pass substitution keep any @ or $ in a key literal.
  # Each line gets one newline appended, so join the keys without a trailing one.
  set(_text "")
  set(_sep "")
  foreach(_k IN LISTS _keys)
    string(APPEND _text "${_sep}${_k}")
    set(_sep "\n")
  endforeach()
  _wb_restore(_text)
  if(_text STREQUAL "")
    file(WRITE "${BASELINE}" "")
  else()
    file(CONFIGURE OUTPUT "${BASELINE}" CONTENT [=[@_text@]=] @ONLY NEWLINE_STYLE UNIX)
  endif()
  list(LENGTH _keys _n)
  message(STATUS "Wrote ${_n} undocumented entries to ${BASELINE}")
  return()
endif()

if(NOT EXISTS "${BASELINE}")
  message(FATAL_ERROR "check_undocumented.cmake: the baseline ${BASELINE} does not exist "
    "(build widgetbox_docs_baseline to create it)")
endif()
file(READ "${BASELINE}" _base_text)
string(REPLACE "\r" "" _base_text "${_base_text}")
_wb_protect(_base_text)
string(REGEX MATCHALL "[^\n]+" _baseline "${_base_text}")
list(SORT _baseline)
list(REMOVE_DUPLICATES _baseline)

set(_failed FALSE)
set(_report "")
foreach(_k IN LISTS _keys)
  if(NOT _k IN_LIST _baseline)
    string(APPEND _report "new undocumented: ${_k}\n")
    set(_failed TRUE)
  endif()
endforeach()
foreach(_k IN LISTS _baseline)
  if(NOT _k IN_LIST _keys)
    string(APPEND _report "stale baseline: ${_k}\n")
    set(_failed TRUE)
  endif()
endforeach()
foreach(_w IN LISTS _other)
  string(APPEND _report "other warning: ${_w}\n")
  set(_failed TRUE)
endforeach()

if(_failed)
  _wb_restore(_report)
  message(NOTICE "${_report}")
  message(FATAL_ERROR "The undocumented-entry gate failed. Document the new entries; for a "
    "deliberate change build widgetbox_docs_baseline and commit docs/undocumented.txt.")
endif()
list(LENGTH _keys _n)
message(STATUS "Undocumented-entry gate: ${_n} baseline entries, no changes")
