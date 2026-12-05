cmake_minimum_required(VERSION 3.30)
# Checks a built Doxygen site (cmake -DHTML=<dir> [-DEXPECT=<semicolon list of files under HTML>] -P):
# the entry page exists, every expected page exists, every top-level page carries the note, no
# page is a "detail" page, no page names a detail:: class, no page comes from docs/guides/ci.md, the
# main page is the README, and the theme's licence ships with the site.
if(NOT HTML OR NOT IS_DIRECTORY "${HTML}")
  message(FATAL_ERROR "check_site: -DHTML=<site directory> is missing or not a directory: '${HTML}'")
endif()

get_filename_component(HTML "${HTML}" ABSOLUTE)

set(_failures "")
macro(_fail msg)
  string(APPEND _failures "  ${msg}\n")
endmacro()

if(NOT EXISTS "${HTML}/index.html")
  _fail("index.html does not exist")
endif()

foreach(_page IN LISTS EXPECT)
  if(NOT EXISTS "${HTML}/${_page}")
    _fail("expected page ${_page} does not exist")
  endif()
endforeach()

file(GLOB _pages RELATIVE "${HTML}" "${HTML}/*.html")
foreach(_page IN LISTS _pages)
  if(_page STREQUAL "doxygen_crawl.html")
    continue()  # a link list for crawlers that Doxygen writes, not a page
  endif()
  file(READ "${HTML}/${_page}" _text)
  if(NOT _text MATCHES "<(b|strong)>MADE WITH CLAUDE</(b|strong)>")
    _fail("${_page} lacks the <b>MADE WITH CLAUDE</b> note")
  endif()
  # A detail:: class is bold in hierarchy lists and Friends sections.
  # The one exception: Checkbox and Radio derive from the undocumented wb::detail::Toggle, so the
  # class hierarchy lists it as a bare, unlinked row with no description (hiding undocumented
  # classes would also hide them from the undocumented-entry gate). Nothing else may name detail::.
  string(REPLACE "<b>wb::detail::Toggle</b></td><td class=\"desc\"></td>" "" _scan "${_text}")
  if(_scan MATCHES "<b>(wb::([A-Za-z_]+::)*)?detail::")
    _fail("${_page} names a detail:: class (spec section 4)")
  endif()
endforeach()

file(GLOB_RECURSE _all RELATIVE "${HTML}" "${HTML}/*")
foreach(_file IN LISTS _all)
  if(_file MATCHES "_source\\.html$")
    _fail("${_file}: no raw header listing may be published")
  endif()
  if(_file MATCHES "detail")
    _fail("${_file}: no page may be named *detail*")
  endif()
  if(_file MATCHES "md_docs_2guides_2ci\\.")
    _fail("${_file}: docs/guides/ci.md is a contributor document, not a site page")
  endif()
endforeach()

# doxygen-awesome-css is MIT: its licence must travel with the copied theme files.
if(NOT EXISTS "${HTML}/LICENSE")
  _fail("LICENSE (the doxygen-awesome-css MIT licence) is not in the site")
endif()

if(EXISTS "${HTML}/index.html")
  file(READ "${HTML}/index.html" _index)
  # A phrase only the README has: the project name alone is on every page.
  if(NOT _index MATCHES "retained-mode widget tree")
    _fail("index.html is not the README (no \"retained-mode widget tree\")")
  endif()
endif()

if(_failures)
  message(FATAL_ERROR "site check failed (${HTML}):\n${_failures}")
endif()
list(LENGTH _pages _n)
message(STATUS "site check passed: ${_n} top-level pages")
