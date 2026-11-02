cmake_minimum_required(VERSION 3.30)
# Fixture test for tools/ci/main_status.cmake (no network): runs it once per fixture in
# tests/tools/ci_status/ with -DRUNS_JSON -DJOBS_JSON -DHEAD and asserts exit code and output.
#   -DSCRIPT=<main_status.cmake> -DFIXTURES=<ci_status dir>
set(_head "0ad1d525b56c8c349fce86c739427544589f1b5e")
set(_failed FALSE)

# check(<fixture> <expected exit> [-DRUN=..] -- <required substring>... )
function(check fixture expect)
  cmake_parse_arguments(PARSE_ARGV 2 A "" "" "ARGS;CONTAINS")
  execute_process(COMMAND "${CMAKE_COMMAND}" -DRUNS_JSON=${FIXTURES}/${fixture}.runs.json
      -DJOBS_JSON=${FIXTURES}/${fixture}.jobs.json -DHEAD=${_head} ${A_ARGS} -P "${SCRIPT}"
    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
  set(all "${out}${err}")
  if(NOT rc EQUAL expect)
    message(SEND_ERROR "${fixture}: exit ${rc}, expected ${expect}\n${all}")
    return()
  endif()
  foreach(s IN LISTS A_CONTAINS)
    string(FIND "${all}" "${s}" pos)
    if(pos EQUAL -1)
      message(SEND_ERROR "${fixture}: output lacks '${s}'\n${all}")
    endif()
  endforeach()
endfunction()

check(green 0 CONTAINS "GREEN" "linux-gcc16: success")
check(red 1 CONTAINS "RED" "linux-gcc16: failure [Build and test]" "linux-clang23: success")
check(pending 2 CONTAINS "PENDING")
check(not_started 3 CONTAINS "NOT STARTED" "billing")
check(stale 4 CONTAINS "STALE")
check(filtered 0 ARGS -DRUN=106 CONTAINS "GREEN (filtered:" "windows-msvc" "skipped (filtered)")
check(nothing_ran 1 ARGS -DRUN=107 CONTAINS "NOTHING RAN")
check(empty_jobs 1 CONTAINS "NOTHING RAN")
check(stale_red 4 CONTAINS "STALE (last run 109" "was RED" "linux-gcc16: failure [Build and test]")
check(cancelled 1 CONTAINS "CANCELLED/SKIPPED" "linux-gcc16 (cancelled)")
check(unfiltered_skipped 1 CONTAINS "CANCELLED/SKIPPED" "linux-gcc16 (skipped)")
