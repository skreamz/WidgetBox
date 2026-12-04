# _wb_android_fetchcontent_arg (cmake/WidgetBoxAppAndroid.cmake), in script mode:
#   cmake -DMODULE=<WidgetBoxAppAndroid.cmake> -P check_android_fetchcontent.cmake
# The generated Gradle project's native configure gets -DFETCHCONTENT_SOURCE_DIR_<NAME>=<root>
# exactly when WidgetBox's root is FetchContent's default <FETCHCONTENT_BASE_DIR>/<name>-src.
cmake_minimum_required(VERSION 3.30)
if(NOT MODULE)
  message(FATAL_ERROR "usage: cmake -DMODULE=<WidgetBoxAppAndroid.cmake> -P check_android_fetchcontent.cmake")
endif()
include("${MODULE}")

function(expect root base expected)
  _wb_android_fetchcontent_arg(_got "${root}" "${base}")
  if(NOT _got STREQUAL expected)
    message(FATAL_ERROR "_wb_android_fetchcontent_arg('${root}', '${base}'):\n"
                        "  got      '${_got}'\n  expected '${expected}'")
  endif()
endfunction()

# The default layout: the name is upper-cased (FetchContent lower-cases it for the directory).
expect("/work/build/_deps/widgetbox-src" "/work/build/_deps"
  "-DFETCHCONTENT_SOURCE_DIR_WIDGETBOX=/work/build/_deps/widgetbox-src")
expect("/work/build/_deps/my_widgets-src" "/work/build/_deps"
  "-DFETCHCONTENT_SOURCE_DIR_MY_WIDGETS=/work/build/_deps/my_widgets-src")
# Trailing slashes and . segments do not matter.
expect("/work/build/_deps/./widgetbox-src/" "/work/build/_deps/"
  "-DFETCHCONTENT_SOURCE_DIR_WIDGETBOX=/work/build/_deps/widgetbox-src")
# A FETCHCONTENT_BASE_DIR with a space.
expect("/my work/the build/_deps/widgetbox-src" "/my work/the build/_deps"
  "-DFETCHCONTENT_SOURCE_DIR_WIDGETBOX=/my work/the build/_deps/widgetbox-src")
# A Windows path (absolute only on a Windows host).
if(CMAKE_HOST_WIN32)
  expect("C:/src/build/_deps/widgetbox-src" "C:/src/build/_deps"
    "-DFETCHCONTENT_SOURCE_DIR_WIDGETBOX=C:/src/build/_deps/widgetbox-src")
endif()

# No match: add_subdirectory or another layout, a nested directory, no -src suffix, no
# FetchContent (empty base), a relative base.
expect("/home/me/WidgetBox" "/work/build/_deps" "")
expect("/work/build/_deps/widgetbox-src/sub" "/work/build/_deps" "")
expect("/work/build/_deps/widgetbox" "/work/build/_deps" "")
expect("/work/build/_deps/-src" "/work/build/_deps" "")
expect("/work/build/_deps/widgetbox-src" "/work/build/_deps/other" "")
expect("/work/build/_deps/widgetbox-src" "" "")
expect("_deps/widgetbox-src" "_deps" "")

message(STATUS "Android FetchContent argument checks passed")
