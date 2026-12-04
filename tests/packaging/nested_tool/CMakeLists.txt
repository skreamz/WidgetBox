# Fixture of the widgetbox_icon_nested_build test: a project with no widgetbox_icon target that
# asks _wb_app_icon_tool for the tool. With WB_TEST_FORCE_NESTED_ICON_TOOL it also claims to be
# cross-compiling, which is when wb_add_app must build the host tool in a nested build. It writes
# the tool path it got to <build dir>/tool_path.txt.
cmake_minimum_required(VERSION 3.30)
project(WidgetBoxNestedIconTool LANGUAGES CXX)

if(WB_TEST_FORCE_NESTED_ICON_TOOL)
  set(CMAKE_CROSSCOMPILING ON)
endif()
include("${WB_MODULE_DIR}/WidgetBoxAppIcon.cmake")
_wb_app_icon_tool(_tool)
if(NOT IS_ABSOLUTE "${_tool}")
  message(FATAL_ERROR "_wb_app_icon_tool answered '${_tool}', not a path")
endif()
file(WRITE "${CMAKE_BINARY_DIR}/tool_path.txt" "${_tool}")
