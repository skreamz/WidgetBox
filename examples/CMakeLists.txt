# Runnable examples. Each one has a smoke ctest that runs a few headless frames (no GPU, no window).
foreach(_wb_ex IN ITEMS hello_world theme_switcher)
  add_executable(widgetbox_${_wb_ex} ${_wb_ex}/main.cpp)
  target_link_libraries(widgetbox_${_wb_ex} PRIVATE widgetbox::sdl3)
  wb_set_warnings(widgetbox_${_wb_ex})
  if(WIDGETBOX_BUILD_TESTS)
    add_test(NAME example_${_wb_ex}_smoke COMMAND widgetbox_${_wb_ex})
    set_tests_properties(example_${_wb_ex}_smoke PROPERTIES ENVIRONMENT
      "SDL_VIDEODRIVER=offscreen;WIDGETBOX_APP_HEADLESS=1;WIDGETBOX_APP_SMOKE_ITERATIONS=3")
  endif()
endforeach()
