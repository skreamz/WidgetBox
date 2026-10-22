# Later tasks add .cpp files here.
add_library(widgetbox_sdl3 STATIC
  events.cpp)
add_library(widgetbox::sdl3 ALIAS widgetbox_sdl3)
set_target_properties(widgetbox_sdl3 PROPERTIES POSITION_INDEPENDENT_CODE ON)
# PUBLIC: widgetbox/sdl3.hpp includes <SDL3/SDL.h>.
target_link_libraries(widgetbox_sdl3 PUBLIC widgetbox::core ${WB_SDL3_TARGET})
target_include_directories(widgetbox_sdl3 PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
if(TARGET widgetbox_text)
  target_link_libraries(widgetbox_sdl3 PUBLIC widgetbox::text)
  target_compile_definitions(widgetbox_sdl3 PUBLIC WB_SDL3_HAS_TEXT=1)
endif()
target_compile_options(widgetbox_sdl3 PUBLIC $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
wb_set_warnings(widgetbox_sdl3)
