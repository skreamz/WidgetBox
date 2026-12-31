# wb::App on wb::vulkan (widgetbox/app_vulkan.hpp). Its own library: an App that stays on SDL's
# renderer links nothing of Vulkan, and wb::vulkan nothing of SDL.
add_library(widgetbox_app_vulkan STATIC
  app_vulkan.cpp)
add_library(widgetbox::app_vulkan ALIAS widgetbox_app_vulkan)
set_target_properties(widgetbox_app_vulkan PROPERTIES POSITION_INDEPENDENT_CODE ON EXPORT_NAME app_vulkan)
target_link_libraries(widgetbox_app_vulkan PUBLIC widgetbox::sdl3 widgetbox::vulkan)
# The loader is SDL's: no Vulkan function is called by name (as in widgetbox::vulkan).
target_compile_definitions(widgetbox_app_vulkan PRIVATE VK_NO_PROTOTYPES)
# Both libraries' internals: the App's renderer interface, and the parts of the Device and Renderer
# that hosts do not need.
target_include_directories(widgetbox_app_vulkan PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/src/sdl3" "${PROJECT_SOURCE_DIR}/src/vulkan")
wb_set_warnings(widgetbox_app_vulkan)
