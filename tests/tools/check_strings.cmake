cmake_minimum_required(VERSION 3.30)
# Lint: no text that a user reads or hears is written into the sources. Such a text belongs in the
# table of src/core/strings.cpp, where an app can translate it (Context::setStrings).
#   -DROOT=<source dir> -DALLOW=<allow list>
# Looks at the string literals in src/core, src/code, src/sdl3 and src/native. One that reads like a
# text (a letter and a blank, or a capital followed by a small letter) must be in the allow list.
# Not looked at: strings.cpp itself, comments, preprocessor lines, and statements that throw, assert
# or log, which speak to developers.
#
# The allow list has one entry per line, "<kind> | <file> | <what> | <reason>", and '#' comments:
#   text  the literal <what>, as it stands in the source
#   match literals that the regular expression <what> matches as a whole
#   line  literals on a line of code where the regular expression <what> matches somewhere
#   file  every literal of the file (<what> is '-')
# <file> is relative to src, or '*' for every file. An entry that allows nothing fails too, so the list
# never holds more than it needs.
#
# A text of one small word ("busy") is not found here: the marked language tests catch those
# (tests/core/test_marked_language.cpp).
foreach(_need IN ITEMS ROOT ALLOW)
  if(NOT DEFINED ${_need} OR NOT EXISTS "${${_need}}")
    message(FATAL_ERROR "check_strings: -D${_need}=<path> missing or not there: '${${_need}}'")
  endif()
endforeach()

# A text as a list of its lines, in `out`. What a CMake list or regex would trip over is replaced:
# ';', '[', ']' and '\' by a control character each. A line starts with a blank, so none is empty.
string(ASCII 1 _semicolon)
string(ASCII 2 _open)
string(ASCII 3 _close)
string(ASCII 4 _slash)
function(read_lines path out)
  file(READ "${path}" _text)
  string(REPLACE "\r" "" _text "${_text}")
  string(REPLACE "\\" "${_slash}" _text "${_text}")
  string(REPLACE ";" "${_semicolon}" _text "${_text}")
  string(REPLACE "[" "${_open}" _text "${_text}")
  string(REPLACE "]" "${_close}" _text "${_text}")
  string(REPLACE "\n" "; " _text "${_text}")
  set(${out} " ${_text}" PARENT_SCOPE)
endfunction()
# The other way.
function(as_written text out)
  string(REPLACE "${_slash}" "\\" text "${text}")
  string(REPLACE "${_semicolon}" ";" text "${text}")
  string(REPLACE "${_open}" "[" text "${text}")
  string(REPLACE "${_close}" "]" text "${text}")
  set(${out} "${text}" PARENT_SCOPE)
endfunction()

set(_problems "")
read_lines("${ALLOW}" _lines)
set(_entries 0)
set(_number 0)
foreach(_line IN LISTS _lines)
  math(EXPR _number "${_number} + 1")
  string(STRIP "${_line}" _line)
  if(_line STREQUAL "" OR _line MATCHES "^#")
    continue()
  endif()
  if(NOT _line MATCHES "^(text|match|line|file) +\\| +([^ ]+) +\\| (.+) \\| +([^| ].*)$")
    as_written("${_line}" _shown)
    string(APPEND _problems "  allow list, line ${_number}: expected '<kind> | <file> | <what> | <reason>': ${_shown}\n")
    continue()
  endif()
  set(_kind_${_entries} "${CMAKE_MATCH_1}")
  set(_file_${_entries} "${CMAKE_MATCH_2}")
  set(_what_${_entries} "${CMAKE_MATCH_3}")
  set(_line_${_entries} "${_number}")
  set(_used_${_entries} FALSE)
  if(NOT _kind_${_entries} STREQUAL "text")
    as_written("${_what_${_entries}}" _what_${_entries})  # a regex keeps its brackets and slashes
  endif()
  math(EXPR _entries "${_entries} + 1")
endforeach()
if(_entries EQUAL 0)
  message(FATAL_ERROR "check_strings: the allow list is empty:\n${_problems}")
endif()
math(EXPR _last "${_entries} - 1")

set(_sources "")
foreach(_dir IN ITEMS core code sdl3 native)
  file(GLOB _found "${ROOT}/src/${_dir}/*.cpp" "${ROOT}/src/${_dir}/*.hpp" "${ROOT}/src/${_dir}/*.mm")
  list(APPEND _sources ${_found})
endforeach()
list(REMOVE_ITEM _sources "${ROOT}/src/core/strings.cpp")
list(SORT _sources)
if(NOT _sources)
  message(FATAL_ERROR "check_strings: no sources under ${ROOT}/src")
endif()

# A string literal, a comment to the end of the line, or a character literal (which may hold a '"').
set(_token "\"([^\"${_slash}]|${_slash}.)*\"|//.*|'(${_slash}[^']*|[^'${_slash}])'")
set(_developers "(^|[^A-Za-z_])(throw|assert|static_assert|fprintf|logError|logThemeDiagnostic|SDL_Log[A-Za-z]*|__android_log_print|NSLog)([^A-Za-z_]|$)")
foreach(_source IN LISTS _sources)
  file(RELATIVE_PATH _name "${ROOT}/src" "${_source}")
  set(_mine "")
  foreach(_i RANGE ${_last})
    if(_file_${_i} STREQUAL "*" OR _file_${_i} STREQUAL _name)
      list(APPEND _mine ${_i})
    endif()
  endforeach()
  read_lines("${_source}" _lines)
  set(_number 0)
  set(_skip FALSE)  # inside a statement for developers
  foreach(_line IN LISTS _lines)
    math(EXPR _number "${_number} + 1")
    if(NOT _skip AND NOT _line MATCHES "\"")
      # The usual line. A throw or log may begin here and go on below.
      if(NOT _line MATCHES "${_developers}" OR _line MATCHES "^ *//")
        continue()
      endif()
    endif()
    if(_line MATCHES "^ *(#|//)")
      continue()
    endif()
    string(REGEX MATCHALL "${_token}" _tokens "${_line}")
    string(REGEX REPLACE "${_token}" "" _code "${_line}")
    if(_code MATCHES "${_developers}")
      set(_skip TRUE)
    endif()
    if(_skip)
      if(_code MATCHES "${_semicolon}")
        set(_skip FALSE)
      endif()
      continue()
    endif()
    foreach(_literal IN LISTS _tokens)
      if(NOT _literal MATCHES "^\"(.*)\"$")
        continue()
      endif()
      set(_literal "${CMAKE_MATCH_1}")
      # An escape such as \n is no letter.
      string(REGEX REPLACE "${_slash}[a-z]" "" _plain "${_literal}")
      if(NOT _plain MATCHES "[A-Za-z].* | .*[A-Za-z]|[A-Z][a-z]")
        continue()
      endif()
      as_written("${_literal}" _shown)
      as_written("${_line}" _shown_line)
      set(_allowed FALSE)
      foreach(_i IN LISTS _mine)
        if((_kind_${_i} STREQUAL "file")
            OR (_kind_${_i} STREQUAL "text" AND _what_${_i} STREQUAL _literal)
            OR (_kind_${_i} STREQUAL "match" AND _shown MATCHES "^(${_what_${_i}})$")
            OR (_kind_${_i} STREQUAL "line" AND _shown_line MATCHES "${_what_${_i}}"))
          set(_allowed TRUE)
          set(_used_${_i} TRUE)
          break()
        endif()
      endforeach()
      if(NOT _allowed)
        string(APPEND _problems "  src/${_name}:${_number}: \"${_shown}\"\n")
      endif()
    endforeach()
  endforeach()
endforeach()

foreach(_i RANGE ${_last})
  if(NOT _used_${_i})
    as_written("${_what_${_i}}" _shown)
    string(APPEND _problems "  allow list, line ${_line_${_i}}: allows nothing, take it out: ${_kind_${_i}} | ${_file_${_i}} | ${_shown}\n")
  endif()
endforeach()

if(_problems)
  message(FATAL_ERROR "check_strings: texts that Strings does not know. Give each an id in "
    "include/widgetbox/strings.hpp and a row in src/core/strings.cpp, or, when no user ever reads or "
    "hears it, a line with the reason in ${ALLOW}:\n${_problems}")
endif()
