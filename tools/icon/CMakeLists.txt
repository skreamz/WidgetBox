# widgetbox_icon: host-only icon tooling. widgetbox_icon_lib is the image core (static, not
# installed, not public); Task 2 adds the icon sets and the command line on top.
add_library(widgetbox_icon_lib STATIC icon_image.cpp icon_sets.cpp)
target_include_directories(widgetbox_icon_lib PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
# The vendored single-header libraries: SYSTEM silences warnings in their implementation code.
target_include_directories(widgetbox_icon_lib SYSTEM PRIVATE
  "${PROJECT_SOURCE_DIR}/third_party/stb"
  "${PROJECT_SOURCE_DIR}/third_party/nanosvg")
target_compile_features(widgetbox_icon_lib PUBLIC ${WB_CXX_STANDARD_FEATURE})
wb_set_warnings(widgetbox_icon_lib)

add_executable(widgetbox_icon main.cpp)
target_link_libraries(widgetbox_icon PRIVATE widgetbox_icon_lib)
wb_set_warnings(widgetbox_icon)
